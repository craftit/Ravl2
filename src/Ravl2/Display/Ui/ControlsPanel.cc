#include "Ravl2/Display/Ui/ControlsPanel.hh"
#include "Ravl2/Display/Ui/Dockspace.hh"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>
#include <fmt/format.h>
#include <spdlog/spdlog.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wgnu-zero-variadic-macro-arguments"
#endif
#include <imgui.h>
#pragma GCC diagnostic pop

#include "Ravl2/Display/Normalization.hh"
#include "Ravl2/Display/SetNormalization2D.hh"
#include "Ravl2/Display/SetVolume3D.hh"
#include "Ravl2/Display/SetMesh3D.hh"
#include "Ravl2/Display/Viewport3DNode.hh"
#include "Ravl2/Display/Image2DNode.hh"

namespace Ravl2::DebugDisplay::Ui
{

  void buildControlsPanel(float fbw, float fbh,
                          ChannelRegistry &channels,
                          const std::function<void(std::shared_ptr<IRenderCommand>)> &enqueueCmd,
                          std::atomic_bool &invalidated,
                          float zoomMin,
                          float zoomMax)
  {
    (void)fbw;
    (void)fbh;
    // The layout: windows tiled into one (the default), or left where they're put.
    bool tile = tiling();
    if(ImGui::Checkbox("Tile windows", &tile)) {
      setTiling(tile);
      invalidated.store(true, std::memory_order_release);
    }
    ImGui::SameLine();
    if(ImGui::Button("Tile now")) {
      setTiling(true);
      retile();
      invalidated.store(true, std::memory_order_release);
    }

    // Collect channel names for selection
    static int selectedChannel = 0;
    std::vector<std::string> chNames;
    channels.forEachChannel([&](ChannelState &ch) { chNames.push_back(ch.name); });
    if(selectedChannel >= static_cast<int>(chNames.size())) {
      selectedChannel = chNames.empty() ? 0 : (static_cast<int>(chNames.size()) - 1);
    }

    // Channel selector
    if(!chNames.empty()) {
      const char *current = chNames[static_cast<size_t>(selectedChannel)].c_str();
      if(ImGui::BeginCombo("Channel", current)) {
        for(int i = 0; i < static_cast<int>(chNames.size()); ++i) {
          bool isSelected = (selectedChannel == i);
          if(ImGui::Selectable(chNames[static_cast<size_t>(i)].c_str(), isSelected)) {
            selectedChannel = i;
          }
          if(isSelected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
      }
    } else {
      ImGui::TextUnformatted("No channels");
    }

    // Fetch the selected channel state for editing
    if(!chNames.empty()) {
      const std::string &selName = chNames[static_cast<size_t>(selectedChannel)];
      auto &ch = channels.getOrCreateChannel(selName);

      if(ch.viewMode == ViewMode::View3D) {
        // A 3D view: what it shows, and fitting the camera to it. The 2D controls below don't apply.
        ImGui::SeparatorText("3D view");
        if(auto *vp3d = dynamic_cast<Viewport3DNode *>(ch.sceneContent.get())) {
          // Each item with a box to show or hide it.
          for(const auto &[name, item] : vp3d->items()) {
            const char *kind = item.textured() ? "textured triangles" : (item.kind == Scene3DItem::Kind::Triangles ? "triangles" : (item.kind == Scene3DItem::Kind::Points ? "points" : "lines"));
            const size_t count = item.textured() ? item.positions.size() / 3 : (item.kind == Scene3DItem::Kind::Triangles ? item.indices.size() / 3 : (item.kind == Scene3DItem::Kind::Lines ? item.indices.size() / 2 : item.positions.size()));
            bool shown = vp3d->visible(name);
            const std::string label = fmt::format("{}: {} {}, {} vertices##item_{}", name, count, kind, item.positions.size(), name);
            if(ImGui::Checkbox(label.c_str(), &shown)) {
              vp3d->setVisible(name, shown);
              invalidated.store(true, std::memory_order_release);
            }
            if(item.kind == Scene3DItem::Kind::Points) {
              // Their size in pixels.
              float size = item.pointSize;
              ImGui::Indent();
              const std::string sizeLabel = fmt::format("px##size_{}", name);
              if(ImGui::SliderFloat(sizeLabel.c_str(), &size, 1.0f, 16.0f, "%.0f")) {
                vp3d->setPointSize(name, std::round(size));
                invalidated.store(true, std::memory_order_release);
              }
              ImGui::Unindent();
            }
            if(!item.times.empty()) {
              ImGui::Indent();
              {
                // How far either side of the current time they're shown: at the right end, all. (A textured
                // mesh's times are sorted within each texture's faces, so not end to end.)
                const auto [lo, hi] = std::ranges::minmax_element(item.times);
                const double span = std::max(*hi - *lo, 1e-9);
                const bool all = std::isinf(item.timeWindow) || item.timeWindow >= span;
                float window = all ? float(span) : float(item.timeWindow);
                const std::string windowLabel = fmt::format("+/- time##window_{}", name);
                if(ImGui::SliderFloat(windowLabel.c_str(), &window, float(span) / 1000.0f, float(span), all ? "all" : "%.3g",
                                      ImGuiSliderFlags_Logarithmic)) {
                  vp3d->setTimeWindow(name, window >= float(span) ? std::numeric_limits<double>::infinity() : double(window));
                  invalidated.store(true, std::memory_order_release);
                }
              }
              ImGui::Unindent();
            }
          }
          // Which way is up.
          const UpAxis ups[] = {UpAxis::PlusY, UpAxis::MinusY, UpAxis::PlusZ, UpAxis::MinusZ};
          if(ImGui::BeginCombo("Up", toString(vp3d->up()))) {
            for(UpAxis u : ups) {
              if(ImGui::Selectable(toString(u), u == vp3d->up())) {
                vp3d->setUp(u);
                invalidated.store(true, std::memory_order_release);
              }
            }
            ImGui::EndCombo();
          }
          if(const auto box = vp3d->bounds()) {
            ImGui::Text("x %.4g to %.4g", double(box->min(0)), double(box->max(0)));
            ImGui::Text("y %.4g to %.4g", double(box->min(1)), double(box->max(1)));
            ImGui::Text("z %.4g to %.4g", double(box->min(2)), double(box->max(2)));
          }
          ImGui::Text("Grid: cells of %.4g", double(vp3d->gridCellSize));
          if(ImGui::Button("Fit view")) {
            enqueueCmd(std::make_shared<FitView3D>(selName));
            invalidated.store(true, std::memory_order_release);
          }
        }
        return;
      }

      if(!ch.overlays.empty()) {
        // Each layer with a box to show or hide it, what it has, and its classes' colours.
        ImGui::SeparatorText("Layers");
        for(auto &[name, layer] : ch.overlays) {
          const std::string frame = layer.frame ? fmt::format(", frame {}", *layer.frame) : std::string();
          const std::string label = fmt::format("{}: {} points, {} lines{}##layer_{}", name, layer.features.points.size(),
                                                layer.features.lines.size(), frame, name);
          if(ImGui::Checkbox(label.c_str(), &layer.visible))
            invalidated.store(true, std::memory_order_release);
          for(const auto &cls : layer.style.classes) {
            ImGui::Indent();
            ImGui::ColorButton(fmt::format("##{}_{}", name, cls.name).c_str(), ImGui::ColorConvertU32ToFloat4(cls.colour),
                               ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker, ImVec2(ImGui::GetFontSize(), ImGui::GetFontSize()));
            ImGui::SameLine();
            ImGui::TextUnformatted(cls.name.c_str());
            ImGui::Unindent();
          }
        }
      }

      ImGui::SeparatorText("View");
      // Uniform scale control mapped to both axes
      float sx = ch.view2D.scaleVector()[0];
      float sy = ch.view2D.scaleVector()[1];
      float scaleUniform = (sx + sy) * 0.5f;
      if(ImGui::SliderFloat("Scale", &scaleUniform, zoomMin, std::min(10.0f, zoomMax), "%.3f", ImGuiSliderFlags_Logarithmic)) {
        auto v = ch.view2D.scaleVector();
        v[0] = scaleUniform;
        v[1] = scaleUniform;
        ch.view2D.scale(v);
        invalidated.store(true, std::memory_order_release);
      }
      auto t = ch.view2D.translation();
      float tx = t[0];
      float ty = t[1];
      if(ImGui::DragFloat("Translate X", &tx, 1.0f)) {
        t[0] = tx;
        ch.view2D.translate(t);
        invalidated.store(true, std::memory_order_release);
      }
      if(ImGui::DragFloat("Translate Y", &ty, 1.0f)) {
        t[1] = ty;
        ch.view2D.translate(t);
        invalidated.store(true, std::memory_order_release);
      }

      ImGui::SameLine();
      if(ImGui::Button("Reset View")) {
        ch.view2D = ScaleTranslate<float, 2>::identity();
        invalidated.store(true, std::memory_order_release);
      }
      // Fit-To-Window moved to per-channel window toolbar for correct content-based sizing.

      if(ch.volume && !ch.volume->voxels.range().empty()) {
        // Which slice of the volume is shown: across an axis, and where along it.
        ImGui::SeparatorText("Volume");
        const IndexRange<3> &range = ch.volume->voxels.range();
        int axis = int(ch.volume->axis);
        int index = ch.volume->index;
        const char *axisNames[] = {"Across i (axis 0)", "Across j (axis 1)", "Across k (axis 2)"};
        bool changed = false;
        if(ImGui::Combo("Axis", &axis, axisNames, 3)) {
          index = (range[unsigned(axis)].min() + range[unsigned(axis)].max()) / 2;
          changed = true;
        }
        // Narrower than the other controls, to leave room for the step buttons beside it.
        const ImGuiStyle &style = ImGui::GetStyle();
        ImGui::SetNextItemWidth(std::max(40.0f, ImGui::CalcItemWidth() - 2 * (ImGui::GetFrameHeight() + style.ItemInnerSpacing.x)));
        if(ImGui::SliderInt("##slice", &index, range[unsigned(axis)].min(), range[unsigned(axis)].max()))
          changed = true;
        ImGui::SameLine(0, style.ItemInnerSpacing.x);
        if(ImGui::ArrowButton("##slicedown", ImGuiDir_Left)) {
          index--;
          changed = true;
        }
        ImGui::SameLine(0, style.ItemInnerSpacing.x);
        if(ImGui::ArrowButton("##sliceup", ImGuiDir_Right)) {
          index++;
          changed = true;
        }
        ImGui::SameLine(0, style.ItemInnerSpacing.x);
        ImGui::TextUnformatted("Slice");
        ImGui::Text("Values %.4g to %.4g; NaN in magenta", double(ch.volume->minValue), double(ch.volume->maxValue));
        if(changed) {
          enqueueCmd(std::make_shared<SetVolumeSlice>(selName, unsigned(axis), index));
          invalidated.store(true, std::memory_order_release);
        }
      }

      ImGui::SeparatorText("Normalization");
      NormalizationSettings ns = ch.norm;// edit copy to avoid partial writes
      int pol = 0;
      switch(ns.policy) {
        case NormalizationPolicy::Auto: pol = 0; break;
        case NormalizationPolicy::Fixed: pol = 1; break;
        case NormalizationPolicy::Percentile: pol = 2; break;
      }
      const char *polNames[] = {"Auto", "Fixed", "Percentile"};
      if(ImGui::Combo("Policy", &pol, polNames, 3)) {
        ns.policy = pol == 0 ? NormalizationPolicy::Auto : (pol == 1 ? NormalizationPolicy::Fixed : NormalizationPolicy::Percentile);
      }
      if(ns.policy == NormalizationPolicy::Fixed) {
        ImGui::DragFloat("Min", &ns.minVal, 0.01f);
        ImGui::DragFloat("Max", &ns.maxVal, 0.01f);
        if(ns.maxVal <= ns.minVal) ns.maxVal = ns.minVal + 1.0f;
      } else if(ns.policy == NormalizationPolicy::Percentile) {
        ImGui::DragFloat("Low %", &ns.lowPct, 0.1f, 0.0f, 100.0f);
        ImGui::DragFloat("High %", &ns.highPct, 0.1f, 0.0f, 100.0f);
        if(ns.highPct < ns.lowPct) std::swap(ns.lowPct, ns.highPct);
      }
      if(ImGui::Button("Apply Normalization")) {
        enqueueCmd(std::make_shared<SetNormalization2D>(selName, ns));
        invalidated.store(true, std::memory_order_release);
      }
    }
  }

}// namespace Ravl2::DebugDisplay::Ui
