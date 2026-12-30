// Features over pictures and camera views (Overlays.hh), and 3D lines with times (Timed3D.hh).
#include <algorithm>
#include <any>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include <imgui.h>

#include "Ravl2/Display/Channel.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/Display/ImageSequence.hh"
#include "Ravl2/Display/Overlays.hh"
#include "Ravl2/Display/SetMesh3D.hh"
#include "Ravl2/Display/Timed3D.hh"
#include "Ravl2/Display/Timeline.hh"
#include "Ravl2/Display/TimelineState.hh"
#include "Ravl2/Display/Ui/ChannelWindows.hh"
#include "Ravl2/Display/Viewport3DNode.hh"

namespace Ravl2::DebugDisplay
{
  TEST_CASE("Overlay layers are set, replaced, checked and removed")
  {
    setHeadless(true);
    setWindowClosedForTests(false);
    ChannelRegistry channels;
    applyQueuedForTests(channels);

    Features2D f;
    f.points = {toPoint<float>(10, 20), toPoint<float>(30, 40)};
    f.lines = {{toPoint<float>(0, 0), toPoint<float>(5, 5)}};
    f.pointClasses = {0, 1};
    overlay2D("picture", "corners", f, {.classes = {{"matched", 0xff00ff00u}, {"new", 0xff0000ffu}}});
    applyQueuedForTests(channels);
    ChannelState &ch = channels.getOrCreateChannel("picture");
    REQUIRE(ch.overlays.contains("corners"));
    CHECK(ch.overlays["corners"].features.points.size() == 2);
    CHECK(ch.overlays["corners"].style.classes.size() == 2);
    CHECK_FALSE(ch.overlays["corners"].frame);

    // Hidden by the user, sent again: replaced, still hidden.
    ch.overlays["corners"].visible = false;
    f.points.pop_back();
    f.pointClasses.pop_back();
    overlay2D("picture", "corners", f);
    applyQueuedForTests(channels);
    CHECK(ch.overlays["corners"].features.points.size() == 1);
    CHECK_FALSE(ch.overlays["corners"].visible);

    // Colours or classes not one each, or a position not finite: refused.
    Features2D bad = f;
    bad.pointColours = {1u, 2u};
    CHECK_THROWS_AS(overlay2D("picture", "x", bad), std::invalid_argument);
    bad = f;
    bad.lines[0][1][0] = std::numeric_limits<float>::quiet_NaN();
    CHECK_THROWS_AS(overlay2D("picture", "x", bad), std::invalid_argument);
    CHECK(featuresProblem(f).empty());

    removeOverlay2D("picture", "corners");
    applyQueuedForTests(channels);
    CHECK_FALSE(ch.overlays.contains("corners"));
  }

