#include "renderer/renderer.h"
#include "renderer/debug_camera.h"
#include "renderer/frame_costs.h"
#include "renderer/frame_timings.h"
#include "renderer/hitch_log.h"
#include "renderer/kept_frame.h"
#include "renderer/kept_patches.h"
#include "base/log.h"

#include "renderer/buffers.h"
#include "renderer/gpu_memory.h"
#include "renderer/app_window.h"
#include "renderer/overlay.h"
#include "renderer/state.h"

#include "renderer/presenter.h"
#include "renderer/passes.h"
#include "renderer/shaders.h"
#include "renderer/vblank_clock.h"
#include "renderer/window.h"
#include "subtick/frame_pacer.h"
#include "subtick/tick_tags.h"

#include "guest.h"
#include "helpers/executable.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <map>
#include <string>
#include <vector>
#include <format>
#include "base/log.h"
#include "base/settings.h"

SBX_SETTING_BOOL(log_gpu_memory, false, "Logging", "Renderer",
                 "Every 5 s, GPU memory by use.");
SBX_SETTING_BOOL(native_renderer_log_stats, false, "Logging", "Renderer",
                 "Every 5 s, renderer counts, and long frames.");
SBX_SETTING_BOOL(log_shader_ports, false, "Logging", "Renderer",
                 "Every 5 s, draws with a shader port and draws on the translator, and the "
                 "shaders drawn most without a port.");
SBX_SETTING_BOOL(native_renderer_log_details, false, "Logging", "Renderer",
                 "First-seen targets, resolves, textures and shaders.");
SBX_SETTING_BOOL(native_renderer_validation, false, "Renderer", "Validation",
                 "Vulkan validation or the D3D12 debug layer, if installed.");
SBX_SETTING_INT(native_renderer_show_resolve, -1, "Renderer", "Debugging",
                "Shows the nth resolve destination. -1: main view.");

SBX_SETTING_BOOL(log_render_only_draws, false, "Logging", "Renderer",
                 "Render-only frames whose draw count differs from the logic frame's.");
SBX_SETTING_BOOL(native_renderer_serialize, false, "Renderer", "Debugging",
                 "Waits for the GPU each frame.");
SBX_SETTING_BOOL(native_renderer_check_mirror, false, "Renderer", "Validation",
                 "Vertex and index ranges that change between frames.");
SBX_SETTING_BOOL(native_renderer_skip_repeated_state, true, "Renderer", "Caching",
                 "Skips re-recording unchanged draw state.");
SBX_SETTING_BOOL(native_renderer_reuse_constants, true, "Renderer", "Caching",
                 "Reuses identical constant blocks.");
SBX_SETTING_BOOL(native_renderer_log_constant_changes, false, "Logging", "Renderer",
                 "Why constants aren't reused.");
SBX_SETTING_BOOL(native_renderer_log_register_reads, false, "Logging", "Renderer",
                 "Register shadow reads per frame.");
SBX_SETTING_BOOL(native_renderer_cache_index_ranges, true, "Renderer", "Caching",
                 "Caches index ranges until rewritten.");
SBX_SETTING_BOOL(native_renderer_log_index_ranges, false, "Logging", "Renderer",
                 "Index range rescans and mirror checks.");
SBX_SETTING_BOOL(native_renderer_log_texture_bindings, false, "Logging", "Renderer",
                 "Texture binding repeats.");
SBX_SETTING_BOOL(native_renderer_cache_shader_lookups, true, "Renderer", "Caching",
                 "Caches shader lookups.");
SBX_SETTING_BOOL(native_renderer_log_shader_lookups, false, "Logging", "Renderer",
                 "Shader lookup repeats.");
SBX_SETTING_BOOL(native_renderer_reuse_texture_sets, true, "Renderer", "Caching",
                 "Reuses unchanged texture sets.");
SBX_SETTING_BOOL(native_renderer_keep_texture_sets, true, "Renderer", "Caching",
                 "Keeps texture sets across frames.");
SBX_SETTING_BOOL(native_renderer_dedupe_constants, true, "Renderer", "Caching",
                 "Shares identical constant blocks within a frame.");
SBX_SETTING_BOOL(native_renderer_copy_all, false, "Renderer", "Debugging",
                 "Copies every vertex and index range each frame.");
SBX_SETTING_BOOL(native_renderer_mirror_by_tick, true, "Renderer", "Debugging",
                 "Updates the guest memory mirror once per tick.");
SBX_SETTING_BOOL(native_renderer_mirror_to_both, true, "Renderer", "Debugging",
                 "Writes memcpy changes into both mirrors.");
SBX_SETTING_BOOL(native_renderer_verify_mirror, false, "Renderer", "Validation",
                 "Compares uncopied ranges with guest memory. Slow.");
SBX_SETTING_BOOL(native_renderer_watch_draws, false, "Renderer", "Debugging",
                 "Main view draw inputs that change between frames.");
SBX_SETTING_BOOL(native_renderer_hide_cubes, false, "Renderer", "Debugging", "White cube maps.");
SBX_SETTING_STRING(native_renderer_cycle, "", "Renderer", "Debugging",
                   "Folder: a file named 'now' starts skipping each pixel shader in turn, saving a "
                   "frame of each.");
SBX_SETTING_BOOL(native_renderer_check_late_writes, false, "Renderer", "Validation",
                 "Ranges written after they were copied.");
SBX_SETTING_BOOL(native_renderer_check_clobbers, false, "Renderer", "Validation",
                 "Mirror copies overwriting earlier draws' data.");
SBX_SETTING_STRING(native_renderer_watch_pixel_shader, "", "Renderer", "Debugging",
                   "Limits watch_draws to this pixel shader (hex).");
SBX_SETTING_BOOL(motion_blur, true, "Graphics", "Enhancements/Post-Process", "");
SBX_SETTING_STRING(anti_aliasing, "msaa", "Graphics", "Renderer/Anti-Aliasing",
                   "At 100% render scale.");
SBX_SETTING_STRING(cmaa2_threshold, "0.05", "Graphics", "Renderer/Anti-Aliasing",
                   "Edge threshold. Lower finds more edges.");
SBX_SETTING_STRING(msaa, "game", "Graphics", "Renderer/Anti-Aliasing",
                   "MSAA samples. Original: 2x race, 4x garage.");
SBX_SETTING_INT(render_scale, 100, "Graphics", "Renderer",
                "3D view render size, %. Not 100: the upscaler.");
SBX_SETTING_STRING(upscaler, "dlss", "Graphics", "Renderer", "");
SBX_SETTING_STRING(blur_frame_blend, "0", "Graphics", "Enhancements/Experimental",
                   "Frame-blend motion blur strength (0-1). 0: off. Experimental.");
SBX_SETTING_STRING(blur_frame_blend_center, "0.3", "Graphics", "Enhancements/Experimental",
                   "Sharp radius (0 center, 1 corners).");
SBX_SETTING_STRING(blur_frame_blend_edge, "0.7", "Graphics", "Enhancements/Experimental",
                   "Radius of full blur.");
SBX_SETTING_STRING(blur_frame_blend_shutter, "1/8", "Graphics", "Enhancements/Experimental",
                   "Shutter length in seconds or as a fraction (1/30).");
SBX_SETTING_BOOL(ao, false, "Graphics", "Enhancements/Ambient Occlusion",
                 "Ambient occlusion. Experimental.");
SBX_SETTING_BOOL(ao_mirror, false, "Graphics", "Enhancements/Ambient Occlusion",
                 "Also in the rear-view mirror.");
SBX_SETTING_STRING(ao_temporal, "0.05", "Graphics", "Enhancements/Ambient Occlusion",
                   "Per-frame blend at 60 fps (scaled to the frame rate). Lower is smoother. 1: off.");
SBX_SETTING_INT(ao_quality, 2, "Graphics", "Enhancements/Ambient Occlusion",
                "0 low, 1 medium, 2 high, 3 ultra.");
SBX_SETTING_INT(ao_denoise, 2, "Graphics", "Enhancements/Ambient Occlusion",
                "0 none, 1 sharp, 2 medium, 3 soft.");
SBX_SETTING_STRING(ao_radius, "0.75", "Graphics", "Enhancements/Ambient Occlusion",
                   "Occluder reach in meters.");
SBX_SETTING_STRING(ao_strength, "1.0", "Graphics", "Enhancements/Ambient Occlusion", "0-1.");
SBX_SETTING_INT(ao_debug, 0, "Graphics", "Debugging",
                "0 off, 1 AO, 2 normals, 3 denoiser edges, 4 motion vectors, 5 SSGI.");
SBX_SETTING_INT(shader_id_view, 0, "Graphics", "Debugging",
                "Colors surfaces by 1 pixel shader, 2 draw, 3 vertex shader or 4 material. 0: off.");
SBX_SETTING_BOOL(aa_debug, false, "Graphics", "Debugging",
                 "Where anti-aliasing changes the picture: red over gray.");
SBX_SETTING_STRING(native_renderer_skip_pixel_shader, "", "Renderer", "Debugging",
                   "Skips this pixel shader's draws (hex).");
SBX_SETTING_BOOL(native_renderer_log_glow, false, "Logging", "Renderer",
                 "Glow history cross-fades.");
SBX_SETTING_BOOL(native_renderer_base_level_only, false, "Renderer", "Debugging",
                 "Samples only the top mip.");
SBX_SETTING_BOOL(native_renderer_verify_textures, false, "Renderer", "Validation",
                 "Rehashes textures each frame and reloads changed ones.");
SBX_SETTING_BOOL(native_renderer_no_index_clamp, false, "Renderer", "Debugging",
                 "No VGT_MIN/MAX_VTX_INDX clamp.");
SBX_SETTING_INT(native_renderer_dump_every, 0, "Renderer", "Debugging",
                "With native_renderer_dump: dump every N seconds of a race.");
SBX_SETTING_STRING(native_renderer_dump, "", "Renderer", "Debugging",
                   "Folder for frame dumps: 10 s into a race, and when a file named 'now' appears.",
                   sbx::kRestart);
SBX_SETTING_STRING(render_frame_dump, "", "Logging", "Renderer",
                   "Folder for Dump this frame. Empty: frame_dumps next to sbx.exe.");
// The SDK's (it also drives the SDK's hidden window); ours follows it.
SBX_SETTING_DECLARE(bool, fullscreen);  // renderer/window.cpp
SBX_SETTING_DECLARE(bool, log_tick_replay);  // renderer/kept_frame.cpp

