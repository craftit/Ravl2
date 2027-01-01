#include "Ravl2/Display/Ui/ChannelWindows.hh"
#include "Ravl2/Display/Ui/StatusBar.hh"
#include "Ravl2/Display/DebugDisplay.hh"

#if defined(RAVL2_WITH_BGFX)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wgnu-zero-variadic-macro-arguments"
#endif
#include <imgui.h>
#include "Ravl2/Display/ThirdParty/bgfx_imgui/ImGUI/imgui.hh"
#pragma GCC diagnostic pop
#endif

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wgnu-zero-variadic-macro-arguments"
#endif
#include <implot.h>
#pragma GCC diagnostic pop

#include <SDL2/SDL.h>

#include "Ravl2/Display/ISceneNode.hh"
#include "Ravl2/Display/Image2DNode.hh"
#include "Ravl2/Display/Image2DNodeBase.hh"
#include "Ravl2/Display/CompositeNode.hh"
#include "Ravl2/Display/Viewport3DNode.hh"
#include "Ravl2/Display/Ui/Dockspace.hh"
#include "Ravl2/Display/Ui/Scale.hh"
#include "Ravl2/Display/SetMesh3D.hh"
#include <algorithm>
#include <functional>
#include <map>
#include <cmath>
#include <limits>
#include "Ravl2/Types.hh"
#include "Ravl2/Display/Grid3DOverlay.hh"
#include "Ravl2/Display/Polyline2DNode.hh"

namespace Ravl2::DebugDisplay::Ui::ChannelWindows
{
  void drawOverlays(ImDrawList *dl, const std::map<std::string, ChannelState::OverlayLayer> &layers,
                    const std::function<ImVec2(float row, float col)> &toScreen)
  {
    for(const auto &[name, layer] : layers) {
      if(!layer.visible)
        continue;
      const Features2D &f = layer.features;
      const OverlayStyle &s = layer.style;
      const auto colourOf = [&](const std::vector<uint32_t> &colours, const std::vector<uint16_t> &classes, size_t i) {
        if(i < colours.size())
          return colours[i];
        if(i < classes.size() && classes[i] < s.classes.size())
          return s.classes[classes[i]].colour;
        return s.colour;
      };
      const float lineWidth = s.lineWidth * uiScale();
      for(size_t i = 0; i < f.lines.size(); ++i)
        dl->AddLine(toScreen(f.lines[i][0][0], f.lines[i][0][1]), toScreen(f.lines[i][1][0], f.lines[i][1][1]),
                    colourOf(f.lineColours, f.lineClasses, i), lineWidth);
      const float radius = 0.5f * s.pointSize * uiScale();
      for(size_t i = 0; i < f.points.size(); ++i)
        dl->AddCircle(toScreen(f.points[i][0], f.points[i][1]), radius, colourOf(f.pointColours, f.pointClasses, i), 8, 1.5f * uiScale());
    }
  }


