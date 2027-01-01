#include "Ravl2/Display/Ui/Timeline.hh"

#include <algorithm>
#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include <fmt/format.h>
#include <imgui.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#include <imgui_internal.h>
#pragma GCC diagnostic pop
#include <implot.h>

#include "Ravl2/Display/TimelineState.hh"
#include "Ravl2/Display/Ui/Scale.hh"
#include "Ravl2/Display/Ui/Dockspace.hh"

namespace Ravl2::DebugDisplay::Ui::Timeline
{
  namespace
  {
    const ImVec4 kCursor(1.0f, 0.82f, 0.25f, 1.0f);
    const ImVec4 kWarning(1.0f, 0.55f, 0.1f, 1.0f);
    const ImVec4 kEvent(0.45f, 0.75f, 1.0f, 1.0f);
    const ImVec4 kLimit(1.0f, 0.55f, 0.1f, 0.35f);
    const ImVec4 kMissing(0.75f, 0.75f, 0.8f, 1.0f);

    //! Where labels inside a row may start: after the row's name, drawn in its top left corner.
    float labelsFrom(const TimelineRow &row)
    {
      return ImPlot::GetPlotPos().x + ImGui::CalcTextSize(row.name.c_str()).x + 12.0f;
    }

    //! Where a row has nothing (missing values, gaps between spans): a grey band, named where there's room.
    void drawMissing(const TimelineRow &row, const char *name)
    {
      const auto stretches = row.missingStretches();
      if(stretches.empty())
        return;
      ImDrawList *dl = ImPlot::GetPlotDrawList();
      ImPlot::PushPlotClipRect();
      const ImVec2 textSize = ImGui::CalcTextSize(name);
      for(const auto &[from, to] : stretches) {
        const ImVec2 a = ImPlot::PlotToPixels(from, ImPlot::GetPlotLimits().Y.Max);
        ImVec2 b = ImPlot::PlotToPixels(to, ImPlot::GetPlotLimits().Y.Min);
        b.x = std::max(b.x, a.x + 2.0f);// a single missing sample still shows
        dl->AddRectFilled(a, b, IM_COL32(150, 150, 165, 60));
        dl->AddRect(a, b, IM_COL32(150, 150, 165, 140));
        const float x = std::max(a.x + 3.0f, labelsFrom(row));
        if(b.x - x > textSize.x + 3.0f)
          dl->AddText(ImVec2(x, b.y - textSize.y - 1.0f), ImGui::GetColorU32(kMissing), name);
      }
      ImPlot::PopPlotClipRect();
    }

    //! A span's colour, by its name, so each name keeps one.
    ImU32 spanColour(const std::string &name)
    {
      static constexpr std::array<ImU32, 8> palette = {IM_COL32(76, 114, 176, 200), IM_COL32(221, 132, 82, 200), IM_COL32(85, 168, 104, 200), IM_COL32(196, 78, 82, 200),
                                                       IM_COL32(129, 114, 179, 200), IM_COL32(147, 120, 96, 200), IM_COL32(218, 139, 195, 200), IM_COL32(140, 140, 140, 200)};
      return palette[std::hash<std::string> {}(name) % palette.size()];
    }

    void drawValues(const TimelineRow &row)
    {
      const int n = int(row.times.size());
      ImPlotSpec line;
      line.LineColor = ImVec4(0.8f, 0.8f, 0.85f, 1.0f);
      // The line in runs between missing values, so it doesn't join across them.
      for(int i = 0; i < n;) {
        if(row.missing(size_t(i))) {
          ++i;
          continue;
        }
        int j = i;
        while(j < n && !row.missing(size_t(j)))
          ++j;
        ImPlot::PlotLine("##values", row.times.data() + i, row.values.data() + i, j - i, line);
        i = j;
      }
      drawMissing(row, "missing");
      // The limits, faint, and the values outside them in the warning colour.
      std::vector<double> limits;
      if(row.min)
        limits.push_back(*row.min);
      if(row.max)
        limits.push_back(*row.max);
      if(!limits.empty()) {
        ImPlotSpec lim;
        lim.LineColor = kLimit;
        lim.Flags = ImPlotInfLinesFlags_Horizontal;
        ImPlot::PlotInfLines("##limits", limits.data(), int(limits.size()), lim);
        std::vector<double> xs;
        std::vector<double> ys;
        for(size_t i = 0; i < row.values.size(); ++i)
          if(row.outside(i)) {
            xs.push_back(row.times[i]);
            ys.push_back(row.values[i]);
          }
        ImPlotSpec bad;
        bad.Marker = ImPlotMarker_Circle;
        bad.MarkerSize = 2.5f;
        bad.MarkerFillColor = kWarning;
        bad.MarkerLineColor = kWarning;
        ImPlot::PlotScatter("##outside", xs.data(), ys.data(), int(xs.size()), bad);
      }
    }