// Read by the passes or the shaders as they're made (Renderer::Reload).
SBX_SETTING_DECLARE(int32_t, width);                 // renderer/window.cpp
SBX_SETTING_DECLARE(int32_t, height);                // renderer/window.cpp
SBX_SETTING_BOOL(hdr, false, "Graphics", "Enhancements/HDR",
                 "scRGB output. Races in HDR; the HUD, menus and garage at paper white.");
SBX_SETTING_DECLARE(std::string, aspect_ratio);      // renderer/window.cpp
SBX_SETTING_DECLARE(int32_t, display);               // renderer/window.cpp
SBX_SETTING_DECLARE(bool, span_displays);            // renderer/window.cpp
SBX_SETTING_DECLARE(int32_t, bezel_width);           // renderer/window.cpp
SBX_SETTING_DECLARE(int32_t, display_angle);         // renderer/window.cpp
SBX_SETTING_DECLARE(int32_t, motion_blur_quality);   // renderer/shaders.cpp
SBX_SETTING_DECLARE(int32_t, bloom_quality);         // renderer/shaders.cpp
SBX_SETTING_DECLARE(int32_t, dof_quality);           // renderer/shaders.cpp
SBX_SETTING_DECLARE(std::string, shadow_quality);        // renderer/passes.cpp
SBX_SETTING_DECLARE(std::string, reflection_quality);    // renderer/passes.cpp
SBX_SETTING_DECLARE(std::string, projected_texture_quality);  // renderer/passes.cpp
SBX_SETTING_DECLARE(std::string, mirror_quality);        // renderer/passes.cpp
SBX_SETTING_DECLARE(bool, vblank_pacing);                 // subtick/frame_pacer.cpp
SBX_SETTING_DECLARE(int32_t, max_fps);                    // subtick/frame_pacer.cpp

namespace renderer {
namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kFramesInFlight = 2;

// Empty if there's nowhere.
std::filesystem::path FrameDumpRoot() {
  if (!SBX_GET(render_frame_dump).empty()) {
    return std::filesystem::path(SBX_GET(render_frame_dump));
  }
  std::error_code error;
  std::filesystem::path folder = helpers::ExecutableFolder(error);
  if (error) {
    SBX_LOG_ERROR("renderer: frame dump: can't find the executable ({})", error.message());
    return {};
  }
  return folder / "frame_dumps";
}

bool IsDraw(uint32_t id) {
  return id == 15 || id == 16 || id == 17 || id == 18 || id == 19 || id == 27;
}

class Renderer {
 public:
  // Render thread.
  bool Init(uint8_t* base);
  void OnCommand(uint32_t id, uint32_t arg1);
  void AfterCommand(uint8_t* base, uint32_t id, uint32_t payload, uint32_t arg1);
  void InlineDraw(uint8_t* base, uint32_t type, uint32_t count, uint32_t stride, uint32_t data);
  void TiledResolve(uint8_t* base, uint32_t device, uint32_t flags, uint32_t rect,
                    uint32_t destination, uint32_t point, uint32_t clear_color, float clear_z,
                    uint32_t tile, uint32_t tiles) {
    passes_.TiledResolve(BeginFrame(), base, device, flags, rect, destination, point, clear_color,
                         clear_z, tile, tiles);
  }
  void FrontBufferResolve(uint8_t* base, uint32_t device, uint32_t front_buffer) {
    passes_.FrontBufferResolve(BeginFrame(), base, device, front_buffer);
  }
  void DrawMovie(uint8_t* base, uint32_t device, const Passes::MoviePlanes& planes) {
    passes_.DrawMovie(BeginFrame(), base, device, planes);
  }
  void EndFrame();
  // Tick replay's frames between ticks (Renderer_NextBetweenTicks,
  // Renderer_DrawBetweenTicks).
  bool NextBetweenTicks(Clock::time_point& at);
  void DrawBetweenTicks();
  // Any thread, as the game closes.
  void SaveCaches() {
    std::lock_guard lock(reload_mutex_);
    passes_.SaveCaches();
  }

 private:
  // Waits for the command buffer's previous use.
  gpu::CommandList* BeginFrame();
  void LogStats();

  // What a renderer reload remakes everything for, without a restart: the
  // back end and its debug layer, and what the passes and shaders read once
  // (the window's size and aspect, the post-process qualities).
  struct ReloadKey {
    gpu::Api api = gpu::Api::kVulkan;
    bool validation = false;
    int64_t width = 0, height = 0;
    bool fullscreen = false;
    int64_t display = 0, bezel = 0, display_angle = 0;
    bool span = false;
    bool hdr = false;
    std::string aspect;
    int64_t motion_blur_quality = 1, bloom_quality = 1, dof_quality = 1;
    std::string shadow_quality, reflection_quality, projected_texture_quality, mirror_quality;
    bool operator==(const ReloadKey&) const = default;
  };
  static ReloadKey CurrentReloadKey();
  // The presenter and the passes made for `api_`; false (logged) if not.
  // `resized`: the window is being resized (or made) to TargetPixels.
  bool Start(bool resized);
  // Render thread, between frames: everything down and up again.
  void Reload();
  // The window D3D12 presented to, after a switch to Vulkan: kept on screen
  // until the new (hidden) window has presented a few frames, then gone.
  void FinishWindowHandover(bool now);
  SDL_Window* retiring_window_ = nullptr;
  uint32_t handover_presents_ = 0;  // 1 a frame, 20 a frame presented

  uint8_t* base_ = nullptr;
  ReloadKey loaded_;
  std::mutex reload_mutex_;
  SDL_Window* window_ = nullptr;
  uint64_t display_checked_frames_ = 0;
  float logged_refresh_ = 0.0f;
  gpu::Api api_ = gpu::Api::kVulkan;
  std::unique_ptr<Presenter> presenter_;
  uint32_t frame_index_ = 0;
  Passes passes_;
  bool recording_ = false;
  gpu::CommandList* frame_list_ = nullptr;
  // What each dump frame after the first hides.
  struct DumpStep {
    std::string name;
    TextureCache::Hide hide;
    uint32_t value;
    uint64_t skip_pixel_shader;
  };
  bool dumping_ = false;
  bool dump_frame_only_ = false;  // the overlay's button
  // native_renderer_cycle.
  struct CycleStep {
    std::string name;
    uint64_t skip;
  };
  std::vector<CycleStep> cycle_steps_;
  size_t cycle_step_ = 0;
  Clock::time_point cycle_step_start_;
  bool cycle_captured_ = false;
  uint32_t cycles_ = 0;
  std::string cycle_directory_;
  uint32_t dumps_ = 0;
  std::string dump_directory_;
  std::vector<DumpStep> dump_steps_;
  uint32_t dump_step_ = 0;
  uint32_t race_frames_ = 0;
  Clock::time_point last_dump_ = Clock::now();

  uint32_t frame_commands_ = 0, frame_draws_ = 0;

  // Logged every 5 s.
  uint64_t frames_presented_ = 0, frames_skipped_ = 0, commands_ = 0, draws_ = 0;
  // Texture loading and hashing since the last stats: total and worst frame.
  int64_t texture_ns_ = 0, texture_ns_max_ = 0, mark_ns_ = 0;
  Clock::time_point start_ = Clock::now(), last_log_ = Clock::now();
  Clock::time_point last_present_ = Clock::now();
  Clock::time_point frame_started_ = Clock::now();
  // This frame's time blocked in the presenter (BeginFrame's wait for a frame
  // in flight, EndFrame's image and present): the display's or the GPU's
  // pace, not the frame's own work.
  Clock::duration frame_wait_{};
  // The display's refresh period when presenting waits for it (vsync double
  // or triple), zero otherwise.
  Clock::duration present_period_{};
  // F3's render thread times: this frame's wait in BeginFrame (a frame in
  // flight: the GPU), and the sums averaged every half second (ms a frame).
  Clock::duration begin_wait_{};
  struct RenderSums {
    uint64_t frames = 0;
    Clock::duration work{}, gpu_wait{}, present{};
    Clock::time_point since{};
  } render_sums_;
  float render_ms_ = 0.0f, gpu_wait_ms_ = 0.0f, present_ms_ = 0.0f;
  // F3's render timings (frame_timings.h): GPU stamps per frame in flight,
  // the slot read at this frame's start, and the half-second averages.
  timings::GpuTimer gpu_timer_;
  bool gpu_read_ = false;
  // --log_hitches; whether this frame's GPU stamps are recorded.
  HitchLog hitch_log_;
  bool gpu_timed_ = false;
  double gpu_section_ms_[timings::kSectionCount] = {};
  double gpu_total_ms_ = 0;
  timings::Sums timing_sums_;
  timings::Shown timings_shown_;

