// Draws every pass of a frame into a target of our own per bound surface,
// and turns resolves into draws into the destination textures' images.

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "renderer/gpu/gpu.h"
#include "renderer/state.h"
#include "renderer/textures.h"

namespace renderer {

// --shadow_quality and the other game buffers' settings: 1, 2 or 4 times
// the buffer's own size, 0 for auto (the resolution's scale).
int GameBufferTimes(const std::string& value);

class Passes {
 public:
  Passes();
  ~Passes();

  // resolution_scale: every target and resolve destination is drawn this
  // many times its guest size. aspect: the frame's aspect over 16:9
  // (window.h, FrameShape): the 3D view and the frame are drawn wider (or
  // taller), the HUD and the screens 16:9 in the frame's middle.
  // `hud_center`: the HUD's 16:9 box's middle across the frame (0-1;
  // spanned displays put it on the chosen one).
  bool Init(gpu::Device* device, uint8_t* base, uint32_t frames_in_flight, float resolution_scale,
            float aspect = 1.0f, float hud_center = 0.5f);
  // A renderer reload (another back end, or a setting made at Init): stops
  // the pipeline warm-up, writes the pipeline cache and drops everything,
  // with the GPU idle. What the passes made is destroyed with the device
  // (gpu::Device::DestroyLeftovers). Init again before the next frame.
  void Shutdown();
  // After a reload's Init: the guest memory mirrors filled whole (they're
  // otherwise kept by the writes seen since they were made, and the game's
  // data was written before).
  void FillMirrors(uint8_t* base);
  // Before Shutdown: what the next passes need from these (the resolve
  // destinations, made again cleared by Seed after Init).
  std::vector<TextureCache::ResolveSeed> TakeResolveSeeds() const;
  void Seed(const std::vector<TextureCache::ResolveSeed>& seeds);

