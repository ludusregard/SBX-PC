// The passes' settings, and Passes' frame flow: Init and Shutdown, BeginFrame
// and EndFrame, and the switches and counts the renderer reads or sets. What a
// frame draws is in the other passes_*.cpp, its state in passes_state.h.

#include "renderer/passes_state.h"

#include "base/log.h"
#include "renderer/disk_cache.h"
#include "renderer/kept_patches.h"
#include "renderer/xbox_gamma_table.h"
#include "base/settings.h"

#include <thread>
#include <format>

SBX_SETTING_DECLARE(std::string, log_level);  // base/log.cpp

SBX_SETTING_DECLARE(bool, native_renderer_log_stats);  // renderer/renderer.cpp
SBX_SETTING_DECLARE(bool, native_renderer_log_details);  // renderer/renderer.cpp
SBX_SETTING_DECLARE(bool, native_renderer_no_alpha_test_pipelines);  // renderer/passes_pipelines.cpp
SBX_SETTING_BOOL(tick_replay_light_lag_fix, true, "Graphics", "Game/Frame Rate",
                 "Car light slots the game uploads a tick late (taken before it moves its "
                 "lights) get this tick's values on tick frames (and so on the frames between "
                 "drawn from them), so lights don't trail their cars. Tick replay "
                 "(experimental): needs it on or check.");
SBX_SETTING_BOOL(tick_replay_reflection_map, true, "Graphics", "Game/Frame Rate",
                 "Frames between ticks draw the car paint's reflection map again from its "
                 "camera moved to the frame's point (with the car and the main camera), so "
                 "the reflections don't slide and jump at the tick rate. Off: drawn as the "
                 "tick drew it. Needs tick replay (experimental) on.");
// Direct3D 9's pixel centers: positions moved by half a pixel where the game
// asks for integer centers.
SBX_SETTING_BOOL(half_pixel_offset, true, "Renderer", "Renderer",
                 "Direct3D 9's half-pixel offset.");
SBX_SETTING_BOOL(native_renderer_warm_pipelines, true, "Renderer", "Caching",
                 "Builds earlier sessions' pipelines at start.",
                 sbx::kRestart);

SBX_SETTING_STRING(xbox_gamma, "hdtv", "Graphics", "Enhancements/Post-Process",
                   "Xbox 360 display gamma. Off: sRGB.");

// 3D surfaces' textures (model, course and glass materials): at least this
// anisotropy, and a mip bias on top of the game's.
SBX_SETTING_STRING(anisotropic_filtering, "16x", "Graphics", "Renderer/Textures", "");
SBX_SETTING_BOOL(cas, false, "Graphics", "Enhancements/Post-Process",
                 "AMD FidelityFX CAS sharpening.");
SBX_SETTING_DOUBLE(cas_sharpness, 0.5, "Graphics", "Enhancements/Post-Process", "0.0-1.0.");
// The race's final color: the GT7 curve's highlight roll-off instead of the
// game's clamp to 1, and a percentile auto-exposure.
SBX_SETTING_STRING(tone_mapping, "off", "Graphics", "Enhancements/Tone Mapping", "");
// With --ao: CORTAO's occlusion (shaders/cortao/) in place of XeGTAO's,
// on XeGTAO's depth, normals, history and apply.
SBX_SETTING_STRING(ao_method, "cortao", "Graphics", "Enhancements/Ambient Occlusion", "");
SBX_SETTING_BOOL(ssgi, false, "Graphics", "Enhancements/Ambient Occlusion",
                 "One bounce of light between surfaces (SSGI). With --ao.");
SBX_SETTING_DOUBLE(cortao_backface_boost, 1.0, "Graphics", "Enhancements/Ambient Occlusion",
                   "0.0-1.0. Higher: darker contact shadows under thin edges.");
SBX_SETTING_DOUBLE(tone_mapping_exposure, 0.0, "Graphics", "Enhancements/Tone Mapping", "Stops.");
SBX_SETTING_INT(hdr_peak_nits, 0, "Graphics", "Enhancements/HDR",
                "The display's peak, in nits. 0: what it reports (1000 on Vulkan).");
SBX_SETTING_INT(hdr_paper_white, 200, "Graphics", "Enhancements/HDR",
                "Nits for white: the HUD, menus, movies and the game's own white.");