  // Tick replay: the tick frame the frames between ticks are drawn from,
  // shown at w0 at the tick's point a0.
  struct BetweenTicks {
    bool armed = false;
    std::shared_ptr<const subtick::TickListInfo> info;
    ListCamera camera;  // the tick frame's
    float a0 = 0.0f;
    Clock::time_point w0;
    // The tick frame's start (frames between are placed from it) and how
    // late after its tick was due it started: the next list comes that late
    // after the next tick.
    Clock::time_point start0;
    Clock::duration list_delay{};
    // A frame between ticks: its work (with vsync double or triple, not the
    // wait for the display), smoothed.
    Clock::duration cost{};
    float amount_drawn = 0.0f;  // the last frame between ticks' point
    uint32_t drawn = 0;          // frames between drawn from this tick frame
    float planned = 0.0f;        // the next one's point (presenting waits)
  } between_;
  // Opt-in (--log_tick_replay): why frames between ticks weren't drawn.
  struct BetweenStats {
    uint64_t tick_frames = 0, armed = 0, drawn = 0, past_tick = 0, next_list = 0, paused = 0,
             blocked_at_draw = 0;
    std::map<std::string, uint64_t> not_armed;
    Clock::time_point since = Clock::now();
    // Each frame's time from its start to its present, the part blocked in
    // the presenter and the worst.
    struct Times {
      uint64_t frames = 0;
      Clock::duration total{}, wait{}, most{};
      void Add(Clock::duration t, Clock::duration w) {
        frames++;
        total += t;
        wait += w;
        most = std::max(most, t);
      }
    };
    Times tick_times, between_times;
    // A tick's list: its kick to the frame's start (later when the render
    // thread was busy with a frame between ticks).
    uint64_t kicks = 0;
    Clock::duration kick_to_start{}, kick_to_start_most{};
  } between_stats_;
  void LogBetweenStats();
  bool drawing_between_ = false;
  // A lost GPU device: the last frames for its log line, the renderer made
  // again (up to kLossReloads times a session).
  struct LostDevice {
    struct Frame {
      bool between = false;
      float amount = 0.0f;
      uint32_t draws = 0;
    };
    std::array<Frame, 8> recent{};
    uint32_t next = 0;
    bool reload = false;
    uint32_t reloads = 0;
  } lost_;
  static constexpr uint32_t kLossReloads = 3;
  void NoteDeviceLost();
  ListCamera BlendedCamera(float amount) const;
};

Renderer::ReloadKey Renderer::CurrentReloadKey() {
  ReloadKey key;
  key.api = gpu::SelectedApi();
  key.validation = SBX_GET(native_renderer_validation);
  key.width = SBX_GET(width);
  key.height = SBX_GET(height);
  key.fullscreen = SBX_GET(fullscreen);
  key.display = SBX_GET(display);
  key.span = SBX_GET(span_displays);
  key.bezel = SBX_GET(bezel_width);
  key.display_angle = SBX_GET(display_angle);
  key.hdr = SBX_GET(hdr);
  key.aspect = SBX_GET(aspect_ratio);
  key.motion_blur_quality = SBX_GET(motion_blur_quality);
  key.bloom_quality = SBX_GET(bloom_quality);
  key.dof_quality = SBX_GET(dof_quality);
  key.shadow_quality = SBX_GET(shadow_quality);
  key.reflection_quality = SBX_GET(reflection_quality);
  key.projected_texture_quality = SBX_GET(projected_texture_quality);
  key.mirror_quality = SBX_GET(mirror_quality);
  return key;
}

std::unique_ptr<Presenter> MakePresenter(gpu::Api api, bool validation) {
#if defined(SBX_HAS_D3D12)
  if (api == gpu::Api::kD3D12) {
    return MakeD3D12Presenter(validation);
  }
#endif
  return MakeVulkanPresenter(validation);
}

bool Renderer::Init(uint8_t* base) {
  base_ = base;
  loaded_ = CurrentReloadKey();
  api_ = loaded_.api;
  presenter_ = MakePresenter(api_, loaded_.validation);
  SBX_LOG_INFO("renderer: {}", gpu::ApiName(api_));
  WindowSetup window;
  // Made for Vulkan whatever the back end, so a switch to it needs no new
  // window (D3D12 takes any).
  window.flags = presenter_->WindowFlags() | SDL_WINDOW_VULKAN;
  Presenter* presenter = presenter_.get();
  window.on_created = [presenter](SDL_Window* made) { return presenter->OnWindowCreated(made); };
  if (!CreateWindowOnMainThread(window)) {
    if (api_ == gpu::Api::kVulkan) {
      return false;
    }
    // No Vulkan loader: a D3D12-only window.
    window.flags = presenter_->WindowFlags();
    if (!CreateWindowOnMainThread(window)) {
      return false;
    }
  }
  window_ = window.window;
  return Start(false);
}

bool Renderer::Start(bool resized) {
  if (!presenter_->Init(window_, kFramesInFlight)) {
    return false;
  }
  // Resized: the window may not be at its new size yet.
  const FrameShape shape = ComputeFrameShape(resized ? TargetPixels() : presenter_->extent());
  if (!passes_.Init(presenter_->device(), base_, kFramesInFlight, shape.scale, shape.aspect,
                    shape.hud_center)) {
    return false;
  }
  passes_.set_hdr(presenter_->hdr(), presenter_->display_peak_nits());
  passes_.set_mirror_by_tick(SBX_GET(native_renderer_mirror_by_tick));
  passes_.set_mirror_to_both(SBX_GET(native_renderer_mirror_to_both));
  overlay::SetMaxSamples(presenter_->device()->caps().max_samples);
  // F3/F4 overlay; the renderer runs without it if it can't start.
  presenter_->InitOverlay();
  // F3's GPU timings, where the device has timestamps: the frame's last
  // stamp after the presenter's overlay and copy.
  gpu_timer_.Init(presenter_->device(), kFramesInFlight);
  presenter_->set_frame_end(
      [](void* user, gpu::CommandList* list) {
        static_cast<Renderer*>(user)->gpu_timer_.EndFrame(list);
      },
      this);
  return true;
}

void Renderer::Reload() {
  std::lock_guard lock(reload_mutex_);
  const ReloadKey wanted = CurrentReloadKey();
  const bool resize = wanted.width != loaded_.width || wanted.height != loaded_.height ||
                      wanted.fullscreen != loaded_.fullscreen ||
                      wanted.display != loaded_.display || wanted.span != loaded_.span ||
                      wanted.bezel != loaded_.bezel;
  SBX_LOG_INFO("renderer: reloading: {}{}, window {}x{}, aspect {}", gpu::ApiName(wanted.api),
               wanted.validation ? " (validation)" : "", WindowSize().width,
               WindowSize().height, wanted.aspect);
  const auto start = Clock::now();
  FinishWindowHandover(true);
  presenter_->WaitIdle();
  between_.armed = false;  // the kept frame goes with the passes
  between_.info = nullptr;
  const std::vector<TextureCache::ResolveSeed> seeds = passes_.TakeResolveSeeds();
  passes_.Shutdown();
  gpu_timer_.Shutdown();
  timings::g_gpu = nullptr;
  // The presenter takes the device, and with it what the passes made.
  presenter_.reset();
  if (resize) {
    // Not waited for (the main thread may be waiting on a frame); the frame
    // is shaped for the new size, and the swapchain follows the window.
    SDL_Window* window = window_;
    RunOnMainThread([window] { ApplyWindowMode(window); }, false);
  }
  // A window D3D12 has presented to doesn't take Vulkan's presents (DXGI's
  // flip model keeps it), so Vulkan after D3D12 gets a new window, made
  // hidden; the old one stays on screen until the new one has frames
  // (FinishWindowHandover).
  SDL_Window* old_window = nullptr;
  auto bring_up = [&](gpu::Api api, bool validation) {
    const gpu::Api before = api_;
    api_ = api;
    presenter_ = MakePresenter(api, validation);
    if (api == gpu::Api::kVulkan && before == gpu::Api::kD3D12) {
      WindowSetup setup;
      setup.flags = presenter_->WindowFlags() | SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN;
      Presenter* presenter = presenter_.get();
      setup.on_created = [presenter](SDL_Window* made) {
        return presenter->OnWindowCreated(made);
      };
      if (!CreateWindowOnMainThread(setup)) {
        presenter_.reset();
        return false;
      }
      if (!old_window) {
        old_window = window_;
      }
      window_ = setup.window;
    } else if (std::string error = presenter_->OnWindowCreated(window_); !error.empty()) {
      // Vulkan: the instance and the window's surface (on the main thread at
      // start; here on this one, as the main thread may be waiting on a
      // frame).
      SBX_LOG_ERROR("renderer: {}", error);
      presenter_.reset();
      return false;
    }
    if (Start(resize || old_window)) {
      return true;
    }
    passes_.Shutdown();
    presenter_.reset();
    return false;
  };
  loaded_ = wanted;
  if (!bring_up(wanted.api, wanted.validation)) {
    // Back to the other back end, without the debug layer.
    const gpu::Api other =
        wanted.api == gpu::Api::kVulkan ? gpu::Api::kD3D12 : gpu::Api::kVulkan;
    SBX_LOG_ERROR("renderer: {} didn't start; trying {}", gpu::ApiName(wanted.api),
                  gpu::ApiName(other));
    if (!gpu::HasBackend(other) || !bring_up(other, false)) {
      SBX_LOG_ERROR("renderer: no back end started; the renderer stops");
      std::abort();
    }
    overlay::Notify(std::format("{} didn't start: on {}", gpu::ApiName(wanted.api),
                                gpu::ApiName(other)));
  } else {
    overlay::Notify(std::format("Renderer: {}", gpu::ApiName(api_)));
  }
  if (old_window) {
    retiring_window_ = old_window;
    handover_presents_ = 0;
  }
  passes_.FillMirrors(base_);
  // The game's own post buffers (the bloom's history) start black.
  passes_.Seed(seeds);
  frame_index_ = 0;
  recording_ = false;
  SBX_LOG_INFO("renderer: reloaded in {:.0f} ms",
               std::chrono::duration<double, std::milli>(Clock::now() - start).count());
}

void Renderer::OnCommand(uint32_t id, uint32_t arg1) {
  frame_commands_++;
  if (IsDraw(id)) {
    frame_draws_ += arg1;  // the handler makes one draw per item
  }
}

gpu::CommandList* Renderer::BeginFrame() {
  if (!recording_) {
    frame_started_ = Clock::now();
    frame_list_ = presenter_->BeginFrame(frame_index_, SBX_GET(native_renderer_serialize));
    frame_wait_ = Clock::now() - frame_started_;
    begin_wait_ = frame_wait_;
    // F3's render timings: the slot's last GPU times (its fence is waited
    // on), and this frame's stamps and zones while they're shown (or for
    // the hitch log).
    const bool timed = overlay::TimingsShown() || HitchLog::On();
    std::fill(std::begin(gpu_section_ms_), std::end(gpu_section_ms_), 0.0);
    gpu_total_ms_ = 0;
    gpu_read_ = gpu_timer_.available() &&
                gpu_timer_.BeginFrame(frame_list_, frame_index_, timed, gpu_section_ms_,
                                      gpu_total_ms_);
    gpu_timed_ = gpu_timer_.recording();
    timings::g_gpu = gpu_timed_ ? &gpu_timer_ : nullptr;
    hitch_log_.OnGpuTimes(frame_index_, gpu_read_, gpu_section_ms_, gpu_total_ms_);
    timings::g_cpu.on = timed;
    passes_.BeginFrame(frame_index_);
    // The overlay's "Dump this frame": this frame alone, into its own folder
    // (a list's: not one between ticks).
    if (!dumping_ && !drawing_between_ && overlay::TakeFrameDumpRequest()) {
      std::filesystem::path root = FrameDumpRoot();
      if (!root.empty()) {
        std::error_code error;
        std::filesystem::path folder;
        for (uint32_t n = 1; n < 10000; n++) {
          folder = root / std::format("frame_{:03}", n);
          if (!std::filesystem::exists(folder, error)) {
            break;
          }
        }
        std::filesystem::create_directories(folder, error);
        if (error) {
          SBX_LOG_ERROR("renderer: frame dump: can't make {} ({})", folder.string(),
                        error.message());
        } else {
          dumping_ = dump_frame_only_ = true;
          dump_step_ = 0;
          dump_steps_.clear();
          dump_directory_ = folder.string();
          SBX_LOG_INFO("renderer: dumping this frame into {}", dump_directory_);
        }
      }
    }
    // A dump starts 10 s into a race, or when asked for.
    const std::string& dump_root = SBX_GET(native_renderer_dump);
    if (!dump_root.empty() && !dumping_ && !drawing_between_) {
      std::error_code error;
      bool asked = std::filesystem::remove(dump_root + "/now", error);
      // With dump_every: every that many seconds of a race.
      int32_t every = SBX_GET(native_renderer_dump_every);
      bool in_race = passes_.frame_resolve_count() >= 20;
      bool periodic = every > 0 && in_race && Clock::now() - last_dump_ >= std::chrono::seconds(every);
      if (asked || periodic ||
          (every <= 0 && dumps_ == 0 && in_race && ++race_frames_ >= 600)) {
        last_dump_ = Clock::now();
        dumping_ = true;
        dump_step_ = 0;
        dump_steps_.clear();
        dump_directory_ = std::format("{}/{}", dump_root, dumps_++);
        std::filesystem::create_directories(dump_directory_, error);
        SBX_LOG_INFO("renderer: dumping into {}", dump_directory_);
      }
    }
    // The cycle: started on request, a step every 3 s.
    const std::string& cycle_root = SBX_GET(native_renderer_cycle);
    if (!cycle_root.empty()) {
      std::error_code error;
      if (cycle_steps_.empty() && !drawing_between_ &&
          std::filesystem::remove(cycle_root + "/now", error)) {
        cycle_steps_.push_back({"none", 0});
        for (uint64_t hash : passes_.main_view_pixel_shaders()) {
          cycle_steps_.push_back({std::format("skip_ps_{:016X}", hash), hash});
        }
        cycle_steps_.push_back({"skip_no_pixel_shader", Passes::kSkipNoPixelShader});
        cycle_steps_.push_back({"none_again", 0});
        cycle_step_ = 0;
        cycle_step_start_ = Clock::now();
        cycle_captured_ = false;
        cycle_directory_ = std::format("{}/{}", cycle_root, cycles_++);
        std::filesystem::create_directories(cycle_directory_, error);
        SBX_LOG_INFO("renderer: cycling {} steps into {}", cycle_steps_.size(),
                     cycle_directory_);
      }
      if (!cycle_steps_.empty()) {
        passes_.set_skip_pixel_shader(cycle_steps_[cycle_step_].skip);
      }
    }
    if (const std::string& skip = SBX_GET(native_renderer_skip_pixel_shader); !skip.empty()) {
      passes_.set_skip_pixel_shader(std::strtoull(skip.c_str(), nullptr, 16));
    }
    // The debug camera: the game's motion blur off (its last view-projection
    // is the paused tick's), the HUD as asked.
    passes_.set_skip_motion_blur(!SBX_GET(motion_blur) || debug_camera::Active());
    passes_.set_hide_hud(debug_camera::HudHidden());
    // One anti-aliasing at a time: MSAA (--msaa's samples), CMAA2, FXAA,
    // DLAA, FSR's or XeSS's native AA. A render scale other than 100% takes
    // --upscaler instead (below 100% upscaling, above it supersampling).
    const std::string& anti_aliasing = SBX_GET(anti_aliasing);
    const int32_t render_scale = std::clamp(SBX_GET(render_scale), 25, 200);
    const bool scaled = render_scale != 100;
    const std::string& upscaler_name = SBX_GET(upscaler);
    const std::string& temporal = scaled ? upscaler_name : anti_aliasing;
    const int32_t upscaler = temporal == "dlss" || temporal == "dlaa" ? 0
                             : temporal == "fsr"                      ? 1
                             : temporal == "xess"                     ? 2
                             : scaled                                 ? 0
                                                                      : -1;
    passes_.set_anti_aliasing(!scaled && anti_aliasing == "cmaa2",
                              !scaled && anti_aliasing == "fxaa", upscaler,
                              float(render_scale) / 100.0f, SBX_GET(aa_debug),
                              std::strtof(SBX_GET(cmaa2_threshold).c_str(), nullptr));
    {
      // "true" and "false": the setting's values when it was on/off.
      const std::string& msaa = SBX_GET(msaa);
      passes_.set_msaa(scaled || anti_aliasing != "msaa" || msaa == "off" || msaa == "false" ? 1
                       : msaa == "2x"                                                     ? 2
                       : msaa == "4x"                                                     ? 4
                       : msaa == "8x"                                                     ? 8
                       : msaa == "16x"                                                    ? 16
                                                                                          : 0);
    }
    passes_.set_xegtao(SBX_GET(ao), SBX_GET(ao_quality), SBX_GET(ao_denoise),
                       std::strtof(SBX_GET(ao_radius).c_str(), nullptr),
                       std::strtof(SBX_GET(ao_strength).c_str(), nullptr),
                       SBX_GET(ao_debug),
                       std::strtof(SBX_GET(ao_temporal).c_str(), nullptr),
                       SBX_GET(ao_mirror));
    // The shutter is a length in seconds, or a fraction such as 1/60.
    float shutter = 1.0f / 8.0f;
    if (const std::string& text = SBX_GET(blur_frame_blend_shutter); !text.empty()) {
      const float value = std::strtof(text.c_str(), nullptr);
      if (const size_t slash = text.find('/'); slash != std::string::npos) {
        const float denominator = std::strtof(text.c_str() + slash + 1, nullptr);
        shutter = denominator > 0 ? value / denominator : shutter;
      } else if (value > 0) {
        shutter = value;
      }
    }
    passes_.set_frame_blend(std::strtof(SBX_GET(blur_frame_blend).c_str(), nullptr),
                            std::strtof(SBX_GET(blur_frame_blend_center).c_str(), nullptr),
                            std::strtof(SBX_GET(blur_frame_blend_edge).c_str(), nullptr), shutter);
    // Only the first dump frame records draws: recording slows frames,
    // which can hide the effect being looked for.
    passes_.set_record_draws(dumping_ && dump_step_ == 0);
    passes_.set_check_mirror_frames(SBX_GET(native_renderer_check_mirror));
    passes_.set_copy_all(SBX_GET(native_renderer_copy_all));
    passes_.set_shader_id_view(int(SBX_GET(shader_id_view)));
    passes_.set_skip_repeated_state(SBX_GET(native_renderer_skip_repeated_state));
    passes_.set_reuse_constants(SBX_GET(native_renderer_reuse_constants));
    passes_.set_log_constant_changes(SBX_GET(native_renderer_log_constant_changes));
    passes_.set_log_register_reads(SBX_GET(native_renderer_log_register_reads));
    passes_.set_log_index_ranges(SBX_GET(native_renderer_log_index_ranges));
    passes_.set_log_texture_bindings(SBX_GET(native_renderer_log_texture_bindings));
    passes_.set_log_shader_lookups(SBX_GET(native_renderer_log_shader_lookups));
    passes_.set_cache_shader_lookups(SBX_GET(native_renderer_cache_shader_lookups));
    passes_.set_reuse_texture_sets(SBX_GET(native_renderer_reuse_texture_sets));
    passes_.set_keep_texture_sets(SBX_GET(native_renderer_keep_texture_sets));
    passes_.set_dedupe_constants(SBX_GET(native_renderer_dedupe_constants));
    passes_.set_log_glow(SBX_GET(native_renderer_log_glow));
    passes_.set_cache_index_ranges(SBX_GET(native_renderer_cache_index_ranges));
    passes_.set_verify_mirror(SBX_GET(native_renderer_verify_mirror));
    passes_.set_check_late_writes(SBX_GET(native_renderer_check_late_writes));
    passes_.set_check_clobbers(SBX_GET(native_renderer_check_clobbers));
    passes_.set_watch_draws(
        SBX_GET(native_renderer_watch_draws),
        std::strtoull(SBX_GET(native_renderer_watch_pixel_shader).c_str(), nullptr, 16));
    passes_.set_hide_cubes(SBX_GET(native_renderer_hide_cubes));
    passes_.set_no_index_clamp(SBX_GET(native_renderer_no_index_clamp));
    passes_.set_base_level_only(SBX_GET(native_renderer_base_level_only));
    passes_.set_verify_textures(SBX_GET(native_renderer_verify_textures));
    recording_ = true;
  }
  return frame_list_;
}

void Renderer::InlineDraw(uint8_t* base, uint32_t type, uint32_t count, uint32_t stride,
                          uint32_t data) {
  passes_.InlineDraw(BeginFrame(), base, type, count, stride, data);
}

void Renderer::AfterCommand(uint8_t* base, uint32_t id, uint32_t payload, uint32_t arg1) {
  // 15 and 19 are inline vertex draws, drawn in Renderer_InlineDraw.
  if (IsDraw(id) && id != 15 && id != 19) {
    passes_.AfterDraw(BeginFrame(), base, id, payload, arg1);
  } else if (id == 25) {
    passes_.AfterResolve(BeginFrame(), base, payload, arg1);
  } else if (id == 26) {
    passes_.AfterClear(BeginFrame(), base, payload, arg1);
  } else if (id == 32) {
    // One item of 16 bytes per tiling begun.
    for (uint32_t i = 0; i < arg1; i++) {
      passes_.BeginTiling(BeginFrame(), base, payload + 16 * i);
    }
  } else if (id == 33) {
    passes_.EndTiling();
  }
}

// --log_render_only_draws: a render-only frame should draw what the logic
// frame before it drew; logged once for each new pair of counts.
void LogRenderOnlyDraws(uint32_t frame_draws) {
  static uint32_t logic_draws = 0;
  static uint32_t logged_logic = ~0u, logged_render_only = ~0u;
  if (Renderer_ReplayingLogicList()) {
    logic_draws = frame_draws;
    return;
  }
  if (frame_draws == logic_draws ||
      (logic_draws == logged_logic && frame_draws == logged_render_only)) {
    return;
  }
  SBX_LOG_INFO("render-only frame: {} draws, the logic frame before it {}", frame_draws,
               logic_draws);
  logged_logic = logic_draws;
  logged_render_only = frame_draws;
}

void Renderer::EndFrame() {
  commands_ += frame_commands_;
  draws_ += frame_draws_;
  uint32_t frame_draws = frame_draws_;
  uint32_t frame_commands = frame_commands_;
  frame_commands_ = frame_draws_ = 0;
  if (SBX_GET(log_render_only_draws)) {
    LogRenderOnlyDraws(frame_draws);
  }

  gpu::CommandList* list = BeginFrame();
  bool dump = dumping_;
  // 2 s into each step.
  bool cycle_capture = !cycle_steps_.empty() && !cycle_captured_ &&
                       Clock::now() - cycle_step_start_ >= std::chrono::seconds(2);
  gpu::Extent2D shown_extent =
      dump ? passes_.EndFrame(
                 list, SBX_GET(native_renderer_show_resolve), true,
                 dump_step_ ? dump_steps_[dump_step_ - 1].name : "shown",
                 dump_step_ == 0 && (dump_frame_only_ || SBX_GET(native_renderer_dump_every) <= 0))
      : cycle_capture
          ? passes_.EndFrame(list, SBX_GET(native_renderer_show_resolve), true,
                             std::format("{:02}_{}", cycle_step_, cycle_steps_[cycle_step_].name),
                             false)
          : passes_.EndFrame(list, SBX_GET(native_renderer_show_resolve), false);
  // --display_angle: drawn again for the turned displays, at the window's size.
  {
    timings::GpuScope timed(list, timings::kOutput);
    shown_extent = passes_.ApplyDisplayAngle(list, shown_extent, presenter_->extent());
  }

  // Tick replay: a tick's list kept for the frames between ticks.
  if (!drawing_between_) {
    between_.armed = false;
    between_.info = nullptr;
    std::shared_ptr<const subtick::TickListInfo> info = subtick::TickTags_Replaying();
    const char* not_armed = nullptr;
    if (!info) {
      not_armed = "no tick data with the list";
    } else if (!info->between_ticks) {
      not_armed = "a list without frames between ticks";
    } else if (!Renderer_ReplayingLogicList()) {
      not_armed = "not a tick's list";
    } else if (dump || cycle_capture) {
      not_armed = "a dump";
    } else {
      not_armed = passes_.KeptBlocker();
    }
    if (subtick::TickReplay_Mode() == subtick::TickReplayMode::kOn &&
        Renderer_ReplayingLogicList()) {
      between_stats_.tick_frames++;
      if (not_armed) {
        between_stats_.not_armed[not_armed]++;
      }
    }
    if (!not_armed) {
      between_.armed = true;
      between_.info = std::move(info);
      between_.camera = Renderer_ReplayingCamera();
      between_.a0 = between_.info->amount;
      between_.start0 = frame_started_;
      between_.drawn = 0;
      // The tick this list came with was due a period before the next one.
      const subtick::FramePacer& pacer = subtick::GetFramePacer();
      const Clock::duration period = pacer.TickPeriodNow();
      Clock::duration delay = frame_started_ - (pacer.NextTickDue() - period);
      if (delay < Clock::duration::zero() || delay >= period) {
        delay = Clock::duration::zero();  // the next tick already came, or none known
      }
      between_.list_delay = delay;
      between_stats_.armed++;
      const Clock::time_point kick = pacer.LastKick();
      if (kick.time_since_epoch().count() != 0 && kick <= frame_started_ &&
          frame_started_ - kick < period) {
        between_stats_.kicks++;
        between_stats_.kick_to_start += frame_started_ - kick;
        between_stats_.kick_to_start_most =
            std::max(between_stats_.kick_to_start_most, frame_started_ - kick);
      }
    }
    if (SBX_GET(log_tick_replay) &&
        subtick::TickReplay_Mode() != subtick::TickReplayMode::kOff) {
      LogBetweenStats();
    }
  }

  // F3's render timings: this frame's zones and counts, the GPU's from the
  // slot read at its start (the hitch log's copy first: they're cleared).
  timings::CpuZones hitch_cpu;
  if (HitchLog::On()) {
    hitch_cpu = timings::g_cpu;
  }
  timing_sums_.AddFrame(timings::g_cpu, gpu_read_, gpu_section_ms_, gpu_total_ms_);
  timing_sums_.Take(timings_shown_);

  // For the overlay: this frame's time and work.
  overlay::FrameInfo overlay_frame;
  overlay_frame.frame_ms =
      std::chrono::duration<double, std::milli>(Clock::now() - last_present_).count();
  overlay_frame.commands = frame_commands;
  overlay_frame.draws = frame_draws;
  overlay_frame.source = shown_extent;
  overlay_frame.window = presenter_->extent();
  overlay_frame.api = gpu::ApiName(api_);
  overlay_frame.adapter = presenter_->device()->caps().adapter_name;
  overlay_frame.vsync = VSyncName(VSyncMode());
  overlay_frame.render_ms = render_ms_;
  overlay_frame.gpu_wait_ms = gpu_wait_ms_;
  overlay_frame.present_ms = present_ms_;
  overlay_frame.timings = timings_shown_;
  {
    const subtick::FramePacer::PassTimes main = subtick::GetFramePacer().LatestPassTimes();
    overlay_frame.tick_ms = main.tick_ms;
    overlay_frame.tick_draw_ms = main.tick_draw_ms;
    overlay_frame.ticks = main.ticks;
    overlay_frame.between_ms = main.between_ms;
    overlay_frame.between_draw_ms = main.between_draw_ms;
    overlay_frame.between = main.between;
    overlay_frame.main_wait_ms = main.wait_ms;
  }
  // --max_fps=-1 paces at the display's refresh rate (checked now and then:
  // the window can move to another display).
  if (window_ && display_checked_frames_++ % 120 == 0) {
    const VSync vsync = VSyncMode();
    const float refresh = RefreshRate(window_);
    if (refresh != logged_refresh_) {
      logged_refresh_ = refresh;
      SBX_LOG_INFO("renderer: the display refreshes at {:.3f} Hz (vsync {})", refresh,
                   VSyncName(vsync));
    }
    const bool waits = vsync == VSync::kDouble || vsync == VSync::kTriple;
    // Vsync fast at the display's rate: frames on its refreshes, timed by
    // the vblank clock.
    const bool vblank = vsync == VSync::kFast && SBX_GET(vblank_pacing) && SBX_GET(max_fps) < 0;
    subtick::GetFramePacer().SetDisplay(refresh, waits, vblank);
    vblank_clock::Follow(window_, refresh, vblank);
    present_period_ = waits && refresh > 0.0f
                          ? std::chrono::duration_cast<Clock::duration>(
                                std::chrono::duration<double>(1.0 / refresh))
                          : Clock::duration::zero();
  }
  overlay_frame.shader_id_view = int(SBX_GET(shader_id_view));
  for (const Passes::ShaderIdEntry& entry : passes_.shader_id_legend()) {
    overlay::ShaderId& id = overlay_frame.shader_ids.emplace_back();
    id.id = entry.id;
    std::copy(entry.color, entry.color + 3, id.color);
    id.pixel_shader = entry.pixel_shader;
    id.vertex_shader = entry.vertex_shader;
    id.draws = entry.draws;
    id.material = entry.material;
    id.origin = entry.origin;
  }
  overlay::OnFrame(overlay_frame);

  // Shown in the window, with the overlay; texture uploads go first.
  gpu::CommandList* uploads = passes_.EndUploads();
  recording_ = false;
  const Clock::time_point present_start = Clock::now();
  if (timings::g_gpu) {
    timings::g_gpu->Push(list, timings::kPresent);  // to the presenter's last stamp
  }
  const bool presented =
      presenter_->EndFrame(frame_index_, passes_.shown(), shown_extent, uploads, overlay_frame);
  timings::g_gpu = nullptr;
  HitchLog::Frame hitch_frame;
  {
    const Clock::time_point frame_end = Clock::now();
    hitch_frame.end = frame_end;
    if (presented && !drawing_between_) {
      subtick::GetFramePacer().OnPresented(frame_end);
    }
    frame_wait_ += frame_end - present_start;
    // F3: the frame's own work (its first command to the present, less the
    // wait for a frame in flight), that wait, and the present.
    RenderSums& r = render_sums_;
    r.frames++;
    r.work += std::max(Clock::duration::zero(), present_start - frame_started_ - begin_wait_);
    r.gpu_wait += begin_wait_;
    r.present += frame_end - present_start;
    if (r.since == Clock::time_point{}) {
      r = {};
      r.since = frame_end;
    } else if (frame_end - r.since >= std::chrono::milliseconds(500)) {
      auto each = [&](Clock::duration sum) {
        return float(std::chrono::duration<double, std::milli>(sum).count() / double(r.frames));
      };
      render_ms_ = each(r.work);
      gpu_wait_ms_ = each(r.gpu_wait);
      present_ms_ = each(r.present);
      r = {};
      r.since = frame_end;
    }
    if (subtick::TickReplay_Mode() == subtick::TickReplayMode::kOn) {
      if (drawing_between_) {
        between_stats_.between_times.Add(frame_end - frame_started_, frame_wait_);
      } else if (Renderer_ReplayingLogicList()) {
        between_stats_.tick_times.Add(frame_end - frame_started_, frame_wait_);
      }
    }
  }
  if (!drawing_between_) {
    // The tick frame's constants proven moving now it's shown: no cost in
    // the tick frame or in the frames between drawn from it.
    KeptPatches_AnalyzeTick();
  }
  {
    LostDevice::Frame& f = lost_.recent[lost_.next++ % lost_.recent.size()];
    f.between = drawing_between_;
    f.amount = drawing_between_ ? between_.amount_drawn : 0.0f;
    f.draws = frame_draws;
  }
  if (presenter_->device_lost() && !lost_.reload) {
    NoteDeviceLost();
  }
  if (between_.armed && !drawing_between_) {
    between_.w0 = Clock::now();  // the tick frame shown
  }
  hitch_frame.start = frame_started_;
  hitch_frame.gpu_wait = begin_wait_;
  hitch_frame.present_start = present_start;
  hitch_frame.draws = frame_draws;
  hitch_frame.presented = presented;
  hitch_frame.tick_list = !drawing_between_ && Renderer_ReplayingLogicList();
  hitch_log_.OnFrame(hitch_frame, hitch_cpu, g_frame_costs, frame_index_, gpu_timed_);
  if (presented) {
    frames_presented_++;
    handover_presents_ += 19;
    // Hitches the per-second fps hides, with their frame_costs.h costs.
    auto now = Clock::now();
    if (auto ms = std::chrono::duration<double, std::milli>(now - last_present_).count();
        ms >= 40 && frames_presented_ > 1 && SBX_GET(native_renderer_log_stats)) {
      const FrameCosts& c = g_frame_costs;
      SBX_LOG_INFO(
          "renderer: long frame: {:.0f} ms since the last present ({} draws): "
          "{} textures loaded ({:.1f} MB) in {:.1f} ms (hashing {:.1f} ms), {} shaders "
          "translated in {:.1f} ms, {} pipelines made in {:.1f} ms",
          ms, frame_draws, c.textures, c.texture_bytes / 1048576.0, c.texture_ns / 1e6,
          c.hash_ns / 1e6,
          c.shaders, c.shader_ns / 1e6, c.pipelines, c.pipeline_ns / 1e6);
    }
    texture_ns_ += g_frame_costs.texture_ns + g_frame_costs.hash_ns;
    mark_ns_ += g_frame_costs.mark_ns;
    texture_ns_max_ =
        std::max(texture_ns_max_, g_frame_costs.texture_ns + g_frame_costs.hash_ns);
    g_frame_costs = {};
    last_present_ = now;
  } else {
    frames_skipped_++;
  }
  // Three frames presented (or 60 tried, if a hidden window takes none).
  if (retiring_window_ && ++handover_presents_ >= 60) {
    FinishWindowHandover(false);
  }
  if (cycle_capture) {
    presenter_->WaitIdle();
    passes_.WriteDump(cycle_directory_);
    cycle_captured_ = true;
  }
  if (!cycle_steps_.empty() && Clock::now() - cycle_step_start_ >= std::chrono::seconds(3)) {
    cycle_step_++;
    cycle_step_start_ = Clock::now();
    cycle_captured_ = false;
    if (cycle_step_ >= cycle_steps_.size()) {
      cycle_steps_.clear();
      passes_.set_skip_pixel_shader(0);
      SBX_LOG_INFO("renderer: cycle done");
    }
  }
  if (dump) {
    presenter_->WaitIdle();
    passes_.WriteDump(dump_directory_);
    if (dump_frame_only_) {
      overlay::Notify(std::format("Frame dumped to {}", dump_directory_));
    }
    if (dump_step_ == 0 && !dump_frame_only_ && SBX_GET(native_renderer_dump_every) <= 0) {
      // Each pixel shader the main view was drawn with, left out; then all
      // textures from memory, and all resolve destinations, hidden.
      using Hide = TextureCache::Hide;
      for (uint64_t hash : passes_.main_view_pixel_shaders()) {
        dump_steps_.push_back({std::format("skip_ps_{:016X}", hash), Hide::kNone, 0, hash});
      }
      dump_steps_.push_back({"hide_memory", Hide::kMemory, 0, 0});
      dump_steps_.push_back({"hide_resolved", Hide::kResolved, 0, 0});
    }
    dump_step_++;
    if (dump_step_ <= dump_steps_.size()) {
      const DumpStep& step = dump_steps_[dump_step_ - 1];
      passes_.set_debug_hide(step.hide, step.value);
      passes_.set_skip_pixel_shader(step.skip_pixel_shader);
    } else {
      passes_.set_debug_hide(TextureCache::Hide::kNone);
      passes_.set_skip_pixel_shader(0);
      dumping_ = dump_frame_only_ = false;
    }
  }
  frame_index_ = (frame_index_ + 1) % kFramesInFlight;
  LogStats();
  // A setting the passes or the back end take at the start changed: they're
  // made again (no dump or cycle mid-way).
  if (!dumping_ && cycle_steps_.empty() &&
      (CurrentReloadKey() != loaded_ || (lost_.reload && !drawing_between_))) {
    lost_.reload = false;
    Reload();
  }
}

ListCamera Renderer::BlendedCamera(float amount) const {
  ListCamera camera = between_.camera;
  const subtick::TickListInfo& info = *between_.info;
  auto blend = [&](const subtick::TickCamera& ends, bool valid, float* view, float* projection,
                   float* view_projection) {
    if (!valid || !ends.valid) {
      return;
    }
    // From the camera the tick frame drew with, as the kept draws move.
    Mat4 v, p, vp;
    const Mat4 vp0 = tick_math::Load(view_projection);
    tick_math::BlendCameraFrom(ends, info.amount, tick_math::Load(view),
                               tick_math::Load(projection), amount, v, p, vp, &vp0);
    std::copy(v.m, v.m + 16, view);
    std::copy(p.m, p.m + 16, projection);
    std::copy(vp.m, vp.m + 16, view_projection);
  };
  blend(info.main, camera.valid, camera.view, camera.projection, camera.view_projection);
  blend(info.mirror, camera.mirror_valid, camera.mirror_view, camera.mirror_projection,
        camera.mirror_view_projection);
  return camera;
}

bool Renderer::NextBetweenTicks(Clock::time_point& at) {
  if (!between_.armed || !between_.info || dumping_ || !cycle_steps_.empty()) {
    return false;
  }
  const subtick::FramePacer& pacer = subtick::GetFramePacer();
  const Clock::duration tick = pacer.TickPeriodNow();
  if (pacer.PausedNow() || tick <= Clock::duration::zero()) {
    between_.armed = false;
    between_stats_.paused++;
    return false;
  }
  Clock::time_point next;
  float a;
  if (present_period_ > Clock::duration::zero()) {
    // Presenting waits for the display (vsync double or triple): each frame
    // is shown a refresh after the last, so the k-th frame between is shown
    // k refreshes after the tick frame, at that point. As many as the tick
    // has whole refreshes for, less the tick frame's; more would queue up
    // and hold the next tick frame back.
    const float refreshes = std::chrono::duration<float>(tick).count() /
                            std::chrono::duration<float>(present_period_).count();
    const uint32_t most = uint32_t(std::max(1.0f, std::floor(refreshes + 0.02f))) - 1;
    next = Clock::now();
    a = between_.a0 + float(between_.drawn + 1) / refreshes;
    if (between_.drawn >= most) {
      a = 1.0f;
    }
  } else {
    // The next --max_fps slot (now with none). The tick's point from when
    // the tick frame started, the same measure as the next tick frame's (it
    // starts as late after its tick).
    next = std::max(frame_started_ + pacer.FramePeriod(), Clock::now());
    a = between_.a0 + std::chrono::duration<float>(next - between_.start0).count() /
                          std::chrono::duration<float>(tick).count();
  }
  if (a >= 1.0f) {
    between_.armed = false;
    between_stats_.past_tick++;
    return false;
  }
  // Done before the next list comes: a list is handed over as late after its
  // tick as this one was. The estimate eases down while no frame is drawn,
  // so one slow frame doesn't stop them for good.
  if (next + between_.cost >= pacer.NextTickDue() + between_.list_delay) {
    between_stats_.next_list++;
    between_.cost -= between_.cost / 8;
    return false;
  }
  between_.planned = a;
  at = next;
  return true;
}

void Renderer::DrawBetweenTicks() {
  if (!between_.armed || !between_.info) {
    return;
  }
  if (!passes_.CanDrawKept()) {
    between_.armed = false;
    between_stats_.blocked_at_draw++;
    return;
  }
  const Clock::time_point start = Clock::now();
  const Clock::duration tick = subtick::GetFramePacer().TickPeriodNow();
  const bool display_paced = present_period_ > Clock::duration::zero();
  const float a =
      display_paced
          ? std::min(1.0f, between_.planned)
          : std::min(1.0f, between_.a0 +
                               std::chrono::duration<float>(start - between_.start0).count() /
                                   std::chrono::duration<float>(tick).count());
  between_stats_.drawn++;
  between_.drawn++;
  between_.amount_drawn = a;
  Renderer_SetReplayingBetweenTicks(BlendedCamera(a));
  drawing_between_ = true;
  passes_.set_drawing_kept(true);
  passes_.DrawKept(BeginFrame(), base_, a);
  EndFrame();
  passes_.set_drawing_kept(false);
  drawing_between_ = false;
  // With vsync double or triple the frame's wait for the display isn't its
  // cost: the tick frame would wait for that refresh anyway.
  const Clock::duration wall = Clock::now() - start;
  const Clock::duration cost =
      display_paced ? std::max(Clock::duration::zero(), wall - frame_wait_) : wall;
  between_.cost = between_.cost == Clock::duration::zero() ? cost : (between_.cost * 3 + cost) / 4;
}

// The GPU device lost (a GPU fault or a hang the driver reset): logged once
// with the frames before it; tick replay off for the session if it was
// drawing between ticks; the renderer made again.
void Renderer::NoteDeviceLost() {
  std::string frames;
  for (uint32_t i = 0; i < lost_.recent.size(); i++) {
    const LostDevice::Frame& f = lost_.recent[(lost_.next + i) % lost_.recent.size()];
    frames += f.between ? std::format("between ticks at {:.2f}; ", f.amount)
                        : std::format("{} draws; ", f.draws);
  }
  const subtick::TickReplayMode mode = subtick::TickReplay_Mode();
  SBX_LOG_ERROR("renderer: the GPU device was lost; tick replay {}; the last frames, oldest "
                "first: {}{}",
                mode == subtick::TickReplayMode::kOn      ? "on"
                : mode == subtick::TickReplayMode::kCheck ? "check"
                                                          : "off",
                frames,
                SBX_GET(native_renderer_validation)
                    ? ""
                    : "(--native_renderer_validation shows the GPU call at fault)");
  bool between = false;
  for (const LostDevice::Frame& f : lost_.recent) {
    between = between || f.between;
  }
  if (mode == subtick::TickReplayMode::kOn && between) {
    subtick::TickReplay_DisableForSession("the GPU device was lost after frames between ticks");
  }
  if (lost_.reloads < kLossReloads) {
    lost_.reloads++;
    lost_.reload = true;
    SBX_LOG_ERROR("renderer: making the renderer again after the lost device ({} of {})",
                  lost_.reloads, kLossReloads);
  }
}

void Renderer::LogBetweenStats() {
  BetweenStats& s = between_stats_;
  const Clock::time_point now = Clock::now();
  if (now - s.since < std::chrono::seconds(5)) {
    return;
  }
  std::string not_armed;
  for (const auto& [reason, count] : s.not_armed) {
    not_armed += std::format("{}{} {}", not_armed.empty() ? "" : ", ", count, reason);
  }
  SBX_LOG_INFO(
      "tick replay: drawing: {} tick frames, {} with frames between armed{}{}; {} frames between "
      "drawn; stopped: {} past the tick, {} before the next list (cost {:.1f} ms, list "
      "{:.1f} ms after its tick), {} paused, {} blocked at the draw",
      s.tick_frames, s.armed, not_armed.empty() ? "" : "; not armed: ", not_armed, s.drawn,
      s.past_tick, s.next_list,
      std::chrono::duration<double, std::milli>(between_.cost).count(),
      std::chrono::duration<double, std::milli>(between_.list_delay).count(), s.paused,
      s.blocked_at_draw);
  auto ms = [](Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); };
  auto each = [&](Clock::duration d, uint64_t n) { return n ? ms(d) / double(n) : 0.0; };
  const subtick::FramePacer::MainStats m = subtick::GetFramePacer().TakeMainStats();
  double check_ms = 0.0, check_most = 0.0;
  passes_.TakeKeptCheckTime(check_ms, check_most);
  SBX_LOG_INFO(
      "tick replay: timing{}: tick frames {:.1f} ms each ({:.1f} waiting in the present), worst "
      "{:.1f}; frames between {:.1f} ms ({:.1f} waiting, {:.2f} the self-test and checks), worst "
      "{:.1f} (checks {:.2f}); a tick's list started "
      "{:.1f} ms after its kick (worst {:.1f}); main thread: {} ticks, {} released late by {:.1f} "
      "ms (worst {:.1f}), the tick's logic {:.1f} ms (worst {:.1f}), then {:.1f} ms waiting for "
      "the last frame (worst {:.1f})",
      present_period_ > Clock::duration::zero() ? " (frames a refresh apart)" : "",
      each(s.tick_times.total, s.tick_times.frames), each(s.tick_times.wait, s.tick_times.frames),
      ms(s.tick_times.most), each(s.between_times.total, s.between_times.frames),
      each(s.between_times.wait, s.between_times.frames),
      s.between_times.frames ? check_ms / double(s.between_times.frames) : 0.0,
      ms(s.between_times.most), check_most,
      each(s.kick_to_start, s.kicks), ms(s.kick_to_start_most), m.ticks, m.late,
      each(m.late_sum, m.late), ms(m.late_most), each(m.logic_sum, m.ticks), ms(m.logic_most),
      each(m.wait_sum, m.ticks), ms(m.wait_most));
  s = BetweenStats{};
  s.since = now;
}

