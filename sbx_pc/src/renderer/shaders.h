// The game's shader microcode to SPIR-V: its GLSL port (else, until ReXGlue
// is cut, the SDK's translator). Cached by MicrocodeHash.

#pragma once

#include <filesystem>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "renderer/gpu/gpu.h"
#include "renderer/gpu_defs.h"

namespace renderer {

enum class ShaderStage { kVertex, kPixel };

// The constants every draw passes the shaders besides the game's (the
// ports' interface, tools/shader_port/xe_interface.glsl, in the layout the
// SDK's translator gave it). The renderer sets the first fields; the rest
// are the layout's.
struct ShaderSystemConstants {
  uint32_t flags;  // ShaderFlags
  uint32_t vertex_index_load_address;
  guest_gpu::Endian vertex_index_endian;
  uint32_t line_loop_closing_index;
  int32_t vertex_base_index;
  uint32_t vertex_index_reset;
  uint32_t compute_memexport_vertex_count;
  float user_clip_planes[6][4];

  float ndc_scale[3];
  float point_vertex_diameter_min;  // SBX: the sprite mode (docs/shaders.md)

  float ndc_offset[3];
  float point_vertex_diameter_max;  // SBX: the sprite glow

  // SBX: a ported course's fog: red and green, blue and its start, 1 / its
  // depth as a float's bits (passes*.cpp; materials/course_fog.glsl).
  float point_constant_diameter[2];
  float point_screen_diameter_to_ndc_radius[2];
  uint32_t textures_resolution_scaled;

  // Each texture fetch constant's post-swizzle signs, a byte each.
  uint32_t texture_swizzled_signs[8];
  uint32_t texture_swizzles[16];

  float alpha_test_reference;
  uint32_t alpha_to_mask;  // SBX: past what distance a fog hides, a float's bits
  uint32_t edram_32bpp_tile_pitch_dwords_scaled;
  uint32_t edram_depth_base_dwords_scaled;

  // Each render target's 2^exponent bias, as a float.
  float color_exp_bias[4];

  float edram_poly_offset_front_scale;
  float edram_poly_offset_back_scale;
  float edram_poly_offset_front_offset;
  float edram_poly_offset_back_offset;

  uint32_t edram_stencil_front[2];
  uint32_t edram_stencil_back[2];

  uint32_t edram_rt_base_dwords_scaled[4];
  uint32_t edram_rt_format_flags[4];
  uint32_t edram_rt_blend_factors_ops[4];
  uint32_t edram_rt_keep_mask[4][2];
  float edram_rt_clamp[4][4];
  float edram_blend_constant[4];

  uint32_t vertex_index_min;
  uint32_t vertex_index_max;
  float tessellation_factor_range_min;
  float tessellation_factor_range_max;
};

// ShaderSystemConstants::flags. Bits 30 and 31 are SBX's own (passes*.cpp).
enum ShaderFlags : uint32_t {
  kShaderFlagComputeOrPrimitiveVertexIndexLoad = 1u << 1,
  kShaderFlagXYDividedByW = 1u << 8,
  kShaderFlagZDividedByW = 1u << 9,
  kShaderFlagWNotReciprocal = 1u << 10,
  kShaderFlagPrimitivePolygonal = 1u << 11,
  kShaderFlagPrimitiveLine = 1u << 12,
  // The alpha test's function: three bits (less, equal, greater) from here.
  kShaderFlagAlphaPassIfLessShift = 16,
  kShaderFlagConvertColor0ToGamma = 1u << 19,
  // The first bit the layout leaves free.
  kShaderFlagFirstFree = 30,
};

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
  // A pixel shader with XE_NO_ALPHA_TEST (specialization constant 902,
  // shaders/game/xe_interface.glsl): its alpha test can be specialized out.
  bool alpha_test_constant = false;
  gpu::Shader* module = nullptr;  // created by the renderer
  // The renderer's draws: its texture binding layout, and the last frame
  // its pixel shader was noted drawing into the main view (passes).
  mutable gpu::BindingLayout* texture_layout = nullptr;
  mutable uint64_t main_view_frame = 0;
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