  // Render thread. Before a frame's first command.
  void BeginFrame(uint32_t frame_index);
  // After a draw command's library call (the device's shadow is complete).
  void AfterDraw(gpu::CommandList* commands, uint8_t* base, uint32_t id, uint32_t payload,
                 uint32_t arg1);
  // An inline vertex draw (commands 19 and 15) at the library's End
  // (sub_825A3AE0), once the vertices are at guest address `data`.
  void InlineDraw(gpu::CommandList* commands, uint8_t* base, uint32_t type, uint32_t count,
                  uint32_t stride, uint32_t data);
  // After a clear (26) or resolve (25) command's library call.
  void AfterClear(gpu::CommandList* commands, uint8_t* base, uint32_t payload, uint32_t arg1);
  void AfterResolve(gpu::CommandList* commands, uint8_t* base, uint32_t payload, uint32_t arg1);
  // Predicated tiling: after command 32 (BeginTiling); each Resolve that
  // EndTiling (command 33) makes, with guest addresses of rect, point and
  // clear color (0 if none); after command 33.
  void BeginTiling(gpu::CommandList* commands, uint8_t* base, uint32_t payload);
  void TiledResolve(gpu::CommandList* commands, uint8_t* base, uint32_t device, uint32_t flags,
                    uint32_t rect, uint32_t destination, uint32_t point, uint32_t clear_color,
                    float clear_z, uint32_t tile, uint32_t tiles);
  void EndTiling();
  // A movie frame (command 28) over render target 0 of `device`: Y plane
  // plus half-size U and V, unpadded rows, stretched over the top-left
  // 1280x720 guest pixels as the movie library drew them.
  struct MoviePlanes {
    uint32_t width = 0, height = 0;
    const uint8_t* y = nullptr;
    const uint8_t* u = nullptr;
    const uint8_t* v = nullptr;
  };
  void DrawMovie(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                 const MoviePlanes& planes);
  // The frame's end (sub_82573538, outside the command list): render
  // target 0 resolved into `front_buffer` (fetch constant at +28), which is
  // then shown.
  void FrontBufferResolve(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                          uint32_t front_buffer);
  // Tick replay (docs/renderer.md, "Tick replay"): a frame between ticks
  // drawn from the kept tick frame, its entries run again in order with
  // their inputs as recorded, constants moved to `amount` (the frame's point
  // in the tick). set_drawing_kept(true) before its BeginFrame, false after
  // its EndFrame. CanDrawKept: whether the last tick's frame can be.
  void set_drawing_kept(bool drawing);
  bool CanDrawKept() const;
  // Why the kept frame can't be drawn from (nullptr: it can); for the
  // opt-in tick replay summary.
  const char* KeptBlocker() const;
  void DrawKept(gpu::CommandList* commands, uint8_t* base, float amount);
  // Tick replay's checks' time on frames between since the last call
  // (--tick_replay_self_test and the smoothness capture), in ms, and the
  // most on one frame.
  void TakeKeptCheckTime(double& total_ms, double& most_ms);
  // Puts what's to be shown into `shown()`, in TRANSFER_SRC_OPTIMAL: the
  // front buffer (else the main view), or with show_resolve >= 0 that
  // resolve. Returns its size. dump: copy it for WriteDump.
  gpu::Extent2D EndFrame(gpu::CommandList* commands, int32_t show_resolve, bool dump,
                         const std::string& dump_prefix = "shown", bool dump_resolves = true);
  void set_debug_hide(TextureCache::Hide hide, uint32_t value = 0);
  // Rehash each vertex and index range at every use, counting ranges that
  // changed within a frame.
  void set_check_mirror(bool check);
  // 0: none.
  void set_skip_pixel_shader(uint64_t hash);
  void set_skip_motion_blur(bool skip);
  // The debug camera's HUD off: the UI library's draws, and in races the
  // game's quads into the frame that don't cover it.
  void set_hide_hud(bool hide);
  // CMAA2 and/or FXAA (FXAA second) on the main view at its whole-scene
  // resolve, or an upscaler (upscaler.h's UpscalerKind; -1 none) on
  // the race and garage views, drawn at `render_ratio` of their size a side
  // (1 native; below, upscaled; above, supersampled). Taken each frame.
  void set_anti_aliasing(bool cmaa2, bool fxaa, int32_t upscaler, float render_ratio,
                         bool debug, float cmaa2_threshold);
  // Taken only before the first target is made.
  // --msaa: 0 the game's MSAA, else the 3D views' samples (1, 2, 4, 8).
  void set_msaa(uint32_t samples);
  // --hdr: the presenter's swapchain is scRGB (FP16, linear); `shown()` is
  // then scRGB too. After Init.
  // `display_peak`: the display's peak in nits, 0 unknown (--hdr_peak_nits 0).
  void set_hdr(bool on, float display_peak);
  // Averages the main view over the last `shutter` seconds, from radius
  // `inner` (0 center, 1 corners) to full at `outer`. strength 0 is off.
  void set_frame_blend(float strength, float inner, float outer, float shutter);
  // AO multiplied into the main view after BuildDepthMotion. radius in
  // meters. debug: 1 AO, 2 normals, 3 edges. temporal 1 keeps no history.
  // Race 3D view and menus; mirror adds the rear-view mirror.
  void set_xegtao(bool enabled, int32_t quality, int32_t denoise, float radius, float strength,
                  int32_t debug, float temporal, bool mirror);
  // For set_skip_pixel_shader: skip the draws without a pixel shader.
  static constexpr uint64_t kSkipNoPixelShader = 1;
  void set_record_draws(bool record);
  // 0 off; color by 1 pixel shader, 2 draw, 3 vertex shader, 4 material.
  void set_shader_id_view(int mode);
  // The last frame's IDs for the overlay legend, most drawn first.
  struct ShaderIdEntry {
    uint32_t id = 0;
    float color[3] = {};
    uint64_t pixel_shader = 0, vertex_shader = 0;
    uint32_t draws = 0;
    // Modes 2 and 4: the material, and the PATCH_DATA or mod file drawn in
    // place of one of its textures (empty: the game's). material_names.h.
    std::string material, origin;
  };
  std::vector<ShaderIdEntry> shader_id_legend() const;
  // shaders/shader_id_view.frag's palette.
  static void ShaderIdColor(uint32_t id, float rgb[3]);
  void set_log_glow(bool log);
  std::vector<uint64_t> main_view_pixel_shaders() const;
  // Hash each range every frame, counting changes between frames.
  void set_check_mirror_frames(bool check);
  // Copy every range every frame instead of tracking memcpy's writes.
  void set_copy_all(bool copy_all);
  void set_skip_repeated_state(bool skip);
  void set_reuse_constants(bool reuse);
  // A constant block equal to any placed earlier in the frame points at it
  // (with reuse_constants).
  void set_dedupe_constants(bool dedupe);
  void set_log_constant_changes(bool log);
  void set_log_register_reads(bool log);
  // Keep index ranges' min and max index until memcpy writes them.
  void set_cache_index_ranges(bool cache);
  void set_log_index_ranges(bool log);
  std::string TakeIndexRanges();
  void set_log_texture_bindings(bool log);
  void set_reuse_texture_sets(bool reuse);
  // Texture sets kept across frames until the texture cache destroys a view.
  void set_keep_texture_sets(bool keep);
  std::string TakeTextureBindings();
  // Key shader lookups by what draws read from the shader objects instead
  // of hashing the microcode.
  void set_cache_shader_lookups(bool cache);
  void set_log_shader_lookups(bool log);
  std::string TakeShaderLookups();
  // Fixed at start. Draws read a mirror updated only as a logic pass's list
  // starts replaying (an experiment).
  void set_mirror_by_tick(bool by_tick);
  // memcpy's writes also go into the front mirror at each frame's start.
  void set_mirror_to_both(bool to_both);
  std::string TakeMirrorByTick();
  void set_verify_mirror(bool verify);
  // Rehash each copied range at the frame's end.
  void set_check_late_writes(bool check);
  std::string TakeLateWrites();
  // Find mirror copies that overwrite bytes an earlier draw this frame
  // copied.
  void set_check_clobbers(bool check);
  std::string TakeClobbers();
  std::vector<std::string> TakeDeclarationLines();
  std::string TakeMirrorChanges();
  // Compare each main view draw's inputs with the previous frame's.
  void set_watch_draws(bool watch, uint64_t pixel_shader = 0);
  // Cube maps get the white placeholder.
  void set_hide_cubes(bool hide);
  void set_no_index_clamp(bool off);
  // Which pixel shaders got PsParamGen, and with which interpolators.
  std::string TakeInterfaces();
  void set_base_level_only(bool base_only);
  void set_verify_textures(bool every_frame);
  std::vector<std::string> TakeWatchLines(uint64_t& changes, uint64_t& draws);
  std::vector<uint32_t> resolve_addresses() const;
  // Once a dumped frame is done on the GPU: PFM images plus the recorded
  // draws and resolves (frame_dump.h).
  void WriteDump(const std::string& directory);
  // Any thread, at exit: stops the pipeline warm-up, writes the pipeline
  // cache.
  void SaveCaches();
  // A race frame makes about 25.
  size_t frame_resolve_count() const;
  gpu::Texture* shown() const;
  // --display_angle (window.h, AngledLayout): after EndFrame, the frame drawn
  // again for the window's turned displays into an image of the window's size
  // (then shown()). Returns the extent shown: `window`, or `extent` unchanged.
  gpu::Extent2D ApplyDisplayAngle(gpu::CommandList* commands, gpu::Extent2D extent,
                                  gpu::Extent2D window);
  // To be submitted before the frame's commands; null if none.
  gpu::CommandList* EndUploads();