  void build(uint16_t fbw, uint16_t fbh,
             ChannelRegistry &channels,
             std::unordered_map<std::string, SDL_FRect> &lastRects,
             std::unordered_map<std::string, SDL_FPoint> &imageOrigins,
             std::unordered_map<std::string, SDL_FRect> &contentRects,
             std::atomic_bool &invalidated,
             std::string &hoveredChannelOut,
             std::string &hoveredImageChannelOut)
  {
    (void)fbw;
    (void)fbh;
    lastRects.clear();
    imageOrigins.clear();
    contentRects.clear();
    hoveredChannelOut.clear();
    hoveredImageChannelOut.clear();
    StatusBar::setHoverInfo({});
    // In headless mode we don't render any UI. Returning early keeps
    // bookkeeping maps cleared so tests can run without a window.
    if(DebugDisplay::isHeadless()) {
      return;
    }
    RenderContext rc {};
    rc.framebufferWidth = fbw;
    rc.framebufferHeight = fbh;
    int windowIndex = 0;
    // The 3D views, by channel, for views of them from a camera (looked up while the registry is locked below).
    std::unordered_map<std::string, Viewport3DNode *> scenes;
    channels.forEachChannel([&](ChannelState &ch) {
      if(auto *vp = dynamic_cast<Viewport3DNode *>(ch.sceneContent.get()))
        scenes.emplace(ch.name, vp);
    });
    channels.forEachChannel([&](ChannelState &ch) {
      // First appearance: beside the Controls panel (10, 10, 360 wide), filling the rest of the work area above the
      // status bar, each later channel cascaded. (They opened at ImGui's default spot, over the Controls panel.)
      {
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        const float left = vp->WorkPos.x + 380.0f + 30.0f * float(windowIndex);
        const float top = vp->WorkPos.y + 10.0f + 30.0f * float(windowIndex);
        ImGui::SetNextWindowPos(ImVec2(left, top), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(std::max(200.0f, vp->WorkPos.x + vp->WorkSize.x - left - 10.0f),
                                        std::max(150.0f, vp->WorkPos.y + vp->WorkSize.y - top - 40.0f)),
                                 ImGuiCond_FirstUseEver);
        ++windowIndex;
      }
      // Tiled into the layout when new; pictures and camera views by their shape.
      {
        DockedKind kind = DockedKind::Channel;
        float aspect = 0.0f;
        if(auto *cv = dynamic_cast<CameraViewNode *>(ch.sceneContent.get())) {
          kind = DockedKind::CameraView;
          aspect = cv->intrinsics.height > 0 ? float(cv->intrinsics.width) / float(cv->intrinsics.height) : 0.0f;
        } else if(ch.viewMode == ViewMode::View2D && ch.sceneContent) {
          const Image2DNodeBase *picture = dynamic_cast<const Image2DNodeBase *>(ch.sceneContent.get());
          if(auto *composite = dynamic_cast<CompositeNode *>(ch.sceneContent.get()); composite != nullptr && composite->childCount() > 0)
            picture = dynamic_cast<const Image2DNodeBase *>(composite->children()[0].get());
          if(picture != nullptr) {
            kind = DockedKind::Picture;
            aspect = picture->height > 0 ? float(picture->width) / float(picture->height) : 0.0f;
          }
        }
        noteWindow(ch.name, kind, aspect);
      }
      // Disable scrollbars to avoid interaction with image pan/zoom.
      // No keyboard navigation either: the arrows and space go to the timeline, not between the toolbar's buttons.
      ImGuiWindowFlags wflags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNavInputs;
      if(!ImGui::Begin(ch.name.c_str(), nullptr, wflags)) {
        ImGui::End();
        return;
      }

      // Compute content rect in screen space for input gating
      const ImVec2 contentMin = ImGui::GetWindowContentRegionMin();
      const ImVec2 contentMax = ImGui::GetWindowContentRegionMax();
      const ImVec2 winPos = ImGui::GetWindowPos();
      const ImVec2 contentMinScreen = ImVec2(winPos.x + contentMin.x, winPos.y + contentMin.y);
      const ImVec2 contentMaxScreen = ImVec2(winPos.x + contentMax.x, winPos.y + contentMax.y);
      // Use the content min as the image origin so translation is relative to the content area
      SDL_FPoint origin {contentMinScreen.x, contentMinScreen.y};
      SDL_FRect cRect {contentMinScreen.x, contentMinScreen.y,
                       contentMaxScreen.x - contentMinScreen.x,
                       contentMaxScreen.y - contentMinScreen.y};
      imageOrigins[ch.name] = origin;
      contentRects[ch.name] = cRect;

      // Optional developer-only view mode selector (hidden by default)
      if(ch.flags.showViewToggle) {
        int viewModeInt = (ch.viewMode == ViewMode::View2D) ? 0 : 1;
        ImGui::Separator();
        ImGui::TextUnformatted("View:");
        ImGui::SameLine();
        bool sel2d = ImGui::RadioButton("2D", viewModeInt == 0);
        ImGui::SameLine();
        bool sel3d = ImGui::RadioButton("3D", viewModeInt == 1);
        if(sel2d) {
          ch.viewMode = ViewMode::View2D;
        }
        if(sel3d) {
          ch.viewMode = ViewMode::View3D;
        }
      }

      const bool enable2D = (ch.viewMode == ViewMode::View2D);
      const bool enable3D = (ch.viewMode == ViewMode::View3D);

      // Auto-focus channel window after receiving first 3D payload
      if(enable3D && ch.flags.wantsFocus3D) {
        ImGui::SetWindowFocus();
        ch.flags.wantsFocus3D = false;
      }

      // If this window (and its children) are hovered, record it as the top-most hovered channel.
      if(ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows)) {
        hoveredChannelOut = ch.name;
      }

      // --- Phase 7: Plot rendering ---
      // If this channel has plot data, render it in the channel window
      // Check if channel has ONLY plot data (no 2D/3D content)
      const bool hasOnlyPlotData = (ch.plotState.has_value() && !ch.plotState->series.empty() && !ch.sceneContent);

      if(auto *cameraViewNode = dynamic_cast<CameraViewNode *>(ch.sceneContent.get())) {
        // Another channel's 3D view, from a pose track's camera at the time, fitted to the window as a picture.
        const CameraIntrinsics &k = cameraViewNode->intrinsics;
        const auto at = scenes.find(cameraViewNode->sceneChannel);
        Viewport3DNode *scene = at == scenes.end() ? nullptr : at->second;
        const PoseTrack3D *track = scene != nullptr ? scene->poseTrack(cameraViewNode->track) : nullptr;
        std::optional<size_t> pose;
        if(scene != nullptr) {
          scene->setTime(channels.timeline.time());
          pose = scene->poseAt(cameraViewNode->track);
        }
        if(scene == nullptr)
          ImGui::TextDisabled("No 3D view in channel '%s'", cameraViewNode->sceneChannel.c_str());
        else if(track == nullptr)
          ImGui::TextDisabled("No pose track '%s' in '%s'", cameraViewNode->track.c_str(), cameraViewNode->sceneChannel.c_str());
        else if(!pose)
          ImGui::TextDisabled("Pose track '%s' has no poses", cameraViewNode->track.c_str());
        else
          ImGui::TextDisabled("From '%s', pose %zu of %zu (%.3f)", cameraViewNode->track.c_str(), *pose + 1, track->times.size(),
                              track->times[*pose]);
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float scale = std::min(avail.x / float(k.width), avail.y / float(k.height));
        if(scene != nullptr && pose && scale > 0.0f) {
          const ImVec2 size(float(k.width) * scale, float(k.height) * scale);
          const ImVec2 cursor = ImGui::GetCursorScreenPos();
          const ImVec2 corner(cursor.x + 0.5f * (avail.x - size.x), cursor.y + 0.5f * (avail.y - size.y));
          bool drawn = false;
#if defined(RAVL2_WITH_BGFX)
          ImGuiIO &io = ImGui::GetIO();
          bool flipY = false;
          const int texW = std::max(1, static_cast<int>(size.x * io.DisplayFramebufferScale.x));
          const int texH = std::max(1, static_cast<int>(size.y * io.DisplayFramebufferScale.y));
          if(auto tex = scene->renderFromPose(cameraViewNode->target, cameraViewNode->track, k, texW, texH, flipY)) {
            ImGui::SetCursorScreenPos(corner);
            ImGui::Image(bgfx::TextureHandle {*tex}, IMGUI_FLAGS_NONE, 0, size, ImVec2(0.0f, flipY ? 1.0f : 0.0f), ImVec2(1.0f, flipY ? 0.0f : 1.0f));
            drawn = true;
            // The layers, on the camera's pixels: (row, col) with centres at whole numbers.
            ImDrawList *dl = ImGui::GetWindowDrawList();
            dl->PushClipRect(corner, ImVec2(corner.x + size.x, corner.y + size.y), true);
            drawOverlays(dl, ch.overlays, [&](float row, float col) { return ImVec2(corner.x + (col + 0.5f) * scale, corner.y + (row + 0.5f) * scale); });
            dl->PopClipRect();
          }
#endif
          if(!drawn)
            ImGui::TextDisabled("%s", scene->notDrawnReason().empty() ? "Not drawn" : scene->notDrawnReason().c_str());
        }
      } else if(hasOnlyPlotData) {
        PlotState &plotState = ch.plotState.value();

        // Toolbar for plot controls
        if(ImGui::Button("Fit")) {
          ImPlot::SetNextAxesToFit();
        }
        ImGui::SameLine();
        ImGui::Checkbox("Follow", &plotState.followMode);
        ImGui::SameLine();
        ImGui::Text("Zoom: Mouse wheel | Pan: Right-click drag");

        // Use full available content area for the plot
        // Note: Use unique ID per channel to maintain separate zoom/pan state
        std::string plotId = "##plot_" + ch.name;
        if(ImPlot::BeginPlot(plotId.c_str(), ImVec2(-1, -1))) {
          ImPlot::SetupAxes(plotState.xAxisLabel.c_str(), plotState.yAxisLabel.c_str());

          // If follow mode is enabled, compute the latest x range and set axis limits
          if(plotState.followMode) {
            // Find the maximum x value across all series
            double maxX = -std::numeric_limits<double>::infinity();
            for(const auto &[name, series] : plotState.series) {
              if(!series.x.empty()) {
                double seriesMaxX = static_cast<double>(series.x.back());
                if(seriesMaxX > maxX) {
                  maxX = seriesMaxX;
                }
              }
            }

            if(std::isfinite(maxX)) {
              // Show a fixed window width of the most recent data
              // Adjust this window size as needed (e.g., last 100 x-units)
              double windowWidth = 100.0;
              double minX = maxX - windowWidth;
              ImPlot::SetupAxisLimits(ImAxis_X1, minX, maxX, ImGuiCond_Always);
            }
          }

          // Check if we should use a specific series as the x-axis
          const SeriesData *xAxisData = nullptr;
          if(!plotState.xAxisSeries.empty()) {
            auto it = plotState.series.find(plotState.xAxisSeries);
            if(it != plotState.series.end() && !it->second.y.empty()) {
              xAxisData = &it->second;
            }
          }

          for(const auto &[name, series] : plotState.series) {
            // Skip the x-axis series from being plotted as a y-series
            if(xAxisData && name == plotState.xAxisSeries) {
              continue;
            }

            if(series.y.empty()) continue;

            const char *label = series.label.empty() ? name.c_str() : series.label.c_str();

            if(xAxisData) {
              // Use the specified series as x-axis
              int size = std::min(static_cast<int>(xAxisData->y.size()), static_cast<int>(series.y.size()));
              if(size > 0) {
                ImPlot::PlotLine(label, xAxisData->y.data(), series.y.data(), size);
              }
            } else {
              // Use the series' own x values (or indices)
              if(series.x.empty()) continue;
              int size = std::min(static_cast<int>(series.x.size()), static_cast<int>(series.y.size()));
              ImPlot::PlotLine(label, series.x.data(), series.y.data(), size);
            }
          }

          ImPlot::EndPlot();
        }
      } else if(enable2D) {
        // Small toolbar: Reset and Fit using the window's content region
        if(ImGui::Button("Reset")) {
          ch.view2D = ScaleTranslate<float, 2>::identity();
          invalidated.store(true, std::memory_order_release);
        }
        ImGui::SameLine();
        bool doFit = ImGui::Button("Fit");
        // The image goes below the toolbar (it was drawn from the top of the content, over the buttons).
        const float toolbarHeight = ImGui::GetCursorScreenPos().y - origin.y;

        if(ch.sceneContent) {
          // Prepare the scene content (could be Image2DNode or CompositeNode)
          ch.sceneContent->prepare(rc);

          // Try to find an Image2DNodeBase to determine dimensions for fit/pan/zoom
          Image2DNodeBase *imageNode = nullptr;
          if(auto *img = dynamic_cast<Image2DNodeBase *>(ch.sceneContent.get())) {
            imageNode = img;
          } else if(auto *composite = dynamic_cast<CompositeNode *>(ch.sceneContent.get())) {
            // If it's a CompositeNode, the base image is typically the first child
            if(composite->childCount() > 0) {
              imageNode = dynamic_cast<Image2DNodeBase *>(composite->children()[0].get());
            }
          }

#if defined(RAVL2_WITH_BGFX)
          if(imageNode && imageNode->width > 0 && imageNode->height > 0 && imageNode->textureHandleIdx != UINT16_MAX) {
            // Fit when asked, once when the channel's first image arrives, and again when the window's size
            // changes while the view is still the last fit's (not zoomed or panned since).
            const float contentW = cRect.w;
            const float contentH = cRect.h - toolbarHeight;
            const auto &last = ch.lastFit2D;
            const bool stillFitted = last && ch.view2D.scaleVector() == last->view.scaleVector() && ch.view2D.translation() == last->view.translation();
            const bool resized = last && (last->width != contentW || last->height != contentH);
            if(doFit || !ch.flags.fitted2D || (stillFitted && resized)) {
              ch.flags.fitted2D = true;
              if(contentW > 1.0f && contentH > 1.0f) {
                const float imgWf = static_cast<float>(imageNode->width);
                const float imgHf = static_cast<float>(imageNode->height);
                const float sFit = std::max(0.0001f, std::min(contentW / imgWf, contentH / imgHf));
                // Set the view outright: scale() multiplies and translate() adds, so a second Fit (or one after
                // zooming) used to compound.
                ch.view2D = ScaleTranslate<float, 2>(toVector<float>(sFit, sFit),
                                                     toVector<float>((contentW - imgWf * sFit) * 0.5f,
                                                                     toolbarHeight + (contentH - imgHf * sFit) * 0.5f));
                ch.lastFit2D = ChannelState::Fit2D {ch.view2D, contentW, contentH};
                invalidated.store(true, std::memory_order_release);
              }
            }
            bgfx::TextureHandle thdl {imageNode->textureHandleIdx};
            const float sx = ch.view2D.scaleVector()[0];
            const float sy = ch.view2D.scaleVector()[1];
            const float tx = ch.view2D.translation()[0];
            const float ty = ch.view2D.translation()[1];
            // Compute position in screen space anchored at the content origin
            ImVec2 pos = ImVec2(origin.x + tx, origin.y + ty);
            ImVec2 size = ImVec2(static_cast<float>(imageNode->width) * sx, static_cast<float>(imageNode->height) * sy);
            // Set cursor to the computed position and draw
            ImGui::SetCursorScreenPos(pos);
            ImGui::Image(thdl, size);
            // Record the full image rect (screen space)
            SDL_FRect imgRect {pos.x, pos.y, size.x, size.y};
            lastRects[ch.name] = imgRect;
            // If the drawn image item is hovered, remember this channel as the top-most hovered image
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
              hoveredImageChannelOut = ch.name;

              // Display pixel information tooltip
              // Note: We do this inline instead of using PixelInspector2D to avoid deadlock
              // (we're already inside forEachChannel which holds the registry lock)
              if(ch.sceneContent && ch.sceneContent->supportsPixelQuery()) {
                ImGuiIO &io = ImGui::GetIO();
                const float fx = io.MousePos.x;
                const float fy = io.MousePos.y;

                // Map mouse to image pixel using image origin + view2D transform (reuse sx,sy,tx,ty from above)
                const float denomX = (sx != 0.0f) ? sx : 1.0f;
                const float denomY = (sy != 0.0f) ? sy : 1.0f;
                const int ix = static_cast<int>(std::floor((fx - (origin.x + tx)) / denomX));
                const int iy = static_cast<int>(std::floor((fy - (origin.y + ty)) / denomY));

                // Query pixel information
                PixelQueryResult queryResult = ch.sceneContent->queryPixelInfo(ix, iy);
                if(queryResult.valid) {
                  std::string status = ch.name + "   " + queryResult.coordinateText + "   " + queryResult.valueText;
                  if(queryResult.extraInfo)
                    status += "   " + *queryResult.extraInfo;
                  StatusBar::setHoverInfo(std::move(status));
                  ImGui::BeginTooltip();
                  ImGui::Text("%s", queryResult.coordinateText.c_str());
                  ImGui::Text("%s", queryResult.valueText.c_str());
                  if(queryResult.extraInfo) {
                    ImGui::Separator();
                    ImGui::Text("%s", queryResult.extraInfo->c_str());
                  }
                  ImGui::EndTooltip();
                }
              }
            }
          }

          // Populate RenderContext with overlay rendering information
          rc.imguiDrawList = ImGui::GetWindowDrawList();
          rc.origin = origin;
          rc.view2D = ch.view2D;
          rc.firstPixel = imageNode ? SDL_FPoint {float(imageNode->originCol), float(imageNode->originRow)} : SDL_FPoint {0.f, 0.f};

          // Render the scene content (includes overlays if using CompositeNode)
          ch.sceneContent->render(rc);
          // The layers, on the image's pixels as it's zoomed and panned.
          drawOverlays(rc.imguiDrawList, ch.overlays, [&](float row, float col) {
            const SDL_FPoint p = imageToScreen(rc.origin, rc.view2D, SDL_FPoint {col, row}, rc.firstPixel);
            return ImVec2(p.x, p.y);
          });
#endif
        }
      }

      // --- Phase 6a: 3D Viewport scaffolding with OrbitCamera input mapping ---
      if(enable3D) {
        // The channel's 3D view, made (replacing 2D content and any volume) if it hasn't one.
        Viewport3DNode *vp3d = &viewport3D(ch);
        vp3d->setTime(channels.timeline.time());// for things that follow the time

        // Full-window 3D viewport child (fills content region)
        ImGui::BeginChild("##3d_view", ImVec2(0, 0), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        // Compute the child rect in screen space
        const ImVec2 childPos = ImGui::GetWindowPos();
        const ImVec2 childSize = ImGui::GetWindowSize();
        vp3d->setViewportRect(static_cast<int>(childPos.x), static_cast<int>(childPos.y),
                              static_cast<int>(childSize.x), static_cast<int>(childSize.y));

        // The scene, drawn by bgfx into a texture at the display's own resolution, shown as an image.
        ImGuiIO &io = ImGui::GetIO();
        bool imageHovered = false;
        bool drawn = false;
#if defined(RAVL2_WITH_BGFX)
        {
          bool flipY = false;
          const int texW = static_cast<int>(childSize.x * io.DisplayFramebufferScale.x);
          const int texH = static_cast<int>(childSize.y * io.DisplayFramebufferScale.y);
          if(auto tex = vp3d->renderToTexture(texW, texH, flipY)) {
            ImGui::SetCursorScreenPos(childPos);
            // Opaque: what the view wrote to alpha (a translucent mesh colour) isn't a hole in the window.
            ImGui::Image(bgfx::TextureHandle {*tex}, IMGUI_FLAGS_NONE, 0, childSize, ImVec2(0.0f, flipY ? 1.0f : 0.0f), ImVec2(1.0f, flipY ? 0.0f : 1.0f));
            imageHovered = ImGui::IsItemHovered();
            drawn = true;
          }
        }
#endif
        if(!drawn) {
          // No 3D shaders: the grid alone, projected on the CPU.
          ImDrawList *dl = ImGui::GetWindowDrawList();
          if(dl) {
            Render3D::drawGridImGui(vp3d->camera, vp3d->rect, dl, vp3d->gridCellSize, vp3d->gridHalfCells);
          }
          if(!vp3d->notDrawnReason().empty()) {
            ImGui::SetCursorScreenPos(ImVec2(childPos.x + 8.0f, childPos.y + 60.0f));
            ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.0f, 1.0f), "%s", vp3d->notDrawnReason().c_str());
          }
          imageHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_NoPopupHierarchy);
        }

