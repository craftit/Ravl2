#include "Ravl2/Display/ImageSequence.hh"

#include <algorithm>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <spdlog/spdlog.h>

#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/Display/IRenderCommand.hh"
#include "Ravl2/Display/Timeline.hh"
#include "Ravl2/Display/TimelineState.hh"

namespace Ravl2::DebugDisplay
{
  namespace
  {
    //! The frames' times, for the timeline's range, steps and readout.
    struct SetTimelineFrames final : IRenderCommand {
      std::string name;
      std::vector<double> times;
      SetTimelineFrames(std::string n, std::vector<double> t) : name(std::move(n)), times(std::move(t)) {}
      void apply(ChannelRegistry &channels) override { channels.timeline.setFrames(name, std::move(times)); }
    };

    constexpr std::int64_t kReadAhead = 3;
    constexpr size_t kKept = 8;

    //! What the time callback and the thread share; the callback holds it, so one still running after the
    //! callback is removed (callbacks are called outside the timeline's lock) finds it there.
    struct Shared {
      std::vector<double> times;
      std::mutex mutex;
      std::condition_variable_any changed;
      std::int64_t wanted = 0;
      std::optional<std::int64_t> shown;

      [[nodiscard]] std::int64_t nearest(double t) const
      {
        const auto at = std::lower_bound(times.begin(), times.end(), t);
        std::int64_t i = at - times.begin();
        if(i == std::int64_t(times.size()) || (i > 0 && t - times[size_t(i - 1)] <= times[size_t(i)] - t))
          --i;
        return i;
      }

      void want(std::int64_t frame)
      {
        {
          std::lock_guard lock(mutex);
          wanted = frame;
        }
        changed.notify_all();
      }
    };

    //! One channel's sequence: told the time, it reads and shows the nearest frame on its own thread.
    class Player
    {
    public:
      Player(std::vector<double> times, detail::SequenceSource source)
          : mShared(std::make_shared<Shared>()),
            mSource(std::move(source))
      {
        mShared->times = std::move(times);
        mShared->wanted = mShared->nearest(currentTime());
        mCallback = onTimeChanged([shared = mShared](double t) { shared->want(shared->nearest(t)); });
        mThread = std::jthread([this](std::stop_token stop) { run(stop); });
      }

      ~Player()
      {
        removeTimeCallback(mCallback);
        mThread.request_stop();
        mShared->changed.notify_all();
      }

      Player(const Player &) = delete;
      Player &operator=(const Player &) = delete;

      [[nodiscard]] std::optional<std::int64_t> shown() const
      {
        std::lock_guard lock(mShared->mutex);
        return mShared->shown;
      }

    private:
      //! Frame n: kept, or read (and kept).
      std::optional<std::any> frame(std::int64_t n)
      {
        if(const auto at = mKept.find(n); at != mKept.end())
          return at->second;
        auto image = mSource.read(n);
        if(!image) {
          SPDLOG_WARN("Display: image sequence can't read frame {}", n);
          return std::nullopt;
        }
        mKept.insert_or_assign(n, *image);
        return image;
      }

      //! Keep at most kKept frames: drop those farthest from 'n'.
      void trim(std::int64_t n)
      {
        while(mKept.size() > kKept) {
          const auto far = std::max_element(mKept.begin(), mKept.end(), [n](const auto &a, const auto &b) {
            return std::abs(a.first - n) < std::abs(b.first - n);
          });
          mKept.erase(far);
        }
      }

      void run(const std::stop_token &stop)
      {
        Shared &s = *mShared;
        const auto count = std::int64_t(s.times.size());
        std::int64_t last = -1;
        std::int64_t direction = 1;
        while(!stop.stop_requested()) {
          std::int64_t n = 0;
          {
            std::unique_lock lock(s.mutex);
            s.changed.wait(lock, stop, [&] { return s.wanted != last; });
            if(stop.stop_requested())
              return;
            n = s.wanted;
          }
          if(last >= 0 && n != last)
            direction = n > last ? 1 : -1;
          last = n;
          if(auto image = frame(n)) {
            mSource.show(*image);
            std::lock_guard lock(s.mutex);
            s.shown = n;
          }
          // Read ahead the way the time is going, while it isn't wanted elsewhere.
          for(std::int64_t k = 1; k <= kReadAhead && !stop.stop_requested(); ++k) {
            const std::int64_t ahead = n + direction * k;
            if(ahead < 0 || ahead >= count)
              break;
            {
              std::lock_guard lock(s.mutex);
              if(s.wanted != n)
                break;
            }
            (void)frame(ahead);
          }
          trim(n);
        }
      }

      std::shared_ptr<Shared> mShared;
      detail::SequenceSource mSource;
      std::map<std::int64_t, std::any> mKept;//!< The thread's only.
      size_t mCallback = 0;
      std::jthread mThread;//!< Last: stops and joins first.
    };

    std::mutex g_playersMutex;
    std::map<std::string, std::unique_ptr<Player>> &players()
    {
      static std::map<std::string, std::unique_ptr<Player>> map;
      return map;
    }
  }// namespace

  namespace detail
  {
    void startSequence(const std::string &key, const std::string &what, std::vector<double> times, SequenceSource source,
                       std::optional<std::string> timelineFrames)
    {
      if(times.empty())
        throw std::invalid_argument(fmt::format("{}: no frames", what));
      for(size_t i = 1; i < times.size(); ++i)
        if(!(times[i - 1] < times[i]))
          throw std::invalid_argument(fmt::format("{}: times must increase (at {})", what, i));
      if(timelineFrames)
        (void)enqueue(std::make_shared<SetTimelineFrames>(*timelineFrames, times));
      auto player = std::make_unique<Player>(std::move(times), std::move(source));
      std::unique_ptr<Player> old;
      {
        std::lock_guard lock(g_playersMutex);
        old = std::exchange(players()[key], std::move(player));
      }
      // 'old' stops here, outside the lock.
    }

    bool stopSequence(const std::string &key)
    {
      std::unique_ptr<Player> old;
      {
        std::lock_guard lock(g_playersMutex);
        const auto at = players().find(key);
        if(at == players().end())
          return false;
        old = std::move(at->second);
        players().erase(at);
      }
      return true;
    }

    std::optional<std::int64_t> sequenceShown(const std::string &key)
    {
      std::lock_guard lock(g_playersMutex);
      const auto at = players().find(key);
      return at == players().end() ? std::nullopt : at->second->shown();
    }

    void startImageSequence(const std::string &channel, std::vector<double> times, SequenceSource source)
    {
      startSequence(channel, fmt::format("imageSequence '{}'", channel), std::move(times), std::move(source), channel);
    }
  }// namespace detail

  bool stopImageSequence(const std::string &channel)
  {
    if(!detail::stopSequence(channel))
      return false;
    (void)enqueue(std::make_shared<SetTimelineFrames>(channel, std::vector<double> {}));
    return true;
  }

  std::optional<std::int64_t> imageSequenceShown(const std::string &channel)
  {
    return detail::sequenceShown(channel);
  }
}// namespace Ravl2::DebugDisplay