SBX_SETTING_BOOL(auto_exposure, false, "Graphics", "Enhancements/Tone Mapping", "");
SBX_SETTING_DOUBLE(auto_exposure_key, 0.18, "Graphics", "Enhancements/Tone Mapping",
                   "The average luminance it aims for.");
SBX_SETTING_DOUBLE(auto_exposure_range, 1.5, "Graphics", "Enhancements/Tone Mapping",
                   "Stops either way.");
SBX_SETTING_DOUBLE(auto_exposure_low, 0.5, "Graphics", "Enhancements/Tone Mapping",
                   "Lower percentile averaged (0.0-1.0).");
SBX_SETTING_DOUBLE(auto_exposure_high, 0.95, "Graphics", "Enhancements/Tone Mapping",
                   "Upper percentile averaged (0.0-1.0).");
SBX_SETTING_DOUBLE(auto_exposure_speed, 1.5, "Graphics", "Enhancements/Tone Mapping",
                   "Adaptation per second (darkening is half as fast).");
SBX_SETTING_DOUBLE(mip_bias, 0.0, "Graphics", "Renderer/Textures", "Negative is sharper.");
// The game's small buffers: "auto" at the resolution's scale (as the game's
// other targets), or 1x, 2x, 4x their own size (4096 a side at most).
// A renderer reload.
SBX_SETTING_STRING(shadow_quality, "auto", "Graphics", "Renderer/Game Buffers",
                   "The shadow and light maps. Above 1x the shadows are filtered.");
SBX_SETTING_STRING(reflection_quality, "auto", "Graphics", "Renderer/Game Buffers",
                   "The car paint's reflection map.");
SBX_SETTING_STRING(projected_texture_quality, "auto", "Graphics", "Renderer/Game Buffers",
                   "The projected texture and the motion blur's velocity.");
SBX_SETTING_STRING(mirror_quality, "auto", "Graphics", "Renderer/Game Buffers",
                   "The rear-view mirror.");