    void drawSpans(const TimelineRow &row)
    {
      ImDrawList *dl = ImPlot::GetPlotDrawList();
      ImPlot::PushPlotClipRect();
      for(size_t i = 0; i < row.times.size(); ++i) {
        const ImVec2 a = ImPlot::PlotToPixels(row.times[i], 1.0);
        const ImVec2 b = ImPlot::PlotToPixels(row.ends[i], 0.0);
        const std::string &name = row.labels.empty() ? row.name : row.labels[i];
        dl->AddRectFilled(a, b, spanColour(name));
        const ImVec2 size = ImGui::CalcTextSize(name.c_str());
        const float x = std::max(a.x + 3.0f, labelsFrom(row));
        if(b.x - x > size.x + 3.0f)
          dl->AddText(ImVec2(x, (a.y + b.y - size.y) * 0.5f), IM_COL32_WHITE, name.c_str());
      }
      ImPlot::PopPlotClipRect();
      drawMissing(row, "none");
    }

    void drawEvents(const TimelineRow &row)
    {
      ImPlotSpec spec;
      spec.LineColor = kEvent;
      ImPlot::PlotInfLines("##events", row.times.data(), int(row.times.size()), spec);
      if(row.labels.empty())
        return;
      // Names where there's room: not within a label's width of the last drawn.
      ImDrawList *dl = ImPlot::GetPlotDrawList();
      ImPlot::PushPlotClipRect();
      float lastEnd = -1e30f;
      for(size_t i = 0; i < row.times.size(); ++i) {
        const ImVec2 at = ImPlot::PlotToPixels(row.times[i], 0.5);
        const ImVec2 size = ImGui::CalcTextSize(row.labels[i].c_str());
        if(at.x + 3.0f < lastEnd)
          continue;
        dl->AddText(ImVec2(at.x + 3.0f, at.y - size.y * 0.5f), ImGui::GetColorU32(kEvent), row.labels[i].c_str());
        lastEnd = at.x + 3.0f + size.x + 8.0f;
      }
      ImPlot::PopPlotClipRect();
    }
  }// namespace

  namespace
  {
    //! A row's height: values need room for a curve, spans and events a band; the last has the time axis.
    float rowHeight(bool values, bool last)
    {
      return ((values ? 56.0f : 32.0f) + (last ? 24.0f : 0.0f)) * uiScale();
    }
  }// namespace

