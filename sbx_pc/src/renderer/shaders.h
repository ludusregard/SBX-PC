// Xenos microcode to SPIR-V: a game shader's GLSL port, else the SDK's
// translator. Cached by MicrocodeHash.

#pragma once

#include <filesystem>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "renderer/gpu/gpu.h"

namespace renderer {

enum class ShaderStage { kVertex, kPixel };

struct ShaderTexture {
  uint32_t fetch_constant;
  gpu::ViewType view_type;
  // Signed and unsigned views are bound separately; the shader picks per
  // component by the system constants' signs.
  bool is_signed;
};

// Filters: the fetch instruction's overrides (xenos::TextureFilter and
// AnisoFilter values).
struct ShaderSampler {
  uint32_t fetch_constant;
  uint32_t mag_filter, min_filter, mip_filter, aniso_filter;
};

struct TranslatedShader {
  ShaderStage stage;
  uint64_t hash = 0;
  // A port's lookup hash (layout-free for vertex shaders), else 0.
  uint64_t port_hash = 0;
  std::vector<uint32_t> spirv;
  // A bit per register read (c0-c255); the shader takes only these, packed
  // in order.
  std::array<uint64_t, 4> float_constants{};
  // A bit per vertex fetch constant read (0-95).
  std::array<uint32_t, 3> vertex_fetch_constants{};
  // Descriptor set 2 or 3: images, then samplers.
  std::vector<ShaderTexture> textures;
  std::vector<ShaderSampler> samplers;
  // Fetch constant and stride in words.
  std::vector<std::pair<uint32_t, uint32_t>> vertex_strides;
  uint32_t writes_color_targets = 0;  // a bit per target
  gpu::Shader* module = nullptr;  // created by the renderer
};

struct ShaderFeatures {
  uint32_t max_storage_buffer_range = UINT32_MAX;
  bool clip_distance = false;
  bool cull_distance = false;
  bool demote_to_helper_invocation = false;
};

// XXH3-64 of the big-endian microcode, as the SDK names its dumps.
uint64_t MicrocodeHash(const uint8_t* ucode, uint32_t size_bytes);

class ShaderCache {
 public:
  explicit ShaderCache(const ShaderFeatures& features);
  ~ShaderCache();

  // How a vertex and a pixel shader connect: the interpolators both use,
  // and the one holding PsParamGen, if any. A pixel shader input outside
  // the mask reads as zero (all on gave flickering garbage).
  struct Interface {
    uint32_t interpolator_mask = 0;
    uint32_t param_gen_interpolator = UINT32_MAX;
    bool param_gen_point = false;
    // Vertex shaders: each rectangle becomes a two-triangle strip
    // (kRectangleListAsTriangleStrip: the guest shader runs for 3 vertices
    // and the 4th is made).
    bool rectangle_list = false;
  };
  // The caller hashes once a draw: rehashing per lookup cost ~5% of the
  // render thread.
  Interface GetInterface(const uint8_t* vertex_ucode, uint32_t vertex_size_bytes,
                         uint64_t vertex_hash, const uint8_t* pixel_ucode,
                         uint32_t pixel_size_bytes, uint64_t pixel_hash,
                         uint32_t sq_program_cntl, uint32_t sq_context_misc);

  // Big-endian microcode. num_reg: SQ_PROGRAM_CNTL's value minus 1. Null if
  // the shader can't be made.
  TranslatedShader* Get(ShaderStage stage, const uint8_t* ucode, uint32_t size_bytes,
                        uint64_t hash, uint32_t num_reg, const Interface& interface);

  uint32_t translated() const { return translated_; }
  uint32_t failed() const { return failed_; }
  uint32_t from_disk() const { return from_disk_; }
  uint32_t ported() const { return ported_; }

  // Loads earlier sessions' translations and interfaces, and appends new
  // ones (disk_cache.h).
  void OpenDiskCache(const std::filesystem::path& file);

 private:
  struct State;
  std::unique_ptr<State> state_;
  uint32_t translated_ = 0, failed_ = 0, from_disk_ = 0, ported_ = 0;
};

}  // namespace renderer
