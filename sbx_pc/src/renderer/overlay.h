// ImGui overlay, drawn onto the swapchain image at the window's resolution.
// F4: settings and renderer panels (Save writes sbx.toml, see
// src/base/settings_file.h). F3: frame-rate readout.
//
// Events arrive on the main thread and are queued; everything else runs on
// the render thread, which owns the ImGui context.

#pragma once

#include "renderer/gpu/gpu.h"

#include <SDL3/SDL.h>

struct ImDrawData;

#include <cstdint>
#include <string>
#include <vector>

namespace renderer::overlay {

// Which ImGui platform setup the backend's drawer wants (BeginInit).
enum class Backend { kVulkan, kD3D12 };

// Render thread, from the backend's drawer (vulkan/overlay_vulkan.h,
// d3d12/overlay_d3d12.h), which then starts its ImGui renderer back-end and
// calls EndInit with whether that worked.
bool BeginInit(SDL_Window* window, Backend backend);
void EndInit(bool ready);
// Render thread, as the drawer's back-end stops (a renderer switch): no
// frames are built until EndInit(true) again.
void EndBackend();
// The most MSAA samples the device takes (the msaa choices past it greyed).
void SetMaxSamples(uint32_t samples);

// Main thread (an SDL event watch). Input is queued only while a panel is shown.
void OnEvent(const SDL_Event& event, SDL_WindowID our_window);

// One of --shader_id_view's IDs, for its legend (Passes::ShaderIdEntry).
struct ShaderId {
  uint32_t id = 0;
  float color[3] = {};
  uint64_t pixel_shader = 0, vertex_shader = 0;
  uint32_t draws = 0;
};

struct FrameInfo {
  double frame_ms = 0;  // since the last present
  uint32_t commands = 0, draws = 0;
  gpu::Extent2D source{}, window{};
  // For F3.
  const char* api = nullptr;
  std::string adapter;
  const char* vsync = nullptr;
  // --shader_id_view's mode (0 off) and last frame's IDs, most drawn first.
  int shader_id_view = 0;
  std::vector<ShaderId> shader_ids;
};

void OnFrame(const FrameInfo& frame);

// Render thread.
bool Visible();
// Any thread: the F4 panels are shown (they take the keyboard and mouse).
bool PanelsShown();

// Render thread: "Dump this frame" pressed since the last call.
bool TakeFrameDumpRequest();

// Any thread: a few seconds' message at the top, panels open or not.
void Notify(const std::string& text);

// Render thread, after `new_frame` (the renderer back-end's NewFrame). Null
// when there's nothing to draw.
using NewFrameFn = void (*)();
ImDrawData* BuildFrame(const FrameInfo& frame, NewFrameFn new_frame);

}  // namespace renderer::overlay
