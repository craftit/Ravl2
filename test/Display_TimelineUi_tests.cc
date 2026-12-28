// The Timeline window's mouse and keys, under a bare Dear ImGui and ImPlot context with simulated events.
#include <atomic>
#include <cmath>
#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <implot.h>

#include "Ravl2/Display/TimelineState.hh"
#include "Ravl2/Display/Ui/Timeline.hh"

namespace Ravl2::DebugDisplay
{
  TEST_CASE("The Timeline window steps with the arrow keys, and a click sets the time")
  {
    struct Contexts {
      Contexts()
      {
        ImGui::CreateContext();
        ImPlot::CreateContext();
      }
      ~Contexts()
      {
        ImPlot::DestroyContext();
        ImGui::DestroyContext();
      }
      Contexts(const Contexts &) = delete;
      Contexts &operator=(const Contexts &) = delete;
    } contexts;
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280, 720);
    io.IniFilename = nullptr;
    unsigned char *pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    TimelineState tl;
    TimelineRow row;
    row.name = "speed";
    for(int i = 0; i <= 10; ++i) {
      row.times.push_back(double(i));
      row.values.push_back(double(i % 3));
    }
    tl.setRow(row);
    Ui::Timeline::View view;
    std::atomic_bool invalidated {false};
    auto frame = [&]() {
      io.DeltaTime = 1.0f / 60.0f;
      ImGui::NewFrame();
      Ui::Timeline::build(tl, view, 1280, 720, invalidated);
      ImGui::Render();
    };
    frame();
    frame();
    CHECK(view.start == 0.0);
    CHECK(view.end == 10.0);
    ImGuiWindow *window = ImGui::FindWindowByName("Timeline");
    REQUIRE(window != nullptr);

    // A click in the row's plot, three quarters of the way along: the time goes about there.
    const ImRect r = window->InnerRect;
    const ImVec2 at(r.Min.x + 0.5f * (r.Max.x - r.Min.x - 240.0f), r.Min.y + 60.0f);
    io.AddMousePosEvent(at.x, at.y);
    frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    frame();
    frame();
    const double clicked = tl.time();
    CHECK(clicked > 1.0);
    CHECK(clicked < 9.0);
    CHECK(invalidated.load());

    // The window has the focus now: the right arrow steps to the next sample, the left two back.
    auto press = [&](ImGuiKey key) {
      io.AddKeyEvent(key, true);
      frame();
      io.AddKeyEvent(key, false);
      frame();
    };
    press(ImGuiKey_RightArrow);
    CHECK(tl.time() == std::floor(clicked) + 1.0);
    press(ImGuiKey_LeftArrow);
    press(ImGuiKey_LeftArrow);
    CHECK(tl.time() == std::floor(clicked) - 1.0);
    press(ImGuiKey_End);
    CHECK(tl.time() == 10.0);

    // Space plays from the start; frames move the time on.
    press(ImGuiKey_Space);
    CHECK(tl.playing());
    const double playedFrom = tl.time();
    for(int i = 0; i < 30; ++i)
      frame();
    CHECK(tl.time() > playedFrom);
    press(ImGuiKey_Space);
    CHECK_FALSE(tl.playing());
  }
}// namespace Ravl2::DebugDisplay

#include "Ravl2/Display/Ui/Dockspace.hh"

namespace Ravl2::DebugDisplay
{
  TEST_CASE("Windows are tiled into one layout, without title bars")
  {
    struct Contexts {
      Contexts() { ImGui::CreateContext(); }
      ~Contexts() { ImGui::DestroyContext(); }
      Contexts(const Contexts &) = delete;
      Contexts &operator=(const Contexts &) = delete;
    } contexts;
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280, 720);
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    unsigned char *pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    std::vector<std::string> channels = {"tile a", "tile b", "tile c"};
    bool withTimeline = false;
    auto frame = [&]() {
      io.DeltaTime = 1.0f / 60.0f;
      ImGui::NewFrame();
      Ui::buildDockspace();
      ImGui::Begin("Controls");
      ImGui::End();
      for(const auto &name : channels) {
        Ui::noteWindow(name, Ui::DockedKind::Channel);
        ImGui::Begin(name.c_str());
        ImGui::End();
      }
      if(withTimeline) {
        Ui::noteWindow("Timeline", Ui::DockedKind::Timeline);
        ImGui::Begin("Timeline");
        ImGui::End();
      }
      ImGui::Render();
    };
    auto rect = [](const std::string &name) {
      ImGuiWindow *w = ImGui::FindWindowByName(name.c_str());
      REQUIRE(w != nullptr);
      return w->Rect();
    };
    auto docked = [](const std::string &name) {
      ImGuiWindow *w = ImGui::FindWindowByName(name.c_str());
      return w != nullptr && w->DockNode != nullptr && w->DockIsActive;
    };
    for(int i = 0; i < 4; ++i)
      frame();
    withTimeline = true;
    for(int i = 0; i < 4; ++i)
      frame();

