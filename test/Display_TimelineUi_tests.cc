// The Timeline window's mouse and keys, under a bare Dear ImGui and ImPlot context with simulated events.
#include <atomic>
#include <cmath>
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
