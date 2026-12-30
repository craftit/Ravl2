#include "Ravl2/Display/TimelineState.hh"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <fmt/format.h>

namespace Ravl2::DebugDisplay
{
  void TimelineRow::sortByTime()
  {
    if(std::is_sorted(times.begin(), times.end()))
      return;
    std::vector<size_t> order(times.size());
    std::iota(order.begin(), order.end(), size_t(0));
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return times[a] < times[b]; });
    auto permute = [&](auto &v) {
      if(v.size() != order.size())
        return;
      auto copy = v;
      for(size_t i = 0; i < order.size(); ++i)
        v[i] = std::move(copy[order[i]]);
    };
    permute(times);
    permute(ends);
    permute(values);
    permute(labels);
  }

  size_t TimelineRow::missingCount() const
  {
    if(kind != Kind::Values)
      return 0;
    return size_t(std::count_if(values.begin(), values.end(), [](double v) { return std::isnan(v); }));
  }

  std::vector<std::pair<double, double>> TimelineRow::missingStretches() const
  {
    std::vector<std::pair<double, double>> out;
    const size_t n = times.size();
    if(kind == Kind::Values && values.size() == n) {
      for(size_t i = 0; i < n;) {
        if(!std::isnan(values[i])) {
          ++i;
          continue;
        }
        size_t j = i;
        while(j < n && std::isnan(values[j]))
          ++j;
        out.emplace_back(i > 0 ? times[i - 1] : times[i], j < n ? times[j] : times[j - 1]);
        i = j;
      }
    } else if(kind == Kind::Spans && ends.size() == n) {
      double reached = -std::numeric_limits<double>::infinity();
      for(size_t i = 0; i < n; ++i) {
        if(i > 0 && times[i] > reached)
          out.emplace_back(reached, times[i]);
        reached = std::max(reached, ends[i]);
      }
    }
    return out;
  }

  void TimelineState::setRow(TimelineRow row)
  {
    row.sortByTime();
    mStepTimes.reset();
    for(auto &r : mRows) {
      if(r.name == row.name) {
        r = std::move(row);
        return;
      }
    }
    mRows.push_back(std::move(row));
  }

  bool TimelineState::removeRow(const std::string &name)
  {
    const auto removed = std::erase_if(mRows, [&](const TimelineRow &r) { return r.name == name; });
    mStepTimes.reset();
    return removed > 0;
  }

  void TimelineState::setFrames(const std::string &name, std::vector<double> times)
  {
    std::erase_if(times, [](double t) { return !std::isfinite(t); });
    mStepTimes.reset();
    if(times.empty()) {
      mFrames.erase(name);
      return;
    }
    std::sort(times.begin(), times.end());
    mFrames[name] = std::move(times);
  }

  void TimelineState::setRange(double start, double end)
  {
    if(!(std::isfinite(start) && std::isfinite(end)))
      return;
    mRange = std::pair(std::min(start, end), std::max(start, end));
  }

  void TimelineState::setChecks(const std::string &name, std::vector<TimelineCheck> items)
  {
    if(items.empty()) {
      removeChecks(name);
      return;
    }
    const auto at = std::find_if(mChecks.begin(), mChecks.end(), [&](const CheckList &l) { return l.name == name; });
    if(at == mChecks.end())
      mChecks.push_back(CheckList {name, std::move(items)});
    else
      at->items = std::move(items);
  }

  bool TimelineState::removeChecks(const std::string &name)
  {
    const auto at = std::find_if(mChecks.begin(), mChecks.end(), [&](const CheckList &l) { return l.name == name; });
    if(at == mChecks.end())
      return false;
    mChecks.erase(at);
    if(mCurrentCheck && mCurrentCheck->first == name)
      mCurrentCheck.reset();
    return true;
  }

  std::optional<TimelineState::CheckPlace> TimelineState::currentCheck() const
  {
    if(!mCurrentCheck)
      return std::nullopt;
    for(size_t l = 0; l < mChecks.size(); ++l) {
      if(mChecks[l].name != mCurrentCheck->first)
        continue;
      CheckPlace place = mCurrentCheck->second;
      place.list = l;
      if(place.item >= mChecks[l].items.size())
        return std::nullopt;
      if(place.time >= mChecks[l].items[place.item].times.size())
        place.time = 0;
      return place;
    }
    return std::nullopt;
  }

  const TimelineCheck *TimelineState::currentItem() const
  {
    const auto place = currentCheck();
    return place ? &mChecks[place->list].items[place->item] : nullptr;
  }

  bool TimelineState::goToCheck(CheckPlace place)
  {
    if(place.list >= mChecks.size() || place.item >= mChecks[place.list].items.size())
      return false;
    const TimelineCheck &item = mChecks[place.list].items[place.item];
    if(item.times.empty())
      place.time = 0;
    else if(place.time >= item.times.size())
      return false;
    mCurrentCheck = std::pair {mChecks[place.list].name, place};
    if(!item.times.empty())
      setTime(item.times[place.time].start);
    return true;
  }

  bool TimelineState::clickCheck(size_t list, size_t item)
  {
    CheckPlace place {list, item, 0};
    if(const auto current = currentCheck(); current && current->list == list && current->item == item) {
      const size_t n = mChecks[list].items[item].times.size();
      place.time = n > 0 ? (current->time + 1) % n : 0;
    }
    return goToCheck(place);
  }

  bool TimelineState::stepCheck(int direction)
  {
    // All the items in one sequence: the current one's place in it, then the next or previous.
    std::vector<std::pair<size_t, size_t>> all;
    for(size_t l = 0; l < mChecks.size(); ++l)
      for(size_t i = 0; i < mChecks[l].items.size(); ++i)
        all.emplace_back(l, i);
    if(all.empty() || direction == 0)
      return false;
    std::optional<size_t> at;
    if(const auto current = currentCheck())
      at = size_t(std::find(all.begin(), all.end(), std::pair {current->list, current->item}) - all.begin());
    size_t next = 0;
    if(!at)
      next = direction > 0 ? 0 : all.size() - 1;
    else if(direction > 0) {
      if(*at + 1 >= all.size())
        return false;
      next = *at + 1;
    } else {
      if(*at == 0)
        return false;
      next = *at - 1;
    }
    return goToCheck(CheckPlace {all[next].first, all[next].second, 0});
  }

  std::pair<double, double> TimelineState::range() const
  {
    if(mRange)
      return *mRange;
    double lo = std::numeric_limits<double>::infinity();
    double hi = -std::numeric_limits<double>::infinity();
    for(const auto &row : mRows) {
      for(double t : row.times)
        if(std::isfinite(t)) {
          lo = std::min(lo, t);
          hi = std::max(hi, t);
        }
      for(double t : row.ends)
        if(std::isfinite(t))
          hi = std::max(hi, t);
    }
    for(const auto &[name, times] : mFrames) {
      lo = std::min(lo, times.front());
      hi = std::max(hi, times.back());
    }
    // The checks' times too, so each is on the timeline.
    for(const auto &list : mChecks)
      for(const auto &item : list.items)
        for(const auto &span : item.times) {
          lo = std::min(lo, span.start);
          hi = std::max(hi, span.end.value_or(span.start));
        }
    if(!(lo <= hi))
      return {0.0, 1.0};
    if(lo == hi)
      return {lo - 0.5, hi + 0.5};
    return {lo, hi};
  }

  void TimelineState::setTime(double t)
  {
    if(!std::isfinite(t) || t == mTime)
      return;
    mTime = t;
    mChanged = true;
  }

  const std::vector<double> &TimelineState::stepTimes() const
  {
    if(!mStepTimes) {
      std::vector<double> all;
      for(const auto &row : mRows)
        if(row.kind != TimelineRow::Kind::Spans)
          for(double t : row.times)
            if(std::isfinite(t))
              all.push_back(t);
      for(const auto &[name, times] : mFrames)
        all.insert(all.end(), times.begin(), times.end());
      std::sort(all.begin(), all.end());
      all.erase(std::unique(all.begin(), all.end()), all.end());
      mStepTimes = std::move(all);
    }
    return *mStepTimes;
  }

  bool TimelineState::step(int direction)
  {
    const auto [lo, hi] = range();
    const auto &times = stepTimes();
    double to = mTime;
    if(times.empty()) {
      to = mTime + (direction > 0 ? 1.0 : -1.0) * (hi - lo) / 100.0;
    } else if(direction > 0) {
      const auto at = std::upper_bound(times.begin(), times.end(), mTime);
      if(at == times.end())
        return false;
      to = *at;
    } else {
      const auto at = std::lower_bound(times.begin(), times.end(), mTime);
      if(at == times.begin())
        return false;
      to = *std::prev(at);
    }
    to = std::clamp(to, lo, hi);
    if(to == mTime)
      return false;
    setTime(to);
    return true;
  }

  void TimelineState::setPlaying(bool play)
  {
    if(play && !mPlaying) {
      const auto [lo, hi] = range();
      if(mTime >= hi || mTime < lo)
        setTime(lo);// from the start again
    }
    mPlaying = play;
  }

  void TimelineState::advance(double seconds)
  {
    if(!mPlaying || !(seconds > 0))
      return;
    const auto [lo, hi] = range();
    double to = std::max(mTime, lo) + seconds * speed;
    if(to >= hi) {
      to = hi;
      mPlaying = false;
    }
    setTime(to);
  }

  bool TimelineState::takeChanged()
  {
    return std::exchange(mChanged, false);
  }

  std::vector<TimelineReading> TimelineState::readout() const
  {
    std::vector<TimelineReading> out;
    out.reserve(mRows.size());
    for(const auto &row : mRows) {
      TimelineReading reading {row.name, {}, false};
      const auto &times = row.times;
      switch(row.kind) {
        case TimelineRow::Kind::Values: {
          if(times.empty())
            break;
          // The sample nearest the time.
          auto at = std::lower_bound(times.begin(), times.end(), mTime);
          if(at == times.end() || (at != times.begin() && mTime - *std::prev(at) <= *at - mTime))
            at = std::prev(at);
          const auto i = size_t(at - times.begin());
          if(row.missing(i)) {
            reading.text = "missing";
            reading.missing = true;
            break;
          }
          reading.text = fmt::format("{:.4g}", row.values[i]);
          reading.outside = row.outside(i);
          break;
        }
        case TimelineRow::Kind::Spans:
          for(size_t i = 0; i < times.size(); ++i)
            if(times[i] <= mTime && mTime <= row.ends[i]) {
              reading.text = row.labels.empty() ? std::string("in") : row.labels[i];
              break;
            }
          // Between two spans: none, said with the gap's extent.
          if(reading.text.empty())
            for(const auto &[from, to] : row.missingStretches())
              if(from < mTime && mTime < to) {
                reading.text = fmt::format("none, {:.1f} to {:.1f}", from, to);
                reading.missing = true;
                break;
              }
          break;
        case TimelineRow::Kind::Events: {
          // The last at or before the time.
          const auto at = std::upper_bound(times.begin(), times.end(), mTime);
          if(at == times.begin())
            break;
          const auto i = size_t(std::prev(at) - times.begin());
          reading.text = fmt::format("{} at {:.2f}", row.labels.empty() ? std::string("event") : row.labels[i], times[i]);
          break;
        }
      }
      out.push_back(std::move(reading));
    }
    // Each sequence's frame nearest the time.
    for(const auto &[name, times] : mFrames) {
      const auto at = std::lower_bound(times.begin(), times.end(), mTime);
      auto i = size_t(at - times.begin());
      if(i == times.size() || (i > 0 && mTime - times[i - 1] <= times[i] - mTime))
        --i;
      out.push_back(TimelineReading {name, fmt::format("frame {} of {}", i, times.size()), false, false});
    }
    return out;
  }
}// namespace Ravl2::DebugDisplay