    // All docked, without title bars (a docked window alone in its place hides its tab bar).
    for(const std::string name : {"Controls", "tile a", "tile b", "tile c", "Timeline"}) {
      CAPTURE(name);
      CHECK(docked(name));
      CHECK(ImGui::FindWindowByName(name.c_str())->DockNode->IsHiddenTabBar());
    }
    // Controls on the left, the channels beside it without overlapping, and the Timeline under them.
    const ImRect controls = rect("Controls");
    const ImRect timeline = rect("Timeline");
    CHECK(controls.Min.x < 1.0f);
    CHECK(controls.Max.y > 700.0f);// the full height
    CHECK(timeline.Min.x >= controls.Max.x - 1.0f);
    CHECK(timeline.Max.x > 1270.0f);
    for(size_t i = 0; i < channels.size(); ++i) {
      const ImRect r = rect(channels[i]);
      CAPTURE(channels[i]);
      CHECK(r.Min.x >= controls.Max.x - 1.0f);
      CHECK(r.Max.y <= timeline.Min.y + 1.0f);
      CHECK(r.GetArea() > 0.1f * 900.0f * 480.0f);
      for(size_t j = i + 1; j < channels.size(); ++j) {
        ImRect overlap = r;
        overlap.ClipWithFull(rect(channels[j]));
        CHECK((overlap.GetWidth() <= 1.0f || overlap.GetHeight() <= 1.0f));
      }
    }

    // With tiling off, a new window isn't docked.
    Ui::setTiling(false);
    channels.push_back("tile d");
    for(int i = 0; i < 3; ++i)
      frame();
    CHECK_FALSE(docked("tile d"));
    // Tiling it now docks it too.
    Ui::retile();
    Ui::setTiling(true);
    for(int i = 0; i < 3; ++i)
      frame();
    CHECK(docked("tile d"));
  }

  TEST_CASE("Pictures and camera views are stacked by their shape, the rest beside them")
  {
    struct Contexts {
      Contexts() { ImGui::CreateContext(); }
      ~Contexts() { ImGui::DestroyContext(); }
      Contexts(const Contexts &) = delete;
      Contexts &operator=(const Contexts &) = delete;
    } contexts;
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280, 720);
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    unsigned char *pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    Ui::forgetWindows();
    Ui::setTiling(true);

    // The camera view noted first: it still goes below the photo. A one-row timeline.
    struct Pane {
      std::string name;
      Ui::DockedKind kind;
      float aspect;
    };
    std::vector<Pane> panes = {{"seen", Ui::DockedKind::CameraView, 16.0f / 9.0f},
                               {"map", Ui::DockedKind::Channel, 0.0f},
                               {"photo", Ui::DockedKind::Picture, 16.0f / 9.0f}};
    float timelineHeight = 110.0f;
    auto frame = [&]() {
      io.DeltaTime = 1.0f / 60.0f;
      ImGui::NewFrame();
      Ui::buildDockspace();
      ImGui::Begin("Controls");
      ImGui::End();
      for(const auto &p : panes) {
        Ui::noteWindow(p.name, p.kind, p.aspect);
        ImGui::Begin(p.name.c_str());
        ImGui::End();
      }
      Ui::noteWindow("Timeline", Ui::DockedKind::Timeline, 0.0f, timelineHeight);
      ImGui::Begin("Timeline");
      ImGui::End();
      ImGui::Render();
    };
    auto rect = [](const std::string &name) {
      ImGuiWindow *w = ImGui::FindWindowByName(name.c_str());
      REQUIRE(w != nullptr);
      return w->Rect();
    };
    for(int i = 0; i < 4; ++i)
      frame();
    const ImRect photo = rect("photo");
    const ImRect seen = rect("seen");
    const ImRect map = rect("map");
    const ImRect timeline = rect("Timeline");
    // The photo directly above the camera view, the same width; the 3D view beside them.
    CHECK(photo.Max.y <= seen.Min.y + 1.0f);
    CHECK(std::abs(photo.Min.x - seen.Min.x) <= 1.0f);
    CHECK(std::abs(photo.GetWidth() - seen.GetWidth()) <= 1.0f);
    CHECK(map.Min.x >= photo.Max.x - 1.0f);
    CHECK(map.GetHeight() > photo.GetHeight());
    // Each picture pane about as tall as a 16:9 picture its width, with room for its toolbar.
    CHECK(photo.GetHeight() > photo.GetWidth() * 9.0f / 16.0f);
    CHECK(photo.GetHeight() < photo.GetWidth() * 9.0f / 16.0f + 60.0f);
    // The timeline only as tall as it needs (at least 15 % of the height).
    CHECK(timeline.GetHeight() < 0.2f * 720.0f);
    CHECK(timeline.GetHeight() >= 0.15f * 720.0f - 2.0f);

    // Only pictures, in a wide area: set in a row, side by side.
    panes = {{"photo", Ui::DockedKind::Picture, 4.0f / 3.0f}, {"seen", Ui::DockedKind::CameraView, 4.0f / 3.0f}};
    Ui::forgetWindows();
    timelineHeight = 400.0f;// more than its most: 42 %
    for(int i = 0; i < 4; ++i)
      frame();
    CHECK(rect("photo").Max.x <= rect("seen").Min.x + 1.0f);
    CHECK(rect("Timeline").GetHeight() <= 0.42f * 720.0f + 2.0f);
    Ui::forgetWindows();
  }
}// namespace Ravl2::DebugDisplay
