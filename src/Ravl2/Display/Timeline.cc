#include "Ravl2/Display/Timeline.hh"

#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>
#include <fmt/format.h>

#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/Display/IRenderCommand.hh"
#include "Ravl2/Display/TimelineState.hh"

namespace Ravl2::DebugDisplay
{
  namespace
  {
    //! The time as last set or published, for currentTime() on any thread.
    std::atomic<double> g_currentTime {0.0};

    //! The callbacks, by id.
    std::mutex g_callbacksMutex;
    std::map<size_t, std::shared_ptr<TimeCallback>> g_callbacks;
    size_t g_nextCallback = 1;

    struct SetTimelineRow final : IRenderCommand {
      TimelineRow row;
      explicit SetTimelineRow(TimelineRow r) : row(std::move(r)) {}
      void apply(ChannelRegistry &channels) override { channels.timeline.setRow(std::move(row)); }
    };

    struct RemoveTimelineRow final : IRenderCommand {
      std::string name;
      explicit RemoveTimelineRow(std::string n) : name(std::move(n)) {}
      void apply(ChannelRegistry &channels) override { channels.timeline.removeRow(name); }
    };

    struct SetTimelineTime final : IRenderCommand {
      double time;
      explicit SetTimelineTime(double t) : time(t) {}
      void apply(ChannelRegistry &channels) override { channels.timeline.setTime(time); }
    };

    struct SetTimelineChecks final : IRenderCommand {
      std::string name;
      std::vector<TimelineCheck> items;
      SetTimelineChecks(std::string n, std::vector<TimelineCheck> i) : name(std::move(n)), items(std::move(i)) {}
      void apply(ChannelRegistry &channels) override { channels.timeline.setChecks(name, std::move(items)); }
    };

    struct SetTimelineRange final : IRenderCommand {
      double start, end;
      SetTimelineRange(double s, double e) : start(s), end(e) {}
      void apply(ChannelRegistry &channels) override { channels.timeline.setRange(start, end); }
    };

    void sizesAgree(const std::string &row, size_t a, size_t b, const char *what)
    {
      if(a != b)
        throw std::invalid_argument(fmt::format("Timeline row '{}': {} ({} and {})", row, what, a, b));
    }

    void labelsFor(TimelineRow &r, std::span<const std::string> names)
    {
      if(names.empty())
        return;
      sizesAgree(r.name, r.times.size(), names.size(), "a name for each, or none");
      r.labels.assign(names.begin(), names.end());
    }

    void send(TimelineRow row)
    {
      (void)enqueue(std::make_shared<SetTimelineRow>(std::move(row)));
    }
  }// namespace

  void timelineValues(const std::string &row, std::span<const double> times, std::span<const double> values, const TimelineLimits &limits)
  {
    sizesAgree(row, times.size(), values.size(), "times and values differ in number");
    TimelineRow r;
    r.name = row;
    r.kind = TimelineRow::Kind::Values;
    r.times.assign(times.begin(), times.end());
    r.values.assign(values.begin(), values.end());
    r.min = limits.min;
    r.max = limits.max;
    send(std::move(r));
  }

  void timelineValues(const std::string &row, std::span<const double> times, std::span<const float> values, const TimelineLimits &limits)
  {
    const std::vector<double> asDouble(values.begin(), values.end());
    timelineValues(row, times, std::span<const double>(asDouble), limits);
  }

  void timelineSpans(const std::string &row, std::span<const double> starts, std::span<const double> ends, std::span<const std::string> names)
  {
    sizesAgree(row, starts.size(), ends.size(), "starts and ends differ in number");
    TimelineRow r;
    r.name = row;
    r.kind = TimelineRow::Kind::Spans;
    r.times.assign(starts.begin(), starts.end());
    r.ends.assign(ends.begin(), ends.end());
    labelsFor(r, names);
    send(std::move(r));
  }

  void timelineEvents(const std::string &row, std::span<const double> times, std::span<const std::string> names)
  {
    TimelineRow r;
    r.name = row;
    r.kind = TimelineRow::Kind::Events;
    r.times.assign(times.begin(), times.end());
    labelsFor(r, names);
    send(std::move(r));
  }

  void timelineChecks(const std::string &list, std::vector<TimelineCheck> items)
  {
    for(size_t i = 0; i < items.size(); ++i) {
      const TimelineCheck &item = items[i];
      if(item.title.empty())
        throw std::invalid_argument(fmt::format("Timeline checks '{}': item {} has no title", list, i));
      for(const TimeSpan &span : item.times)
        if(!std::isfinite(span.start) || (span.end && !(std::isfinite(*span.end) && *span.end >= span.start)))
          throw std::invalid_argument(fmt::format("Timeline checks '{}': '{}' has a time that isn't finite, or ends before it starts", list, item.title));
    }
    (void)enqueue(std::make_shared<SetTimelineChecks>(list, std::move(items)));
  }

  void removeTimelineChecks(const std::string &list)
  {
    (void)enqueue(std::make_shared<SetTimelineChecks>(list, std::vector<TimelineCheck> {}));
  }

  void removeTimelineRow(const std::string &row)
  {
    (void)enqueue(std::make_shared<RemoveTimelineRow>(row));
  }

  void setTimeRange(double start, double end)
  {
    (void)enqueue(std::make_shared<SetTimelineRange>(start, end));
  }

  void setTime(double t)
  {
    g_currentTime.store(t, std::memory_order_release);
    (void)enqueue(std::make_shared<SetTimelineTime>(t));
  }

  double currentTime()
  {
    return g_currentTime.load(std::memory_order_acquire);
  }

  size_t onTimeChanged(TimeCallback callback)
  {
    std::lock_guard lock(g_callbacksMutex);
    const size_t id = g_nextCallback++;
    g_callbacks.emplace(id, std::make_shared<TimeCallback>(std::move(callback)));
    return id;
  }

  bool removeTimeCallback(size_t id)
  {
    std::lock_guard lock(g_callbacksMutex);
    return g_callbacks.erase(id) > 0;
  }

  void publishTime(TimelineState &timeline)
  {
    if(!timeline.takeChanged())
      return;
    const double t = timeline.time();
    g_currentTime.store(t, std::memory_order_release);
    // Called without the lock, so a callback may add or remove callbacks.
    std::vector<std::shared_ptr<TimeCallback>> callbacks;
    {
      std::lock_guard lock(g_callbacksMutex);
      for(const auto &[id, cb] : g_callbacks)
        callbacks.push_back(cb);
    }
    for(const auto &cb : callbacks)
      if(*cb)
        (*cb)(t);
  }
}// namespace Ravl2::DebugDisplay