        // Small toolbar row inside the 3D view (top-left)
        ImGui::SetCursorScreenPos(ImVec2(childPos.x + 8.0f, childPos.y + 8.0f));
        if(ImGui::Button("Reset")) {
          vp3d->camera.reset();
          invalidated.store(true, std::memory_order_release);
        }
        ImGui::SameLine();
        if(ImGui::Button("Fit")) {
          vp3d->fitCamera();
          invalidated.store(true, std::memory_order_release);
        }
        if(vp3d->hasTimeWindow()) {
          // Only what's drawn near the time (a timed mesh or points can be a speck in the whole).
          ImGui::SameLine();
          if(ImGui::Button("Fit shown")) {
            vp3d->fitShown();
            invalidated.store(true, std::memory_order_release);
          }
        }
        // The hints, and what isn't drawn (so nothing is hidden without saying), wrapped to the view's width.
        ImGui::SameLine();
        // (The wrap position is in the window's coordinates.)
        const float wrapAt = std::max(childPos.x + 50.0f, childPos.x + childSize.x - 8.0f) - ImGui::GetWindowPos().x;
        ImGui::PushTextWrapPos(wrapAt);
        // Each on a dark backing, drawn under it (draw list channel 0), so it reads over the scene.
        ImDrawList *textList = ImGui::GetWindowDrawList();
        textList->ChannelsSplit(2);
        textList->ChannelsSetCurrent(1);
        std::vector<std::pair<ImVec2, ImVec2>> backings;
        const auto backed = [&]() { backings.emplace_back(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()); };
        ImGui::TextDisabled("drag: orbit   right, middle or shift drag: pan   scroll: zoom");
        backed();
        ImGui::SetCursorScreenPos(ImVec2(childPos.x + 8.0f, ImGui::GetCursorScreenPos().y));
        for(const auto &note : vp3d->notes()) {
          ImGui::TextColored(ImVec4(0.75f, 0.75f, 0.8f, 1.0f), "%s", note.c_str());
          backed();
        }
        textList->ChannelsSetCurrent(0);
        for(const auto &[lo, hi] : backings)
          textList->AddRectFilled(ImVec2(lo.x - 3.0f, lo.y - 1.0f), ImVec2(hi.x + 3.0f, hi.y + 1.0f), IM_COL32(20, 22, 26, 190), 3.0f);
        textList->ChannelsMerge();
        ImGui::PopTextWrapPos();

