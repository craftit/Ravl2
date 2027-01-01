#include "Ravl2/Display/Ui/Checks.hh"

#include <string>
#include <utility>
#include <vector>
#include <fmt/format.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#include <imgui.h>
#pragma GCC diagnostic pop

#include "Ravl2/Display/TimelineState.hh"
#include "Ravl2/Display/Ui/Dockspace.hh"
#include "Ravl2/Display/Ui/Scale.hh"

namespace Ravl2::DebugDisplay::Ui::Checks
{
  namespace
  {
    std::string timeLabel(const TimeSpan &span)
    {
      if(span.end)
        return fmt::format("{:.1f} - {:.1f}", span.start, *span.end);
      return fmt::format("{:.1f}", span.start);
    }
  }// namespace

  void build(TimelineState &timeline, std::atomic_bool &invalidated)
  {
    const auto &lists = timeline.checks();
    showChecks(!lists.empty());
    if(lists.empty())
      return;
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 10.0f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(360.0f * uiScale(), vp->WorkSize.y * 0.45f), ImGuiCond_FirstUseEver);
    // No keyboard navigation: the arrows and space go to the timeline.
    const bool open = ImGui::Begin("Checks", nullptr, ImGuiWindowFlags_NoNavInputs);
    const double before = timeline.time();
    const auto current = timeline.currentCheck();
    if(open) {
      // Previous and next, and where we are.
      size_t total = 0;
      size_t at = 0;
      for(size_t l = 0; l < lists.size(); ++l) {
        if(current && current->list == l)
          at = total + current->item + 1;
        total += lists[l].items.size();
      }
      std::optional<int> step;
      // Set by the last frame's Previous or Next: bring the picked item into view.
      static bool scrollTo = false;
      if(ImGui::Button("< Previous"))
        step = -1;
      ImGui::SameLine();
      if(ImGui::Button("Next >"))
        step = 1;
      ImGui::SameLine();
      if(at > 0)
        ImGui::Text("%zu of %zu", at, total);
      else
        ImGui::TextDisabled("%zu to look at", total);

      std::optional<std::pair<size_t, size_t>> clicked;
      std::optional<TimelineState::CheckPlace> button;
      ImGui::BeginChild("##items", ImVec2(0.0f, 0.0f));
      ImDrawList *dl = ImGui::GetWindowDrawList();
      dl->ChannelsSplit(2);
      dl->ChannelsSetCurrent(1);
      const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
      for(size_t l = 0; l < lists.size(); ++l) {
        const auto &list = lists[l];
        ImGui::PushID(int(l));
        if(lists.size() > 1 || !list.name.empty())
          ImGui::SeparatorText(list.name.c_str());
        for(size_t i = 0; i < list.items.size(); ++i) {
          const TimelineCheck &item = list.items[i];
          const bool picked = current && current->list == l && current->item == i;
          ImGui::PushID(int(i));
          ImGui::BeginGroup();
          ImGui::PushTextWrapPos(0.0f);
          ImGui::TextUnformatted(fmt::format("{}. {}", i + 1, item.title).c_str());
          if(!item.note.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.7f, 0.7f, 0.75f, 1.0f));
            ImGui::TextUnformatted(item.note.c_str());
            ImGui::PopStyleColor();
          }
          ImGui::PopTextWrapPos();
          // A button for each time, wrapped to the width; the picked one's time lit.
          for(size_t t = 0; t < item.times.size(); ++t) {
            const std::string label = timeLabel(item.times[t]);
            if(t > 0) {
              const float w = ImGui::CalcTextSize(label.c_str()).x + 2.0f * ImGui::GetStyle().FramePadding.x;
              if(ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + w <= right)
                ImGui::SameLine();
            }
            const bool lit = picked && current->time == t;
            if(lit)
              ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.55f, 0.85f, 1.0f));
            ImGui::PushID(int(t));
            if(ImGui::SmallButton(label.c_str()))
              button = TimelineState::CheckPlace {l, i, t};
            ImGui::PopID();
            if(lit)
              ImGui::PopStyleColor();
          }
          ImGui::EndGroup();
          const ImVec2 lo = ImGui::GetItemRectMin();
          const ImVec2 hi(right, ImGui::GetItemRectMax().y);
          if(ImGui::IsMouseHoveringRect(lo, hi) && ImGui::IsWindowHovered()) {
            if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered())
              clicked = std::pair {l, i};
            if(!picked) {
              dl->ChannelsSetCurrent(0);
              dl->AddRectFilled(ImVec2(lo.x - 4.0f, lo.y - 2.0f), ImVec2(hi.x, hi.y + 2.0f), IM_COL32(60, 64, 72, 120), 3.0f);
              dl->ChannelsSetCurrent(1);
            }
          }
          if(picked) {
            dl->ChannelsSetCurrent(0);
            dl->AddRectFilled(ImVec2(lo.x - 4.0f, lo.y - 2.0f), ImVec2(hi.x, hi.y + 2.0f), IM_COL32(40, 80, 120, 200), 3.0f);
            dl->ChannelsSetCurrent(1);
            // Previous and Next keep the one picked in sight.
            if(scrollTo)
              ImGui::SetScrollHereY(0.3f);
          }
          ImGui::PopID();
          ImGui::Spacing();
        }
        ImGui::PopID();
      }
      dl->ChannelsMerge();
      ImGui::EndChild();
      if(button)
        timeline.goToCheck(*button);
      else if(clicked)
        timeline.clickCheck(clicked->first, clicked->second);
      else if(step)
        scrollTo = timeline.stepCheck(*step);
      else
        scrollTo = false;
    }
    ImGui::End();
    if(timeline.time() != before || timeline.currentCheck() != current)
      invalidated.store(true, std::memory_order_release);
  }
}// namespace Ravl2::DebugDisplay::Ui::Checks