namespace renderer {

int GameBufferTimes(const std::string& value) {
  // "2x" and so on. Older settings files hold bare numbers: 1 reads as
  // auto, larger ones as that multiple, at most 4.
  const int times = std::atoi(value.c_str());
  if (times == 1 && value.find('x') == std::string::npos) {
    return 0;
  }
  return times > 4 ? 4 : times == 1 || times == 2 || times == 4 ? times : 0;
}

Passes::Passes() : state_(std::make_unique<State>()) {
  std::memset(state_->regs.values, 0, sizeof(state_->regs.values));  // see ReadRegisters
}
Passes::~Passes() = default;

bool Passes::Init(gpu::Device* device, uint8_t* base, uint32_t frames_in_flight,
                  float resolution_scale, float aspect, float hud_center) {
  State& s = *state_;
  s.gpu_device = device;
  const gpu::DeviceCaps& caps = device->caps();
  s.scale = resolution_scale > 0.0f ? resolution_scale : 1.0f;
  s.buffer_quality = {float(GameBufferTimes(SBX_GET(shadow_quality))),
                      float(GameBufferTimes(SBX_GET(projected_texture_quality))),
                      float(GameBufferTimes(SBX_GET(reflection_quality))),
                      float(GameBufferTimes(SBX_GET(mirror_quality)))};
  g_line_width =
      caps.wide_lines ? std::clamp(s.scale, 1.0f, std::max(1.0f, caps.max_line_width)) : 1.0f;
  s.aspect = aspect > 0.0f ? aspect : 1.0f;
  s.anchor_hud = s.aspect < 1.0f;
  // The frame 1280 x aspect wide (or 720 / aspect tall) in guest pixels; the
  // HUD's 16:9 box in its middle at the plain scale.
  s.screen_scale = {s.scale * std::max(s.aspect, 1.0f), s.scale * std::max(1.0f / s.aspect, 1.0f)};
  s.ui_scale = s.scale;
  const float frame_width = float(kShownWidth) * s.screen_scale.x;
  const float box_width = float(kShownWidth) * s.ui_scale;
  g_line_target[0] = frame_width;
  g_line_target[1] = float(kShownHeight) * s.screen_scale.y;
  s.ui_offset[0] = std::clamp(frame_width * hud_center - box_width * 0.5f, 0.0f,
                              std::max(frame_width - box_width, 0.0f));
  s.ui_offset[1] = float(kShownHeight) * (s.screen_scale.y - s.ui_scale) * 0.5f;
  const float upscale = float(kShownWidth) / float(kMainViewWidth);
  s.main_view_scale = s.scale == 1.0f && s.aspect == 1.0f
                          ? Scale2{}
                          : Scale2{s.screen_scale.x * upscale, s.screen_scale.y * upscale};
  s.main_view_boxed_scale =
      s.scale == 1.0f ? Scale2{} : Scale2{s.scale * upscale, s.scale * upscale};
  s.main_view_render_scale = {s.main_view_scale.x * s.upscale_ratio,
                              s.main_view_scale.y * s.upscale_ratio};
  s.shown_extent = State::ScaledBy(gpu::Extent2D{kShownWidth, kShownHeight}, s.screen_scale);
  // The screens are drawn at ui_scale (the frame's at 16:9).
  s.menu_texture_filtering = s.ui_scale != 1.0f;
  SBX_LOG_INFO("renderer: menu texture filtering {} (HUD at {}x)",
               s.menu_texture_filtering ? "on" : "off", s.ui_scale);
  s.main_view_extent =
      State::ScaledBy(gpu::Extent2D{kMainViewWidth, kMainViewHeight}, s.main_view_scale);
  SBX_LOG_INFO("renderer: resolution scale {}, aspect {:.4f} of 16:9: frame {}x{}, 3D view {}x{}, "
               "HUD {}x{} at {},{}",
               s.scale, s.aspect, s.shown_extent.width, s.shown_extent.height,
               s.main_view_extent.width, s.main_view_extent.height,
               std::lround(kShownWidth * s.ui_scale), std::lround(kShownHeight * s.ui_scale),
               std::lround(s.ui_offset[0]), std::lround(s.ui_offset[1]));
  s.guest_base = base;
  s.frames_in_flight = frames_in_flight;
  const std::string& log_level = SBX_GET(log_level);
  s.collect_interfaces = log_level == "trace" || log_level == "debug" || log_level == "info";
  if (!s.CreateGuestMemoryMirror()) {
    return false;
  }
  const std::string& gamma = SBX_GET(xbox_gamma);
  if (gamma == "hdtv") {
    s.gamma_values = kXboxGammaHdtv;
  } else if (gamma == "power") {
    s.gamma_values = kXboxGammaPower;
  } else if (gamma != "off") {
    SBX_LOG_WARN("renderer: --xbox_gamma={}: not off, hdtv or power; off", gamma);
  }
  if (!s.CreateImage(s.shown, gpu::TextureType::k2D, gpu::ViewType::k2D, kShownFormat,
                     {s.shown_extent.width, s.shown_extent.height, 1}, 1,
                     gpu::kTextureCopySource | gpu::kTextureCopyDest | gpu::kTextureSampled |
                         (s.gamma_values ? gpu::kTextureStorage : 0),
                     gpu::kAspectColor) ||
      (s.gamma_values && !s.CreateGammaResources()) || !s.CreateRings() || !s.CreateDescriptors() ||
      !s.CreateDummyTextures() || !s.CreateResolveResources() ||
      !s.textures.Init(device, frames_in_flight)) {
    SBX_LOG_ERROR("renderer: couldn't create the passes' resources");
    return false;
  }
  ShaderFeatures features;
  features.max_storage_buffer_range =
      uint32_t(std::min<uint64_t>(caps.max_storage_buffer_range, UINT32_MAX));
  features.clip_distance = caps.clip_distance;
  features.cull_distance = caps.cull_distance;
  features.demote_to_helper_invocation = caps.demote_to_helper_invocation;
  s.shaders = std::make_unique<ShaderCache>(features);
  if (std::filesystem::path directory = DiskCacheDirectory(); !directory.empty()) {
    s.shaders->OpenDiskCache(directory / "shaders.bin");
    // Each API's driver cache in its own file (Vulkan's keeps the old name).
    s.pipeline_cache_file =
        directory / (caps.api == gpu::Api::kVulkan
                         ? std::string("pipelines.bin")
                         : std::format("pipelines_{}.bin", gpu::ApiName(caps.api)));
  }
  s.OpenPipelineCache();
  if (std::filesystem::path directory = DiskCacheDirectory(); !directory.empty()) {
    s.pipeline_list.Open(directory / "pipeline_list.bin", kPipelineStateWords);
    if (SBX_GET(native_renderer_warm_pipelines)) {
      s.StartPipelineWarmUp();
    }
  }
  return true;
}

void Passes::Shutdown() {
  State& s = *state_;
  s.warm_stop = true;
  while (!s.warm_done) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  if (s.gpu_device) {
    s.gpu_device->WaitIdle();
    s.SavePipelineCache();
  }
  state_ = std::make_unique<State>();
}

std::vector<TextureCache::ResolveSeed> Passes::TakeResolveSeeds() const {
  return state_->textures.ResolveSeeds();
}

void Passes::Seed(const std::vector<TextureCache::ResolveSeed>& seeds) {
  State& s = *state_;
  if (!s.gpu_device || seeds.empty()) {
    return;
  }
  gpu::CommandList* commands = s.gpu_device->BeginImmediate();
  size_t made = 0;
  for (const TextureCache::ResolveSeed& seed : seeds) {
    TextureCache::ResolveDestination dest;
    if (!s.textures.GetResolveDestination(seed.fetch, seed.scale, dest) || !dest.fresh) {
      continue;
    }
    gpu::Layout layout = gpu::Layout::kUndefined;
    Transition(commands, dest.image, gpu::kAspectColor, layout, gpu::Layout::kCopyDest);
    const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    commands->ClearColorTexture(dest.image, gpu::Layout::kCopyDest, clear,
                                {gpu::kAspectColor, 0, 1, 0, 1});
    Transition(commands, dest.image, gpu::kAspectColor, layout, gpu::Layout::kShaderRead);
    made++;
  }
  s.gpu_device->SubmitImmediate(commands);
  SBX_LOG_INFO("renderer: {} resolve destinations made again, cleared", made);
}

void Passes::FillMirrors(uint8_t* base) {
  State& s = *state_;
  // Only the guest memory that's readable (pages the game never allocated
  // aren't).
  const std::vector<std::pair<uint32_t, uint32_t>> readable =
      ReadablePhysicalRanges(PhysicalHostAddress(base, 0), kPhysicalMemorySize);
  uint64_t bytes = 0;
  for (State::GuestMirror& mirror : s.mirrors) {
    if (!mirror.mapped) {
      continue;
    }
    for (auto [start, end] : readable) {
      std::memcpy(mirror.mapped + start, PhysicalHostAddress(base, start), end - start);
      mirror.Written(start, end - start);
    }
    mirror.copied.clear();
  }
  for (auto [start, end] : readable) {
    bytes += end - start;
  }
  for (auto& pending : s.mirror_pending) {
    pending.clear();
  }
  SBX_LOG_INFO("renderer: guest memory mirrors filled ({} MB readable)", bytes >> 20);
}

void Passes::SaveCaches() {
  State& s = *state_;
  s.warm_stop = true;
  s.SavePipelineCache();
}

void Passes::BeginFrame(uint32_t frame_index) {
  State& s = *state_;
  if (s.warm_taken < s.warm_queued) {
    s.TakeWarmPipelines();
  }
  s.MaybeSavePipelineCache();
  s.frame = frame_index;
  s.ring_offset = 0;
  s.rings[frame_index].block = 0;
  s.rendering = false;
  s.recorded.valid = false;
  s.bound_color = s.bound_depth = nullptr;
  std::fill(std::begin(s.last_constants.valid), std::end(s.last_constants.valid), false);
  s.main_view = nullptr;
  s.front = nullptr;
  s.screen_frame = false;
  if (s.aspect != 1.0f) {
    // The frame's 3D view is drawn again each frame (ClearOutsideHud).
    for (auto& [key, target] : s.targets) {
      if (target.screen) {
        target.wide_content = false;
      }
    }
  }
  if ((s.cmaa2 || s.fxaa || s.frame_blend.strength > 0) && s.main_view_resolves &&
      s.logged_main_view_resolves.insert(s.main_view_resolves).second) {
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: cmaa2: a frame resolved the main view's color {} times "
                    "(--aa_resolve={})",
                    s.main_view_resolves, s.cmaa2_at);
  }
  s.main_view_resolves = 0;
  s.upscaled = false;
  s.frame_serial++;
  s.BeginConstantDedupe();
  // Tick replay: a frame between ticks records nothing.
  s.kept_recording_on = false;
  if (!s.drawing_kept) {
    s.subtick_check.BeginFrame();
    s.keeper.BeginFrame(s.frame_serial, s.frame);
    const std::shared_ptr<const subtick::TickListInfo> info = subtick::TickTags_Replaying();
    s.kept_recording_on = s.keeper.recording() && s.mirror_by_tick &&
                          subtick::TickReplay_Mode() == subtick::TickReplayMode::kOn && info &&
                          info->logic_pass;
    BuildLightLag(s.light_lag, info.get());
  } else {
    s.light_lag.active = false;
  }
  s.sampled_pages.clear();
  s.feedback_recording.clear();
  if (s.kept_recording_on) {
    if (s.kept_registers.empty()) {
      ReadRegisterNumbers(s.kept_registers);
      device_api::MergedRegisterNumbers(s.kept_registers);
      s.kept_registers.push_back(reg::kIndexOffset);
      std::sort(s.kept_registers.begin(), s.kept_registers.end());
      s.kept_registers.erase(std::unique(s.kept_registers.begin(), s.kept_registers.end()),
                             s.kept_registers.end());
      std::erase_if(s.kept_registers,
                    [](uint32_t r) { return r >= guest_gpu::RegisterFile::kRegisterCount; });
    }
    State::KeptRun& run = s.kept_recording;
    run.Clear();
    run.frame_serial = s.frame_serial;
    run.start.resize(s.kept_registers.size());
    for (size_t i = 0; i < s.kept_registers.size(); i++) {
      run.start[i] = s.regs.values[s.kept_registers[i]];
    }
    s.kept_shadow = run.start;
  }
  {
    const auto now = std::chrono::steady_clock::now();
    if (s.last_frame_start.time_since_epoch().count()) {
      s.frame_ms = std::clamp(
          std::chrono::duration<float, std::milli>(now - s.last_frame_start).count(), 1.0f,
          100.0f);
    }
    s.last_frame_start = now;
  }
  // This frame's jitter: Halton 2,3 (from index 1), centered on the pixel.
  s.jittered = s.upscale && s.upscaler && s.upscaled_frame + 1 == s.frame_serial;
  if (s.jittered) {
    s.jitter_index = s.jitter_index % s.JitterPhases() + 1;
    auto halton = [](uint32_t index, uint32_t base) {
      float result = 0.0f, fraction = 1.0f;
      for (; index > 0; index /= base) {
        fraction /= float(base);
        result += fraction * float(index % base);
      }
      return result;
    };
    s.jitter[0] = halton(s.jitter_index, 2) - 0.5f;
    s.jitter[1] = halton(s.jitter_index, 3) - 0.5f;
  } else {
    s.jitter[0] = s.jitter[1] = 0.0f;
  }
  {
    const std::string& filtering = SBX_GET(anisotropic_filtering);
    const uint32_t anisotropy = filtering == "2x"    ? 2
                                : filtering == "4x"  ? 4
                                : filtering == "8x"  ? 8
                                : filtering == "16x" ? 16
                                                     : 1;
    // DLSS's recommended bias on top: log2(render / output) - 1, -1 for DLAA.
    const float upscale_bias = s.jittered ? std::log2(s.upscale_ratio) - 1.0f : 0.0f;
    s.textures.set_surface_filtering(anisotropy, float(SBX_GET(mip_bias)) + upscale_bias);
  }
  // --hdr needs the final color unclamped, so the GT7 path.
  s.tone_mapping = SBX_GET(tone_mapping) == "gt7" || s.hdr.on;
  s.cortao = SBX_GET(ao_method) == "cortao";
  s.final_color_target = nullptr;
  s.frame_resolves.clear();
  s.mirrored.clear();
  s.used_mirrored.clear();
  s.mirror_frames++;
  if (s.mirror_by_tick) {
    Buffers_KeepSegments(s.MirrorPerDraw());
    s.MirrorByTickFrameStart(s.guest_base);
  }
  if (Buffers_LogPhysicalWrites()) {
    Buffers_OnFrameStart([&s](uint32_t start, uint32_t end) { return s.textures.Holds(start, end); });
  }
  if (s.log_texture_bindings) {
    s.binding_counts.frames++;
  }
  if (s.log_shader_lookups) {
    s.lookup_counts.frames++;
  }
  if (s.log_index_ranges) {
    // Writes since the last frame's start (memcpys into the physical views).
    Buffers_NewestWrite(0, 0);
    State::IndexRangeCounts& c = s.index_range_counts;
    c.frames++;
    c.writes += Buffers_Sequence() - c.frame_sequence;
    c.frame_sequence = Buffers_Sequence();
  }
  s.inline_offset = 0;
  s.fan_offset = 0;
  s.mirrored_hashes.clear();
  s.clobber_ranges.clear();
  s.clobber_longest = 0;
  s.id_draws.clear();
  s.id_drawn = false;
  s.watched_this_frame.clear();
  s.frame_pixel_shaders.clear();
  s.id_target = nullptr;
  s.id_extent = {};
  s.id_view_draw = 0;
  s.id_legend_frame.clear();
  s.id_legend_index.clear();
  s.id_materials.clear();
  for (State::LastTextureSet& last : s.last_texture_sets) {
    last.set = nullptr;
  }
  s.gpu_device->ResetPool(s.resolve_pools[frame_index]);
  if (s.object_motion.made) {
    s.gpu_device->ResetPool(s.object_motion.pools[frame_index]);
  }
  s.textures.set_hold_writes(s.drawing_kept);
  s.textures.BeginFrame(frame_index);
  // After the texture cache's: the sets kept unless it destroyed views.
  s.BeginTextureSets();
  s.skip_always_alpha_test = SBX_GET(native_renderer_no_alpha_test_pipelines);
}

