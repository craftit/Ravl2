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
//! // Places to look at, listed under the Controls: a click goes to the time.
//! dd::timelineChecks("after rebuild", {
//!   {.title = "Do the two trips on the stairs line up?", .times = {{116, 134}, {281, 300}}},
//!   {.title = "Half a metre bump on the ground floor", .note = "A step or a ramp?", .times = {{250, 265}}},
//!   {.title = "The door", .times = {{203.0}}},   // a moment: no end
//! });
//! @endcode
//! Times are seconds, or frame numbers (0, 1, 2...): anything that increases. Every call here is thread-safe
//! and returns at once.

#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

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

  //! A span of time, or a moment (no end).
  struct TimeSpan {
    double start = 0.0;
    std::optional<double> end = std::nullopt;
  };

  //! Something to look at: a title, an optional note, and the times or spans it's about (two to compare, say).
  struct TimelineCheck {
    std::string title;
    std::string note = {};
    std::vector<TimeSpan> times = {};
  };

  //! @brief Show a list of things to look at, under a name, in a Checks window below the Controls: clicking one
  //! goes to its first time, clicking it again to its next; each time has a button of its own, and Previous and
  //! Next go through the list. The one picked is highlighted, and its times marked on the timeline. Sending a
  //! list again under its name replaces it; an empty one removes it. Each item needs a title; times must be
  //! finite, and an end no earlier than its start (else std::invalid_argument).
  void timelineChecks(const std::string &list, std::vector<TimelineCheck> items);

  //! Remove a list of checks.
  void removeTimelineChecks(const std::string &list);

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
