// The display's timeline: its state (rows, range, stepping, playing, readout) and the calls that send to it.
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>

#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/Display/Timeline.hh"
#include "Ravl2/Display/TimelineState.hh"

namespace Ravl2::DebugDisplay
{
  namespace
  {
    TimelineRow valuesRow(const std::string &name, std::vector<double> times, std::vector<double> values)
    {
      TimelineRow row;
      row.name = name;
      row.times = std::move(times);
      row.values = std::move(values);
      return row;
    }
  }// namespace

  TEST_CASE("A timeline's rows, range, steps and readout")
  {
    TimelineState tl;
    CHECK(tl.range() == std::pair(0.0, 1.0));// nothing yet

    // Samples given out of order are sorted, values kept with their times.
    TimelineRow speed = valuesRow("speed", {2.0, 0.0, 1.0, 3.0}, {0.2, 0.0, 2.5, 0.3});
    speed.max = 1.5;
    tl.setRow(speed);
    REQUIRE(tl.rows().size() == 1);
    CHECK(tl.rows()[0].times == std::vector<double> {0, 1, 2, 3});
    CHECK(tl.rows()[0].values == std::vector<double> {0.0, 2.5, 0.2, 0.3});

    TimelineRow pieces;
    pieces.name = "piece";
    pieces.kind = TimelineRow::Kind::Spans;
    pieces.times = {0.5, 2.5};
    pieces.ends = {1.5, 4.0};
    pieces.labels = {"a", "b"};
    tl.setRow(pieces);
    TimelineRow loops;
    loops.name = "loop";
    loops.kind = TimelineRow::Kind::Events;
    loops.times = {1.25};
    loops.labels = {"closed"};
    tl.setRow(loops);
    CHECK(tl.range() == std::pair(0.0, 4.0));// span ends count

    // Steps go to each value's and event's time, not the spans'.
    CHECK(tl.stepTimes() == std::vector<double> {0, 1, 1.25, 2, 3});
    CHECK(tl.step(1));
    CHECK(tl.time() == 1.0);
    CHECK(tl.step(1));
    CHECK(tl.time() == 1.25);
    CHECK(tl.step(-1));
    CHECK(tl.time() == 1.0);
    tl.setTime(3.0);
    CHECK_FALSE(tl.step(1));// no later step time

    // The readout at 1.1: the nearest value (2.5, over the limit), the span holding it, the last event before it.
    tl.setTime(1.1);
    auto readout = tl.readout();
    REQUIRE(readout.size() == 3);
    CHECK(readout[0].text == "2.5");
    CHECK(readout[0].outside);
    CHECK(readout[1].text == "a");
    CHECK(readout[2].text.empty());
    tl.setTime(2.0);
    readout = tl.readout();
    CHECK(readout[0].text == "0.2");
    CHECK_FALSE(readout[0].outside);
    CHECK(readout[1].text.empty());// between spans
    CHECK(readout[2].text == "closed at 1.25");

    // A row sent again replaces the first, in its place; removing it takes it out.
    tl.setRow(valuesRow("speed", {0.0, 10.0}, {1, 1}));
    CHECK(tl.rows()[0].name == "speed");
    CHECK(tl.range() == std::pair(0.0, 10.0));
    CHECK(tl.removeRow("piece"));
    CHECK_FALSE(tl.removeRow("piece"));
    CHECK(tl.rows().size() == 2);
    tl.setRange(5.0, -1.0);// either way round
    CHECK(tl.range() == std::pair(-1.0, 5.0));
  }

  TEST_CASE("A timeline plays to the end of its range, and reports changes once")
  {
    TimelineState tl;
    tl.setRow(valuesRow("v", {0.0, 2.0}, {0, 1}));
    tl.takeChanged();
    tl.advance(0.5);// not playing
    CHECK(tl.time() == 0.0);
    CHECK_FALSE(tl.takeChanged());
    tl.speed = 2.0;
    tl.setPlaying(true);
    tl.advance(0.5);
    CHECK(tl.time() == 1.0);
    CHECK(tl.takeChanged());
    CHECK_FALSE(tl.takeChanged());
    tl.advance(5.0);
    CHECK(tl.time() == 2.0);
    CHECK_FALSE(tl.playing());// stopped at the end
    tl.setPlaying(true);// from the start again
    CHECK(tl.time() == 0.0);
    tl.setTime(std::numeric_limits<double>::quiet_NaN());// ignored
    CHECK(tl.time() == 0.0);
  }

  TEST_CASE("Timeline calls reach the display, and the time is told to those who asked")
  {
    setHeadless(true);
    setWindowClosedForTests(false);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);

    const std::vector<double> times {0.0, 1.0, 2.0};
    const std::vector<float> links {30.0f, 12.0f, 25.0f};
    timelineValues("matches", times, links, {.min = 20.0});
    timelineSpans("piece", std::vector<double> {0.0}, std::vector<double> {1.5}, std::vector<std::string> {"first"});
    timelineEvents("loop", std::vector<double> {1.0});
    CHECK_THROWS_AS(timelineValues("bad", times, std::vector<double> {1.0}), std::invalid_argument);
    CHECK_THROWS_AS(timelineEvents("bad", times, std::vector<std::string> {"one"}), std::invalid_argument);

    std::vector<double> told;
    const size_t id = onTimeChanged([&](double t) { told.push_back(t); });
    setTime(1.0);
    CHECK(currentTime() == 1.0);// at once, before the display has it
    ChannelRegistry channels;
    applyQueuedForTests(channels);
    REQUIRE(channels.timeline.rows().size() == 3);
    CHECK(channels.timeline.rows()[0].min == 20.0);
    CHECK(channels.timeline.time() == 1.0);
    CHECK(told == std::vector<double> {1.0});
    CHECK(channels.timeline.readout()[0].outside);// 12 < 20

    // The user moves it (here directly, as the window does): told, and currentTime() follows.
    channels.timeline.step(1);
    publishTime(channels.timeline);
    CHECK(told == std::vector<double> {1.0, 2.0});
    CHECK(currentTime() == 2.0);
    publishTime(channels.timeline);// no change: not told again
    CHECK(told.size() == 2);

    CHECK(removeTimeCallback(id));
    CHECK_FALSE(removeTimeCallback(id));
    removeTimelineRow("loop");
    setTimeRange(-1.0, 3.0);
    applyQueuedForTests(channels);
    CHECK(channels.timeline.rows().size() == 2);
    CHECK(channels.timeline.range() == std::pair(-1.0, 3.0));
    CHECK(told.size() == 2);
  }
}// namespace Ravl2::DebugDisplay