gpu::CommandList* Passes::EndUploads() {
  State& s = *state_;
  // The GPU-memory mirrors' copies go first, before the frame reads them.
  for (const State::GuestMirror& mirror : s.mirrors) {
    if (!mirror.dirty.empty()) {
      s.CopyMirrorsToDevice(s.textures.UploadCommands());
      break;
    }
  }
  return s.textures.EndUploads();
}

void Passes::set_skip_motion_blur(bool skip) {
  state_->skip_motion_blur = skip;
}

void Passes::set_hide_hud(bool hide) {
  state_->hide_hud = hide;
}

std::vector<uint64_t> Passes::main_view_pixel_shaders() const {
  return state_->last_pixel_shaders;
}

void Passes::set_skip_repeated_state(bool skip) {
  state_->skip_repeated_state = skip;
}

void Passes::set_reuse_constants(bool reuse) {
  state_->reuse_constants = reuse;
}

void Passes::set_reuse_texture_sets(bool reuse) {
  state_->reuse_texture_sets = reuse;
}

void Passes::set_keep_texture_sets(bool keep) {
  state_->keep_texture_sets = keep;
}

void Passes::set_dedupe_constants(bool dedupe) {
  state_->dedupe_constants = dedupe;
}

void Passes::set_cache_shader_lookups(bool cache) {
  state_->cache_shader_lookups = cache;
}

