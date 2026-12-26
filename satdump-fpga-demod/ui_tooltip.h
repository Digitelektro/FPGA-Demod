#pragma once

#include <algorithm>

#include "imgui/imgui.h"

namespace SatDumpFpgaDemod {

inline void showTooltipAboveLastItem(const char* text) {
  if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
    return;
  }
  const auto item = ImGui::GetItemRectMin();
  const auto textSize = ImGui::CalcTextSize(text);
  const auto& style = ImGui::GetStyle();
  const auto* viewport = ImGui::GetMainViewport();
  const float top = item.y - style.ItemSpacing.y;
  if (top - textSize.y - 2.0F * style.WindowPadding.y >= viewport->WorkPos.y) {
    const float right = viewport->WorkPos.x + viewport->WorkSize.x - textSize.x - 2.0F * style.WindowPadding.x;
    const float left = std::max(viewport->WorkPos.x, std::min(item.x, right));
    ImGui::SetNextWindowPos(ImVec2(left, top), ImGuiCond_Always, ImVec2(0.0F, 1.0F));
  }
  ImGui::SetTooltip("%s", text);
}

} // namespace SatDumpFpgaDemod
