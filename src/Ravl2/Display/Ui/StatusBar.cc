#include "Ravl2/Display/Ui/StatusBar.hh"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wgnu-zero-variadic-macro-arguments"
#endif
#include <imgui.h>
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
    // Always place at the bottom of the main viewport when not docked.
    // If the window is docked, ImGui will ignore this position.
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x, vp->WorkPos.y + vp->WorkSize.y), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, 0.0f), ImGuiCond_Always);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize;
    if(ImGui::Begin("Status", nullptr, flags)) {
      // Filled in by the channel windows, which do the hit test as they draw each image.
      if(g_hoverInfo.empty())
        ImGui::TextDisabled("Hover over an image to inspect its pixels");
      else
        ImGui::TextUnformatted(g_hoverInfo.c_str());
    }
    ImGui::End();
  }

}// namespace Ravl2::DebugDisplay::Ui::StatusBar