  struct Stats {
    uint64_t drawn = 0, unsupported = 0, failed = 0, mirrored_bytes = 0;
    // By kFailedDrawReasons (renderer.cpp).
    std::array<uint64_t, 8> failed_by{};
    // Ranges not copied; with set_verify_mirror, those stale vs guest memory.
    uint64_t mirror_skipped_bytes = 0, mirror_checked = 0, mirror_stale = 0,
             mirror_stale_bytes = 0;
    uint32_t mirror_stale_sample_address = 0, mirror_stale_sample_size = 0;
    bool mirror_stale_sample_index = false;
    // With set_check_mirror.
    uint64_t mirror_rewritten = 0, mirror_rewritten_bytes = 0;
    uint32_t mirror_rewritten_sample_address = 0, mirror_rewritten_sample_size = 0;
    uint32_t pipelines = 0, shaders_translated = 0, shaders_failed = 0, targets = 0;
    uint32_t shaders_from_disk = 0;
    // Empty viewport or scissor. Sample: viewport offset and extent, scissor
    // offset and extent (bit 31 of the first word set when filled).
    uint64_t invisible = 0;
    std::array<uint32_t, 8> invisible_sample{};
    // Render targets 1-3 on another surface than 0 (only 0 is drawn), or
    // color and depth sample counts differ.
    uint64_t extra_targets = 0, mismatched_samples = 0;
    uint64_t movie_draws = 0;
    uint64_t depth_biased = 0, depth_equal = 0;
    // Reads past the fetch constant's size. Sample: address, size, size
    // needed, highest vertex, stride in words.
    uint64_t vertex_overruns = 0;
    // Item's base vertex != VGT_INDX_OFFSET. Sample: item's, register's.
    uint64_t base_vertex_differs = 0;
    // Indices outside VGT_MIN/MAX_VTX_INDX (the shader clamps them). Sample:
    // min and max index, the registers.
    uint64_t clamped_draws = 0, param_gen_draws = 0;
    // Vertex shader microcode patched for another declaration than the
    // bound one (sample: shader's id, bound id); _patched: by this draw's
    // library call.
    uint64_t declaration_mismatches = 0, declaration_mismatches_patched = 0;
    // Given the copy the library patched in the command buffer.
    uint64_t vertex_shader_copies = 0;
    // Also counted in drawn. By type: 4, 6, 8 rectangle list, 13 quad list.
    uint64_t inline_draws = 0;
    std::array<uint64_t, 16> inline_by_type{};
    // Repeats vs the previous draw: viewport, scissor, depth bias, blend
    // constants, pipeline, descriptor sets without offsets, index buffer
    // binding, index buffer and type alone, descriptor sets with offsets.
    uint64_t state_compared = 0;
    std::array<uint64_t, 9> state_repeated{};
    // Reused blocks: system, vertex floats, pixel floats, bool/loop, fetch.
    uint64_t constants_draws = 0, constant_bytes = 0;
    std::array<uint64_t, 5> constants_reused{};
    // With log_shader_ports: drawn with a vertex shader from a port, from the
    // translator; the same for pixel shaders. Draws by translated shader hash.
    std::array<uint64_t, 4> shader_ports{};
    std::unordered_map<uint64_t, uint64_t> without_port;
    // With log_constant_changes: per-block offset differences when the
    // descriptor sets repeat, and why the fetch block changed (a read
    // texture or vertex fetch constant, its address alone, or unread slots).
    std::array<uint64_t, 5> offset_differs{};
    uint64_t offsets_differ = 0, only_fetch_offset_differs = 0;
    uint64_t fetch_changed = 0, fetch_changed_texture = 0, fetch_changed_vertex = 0,
             fetch_changed_vertex_address = 0, fetch_changed_unread = 0;
    std::array<uint32_t, 2> declaration_sample{};
    std::array<uint32_t, 4> clamped_sample{};
    std::array<uint32_t, 2> base_vertex_sample{};
    std::array<uint32_t, 5> vertex_overrun_sample{};
    uint64_t clears = 0, clear_rects = 0;
    // Skipped: no source or destination, level or slice other than 0, or a
    // destination format we can't draw into.
    uint64_t resolves = 0, resolves_skipped = 0, resolve_unknown_flags = 0;
    uint64_t tilings = 0, tiled_resolves = 0;
    uint32_t resolve_flags_sample = 0;
    // With log_register_reads.
    RegisterReadStats register_reads;
    TextureCache::Stats textures;
  };
  Stats TakeStats();

 private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace renderer
