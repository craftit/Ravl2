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