  bool takesTimelineKeys()
  {
    const ImGuiIO &io = ImGui::GetIO();
    if(io.WantTextInput || ImGui::GetActiveID() != 0 || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
      return false;
    const ImGuiWindow *focused = ImGui::GetCurrentContext()->NavWindow;
    return focused == nullptr || std::string_view(focused->RootWindow->Name) != "Controls";
  }

  void build(TimelineState &timeline, View &view, float fbw, float fbh, std::atomic_bool &invalidated)
  {
    if(timeline.empty())
      return;
    ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0.0f, fbh * 0.66f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(fbw, fbh * 0.3f), ImGuiCond_FirstUseEver);
    {
      // Along the bottom of the tiled layout, as tall as its rows (as drawn below), the toolbar and the padding.
      const ImGuiStyle &style = ImGui::GetStyle();
      float wanted = ImGui::GetFrameHeightWithSpacing() + 2.0f * style.WindowPadding.y + 8.0f;
      const auto &rows = timeline.rows();
      for(size_t i = 0; i < rows.size(); ++i)
        wanted += rowHeight(rows[i].kind == TimelineRow::Kind::Values, i + 1 == rows.size()) + style.ItemSpacing.y;
      noteWindow("Timeline", DockedKind::Timeline, 0.0f, wanted);
    }
    // No keyboard navigation in it: the arrows and space step and play (below), not move between its buttons.
    const bool open = ImGui::Begin("Timeline", nullptr, ImGuiWindowFlags_NoNavInputs);
    const double before = timeline.time();
    const bool wasPlaying = timeline.playing();
    if(open) {
      const auto [lo, hi] = timeline.range();
      if(view.fit || !(view.start < view.end)) {
        view.start = lo;
        view.end = hi;
        view.fit = false;
      }

      // Buttons: to the start, a step back, play, a step on, to the end; the speed, the time, and fitting.
      if(ImGui::Button("|<"))
        timeline.setTime(lo);
      ImGui::SameLine();
      if(ImGui::Button("<"))
        timeline.step(-1);
      ImGui::SameLine();
      if(ImGui::Button(timeline.playing() ? "Pause" : "Play"))
        timeline.setPlaying(!timeline.playing());
      ImGui::SameLine();
      if(ImGui::Button(">"))
        timeline.step(1);
      ImGui::SameLine();
      if(ImGui::Button(">|"))
        timeline.setTime(hi);
      ImGui::SameLine();
      static constexpr std::array<double, 7> speeds = {0.1, 0.25, 0.5, 1.0, 2.0, 4.0, 10.0};
      ImGui::SetNextItemWidth(ImGui::CalcTextSize("0.25x").x + ImGui::GetFrameHeight() + 2.0f * ImGui::GetStyle().FramePadding.x);
      const std::string speedText = std::to_string(timeline.speed).substr(0, 4) + "x";
      if(ImGui::BeginCombo("##speed", speedText.c_str())) {
        for(double s : speeds) {
          const std::string label = std::to_string(s).substr(0, 4) + "x";
          if(ImGui::Selectable(label.c_str(), s == timeline.speed))
            timeline.speed = s;
        }
        ImGui::EndCombo();
      }
      ImGui::SameLine();
      ImGui::Text("t = %.3f", timeline.time());
      ImGui::SameLine();
      if(ImGui::Button("Fit"))
        view.fit = true;
      ImGui::SameLine();
      ImGui::TextDisabled("drag or click: set the time   arrows: step   space: play   wheel: zoom");


      // The rows, on one time axis, and the readout beside them.
      const float readoutWidth = 240.0f * uiScale();
      const ImVec2 avail = ImGui::GetContentRegionAvail();
      ImGui::BeginChild("##rows", ImVec2(std::max(100.0f, avail.x - readoutWidth), 0.0f));
      const auto &rows = timeline.rows();
      // The rows' plot areas share a left edge (labels of different widths moved them), so times line up.
      const bool aligned = ImPlot::BeginAlignedPlots("##rowsAligned");
      for(size_t i = 0; i < rows.size(); ++i) {
        const TimelineRow &row = rows[i];
        const bool values = row.kind == TimelineRow::Kind::Values;
        const bool last = i + 1 == rows.size();
        // Values need room for a curve; spans and events, a band.
        const float height = rowHeight(values, last);
        ImGui::PushID(int(i));
        if(ImPlot::BeginPlot("##row", ImVec2(-1.0f, height), ImPlotFlags_CanvasOnly)) {
          const ImPlotAxisFlags xFlags = last ? ImPlotAxisFlags_None : ImPlotAxisFlags_NoTickLabels;
          const ImPlotAxisFlags yFlags = values ? ImPlotAxisFlags_AutoFit : (ImPlotAxisFlags_NoTickLabels | ImPlotAxisFlags_NoTickMarks | ImPlotAxisFlags_NoGridLines | ImPlotAxisFlags_Lock);
          ImPlot::SetupAxes(nullptr, nullptr, xFlags, yFlags);
          ImPlot::SetupAxisLinks(ImAxis_X1, &view.start, &view.end);
          if(!values)
            ImPlot::SetupAxisLimits(ImAxis_Y1, 0.0, 1.0, ImPlotCond_Always);
          switch(row.kind) {
            case TimelineRow::Kind::Values: drawValues(row); break;
            case TimelineRow::Kind::Spans: drawSpans(row); break;
            case TimelineRow::Kind::Events: drawEvents(row); break;
          }
          // The row's name, in its top left corner (a rotated axis label didn't fit low rows).
          {
            ImDrawList *dl = ImPlot::GetPlotDrawList();
            const ImVec2 at(ImPlot::GetPlotPos().x + 4.0f, ImPlot::GetPlotPos().y + 1.0f);
            const size_t missing = row.missingCount();
            const std::string label = missing > 0 ? fmt::format("{}, {} missing", row.name, missing) : row.name;
            const ImVec2 size = ImGui::CalcTextSize(label.c_str());
            ImPlot::PushPlotClipRect();
            dl->AddRectFilled(at, ImVec2(at.x + size.x + 4.0f, at.y + size.y), IM_COL32(20, 20, 20, 170));
            dl->AddText(ImVec2(at.x + 2.0f, at.y), IM_COL32(230, 230, 230, 255), label.c_str());
            ImPlot::PopPlotClipRect();
          }
          // The check picked: its spans shaded, its moments a line.
          if(const TimelineCheck *check = timeline.currentItem()) {
            ImDrawList *dl = ImPlot::GetPlotDrawList();
            const float top = ImPlot::GetPlotPos().y;
            const float bottom = top + ImPlot::GetPlotSize().y;
            ImPlot::PushPlotClipRect();
            for(const TimeSpan &span : check->times) {
              const float x0 = ImPlot::PlotToPixels(span.start, 0.0).x;
              if(span.end) {
                const float x1 = std::max(x0 + 2.0f, ImPlot::PlotToPixels(*span.end, 0.0).x);
                dl->AddRectFilled(ImVec2(x0, top), ImVec2(x1, bottom), IM_COL32(70, 150, 230, 60));
                dl->AddRect(ImVec2(x0, top), ImVec2(x1, bottom), IM_COL32(70, 150, 230, 160));
              } else {
                dl->AddLine(ImVec2(x0, top), ImVec2(x0, bottom), IM_COL32(70, 150, 230, 200), 2.0f);
              }
            }
            ImPlot::PopPlotClipRect();
          }
          // The cursor, to drag; a click elsewhere (not a pan) puts it there.
          double t = timeline.time();
          bool held = false;
          if(ImPlot::DragLineX(0, &t, kCursor, 2.0f, ImPlotDragToolFlags_None, nullptr, nullptr, &held))
            timeline.setTime(t);
          if(!held && ImPlot::IsPlotHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < 16.0f)
            timeline.setTime(ImPlot::GetPlotMousePos().x);
          ImPlot::EndPlot();
        }
        ImGui::PopID();
      }
      if(aligned)
        ImPlot::EndAlignedPlots();
      ImGui::EndChild();
      ImGui::SameLine();
      ImGui::BeginChild("##readout", ImVec2(0.0f, 0.0f));
      for(const auto &reading : timeline.readout()) {
        if(reading.outside)
          ImGui::TextColored(kWarning, "%s: %s", reading.row.c_str(), reading.text.c_str());
        else if(reading.missing)
          ImGui::TextColored(kMissing, "%s: %s", reading.row.c_str(), reading.text.c_str());
        else if(reading.text.empty())
          ImGui::TextDisabled("%s: -", reading.row.c_str());
        else
          ImGui::Text("%s: %s", reading.row.c_str(), reading.text.c_str());
      }
      ImGui::EndChild();
    }
    ImGui::End();
    // Keys, whichever pane has the focus (a click on a picture or the 3D view leaves them working), but not while
    // text is typed, a widget is held, a popup (a combo's list) is open, or the Controls have the focus: their
    // sliders and combos use the keys. The panes take no keyboard navigation, so the keys don't move a
    // highlight between their buttons as well.
    if(takesTimelineKeys()) {
      const auto [lo, hi] = timeline.range();
      if(ImGui::IsKeyPressed(ImGuiKey_RightArrow))
        timeline.step(1);
      if(ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
        timeline.step(-1);
      if(ImGui::IsKeyPressed(ImGuiKey_Home, false))
        timeline.setTime(lo);
      if(ImGui::IsKeyPressed(ImGuiKey_End, false))
        timeline.setTime(hi);
      if(ImGui::IsKeyPressed(ImGuiKey_Space, false))
        timeline.setPlaying(!timeline.playing());
    }
    timeline.advance(double(io.DeltaTime));// playing goes on with the window collapsed
    if(timeline.time() != before || timeline.playing() != wasPlaying)
      invalidated.store(true, std::memory_order_release);
  }
}// namespace Ravl2::DebugDisplay::Ui::Timeline
