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
#include "Ravl2/Display/Ui/Checks.hh"
#include "Ravl2/Display/Ui/Scale.hh"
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

    // A click in another pane: the keys still step. Not with the Controls focused (their sliders use them).
    auto paneFrame = [&]() {
      io.DeltaTime = 1.0f / 60.0f;
      ImGui::NewFrame();
      ImGui::SetNextWindowPos(ImVec2(0, 0));
      ImGui::SetNextWindowSize(ImVec2(300, 200));
      ImGui::Begin("Controls");
      ImGui::End();
      ImGui::SetNextWindowPos(ImVec2(400, 0));
      ImGui::SetNextWindowSize(ImVec2(300, 200));
      ImGui::Begin("picture", nullptr, ImGuiWindowFlags_NoNavInputs);
      ImGui::End();
      Ui::Timeline::build(tl, view, 1280, 720, invalidated);
      ImGui::Render();
    };
    auto clickAt = [&](ImVec2 where) {
      io.AddMousePosEvent(where.x, where.y);
      paneFrame();
      io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
      paneFrame();
      io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
      paneFrame();
    };
    auto pressIn = [&](ImGuiKey key) {
      io.AddKeyEvent(key, true);
      paneFrame();
      io.AddKeyEvent(key, false);
      paneFrame();
    };
    clickAt(ImVec2(550, 100));
    tl.setTime(3.0);
    pressIn(ImGuiKey_RightArrow);
    CHECK(tl.time() == 4.0);
    pressIn(ImGuiKey_LeftArrow);
    pressIn(ImGuiKey_LeftArrow);
    CHECK(tl.time() == 2.0);
    pressIn(ImGuiKey_End);
    CHECK(tl.time() == 10.0);
    clickAt(ImVec2(150, 100));
    pressIn(ImGuiKey_Home);
    pressIn(ImGuiKey_LeftArrow);
    CHECK(tl.time() == 10.0);
  }

  TEST_CASE("Checks go to their times: an item, again for its next, a time's button, previous and next")
  {
    TimelineState tl;
    tl.setChecks("rebuild", {{.title = "Stairs", .times = {{116.0, 134.0}, {281.0, 300.0}}},
                             {.title = "Bump", .note = "A step or a ramp?", .times = {{250.0, 265.0}}},
                             {.title = "No time"}});
    tl.setChecks("door", {{.title = "The door", .times = {{203.0}}}});
    CHECK_FALSE(tl.currentCheck());
    CHECK(tl.range() == std::pair {116.0, 300.0});// the checks' times are on the timeline

    // An item: its first time; again: its next, then round to the first.
    CHECK(tl.clickCheck(0, 0));
    CHECK(tl.time() == 116.0);
    CHECK(tl.clickCheck(0, 0));
    CHECK(tl.time() == 281.0);
    CHECK(tl.currentCheck()->time == 1);
    CHECK(tl.clickCheck(0, 0));
    CHECK(tl.time() == 116.0);
    // Next goes through the lists in order; one without times is picked and the time stays.
    CHECK(tl.stepCheck(1));
    CHECK(tl.time() == 250.0);
    CHECK(tl.currentItem()->title == "Bump");
    CHECK(tl.stepCheck(1));
    CHECK(tl.time() == 250.0);
    CHECK(tl.currentItem()->title == "No time");
    CHECK(tl.stepCheck(1));
    CHECK(tl.time() == 203.0);
    CHECK_FALSE(tl.stepCheck(1));// the last
    CHECK(tl.stepCheck(-1));
    CHECK(tl.currentItem()->title == "No time");
    // A time's own button; no such place changes nothing.
    CHECK(tl.goToCheck({0, 0, 1}));
    CHECK(tl.time() == 281.0);
    CHECK_FALSE(tl.goToCheck({0, 0, 2}));
    CHECK_FALSE(tl.goToCheck({2, 0, 0}));
    CHECK(tl.time() == 281.0);
    // Sent again, a list keeps the place picked; removed, nothing is picked.
    tl.setChecks("rebuild", {{.title = "Stairs, again", .times = {{116.0, 134.0}, {281.0, 300.0}}}});
    REQUIRE(tl.currentItem() != nullptr);
    CHECK(tl.currentItem()->title == "Stairs, again");
    CHECK(tl.removeChecks("rebuild"));
    CHECK_FALSE(tl.currentCheck());
    tl.setChecks("door", {});
    CHECK(tl.checks().empty());

    // Through the window: a click on an item's title goes to its first time, a time's button to that time.
    struct Contexts {
      Contexts() { ImGui::CreateContext(); }
      ~Contexts() { ImGui::DestroyContext(); }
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
    tl.setChecks("rebuild", {{.title = "Stairs", .times = {{116.0, 134.0}, {281.0, 300.0}}},
                             {.title = "Bump", .note = "A step or a ramp?", .times = {{250.0, 265.0}}}});
    std::atomic_bool invalidated {false};
    auto frame = [&]() {
      io.DeltaTime = 1.0f / 60.0f;
      ImGui::NewFrame();
      Ui::Checks::build(tl, invalidated);
      ImGui::Render();
    };
    auto click = [&](ImVec2 at) {
      io.AddMousePosEvent(at.x, at.y);
      frame();
      io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
      frame();
      io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
      frame();
    };
    frame();
    frame();
    ImGuiWindow *items = nullptr;
    for(ImGuiWindow *w : ImGui::GetCurrentContext()->Windows)
      if(std::string(w->Name).find("##items") != std::string::npos)
        items = w;
    REQUIRE(items != nullptr);
    const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
    const ImVec2 top = items->InnerRect.Min;
    // The first item's title; then the second time's button of the first item, on the line below it.
    // Under the list's name: the title's line, then the times' buttons.
    const ImGuiStyle &style = ImGui::GetStyle();
    const float titleY = top.y + ImGui::GetFontSize() + 2.0f * style.SeparatorTextPadding.y + style.ItemSpacing.y + 0.5f * ImGui::GetFontSize();
    click(ImVec2(top.x + 60.0f, titleY));
    CHECK(tl.time() == 116.0);
    CHECK(invalidated.load());
    REQUIRE(tl.currentItem() != nullptr);
    CHECK(tl.currentItem()->title == "Stairs");
    const std::string first = "116.0 - 134.0";
    const float buttonX = top.x + ImGui::CalcTextSize(first.c_str()).x + 2.0f * ImGui::GetStyle().FramePadding.x + ImGui::GetStyle().ItemSpacing.x + 20.0f;
    click(ImVec2(buttonX, titleY + lineHeight));
    CHECK(tl.time() == 281.0);
    // Next, at the top of the window.
    ImGuiWindow *window = ImGui::FindWindowByName("Checks");
    REQUIRE(window != nullptr);
    const ImVec2 next(window->InnerRect.Min.x + ImGui::CalcTextSize("< Previous").x + 2.0f * ImGui::GetStyle().FramePadding.x + ImGui::GetStyle().ItemSpacing.x + 15.0f,
                      window->InnerRect.Min.y + 0.5f * ImGui::GetFrameHeight());
    click(next);
    CHECK(tl.time() == 250.0);
    CHECK(tl.currentItem()->title == "Bump");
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
    bool showChecksWindow = false;
    auto frame = [&]() {
      io.DeltaTime = 1.0f / 60.0f;
      ImGui::NewFrame();
      Ui::buildDockspace();
      ImGui::Begin("Controls");
      ImGui::End();
      Ui::showChecks(showChecksWindow);
      if(showChecksWindow) {
        ImGui::Begin("Checks");
        ImGui::End();
      }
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

    // A Checks window goes below the Controls, in the left column.
    showChecksWindow = true;
    for(int i = 0; i < 4; ++i)
      frame();
    CHECK(rect("Checks").Min.y >= rect("Controls").Max.y - 1.0f);
    CHECK(std::abs(rect("Checks").Min.x - rect("Controls").Min.x) <= 1.0f);
    CHECK(rect("Checks").Max.y > 700.0f);
    Ui::forgetWindows();
  }

  TEST_CASE("The display's size and scale suit the screen, or the environment's choice")
  {
    // 1080p and smaller, and a Mac's screen in points: 1. A 4K screen (less a panel): 2. 1440p: 1.25.
    CHECK(Ui::scaleForScreen(1050) == 1.0f);
    CHECK(Ui::scaleForScreen(982) == 1.0f);
    CHECK(Ui::scaleForScreen(2100) == 2.0f);
    CHECK(Ui::scaleForScreen(1400) == 1.25f);
    CHECK(Ui::scaleForScreen(0) == 1.0f);
    CHECK(Ui::scaleForScreen(100000) == 4.0f);
    // 80 % of the usable area, at least 1280 x 720 where it fits.
    CHECK(Ui::windowSizeForScreen(3840, 2100) == std::pair {3072, 1680});
    CHECK(Ui::windowSizeForScreen(1366, 740) == std::pair {1280, 720});
    CHECK(Ui::windowSizeForScreen(1024, 600) == std::pair {1024, 600});
    CHECK(Ui::windowSizeForScreen(0, 0) == std::pair {1280, 720});
    // The environment's text.
    CHECK(Ui::parseScale("1.5") == 1.5f);
    CHECK_FALSE(Ui::parseScale("5"));
    CHECK_FALSE(Ui::parseScale("1.5x"));
    CHECK_FALSE(Ui::parseScale(""));
    CHECK(Ui::parseWindowSize("2560x1440") == std::pair {2560, 1440});
    CHECK(Ui::parseWindowSize("1920X1080") == std::pair {1920, 1080});
    CHECK_FALSE(Ui::parseWindowSize("2560"));
    CHECK_FALSE(Ui::parseWindowSize("100x100"));
    CHECK_FALSE(Ui::parseWindowSize("2560x1440x2"));
    // The scale, kept within 0.5 to 4; 1 by default (the other tests here run at 1).
    CHECK(Ui::uiScale() == 1.0f);
    Ui::setUiScale(9.0f);
    CHECK(Ui::uiScale() == 4.0f);
    Ui::setUiScale(1.0f);
  }
}// namespace Ravl2::DebugDisplay
