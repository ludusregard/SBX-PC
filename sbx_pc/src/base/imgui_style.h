// SBX's Dear ImGui look, shared by the F4 menu (renderer/overlay.cpp) and the
// launcher's window (launcher/window.cpp): ImGui's dark theme with its blues
// turned gray and SBX's accent green on the controls. Header only, so the
// launcher (no renderer, no ReXGlue) takes it too.

#pragma once

#include <imgui.h>

#include <algorithm>

namespace base {

// #cdeb43.
inline constexpr ImVec4 kImGuiAccent{0.804f, 0.922f, 0.263f, 1.0f};

// On top of ImGui::StyleColorsDark(). The title bar stays dark.
inline void ApplyImGuiAccent(ImGuiStyle& style) {
  // ImGui's dark theme's blues go to grays first.
  for (ImVec4& shade : style.Colors) {
    if (shade.z > shade.x + 0.05f && shade.z > shade.y) {
      const float gray = (shade.x + shade.y + shade.z) / 3.0f;
      shade = ImVec4(gray, gray, gray, shade.w);
    }
  }
  auto gray = [&style](ImGuiCol which, float value, float alpha) {
    style.Colors[which] = ImVec4(value, value, value, alpha);
  };
  gray(ImGuiCol_FrameBg, 0.14f, 0.6f);
  gray(ImGuiCol_FrameBgHovered, 0.22f, 0.6f);
  gray(ImGuiCol_FrameBgActive, 0.28f, 0.7f);
  gray(ImGuiCol_Tab, 0.13f, 0.9f);
  gray(ImGuiCol_TabDimmed, 0.10f, 0.8f);
  const ImVec4 accent = kImGuiAccent;
  auto tint = [&style, accent](ImGuiCol which, float alpha) {
    style.Colors[which] = ImVec4(accent.x, accent.y, accent.z, std::min(alpha * 1.5f, 1.0f));
  };
  tint(ImGuiCol_ResizeGrip, 0.2f);
  tint(ImGuiCol_CheckMark, 1.0f);
  tint(ImGuiCol_SliderGrab, 0.8f);
  tint(ImGuiCol_SliderGrabActive, 1.0f);
  tint(ImGuiCol_Button, 0.25f);
  tint(ImGuiCol_ButtonHovered, 0.45f);
  tint(ImGuiCol_ButtonActive, 0.65f);
  tint(ImGuiCol_Header, 0.3f);
  tint(ImGuiCol_HeaderHovered, 0.45f);
  tint(ImGuiCol_HeaderActive, 0.6f);
  tint(ImGuiCol_SeparatorHovered, 0.6f);
  tint(ImGuiCol_SeparatorActive, 0.9f);
  tint(ImGuiCol_ResizeGripHovered, 0.6f);
  tint(ImGuiCol_ResizeGripActive, 0.9f);
  tint(ImGuiCol_TabHovered, 0.55f);
  tint(ImGuiCol_TabSelected, 0.45f);
  tint(ImGuiCol_TabSelectedOverline, 1.0f);
  tint(ImGuiCol_TabDimmedSelected, 0.3f);
  tint(ImGuiCol_TabDimmedSelectedOverline, 0.6f);
  tint(ImGuiCol_PlotLines, 1.0f);
  tint(ImGuiCol_PlotLinesHovered, 1.0f);
  tint(ImGuiCol_PlotHistogram, 0.8f);
  tint(ImGuiCol_PlotHistogramHovered, 1.0f);
  tint(ImGuiCol_TextSelectedBg, 0.35f);
  tint(ImGuiCol_NavCursor, 0.8f);
  tint(ImGuiCol_DragDropTarget, 0.9f);
  style.Colors[ImGuiCol_TitleBgActive] = ImVec4(accent.x * 0.2f, accent.y * 0.2f, accent.z * 0.2f, 1.0f);
}

}  // namespace base
