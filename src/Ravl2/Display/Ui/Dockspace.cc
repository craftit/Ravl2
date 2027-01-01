#include "Ravl2/Display/Ui/Dockspace.hh"
#include "Ravl2/Display/Ui/Scale.hh"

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
    struct Window {
      std::string name;
      DockedKind kind = DockedKind::Channel;
      float aspect = 0.0f;
    };

    struct Layout {
      bool tile = true;
      bool dirty = true;
      std::vector<Window> channels;//!< In the order they appeared.
      bool timeline = false;
      float timelineHeight = 0.0f;
      bool checks = false;
    };

    //! Never destroyed: the display's thread draws until the process ends, after static destructors have run.
    Layout &layout()
    {
      static Layout &l = *new Layout;
      return l;
    }

    constexpr float kControlsWidth = 380.0f;
    constexpr float kTimelineShare = 0.42f;   //!< The most the Timeline takes, and what it takes by default.
    constexpr float kTimelineMinShare = 0.15f;
    constexpr float kPaneExtra = 34.0f;       //!< A picture pane's height over its picture's: its toolbar or caption.
    constexpr float kColumnMin = 0.25f;       //!< The picture column's share of the width beside other windows.
    constexpr float kColumnMax = 0.6f;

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

    //! Dock 'names' into 'node' one after another, down it ('down') or across, each taking its weight's share.
    void stack(ImGuiID node, std::span<const std::string> names, std::span<const float> weights, bool down)
    {
      if(names.empty())
        return;
      if(names.size() == 1) {
        ImGui::DockBuilderDockWindow(names[0].c_str(), node);
        return;
      }
      float total = 0.0f;
      for(float w : weights)
        total += w;
      ImGuiID a = 0;
      ImGuiID b = 0;
      ImGui::DockBuilderSplitNode(node, down ? ImGuiDir_Up : ImGuiDir_Left, std::clamp(weights[0] / total, 0.05f, 0.95f), &a, &b);
      ImGui::DockBuilderDockWindow(names[0].c_str(), a);
      stack(b, names.subspan(1), weights.subspan(1), down);
    }

    //! A picture's shape, width over height; 16:9 when not known yet.
    float shape(const Window &w)
    {
      return w.aspect > 0.01f && std::isfinite(w.aspect) ? w.aspect : 16.0f / 9.0f;
    }

    void build(ImGuiID root, const ImGuiViewport *vp)
    {
      Layout &l = layout();
      ImGui::DockBuilderRemoveNode(root);
      ImGui::DockBuilderAddNode(root, ImGuiDockNodeFlags_DockSpace);
      ImGui::DockBuilderSetNodeSize(root, vp->WorkSize);
      ImGuiID left = 0;
      ImGuiID area = 0;
      const float controlsShare = std::clamp(kControlsWidth * uiScale() / std::max(vp->WorkSize.x, 1.0f), 0.15f, 0.5f);
      ImGui::DockBuilderSplitNode(root, ImGuiDir_Left, controlsShare, &left, &area);
      if(l.checks) {
        // The Checks below the Controls.
        ImGuiID controls = 0;
        ImGuiID checks = 0;
        ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.55f, &checks, &controls);
        ImGui::DockBuilderDockWindow("Checks", checks);
        left = controls;
      }
      ImGui::DockBuilderDockWindow("Controls", left);
      ImVec2 areaSize(vp->WorkSize.x * (1.0f - controlsShare), vp->WorkSize.y);
      if(l.timeline) {
        // As tall as its rows need (within limits), or the default share.
        const float share = l.timelineHeight > 0.0f
                              ? std::clamp(l.timelineHeight / std::max(vp->WorkSize.y, 1.0f), kTimelineMinShare, kTimelineShare)
                              : kTimelineShare;
        ImGuiID bottom = 0;
        ImGuiID top = 0;
        ImGui::DockBuilderSplitNode(area, ImGuiDir_Down, share, &bottom, &top);
        ImGui::DockBuilderDockWindow("Timeline", bottom);
        area = top;
        areaSize.y *= 1.0f - share;
      }

      // Pictures (then camera views) and the rest; a pane's toolbar or caption, at the display's scale.
      const float paneExtra = kPaneExtra * uiScale();
      std::vector<std::string> pictures;
      std::vector<float> aspects;
      std::vector<std::string> others;
      for(DockedKind kind : {DockedKind::Picture, DockedKind::CameraView})
        for(const auto &w : l.channels)
          if(w.kind == kind) {
            pictures.push_back(w.name);
            aspects.push_back(shape(w));
          }
      for(const auto &w : l.channels)
        if(w.kind != DockedKind::Picture && w.kind != DockedKind::CameraView)
          others.push_back(w.name);
      if(pictures.empty()) {
        tile(area, areaSize, others);
        ImGui::DockBuilderFinish(root);
        return;
      }
      // Stacked in a column of width w, the panes are w / aspect + paneExtra high each: the width that fills the
      // height, and the panes' heights at it.
      float inverse = 0.0f;
      float across = 0.0f;
      for(float a : aspects) {
        inverse += 1.0f / a;
        across += a;
      }
      const float n = float(pictures.size());
      const float fill = std::max(1.0f, areaSize.y - n * paneExtra) / inverse;
      if(others.empty()) {
        // Only pictures: a column or a row, whichever shows them larger (by the area of the first).
        const float columnWidth = std::min(areaSize.x, fill);
        const float rowHeight = std::min(areaSize.y - paneExtra, areaSize.x / across);
        const bool column = columnWidth / aspects[0] >= rowHeight;
        std::vector<float> weights;
        for(float a : aspects)
          weights.push_back(column ? columnWidth / a + paneExtra : a);
        stack(area, pictures, weights, column);
        ImGui::DockBuilderFinish(root);
        return;
      }
      const float share = std::clamp(fill / std::max(areaSize.x, 1.0f), kColumnMin, kColumnMax);
      const float width = share * areaSize.x;
      ImGuiID column = 0;
      ImGuiID rest = 0;
      ImGui::DockBuilderSplitNode(area, ImGuiDir_Left, share, &column, &rest);
      std::vector<float> weights;
      for(float a : aspects)
        weights.push_back(width / a + paneExtra);
      stack(column, pictures, weights, true);
      tile(rest, ImVec2(areaSize.x - width, areaSize.y), others);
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

  void noteWindow(const std::string &name, DockedKind kind, float aspect, float height)
  {
    Layout &l = layout();
    if(kind == DockedKind::Timeline) {
      if(!l.timeline || std::abs(height - l.timelineHeight) > 1.0f) {
        l.timeline = true;
        l.timelineHeight = height;
        l.dirty = true;
      }
      return;
    }
    const auto at = std::find_if(l.channels.begin(), l.channels.end(), [&](const Window &w) { return w.name == name; });
    if(at == l.channels.end()) {
      l.channels.push_back(Window {name, kind, aspect});
      l.dirty = true;
    } else if(at->kind != kind || std::abs(aspect - at->aspect) > 0.01f * std::max(aspect, at->aspect)) {
      // Its kind or shape changed (an image's size known, a channel showing something else): placed again.
      at->kind = kind;
      at->aspect = aspect;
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

  void showChecks(bool shown)
  {
    Layout &l = layout();
    if(l.checks != shown) {
      l.checks = shown;
      l.dirty = true;
    }
  }

  void forgetWindows()
  {
    Layout &l = layout();
    l.checks = false;
    l.channels.clear();
    l.timeline = false;
    l.timelineHeight = 0.0f;
    l.dirty = true;
  }
}// namespace Ravl2::DebugDisplay::Ui
