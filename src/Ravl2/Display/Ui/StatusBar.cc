#include "Ravl2/Display/Ui/StatusBar.hh"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wgnu-zero-variadic-macro-arguments"
#endif
#include <imgui.h>
#include <imgui_internal.h>
#pragma GCC diagnostic pop

namespace Ravl2::DebugDisplay::Ui::StatusBar
{
  namespace
  {
    std::string g_hoverInfo;// GUI thread only
  }

  void setHoverInfo(std::string text)
  {
    g_hoverInfo = std::move(text);
  }

  void build(const std::unordered_map<std::string, SDL_FRect> &lastRects,
             const std::unordered_map<std::string, SDL_FPoint> &imageOrigins,
             ChannelRegistry &channels)
  {
    (void)lastRects;
    (void)imageOrigins;
    (void)channels;
    ImGuiViewport *vp = ImGui::GetMainViewport();
    // A bar along the bottom that the window's work area leaves room for (from the next frame on), so the tiled
    // windows above (the Timeline's time axis) aren't drawn under it. One line of text high, at any scale.
    const float height = ImGui::GetTextLineHeight() + 2.0f * ImGui::GetStyle().WindowPadding.y;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;
    if(ImGui::BeginViewportSideBar("Status", vp, ImGuiDir_Down, height, flags)) {
      // Filled in by the channel windows, which do the hit test as they draw each image.
      if(g_hoverInfo.empty())
        ImGui::TextDisabled("Hover over an image to inspect its pixels");
      else
        ImGui::TextUnformatted(g_hoverInfo.c_str());
    }
    ImGui::End();
  }

}// namespace Ravl2::DebugDisplay::Ui::StatusBar
