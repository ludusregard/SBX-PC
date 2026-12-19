// ImGui overlay, drawn onto the swapchain image at the window's resolution.
// F4: settings and renderer panels (Save writes sbx.toml, see
// src/base/settings_file.h). F3: frame-rate readout.
//
// Events arrive on the main thread and are queued; everything else runs on
// the render thread, which owns the ImGui context.

#pragma once

#include "renderer/frame_timings.h"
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
// The most MSAA samples the device takes (the msaa choices past it grayed).
void SetMaxSamples(uint32_t samples);

// Main thread (an SDL event watch). Input is queued only while a panel is shown.
void OnEvent(const SDL_Event& event, SDL_WindowID our_window);

// One of --shader_id_view's IDs, for its legend (Passes::ShaderIdEntry).
struct ShaderId {
  uint32_t id = 0;
  float color[3] = {};
  uint64_t pixel_shader = 0, vertex_shader = 0;
  uint32_t draws = 0;
  std::string material, origin;  // by draw or material only; origin empty for the game's
};

struct FrameInfo {
  double frame_ms = 0;  // since the last present
  uint32_t commands = 0, draws = 0;
  gpu::Extent2D source{}, window{};
  // For F3.
  const char* api = nullptr;
  std::string adapter;
  const char* vsync = nullptr;
  // F3's thread times, ms a frame or pass, averaged over half a second. The
  // render thread: a frame's work, its wait for a frame in flight (the GPU)
  // and its present. The main thread: a tick's pass and its draw step, a
  // frame between ticks (a render-only pass) and its draw step, the passes a
  // second of each, and the wait between passes.
  float render_ms = 0, gpu_wait_ms = 0, present_ms = 0;
  float tick_ms = 0, tick_draw_ms = 0, ticks = 0;
  float between_ms = 0, between_draw_ms = 0, between = 0;
  float main_wait_ms = 0;
  // F3's advanced and verbose views: the render thread's draw zones, the
  // GPU's sections and the draw caches' counts (frame_timings.h).
  timings::Shown timings;
  // --shader_id_view's mode (0 off) and last frame's IDs, most drawn first.
  int shader_id_view = 0;
  std::vector<ShaderId> shader_ids;
};

void OnFrame(const FrameInfo& frame);

// Render thread.
bool Visible();
// Render thread: F3's advanced or verbose view, or the F4 panels, are shown:
// the render timings are gathered (frame_timings.h).
bool TimingsShown();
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