void Renderer::FinishWindowHandover(bool now) {
  if (!retiring_window_) {
    return;
  }
  SDL_Window* old_window = retiring_window_;
  SDL_Window* window = window_;
  retiring_window_ = nullptr;
  // Not waited for: the main thread may be waiting on a frame.
  RunOnMainThread(
      [old_window, window] {
        if (!(SDL_GetWindowFlags(old_window) & SDL_WINDOW_FULLSCREEN)) {
          int x = 0, y = 0;
          SDL_GetWindowPosition(old_window, &x, &y);
          SDL_SetWindowPosition(window, x, y);
        }
        SDL_ShowWindow(window);
        SDL_RaiseWindow(window);
        SDL_DestroyWindow(old_window);
      },
      false);
  if (!now) {
    SBX_LOG_INFO("renderer: the new window is shown");
  }
}

void Renderer::LogStats() {
  auto now = Clock::now();
  if (now - last_log_ < std::chrono::seconds(5)) {
    return;
  }
  if (!base::InfoLogEnabled()) {
    // Nothing would be printed: leave the counters to run on.
    last_log_ = now;
    return;
  }
  double seconds = std::chrono::duration<double>(now - last_log_).count();
  uint64_t frames = std::max<uint64_t>(frames_presented_ + frames_skipped_, 1);
  Passes::Stats view = passes_.TakeStats();
  SBX_LOG_INFO_IF(native_renderer_log_stats,
                  "renderer: {:.0f} frames/s presented, {} skipped; per frame {:.0f} "
                  "commands, {:.0f} draws; {:.0f} drawn, {:.0f} unsupported, {:.0f} failed; {:.1f} "
                  "MB copied a frame ({:.1f} MB unchanged, not copied); {} pipelines; shaders "
                  "translated {}, failed {}, from the disk cache {}",
                  frames_presented_ / seconds, frames_skipped_, double(commands_) / frames,
                  double(draws_) / frames, double(view.drawn) / frames,
                  double(view.unsupported) / frames, double(view.failed) / frames,
                  view.mirrored_bytes / 1048576.0 / frames,
                  view.mirror_skipped_bytes / 1048576.0 / frames, view.pipelines,
                  view.shaders_translated, view.shaders_failed, view.shaders_from_disk);
  if (SBX_GET(log_shader_ports)) {
    std::vector<std::pair<uint64_t, uint64_t>> top(view.without_port.begin(),
                                                    view.without_port.end());
    std::sort(top.begin(), top.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });
    std::string names;
    for (size_t i = 0; i < std::min<size_t>(top.size(), 8); i++) {
      names += std::format(" {:016X} {:.1f};", top[i].first, double(top[i].second) / frames);
    }
    SBX_LOG_INFO("renderer: shader ports: per frame vertex {:.1f} ported, {:.1f} translated; "
                 "pixel {:.1f} ported, {:.1f} translated; {} shaders without a port{}{}",
                 double(view.shader_ports[0]) / frames, double(view.shader_ports[1]) / frames,
                 double(view.shader_ports[2]) / frames, double(view.shader_ports[3]) / frames,
                 top.size(), top.empty() ? "" : ", most drawn (draws a frame):", names);
  }
  if (view.failed) {
    static constexpr const char* kFailedDrawReasons[] = {
        "no target", "no vertex shader", "shader translation", "no index buffer",
        "constants ring full", "texture set layout", "texture set",
        "inline vertex space full"};
    std::string reasons;
    for (size_t i = 0; i < view.failed_by.size(); i++) {
      if (view.failed_by[i]) {
        reasons += std::format(" {} {:.1f};", kFailedDrawReasons[i],
                               double(view.failed_by[i]) / frames);
      }
    }
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: failed draws a frame by reason:{}", reasons);
  }
  if (SBX_GET(log_gpu_memory)) {
    SBX_LOG_INFO("renderer: GPU memory: {}", gpu_memory::Describe());
  }
  if (std::string by_tick = passes_.TakeMirrorByTick(); !by_tick.empty()) {
    uint64_t missing, most;
    Renderer_TakeListStats(missing, most);
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: mirror by tick: {}; lists replayed without a hand-over {}, "
                    "most waiting {}",
                    by_tick, missing, most);
  }
  if (SBX_GET(native_renderer_verify_mirror)) {
    SBX_LOG_INFO("renderer: mirror check: of {} ranges not copied and checked, {} "
                 "differed from guest memory ({:.1f} MB){}",
                 view.mirror_checked, view.mirror_stale, view.mirror_stale_bytes / 1048576.0,
                 view.mirror_stale ? std::format(", e.g. {} {:08X} ({} bytes)",
                                                view.mirror_stale_sample_index ? "index" : "vertex",
                                                view.mirror_stale_sample_address,
                                                view.mirror_stale_sample_size)
                                  : std::string());
  }
  SBX_LOG_INFO_IF(native_renderer_log_stats,
                  "renderer: {} targets; per frame {:.1f} clears ({:.1f} with rects), {:.1f} "
                  "resolves, {:.1f} skipped; {:.1f} draws with targets 1-3 bound, {:.1f} with "
                  "mismatched sample counts, {:.1f} with a depth bias, {:.1f} with an equal depth "
                  "test; {} resolves with unknown flags (e.g. {:08X}); {} tilings, {} tiled resolves",
                  view.targets, double(view.clears) / frames, double(view.clear_rects) / frames,
                  double(view.resolves) / frames, double(view.resolves_skipped) / frames,
                  double(view.extra_targets) / frames, double(view.mismatched_samples) / frames,
                  double(view.depth_biased) / frames, double(view.depth_equal) / frames,
                  view.resolve_unknown_flags, view.resolve_flags_sample, view.tilings,
                  view.tiled_resolves);
  frames_presented_ = frames_skipped_ = commands_ = draws_ = 0;
  const TextureCache::Stats& t = view.textures;
  SBX_LOG_INFO_IF(native_renderer_log_stats,
                  "renderer: textures: {} ({} samplers); {} loaded, {} reloaded, {:.1f} MB "
                  "(loading and hashing {:.1f} ms, at most {:.1f} ms a frame); "
                  "{} deferred (staging full), {} unsupported (e.g. format {} dimension {}), {} "
                  "of another dimension than declared; {:.0f} lookups a frame got a resolve "
                  "destination ({:.0f} of another size or format)",
                  t.textures, t.samplers, t.loaded, t.reloaded, t.loaded_bytes / 1048576.0,
                  texture_ns_ / 1e6, texture_ns_max_ / 1e6,
                  t.deferred, t.unsupported,
                  t.unsupported_sample == UINT32_MAX ? -1 : int(t.unsupported_sample >> 8),
                  t.unsupported_sample == UINT32_MAX ? -1 : int(t.unsupported_sample & 0xFF),
                  t.mismatched, double(t.resolved_hits) / frames,
                  double(t.resolved_mismatched) / frames);
  texture_ns_ = texture_ns_max_ = 0;
  SBX_LOG_INFO_IF(native_renderer_log_stats,
                  "renderer: textures: {} memcpy writes, {} textures marked written ({:.1f} "
                  "ms marking)",
                  t.writes, t.marked, mark_ns_ / 1e6);
  mark_ns_ = 0;
  if (t.unrecorded) {
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: {} textures changed in memory with no write recorded, e.g. "
                    "{:08X}, {} frames after it was first loaded",
                    t.unrecorded, t.unrecorded_sample, t.unrecorded_frames);
  }
  if (t.mismatched_sample != UINT32_MAX) {
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: e.g. a texture of format {}, dimension {}, {}x{} where the "
                    "shader declares view type {}",
                    (t.mismatched_sample >> 8) & 0xFF, t.mismatched_sample & 0xFF, t.mismatched_width,
                    t.mismatched_height, t.mismatched_sample >> 16);
  }
  SBX_LOG_INFO_IF(native_renderer_log_stats,
                  "renderer: {:.1f} draws a frame with PsParamGen;{}",
                  double(view.param_gen_draws) / frames, passes_.TakeInterfaces());
  if (view.clamped_draws) {
    const auto& c = view.clamped_sample;
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: {:.1f} draws a frame have indices outside VGT_MIN/MAX_VTX_INDX, "
                    "e.g. {}-{} against {}-{}",
                    double(view.clamped_draws) / frames, c[0], c[1], c[2], c[3]);
  }
  if (view.inline_draws) {
    const auto& t = view.inline_by_type;
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: {:.1f} inline vertex draws a frame (triangle lists {:.1f}, "
                    "strips {:.1f}, rectangle lists {:.1f}, quad lists {:.1f})",
                    double(view.inline_draws) / frames, double(t[4]) / frames, double(t[6]) / frames,
                    double(t[8]) / frames, double(t[13]) / frames);
  }
  if (view.state_compared) {
    const auto& r = view.state_repeated;
    auto share = [&](uint64_t n) { return 100.0 * double(n) / double(view.state_compared); };
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: of {:.1f} draws a frame following another draw, repeating its "
                    "viewport {:.0f}%, scissor {:.0f}%, depth bias {:.0f}%, blend constants {:.0f}%, "
                    "pipeline {:.0f}%, descriptor sets {:.0f}% (with offsets {:.0f}%), index buffer "
                    "binding {:.0f}% (buffer and type {:.0f}%)",
                    double(view.state_compared) / frames, share(r[0]), share(r[1]), share(r[2]),
                    share(r[3]), share(r[4]), share(r[5]), share(r[8]), share(r[6]), share(r[7]));
    const auto& o = view.offset_differs;
    if (view.offsets_differ) {
      SBX_LOG_INFO_IF(native_renderer_log_stats,
                      "renderer: descriptor sets repeated with other offsets for {:.0f}% of "
                      "draws: system {:.0f}%, vertex floats {:.0f}%, pixel floats {:.0f}%, "
                      "bool/loop {:.0f}%, fetch {:.0f}% (fetch alone {:.0f}%)",
                      share(view.offsets_differ), share(o[0]), share(o[1]), share(o[2]),
                      share(o[3]), share(o[4]), share(view.only_fetch_offset_differs));
    }
  }
  if (const RegisterReadStats& r = view.register_reads; r.calls) {
    auto share = [&](uint64_t n) { return 100.0 * double(n) / double(r.calls); };
    const auto& b = r.blocks_changed;
    SBX_LOG_INFO("renderer: register reads: {:.1f} a frame, of {:.0f} words a frame {:.0f} "
                 "copied (dirty), {:.1f} changed; {:.0f}% changed anything; changed by block: "
                 "2000 {:.0f}%, 2100 {:.0f}%, 2180 {:.0f}%, 2200 {:.0f}%, 2280 {:.0f}%, 2300 "
                 "{:.0f}%, 2380 {:.0f}%, fetch {:.0f}%, bool {:.0f}%, loop {:.0f}%",
                 double(r.calls) / frames, double(r.words) / frames,
                 double(r.words_copied) / frames, double(r.words_changed) / frames,
                 share(r.calls_changed), share(b[0]), share(b[1]), share(b[2]), share(b[3]),
                 share(b[4]), share(b[5]), share(b[6]), share(b[7]), share(b[8]), share(b[9]));
  }
  if (view.constants_draws) {
    const auto& r = view.constants_reused;
    auto share = [&](uint64_t n) { return 100.0 * double(n) / double(view.constants_draws); };
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: of {:.1f} draws a frame given constants, reusing the last "
                    "written system {:.0f}%, vertex floats {:.0f}%, pixel floats {:.0f}%, bool/loop "
                    "{:.0f}%, fetch {:.0f}%; {:.0f} KB written a frame",
                    double(view.constants_draws) / frames, share(r[0]), share(r[1]), share(r[2]),
                    share(r[3]), share(r[4]), double(view.constant_bytes) / frames / 1024);
    if (view.fetch_changed) {
      SBX_LOG_INFO("renderer: fetch block differed from the last written for {:.0f}% of "
                   "draws: in a texture fetch constant read {:.0f}%, a vertex fetch constant "
                   "read {:.0f}% (address only {:.0f}%), only in unread ones {:.0f}%",
                   share(view.fetch_changed), share(view.fetch_changed_texture),
                   share(view.fetch_changed_vertex), share(view.fetch_changed_vertex_address),
                   share(view.fetch_changed_unread));
    }
  }
  if (view.vertex_shader_copies) {
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: {:.1f} draws a frame got their vertex shader from the library's "
                    "patched copy in the command buffer",
                    double(view.vertex_shader_copies) / frames);
  }
  if (view.declaration_mismatches) {
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: {:.1f} draws a frame had a vertex shader patched for another "
                    "vertex declaration than the bound one ({:.1f} patched in their library call), "
                    "e.g. {} (bound {})",
                    double(view.declaration_mismatches) / frames,
                    double(view.declaration_mismatches_patched) / frames, view.declaration_sample[0],
                    view.declaration_sample[1]);
  }
  for (const std::string& line : passes_.TakeDeclarationLines()) {
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: declaration mismatch: {}", line);
  }
  if (view.base_vertex_differs) {
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: {:.1f} draws a frame have a base vertex in their item other "
                    "than VGT_INDX_OFFSET, e.g. {} and {}",
                    double(view.base_vertex_differs) / frames, int32_t(view.base_vertex_sample[0]),
                    int32_t(view.base_vertex_sample[1]));
  }
  if (view.vertex_overruns) {
    const auto& v = view.vertex_overrun_sample;
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: {:.1f} draws a frame read vertices past their fetch "
                    "constant's size, e.g. {:08X}: {} bytes, {} needed (vertex {}, stride {} words)",
                    double(view.vertex_overruns) / frames, v[0], v[1], v[2], v[3], v[4]);
  }
  if (SBX_GET(native_renderer_watch_draws)) {
    uint64_t changes, watched;
    std::vector<std::string> lines = passes_.TakeWatchLines(changes, watched);
    SBX_LOG_INFO("renderer: {} of {} main view draws changed inputs since the previous "
                 "frame", changes, watched);
    for (const std::string& line : lines) {
      SBX_LOG_INFO("renderer: changed: {}", line);
    }
  }
  if (SBX_GET(native_renderer_check_clobbers)) {
    SBX_LOG_INFO("renderer: {}", passes_.TakeClobbers());
  }
  if (SBX_GET(native_renderer_check_late_writes)) {
    SBX_LOG_INFO("renderer: {}", passes_.TakeLateWrites());
  }
  if (SBX_GET(native_renderer_check_mirror)) {
    SBX_LOG_INFO("renderer: between frames, {}", passes_.TakeMirrorChanges());
  }
  if (SBX_GET(native_renderer_log_index_ranges)) {
    SBX_LOG_INFO("renderer: {}", passes_.TakeIndexRanges());
  }
  if (SBX_GET(native_renderer_log_texture_bindings)) {
    SBX_LOG_INFO("renderer: {}", passes_.TakeTextureBindings());
  }
  if (SBX_GET(native_renderer_log_shader_lookups)) {
    SBX_LOG_INFO("renderer: {}", passes_.TakeShaderLookups());
  }
  if (view.invisible) {
    const auto& v = view.invisible_sample;
    SBX_LOG_INFO_IF(native_renderer_log_stats,
                    "renderer: {:.0f} draws a frame skipped as invisible, e.g. "
                    "viewport {},{} {}x{}, scissor {},{} {}x{}",
                    double(view.invisible) / frames, v[0] & 0x7FFFFFFF, v[1], v[2], v[3], v[4], v[5],
                    v[6], v[7]);
  }
  last_log_ = now;
}

