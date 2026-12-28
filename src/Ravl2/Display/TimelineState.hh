//! @file
//! @brief The display's timeline: the current time, and rows of signals against time.

#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Ravl2::DebugDisplay
{
  //! @brief One row of the timeline: values at times, named spans, or named moments.
  struct TimelineRow {
    enum class Kind { Values, Spans, Events };
    std::string name;
    Kind kind = Kind::Values;
    std::vector<double> times; //!< Values and events: their times. Spans: their starts. Sorted by time.
    std::vector<double> ends;  //!< Spans: their ends.
    std::vector<double> values;//!< Values: one per time; NaN for one that's missing.
    std::vector<std::string> labels;//!< Spans and events: one per time, or none.
    std::optional<double> min;  //!< Values below are drawn in the warning colour.
    std::optional<double> max;  //!< Values above are drawn in the warning colour.

    //! True if value i is outside the limits.
    [[nodiscard]] bool outside(size_t i) const
    {
      return (min && values[i] < *min) || (max && values[i] > *max);
    }

    //! Sort the samples by time (keeping each value and label with its time).
    void sortByTime();

    //! True if value i is missing (NaN).
    [[nodiscard]] bool missing(size_t i) const { return kind == Kind::Values && i < values.size() && values[i] != values[i]; }

    //! The number of missing values.
    [[nodiscard]] size_t missingCount() const;

    //! @brief Where the row has nothing to show, within its extent: for values, each run of missing ones, from the
    //! sample before to the one after (or the run's own first and last at the ends); for spans, the gaps between
    //! them. Sorted.
    [[nodiscard]] std::vector<std::pair<double, double>> missingStretches() const;
  };

  //! @brief What a row shows at the current time, for the readout.
  struct TimelineReading {
    std::string row;
    std::string text;   //!< The value, the span's name, or the last event: empty for nothing there.
    bool outside = false;//!< A value outside the row's limits.
    bool missing = false;//!< Nothing there: a missing value, or a gap between spans (the text says which).
  };

  //! @brief The timeline: the current time, its range, the rows, and playing.
  //! Owned by the display's channel registry and used on the GUI thread only (commands change it there).
  //! @threadsafe No.
  class TimelineState
  {
  public:
    //! Add a row, or replace the row of the same name (which keeps its place). Sorts its samples by time.
    void setRow(TimelineRow row);

    //! Remove a row; false if there was none of that name.
    bool removeRow(const std::string &name);

    //! The rows, in the order they were first given.
    [[nodiscard]] const std::vector<TimelineRow> &rows() const { return mRows; }

    //! @brief Set the times of a sequence's frames (an image sequence), under its name: not drawn as a row, but
    //! counted in the range and stepped to, and its frame at the time in the readout. Empty times remove it.
    void setFrames(const std::string &name, std::vector<double> times);

    //! The sequences' frame times, by name; each sorted.
    [[nodiscard]] const std::map<std::string, std::vector<double>> &frames() const { return mFrames; }

    //! Nothing to show: no rows and no frames.
    [[nodiscard]] bool empty() const { return mRows.empty() && mFrames.empty(); }

    //! Set the range shown and stepped through; otherwise it's that of the rows.
    void setRange(double start, double end);

    //! The range: as set, or from the first to the last time in the rows and frames; [0, 1] with nothing.
    [[nodiscard]] std::pair<double, double> range() const;

    //! The current time.
    [[nodiscard]] double time() const { return mTime; }

    //! Set the current time (not limited to the range).
    void setTime(double t);

    //! @brief Step to the next (direction > 0) or previous time any value or event row has, so one step is one
    //! sample (one picture). With none, a hundredth of the range. Stays within the range; false if it didn't move.
    bool step(int direction);

    //! The times steps go to: every value's, event's and frame's time, sorted, each once.
    [[nodiscard]] const std::vector<double> &stepTimes() const;

    //! Playing: the time moves on at 'speed' seconds a second.
    [[nodiscard]] bool playing() const { return mPlaying; }
    void setPlaying(bool play);
    double speed = 1.0;

    //! Move the time on by 'seconds' of wall time when playing; stops at the end of the range.
    void advance(double seconds);

    //! True if the time changed since the last call; for telling those who asked.
    bool takeChanged();

    //! What each row shows at the current time.
    [[nodiscard]] std::vector<TimelineReading> readout() const;

  private:
    std::vector<TimelineRow> mRows;
    std::map<std::string, std::vector<double>> mFrames;
    std::optional<std::pair<double, double>> mRange;
    double mTime = 0.0;
    bool mPlaying = false;
    bool mChanged = false;
    mutable std::optional<std::vector<double>> mStepTimes;
  };
}// namespace Ravl2::DebugDisplay
