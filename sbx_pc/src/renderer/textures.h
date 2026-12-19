// Textures from the texture fetch constants, read from guest memory, untiled
// and byte-swapped into host images, and samplers. Not the SDK's texture cache.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "renderer/gpu/gpu.h"

namespace renderer {

// Host pixels per guest pixel, across and down: the same at 16:9; at another
// aspect the 3D view, the frame and what's resolved from them are stretched
// (window.h, FrameShape).
struct Scale2 {
  float x = 1.0f, y = 1.0f;
  bool operator==(const Scale2&) const = default;
  // Stretched: drawn at another shape than the guest's (from the 3D view or
  // the frame at another aspect).
  bool Stretched() const { return std::abs(x - y) > 1e-3f * std::max(x, y); }
};

// A shader's sampler binding. Filters are guest_gpu::TextureFilter/AnisoFilter
// values; 3 and 7 mean "from the fetch constant".
struct SamplerOverrides {
  uint32_t fetch_constant;
  uint32_t mag_filter, min_filter, mip_filter, aniso_filter;
  // A 3D surface's texture (a model, course or glass material): takes the
  // surface filtering (set_surface_filtering).
  bool surface = false;
};

class TextureCache {
 public:
  TextureCache();
  ~TextureCache();

  bool Init(gpu::Device* device, uint32_t frames_in_flight);

  // Render thread. After the frame's fence has been waited on.
  void BeginFrame(uint32_t frame_index);

  // The fetch constant's texture as a view of the given type, with its
  // swizzle; reloaded after the library's memcpy writes its memory. Null if
  // it can't be had (unsupported, view type mismatch, staging full): use a
  // placeholder. fetch: the 6 words, in host order; fetch_constant: 0-31.
  // Both answer from a table keyed by the words while the generation holds
  // (--native_renderer_cache_texture_bindings); Stats count only misses.
  gpu::TextureView* GetView(uint8_t* base, const uint32_t fetch[6], gpu::ViewType view_type,
                            uint32_t fetch_constant);
  gpu::Sampler* GetSampler(const uint32_t fetch[6], const SamplerOverrides& overrides);

  // Render thread: the sprite shaders' words (replaced::SpriteWords) if the
  // texture is drawn from a UI library distance field, else 0. Asked before
  // the draw's views, so a texture not made yet answers by its source.
  uint64_t DistanceField(uint8_t* base, const uint32_t fetch[6]);
  // The post-swizzle signedness of each component, 2 bits each (the
  // translator's texture_swizzled_signs byte).
  static uint8_t SwizzledSigns(const uint32_t fetch[6]);

  // A resolve's destination texture (addresses physical), made on first use
  // at `scale` times its size (the scale of the target resolved into it). Draws sampling its base address get this image, since resolves
  // aren't written back to guest memory. Left in SHADER_READ_ONLY_OPTIMAL,
  // or UNDEFINED while `fresh`. False if its format can't be a color
  // attachment.
  struct ResolveDestination {
    gpu::Texture* image;
    gpu::TextureView* view;  // all components as is, for drawing into
    gpu::Format format;
    uint32_t width, height;            // the guest's
    uint32_t host_width, host_height;  // the image's (scaled)
    Scale2 scale;                      // the scale it was made at
    bool fresh;
  };
  bool GetResolveDestination(const uint32_t fetch[6], Scale2 scale, ResolveDestination& out);
  // Whether the resolve destination draws sampling the fetch constant's
  // address get holds the 3D view's shape (stretched at another aspect: the
  // 3D view, the frame, or what's drawn from them); false if none answers.
  bool ResolvedWide(const uint32_t fetch[6]) const;
  // Set on the destination the last GetResolveDestination answered with.
  void SetResolvedWide(const uint32_t fetch[6], bool wide);

  // Whether a resolve destination answers for the fetch constant's address.
  bool IsResolved(const uint32_t fetch[6]) const;
  // Diagnostics: whether [start, end) (physical) overlaps a texture held.
  bool Holds(uint32_t start, uint32_t end) const;
  // Debug: the first level and layer decoded from guest memory into the host
  // format's bytes, uncompressed formats only.
  static bool DecodeGuest(uint8_t* base, const uint32_t fetch[6], std::vector<uint8_t>& out,
                          gpu::Format& format, uint32_t& width, uint32_t& height);
  // For the frame dump: the texture as GetView loads it from guest memory,
  // every level of every layer. False for what GetView doesn't load.
  struct GuestImage {
    gpu::Format format = gpu::Format::kUndefined;
    uint32_t width = 0, height = 0, layers = 1;
    bool cube = false;
    // The first level held (1 when the texture has only mips) and how many.
    uint32_t first_level = 0, levels = 1;
    // Each level's layers in turn, rows of blocks packed.
    std::vector<std::vector<uint8_t>> subresources;
  };
  static bool ReadGuest(const uint8_t* base, const uint32_t fetch[6], GuestImage& out);