// Render thread only. Null until the first frame, and if it can't run.
Renderer* g_renderer = nullptr;
bool g_failed = false;
// For other threads (Renderer_OnExit).
std::atomic<Renderer*> g_running{nullptr};

// From the command hooks; Renderer_EndFrame gets none.
uint8_t* g_base = nullptr;

// noinline: inlined, Init's stack frame cost ~2% of the render thread on
// every GetRenderer call.
[[gnu::noinline]] void StartRenderer() {
  g_renderer = new Renderer();
  if (!g_base || !g_renderer->Init(g_base)) {
    SBX_LOG_ERROR("renderer: couldn't start; continuing without it");
    g_failed = true;
    g_renderer = nullptr;  // leaked: may hold objects already made
  }
  g_running = g_renderer;
}

Renderer* GetRenderer() {
  if (!g_renderer && !g_failed) {
    StartRenderer();
  }
  return g_renderer;
}

}  // namespace

void Renderer_OnCommand(uint8_t* base, uint32_t id, uint32_t payload, uint32_t arg1,
                        uint32_t arg2) {
  g_base = base;
  Buffers_OnCommand(base, id, payload, arg1);
  if (Renderer* active = GetRenderer()) {
    active->OnCommand(id, arg1);
  }
}

void Renderer_AfterCommand(uint8_t* base, uint32_t id, uint32_t payload, uint32_t arg1,
                           uint32_t arg2) {
  if (!(IsDraw(id) || id == 25 || id == 26 || id == 32 || id == 33)) {
    return;
  }
  if (Renderer* active = GetRenderer()) {
    active->AfterCommand(base, id, payload, arg1);
  }
}

