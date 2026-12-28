#include "Ravl2/Display/Ui/Dockspace.hh"

#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wgnu-zero-variadic-macro-arguments"
#endif
#include <imgui.h>
#include <imgui_internal.h>
#pragma GCC diagnostic pop

namespace Ravl2::DebugDisplay::Ui
{
  namespace
  {
    struct Layout {
      bool tile = true;
      bool dirty = true;
      std::vector<std::string> channels;//!< In the order they appeared.
      bool timeline = false;
    };

    //! Never destroyed: the display's thread draws until the process ends, after static destructors have run.
    Layout &layout()
    {
      static Layout &l = *new Layout;
      return l;
    }

    constexpr float kControlsWidth = 380.0f;
    constexpr float kTimelineShare = 0.42f;

    //! Dock 'names' into 'node', 'size' across: one fills it; more split it along its longer side, half and half.
    void tile(ImGuiID node, ImVec2 size, std::span<const std::string> names)
    {
      if(names.empty())
        return;
      if(names.size() == 1) {
        ImGui::DockBuilderDockWindow(names[0].c_str(), node);
        return;
      }
      const size_t first = (names.size() + 1) / 2;
      const float share = float(first) / float(names.size());
      const bool across = size.x >= size.y;
      ImGuiID a = 0;
      ImGuiID b = 0;
      ImGui::DockBuilderSplitNode(node, across ? ImGuiDir_Left : ImGuiDir_Up, share, &a, &b);
      const ImVec2 sizeA = across ? ImVec2(size.x * share, size.y) : ImVec2(size.x, size.y * share);
      const ImVec2 sizeB = across ? ImVec2(size.x - sizeA.x, size.y) : ImVec2(size.x, size.y - sizeA.y);
      tile(a, sizeA, names.first(first));
      tile(b, sizeB, names.subspan(first));
    }

    void build(ImGuiID root, const ImGuiViewport *vp)
    {
      Layout &l = layout();
      ImGui::DockBuilderRemoveNode(root);
      ImGui::DockBuilderAddNode(root, ImGuiDockNodeFlags_DockSpace);
      ImGui::DockBuilderSetNodeSize(root, vp->WorkSize);
      ImGuiID left = 0;
      ImGuiID area = 0;
      const float controlsShare = std::clamp(kControlsWidth / std::max(vp->WorkSize.x, 1.0f), 0.15f, 0.5f);
      ImGui::DockBuilderSplitNode(root, ImGuiDir_Left, controlsShare, &left, &area);
      ImGui::DockBuilderDockWindow("Controls", left);
      ImVec2 areaSize(vp->WorkSize.x * (1.0f - controlsShare), vp->WorkSize.y);
      if(l.timeline) {
        ImGuiID bottom = 0;
        ImGuiID top = 0;
        ImGui::DockBuilderSplitNode(area, ImGuiDir_Down, kTimelineShare, &bottom, &top);
        ImGui::DockBuilderDockWindow("Timeline", bottom);
        area = top;
        areaSize.y *= 1.0f - kTimelineShare;
      }
      tile(area, areaSize, l.channels);
      ImGui::DockBuilderFinish(root);
    }
  }// namespace

  void buildDockspace()
  {
    // Without docking (not enabled in the IO flags) there's no dock space, and nothing to tile.
    if((ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable) == 0)
      return;
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const ImGuiID root = ImGui::GetID("Ravl2Dockspace");
    Layout &l = layout();
    if(l.tile && l.dirty)
      build(root, vp);
    l.dirty = false;
    ImGui::DockSpaceOverViewport(root, vp, ImGuiDockNodeFlags_AutoHideTabBar);
  }

  void noteWindow(const std::string &name, DockedKind kind)
  {
    Layout &l = layout();
    if(kind == DockedKind::Timeline) {
      if(!l.timeline) {
        l.timeline = true;
        l.dirty = true;
      }
      return;
    }
    if(std::find(l.channels.begin(), l.channels.end(), name) == l.channels.end()) {
      l.channels.push_back(name);
      l.dirty = true;
    }
  }

  void setTiling(bool on)
  {
    Layout &l = layout();
    if(on && !l.tile)
      l.dirty = true;
    l.tile = on;
  }

  bool tiling()
  {
    return layout().tile;
  }

  void retile()
  {
    layout().dirty = true;
  }
}// namespace Ravl2::DebugDisplay::Ui