        // The view takes the mouse with an invisible button under the toolbar: a drag that starts on it belongs to it,
        // and keeps going outside the view. (A click on a window's background makes the window's move the active
        // item, even with windows moved from their title bars only, so a drag on the image alone was never seen.)
        (void)imageHovered;
        const float toolbarHeight = ImGui::GetFrameHeightWithSpacing() + 8.0f * uiScale();
        ImGui::SetCursorScreenPos(ImVec2(childPos.x, childPos.y + toolbarHeight));
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("##3d_input", ImVec2(childSize.x, std::max(1.0f, childSize.y - toolbarHeight)),
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        bool changed = false;
        if(ImGui::IsItemActive() && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
          const bool pan = io.MouseDown[ImGuiMouseButton_Right] || io.MouseDown[ImGuiMouseButton_Middle] || io.KeyShift;
          if(pan) {
            const float panScale = 0.002f * vp3d->camera.distance;
            vp3d->camera.pan(-io.MouseDelta.x * panScale, io.MouseDelta.y * panScale);
          } else if(io.MouseDown[ImGuiMouseButton_Left]) {
            const float sensitivity = 0.005f;// radians per pixel
            vp3d->camera.orbit(-io.MouseDelta.x * sensitivity, -io.MouseDelta.y * sensitivity);
          }
          changed = true;
        }
        // A camera's path picked: hovering says the time there, a click (not a drag) goes to it.
        if(ImGui::IsItemHovered() || ImGui::IsItemDeactivated()) {
          const ImVec2 mouse = ImGui::GetMousePos();
          if(const auto pick = vp3d->pickPath(mouse.x - childPos.x, mouse.y - childPos.y, 8.0f * uiScale())) {
            const bool clicked = ImGui::IsItemDeactivated() && ImGui::IsMouseReleased(ImGuiMouseButton_Left)
                                 && io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < 16.0f;
            if(clicked) {
              channels.timeline.setTime(pick->time);
              vp3d->setTime(pick->time);
              invalidated.store(true, std::memory_order_release);
            } else if(!ImGui::IsItemActive()) {
              // Where a click would go: a ring on the path, and its time.
              ImDrawList *dl = ImGui::GetWindowDrawList();
              const ImVec2 ring(childPos.x + pick->pixel.x(), childPos.y + pick->pixel.y());
              const float r = 6.0f * uiScale();
              dl->AddCircle(ring, r, IM_COL32(0, 0, 0, 200), 16, 4.0f * uiScale());
              dl->AddCircle(ring, r, IM_COL32(255, 255, 255, 255), 16, 2.0f * uiScale());
              if(pick->passes > 1)
                ImGui::SetTooltip("%s: %.3f (click to go there; of %zu passes here, the nearest the time)", pick->track.c_str(), pick->time, pick->passes);
              else
                ImGui::SetTooltip("%s: %.3f (click to go there)", pick->track.c_str(), pick->time);
            }
          }
        }
        // Dolly: scroll (a wheel, or two fingers on a trackpad), a tenth of the way to the target a step; up moves in.
        if(ImGui::IsItemHovered() && io.MouseWheel != 0.0f) {
          vp3d->camera.dolly(io.MouseWheel * 0.1f * vp3d->camera.distance);
          changed = true;
        }
        if(changed)
          invalidated.store(true, std::memory_order_release);

        ImGui::EndChild();
      }

      ImGui::End();
    });
  }

}// namespace Ravl2::DebugDisplay::Ui::ChannelWindows