void Renderer_InlineDraw(uint8_t* base, uint32_t type, uint32_t count, uint32_t stride,
                         uint32_t data) {
  if (Renderer* active = GetRenderer()) {
    active->InlineDraw(base, type, count, stride, data);
  }
}

void Renderer_TiledResolve(uint8_t* base, uint32_t device, uint32_t flags, uint32_t rect,
                           uint32_t destination, uint32_t point, uint32_t clear_color,
                           float clear_z, uint32_t tile, uint32_t tiles) {
  if (Renderer* active = GetRenderer()) {
    active->TiledResolve(base, device, flags, rect, destination, point, clear_color, clear_z,
                           tile, tiles);
  }
}

void Renderer_FrontBufferResolve(uint8_t* base, uint32_t device, uint32_t front_buffer) {
  g_base = base;
  if (Renderer* active = GetRenderer()) {
    active->FrontBufferResolve(base, device, front_buffer);
  }
}

void Renderer_DrawMovie(uint8_t* base, uint32_t device, uint32_t width, uint32_t height,
                        const uint8_t* y, const uint8_t* u, const uint8_t* v) {
  g_base = base;
  if (Renderer* active = GetRenderer()) {
    active->DrawMovie(base, device, {width, height, y, u, v});
  }
}

void Renderer_OnExit() {
  if (Renderer* running = g_running.load()) {
    running->SaveCaches();
  }
}

void Renderer_EndFrame() {
  if (!g_base) {
    return;
  }
  if (Renderer* active = GetRenderer()) {
    active->EndFrame();
  }
}

namespace {
std::atomic<bool> g_between_ticks_loop{false};
}  // namespace

void Renderer_SetBetweenTicksLoop(bool running) {
  g_between_ticks_loop.store(running, std::memory_order_release);
}

bool Renderer_BetweenTicksLoop() {
  return g_between_ticks_loop.load(std::memory_order_acquire);
}

bool Renderer_NextBetweenTicks(std::chrono::steady_clock::time_point& at) {
  return g_renderer && g_renderer->NextBetweenTicks(at);
}

void Renderer_DrawBetweenTicks() {
  if (g_renderer) {
    g_renderer->DrawBetweenTicks();
  }
}

}  // namespace renderer