std::vector<uint32_t> Passes::resolve_addresses() const {
  std::vector<uint32_t> addresses;
  for (const State::Resolved& r : state_->frame_resolves) {
    if (std::find(addresses.begin(), addresses.end(), r.address) == addresses.end()) {
      addresses.push_back(r.address);
    }
  }
  return addresses;
}

gpu::Extent2D Passes::EndFrame(gpu::CommandList* commands, int32_t show_resolve, bool dump,
                               const std::string& dump_prefix, bool dump_resolves) {
  timings::GpuScope timed(commands, timings::kOutput);  // F3
  State& s = *state_;
  bool kept = false;
  if (s.keeper.recording()) {
    // Tick replay: the frame recorded; a readback frame isn't kept.
    if (dump || s.record_draws) {
      s.keeper.NotKeepable("a frame dump");
    }
    // Nor one whose draws name an object its list released.
    if (s.kept_recording_on && !subtick::TickTags_Released().empty()) {
      std::vector<uint32_t> released = subtick::TickTags_Released();
      std::sort(released.begin(), released.end());
      const State::KeptRun& run = s.kept_recording;
      for (size_t i = 0; i < run.words.size(); i++) {
        if (i % kKeptDeviceWordCount < kKeptObjectWords && run.words[i] &&
            std::binary_search(released.begin(), released.end(), run.words[i])) {
          s.keeper.NotKeepable("an object it draws with released");
          break;
        }
      }
    }
    kept = s.keeper.EndFrame();
  }
  if (!s.drawing_kept) {
    s.subtick_check.EndFrame();
  }
  if (!s.drawing_kept && Renderer_ReplayingLogicList()) {
    // The frames until the next tick are drawn from this one, or as today.
    if (kept && s.kept_recording_on) {
      std::swap(s.kept_run, s.kept_recording);
      s.kept_run.valid = true;
      s.kept_run.mirror = s.front_mirror;
      s.feedback_run = s.feedback_recording;
      KeptPatches_OnTickKept(s.keeper.kept());
    } else {
      s.kept_run.Clear();
      s.feedback_run.clear();
    }
    s.kept_recording.Clear();
    s.feedback_recording.clear();
  }
  s.kept_recording_on = false;
  s.EndRendering(commands);
  if (Buffers_LogPhysicalWrites()) {
    Buffers_OnFrameEnd();
  }
  s.RestoreGlowHistory(commands);
  s.EndFeedback(commands);
  s.last_frame_resolves = s.frame_resolves.size();
  if (s.log_glow) {
    s.LogGlow();
  }
  if (s.check_late_writes && s.last_base) {
    uint8_t* base = s.last_base;
    for (const State::CopiedRange& r : s.copied_ranges) {
      s.late_checked++;
      if (base::Hash64(PhysicalHostAddress(base, r.address), r.size) != r.hash) {
        s.late_written++;
        s.late_by_shader[r.vertex_shader]++;
        if (s.late_sample.empty()) {
          s.late_sample = std::format("{} {:08X} ({} bytes) of vs {:016X}",
                                      r.index ? "index" : "vertex", r.address, r.size,
                                      r.vertex_shader);
        }
      }
    }
  }
  s.copied_ranges.clear();
  s.last_pixel_shaders = s.frame_pixel_shaders;
  // --shader_id_view's legend, the most drawn first.
  s.id_legend = s.id_legend_frame;
  std::stable_sort(s.id_legend.begin(), s.id_legend.end(),
                   [](const ShaderIdEntry& a, const ShaderIdEntry& b) { return a.draws > b.draws; });
  // The frame's resolves, now and then, to pick one to show.
  if (s.frames++ % 1200 == 600 && !s.frame_resolves.empty() &&
      SBX_GET(native_renderer_log_stats)) {
    std::string list;
    for (size_t i = 0; i < s.frame_resolves.size(); i++) {
      const State::Resolved& r = s.frame_resolves[i];
      list += std::format("{}{}: {:08X} format {} {}x{} flags {:X}", i ? "; " : "", i, r.address,
                          r.format, r.extent.width, r.extent.height, r.flags);
    }
    SBX_LOG_INFO("renderer: this frame's resolves: {}", list);
  }
  gpu::Texture* shown = s.shown.image;
  Transition(commands, shown, gpu::kAspectColor, s.shown_layout, gpu::Layout::kCopyDest);
  gpu::Extent2D extent = s.main_view_extent;
  if (show_resolve >= 0 && size_t(show_resolve) < s.frame_resolves.size()) {
    // A resolve destination, as is.
    const State::Resolved& resolved = s.frame_resolves[show_resolve];
    extent = {std::min(resolved.extent.width, s.shown_extent.width),
              std::min(resolved.extent.height, s.shown_extent.height)};
    gpu::Layout layout = gpu::Layout::kShaderRead;
    Transition(commands, resolved.image, gpu::kAspectColor, layout, gpu::Layout::kCopySource);
    gpu::TextureBlit blit;
    blit.src = {gpu::kAspectColor, 0, 0, 1};
    blit.src_offsets[1] = {int32_t(extent.width), int32_t(extent.height), 1};
    blit.dst = blit.src;
    blit.dst_offsets[1] = blit.src_offsets[1];
    commands->BlitTexture(resolved.image, gpu::Layout::kCopySource, shown, gpu::Layout::kCopyDest,
                          {&blit, 1}, gpu::Filter::kNearest);
    Transition(commands, resolved.image, gpu::kAspectColor, layout, gpu::Layout::kShaderRead);
  } else if (Target* front = s.front) {
    // The frame as the game resolves it to the front buffer.
    s.EndRendering(commands);
    gpu::Extent2D front_extent = State::ScaledBy(s.front_extent, front->scale);
    extent = {std::min({front_extent.width, front->extent.width, s.shown_extent.width}),
              std::min({front_extent.height, front->extent.height, s.shown_extent.height})};
    s.ClearOutsideHud(commands, *front, extent);
    // --aa_debug, if no earlier spot drew it this frame.
    s.ShowAaDebug(commands, *front, extent);
    // --ao_debug: its view drawn over the frame first.
    s.DrawXeGTAODebug(commands, *front, extent);
    // --shader_id_view: each 3D surface in its shader's (or material's) color.
    s.DrawShaderIdView(commands, *front, extent);
    Transition(commands, front->image.image, front->aspects(), front->layout,
               gpu::Layout::kCopySource);
    if (front->samples == gpu::SampleCount::k1) {
      gpu::TextureBlit blit;
      blit.src = {gpu::kAspectColor, 0, 0, 1};
      blit.src_offsets[1] = {int32_t(extent.width), int32_t(extent.height), 1};
      blit.dst = blit.src;
      blit.dst_offsets[1] = blit.src_offsets[1];
      commands->BlitTexture(front->image.image, gpu::Layout::kCopySource, shown,
                            gpu::Layout::kCopyDest, {&blit, 1}, gpu::Filter::kNearest);
    } else if (front->format == kShownFormat) {  // a resolve doesn't convert
      gpu::TextureCopy region;                   // a resolve's region
      region.src = {gpu::kAspectColor, 0, 0, 1};
      region.dst = region.src;
      region.extent = {extent.width, extent.height, 1};
      commands->ResolveTexture(front->image.image, gpu::Layout::kCopySource, shown,
                               gpu::Layout::kCopyDest, region.src, region.dst, region.src_offset,
                               region.dst_offset, region.extent);
    }
  } else if (Target* main = s.main_view) {
    // The main view's drawn part, its samples averaged.
    s.EndRendering(commands);
    s.ShowAaDebug(commands, *main, s.MainViewDrawn(*main));  // if not drawn yet
    Transition(commands, main->image.image, main->aspects(), main->layout,
               gpu::Layout::kCopySource);
    extent = s.MainViewDrawn(*main);
    if (main->samples == gpu::SampleCount::k1) {  // --msaa=false
      gpu::TextureBlit blit;
      blit.src = {gpu::kAspectColor, 0, 0, 1};
      blit.src_offsets[1] = {int32_t(extent.width), int32_t(extent.height), 1};
      blit.dst = blit.src;
      blit.dst_offsets[1] = blit.src_offsets[1];
      commands->BlitTexture(main->image.image, gpu::Layout::kCopySource, shown,
                            gpu::Layout::kCopyDest, {&blit, 1}, gpu::Filter::kNearest);
    } else {
      gpu::TextureCopy region;  // a resolve's region
      region.src = {gpu::kAspectColor, 0, 0, 1};
      region.dst = region.src;
      region.extent = {extent.width, extent.height, 1};
      commands->ResolveTexture(main->image.image, gpu::Layout::kCopySource, shown,
                               gpu::Layout::kCopyDest, region.src, region.dst, region.src_offset,
                               region.dst_offset, region.extent);
    }
  } else {
    // No main view this frame (menus): dark blue.
    const float color[4] = {0.0f, 0.05f, 0.15f, 1.0f};
    gpu::ClearRange range{gpu::kAspectColor, 0, 1, 0, 1};
    commands->ClearColorTexture(shown, gpu::Layout::kCopyDest, color, range);
  }
  if (s.hdr.on) {
    s.ApplyHdrOutput(commands, extent, true);
  }
  if (s.gamma_pipeline) {
    s.ApplyGamma(commands);
  }
  if (s.hdr.on) {
    s.ApplyHdrOutput(commands, extent, false);
  }
  Transition(commands, shown, gpu::kAspectColor, s.shown_layout, gpu::Layout::kCopySource);
  if (dump) {
    if (!s.id_draws.empty()) {
      s.DrawIds(commands);
    }
    s.RecordDump(commands, extent, dump_prefix, dump_resolves);
    if (dump_resolves && s.last_base) {
      s.DumpGuestResolves();
    }
  }
  return extent;
}

size_t Passes::frame_resolve_count() const {
  return state_->last_frame_resolves;
}

gpu::Texture* Passes::shown() const {
  const State& s = *state_;
  if (s.display_angle.frame == s.frame_serial) {
    return s.display_angle.out.image;
  }
  const State::Hdr& h = s.hdr;
  return h.on && h.out_ready ? h.out.image : s.shown.image;
}

Passes::Stats Passes::TakeStats() {
  Stats stats = state_->stats;
  stats.textures = state_->textures.TakeStats();
  stats.shaders_translated = state_->shaders->translated();
  stats.shaders_failed = state_->shaders->failed();
  stats.shaders_from_disk = state_->shaders->from_disk();
  uint32_t pipelines = state_->stats.pipelines, targets = state_->stats.targets;
  state_->stats = {};
  state_->stats.pipelines = pipelines;
  state_->stats.targets = targets;
  return stats;
}

}  // namespace renderer