  // Debug: GetView answers null (so placeholders) for some textures.
  enum class Hide { kNone, kMemory, kMemoryFormat, kResolved, kResolvedAddress };
  // Debug: samplers use only each texture's first level.
  void set_base_level_only(bool base_only) {
    if (base_only != base_level_only_) {
      sampler_generation_++;
    }
    base_level_only_ = base_only;
  }
  // Debug: hash every texture used each frame to catch memory changes that
  // bypass the library's memcpy (counted and reloaded).
  void set_verify_every_frame(bool every) { verify_every_frame_ = every; }
  // Tick replay: frames between ticks don't take the game's texture writes
  // (they show the tick's textures); the next tick frame takes them.
  void set_hold_writes(bool hold) { hold_writes_ = hold; }
  void set_debug_hide(Hide hide, uint32_t value = 0) {
    if (hide != debug_hide_ || value != debug_hide_value_) {
      generation_++;
    }
    debug_hide_ = hide;
    debug_hide_value_ = value;
  }

  // 3D surfaces' textures: at least `anisotropy` (1 off, up to 16) and a mip
  // bias added to the game's (negative is sharper).
  void set_surface_filtering(uint32_t anisotropy, float lod_bias) {
    if (anisotropy != surface_anisotropy_ || lod_bias != surface_lod_bias_) {
      sampler_generation_++;
    }
    surface_anisotropy_ = anisotropy;
    surface_lod_bias_ = lod_bias;
  }

  // Bumped whenever GetView's result may change without the fetch words
  // changing (a texture marked written, a resolve, the debug hide), so kept
  // results must be asked again. Not bumped for first loads.
  uint64_t generation() const { return generation_; }
  // The same for samplers.
  uint64_t sampler_generation() const { return sampler_generation_; }
  // Answers not kept in the table so far (null, a reload deferred, or the
  // table off), so a caller can tell whether its built state is complete.
  uint64_t unkept_answers() const { return unkept_answers_; }
  // Views destroyed so far (each once the frames that could use it are
  // done, at BeginFrame): what holds a view across frames drops it when
  // this changes, as a new view may then take a destroyed one's address.
  uint64_t views_destroyed() const;
  // Diagnostic: what bumped it, and textures made, since the last call.
  struct GenerationEvents {
    uint64_t marked_frames = 0, resolve_changes = 0, created = 0;
  };
  GenerationEvents TakeGenerationEvents();

  // This frame's uploads, to be submitted before its drawing; null if none.
  gpu::CommandList* EndUploads();
  // This frame's upload list, begun if it isn't: for other copies that must
  // land before the frame (Passes' GPU-memory mirrors).
  gpu::CommandList* UploadCommands();

  struct Stats {
    uint64_t loaded = 0, reloaded = 0, loaded_bytes = 0, unsupported = 0, mismatched = 0,
             deferred = 0;
    // Lookups answered with a resolve destination, and those whose size or
    // format differs from the resolve.
    uint64_t resolved_hits = 0, resolved_mismatched = 0;
    // memcpy writes into the physical views, and textures they marked.
    uint64_t writes = 0, marked = 0;
    // verify_every_frame: unrecorded changes, with a sample address and its
    // frames since first load.
    uint64_t unrecorded = 0;
    uint32_t unrecorded_sample = UINT32_MAX, unrecorded_frames = 0;
    uint32_t textures = 0, samplers = 0;
    uint32_t unsupported_sample = UINT32_MAX;  // format << 8 | dimension
    // view type << 16 | format << 8 | dimension, and its size.
    uint32_t mismatched_sample = UINT32_MAX, mismatched_width = 0, mismatched_height = 0;
  };
  Stats TakeStats();
  // Not reset by TakeStats.
  uint64_t mismatched_total() const;
  // A renderer reload: the resolve destinations made, to make again (cleared)
  // in the new cache, so draws reading one before it's resolved (the bloom's
  // history) don't load its guest memory, which resolves never write.
  struct ResolveSeed {
    uint32_t fetch[6];
    Scale2 scale;
  };
  std::vector<ResolveSeed> ResolveSeeds() const;

 private:
  struct State;
  // Uncached lookups; `cacheable`: whether the answer may be kept until the
  // generation changes.
  gpu::TextureView* LookUpView(uint8_t* base, const uint32_t fetch[6], gpu::ViewType view_type,
                               bool& cacheable);
  gpu::Sampler* LookUpSampler(const uint32_t fetch[6], const SamplerOverrides& overrides);
  std::unique_ptr<State> state_;
  bool cache_bindings_ = true;
  bool log_writes_ = false;
  uint64_t sampler_generation_ = 0;
  uint64_t unkept_answers_ = 0;
  Hide debug_hide_ = Hide::kNone;
  bool base_level_only_ = false;
  uint32_t surface_anisotropy_ = 1;
  float surface_lod_bias_ = 0.0f;
  bool verify_every_frame_ = false;
  bool hold_writes_ = false;
  // Last seen; BeginFrame reloads everything when it changes.
  bool replacement_enabled_ = true;
  uint32_t debug_hide_value_ = 0;
  uint64_t generation_ = 0;
  uint64_t races_seen_ = 0;
  GenerationEvents events_;
};

// Main thread, on leaving a race: loaded textures are freed next frame.
void TextureCache_RaceLeft();

}  // namespace renderer
