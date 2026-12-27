//! @file
//! @brief The display's timeline: one current time, rows of signals against it, and being told when it moves.
//!
//! Three ideas: **one current time**; **timeline rows**, signals against time, shown in a Timeline window with a
//! cursor; and **things that follow the time** (pictures, a camera; see TIMELINE_PLAN.md). The user moves the
//! time by dragging the cursor or clicking a row, with the arrow keys (one sample a press: one picture, when
//! there's a row with a value per picture), Home and End, or play (space).
//! @code
//! namespace dd = Ravl2::DebugDisplay;
//! dd::initDisplay();
//! dd::timelineValues("speed m/s", times, speed, {.max = 1.5});   // values above 1.5 drawn orange
//! dd::timelineValues("matches", times, links, {.min = 20});      // below 20 drawn orange
//! dd::timelineSpans("piece", starts, ends, names);
//! dd::timelineEvents("loop closed", loopTimes);
//! dd::onTimeChanged([](double t) { SPDLOG_INFO("at {:.2f} s", t); });
//! dd::setTime(12.5);
//! @endcode
//! Times are seconds, or frame numbers (0, 1, 2...): anything that increases. Every call here is thread-safe
//! and returns at once.

#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>

namespace Ravl2::DebugDisplay
{
  //! Limits for a row of values: those outside are drawn in the warning colour (orange), as is their readout.
  struct TimelineLimits {
    std::optional<double> min = std::nullopt;
    std::optional<double> max = std::nullopt;
  };

  //! @brief Show a value at each time as a row of the timeline, under a name; sending a row again under its name
  //! replaces it. 'times' and 'values' must be the same size (else std::invalid_argument).
  void timelineValues(const std::string &row, std::span<const double> times, std::span<const double> values, const TimelineLimits &limits = {});

  //! The same, for float values.
  void timelineValues(const std::string &row, std::span<const double> times, std::span<const float> values, const TimelineLimits &limits = {});

  //! @brief Show named spans of time (pieces of a recording, gaps, floors) as a row; each name keeps one colour.
  //! 'names' is one per span, or empty. Sizes must agree (else std::invalid_argument).
  void timelineSpans(const std::string &row, std::span<const double> starts, std::span<const double> ends, std::span<const std::string> names = {});

  //! @brief Show single moments as a row: 'names' is one per time, or empty.
  void timelineEvents(const std::string &row, std::span<const double> times, std::span<const std::string> names = {});

  //! Remove a row of the timeline.
  void removeTimelineRow(const std::string &row);

  //! Set the range the timeline shows and steps through; by default it's that of the rows.
  void setTimeRange(double start, double end);

  //! @brief Set the current time. The display moves to it, and those who asked (onTimeChanged) are told.
  void setTime(double t);

  //! The current time: the last set here, or by the user.
  [[nodiscard]] double currentTime();

  //! Told the current time when it changes, by the user or the program.
  using TimeCallback = std::function<void(double)>;

  //! @brief Call 'callback' with the time whenever it changes, at most once a frame (while the user drags, it
  //! gets the latest time, not every one in between). It's called on the display's thread, so keep it short:
  //! hand the time to the program's own thread for anything slow. Returns an id for removeTimeCallback().
  size_t onTimeChanged(TimeCallback callback);

  //! Stop calling a callback; false if there was none with that id.
  bool removeTimeCallback(size_t id);

  class TimelineState;
  //! For the display: if the timeline's time changed, note it for currentTime() and call the callbacks.
  void publishTime(TimelineState &timeline);
}// namespace Ravl2::DebugDisplay
