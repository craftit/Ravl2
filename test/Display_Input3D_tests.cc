// The 3D view's mouse input, through the real channel windows: a bare Dear ImGui context, bgfx's Noop renderer (so the
// view draws only its grid) and simulated mouse events. Built when the tests can link ImGui and bgfx.
#include <string>
#include <unordered_map>
#include <catch2/catch_test_macros.hpp>
#include <bgfx/bgfx.h>
#include <imgui.h>
#include "Ravl2/3D/MeshShapes.hh"
#include "Ravl2/Display/DebugDisplay.hh"
#include "Ravl2/Display/SetMesh3D.hh"
#include "Ravl2/Display/SetBaseImage2D.hh"
#include <imgui_internal.h>
#include "Ravl2/Display/Viewport3DNode.hh"
#include "Ravl2/Display/Ui/ChannelWindows.hh"

namespace Ravl2::DebugDisplay
{
  TEST_CASE("Dragging in a 3D view orbits and pans its camera, and scrolling zooms")
  {
    // The windows are built only when the display isn't headless, which an earlier test may have made it. All is
    // put back however the test ends (a failed REQUIRE throws), so later display tests start as they would alone.
    struct Restore {
      bool wasHeadless = isHeadless();
      bool bgfxUp = false;
      bool imguiUp = false;
      Restore(const Restore &) = delete;
      Restore &operator=(const Restore &) = delete;
      Restore() = default;
      ~Restore()
      {
        if(imguiUp)
          ImGui::DestroyContext();
        if(bgfxUp) {
          shutdownRender3D();
          bgfx::shutdown();
        }
        setHeadless(wasHeadless);
      }
    } restore;
    setHeadless(false);
    bgfx::Init init;
    init.type = bgfx::RendererType::Noop;
    init.resolution.width = 1280;
    init.resolution.height = 720;
    REQUIRE(bgfx::init(init));
    restore.bgfxUp = true;
    ImGui::CreateContext();
    restore.imguiUp = true;
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280, 720);
    io.IniFilename = nullptr;
    io.ConfigWindowsMoveFromTitleBarOnly = true;// as the display sets it
    unsigned char *pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    {
      ChannelRegistry channels;
      SetMesh3D("scene", createTriMeshCube(1.0f)).apply(channels);
      Viewport3DNode &view = viewport3D(channels.getOrCreateChannel("scene"));
      std::unordered_map<std::string, SDL_FRect> lastRects;
      std::unordered_map<std::string, SDL_FPoint> origins;
      std::unordered_map<std::string, SDL_FRect> contentRects;
      std::atomic_bool invalidated {false};
      std::string hovered;
      std::string hoveredImage;
      auto frame = [&]() {
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        Ui::ChannelWindows::build(1280, 720, channels, lastRects, origins, contentRects, invalidated, hovered, hoveredImage);
        ImGui::Render();
      };
      frame();
      frame();
      REQUIRE(contentRects.contains("scene"));
      const SDL_FRect r = contentRects["scene"];
      const ImVec2 centre(r.x + r.w / 2, r.y + r.h / 2);
      auto drag = [&](ImGuiMouseButton button, bool shift, ImVec2 by) {
        io.AddMousePosEvent(centre.x, centre.y);
        frame();
        if(shift)
          io.AddKeyEvent(ImGuiMod_Shift, true);
        io.AddMouseButtonEvent(button, true);
        frame();
        for(int i = 1; i <= 4; i++) {
          io.AddMousePosEvent(centre.x + by.x * float(i) / 4, centre.y + by.y * float(i) / 4);
          frame();
        }
        io.AddMouseButtonEvent(button, false);
        if(shift)
          io.AddKeyEvent(ImGuiMod_Shift, false);
        frame();
      };

      const OrbitCamera start = view.camera;
      drag(ImGuiMouseButton_Left, false, ImVec2(80, 40));
      CHECK(view.camera.yaw != start.yaw);
      CHECK(view.camera.pitch != start.pitch);
      CHECK(view.camera.target == start.target);

      for(const auto &[button, shift] : {std::pair {ImGuiMouseButton_Right, false}, std::pair {ImGuiMouseButton_Middle, false}, std::pair {ImGuiMouseButton_Left, true}}) {
        CAPTURE(int(button), shift);
        const OrbitCamera before = view.camera;
        drag(button, shift, ImVec2(60, -30));
        CHECK(view.camera.yaw == before.yaw);
        CHECK(view.camera.target != before.target);
      }

      const float distance = view.camera.distance;
      io.AddMousePosEvent(centre.x, centre.y);
      frame();
      io.AddMouseWheelEvent(0.0f, 1.0f);
      frame();// ImGui may hand the event on a frame later
      frame();
      CHECK(view.camera.distance < distance);

      // A click on a camera's path goes to the time there; a drag that starts on it orbits as before.
      PoseTrack3D track;
      track.times = {20.0, 30.0};
      track.rotations.assign(2, Eigen::Matrix3f::Identity());
      // Through the point the camera looks at (the view's up is +Y, so its coordinates are the world's).
      const Eigen::Vector3f target = view.camera.target;
      track.centres = {target - Eigen::Vector3f(0.3f, 0, 0), target + Eigen::Vector3f(0.3f, 0, 0)};
      view.setPoseTrack("walk", track);
      frame();
      const auto onPath = view.toPixel(target);// half way in 3D
      REQUIRE(onPath);
      const ImVec2 at(float(view.rect.x) + onPath->x(), float(view.rect.y) + onPath->y());
      auto click = [&](ImVec2 move) {
        io.AddMousePosEvent(at.x, at.y);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        frame();
        io.AddMousePosEvent(at.x + move.x, at.y + move.y);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        frame();
      };
      click(ImVec2(0, 0));
      CHECK(std::abs(channels.timeline.time() - 25.0) < 0.01);
      CHECK(view.time() == channels.timeline.time());
      channels.timeline.setTime(0.0);
      click(ImVec2(40, 0));
      CHECK(channels.timeline.time() == 0.0);// dragged: not a click

      // An image is fitted to its window, and fitted again when the window changes size; not once the user has
      // zoomed or panned.
      SetBaseImage2D<float> image("picture");
      image.width = 200;
      image.height = 100;
      image.data.assign(200 * 100, 0.5f);
      image.apply(channels);
      ChannelState &pic = channels.getOrCreateChannel("picture");
      auto resize = [&](float w, float h) {
        ImGui::SetWindowSize("picture", ImVec2(w, h));
        frame();
        frame();
      };
      resize(500, 400);
      const float first = pic.view2D.scaleVector()[0];
      CHECK(first > 1.0f);// fills the window's width
      resize(300, 400);
      const float second = pic.view2D.scaleVector()[0];
      CHECK(second < first);// fitted again, smaller
      CHECK(second * 200.0f <= 300.0f);
      pic.view2D = ScaleTranslate<float, 2>(toVector<float>(3, 3), toVector<float>(0, 0));// the user zooms
      resize(500, 400);
      CHECK(pic.view2D.scaleVector()[0] == 3.0f);// left as the user had it
    }
  }
}// namespace Ravl2::DebugDisplay
