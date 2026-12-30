//! @file
//! @brief The display's timeline: the current time, and rows of signals against time.

#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Ravl2/Display/Timeline.hh"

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

    //! A list of checks, by name (timelineChecks()).
    struct CheckList {
      std::string name;
      std::vector<TimelineCheck> items;
    };

    //! The check picked: its list's, item's and time's places.
    struct CheckPlace {
      size_t list = 0;
      size_t item = 0;
      size_t time = 0;
      bool operator==(const CheckPlace &) const = default;
    };

    //! Set a list of checks under its name (replacing one of that name, keeping its place); empty removes it.
    void setChecks(const std::string &name, std::vector<TimelineCheck> items);

    //! Remove a list of checks; false if there was none.
    bool removeChecks(const std::string &name);

    //! The lists, in the order they were first sent.
    [[nodiscard]] const std::vector<CheckList> &checks() const { return mChecks; }

    //! The check picked, if any (still in its list).
    [[nodiscard]] std::optional<CheckPlace> currentCheck() const;

    //! The picked check's item, or null.
    [[nodiscard]] const TimelineCheck *currentItem() const;

    //! @brief Pick a check's time and go there (to a span's start). False, and nothing changes, if there's no
    //! such place; an item without times is picked without moving the time.
    bool goToCheck(CheckPlace place);

    //! A click on an item: picked and at its first time, or, already picked, at its next time (round again).
    bool clickCheck(size_t list, size_t item);

    //! The next (direction > 0) or previous item through all the lists, at its first time; from none, the first or
    //! last. False at either end.
    bool stepCheck(int direction);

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
    std::vector<CheckList> mChecks;
    std::optional<std::pair<std::string, CheckPlace>> mCurrentCheck;//!< By list name, so a list sent again keeps it.
    std::map<std::string, std::vector<double>> mFrames;
    std::optional<std::pair<double, double>> mRange;
    double mTime = 0.0;
    bool mPlaying = false;
    bool mChanged = false;
    mutable std::optional<std::vector<double>> mStepTimes;
  };
}// namespace Ravl2::DebugDisplay