  TEST_CASE("A timed overlay shows the features of the frame nearest the time")
  {
    setHeadless(true);
    setWindowClosedForTests(false);
    ChannelRegistry earlier;
    applyQueuedForTests(earlier);
    setTime(0.0);

    // Frame n: n points; frame 3 has none to show; frame 5 a bad one (not drawn).
    std::mutex mutex;
    std::vector<std::int64_t> reads;
    std::vector<double> times;
    for(int i = 0; i < 10; ++i)
      times.push_back(0.5 * i);
    CHECK_THROWS_AS(timedOverlay2D("picture", "corners", std::vector<double> {1.0, 1.0}, [](std::int64_t) { return std::optional<Features2D>(); }), std::invalid_argument);
    timedOverlay2D("picture", "corners", times, [&](std::int64_t n) -> std::optional<Features2D> {
      {
        std::lock_guard lock(mutex);
        reads.push_back(n);
      }
      if(n == 3)
        return std::nullopt;
      Features2D f;
      for(std::int64_t i = 0; i < n; ++i)
        f.points.push_back(toPoint<float>(float(i), float(n)));
      if(n == 5)
        f.pointColours = {1u};// not one each
      return f;
    });
    ChannelRegistry channels;
    auto waitFor = [&](std::int64_t frame) {
      for(int i = 0; i < 400; ++i) {
        applyQueuedForTests(channels);
        auto &layers = channels.getOrCreateChannel("picture").overlays;
        if(layers.contains("corners") && layers["corners"].frame == frame)
          return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      return false;
    };
    REQUIRE(waitFor(0));
    auto &layer = channels.getOrCreateChannel("picture").overlays["corners"];
    CHECK(layer.features.points.empty());
    channels.timeline.setTime(2.1);// frame 4
    publishTime(channels.timeline);
    REQUIRE(waitFor(4));
    CHECK(layer.features.points.size() == 4);
    CHECK(layer.features.points[3][0] == 3.0f);
    CHECK(layer.features.points[3][1] == 4.0f);
    channels.timeline.setTime(1.4);// frame 3: none, so frame 4's aren't left showing
    publishTime(channels.timeline);
    REQUIRE(waitFor(3));
    CHECK(layer.features.points.empty());
    channels.timeline.setTime(2.5);// frame 5: refused, drawn as none
    publishTime(channels.timeline);
    REQUIRE(waitFor(5));
    CHECK(layer.features.points.empty());

    // Removed: the reading stops, and the layer goes.
    removeOverlay2D("picture", "corners");
    applyQueuedForTests(channels);
    CHECK_FALSE(channels.getOrCreateChannel("picture").overlays.contains("corners"));
    size_t readsNow = 0;
    {
      std::lock_guard lock(mutex);
      readsNow = reads.size();
    }
    channels.timeline.setTime(4.0);
    publishTime(channels.timeline);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::lock_guard lock(mutex);
    CHECK(reads.size() == readsNow);
  }

  TEST_CASE("Overlay features are drawn where their pixels are, in their colours")
  {
    struct Contexts {
      Contexts() { ImGui::CreateContext(); }
      ~Contexts() { ImGui::DestroyContext(); }
      Contexts(const Contexts &) = delete;
      Contexts &operator=(const Contexts &) = delete;
    } contexts;
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(640, 480);
    io.IniFilename = nullptr;
    unsigned char *pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    ImGui::NewFrame();
    ImDrawList *dl = ImGui::GetForegroundDrawList();

    // A point at (row 10, col 20), and a line, through a mapping of (x, y) = (2 col + 5, 3 row + 7).
    std::map<std::string, ChannelState::OverlayLayer> layers;
    auto &l = layers["corners"];
    l.features.points = {toPoint<float>(10, 20)};
    l.features.pointClasses = {1};
    l.features.lines = {{toPoint<float>(0, 0), toPoint<float>(10, 0)}};
    l.style.classes = {{"matched", 0xff00ff00u}, {"new", 0xff0000ffu}};
    const auto toScreen = [](float row, float col) { return ImVec2(2.0f * col + 5.0f, 3.0f * row + 7.0f); };
    auto drawn = [&]() {
      dl->_ResetForNewFrame();
      dl->PushClipRectFullScreen();
      Ui::ChannelWindows::drawOverlays(dl, layers, toScreen);
      std::vector<ImDrawVert> v(dl->VtxBuffer.begin(), dl->VtxBuffer.end());
      return v;
    };
    const auto v = drawn();
    REQUIRE_FALSE(v.empty());
    // The ring's vertices: in the class's colour, centred on (45, 37).
    float sx = 0;
    float sy = 0;
    size_t ring = 0;
    bool lineSeen = false;
    for(const auto &p : v) {
      if(p.col == 0xff0000ffu) {
        sx += p.pos.x;
        sy += p.pos.y;
        ++ring;
      } else if(p.col == 0xff00ffffu) {
        lineSeen = true;// the line, in the style's colour
        CHECK(std::abs(p.pos.x - 5.0f) < 2.0f);
        CHECK(p.pos.y > 5.0f);
        CHECK(p.pos.y < 39.0f);
      }
    }
    REQUIRE(ring > 0);
    CHECK(std::abs(sx / float(ring) - 45.0f) < 0.5f);
    CHECK(std::abs(sy / float(ring) - 37.0f) < 0.5f);
    CHECK(lineSeen);
    // Hidden: nothing.
    l.visible = false;
    CHECK(drawn().empty());
    ImGui::EndFrame();
  }

  TEST_CASE("3D lines with times show only the segments near the time")
  {
    setHeadless(true);
    setWindowClosedForTests(false);
    ChannelRegistry channels;
    applyQueuedForTests(channels);
    // Four segments at 1, 2, 3 and 10 s, sent out of order; one without a time.
    std::vector<std::array<Point<float, 3>, 2>> segs;
    for(float x : {3.0f, 1.0f, 10.0f, 2.0f, 5.0f})
      segs.push_back({toPoint<float>(x, 0, 0), toPoint<float>(x, 1, 0)});
    const std::vector<double> times = {3.0, 1.0, 10.0, 2.0, std::numeric_limits<double>::quiet_NaN()};
    CHECK_THROWS_AS(timedLines("map", "edges", segs, std::span(times).first(2)), std::invalid_argument);
    timedLines("map", "edges", segs, times, {.window = 1.0});
    applyQueuedForTests(channels);
    Viewport3DNode &view = viewport3D(channels.getOrCreateChannel("map"));
    REQUIRE(view.items().contains("edges"));
    const Scene3DItem &item = view.items().at("edges");
    CHECK(item.times == std::vector<double> {1.0, 2.0, 3.0, 10.0});
    CHECK(item.leftOut == 1);
    view.setTime(2.0);
    const auto [first, last] = view.shownPoints(item);
    CHECK(first == 0);
    CHECK(last == 3);// 1, 2 and 3 s
    // Sorted with their segments: the one at 10 s is at x = 10.
    CHECK(item.positions[item.indices[6]][0] == 10.0f);
    const auto notes = view.notes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string &n) { return n.find("3 of 4 segments") != std::string::npos; }));
    // What's shown fits the view: not the one at 10 s.
    const auto box = view.shownBounds(1.0);
    REQUIRE(box);
    CHECK(box->max()[0] < 4.0f);
  }
}// namespace Ravl2::DebugDisplay
