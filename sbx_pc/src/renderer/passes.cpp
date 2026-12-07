#include "renderer/passes.h"
#include "renderer/frame_costs.h"
#include "base/log.h"
#include "renderer/disk_cache.h"
#include "renderer/frame_dump.h"
#include "renderer/pipeline_list.h"
#include "renderer/upscaler.h"
#include "renderer/hdr_present.h"
#include "renderer/window.h"

#include "renderer/generated_cmaa2.h"
#include "renderer/generated_aa_in_frag.h"
#include "renderer/generated_aa_in_ms_frag.h"
#include "renderer/generated_aa_out_frag.h"
#include "renderer/generated_frame_blend_frag.h"
#include "renderer/generated_cas_frag.h"
#include "renderer/generated_exposure_comp.h"
#include "renderer/generated_tone_mapping_frag.h"
#include "renderer/generated_fxaa_frag.h"
#include "renderer/generated_depth_motion_frag.h"
#include "renderer/generated_depth_motion_ms_frag.h"
#include "renderer/generated_object_ids_frag.h"
#include "renderer/generated_gamma_comp.h"
#include "renderer/generated_id_frag.h"
#include "renderer/generated_shader_id_view_frag.h"
#include "renderer/xbox_gamma_table.h"
#include "renderer/generated_movie_frag.h"
#include "renderer/generated_resolve_frag.h"
#include "renderer/generated_aa_debug_frag.h"
#include "renderer/generated_aa_debug_ms_frag.h"
#include "renderer/generated_aa_debug_show_frag.h"
#include "renderer/generated_display_angle_frag.h"
#include "renderer/generated_hdr_encode_frag.h"
#include "renderer/generated_hdr_gain_frag.h"
#include "renderer/generated_hdr_tone_frag.h"
#include "renderer/generated_ssgi_apply_frag.h"
#include "renderer/generated_ssgi_temporal_comp.h"
#include "renderer/generated_ssgi_trace_comp.h"
#include "renderer/generated_resolve_ms_frag.h"
#include "renderer/generated_resolve_vert.h"
#include "renderer/generated_cortao.h"
#include "renderer/generated_cortao_tables.h"
#include "renderer/generated_xegtao.h"

#include "renderer/buffers.h"
#include "renderer/gpu_memory.h"
#include "guest.h"
#include "renderer/renderer.h"
#include "renderer/replaced_textures.h"
#include "renderer/shaders.h"
#include "renderer/state.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <mutex>
#include <span>
#include <cctype>
#include <cstdlib>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
// XeGTAO.h's clamp asserts.
#include <cassert>
#include "renderer/shaders/xegtao/XeGTAO.h"
#include <rex/cvar.h>
#include <rex/graphics/pipeline/shader/spirv_translator.h>
#include <rex/graphics/register_file.h>
#include <rex/graphics/registers.h>
#include <rex/graphics/util/draw.h>
#include <rex/graphics/xenos.h>
#include "base/hash.h"
#include "base/log.h"
#include "base/settings.h"

REXCVAR_DECLARE(std::string, log_level);

SBX_SETTING_DECLARE(bool, native_renderer_log_stats);    // renderer/renderer.cpp
SBX_SETTING_DECLARE(bool, native_renderer_log_details);  // renderer/renderer.cpp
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

namespace graphics = rex::graphics;

namespace {
// The game's final color (BUILD_OUT 00000066: display settings, then the
// clamp to 1 that --tone_mapping replaces).
constexpr uint64_t kFinalColorShader = 0xC5EDA6DC536A2095ull;

// Renderer_SetDistanceFieldFont's sheets, one word each so a draw never
// mixes one sheet's address with another's spread or glow. Bits 47-63 the
// physical page (address >> 12; 0: empty), 32-43 spread and 0-11 glow radius
// (1/16 sheet pixels), 16-23 glow strength (1/255).
constexpr int kDistanceFieldFonts = 4;
std::atomic<uint64_t> g_distance_field_fonts[kDistanceFieldFonts];
std::atomic<uint32_t> g_distance_field_font_next{0};

// The entry for a physical address, or 0.
uint64_t DistanceFieldFont(uint32_t physical) {
  const uint64_t page = physical >> 12;
  for (const std::atomic<uint64_t>& entry : g_distance_field_fonts) {
    const uint64_t value = entry.load(std::memory_order_acquire);
    if (value != 0 && (value >> 47) == page) {
      return value;
    }
  }
  return 0;
}
}  // namespace

namespace reg = rex::graphics::reg;
namespace xenos = rex::graphics::xenos;
namespace draw_util = rex::graphics::draw_util;
using Translator = graphics::SpirvShaderTranslator;
using graphics::XE_GPU_REG_RB_ALPHA_REF;
using graphics::XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031;
using graphics::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0;
using graphics::XE_GPU_REG_SQ_CONTEXT_MISC;
using graphics::XE_GPU_REG_SQ_PROGRAM_CNTL;
using graphics::XE_GPU_REG_VGT_INDX_OFFSET;
using graphics::XE_GPU_REG_VGT_MAX_VTX_INDX;
using graphics::XE_GPU_REG_VGT_MIN_VTX_INDX;

namespace {

// Every depth surface (24_8 and 24_8_FLOAT) is drawn as this.
constexpr gpu::Format kDepthFormat = gpu::Format::kD32FloatS8Uint;

// The shown main view: pitch 1040, 2x MSAA, 7e3 drawn as RGBA16F; width and
// height below are its viewport.
constexpr uint32_t kMainViewPitch = 1040;
// The glow's history cross-fade: last frame's 256x144 glow over this
// frame's downsample.
constexpr uint64_t kGlowCrossFade = 0xE0D070FB58A4EA03ull;
constexpr uint32_t kMainViewWidth = 1024, kMainViewHeight = 576;
// What's shown is copied into an image of this size.
constexpr uint32_t kShownWidth = 1280, kShownHeight = 720;
constexpr gpu::Format kShownFormat = gpu::Format::kR16G16B16A16Float;

// EDRAM: 2048 tiles of 80x16 samples at 32 bits a sample.
constexpr uint32_t kEdramTiles = 2048;

// Device fields: the bound surfaces (render targets 0-3, then depth).
constexpr uint32_t kDeviceDepthStencil = 12328;

// A surface object's words: +24 RB_SURFACE_INFO (pitch bits 0-13, MSAA bits
// 16-17), +28 RB_COLOR_INFO or RB_DEPTH_INFO (EDRAM base bits 0-11, format
// bits 16-19).
struct Surface {
  uint32_t pitch, msaa, edram_base, format;
};
Surface ReadSurface(uint8_t* base, uint32_t object) {
  uint32_t surface_info = guest::LoadU32(base, object + 24);
  uint32_t info = guest::LoadU32(base, object + 28);
  return {surface_info & 0x3FFF, (surface_info >> 16) & 3, info & 0xFFF, (info >> 16) & 0xF};
}

// How a color format is drawn. 7e3 and its high-precision blending variant
// (render states 308-320 switch them) share one; fixed-point -32..32 formats
// are drawn as floats.
gpu::Format ColorFormat(uint32_t format) {
  switch (xenos::ColorRenderTargetFormat(format)) {
    case xenos::ColorRenderTargetFormat::k_8_8_8_8:
    case xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA:
      return gpu::Format::kR8G8B8A8Unorm;
    case xenos::ColorRenderTargetFormat::k_2_10_10_10:
    case xenos::ColorRenderTargetFormat::k_2_10_10_10_AS_10_10_10_10:
      return gpu::Format::kA2B10G10R10Unorm;
    case xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT:
    case xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16:
    case xenos::ColorRenderTargetFormat::k_16_16_16_16:
    case xenos::ColorRenderTargetFormat::k_16_16_16_16_FLOAT:
      return gpu::Format::kR16G16B16A16Float;
    case xenos::ColorRenderTargetFormat::k_16_16:
    case xenos::ColorRenderTargetFormat::k_16_16_FLOAT:
      return gpu::Format::kR16G16Float;
    case xenos::ColorRenderTargetFormat::k_32_FLOAT:
      return gpu::Format::kR32Float;
    case xenos::ColorRenderTargetFormat::k_32_32_FLOAT:
      return gpu::Format::kR32G32Float;
    default:
      return gpu::Format::kUndefined;
  }
}

// --msaa: the samples of the surfaces the game draws with MSAA (the 3D
// views); 0 the game's own (2x races, 4x garage and mirror), 1 one sample.
// The guest's MSAA mode still lays out EDRAM and tells the views apart.
// Changed between frames (Passes::set_msaa remakes those targets).
uint32_t g_msaa_samples = 0;

gpu::SampleCount SampleCount(uint32_t msaa) {
  if (msaa == 0) {
    return gpu::SampleCount::k1;
  }
  if (g_msaa_samples == 0) {
    return msaa == 2 ? gpu::SampleCount::k4 : gpu::SampleCount::k2;
  }
  return gpu::SampleCount(g_msaa_samples);
}

// An image of the surface's pitch, as tall as the EDRAM from its base holds.
gpu::Extent2D SurfaceExtent(const Surface& surface, bool depth) {
  uint32_t samples_x = surface.msaa == 2 ? 2 : 1, samples_y = surface.msaa ? 2 : 1;
  bool wide = !depth && xenos::IsColorRenderTargetFormat64bpp(
                            xenos::ColorRenderTargetFormat(surface.format));
  uint32_t tiles_across = std::max((surface.pitch * samples_x + 79) / 80, 1u) * (wide ? 2 : 1);
  uint32_t tile_rows = (kEdramTiles - std::min(surface.edram_base, kEdramTiles - 1)) / tiles_across;
  uint32_t height = tile_rows * 16 / samples_y;
  return {std::max(surface.pitch, 1u), std::clamp(height, 16u, 4096u)};
}

// Waits for everything before.
void Transition(gpu::CommandList* commands, gpu::Texture* image, uint32_t aspect,
                gpu::Layout& layout, gpu::Layout wanted) {
  commands->Transition(image, aspect, layout, wanted);
}

constexpr uint32_t kDepthStencilAspects = gpu::kAspectDepth | gpu::kAspectStencil;

// Resolve draws a frame can make (a descriptor set each).
constexpr uint32_t kResolvesPerFrame = 256;

// Per frame in flight: draw constants in blocks of this size (about 7,000
// draws); a frame that fills its blocks gets another, kept for later frames.
constexpr uint64_t kConstantBlockSize = 64u << 20;
// Fixed descriptor ranges of the constant buffers (set 1), so one set per
// frame serves every draw through dynamic offsets.
constexpr uint32_t kFloatConstantsRange = 256 * 16;
constexpr uint32_t kBoolLoopConstantsRange = 40 * 4;
constexpr uint32_t kFetchConstantsRange = 32 * 6 * 4;

// Past guest memory, each mirror holds our own data read like guest memory:
// built-in index buffers, then the frame's inline vertices (the translator
// doesn't mask the fetch address).
constexpr uint32_t kBuiltinPrimitives = 4096;
// Rectangle lists as two-triangle strips (kRectangleListAsTriangleStrip):
// 32-bit, rectangle << 2 | corner, with restarts between rectangles.
constexpr uint32_t kRectangleIndices = kPhysicalMemorySize;
constexpr uint32_t RectangleIndexCount(uint32_t rectangles) {
  return 4 * rectangles + (std::max(rectangles, 1u) - 1);
}
// Quad lists as triangle lists, 32-bit: (v0, v1, v2), (v0, v2, v3) a quad.
constexpr uint32_t kQuadIndices = kRectangleIndices + 4 * RectangleIndexCount(kBuiltinPrimitives);
constexpr uint32_t kInlineVertices = kQuadIndices + 4 * 6 * kBuiltinPrimitives;
constexpr uint32_t kInlineVerticesSize = 32u << 20;
// Then triangle fans as lists, rewritten each frame, for back ends without
// DeviceCaps::triangle_fans (D3D12).
constexpr uint32_t kFanIndices = kInlineVertices + kInlineVerticesSize;
constexpr uint32_t kFanIndicesSize = 4u << 20;
constexpr uint64_t kMirrorSize = uint64_t(kFanIndices) + kFanIndicesSize;

// An inline draw's vertices: fetch constant 95 (stream 0), which
// BeginVertices (sub_825A31A0) writes into the command buffer instead of the
// shadow, with 93 and 94 as [1, 0] and VGT_INDX_OFFSET 0; endianness 8-in-32.
constexpr uint32_t kInlineFetchConstant = 95;

// A draw: command 18's item (an indexed draw) or an inline one.
struct DrawCall {
  uint32_t type;
  // Command 18: base vertex << 16 | start index, and primitive count.
  uint32_t base_start = 0, primitive_count = 0;
  // Inline vertices: their count, copied to vertex_address in the mirror.
  bool inline_vertices = false;
  uint32_t vertex_count = 0, vertex_address = 0, vertex_stride = 0;
};

// Command 18's item: [primitive type, base vertex << 16 | start index,
// primitive count]; the index count is count * a + b (the table at
// 0x82000940).
struct PrimitiveInfo {
  gpu::Topology topology;
  uint32_t a, b;
  bool strip;
  bool polygonal;
};

bool GetPrimitiveInfo(uint32_t type, PrimitiveInfo& out) {
  switch (type) {
    case 1:
      out = {gpu::Topology::kPointList, 1, 0, false, false};
      return true;
    case 2:
      out = {gpu::Topology::kLineList, 2, 0, false, false};
      return true;
    case 3:
      out = {gpu::Topology::kLineStrip, 1, 1, true, false};
      return true;
    case 4:
      out = {gpu::Topology::kTriangleList, 3, 0, false, true};
      return true;
    case 5:
      out = {gpu::Topology::kTriangleFan, 1, 2, true, true};
      return true;
    case 6:
      out = {gpu::Topology::kTriangleStrip, 1, 2, true, true};
      return true;
    case 8:  // rectangle list: inline draws only, as two-triangle strips
      out = {gpu::Topology::kTriangleStrip, 3, 0, false, true};
      return true;
    case 13:  // quad list: inline draws only, as a triangle list
      out = {gpu::Topology::kTriangleList, 4, 0, false, true};
      return true;
    default:
      return false;
  }
}

// Xenos blend factors and ops (as the plugin maps them).
gpu::BlendFactor BlendFactor(uint32_t factor) {
  static const gpu::BlendFactor kMap[17] = {
      gpu::BlendFactor::kZero,
      gpu::BlendFactor::kOne,
      gpu::BlendFactor::kZero,
      gpu::BlendFactor::kZero,
      gpu::BlendFactor::kSrcColor,
      gpu::BlendFactor::kOneMinusSrcColor,
      gpu::BlendFactor::kSrcAlpha,
      gpu::BlendFactor::kOneMinusSrcAlpha,
      gpu::BlendFactor::kDstColor,
      gpu::BlendFactor::kOneMinusDstColor,
      gpu::BlendFactor::kDstAlpha,
      gpu::BlendFactor::kOneMinusDstAlpha,
      gpu::BlendFactor::kConstantColor,
      gpu::BlendFactor::kOneMinusConstantColor,
      gpu::BlendFactor::kConstantAlpha,
      gpu::BlendFactor::kOneMinusConstantAlpha,
      gpu::BlendFactor::kSrcAlphaSaturate,
  };
  return factor < 17 ? kMap[factor] : gpu::BlendFactor::kZero;
}

gpu::BlendOp BlendOp(uint32_t op) {
  static const gpu::BlendOp kMap[5] = {gpu::BlendOp::kAdd, gpu::BlendOp::kSubtract,
                                       gpu::BlendOp::kMin, gpu::BlendOp::kMax,
                                       gpu::BlendOp::kReverseSubtract};
  return op < 5 ? kMap[op] : gpu::BlendOp::kAdd;
}

// Zeroed before filling, so it can be compared as bytes.
struct PipelineKey {
  gpu::Shader* vertex;
  gpu::Shader* pixel;
  gpu::PipelineLayout* layout;
  // Each field one 32-bit word (the enums too), as kPipelineStateWords.
  gpu::Topology topology;
  uint32_t primitive_restart;
  uint32_t cull_mode, front_clockwise;  // cull_mode: gpu::CullMode bits
  uint32_t z_enable, z_write;
  gpu::CompareOp z_func;
  uint32_t blend_enable;
  gpu::BlendFactor src_color, dst_color;
  gpu::BlendOp color_op;
  gpu::BlendFactor src_alpha, dst_alpha;
  gpu::BlendOp alpha_op;
  uint32_t write_mask;
  // color_format: kUndefined for none.
  gpu::Format color_format;
  uint32_t depth;
  gpu::SampleCount samples;
  // View targets (--ao): 1 if color attachments 1 and 2 exist, the
  // normals' write mask (0xF for opaque draws of shaders that write them),
  // the light's, and XE_LIGHT (the draw only adds light).
  uint32_t normals, normals_mask, light_mask, light;

  bool operator==(const PipelineKey&) const = default;
};
// Hashed and compared as a whole: no padding.
static_assert(sizeof(PipelineKey) == 3 * sizeof(void*) + 22 * sizeof(uint32_t));
struct PipelineKeyHash {
  size_t operator()(const PipelineKey& key) const {
    return size_t(base::Hash64(&key, sizeof(key)));
  }
};
// The key's words after its handles, as pipeline_list.h keeps them (the
// handles are made again each session).
constexpr uint32_t kPipelineStateWords = 22;
static_assert(offsetof(PipelineKey, light) ==
              offsetof(PipelineKey, topology) + 4 * (kPipelineStateWords - 1));
// The view targets' formats: the normals (.x the normal packed 11_11_10, .y
// its fragment's view distance; shaders/materials/normals_out.glsl) and the
// light (the color's units; xe_color_output).
constexpr gpu::Format kNormalsFormat = gpu::Format::kR32G32Uint;
constexpr gpu::Format kLightFormat = gpu::Format::kR16G16B16A16Float;
std::vector<uint32_t> PipelineStateWords(const PipelineKey& key) {
  std::vector<uint32_t> words(kPipelineStateWords);
  std::memcpy(words.data(), &key.topology, 4 * kPipelineStateWords);
  return words;
}
void SetPipelineStateWords(PipelineKey& key, const std::vector<uint32_t>& words) {
  std::memcpy(&key.topology, words.data(), 4 * kPipelineStateWords);
}
struct HandlePairHash {
  size_t operator()(const std::pair<gpu::BindingLayout*, gpu::BindingLayout*>& key) const {
    return std::hash<const void*>()(key.first) ^
           (std::hash<const void*>()(key.second) * 0x9E3779B97F4A7C15ull);
  }
};

// This frame's texture descriptor sets by contents: open-addressed, kept
// between frames so lookups don't allocate.
class FrameSetCache {
 public:
  // Returns the set slot for the key (words), and whether it was added.
  std::pair<gpu::BindingSet**, bool> FindOrAdd(const uint64_t* words, uint32_t count) {
    if (entries_.size() * 2 >= table_.size()) {
      Grow();
    }
    uint64_t hash = base::Hash64(words, count * sizeof(uint64_t));
    size_t mask = table_.size() - 1;
    for (size_t i = size_t(hash) & mask;; i = (i + 1) & mask) {
      int32_t index = table_[i];
      if (index < 0) {
        table_[i] = int32_t(entries_.size());
        entries_.push_back({hash, uint32_t(words_.size()), count, nullptr});
        words_.insert(words_.end(), words, words + count);
        return {&entries_.back().set, true};
      }
      Entry& e = entries_[index];
      if (e.hash == hash && e.count == count &&
          std::equal(words, words + count, words_.begin() + e.offset)) {
        return {&e.set, false};
      }
    }
  }

  void Clear() {
    entries_.clear();
    words_.clear();
    std::fill(table_.begin(), table_.end(), -1);
  }

 private:
  struct Entry {
    uint64_t hash;
    uint32_t offset, count;
    gpu::BindingSet* set;
  };

  void Grow() {
    table_.assign(std::max<size_t>(table_.size() * 2, 8192), -1);
    size_t mask = table_.size() - 1;
    for (size_t k = 0; k < entries_.size(); k++) {
      size_t i = size_t(entries_[k].hash) & mask;
      while (table_[i] >= 0) {
        i = (i + 1) & mask;
      }
      table_[i] = int32_t(k);
    }
  }

  std::vector<int32_t> table_;
  std::vector<Entry> entries_;
  std::vector<uint64_t> words_;
};

// A clear's color, or depth and stencil.
struct ClearValue {
  struct {
    float float32[4];
  } color{};
  struct {
    float depth;
    uint32_t stencil;
  } depth_stencil{};
};

struct Image {
  gpu::Texture* image = nullptr;
  gpu::TextureView* view = nullptr;
};

// A surface's image: drawn while it's bound, and resolved from.
struct Target {
  bool depth;
  Surface surface;
  gpu::Format format;
  gpu::SampleCount samples;
  gpu::Extent2D guest_extent;  // the surface's, in the guest's pixels
  gpu::Extent2D extent;        // the image's: guest_extent times scale
  Scale2 scale;
  // The frame's size (pitch 1280, so also the menus' 3D views): stretched to
  // the frame's aspect. Draws into one without MSAA (the frame, the screens'
  // own targets) place the HUD and screens in its 16:9 middle instead
  // (Passes::State::DrawMapping).
  bool screen = false;
  // A race main view surface's render-size target (DLSS; State::RenderSized).
  bool render_res = false;
  bool upscale_full = false;  // an upscaled view's full-size target (one sample)
  // At another aspect: drawn from the 3D view's shape since its last clear
  // (a stretched texture sampled, as the bloom's targets are), so what's
  // resolved from it is too.
  bool wide_content = false;
  Image image;               // view: for drawing (depth and stencil)
  gpu::TextureView* sample_view;  // for resolving (depth only, for depth)
  gpu::Layout layout = gpu::Layout::kUndefined;
  uint32_t aspects() const { return depth ? kDepthStencilAspects : gpu::kAspectColor; }
};

// Texture descriptor sets (sets 2 and 3) per pool; a frame that fills its
// pools gets another, kept for later frames.
constexpr uint32_t kTextureSetsPerPool = 8192;
constexpr uint32_t kTextureDescriptorsPerPool = 32768;

// The lowest and highest of `count` indices as the GPU reads them, leaving
// out the restart index (all ones) when `skip_restart`; {UINT32_MAX, 0} if
// none. Plain loops so the compiler vectorizes them.
template <typename T, typename Swap>
std::pair<uint32_t, uint32_t> IndexRangeOf(const uint8_t* data, uint32_t count, bool skip_restart,
                                           Swap swap) {
  constexpr T kRestart = T(~T(0));
  T low = kRestart, high = 0;
  if (skip_restart) {
    // The restart index is the type's largest value, so it never lowers the
    // minimum; it's left out of the maximum.
    for (uint32_t i = 0; i < count; i++) {
      T value;
      std::memcpy(&value, data + sizeof(T) * i, sizeof(T));
      value = swap(value);
      low = std::min(low, value);
      high = std::max(high, value == kRestart ? T(0) : value);
    }
    if (low == kRestart) {
      return {UINT32_MAX, 0};  // only restarts
    }
  } else {
    for (uint32_t i = 0; i < count; i++) {
      T value;
      std::memcpy(&value, data + sizeof(T) * i, sizeof(T));
      value = swap(value);
      low = std::min(low, value);
      high = std::max(high, value);
    }
  }
  if (!count) {
    return {UINT32_MAX, 0};
  }
  return {low, high};
}

std::pair<uint32_t, uint32_t> IndexRange(const uint8_t* data, uint32_t count, bool index_32bit,
                                         uint32_t endian, bool skip_restart) {
  if (!index_32bit) {
    if (endian == uint32_t(xenos::Endian::k8in16)) {
      return IndexRangeOf<uint16_t>(data, count, skip_restart,
                                    [](uint16_t v) { return uint16_t(__builtin_bswap16(v)); });
    }
    return IndexRangeOf<uint16_t>(data, count, skip_restart, [](uint16_t v) { return v; });
  }
  switch (xenos::Endian(endian)) {
    case xenos::Endian::k8in32:
      return IndexRangeOf<uint32_t>(data, count, skip_restart,
                                    [](uint32_t v) { return __builtin_bswap32(v); });
    case xenos::Endian::k8in16:
      return IndexRangeOf<uint32_t>(data, count, skip_restart, [](uint32_t v) {
        return ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
      });
    case xenos::Endian::k16in32:
      return IndexRangeOf<uint32_t>(data, count, skip_restart,
                                    [](uint32_t v) { return (v << 16) | (v >> 16); });
    default:
      return IndexRangeOf<uint32_t>(data, count, skip_restart, [](uint32_t v) { return v; });
  }
}

// IndexRange's results by address, count and format. Index data is written
// only by the library's memcpy, so a result holds while Buffers_NewestWrite
// says the range wasn't written since its scan (asked once a frame per
// range). Open-addressed, emptied when it fills.
class IndexRangeCache {
 public:
  struct Entry {
    uint64_t key;  // see Key; 0 for an empty slot
    uint64_t sequence;  // Buffers_Sequence when scanned
    uint64_t frame;     // last frame it was found unwritten
    uint32_t low, high;
  };

  static uint64_t Key(uint32_t address, uint32_t count, bool index_32bit, uint32_t endian,
                      bool skip_restart) {
    // A draw's count is far below 2^28, leaving room for the format; the
    // address is a physical one (below 2^29), so a key is never 0.
    return (uint64_t(address | 0x80000000u) << 32) | (count & 0x0FFFFFFFu) |
           (uint64_t(index_32bit) << 28) | (uint64_t(endian & 3) << 29) |
           (uint64_t(skip_restart) << 31);
  }

  // The entry for `key`, or an empty slot (key 0).
  Entry& Find(uint64_t key) {
    if (size_ * 2 >= slots_.size()) {
      Reset(slots_.size() < kMaxSlots ? slots_.size() * 2 : slots_.size());
    }
    size_t mask = slots_.size() - 1;
    size_t i = (key * 0x9E3779B97F4A7C15ull) >> shift_;
    while (slots_[i].key && slots_[i].key != key) {
      i = (i + 1) & mask;
    }
    return slots_[i];
  }

  void Added() { size_++; }

 private:
  static constexpr size_t kMaxSlots = size_t(1) << 16;
  void Reset(size_t slots) {
    slots = std::max<size_t>(slots, 4096);
    shift_ = 64 - std::countr_zero(slots);
    slots_.assign(slots, Entry{});
    size_ = 0;
  }
  std::vector<Entry> slots_;
  size_t size_ = 0;
  uint32_t shift_ = 64;
};

// The translations, how they connect, and the microcode hashes (for
// diagnostics).
struct ShaderLookup {
  TranslatedShader* vertex = nullptr;
  TranslatedShader* pixel = nullptr;
  ShaderCache::Interface interface;
  uint64_t vertex_hash = 0, pixel_hash = 0;
};

// Shader lookups keyed by what the draw reads from the shader objects instead
// of the microcode hash: both objects, microcode address and size, the id the
// vertex shader is patched for and the bound declaration's, and the registers
// and flags the interface depends on. The game's Direct3D changes a vertex
// shader only by patching it, which changes that id. Translations are never
// freed. Open-addressed, at most half full, never emptied (~600 keys).
class ShaderLookupTable {
 public:
  struct Key {
    uint32_t words[12];
    bool operator==(const Key& other) const {
      return std::memcmp(words, other.words, sizeof(words)) == 0;
    }
  };

  const ShaderLookup* Find(const Key& key) const {
    if (slots_.empty()) {
      return nullptr;
    }
    size_t mask = slots_.size() - 1;
    for (size_t i = HashOf(key) & mask;; i = (i + 1) & mask) {
      const Slot& slot = slots_[i];
      if (!slot.used) {
        return nullptr;
      }
      if (slot.key == key) {
        return &slot.value;
      }
    }
  }

  // After Find returned null.
  void Add(const Key& key, const ShaderLookup& value) {
    if ((size_ + 1) * 2 > slots_.size()) {
      Grow();
    }
    Place(key, value);
    size_++;
  }

 private:
  struct Slot {
    Key key;
    bool used;
    ShaderLookup value;
  };
  static size_t HashOf(const Key& key) {
    uint64_t h = 0;
    for (int i = 0; i < 12; i += 2) {
      uint64_t word;
      std::memcpy(&word, &key.words[i], 8);
      h = (h ^ word) * 0x9E3779B97F4A7C15ull;
    }
    // MurmurHash3's finalizer: multiplying only carries bits upward.
    h ^= h >> 33;
    h *= 0xFF51AFD7ED558CCDull;
    h ^= h >> 33;
    h *= 0xC4CEB9FE1A85EC53ull;
    h ^= h >> 33;
    return size_t(h);
  }
  void Place(const Key& key, const ShaderLookup& value) {
    size_t mask = slots_.size() - 1;
    size_t i = HashOf(key) & mask;
    while (slots_[i].used) {
      i = (i + 1) & mask;
    }
    slots_[i] = {key, true, value};
  }
  void Grow() {
    std::vector<Slot> old = std::move(slots_);
    slots_.assign(std::max<size_t>(old.size() * 2, 1024), Slot{});
    for (const Slot& slot : old) {
      if (slot.used) {
        Place(slot.key, slot.value);
      }
    }
  }
  std::vector<Slot> slots_;
  size_t size_ = 0;
};

}  // namespace

struct Passes::State {
  gpu::Device* gpu_device = nullptr;
  uint32_t frames_in_flight = 0;

  // Resolution scale of every target and resolve destination; guest pixel
  // positions (viewports, scissors, resolve rectangles) are scaled and
  // rounded. Shaders stay unscaled: none reads the pixel position or fetches
  // in texels.
  float scale = 1.0f;
  // --aspect_ratio over 16:9. Away from 1, the frame-sized targets (pitch
  // 1280) and the 3D view are stretched: wider by it, or taller below 16:9.
  // The game's projection is widened to match (subtick/car_transforms.cpp),
  // so the 3D view shows more; the HUD and the screens keep 16:9, at
  // ui_scale and ui_offset (guest frame pixels to host).
  float aspect = 1.0f;
  Scale2 screen_scale;
  float ui_scale = 1.0f;
  float ui_offset[2] = {0.0f, 0.0f};
  // Away from 1 (scale or aspect), the 3D view (1024x576, upscaled by the
  // game to 1280x720) and the textures it's resolved into are drawn 1.25
  // times larger again, so the game's upscale becomes a 1:1 copy.
  Scale2 main_view_scale;
  static int32_t ScaledBy(int32_t guest, float by) { return int32_t(std::lround(guest * by)); }
  static uint32_t ScaledBy(uint32_t guest, float by) {
    return uint32_t(std::lround(guest * by));
  }
  static gpu::Extent2D ScaledBy(gpu::Extent2D guest, Scale2 by) {
    return {std::max(ScaledBy(guest.width, by.x), 1u), std::max(ScaledBy(guest.height, by.y), 1u)};
  }
  // Guest pixels to host in a draw: scaled, then offset (the HUD's 16:9 box).
  struct Mapping {
    Scale2 scale;
    float offset[2] = {0.0f, 0.0f};
    float X(float guest) const { return guest * scale.x + offset[0]; }
    float Y(float guest) const { return guest * scale.y + offset[1]; }
    int32_t RoundX(int32_t guest) const { return int32_t(std::lround(X(float(guest)))); }
    int32_t RoundY(int32_t guest) const { return int32_t(std::lround(Y(float(guest)))); }
  };
  // What DrawMapping goes by, at another aspect.
  struct DrawShape {
    bool samples_wide = false;  // a texture of the 3D view's shape (ResolvedWide)
    bool textured = false;
    bool screen_space = false;  // a screen-space vertex shader, or pixel coordinates
    bool ui_library = false;    // the UI library's quads and texts (the HUD, the screens)
    bool full_frame = false;    // inline vertices covering the whole frame
    bool has_center = false;    // inline vertices: their middle, guest pixels
    float center_x = 0.0f, center_y = 0.0f;
  };
  // Below 16:9 in races: the HUD goes to the frame's
  // edges: its top third to the top, its bottom third to the bottom, and the
  // middle third's sides to the nearer edge (the minimap's name under it).
  // What's in the middle across (a countdown, a message) stays. Not on a
  // screen drawn over the race (a loading screen: `screen_frame`).
  bool anchor_hud = false;
  // This frame has a full-frame UI draw (a loading screen's backdrop).
  bool screen_frame = false;
  void AnchorToEdge(Mapping& mapping, const DrawShape& shape, float guest_width,
                    float guest_height) const {
    if (!anchor_hud || boxed || screen_frame || !shape.has_center || mapping.offset[1] <= 0.0f) {
      return;
    }
    bool up = shape.center_y < guest_height / 3.0f;
    bool down = shape.center_y > guest_height * 2.0f / 3.0f;
    if (!up && !down && std::abs(shape.center_x - guest_width * 0.5f) > guest_width / 8.0f) {
      up = shape.center_y < guest_height * 0.5f;
      down = !up;
    }
    if (up) {
      mapping.offset[1] = 0.0f;
    } else if (down) {
      mapping.offset[1] *= 2.0f;
    }
  }
  DrawShape ShapeOf(const DrawCall& call, const TranslatedShader* vertex,
                    const TranslatedShader* pixel) const;
  // How a draw into `target` is placed: by the target's scale, or for the
  // HUD and screens in a frame-sized target the 16:9 box. A draw sampling a
  // stretched texture (the 3D view, the frame) and a full-frame fade are
  // stretched with the frame; a screen-space picture in a stretched 3D target
  // (a backdrop, the bumper view's mirror) keeps its shape in its middle.
  Mapping DrawMapping(const Target& target, const DrawShape& shape) const;
  // Below 16:9 outside races (the menus, the parking area): the frame is drawn
  // 16:9 in its middle, letterboxed (`boxed`, set at each draw). The 3D view
  // and frame-sized targets are drawn at one scale then, from their corner.
  bool boxed = false;
  Scale2 BoxedOr(const Target& target) const {
    if (!boxed) {
      return target.scale;
    }
    if (IsMainViewSurface(target.surface)) {
      return main_view_boxed_scale;
    }
    return target.screen ? Scale2{ui_scale, ui_scale} : target.scale;
  }
  Scale2 main_view_boxed_scale;
  // At another aspect, a frame with nothing of the 3D view's shape drawn
  // (the menus' screens, loading): black outside the 16:9 box, as the game
  // only draws inside it. `extent`: the frame's host pixels.
  void ClearOutsideHud(gpu::CommandList* commands, Target& target, gpu::Extent2D extent);
  bool UiTarget(const Target& target) const {
    return aspect != 1.0f && target.screen && !target.depth &&
           (target.samples == gpu::SampleCount::k1 || &target == last_front);
  }
  static bool IsMainViewSurface(const Surface& surface) {
    return surface.pitch == kMainViewPitch && surface.msaa == 1;
  }
  // What's shown and the main view's drawn part, scaled.
  gpu::Extent2D shown_extent{kShownWidth, kShownHeight};
  gpu::Extent2D main_view_extent{kMainViewWidth, kMainViewHeight};

  // Mirrors of guest physical memory at the same offsets: the shaders'
  // storage buffer (set 0) and the index buffer. The driver won't import
  // guest memory (a shared memory-file mapping), so draws' index and vertex
  // ranges are copied in once a frame. One per frame in flight, so copies
  // don't overwrite vertices the GPU is still drawing.
  struct GuestMirror {
    gpu::Buffer* buffer = nullptr;
    uint8_t* mapped = nullptr;
    gpu::BindingSet* set = nullptr;
    // address << 32 | size: Buffers_Sequence when copied.
    std::unordered_map<uint64_t, uint64_t> copied;
  };
  std::vector<GuestMirror> mirrors;
  // With mirror_by_tick (two mirrors): draws read the front mirror, swapped
  // only as a logic pass's list starts replaying; memcpy's writes go at frame
  // starts to the other mirror, which no frame in flight reads. Inline
  // vertices get a part of their region per frame slot.
  bool mirror_by_tick = false, mirror_to_both = false;
  uint8_t* guest_base = nullptr;
  uint32_t front_mirror = 0;
  std::vector<std::pair<uint32_t, uint32_t>> mirror_pending[2], mirror_taken;
  // Writes the front mirror hasn't had, sorted by start (for diagnostics).
  std::vector<std::pair<uint32_t, uint32_t>> front_missing;
  uint32_t front_missing_longest = 0;
  struct MirrorByTickStats {
    uint64_t frames = 0, swaps = 0, writes = 0, bytes = 0;
    uint64_t stale[2] = {}, stale_bytes[2] = {};  // [render-only list]
    uint64_t stale_lines = 200;
  } by_tick;
  GuestMirror& draw_mirror() { return mirrors[mirror_by_tick ? front_mirror : frame]; }
  // Whether draws pass their ranges to Mirror: always, except with
  // mirror_by_tick and no mirror diagnostics.
  bool MirrorPerDraw() const {
    return !mirror_by_tick || check_mirror || check_mirror_frames || check_late_writes ||
           check_clobbers || verify_mirror || log_index_ranges ||
           Buffers_Logging() || Buffers_LogPhysicalWrites();
  }
  uint32_t inline_slot_size() const {
    return mirror_by_tick ? kInlineVerticesSize / frames_in_flight : kInlineVerticesSize;
  }
  void MirrorByTickFrameStart(uint8_t* base);
  std::unordered_set<uint64_t> mirrored;  // address << 32 | size, this frame
  uint32_t inline_offset = 0;  // this frame's inline vertices so far
  uint32_t fan_slot_size() const {
    return mirror_by_tick ? kFanIndicesSize / frames_in_flight : kFanIndicesSize;
  }
  uint32_t fan_offset = 0;  // this frame's fans as lists so far
  // A triangle fan's `count` indices (at `index_address`, or 0..count-1 for
  // inline vertices) as a list in the mirror, restarts ending a fan. Sets
  // `start` and the type; returns the index count, 0 if it doesn't fit.
  uint32_t FanToList(uint8_t* base, bool inline_vertices, bool index_32bit,
                     uint32_t index_address, uint32_t count, bool restart, uint64_t& start,
                     gpu::IndexType& type);
  // check_mirror: each range's hash when copied, to find ranges that change
  // within a frame.
  bool check_mirror = false;
  // watch_draws: each main view draw's inputs, to log what changes between
  // frames when the camera stands still.
  bool watch_draws = false;
  // The draw ID pass (record_draws): each main view draw redrawn after the
  // frame, writing its recorded_draws number into an R32_UINT image.
  struct IdDraw {
    uint32_t number;
    gpu::Shader* vertex;
    gpu::PipelineLayout* layout;
    gpu::BindingSet* sets[4];
    uint32_t offsets[5];
    gpu::Viewport viewport;
    gpu::Rect2D scissor;
    uint64_t index_offset;
    gpu::IndexType index_type;
    uint32_t index_count;
    PipelineKey key;
    float bias_constant, bias_slope;
  };
  std::vector<IdDraw> id_draws;
  std::unordered_map<gpu::PipelineLayout*, gpu::PipelineLayout*> id_layouts;
  std::unordered_map<PipelineKey, gpu::Pipeline*, PipelineKeyHash> id_pipelines;
  gpu::Shader* id_pixel = nullptr;
  Image id_image, id_depth;
  bool id_drawn = false;  // this frame, for the dump
  // The first 3D view drawn this frame (race, garage, shops or parking
  // area), and its drawn part. The images are the shown extent.
  const Target* id_target = nullptr;
  gpu::Extent2D id_extent{};
  gpu::Pipeline* GetIdPipeline(const IdDraw& draw);
  void DrawIds(gpu::CommandList* commands);
  // --shader_id_view: the ID pass every frame with IDs from shader hashes (or
  // draws), drawn over the frame in each ID's color. The legend: this frame's
  // IDs, and the last frame's for the overlay.
  int32_t id_view = 0;
  uint32_t id_view_draw = 0;  // draws given an ID this frame
  std::vector<Passes::ShaderIdEntry> id_legend_frame, id_legend;
  std::unordered_map<uint32_t, size_t> id_legend_index;
  gpu::BindingLayout* id_view_set_layout = nullptr;
  gpu::PipelineLayout* id_view_layout = nullptr;
  gpu::BindingPool* id_view_pool = nullptr;
  gpu::BindingSet* id_view_set = nullptr;
  gpu::Shader* id_view_pixel = nullptr;
  bool id_view_failed = false;
  std::map<std::pair<gpu::Format, gpu::SampleCount>, gpu::Pipeline*> id_view_pipelines;
  bool CreateIdImages();
  bool CreateIdViewResources();
  void DrawShaderIdView(gpu::CommandList* commands, Target& target, gpu::Extent2D extent);
  uint64_t watch_pixel_shader = 0;  // only its draws, if set
  bool hide_cubes = false;
  uint64_t mismatched_seen = 0;
  std::unordered_set<std::string> mismatch_lines;
  bool no_index_clamp = false;  // debugging aid
  // Pixel shaders given PsParamGen (a bit per interpolator), and each one's
  // interpolator masks (bits 16-31: with SQ_PROGRAM_CNTL's param_gen set).
  std::map<uint64_t, uint32_t> param_gen_by_shader;
  std::map<uint64_t, uint64_t> interpolators_by_shader;  // placeholders for cube maps (debugging aid)
  // The two maps above are only logged, and cost two shader hashes a draw.
  bool collect_interfaces = true;
  struct WatchedDraw {
    uint64_t frame = 0;
    std::vector<uint32_t> system, vertex_floats, pixel_floats, bool_loop, fetch;
    std::string key;
  };
  std::map<std::tuple<uint64_t, uint64_t, uint32_t, uint32_t, uint32_t>, WatchedDraw> watched;
  std::map<std::tuple<uint64_t, uint64_t, uint32_t, uint32_t>, uint32_t> watched_this_frame;
  uint64_t watched_changes = 0, watched_draws = 0;
  std::vector<std::string> watch_lines;
  void WatchDraw(const TranslatedShader* vertex, const TranslatedShader* pixel,
                 uint32_t index_address, uint32_t primitive_count, const PipelineKey& key,
                 const uint32_t* system, const uint32_t* vertex_floats,
                 const uint32_t* pixel_floats, const uint32_t* bool_loop, const uint32_t* fetch);
  std::unordered_map<uint64_t, uint64_t> mirrored_hashes;
  // check_mirror_frames: each range's hash when last copied, and how often
  // it changed since the last log.
  bool check_mirror_frames = false;
  // Debugging aids: copy every range every frame; compare ranges not copied
  // with guest memory.
  bool copy_all = false, verify_mirror = false;
  // Don't record state calls that repeat what the command buffer holds.
  bool skip_repeated_state = true;
  // check_late_writes: this frame's copied ranges and hashes, to find ranges
  // written after we copied them.
  bool check_late_writes = false;
  struct CopiedRange {
    uint32_t address, size;
    uint64_t hash;
    bool index;
    uint64_t vertex_shader;
  };
  std::vector<CopiedRange> copied_ranges;
  uint64_t current_vertex_shader = 0, current_pixel_shader = 0;
  uint32_t vertex_shader_patches = 0;  // g_vertex_shader_patches at the last draw
  std::vector<std::string> declaration_lines;
  // check_clobbers: this frame's copied ranges by start, to find copies that
  // change bytes an earlier draw's copy put in the mirror (the GPU draws the
  // whole frame after its copies, so that draw gets the new bytes). Counted
  // per pair of shaders, earlier draw's first.
  bool check_clobbers = false;
  struct ClobberRange {
    uint32_t end;
    bool index;
    uint64_t vertex_shader, pixel_shader;
  };
  std::multimap<uint32_t, ClobberRange> clobber_ranges;
  uint32_t clobber_longest = 0;
  uint64_t clobbers = 0, clobbered_bytes = 0, clobber_copies = 0;
  std::map<std::array<uint64_t, 4>, uint64_t> clobbers_by_shaders;
  std::string clobber_sample;
  uint8_t* last_base = nullptr;
  uint64_t late_written = 0, late_checked = 0;
  std::map<uint64_t, uint64_t> late_by_shader;  // vertex shader: count
  std::string late_sample;
  struct RangeHistory {
    uint64_t hash;
    uint32_t changes;
    bool index;
  };
  std::unordered_map<uint64_t, RangeHistory> range_history;
  // check_mirror_frames, per frame: bytes copied that differ from the last
  // copy, bytes never copied before, and what copying only each draw's
  // lowest to highest vertex would copy.
  uint64_t mirror_frames = 0, mirror_changed_bytes = 0, mirror_new_bytes = 0,
           mirror_vertex_bytes = 0, used_vertex_bytes = 0;
  std::unordered_set<uint64_t> used_mirrored;
  IndexRangeCache index_cache;
  bool cache_index_ranges = true;
  // DrawIndexRange's Buffers_NewestWrite answer (kNewestUnknown if it didn't
  // ask), for Mirror.
  uint64_t draw_index_newest = kNewestUnknown;
  // IndexRange's result, from index_cache when it holds.
  std::pair<uint32_t, uint32_t> DrawIndexRange(uint8_t* base, uint32_t address, uint32_t count,
                                               bool index_32bit, uint32_t endian,
                                               bool skip_restart);
  // log_index_ranges: each draw's index range as last scanned, to see how
  // often a scan could be reused and whether it would match.
  bool log_index_ranges = false;
  struct IndexRangeSeen {
    uint64_t sequence;  // Buffers_Sequence when scanned
    uint32_t low, high;
    uint64_t frame;  // mirror_frames when last seen
  };
  std::unordered_map<uint64_t, IndexRangeSeen> index_ranges_seen;
  struct IndexRangeCounts {
    uint64_t frames = 0, scans = 0, indices = 0, first = 0, same_frame = 0, written = 0,
             unchanged = 0, unchanged_indices = 0, mismatched = 0, distinct = 0,
             mirror_calls = 0, mirror_repeats = 0, newest_asked = 0, nothing_taken = 0,
             writes = 0;
    uint64_t frame_sequence = 0;  // Buffers_Sequence at the frame's start
    uint32_t mismatch_sample[6] = {};  // address, count, cached low/high, scanned low/high
  } index_range_counts;
  void CountIndexRange(uint32_t address, uint32_t count, bool index_32bit, uint32_t endian,
                       bool skip_restart, uint32_t low, uint32_t high);
  // log_texture_bindings: how much texture binding repeats (see
  // TakeTextureBindings).
  bool log_texture_bindings = false;
  struct TextureBindingCounts {
    uint64_t frames = 0, draws = 0, draws_textured = 0, draws_same = 0, draws_same_words = 0,
             vertex_same = 0, pixel_same = 0, views = 0, view_same_slot = 0,
             view_same_slot_words = 0, view_seen = 0, samplers = 0, sampler_same_slot = 0,
             sampler_seen = 0, sets = 0, sets_found = 0;
    uint64_t generation = 0;  // the texture cache's when last taken
  } binding_counts;
  struct LastBinding {
    uint32_t words[10];  // the fetch constant, then the view type or overrides
    uint64_t generation;
    bool valid;
  };
  LastBinding last_view[32] = {}, last_sampler[32] = {};
  std::unordered_map<uint64_t, uint64_t> views_seen;  // by key hash: generation
  std::unordered_set<uint64_t> samplers_seen;
  struct LastDraw {
    const TranslatedShader* vertex = nullptr;
    const TranslatedShader* pixel = nullptr;
    uint64_t generation = 0;
    uint32_t fetch[192] = {};
    bool valid = false;
  } last_draw;
  void CountBinding(bool view, uint32_t slot, const uint32_t* fetch, const uint32_t extra[4]);
  void CountDrawBindings(const TranslatedShader* vertex, const TranslatedShader* pixel);
  // log_shader_lookups: how much of the shader lookup repeats, and keys
  // whose microcode now hashes differently (stale), split by whether a
  // g_vertex_shader_patches patch came between (see TakeShaderLookups).
  bool log_shader_lookups = false;
  struct ShaderKey {
    uint32_t object, microcode, size, patched_for, declaration_id, copy;
  };
  struct ShaderSeen {
    uint64_t hash;
    uint32_t patches;  // g_vertex_shader_patches when last seen
  };
  std::unordered_map<uint64_t, ShaderSeen> shaders_seen[2];  // by key hash; vertex, pixel
  std::unordered_set<uint64_t> lookups_seen;  // whole lookups' key hashes
  struct ShaderLookupCounts {
    uint64_t frames = 0, draws = 0, copies = 0, lookup_same = 0, lookup_seen = 0;
    uint64_t same[2] = {}, seen[2] = {}, stale[2] = {}, stale_patched[2] = {};
    ShaderKey stale_sample[2] = {};
    uint64_t stale_hashes[2][2] = {};  // the sample's hash before and now
    uint32_t patches = 0;  // g_vertex_shader_patches when last taken
  } lookup_counts;
  struct LastLookup {
    uint64_t key[2], lookup;
    bool valid;
  } last_lookup = {};
  void CountShaderLookup(const ShaderKey keys[2], const uint64_t hashes[2],
                         uint32_t program_control, uint32_t context_misc, bool point,
                         bool rectangle_list);
  void LogGlow();
  // The glow on frames without a tick: the game copies the cross-faded glow
  // into its history texture only on ticks, so on render-only frames the star
  // blurs after it would read the last tick's glow. After a render-only
  // frame's cross-fade the glow is copied into the history for that frame;
  // the tick's history is saved first and put back at the frame's end, so it
  // still advances once a tick.
  struct GlowHistory {
    bool pending = false;  // the draw in progress was the cross-fade
    uint32_t fetch[6] = {};  // the history's fetch constant
    uint32_t target = 0;     // the cross-fade's render target object
    uint32_t flags = 0xF4000000u;  // the ticks' history resolve (exponent bias -3)
    bool ours = false;             // the resolve in progress is this one
    gpu::Texture* image = nullptr;  // the history's image, while it holds this frame's
    Scale2 scale;                   // its scale
    Image saved;                    // its tick contents
    gpu::Extent2D extent{};
    gpu::Format format{};
  } glow_history;
  void UpdateGlowHistory(gpu::CommandList* commands, uint8_t* base);
  void RestoreGlowHistory(gpu::CommandList* commands);
  // Between the history (kept in kShaderRead) and the saved copy (kept in
  // kCopyDest): saved into the copy, or put back from it.
  void CopyGlowHistory(gpu::CommandList* commands, gpu::Texture* history, gpu::Texture* saved,
                       gpu::Extent2D extent, bool put_back);
  // Debugging aids: skip this pixel shader's draws; record_draws describes
  // each draw in a dump.
  uint64_t skip_pixel_shader = 0;
  bool skip_motion_blur = false;  // --motion_blur=false
  bool hide_hud = false;          // the debug camera's H
  // The screens aren't drawn at their own 1280x720 (set in Init).
  bool menu_texture_filtering = false;
  bool record_draws = false;
  // log_glow: per frame, the kGlowCrossFade draws and the texture they
  // read, and 256x144 resolves without a clear (the history written back);
  // logged once a second.
  bool log_glow = false;
  struct GlowFrame {
    uint32_t cross_fades = 0, history_resolves = 0, cross_fade_texture = 0,
             history_address = 0;
    std::vector<uint32_t> addresses;  // the 256x144 resolves without a clear
    std::string constants;  // the cross-fade's pixel float constants
  } glow_frame;
  std::array<std::string, 2> glow_addresses;  // an example frame's, by kind
  std::array<std::string, 2> glow_constants;  // the last cross-fade's, by kind
  struct GlowCounts {
    uint64_t frames = 0, cross_fades = 0, history_resolves = 0, reads_history = 0;
  };
  std::array<GlowCounts, 2> glow_counts{};  // render-only, logic
  std::string glow_pattern;
  std::chrono::steady_clock::time_point glow_last_log{};
  frame_dump::Frame dump_frame;  // record_draws
  // The pixel shaders drawn into the main view this frame and the last.
  std::vector<uint64_t> frame_pixel_shaders, last_pixel_shaders;

  // Targets by surface (color or depth, EDRAM base, pitch, samples, format),
  // and the bound ones.
  std::map<std::array<uint32_t, 7>, Target> targets;
  Target* bound_color = nullptr;
  Target* bound_depth = nullptr;
  bool bound_normals = false;  // the color's normals target attached too
  gpu::Extent2D render_extent{};
  bool rendering = false;
  Target* main_view = nullptr;  // drawn into this frame
  // Resolved to the front buffer this frame, and the front buffer's size.
  Target* front = nullptr;
  Target* last_front = nullptr;  // in any frame so far
  gpu::Extent2D front_extent{};
  bool logged_front = false;
  std::unordered_set<uint64_t> logged_tilings, logged_tiled_resolves;

  // What's shown, and this frame's resolve destinations.
  Image shown;
  gpu::Layout shown_layout = gpu::Layout::kUndefined;
  // --xbox_gamma: a gamma table (xbox_gamma_table.h) applied to `shown` in
  // place (gamma.comp).
  const uint16_t* gamma_values = nullptr;
  gpu::Buffer* gamma_table = nullptr;
  gpu::BindingLayout* gamma_set_layout = nullptr;
  gpu::PipelineLayout* gamma_layout = nullptr;
  gpu::Pipeline* gamma_pipeline = nullptr;
  gpu::BindingPool* gamma_pool = nullptr;
  gpu::BindingSet* gamma_set = nullptr;
  bool gamma_ready = false;  // the table has been uploaded
  bool CreateGammaResources();
  void ApplyGamma(gpu::CommandList* commands);
  // --anti_aliasing=cmaa2 (generated_cmaa2.h) on the main view, before its
  // cmaa2_at-th color resolve of a frame.
  bool cmaa2 = false;
  // At the whole scene (kXeGtaoRaceResolve), before the post-processing.
  static constexpr uint32_t cmaa2_at = 2;
  // --cmaa2_threshold, taken each frame (Cmaa2 keeps pipelines per value).
  float cmaa2_threshold = 0.05f;
  uint32_t main_view_resolves = 0;  // this frame's, of the main view's color
  // GPU physical address the rear-view mirror (kMirrorPitch) is resolved to;
  // the side and interior mirrors sample it and take no AO.
  uint32_t mirror_texture = 0;
  std::unordered_set<uint32_t> logged_main_view_resolves;
  struct AaView;
  struct Cmaa2 {
    bool tried = false, ready = false, control_cleared = false;
    gpu::Extent2D extent{};
    // output starts as a copy of input: only changed pixels are written.
    // heads: the blend item list heads.
    Image input, output, edges, heads;
    gpu::Layout input_layout = gpu::Layout::kUndefined, output_layout = gpu::Layout::kUndefined,
                edges_layout = gpu::Layout::kUndefined, heads_layout = gpu::Layout::kUndefined;
    // Shape candidates, blend locations, blend items, control, indirect
    // dispatch arguments (bindings 3, 4, 5, 7, 8).
    std::array<gpu::Buffer*, 5> buffers{};
    gpu::BindingLayout* set_layout = nullptr;
    gpu::PipelineLayout* layout = nullptr;
    // Edges, dispatch arguments, process candidates, deferred apply: the
    // current threshold's, from by_threshold (by the float's bits).
    std::array<gpu::Pipeline*, 4> pipelines{};
    std::array<gpu::Shader*, 4> modules{};
    std::map<uint32_t, std::array<gpu::Pipeline*, 4>> by_threshold;
    uint32_t threshold_bits = 0;
    bool has_threshold = false;
    gpu::BindingPool* pool = nullptr;
    gpu::BindingSet* set = nullptr;
    // Writes output back into every sample of the main view.
    gpu::BindingSet* copy_set = nullptr;
  };
  bool CreateCmaa2Resources(AaView& v, const Target& main, gpu::Extent2D extent);
  // The pipelines for --cmaa2_threshold's value (made on first use).
  bool UseCmaa2Threshold(Cmaa2& c);
  void ApplyCmaa2(gpu::CommandList* commands, AaView& v, Target& main, gpu::Extent2D extent,
                  float exposure);
  // --anti_aliasing=fxaa (shaders/fxaa.frag), at the same resolve.
  bool fxaa = false;
  // --anti_aliasing=dlaa, fsr or xess, or --upscaler at a --render_scale
  // other than 100: that upscaler (upscaler.h) on the race view at
  // kXeGtaoRaceResolve and on the garage's view before its first tile is
  // resolved, with the draws before it jittered (a Halton 2,3 pattern) and
  // the depth and motion built for it. At 100% it keeps the view's size;
  // otherwise the view is drawn at upscale_ratio of it (its render-size
  // targets, render_res) and upscaled into the full-size target the rest of
  // the frame takes (`upscaled`).
  bool upscale = false;
  UpscalerKind upscaler_kind = UpscalerKind::kDlss;
  // 0 the view's own size (native), 1-4 quality, balanced, performance,
  // ultra performance; upscale_ratio the render size's share of each side.
  uint32_t upscale_quality = 0;
  float upscale_ratio = 1.0f;
  Scale2 main_view_render_scale;   // main_view_scale times upscale_ratio
  // This frame's view is upscaled already: its draws are no longer
  // jittered, and its targets are the full-size ones.
  bool upscaled = false;
  // The garage's view (and the menus' car views): the guest's 4x surfaces
  // drawn while tiling, outside races.
  bool IsGarageViewSurface(const Surface& surface) const {
    return tiling && surface.msaa == 2 && !Renderer_ReplayingInRace();
  }
  // Surfaces the upscaler's view is drawn into: the race's main view, the
  // garage's view.
  bool IsUpscaledSurface(const Surface& surface) const {
    return (IsMainViewSurface(surface) && Renderer_ReplayingInRace()) ||
           IsGarageViewSurface(surface);
  }
  float frame_ms = 16.7f;  // since the last frame (FSR)
  std::chrono::steady_clock::time_point last_frame_start{};
  uint32_t JitterPhases() const {
    return std::max(8u, uint32_t(std::lround(8.0f / (upscale_ratio * upscale_ratio))));
  }
  // A main view target's drawn part (1024x576 at its scale).
  gpu::Extent2D MainViewDrawn(const Target& t) const {
    const gpu::Extent2D drawn = ScaledBy(gpu::Extent2D{kMainViewWidth, kMainViewHeight}, t.scale);
    return {std::min(drawn.width, t.extent.width), std::min(drawn.height, t.extent.height)};
  }
  // Whether the upscaled views' draws now go to render-size targets.
  bool RenderSized() const { return upscale && !upscaled; }
  void SetUpscalerKind(UpscalerKind kind);
  void SetUpscaleRatio(float ratio);
  std::unique_ptr<Upscaler> upscaler;
  bool upscaler_tried = false;
  Image upscale_output;  // the 3D view's format, for unordered access
  gpu::Layout upscale_output_layout = gpu::Layout::kUndefined;
  gpu::Format upscale_output_format = gpu::Format::kUndefined;
  gpu::Extent2D upscale_extent{};
  // --aa_debug for any method, in two halves: where the anti-aliasing ran,
  // how much it changed each pixel into a mask (aa_debug.frag); after the
  // post-processing, the mask drawn in red over the view (aa_debug_show.frag),
  // so the bloom and the rest never read it. `before` (and its layout and
  // drawn part): the view before the anti-aliasing, single-sampled, already
  // tonemapped if `before_toned` (CMAA2's and FXAA's input); null for MSAA
  // alone (its samples against their average). `target`'s `extent` is after.
  void MakeAaMask(gpu::CommandList* commands, Image* before, gpu::Layout* before_layout,
                  gpu::Extent2D before_size, gpu::Extent2D before_extent, bool before_toned,
                  Target& target, gpu::Extent2D extent, float exposure);
  // The mask over `target`'s `extent` (the whole view, whatever its size),
  // once a frame: the race at its final color, else the front buffer.
  void ShowAaDebug(gpu::CommandList* commands, Target& target, gpu::Extent2D extent);
  struct AaDebug {
    bool tried = false, ready = false;
    gpu::BindingLayout* diff_set_layout = nullptr;
    gpu::PipelineLayout *diff_layout = nullptr, *show_layout = nullptr;
    gpu::Shader *diff_pixel = nullptr, *ms_pixel = nullptr, *show_pixel = nullptr;
    gpu::Sampler* linear = nullptr;
    std::vector<gpu::BindingPool*> pools;  // per frame in flight
    std::vector<uint64_t> pool_frames;     // frame_serial each was last reset in
    gpu::Pipeline *diff = nullptr, *ms = nullptr;
    std::map<std::pair<gpu::Format, gpu::SampleCount>, gpu::Pipeline*> show;
    Image mask;  // R16 float, the anti-aliased view's drawn size
    gpu::Layout layout = gpu::Layout::kUndefined;
    gpu::Extent2D extent{};
    uint64_t mask_frame = ~0ull, shown_frame = ~0ull;  // frame_serial
  } aa_debug_state;
  bool CreateAaDebugResources();
  // The view's MSAA resolved, the upscaler's input.
  Image upscale_input;
  gpu::Layout upscale_input_layout = gpu::Layout::kUndefined;
  gpu::Format upscale_input_format = gpu::Format::kUndefined;
  gpu::Extent2D upscale_input_extent{};
  bool MakeUpscaleImage(Image& image, gpu::Layout& layout, gpu::Extent2D& made,
                        gpu::Format& made_format, gpu::Extent2D extent, gpu::Format format);
  bool logged_upscale_skip = false;
  uint32_t jitter_index = 0;
  float jitter[2] = {};  // this frame's, in pixels (x right, y down)
  // Whether this frame's upscaled view draws are jittered (set at
  // BeginFrame): the upscaler ran last frame, so this one has its view too.
  bool jittered = false;
  uint64_t upscaled_frame = 0;  // frame_serial when the upscaler last ran
  // Whether `view` builds its depth and motion: for the AO, or the upscaler.
  bool MotionWanted(uint32_t view) const;
  bool aa_debug = false;
  struct Fxaa {
    bool tried = false, ready = false;
    gpu::Extent2D extent{};
    Image input;
    gpu::Layout input_layout = gpu::Layout::kUndefined;
    gpu::Sampler* sampler = nullptr;  // linear: FXAA reads between pixels
    gpu::BindingPool* pool = nullptr;
    gpu::BindingSet* set = nullptr;
    gpu::Shader* pixel = nullptr;
    gpu::Pipeline* pipeline = nullptr;
  };
  bool CreateFxaaResources(AaView& v, const Target& main, gpu::Extent2D extent);
  // The 3D view's last passes: --tone_mapping (shaders/tone_mapping.frag,
  // with exposure.comp for --auto_exposure), then --cas (shaders/cas.frag,
  // FidelityFX CAS), then with --hdr the HDR scene (hdr_tone.frag). The race's
  // main view at its resolve right after the game's final color (ps
  // C5EDA6DC536A2095; final_color_target); the menus' 3D view (garage,
  // parking area) before its first tile is resolved, after the AO and
  // anti-aliasing, its values taken at the resolve's exponent bias. The view
  // is resolved into `input`, tone mapped into `toned` (or straight back when
  // CAS is off), and sharpened back into the view's samples, so the frame
  // and HUD take it as the game's own.
  Target* final_color_target = nullptr;
  bool tone_mapping = false;  // --tone_mapping=gt7, taken each frame
  struct FinalPasses {
    bool tried = false, ready = false;
    gpu::Extent2D extent{};
    Image input, toned;
    gpu::Layout input_layout = gpu::Layout::kUndefined, toned_layout = gpu::Layout::kUndefined;
    gpu::Buffer* exposure = nullptr;  // exposure.comp's state (16 bytes)
    bool exposure_cleared = false;
    gpu::BindingLayout *tone_set_layout = nullptr, *exposure_set_layout = nullptr;
    gpu::PipelineLayout *tone_layout = nullptr, *exposure_layout = nullptr;
    gpu::BindingPool* pool = nullptr;
    // input or toned for CAS; input and the exposure for both.
    gpu::BindingSet *cas_input_set = nullptr, *cas_toned_set = nullptr;
    gpu::BindingSet *tone_set = nullptr, *exposure_set = nullptr;
    gpu::Pipeline* cas_pipeline = nullptr;            // into the view's samples
    gpu::Pipeline* tone_into_view = nullptr;          // into the view's samples
    gpu::Pipeline* tone_into_toned = nullptr;         // into `toned`
    gpu::Pipeline* exposure_pipeline = nullptr;
    std::chrono::steady_clock::time_point last_exposure{};
    // --hdr: the scene tone mapped for the display (`scene`) and the SDR
    // result kept (`sdr`, the view's stored values, `sdr_scale` to the
    // game's), with hdr_gain.frag's set over them.
    bool hdr_tried = false, hdr_ready = false;
    gpu::Format sdr_format = gpu::Format::kUndefined;  // the view's
    Image scene, sdr;
    gpu::Layout scene_layout = gpu::Layout::kUndefined, sdr_layout = gpu::Layout::kUndefined;
    gpu::PipelineLayout* hdr_tone_layout = nullptr;
    gpu::Pipeline* hdr_tone = nullptr;
    gpu::BindingPool* hdr_pool = nullptr;
    gpu::BindingSet* gain_set = nullptr;
    float sdr_scale = 1.0f;
  };
  FinalPasses final_passes;  // the race's main view
  // The menus' 3D views' passes, one per target (targets are never freed).
  std::map<const Target*, FinalPasses> tiled_final;
  bool CreateFinalPasses(FinalPasses& f, const Target& main, gpu::Extent2D extent);
  void FreeFinalPasses(FinalPasses& f);
  // --hdr (the swapchain scRGB): at the end of the frame a gain over the
  // frame where it still shows this frame's 3D view (hdr_gain.frag, before
  // the Xbox gamma, from the view's FinalPasses), and the frame to scRGB at
  // the paper white times the gain (hdr_encode.frag, into `out`, what's
  // shown). Where no view is shown (menus, movies) everything at paper white.
  struct Hdr {
    bool on = false;
    float display_peak = 0.0f;  // the presenter's, 0 unknown
    bool shared_tried = false, shared_ready = false, out_tried = false, out_ready = false;
    Image gain, out;
    gpu::Layout gain_layout = gpu::Layout::kUndefined, out_layout = gpu::Layout::kUndefined;
    gpu::BindingLayout *gain_set_layout = nullptr, *encode_set_layout = nullptr;
    gpu::PipelineLayout *gain_layout_ = nullptr, *encode_layout = nullptr;
    gpu::Pipeline *gain_pipeline = nullptr, *encode = nullptr;
    gpu::BindingPool* out_pool = nullptr;
    gpu::BindingSet* encode_set = nullptr;
    gpu::Sampler* linear = nullptr;
    gpu::Shader* tone_pixel = nullptr;
    const FinalPasses* scene = nullptr;  // this frame's view, at scene_frame
    uint64_t scene_frame = ~0ull;        // frame_serial
  } hdr;
  // --display_angle: the frame for the window's turned displays
  // (display_angle.frag), into `out` at the window's size.
  struct DisplayAngle {
    bool tried = false, ready = false;
    Image out;
    gpu::Layout out_layout = gpu::Layout::kUndefined;
    gpu::Extent2D extent{};
    gpu::Format format = gpu::Format::kUndefined;
    gpu::BindingLayout* set_layout = nullptr;
    gpu::PipelineLayout* layout = nullptr;
    gpu::Pipeline* pipeline = nullptr;
    gpu::BindingPool* pool = nullptr;
    gpu::BindingSet* set = nullptr;  // the frame it reads
    gpu::Sampler* linear = nullptr;
    uint64_t frame = ~0ull;  // frame_serial it was drawn in
  } display_angle;
  bool CreateDisplayAngle(gpu::Extent2D window, gpu::Format format, Image& source);
  bool CreateHdrShared();
  bool CreateHdrScene(FinalPasses& f, gpu::Extent2D extent);
  bool CreateHdrOutput();
  void ApplyHdrScene(gpu::CommandList* commands, FinalPasses& f, Target& main,
                     gpu::Extent2D extent, float input_scale);
  void ApplyHdrOutput(gpu::CommandList* commands, gpu::Extent2D extent, bool before_gamma);
  // `input_scale`: the view's stored values to the game's (the menus' views'
  // resolve bias; 1 in races).
  void ApplyFinalPasses(gpu::CommandList* commands, FinalPasses& f, Target& main,
                        gpu::Extent2D extent, float input_scale);
  // Both passes' input and output (shaders/aa_in.frag, aa_out.frag): the main
  // view's samples tonemapped into 0..1 and averaged, and the result drawn
  // back with the tonemap undone.
  struct AaShared {
    bool tried = false, ready = false;
    gpu::BindingPool* pool = nullptr;
    gpu::BindingSet* main_set = nullptr;  // the main view, multisampled
    gpu::Shader *in_pixel = nullptr, *out_pixel = nullptr;
    gpu::Pipeline* in_pipeline = nullptr;   // into one sample
    gpu::Pipeline* out_pipeline = nullptr;  // into the main view's samples
  };
  // One view's anti-aliasing (sizes and sample counts differ). The race's
  // main view (pitch 1040, 2x MSAA, HDR at 8x) at its cmaa2_at-th color
  // resolve; the garage and menu car views (pitch 1280, 4x MSAA, tiled,
  // unscaled) before the first tile is resolved.
  struct AaView {
    const char* name = "";
    Cmaa2 cmaa;
    Fxaa fxaa;
    AaShared shared;
  };
  AaView race_aa{"main view"};
  // The tiled views', by target (targets are never freed).
  std::map<const Target*, AaView> tiled_aa;
  bool CreateAaShared(AaView& v, const Target& main);
  // The first pass's tonemapped input this time (for --aa_debug), or null.
  Image* aa_before = nullptr;
  // CMAA2, then FXAA, on `main`'s top-left `extent`, tonemapped into 0..1
  // after scaling by `exposure`.
  void ApplyAntiAliasing(gpu::CommandList* commands, AaView& v, Target& main, gpu::Extent2D extent,
                         float exposure);
  // --blur_frame_blend (shaders/frame_blend.frag), after the anti-aliasing: the
  // main view's frames from the last shutter (a time, so frame-rate
  // independent) are averaged from a ring and drawn back, away from the center.
  struct FrameBlend {
    static constexpr uint32_t kSamples = 16;  // ring layers: the most frames in a shutter
    float shutter = 1.0f / 30.0f;  // seconds
    float strength = 0.0f;  // the full blur's share (0-1): 0 off
    float inner = 0.3f, outer = 0.9f;
    bool tried = false, ready = false;
    gpu::Extent2D extent{};
    Image ring;  // a 2D array, a layer a rendered frame
    gpu::Layout ring_layout = gpu::Layout::kUndefined;
    gpu::BindingPool* pool = nullptr;
    gpu::BindingSet* set = nullptr;
    gpu::Shader* pixel = nullptr;
    gpu::Pipeline* pipeline = nullptr;
    uint32_t next = 0, count = 0;  // the next layer written; layers filled
    double stamp[kSamples] = {};    // when each layer was rendered (seconds)
    uint64_t last_frame = 0;        // frame_serial when it last ran
  } frame_blend;
  uint64_t frame_serial = 0;  // BeginFrame counts frames
  // The 3D views XeGTAO works on: the race's main view (pitch 1040, 2x MSAA),
  // the menus' 3D view (garage, shops, parking area: pitch 1280, 4x MSAA,
  // tiled), and the rear-view mirror.
  enum ViewKind : uint32_t { kRaceView, kMenuView, kMirrorView, kViewKinds };
  static constexpr const char* kViewNames[kViewKinds] = {"race view", "menu view",
                                                         "mirror view"};
  // The rear-view mirror in races (--ao_mirror): pitch 520, 4x MSAA,
  // 8_8_8_8, resolved at 512x128.
  static constexpr uint32_t kMirrorPitch = 520;
  static constexpr gpu::Extent2D kMirrorExtent{512, 128};
  // The game's other small buffers, by their EDRAM pitch (as frame dumps
  // show them): the light-space maps (1024x1024, one sample: the shadow
  // map's depth, a second depth map and a 1024x1024 color map); the
  // projected texture (512x512 8_8_8_8, sharing its depth with the motion
  // blur's 512x288 velocity); the paint reflection map (256x256, 4x MSAA).
  static constexpr uint32_t kLightMapPitch = 1040, kProjectedPitch = 560,
                            kReflectionPitch = 280;
  // --shadow_quality, --reflection_quality, --projected_texture_quality,
  // --mirror_quality, read at Init: a buffer's scale over its own size (1x,
  // 2x, 4x), or 0 for the resolution's (auto).
  struct BufferQualities {
    float light_maps = 0.0f, projected = 0.0f, reflection = 0.0f, mirror = 0.0f;
  } buffer_quality;
  float BufferQuality(const Surface& surface) const {
    if (surface.pitch == kLightMapPitch && surface.msaa == 0) {
      return buffer_quality.light_maps;
    }
    if (surface.pitch == kProjectedPitch && surface.msaa == 0) {
      return buffer_quality.projected;
    }
    if (surface.pitch == kReflectionPitch && surface.msaa == 2) {
      return buffer_quality.reflection;
    }
    if (surface.pitch == kMirrorPitch && surface.msaa == 2) {
      return buffer_quality.mirror;
    }
    return 0.0f;
  }
  // View, projection and view-projection (row-vector matrices), or null
  // where the view has none this frame.
  struct ViewCamera {
    const float* view = nullptr;
    const float* projection = nullptr;
    const float* view_projection = nullptr;
  };
  ViewCamera CameraOf(ViewKind view);
  // The list's camera, taken once a frame (Renderer_ReplayingCamera).
  ListCamera frame_camera;
  uint64_t frame_camera_serial = ~0ull;
  const ListCamera& FrameCamera();
  // --reset_effects_on_camera_cut: on a cut, the camera motion, XeGTAO's
  // history, the frame blend ring and the eye adaptation start again.
  uint64_t last_cut_serial = 0;
  bool has_cut_serial = false;
  bool camera_cut = false;
  bool CameraCutFrame() {
    FrameCamera();
    return camera_cut;
  }
  // Which view `color` is drawn as (kViewKinds: neither).
  ViewKind ViewOf(const Target& color);
  // XeGTAO's depth and motion (shaders/depth_motion.frag), once a frame per
  // 3D view where XeGTAO runs: depth, view distance and motion vectors from
  // this and last frame's camera, or a moving object's (ObjectMotion; none
  // across a cut), kept past the frame.
  struct DepthMotion {
    bool tried = false, ready = false;
    gpu::Extent2D extent{};
    Image depth, velocity;  // R32G32F (depth, view distance); R16G16F (UV per frame)
    Image upscale_depth;    // R32F (depth), for the upscaler
    gpu::Layout depth_layout = gpu::Layout::kUndefined;
    gpu::Layout velocity_layout = gpu::Layout::kUndefined;
    gpu::Layout upscale_depth_layout = gpu::Layout::kUndefined;
    // The object motion's IDs (R32G32_UINT: draw number, depth) and their
    // depth target, made on first use.
    Image ids, ids_depth;
    gpu::Layout ids_layout = gpu::Layout::kUndefined;
    gpu::Layout ids_depth_layout = gpu::Layout::kUndefined;
    bool ids_tried = false, ids_ready = false;
    uint64_t ids_frame = 0;  // frame_serial when last drawn
    gpu::BindingLayout* build_set_layout = nullptr;
    gpu::PipelineLayout* build_layout = nullptr;
    gpu::Shader *build_pixel = nullptr, *build_pixel_ms = nullptr;
    gpu::Pipeline *build_pipeline = nullptr, *build_pipeline_ms = nullptr;
    uint64_t built_frame = 0;  // frame_serial when last built
    // Last built frame's view-projection.
    float previous[16] = {};
    bool has_previous = false;
    // Last built frame's view and projection, for XeGTAO.
    float view[16] = {};
    float projection[16] = {};
    bool logged_no_camera = false, logged_no_depth = false, logged_extent = false;
    bool logged_singular = false, logged_no_set = false;
  };
  // The race view's color resolve XeGTAO runs at: the second, after the cars
  // (the first follows only the opaque scenery).
  static constexpr uint32_t kXeGtaoRaceResolve = 2;
  DepthMotion depth_motions[kViewKinds];
  bool CreateDepthMotionResources(DepthMotion& d, gpu::Extent2D extent);
  void BuildDepthMotion(gpu::CommandList* commands, uint8_t* base, uint32_t device, ViewKind view);
  // Object motion: each opaque draw of the race or menu view whose vertex
  // shader takes matWVPVS (c0-c3, as every model shader does) is matched to
  // last drawn frame's same draw: its mesh (vertex shader, vertex fetches,
  // indices) and, among draws of one mesh (wheels, the same car twice), the
  // nearest matrix. Its reprojection (this frame's matrix inverted, then
  // last frame's) goes in a buffer, and the draw is drawn again after the
  // scene into the view's ID target (shaders/object_ids.frag: its number and
  // depth). depth_motion.frag moves the pixel's point with its draw's
  // reprojection where that surface is the one seen. Static scenery's is
  // the camera's; a draw without a match keeps the camera's motion.
  struct ObjectDraw {
    uint32_t number;  // its reprojection's index this frame
    gpu::Shader* vertex;
    gpu::PipelineLayout* layout;
    gpu::BindingSet* sets[4];
    uint32_t offsets[5];
    gpu::Viewport viewport;
    gpu::Rect2D scissor;
    uint64_t index_offset;
    gpu::IndexType index_type;
    uint32_t index_count;
    PipelineKey key;
    float bias_constant, bias_slope;
  };
  struct ObjectMatrix {
    float matrix[16];
    bool matched = false;
  };
  // Reprojections a frame (64 bytes each).
  static constexpr uint32_t kMaxObjectDraws = 16384;
  struct ObjectMotion {
    gpu::Shader* pixel = nullptr;
    std::unordered_map<PipelineKey, gpu::Pipeline*, PipelineKeyHash> pipelines;
    std::vector<ObjectDraw> draws[kViewKinds];  // this frame's
    uint32_t numbers = 0;                       // reprojections written this frame
    // Per frame in flight: the reprojections (upload memory), and a pool for
    // depth_motion.frag's sets.
    std::vector<gpu::Buffer*> buffers;
    std::vector<gpu::BindingPool*> pools;
    bool made = false, failed = false;
    Image none;  // 1x1 R32G32_UINT for views without IDs
    gpu::Layout none_layout = gpu::Layout::kUndefined;
    // Each draw's matrix by view and mesh, this frame's and last frame's.
    std::unordered_map<uint64_t, std::vector<ObjectMatrix>> current, previous;
    uint64_t current_frame = 0;  // frame_serial of `current`
    // Counts since the last summary line (LogObjectMotion).
    struct Counts {
      uint64_t frames = 0, draws = 0, matched = 0, unmatched = 0, cut = 0, fresh = 0;
      uint64_t drawn = 0, not_drawn = 0, no_pipeline = 0, full = 0;
    } counts;
    uint32_t summaries = 0;
    bool logged_pipeline = false;
  } object_motion;
  bool MakeObjectMotion();
  void LogObjectMotion();
  void RecordObjectMotion(ViewKind view, const TranslatedShader& vertex, const uint32_t* fetch,
                          uint64_t index_address, bool index_32bit, uint32_t index_count,
                          const PipelineKey& key, gpu::BindingSet* const sets[4],
                          const uint32_t offsets[5], const gpu::Viewport& viewport,
                          const gpu::Rect2D& scissor, float bias_constant, float bias_slope);
  // Draws `view`'s object IDs at its depth and motion's extent; false if none.
  bool DrawObjectMotion(gpu::CommandList* commands, ViewKind view);
  // --ao (shaders/xegtao/, compiled by shaders/compile_xegtao.py), on each 3D
  // view after BuildDepthMotion and every 3D draw, before the anti-aliasing
  // and post-processing: applied as color * ao + light * (1 - ao). See
  // docs/renderer.md.
  struct XeGtao {
    bool enabled = false;
    int32_t quality = 2;  // 0 low, 1 medium, 2 high, 3 ultra
    int32_t denoise = 2;  // passes: 0 none (one pass still writes the final term), 3 soft
    float radius = 0.75f;  // view space, the game's units (meters)
    float strength = 1.0f;
    int32_t debug = 0;    // 0 off; shaders/xegtao/xegtao_debug.frag's modes
    float temporal = 0.05f;  // each frame's share of the history (1: none)
    // light: draws that only add light go to the light target so the AO
    // doesn't darken them. plane_bias (meters): samples this close over the
    // center's tangent plane don't occlude (compile_xegtao.py's patch), fading
    // in up to twice that. 0.1 clears the parking areas' road markings, 4-8 cm
    // over the ground (BUILD_CRS 1244, Yoyogi's mj_* decals).
    static constexpr bool light = true;
    static constexpr bool alpha_depth = true;
    static constexpr float plane_bias = 0.1f;
    // Relative view distance change between frames still taken as the same point.
    static constexpr float kHistoryDepthTolerance = 0.15f;
    bool tried = false, ready = false;
    gpu::Extent2D extent{};
    static constexpr uint32_t kDepthMips = XE_GTAO_DEPTH_MIP_LEVELS;
    // depth R32F (kDepthMips MIPs), normals R32UI (11_11_10), edges R32F,
    // ao R32UI (ping-ponged by denoise). All kept in GENERAL.
    Image depth, normals, edges, ao[2];
    // The AO's depth (R32F; shaders/xegtao/xegtao_depth.comp), read at binding 1
    // in place of the view's depth: with a normals target, its view distances
    // over it. Sets by the normals target's view (null: none).
    Image ao_depth;
    // R8, 1 where the AO isn't applied (mirror surfaces); read by the history pass.
    Image no_ao;
    gpu::BindingLayout* depth_set_layout = nullptr;
    gpu::PipelineLayout* depth_layout = nullptr;
    gpu::Pipeline *depth_pipeline = nullptr, *depth_pipeline_normals = nullptr,
                  *depth_pipeline_normals_ms = nullptr;
    gpu::BindingPool* depth_pool = nullptr;
    std::map<gpu::TextureView*, gpu::BindingSet*> depth_sets;
    // RGBA16F visibility, view distance, frames (xegtao_temporal.comp): read one,
    // write the other.
    Image history[2];
    uint32_t history_read = 0;
    uint64_t history_frame = 0;  // frame_serial when last written
    uint32_t noise_frame = 0;    // XeGTAO's NoiseIndex, with a history
    std::array<gpu::TextureView*, kDepthMips> depth_mip_views{};
    bool layouts_set = false;
    gpu::Sampler* sampler = nullptr;  // point, clamped, every MIP
    gpu::BindingLayout* set_layout = nullptr;
    gpu::PipelineLayout* layout = nullptr;
    gpu::BindingPool* pool = nullptr;
    // sets[i]: the denoise reads ao[i] and writes ao[1 - i]; the main pass
    // writes ao[0] in both.
    gpu::BindingSet* sets[2] = {};
    // The history pass: temporal_sets[i][j] reads ao[i] and history[j],
    // writes history[1 - j].
    gpu::BindingLayout* temporal_set_layout = nullptr;
    gpu::PipelineLayout* temporal_layout = nullptr;
    gpu::Pipeline* temporal_pipeline = nullptr;
    gpu::BindingSet* temporal_sets[2][2] = {};
    gpu::BindingSet* debug_sets[2] = {};  // history[i]
    // Prefilter, normals, main low/medium/high/ultra, denoise, last denoise.
    std::array<gpu::Pipeline*, 8> pipelines{};
    gpu::Shader *apply_pixel = nullptr, *debug_pixel = nullptr;
    gpu::BindingLayout* debug_set_layout = nullptr;
    gpu::PipelineLayout* debug_layout = nullptr;
    // Apply: by target format, samples and multisampled light target.
    std::map<std::tuple<gpu::Format, gpu::SampleCount, bool>, gpu::Pipeline*> apply_pipelines;
    std::map<std::pair<gpu::Format, gpu::SampleCount>, gpu::Pipeline*> debug_pipelines;
    uint32_t final_ao = 0;      // which ao[] the last frame ended in
    uint64_t applied_frame = 0;  // frame_serial when it last ran
    // --ao_method=cortao: CORTAO's prepass, main pass (one per quality: 4,
    // 8, 16, 32 samples) and filter, writing ao[0] then ao[1] in place of
    // XeGTAO's main pass and denoise (shaders/cortao/sbx_cortao_*.comp).
    static constexpr uint32_t kCortaoMips = 6;
    static constexpr float kCortaoRadius = 0.5f;  // its share of --ao_radius
    bool cortao_tried = false, cortao_ready = false, cortao_table_loaded = false;
    Image cortao_packed;  // R32UI, kCortaoMips MIPs: view z and a packed normal
    std::array<gpu::TextureView*, kCortaoMips> cortao_mip_views{};
    gpu::Buffer* cortao_table = nullptr;  // generated_cortao_tables.h
    gpu::Sampler* cortao_sampler = nullptr;  // point, clamped, every MIP
    gpu::BindingLayout *cortao_prepass_set_layout = nullptr, *cortao_main_set_layout = nullptr,
                       *cortao_filter_set_layout = nullptr;
    gpu::PipelineLayout *cortao_prepass_layout = nullptr, *cortao_main_layout = nullptr,
                        *cortao_filter_layout = nullptr;
    gpu::BindingPool* cortao_pool = nullptr;
    gpu::BindingSet *cortao_prepass_set = nullptr, *cortao_main_set = nullptr,
                    *cortao_filter_set = nullptr;
    gpu::Pipeline *cortao_prepass = nullptr, *cortao_filter = nullptr;
    std::array<gpu::Pipeline*, 4> cortao_main{};
    uint32_t cortao_seed = 0;
    bool logged_no_depth_motion = false;
    // Material normals merged over those from depth (xegtao_normals.comp);
    // a set by the normals target's view.
    static constexpr bool material_normals = true;
    gpu::BindingLayout* merge_set_layout = nullptr;
    gpu::PipelineLayout* merge_layout = nullptr;
    gpu::Pipeline *merge_pipeline = nullptr, *merge_pipeline_ms = nullptr;
    gpu::BindingPool* merge_pool = nullptr;
    std::map<gpu::TextureView*, gpu::BindingSet*> merge_sets;
    bool logged_normals = false;
    // xegtao_apply.frag: the history and the light target (or a black
    // texel), 4 bytes of push constants; sets by history and light target.
    gpu::BindingLayout* apply_set_layout = nullptr;
    gpu::PipelineLayout* apply_layout = nullptr;
    gpu::Shader* apply_pixel_ms = nullptr;
    gpu::BindingPool* apply_pool = nullptr;
    std::map<std::pair<uint32_t, gpu::TextureView*>, gpu::BindingSet*> apply_light_sets;
    // --ssgi (shaders/ssgi/): the view before the AO kept (`ssgi_radiance`),
    // a half-size bounce traced over the AO's depth and normals, its
    // history, then added after the AO.
    static constexpr float kSsgiRadius = 3.0f;  // meters
    // The physical amount; more only adds noise.
    static constexpr float kSsgiStrength = 1.0f;
    bool ssgi_tried = false, ssgi_ready = false, ssgi_layouts_set = false;
    Image ssgi_radiance, ssgi_bounce, ssgi_history[2];
    gpu::Layout ssgi_radiance_layout = gpu::Layout::kUndefined;
    gpu::Extent2D ssgi_half{};
    uint32_t ssgi_read = 0, ssgi_noise = 0;
    uint64_t ssgi_frame = 0;  // frame_serial when the history was last written
    gpu::Sampler* ssgi_linear = nullptr;
    gpu::BindingLayout *ssgi_trace_set_layout = nullptr, *ssgi_temporal_set_layout = nullptr,
                       *ssgi_apply_set_layout = nullptr;
    gpu::PipelineLayout *ssgi_trace_layout = nullptr, *ssgi_temporal_layout = nullptr,
                        *ssgi_apply_layout = nullptr;
    gpu::Pipeline *ssgi_trace = nullptr, *ssgi_temporal = nullptr;
    gpu::Shader* ssgi_apply_pixel = nullptr;
    std::map<std::pair<gpu::Format, gpu::SampleCount>, gpu::Pipeline*> ssgi_apply, ssgi_debug;
    gpu::BindingPool* ssgi_pool = nullptr;
    gpu::BindingSet *ssgi_trace_set = nullptr, *ssgi_temporal_sets[2] = {},
                    *ssgi_apply_sets[2] = {};
  };
  XeGtao xegtaos[kViewKinds];
  // A black 1x1 light target, for the apply without one.
  Image no_light;
  bool no_light_ready = false;
  bool CreateXeGTAOResources(ViewKind view, gpu::Extent2D extent);
  bool CreateSsgiResources(ViewKind view, const Target& main);
  // Before the AO's apply: the bounce traced and blended into its history.
  bool TraceSsgi(gpu::CommandList* commands, Target& main, ViewKind view,
                 const float ndc_to_view[4]);
  // After it: the bounce added to the view.
  void ApplySsgi(gpu::CommandList* commands, Target& main, ViewKind view);
  // A view's depth and motion, or AO, back to unmade (made again at the
  // next frame's size).
  void ReleaseDepthMotion(ViewKind view);
  void ReleaseXeGtao(ViewKind view);
  // The target the resolve takes from then: `main`, or when upscaling the
  // full-size one it was upscaled into.
  Target* ApplyUpscaler(gpu::CommandList* commands, uint8_t* base, uint32_t color_object,
                        Target& main, ViewKind view);
  // Once a frame: at the race view's resolve kXeGtaoRaceResolve, the menu
  // view's first tiled resolve.
  void XeGTAOAtResolve(gpu::CommandList* commands, uint8_t* base, uint32_t device, Target& main,
                       ViewKind view);
  void ApplyXeGTAO(gpu::CommandList* commands, Target& main, ViewKind view);
  bool CreateCortaoResources(ViewKind view);
  // CORTAO into x.ao[1] (x.final_ao), from XeGTAO's depth and normals.
  // `power`: XeGTAO's FinalValuePower, for the same contrast.
  void RunCortao(gpu::CommandList* commands, ViewKind view, const float tan_half_fov[2],
                 float power);
  bool cortao = false;  // --ao_method=cortao, taken each frame
  // The normals target's smooth normals (world space) over XeGTAO's from
  // depth (its view space), where a draw wrote one. False if it didn't run.
  struct NormalsTarget;
  bool MergeNormals(gpu::CommandList* commands, ViewKind view, NormalsTarget& normals, uint32_t w,
                    uint32_t h, float tan_half_x, float tan_half_y);
  // Over `target`'s top-left `extent`.
  void DrawXeGTAODebug(gpu::CommandList* commands, Target& target, gpu::Extent2D extent);
  // View targets (--ao): a 3D view's color target gets two attachments
  // of ours, same size and samples, cleared at its first rendering each
  // frame; the game never sees them. Attachment 1 normals (R32G32_UINT: view
  // distance and smooth normal), attachment 2 light (RGBA16F, blended like
  // the color: what additive draws added, which the AO leaves alone). See
  // docs/renderer.md.
  struct NormalsTarget {
    bool ready = false;
    Image image, light;
    gpu::Layout layout = gpu::Layout::kUndefined;
    gpu::Layout light_layout = gpu::Layout::kUndefined;
    gpu::SampleCount samples = gpu::SampleCount::k1;
    uint64_t cleared_frame = ~0ull;
  };
  std::map<const Target*, NormalsTarget> normals_targets;
  // `color`'s normals target if it has one (made on first use), else null.
  NormalsTarget* NormalsFor(const Target* color);
  // --msaa changed: drops the targets the game draws with MSAA whose sample
  // count differs, and what was made for them (RemakeMultisampledTargets).
  void RemakeMultisampledTargets();
  // Drops the targets `drop` picks once the GPU is idle, and what was made
  // for them; the next draws make them again. Their count.
  size_t DropTargets(const std::function<bool(const Target&)>& drop);
  void FreeImage(Image& image);
  void FreeBuffer(gpu::Buffer*& buffer);
  void ResetAaView(AaView& view);
  // A pixel shader as the view targets see it, from its SPIR-V: whether it
  // writes the normals (location 1) and light (location 2, XE_LIGHT constant
  // 900), and its family (SBX_FAMILY constant 901).
  enum ShaderFamily : uint32_t {
    kOtherShader,
    kModelLit,
    kModelUnlit,
    kCourse,
    kModelGlass,  // any shader the AO looks through (SBX_FAMILY 4)
    // SBX_FAMILY 5, lit.frag with SBX_GLASS_WHEN_BLENDED: glass in blended
    // draws (the garage's translucent layer over the car), solid otherwise.
    kModelLitGlassWhenBlended,
  };
  struct ShaderInfo {
    bool writes_normal = false, writes_light = false;
    ShaderFamily family = kOtherShader;
  };
  std::unordered_map<const TranslatedShader*, ShaderInfo> shader_infos;
  const ShaderInfo& InfoOf(const TranslatedShader& shader);
  bool CreateFrameBlendResources(const Target& main, gpu::Extent2D extent);
  void ApplyFrameBlend(gpu::CommandList* commands, Target& main);
  // Draws the main view's tonemapped average into `image` (left in
  // SHADER_READ_ONLY_OPTIMAL).
  void DrawAaInput(gpu::CommandList* commands, AaView& v, Target& main, Image& image,
                   gpu::Layout& layout, gpu::Extent2D extent, float exposure);
  // A full-screen draw into every sample of the main view. `layout` replaces
  // resolve_layout if given.
  void DrawIntoMainView(gpu::CommandList* commands, Target& main, gpu::Extent2D extent,
                        gpu::Pipeline* pipeline, gpu::BindingSet* set, const void* push,
                        uint32_t push_size, gpu::PipelineLayout* layout = nullptr);
  // The black 1x1 light target (no_light), cleared on `commands`.
  bool MakeNoLight(gpu::CommandList* commands);
  void ApplyFxaa(gpu::CommandList* commands, AaView& v, Target& main, gpu::Extent2D extent,
                 float exposure);
  struct Resolved {
    gpu::Texture* image;
    gpu::Extent2D extent;
    uint32_t address, format, flags;
    gpu::Format host_format;
    uint32_t fetch[6];  // the destination's fetch constant, addresses physical
  };
  std::vector<Resolved> frame_resolves;
  uint64_t frames = 0;
  size_t last_frame_resolves = 0;

  // A dump being read back: the images' data, one after another.
  struct Dumped {
    std::string name;
    gpu::Format format;
    gpu::Extent2D extent;
    uint64_t offset;
    std::vector<uint8_t> cpu;  // if not empty, the data (not in the buffer)
  };
  std::vector<Dumped> dumped;
  gpu::Buffer* dump_buffer = nullptr;
  void RecordDump(gpu::CommandList* commands, gpu::Extent2D shown_extent, const std::string& prefix,
                  bool with_resolves);
  void DumpGuestResolves();
  bool logged_extra_targets = false;

  // Resolves: our own shaders sampling the source target; pipelines by
  // destination format and multisampling.
  gpu::BindingLayout* resolve_set_layout = nullptr;
  gpu::PipelineLayout* resolve_layout = nullptr;
  gpu::Shader *resolve_vertex = nullptr, *resolve_pixel = nullptr, *resolve_pixel_ms = nullptr;
  gpu::Sampler* resolve_sampler = nullptr;
  std::map<std::pair<gpu::Format, bool>, gpu::Pipeline*> resolve_pipelines;
  std::vector<gpu::BindingPool*> resolve_pools;  // per frame in flight
  std::unordered_set<uint64_t> logged_resolves;  // source and destination pairs

  // Movie frames: own pixel shader, the resolve's vertex shader. Per frame in
  // flight, the three planes and their upload buffer, made at the first frame.
  struct MovieUpload {
    Image planes[3];
    gpu::Layout layouts[3] = {gpu::Layout::kUndefined, gpu::Layout::kUndefined,
                              gpu::Layout::kUndefined};
    gpu::Buffer* staging = nullptr;
    uint8_t* mapped = nullptr;
    gpu::BindingSet* set = nullptr;
  };
  std::vector<MovieUpload> movie_uploads;
  gpu::Extent2D movie_extent{};
  bool movie_failed = false;
  gpu::BindingLayout* movie_set_layout = nullptr;
  gpu::PipelineLayout* movie_layout = nullptr;
  gpu::BindingPool* movie_pool = nullptr;
  gpu::Shader* movie_pixel = nullptr;
  gpu::Sampler* movie_sampler = nullptr;
  std::map<std::pair<gpu::Format, gpu::SampleCount>, gpu::Pipeline*> movie_pipelines;

  struct ConstantBlock {
    gpu::Buffer* buffer = nullptr;
    uint8_t* mapped = nullptr;
    gpu::BindingPool* pool = nullptr;
    gpu::BindingSet* set = nullptr;
  };
  struct Ring {
    std::vector<ConstantBlock> blocks;
    size_t block = 0;  // the one in use this frame
    std::vector<gpu::BindingPool*> texture_pools;  // reset with the frame
    size_t texture_pool = 0;  // the one in use this frame
  };
  std::vector<Ring> rings;
  uint32_t frame = 0;
  uint64_t ring_offset = 0;  // in the block in use

  gpu::BindingPool* pool = nullptr;
  gpu::BindingLayout* shared_memory_layout = nullptr;
  gpu::BindingLayout* constants_layout = nullptr;

  // White 1x1 placeholders of each declared type for textures not had yet.
  TextureCache textures;
  Image dummy_2d_array, dummy_3d, dummy_cube;
  // Transparent black ones for a texture of another dimension than the
  // shader declares (the plugin binds a null descriptor, which reads zero).
  Image zero_2d_array, zero_3d, zero_cube;
  gpu::Sampler* sampler = nullptr;
  std::unordered_map<std::string, gpu::BindingLayout*> texture_layouts;  // by bindings
  // Shaders are never freed, and have one stage.
  std::unordered_map<const TranslatedShader*, gpu::BindingLayout*> shader_texture_layouts;
  FrameSetCache texture_sets;
  // GetTextureSet's buffers, kept to avoid allocating every draw.
  struct SetBinding {
    gpu::Sampler* sampler;
    gpu::TextureView* view;
    gpu::Layout layout;
  };
  std::vector<SetBinding> set_infos;
  std::vector<uint64_t> set_key;
  std::vector<gpu::BindingWrite> set_writes;
  std::unordered_map<std::pair<gpu::BindingLayout*, gpu::BindingLayout*>, gpu::PipelineLayout*,
                     HandlePairHash>
      pipeline_layouts;
  std::unordered_map<PipelineKey, gpu::Pipeline*, PipelineKeyHash> pipelines;

  std::unique_ptr<ShaderCache> shaders;
  // The driver's pipeline cache (disk_cache.h): loaded at start, saved at
  // most every 10 s after new pipelines.
  bool pipeline_cache_open = false;
  std::filesystem::path pipeline_cache_file;
  size_t pipeline_cache_saved_pipelines = 0;
  std::chrono::steady_clock::time_point pipeline_cache_saved;
  void OpenPipelineCache();
  void MaybeSavePipelineCache();
  // Now, from any thread (the game closing).
  void SavePipelineCache();
  std::mutex pipeline_cache_save_mutex;
  // Pipelines earlier sessions drew with (pipeline_list.h), made at start on
  // a worker thread (warm_*) and handed to the render thread as they're done.
  PipelineList pipeline_list;
  void StartPipelineWarmUp();
  void TakeWarmPipelines();
  std::mutex warm_mutex;
  std::vector<std::pair<PipelineKey, gpu::Pipeline*>> warm_ready;  // under warm_mutex
  std::atomic<bool> warm_stop{false};
  std::atomic<bool> warm_done{true};
  uint32_t warm_queued = 0, warm_taken = 0, warm_duplicates = 0;
  std::chrono::steady_clock::time_point warm_start;
  rex::graphics::RegisterFile regs;
  Stats stats;
  // The last draw's recorded state, to count repeats (stats.state_repeated).
  // Forgotten at frame start and after anything else that sets state.
  struct RecordedState {
    bool valid = false;
    gpu::Viewport viewport;
    gpu::Rect2D scissor;
    float bias[2];
    float blend_constants[4];
    gpu::Pipeline* pipeline;
    gpu::PipelineLayout* layout;
    gpu::BindingSet* sets[4];
    uint32_t offsets[5];  // the constants' dynamic offsets
    bool indexed;  // index buffer below bound
    gpu::Buffer* index_buffer;
    uint64_t index_offset;
    gpu::IndexType index_type;
  } recorded;
  // Each constant block's (system, vertex floats, pixel floats, bool/loop,
  // fetch) last bytes and where they went, so a draw with the same bytes
  // points at them (reuse_constants). Forgotten when the frame or block changes.
  struct LastConstants {
    bool valid[5] = {};
    uint32_t offsets[5];
    uint32_t sizes[5];  // bytes written
    alignas(16) uint8_t bytes[5][kFloatConstantsRange];
  } last_constants;
  bool reuse_constants = true;
  bool log_constant_changes = false;
  bool log_register_reads = false;
  // Counted with log_register_reads.
  void ReadState(uint8_t* base, uint32_t device) {
    if (log_register_reads) {
      ReadRegisters(base, device, regs, stats.register_reads);
    } else {
      ReadRegisters(base, device, regs);
    }
  }
  // Points offset at the block's bytes in the constant block in use: the
  // last copy if the same (reuse_constants), else a new one of range bytes.
  // With copied, the bytes are already in last_constants.bytes[block].
  bool PlaceConstants(uint32_t block, const void* bytes, uint32_t size, uint32_t range,
                      uint32_t& offset, bool copied = false, bool same = false);

  gpu::Shader* MakeShader(uint32_t stage, const uint32_t* code, size_t size_bytes) {
    return gpu_device->CreateShader(stage, code, size_bytes / 4);
  }
  gpu::BindingLayout* MakeBindingLayout(std::initializer_list<gpu::BindingDesc> bindings) {
    return gpu_device->CreateBindingLayout({bindings.begin(), bindings.size()});
  }
  gpu::PipelineLayout* MakePipelineLayout(std::initializer_list<gpu::BindingLayout*> sets,
                                          const gpu::PushConstantRange& push = {}) {
    return gpu_device->CreatePipelineLayout({sets.begin(), sets.size()}, push);
  }
  gpu::BindingPool* MakePool(uint32_t max_sets,
                             std::initializer_list<gpu::BindingPoolDesc::Size> sizes) {
    gpu::BindingPoolDesc desc;
    desc.max_sets = max_sets;
    desc.sizes.assign(sizes.begin(), sizes.end());
    return gpu_device->CreateBindingPool(desc);
  }
  gpu::Pipeline* MakeCompute(gpu::Shader* shader, gpu::PipelineLayout* layout,
                             std::span<const gpu::Specialization> constants = {}) {
    gpu::ComputePipelineDesc desc;
    desc.layout = layout;
    desc.compute = {shader, constants};
    return gpu_device->CreateComputePipeline(desc);
  }
  // Counted in gpu_memory as kOther.
  gpu::Buffer* MakeBuffer(uint64_t size, uint32_t usage) {
    gpu::Buffer* buffer = gpu_device->CreateBuffer({size, usage, gpu::Memory::kDevice});
    if (buffer) {
      gpu_memory::Allocated(gpu_memory::Kind::kOther, buffer->allocated());
    }
    return buffer;
  }
  static gpu::BindingWrite TextureWrite(gpu::BindingSet* set, uint32_t binding,
                                        gpu::TextureView* view,
                                        gpu::BindingType type = gpu::BindingType::kSampledTexture,
                                        gpu::Sampler* sampler = nullptr,
                                        gpu::Layout layout = gpu::Layout::kShaderRead) {
    gpu::BindingWrite w;
    w.set = set;
    w.binding = binding;
    w.type = type;
    w.view = view;
    w.sampler = sampler;
    w.layout = layout;
    return w;
  }
  static gpu::BindingWrite CombinedWrite(gpu::BindingSet* set, uint32_t binding,
                                         gpu::TextureView* view, gpu::Sampler* sampler,
                                         gpu::Layout layout = gpu::Layout::kShaderRead) {
    return TextureWrite(set, binding, view, gpu::BindingType::kCombinedTextureSampler, sampler,
                        layout);
  }
  static gpu::BindingWrite BufferWrite(gpu::BindingSet* set, uint32_t binding, gpu::Buffer* buffer,
                                       gpu::BindingType type = gpu::BindingType::kStorageBuffer) {
    gpu::BindingWrite w;
    w.set = set;
    w.binding = binding;
    w.type = type;
    w.buffer = buffer;
    return w;
  }
  void Write(std::initializer_list<gpu::BindingWrite> writes) {
    gpu_device->WriteBindings({writes.begin(), writes.size()});
  }

  bool CreateImage(Image& out, gpu::TextureType type, gpu::ViewType view_type, gpu::Format format,
                   gpu::Extent3D extent, uint32_t layers, uint32_t usage, uint32_t aspect,
                   bool cube_compatible = false, gpu::SampleCount samples = gpu::SampleCount::k1,
                   uint32_t mip_levels = 1);
  // The bound surface's target, made (and cleared) on first use; null if
  // its format isn't drawn.
  Target* GetTarget(gpu::CommandList* commands, uint8_t* base, uint32_t object, bool depth);
  // aspects: all if 0.
  void ClearTarget(gpu::CommandList* commands, Target& target, const ClearValue& value,
                   uint32_t aspects = 0);
  // rect: left, top, right, bottom (null: whole destination); point: x, y
  // (null: 0, 0).
  bool ResolveInto(gpu::CommandList* commands, uint8_t* base, Target& source, uint32_t destination,
                   const int32_t* rect, const int32_t* point, uint32_t flags);
  // The same into the texture of a fetch constant (physical addresses).
  bool ResolveFetch(gpu::CommandList* commands, uint8_t* base, Target& source,
                    const uint32_t fetch[6], const int32_t* rect, const int32_t* point,
                    uint32_t flags);
  // Resolve (sub_822AC858): flags as the XDK's D3DRESOLVE, from the bound
  // surfaces; then, if apply_clears, its clears (0x100 color, 0x200 depth
  // and stencil).
  void Resolve(gpu::CommandList* commands, uint8_t* base, uint32_t device, uint32_t flags,
               const int32_t* rect, uint32_t destination, const int32_t* point, bool level_or_slice,
               const float* clear_color, float clear_z, uint32_t clear_stencil, bool apply_clears);
  // Predicated tiling (commands 32 and 33): the surfaces are drawn whole, not tile by tile,
  // so targets made while tiling are as large as the tiles together.
  bool tiling = false;
  gpu::Extent2D tiling_extent{};
  bool CreateResolveResources();
  gpu::Pipeline* GetResolvePipeline(gpu::Format format, bool multisample);
  // The resolve's viewport-covering triangle with `pixel`, into one color
  // attachment or `count` of `formats`; `blending` for each (null: none).
  gpu::Pipeline* MakeFullscreenPipeline(gpu::Shader* pixel, gpu::PipelineLayout* layout,
                                        gpu::Format format, gpu::SampleCount samples,
                                        uint32_t count = 1, const gpu::Format* formats = nullptr,
                                        const gpu::BlendState* blending = nullptr);
  bool CreateMovieResources(gpu::Extent2D extent);
  gpu::Pipeline* GetMoviePipeline(gpu::Format format, gpu::SampleCount samples);
  void EndRendering(gpu::CommandList* commands);
  bool CreateGuestMemoryMirror();
  bool CreateGuestMemoryMirror(GuestMirror& mirror);
  // `newest`: Buffers_NewestWrite's answer for exactly this range if the
  // caller has just asked it (kNewestUnknown otherwise), to not ask twice.
  static constexpr uint64_t kNewestUnknown = ~uint64_t(0);
  void Mirror(uint8_t* base, uint32_t address, uint32_t size, bool index,
              uint64_t newest = kNewestUnknown);
  void CheckClobbers(uint8_t* base, uint32_t address, uint32_t size, bool index);
  bool CreateRings();
  bool CreateConstantBlock(Ring& ring);
  bool CreateTexturePool(Ring& ring);
  // Moves to the next block (made if needed) when the one in use is full.
  bool ReserveDrawConstants();
  ConstantBlock& constant_block() { return rings[frame].blocks[rings[frame].block]; }
  bool CreateDescriptors();
  bool CreateDummyTextures();
  gpu::BindingLayout* GetTextureLayout(const TranslatedShader* shader, uint32_t stage);
  // stage: 0 vertex, 1 pixel. The stage's last set if nothing it was built
  // from changed (reuse_texture_sets), else BuildTextureSet's.
  gpu::BindingSet* GetTextureSet(uint8_t* base, const TranslatedShader* shader,
                                 gpu::BindingLayout* layout, uint32_t stage);
  gpu::BindingSet* BuildTextureSet(uint8_t* base, const TranslatedShader* shader,
                                   gpu::BindingLayout* layout);
  // Each stage's last texture set and what it was built from. Null: none to
  // reuse (forgotten each frame; not kept when built from an answer the
  // texture cache didn't keep, e.g. a placeholder).
  struct LastTextureSet {
    const TranslatedShader* shader = nullptr;
    gpu::BindingLayout* layout = nullptr;
    uint64_t generation = 0, sampler_generation = 0;
    uint32_t fetch_mask = 0;
    uint32_t fetch[32 * 6];
    gpu::BindingSet* set = nullptr;
  } last_texture_sets[2];
  bool reuse_texture_sets = true;
  // ShaderLookupTable, the last draw's lookup checked first.
  bool cache_shader_lookups = true;
  ShaderLookupTable shader_lookups;
  ShaderLookupTable::Key last_shader_key = {};
  ShaderLookup last_shader_lookup;
  bool last_shader_valid = false;
  gpu::PipelineLayout* GetPipelineLayout(gpu::BindingLayout* vertex, gpu::BindingLayout* pixel);
  gpu::Shader* GetModule(TranslatedShader* shader);
  // made: set when the pipeline was made by this call (else it was held).
  gpu::Pipeline* GetPipeline(const PipelineKey& key, bool* made = nullptr);
  bool Reserve(uint64_t size, uint32_t& offset, uint8_t*& data);
  void BeginRendering(gpu::CommandList* commands, Target* color, Target* depth);
  void Draw(gpu::CommandList* commands, uint8_t* base, uint32_t device, const DrawCall& call);
};

bool Passes::State::CreateImage(Image& out, gpu::TextureType type, gpu::ViewType view_type,
                                gpu::Format format, gpu::Extent3D extent, uint32_t layers,
                                uint32_t usage, uint32_t aspect, bool cube_compatible,
                                gpu::SampleCount samples, uint32_t mip_levels) {
  gpu::TextureDesc info;
  info.cube_compatible = cube_compatible;
  info.type = type;
  info.format = format;
  info.extent = extent;
  info.mips = mip_levels;
  info.layers = layers;
  info.samples = samples;
  info.usage = usage;
  out.image = gpu_device->CreateTexture(info);
  if (!out.image) {
    return false;
  }
  gpu_memory::Allocated(gpu_memory::Kind::kImage, out.image->allocated());
  gpu::TextureViewDesc view;
  view.type = view_type;
  view.format = format;
  view.aspect = aspect;
  view.mips = mip_levels;
  view.layers = layers;
  out.view = gpu_device->CreateView(out.image, view);
  return out.view != nullptr;
}

bool Passes::State::CreateGuestMemoryMirror() {
  mirrors.resize(frames_in_flight);
  for (GuestMirror& mirror : mirrors) {
    if (!CreateGuestMemoryMirror(mirror)) {
      return false;
    }
  }
  SBX_LOG_INFO_IF(native_renderer_log_details,
                  "renderer: {} guest memory mirrors of {} MB", mirrors.size(),
                  kPhysicalMemorySize >> 20);
  return true;
}

bool Passes::State::CreateGuestMemoryMirror(GuestMirror& mirror) {
  mirror.buffer = gpu_device->CreateBuffer({kMirrorSize, gpu::kBufferStorage | gpu::kBufferIndex,
                                            gpu::Memory::kUpload, "guest memory mirror"});
  if (!mirror.buffer) {
    SBX_LOG_ERROR("renderer: no host-visible memory for the guest memory mirror");
    return false;
  }
  gpu_memory::Allocated(gpu_memory::Kind::kMirror, mirror.buffer->allocated());
  mirror.mapped = mirror.buffer->mapped();
  uint32_t* rectangles = reinterpret_cast<uint32_t*>(mirror.mapped + kRectangleIndices);
  for (uint32_t i = 0; i < kBuiltinPrimitives; i++) {
    if (i) {
      *rectangles++ = UINT32_MAX;
    }
    for (uint32_t j = 0; j < 4; j++) {
      *rectangles++ = i << 2 | j;
    }
  }
  uint32_t* quads = reinterpret_cast<uint32_t*>(mirror.mapped + kQuadIndices);
  for (uint32_t i = 0; i < kBuiltinPrimitives; i++) {
    for (uint32_t j : {0u, 1u, 2u, 0u, 2u, 3u}) {
      *quads++ = 4 * i + j;
    }
  }
  return true;
}

void Passes::State::Mirror(uint8_t* base, uint32_t address, uint32_t size, bool index,
                           uint64_t newest) {
  if (!size || address >= kPhysicalMemorySize) {
    return;
  }
  if (size > kPhysicalMemorySize - address) {
    size = kPhysicalMemorySize - address;
    newest = kNewestUnknown;  // asked of a larger range
  }
  uint64_t key = (uint64_t(address) << 32) | size;
  if (check_mirror) {
    uint64_t hash = base::Hash64(PhysicalHostAddress(base, address), size);
    auto [it, added] = mirrored_hashes.try_emplace(key, hash);
    if (!added && it->second != hash) {
      it->second = hash;
      stats.mirror_rewritten++;
      stats.mirror_rewritten_bytes += size;
      if (!stats.mirror_rewritten_sample_size) {
        stats.mirror_rewritten_sample_address = address;
        stats.mirror_rewritten_sample_size = size;
      }
    }
  }
  if (log_index_ranges) {
    index_range_counts.mirror_calls++;
  }
  if (!mirrored.insert(key).second) {
    if (log_index_ranges) {
      index_range_counts.mirror_repeats++;
    }
    return;  // already copied this frame
  }
  if (Buffers_Logging()) {
    Buffers_OnMirror(address, size, index);
  }
  if (Buffers_LogPhysicalWrites()) {
    Buffers_OnDrawnRange(address, size, index);
  }
  if (check_late_writes) {
    // Hashed again at the end of the frame.
    copied_ranges.push_back({address, size, base::Hash64(PhysicalHostAddress(base, address), size),
                             index, current_vertex_shader});
  }
  if (check_clobbers) {
    CheckClobbers(base, address, size, index);
  }
  if (check_mirror_frames) {
    uint64_t hash = base::Hash64(PhysicalHostAddress(base, address), size);
    auto [it, added] = range_history.try_emplace(key, RangeHistory{hash, 0, index});
    if (added) {
      mirror_new_bytes += size;
    } else if (it->second.hash != hash) {
      it->second.hash = hash;
      it->second.changes++;
      mirror_changed_bytes += size;
    }
    if (!index) {
      mirror_vertex_bytes += size;
    }
  }
  if (mirror_by_tick) {
    // The mirror has memcpy's writes as of the last logic pass's list (with
    // mirror_to_both, as of this frame's start). verify_mirror counts drawn
    // ranges missing a write (comparing with guest memory is slow).
    if (!verify_mirror) {
      return;
    }
    stats.mirror_checked++;
    uint32_t end = address + size;
    auto it = std::lower_bound(
        front_missing.begin(), front_missing.end(),
        std::make_pair(address > front_missing_longest ? address - front_missing_longest : 0, 0u));
    for (; it != front_missing.end() && it->first < end; ++it) {
      if (it->second <= address) {
        continue;
      }
      bool render_only = !Renderer_ReplayingLogicList();
      by_tick.stale[render_only]++;
      by_tick.stale_bytes[render_only] += size;
      stats.mirror_stale++;
      stats.mirror_stale_bytes += size;
      if (by_tick.stale_lines) {
        by_tick.stale_lines--;
        SBX_LOG_INFO("renderer: mirror by tick: frame {}, {} list: {} range {:08X} ({} "
                     "bytes) misses a write to {:08X}-{:08X}",
                     by_tick.frames, render_only ? "a render-only pass's" : "a logic pass's",
                     index ? "index" : "vertex", address, size, it->first, it->second);
      }
      break;
    }
    return;
  }
  // Only what memcpy wrote since this mirror last got the range: vertex and
  // index data has no other writer.
  GuestMirror& mirror = mirrors[frame];
  if (!copy_all) {
    auto [it, added] = mirror.copied.try_emplace(key, 0);
    if (log_index_ranges && !added) {
      // No write taken since the copy: the answer is known without the lookup.
      index_range_counts.newest_asked++;
      Buffers_NewestWrite(address, size);
      if (Buffers_Sequence() == it->second) {
        index_range_counts.nothing_taken++;
      }
    }
    if (!added && (newest != kNewestUnknown ? newest : Buffers_NewestWrite(address, size)) <=
                      it->second) {
      stats.mirror_skipped_bytes += size;
      // Slow: the mirror is uncached memory.
      if (verify_mirror &&
          (stats.mirror_checked++,
           std::memcmp(mirror.mapped + address, PhysicalHostAddress(base, address), size))) {
        stats.mirror_stale++;
        stats.mirror_stale_bytes += size;
        if (!stats.mirror_stale_sample_size) {
          stats.mirror_stale_sample_address = address;
          stats.mirror_stale_sample_size = size;
          stats.mirror_stale_sample_index = index;
        }
      }
      return;
    }
    it->second = Buffers_Sequence();
  }
  std::memcpy(mirror.mapped + address, PhysicalHostAddress(base, address), size);
  stats.mirrored_bytes += size;
}

void Passes::State::MirrorByTickFrameStart(uint8_t* base) {
  by_tick.frames++;
  mirror_taken.clear();
  Buffers_TakeMirrorWrites(mirror_taken);
  for (auto& pending : mirror_pending) {
    pending.insert(pending.end(), mirror_taken.begin(), mirror_taken.end());
  }
  // The back mirror: no frame in flight reads it. Its last reader finished
  // (this slot's fence was waited on) as long as the front changed in an
  // earlier frame than this one.
  uint32_t back = front_mirror ^ 1;
  auto apply = [&](uint32_t m) {
    for (auto [start, end] : mirror_pending[m]) {
      end = std::min(end, kPhysicalMemorySize);
      if (start < end) {
        std::memcpy(mirrors[m].mapped + start, PhysicalHostAddress(base, start), end - start);
        by_tick.writes++;
        by_tick.bytes += end - start;
      }
    }
    mirror_pending[m].clear();
  };
  apply(back);
  // mirror_to_both: the front too. Frames in flight read it, but no write
  // was seen landing in data a frame drew around it
  // (--native_renderer_log_physical_writes).
  if (mirror_to_both) {
    apply(front_mirror);
  }
  if (Renderer_ReplayingLogicList()) {
    front_mirror = back;
    by_tick.swaps++;
  }
  front_missing.clear();
  front_missing_longest = 0;
  for (auto [start, end] : verify_mirror ? mirror_pending[front_mirror]
                                          : std::vector<std::pair<uint32_t, uint32_t>>{}) {
    end = std::min(end, kPhysicalMemorySize);
    if (start < end) {
      front_missing.emplace_back(start, end);
      front_missing_longest = std::max(front_missing_longest, end - start);
    }
  }
  std::sort(front_missing.begin(), front_missing.end());
}

std::pair<uint32_t, uint32_t> Passes::State::DrawIndexRange(uint8_t* base, uint32_t address,
                                                            uint32_t count, bool index_32bit,
                                                            uint32_t endian, bool skip_restart) {
  if (!cache_index_ranges) {
    return IndexRange(PhysicalHostAddress(base, address), count, index_32bit, endian,
                      skip_restart);
  }
  uint64_t key = IndexRangeCache::Key(address, count, index_32bit, endian, skip_restart);
  IndexRangeCache::Entry& entry = index_cache.Find(key);
  std::pair<uint32_t, uint32_t> range;
  if (entry.key && entry.frame != mirror_frames) {
    draw_index_newest = Buffers_NewestWrite(address, count * (index_32bit ? 4 : 2));
  }
  if (entry.key && (entry.frame == mirror_frames || draw_index_newest <= entry.sequence)) {
    entry.frame = mirror_frames;
    range = {entry.low, entry.high};
    return range;
  }
  // Writes not yet taken get later sequences, so the entry is scanned again
  // once they are.
  uint64_t sequence = Buffers_Sequence();
  range = IndexRange(PhysicalHostAddress(base, address), count, index_32bit, endian,
                     skip_restart);
  if (!entry.key) {
    index_cache.Added();
  }
  entry = {key, sequence, mirror_frames, range.first, range.second};
  return range;
}

void Passes::State::CountIndexRange(uint32_t address, uint32_t count, bool index_32bit,
                                    uint32_t endian, bool skip_restart, uint32_t low,
                                    uint32_t high) {
  IndexRangeCounts& c = index_range_counts;
  c.scans++;
  c.indices += count;
  // A draw's count is far below 2^28, leaving room for the format.
  uint64_t key = (uint64_t(address) << 32) | (count & 0x0FFFFFFFu) |
                 (uint64_t(index_32bit) << 28) | (uint64_t(endian & 3) << 29) |
                 (uint64_t(skip_restart) << 31);
  uint64_t newest = Buffers_NewestWrite(address, count * (index_32bit ? 4 : 2));
  auto [it, added] = index_ranges_seen.try_emplace(
      key, IndexRangeSeen{Buffers_Sequence(), low, high, mirror_frames});
  if (added) {
    c.first++;
    c.distinct++;
    return;
  }
  IndexRangeSeen& seen = it->second;
  if (seen.frame == mirror_frames) {
    c.same_frame++;
  } else {
    c.distinct++;
  }
  if (newest > seen.sequence) {
    c.written++;
  } else {
    c.unchanged++;
    c.unchanged_indices += count;
    if (seen.low != low || seen.high != high) {
      if (!c.mismatched++) {
        uint32_t sample[] = {address, count, seen.low, seen.high, low, high};
        std::copy(std::begin(sample), std::end(sample), c.mismatch_sample);
      }
    }
  }
  seen = IndexRangeSeen{Buffers_Sequence(), low, high, mirror_frames};
}

void Passes::State::CheckClobbers(uint8_t* base, uint32_t address, uint32_t size, bool index) {
  // Overlapping earlier ranges: bytes differing from guest memory now are
  // about to be replaced under their draws.
  clobber_copies++;
  uint32_t end = address + size;
  uint32_t from = address > clobber_longest ? address - clobber_longest : 0;
  const uint8_t* mirror = draw_mirror().mapped;
  const uint8_t* guest = PhysicalHostAddress(base, 0);
  for (auto it = clobber_ranges.lower_bound(from);
       it != clobber_ranges.end() && it->first < end; ++it) {
    uint32_t lo = std::max(address, it->first), hi = std::min(end, it->second.end);
    if (lo >= hi || !std::memcmp(mirror + lo, guest + lo, hi - lo)) {
      continue;
    }
    uint32_t differing = 0, first = 0;
    for (uint32_t a = lo; a < hi; a++) {
      if (mirror[a] != guest[a]) {
        first = differing++ ? first : a;
      }
    }
    clobbers++;
    clobbered_bytes += differing;
    clobbers_by_shaders[{it->second.vertex_shader, it->second.pixel_shader, current_vertex_shader,
                         current_pixel_shader}]++;
    if (clobber_sample.empty()) {
      clobber_sample = fmt::format(
          "{} {:08X}-{:08X} of vs {:016X} ps {:016X} by {} {:08X}-{:08X} of vs {:016X} ps "
          "{:016X}: {} bytes differ from {:08X}",
          it->second.index ? "index" : "vertex", it->first, it->second.end,
          it->second.vertex_shader, it->second.pixel_shader, index ? "index" : "vertex", address,
          end, current_vertex_shader, current_pixel_shader, differing, first);
    }
  }
  clobber_ranges.insert({address, {end, index, current_vertex_shader, current_pixel_shader}});
  clobber_longest = std::max(clobber_longest, size);
}

bool Passes::State::CreateRings() {
  rings.resize(frames_in_flight);
  for (Ring& ring : rings) {
    if (!CreateTexturePool(ring)) {
      return false;
    }
  }
  return true;
}

bool Passes::State::CreateTexturePool(Ring& ring) {
  gpu::BindingPoolDesc pool_info;
  pool_info.max_sets = kTextureSetsPerPool;
  pool_info.sizes = {{gpu::BindingType::kSampledTexture, kTextureDescriptorsPerPool},
                     {gpu::BindingType::kSampler, kTextureDescriptorsPerPool}};
  gpu::BindingPool* pool = gpu_device->CreateBindingPool(pool_info);
  if (!pool) {
    return false;
  }
  gpu_memory::Created(gpu_memory::Object::kDescriptorPool);
  ring.texture_pools.push_back(pool);
  return true;
}

// Called once constants_layout exists (CreateDescriptors).
bool Passes::State::CreateConstantBlock(Ring& ring) {
  ConstantBlock block;
  block.buffer = gpu_device->CreateBuffer(
      {kConstantBlockSize, gpu::kBufferUniform, gpu::Memory::kUpload, "draw constants"});
  if (!block.buffer) {
    return false;
  }
  block.mapped = block.buffer->mapped();
  gpu_memory::Allocated(gpu_memory::Kind::kConstants, block.buffer->allocated());
  gpu::BindingPoolDesc pool_info;
  pool_info.max_sets = 1;
  pool_info.sizes = {{gpu::BindingType::kUniformBufferDynamic, 5}};
  block.pool = gpu_device->CreateBindingPool(pool_info);
  if (!block.pool) {
    return false;
  }
  gpu_memory::Created(gpu_memory::Object::kDescriptorPool);
  block.set = gpu_device->AllocateSet(block.pool, constants_layout);
  if (!block.set) {
    return false;
  }
  const uint32_t ranges[5] = {uint32_t(sizeof(Translator::SystemConstants)),
                              kFloatConstantsRange, kFloatConstantsRange,
                              kBoolLoopConstantsRange, kFetchConstantsRange};
  gpu::BindingWrite writes[5];
  for (uint32_t i = 0; i < 5; i++) {
    writes[i].set = block.set;
    writes[i].binding = i;
    writes[i].type = gpu::BindingType::kUniformBufferDynamic;
    writes[i].buffer = block.buffer;
    writes[i].offset = 0;
    writes[i].range = ranges[i];
  }
  gpu_device->WriteBindings(writes);
  ring.blocks.push_back(block);
  return true;
}

bool Passes::State::CreateDescriptors() {
  gpu::BindingPoolDesc pool_info;
  pool_info.max_sets = frames_in_flight;
  pool_info.sizes = {{gpu::BindingType::kStorageBuffer, frames_in_flight}};
  pool = gpu_device->CreateBindingPool(pool_info);
  if (!pool) {
    return false;
  }
  constexpr uint32_t kBoth = gpu::kStageVertex | gpu::kStagePixel;

  // Set 0: guest memory. Read only: D3D12 reads it through a shader resource
  // view (it's in upload memory).
  const gpu::BindingDesc shared{0, gpu::BindingType::kStorageBuffer, 1, kBoth, true};
  shared_memory_layout = gpu_device->CreateBindingLayout({&shared, 1});
  if (!shared_memory_layout) {
    return false;
  }
  // Set 1: system, vertex float, pixel float, bool/loop and fetch constants.
  gpu::BindingDesc constants[5];
  for (uint32_t i = 0; i < 5; i++) {
    constants[i] = {i, gpu::BindingType::kUniformBufferDynamic, 1, kBoth};
  }
  constants_layout = gpu_device->CreateBindingLayout(constants);
  if (!constants_layout) {
    return false;
  }

  for (GuestMirror& mirror : mirrors) {
    mirror.set = gpu_device->AllocateSet(pool, shared_memory_layout);
    if (!mirror.set) {
      return false;
    }
    gpu::BindingWrite write;
    write.set = mirror.set;
    write.binding = 0;
    write.type = gpu::BindingType::kStorageBuffer;
    write.buffer = mirror.buffer;
    gpu_device->WriteBindings({&write, 1});
  }

  for (Ring& ring : rings) {
    if (!CreateConstantBlock(ring)) {
      return false;
    }
  }

  gpu::SamplerDesc sampler_info;
  sampler_info.mag = gpu::Filter::kLinear;
  sampler_info.min = gpu::Filter::kLinear;
  sampler_info.address_u = sampler_info.address_v = sampler_info.address_w =
      gpu::AddressMode::kRepeat;
  sampler_info.max_lod = gpu::SamplerDesc::kNoLodClamp;
  sampler = gpu_device->CreateSampler(sampler_info);
  return sampler != nullptr;
}

bool Passes::State::CreateDummyTextures() {
  constexpr uint32_t kUsage = gpu::kTextureSampled | gpu::kTextureCopyDest;
  for (auto* set : {&dummy_2d_array, &zero_2d_array}) {
    Image& array = set[0];
    Image& volume = set == &dummy_2d_array ? dummy_3d : zero_3d;
    Image& cube = set == &dummy_2d_array ? dummy_cube : zero_cube;
    if (!CreateImage(array, gpu::TextureType::k2D, gpu::ViewType::k2DArray,
                     gpu::Format::kR8G8B8A8Unorm, {1, 1, 1}, 1, kUsage, gpu::kAspectColor) ||
        !CreateImage(volume, gpu::TextureType::k3D, gpu::ViewType::k3D, gpu::Format::kR8G8B8A8Unorm,
                     {1, 1, 1}, 1, kUsage, gpu::kAspectColor) ||
        !CreateImage(cube, gpu::TextureType::k2D, gpu::ViewType::kCube, gpu::Format::kR8G8B8A8Unorm,
                     {1, 1, 1}, 6, kUsage, gpu::kAspectColor, true)) {
      return false;
    }
  }
  // Cleared to white or zero once, left readable.
  gpu::CommandList* commands = gpu_device->BeginImmediate();
  const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f}, zero[4] = {};
  struct ToClear {
    gpu::Texture* image;
    uint32_t layers;
    const float* value;
  };
  for (auto [image, layers, value] :
       {ToClear{dummy_2d_array.image, 1, white}, ToClear{dummy_3d.image, 1, white},
        ToClear{dummy_cube.image, 6, white}, ToClear{zero_2d_array.image, 1, zero},
        ToClear{zero_3d.image, 1, zero}, ToClear{zero_cube.image, 6, zero}}) {
    gpu::TextureBarrier barrier;
    barrier.texture = image;
    barrier.src_access = gpu::kAccessNone;
    barrier.dst_access = gpu::kAccessTransferWrite;
    barrier.old_layout = gpu::Layout::kUndefined;
    barrier.new_layout = gpu::Layout::kCopyDest;
    barrier.mips = 1;
    barrier.layers = layers;
    commands->Barrier(gpu::kSyncTop, gpu::kSyncTransfer, {&barrier, 1});
    gpu::ClearRange range{gpu::kAspectColor, 0, 1, 0, layers};
    commands->ClearColorTexture(image, gpu::Layout::kCopyDest, value, range);
    barrier.src_access = gpu::kAccessTransferWrite;
    barrier.dst_access = gpu::kAccessShaderRead;
    barrier.old_layout = gpu::Layout::kCopyDest;
    barrier.new_layout = gpu::Layout::kShaderRead;
    commands->Barrier(gpu::kSyncTransfer, gpu::kSyncVertexShader | gpu::kSyncPixelShader,
                      {&barrier, 1});
  }
  gpu_device->SubmitImmediate(commands);
  return true;
}

gpu::BindingLayout* Passes::State::GetTextureLayout(const TranslatedShader* shader,
                                                    uint32_t stage) {
  gpu::BindingLayout** cached = nullptr;
  if (shader) {
    cached = &shader_texture_layouts[shader];
    if (*cached) {
      return *cached;
    }
  }
  // Keyed by stage, the image types and the sampler count.
  std::string key(1, char(stage));
  if (shader) {
    for (const ShaderTexture& texture : shader->textures) {
      key += char('0' + uint32_t(texture.view_type));
    }
    key += ':' + std::to_string(shader->samplers.size());
  }
  gpu::BindingLayout*& layout = texture_layouts[key];
  if (layout) {
    if (cached) {
      *cached = layout;
    }
    return layout;
  }
  std::vector<gpu::BindingDesc> bindings;
  if (shader) {
    for (uint32_t i = 0; i < shader->textures.size(); i++) {
      bindings.push_back({i, gpu::BindingType::kSampledTexture, 1, stage});
    }
    for (uint32_t i = 0; i < shader->samplers.size(); i++) {
      bindings.push_back(
          {uint32_t(shader->textures.size() + i), gpu::BindingType::kSampler, 1, stage});
    }
  }
  layout = gpu_device->CreateBindingLayout(bindings);
  if (cached) {
    *cached = layout;
  }
  return layout;
}

gpu::BindingSet* Passes::State::GetTextureSet(uint8_t* base, const TranslatedShader* shader,
                                              gpu::BindingLayout* layout, uint32_t stage) {
  LastTextureSet& last = last_texture_sets[stage];
  const uint32_t* fetch = &regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0];
  uint64_t generation = textures.generation();
  uint64_t sampler_generation = textures.sampler_generation();
  if (reuse_texture_sets && last.set && last.shader == shader && last.layout == layout &&
      last.generation == generation && last.sampler_generation == sampler_generation) {
    bool same = true;
    for (uint32_t mask = last.fetch_mask; mask && same; mask &= mask - 1) {
      uint32_t i = 6 * uint32_t(std::countr_zero(mask));
      same = !std::memcmp(last.fetch + i, fetch + i, 24);
    }
    if (same) {
      return last.set;
    }
  }
  uint64_t unkept = textures.unkept_answers();
  gpu::BindingSet* set = BuildTextureSet(base, shader, layout);
  if (shader != last.shader) {
    last.shader = shader;
    last.fetch_mask = 0;
    if (shader) {
      for (const ShaderTexture& texture : shader->textures) {
        last.fetch_mask |= 1u << (texture.fetch_constant & 31);
      }
      for (const ShaderSampler& sampler : shader->samplers) {
        last.fetch_mask |= 1u << (sampler.fetch_constant & 31);
      }
    }
  }
  last.layout = layout;
  last.generation = generation;
  last.sampler_generation = sampler_generation;
  for (uint32_t mask = last.fetch_mask; mask; mask &= mask - 1) {
    uint32_t i = 6 * uint32_t(std::countr_zero(mask));
    std::memcpy(last.fetch + i, fetch + i, 24);
  }
  last.set = textures.unkept_answers() == unkept && !(hide_cubes && shader) ? set : nullptr;
  return set;
}

gpu::BindingSet* Passes::State::BuildTextureSet(uint8_t* base, const TranslatedShader* shader,
                                                gpu::BindingLayout* layout) {
  // Placeholders for what can't be had.
  size_t texture_count = shader ? shader->textures.size() : 0;
  size_t sampler_count = shader ? shader->samplers.size() : 0;
  // A 3D surface's material takes the surface filtering (anisotropy, mip bias).
  const bool surface = shader && InfoOf(*shader).family != kOtherShader;
  std::vector<SetBinding>& infos = set_infos;
  infos.assign(texture_count + sampler_count, {});
  for (size_t i = 0; i < texture_count; i++) {
    const ShaderTexture& texture = shader->textures[i];
    const uint32_t* fetch =
        &regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 6 * texture.fetch_constant];
    // The translator binds a signed and an unsigned view of each texture:
    // both get the unsigned one, as this game's textures have no signed
    // components (logged if they do).
    size_t same = 0;
    while (same < i && (shader->textures[same].fetch_constant != texture.fetch_constant ||
                        shader->textures[same].view_type != texture.view_type)) {
      same++;
    }
    if (same < i) {
      // Field by field: a whole copy's 8-byte read stalled on the 4-byte
      // store of the layout just made.
      infos[i] = {nullptr, infos[same].view, gpu::Layout::kShaderRead};
      continue;
    }
    // Counts texture cache requests, not the copies above.
    if (log_texture_bindings) {
      uint32_t extra[4] = {uint32_t(texture.view_type), 0, 0, 0};
      CountBinding(true, texture.fetch_constant, fetch, extra);
    }
    gpu::TextureView* view =
        hide_cubes && texture.view_type == gpu::ViewType::kCube
            ? nullptr
            : textures.GetView(base, fetch, texture.view_type, texture.fetch_constant);
    bool mismatched = false;
    if (uint64_t total = textures.mismatched_total(); total != mismatched_seen) {
      mismatched = true;
      mismatched_seen = total;
    }
    // Which shaders sample a texture of another dimension than declared.
    if (mismatched && mismatch_lines.size() < 20 && base::InfoLogEnabled()) {
      std::string key = fmt::format(
          "{} shader {:016X} fetch constant {} declares view type {}; texture {:08X} format {} "
          "dimension {} {}x{}",
          shader->stage == ShaderStage::kVertex ? "vertex" : "pixel", shader->hash,
          texture.fetch_constant, int(texture.view_type), fetch[1] & 0xFFFFF000u, fetch[1] & 0x3F,
          (fetch[5] >> 9) & 3, (fetch[2] & 0x1FFF) + 1, ((fetch[2] >> 13) & 0x1FFF) + 1);
      if (mismatch_lines.insert(key).second) {
        SBX_LOG_INFO_IF(native_renderer_log_details,
                        "renderer: dimension mismatch: {} (frame {})", key, frames);
      }
    }
    if (!view && mismatched) {
      view = texture.view_type == gpu::ViewType::k3D     ? zero_3d.view
             : texture.view_type == gpu::ViewType::kCube ? zero_cube.view
                                                         : zero_2d_array.view;
    } else if (!view) {
      view = texture.view_type == gpu::ViewType::k3D     ? dummy_3d.view
             : texture.view_type == gpu::ViewType::kCube ? dummy_cube.view
                                                         : dummy_2d_array.view;
    }
    infos[i] = {nullptr, view, gpu::Layout::kShaderRead};
  }
  for (size_t i = 0; i < sampler_count; i++) {
    const ShaderSampler& binding = shader->samplers[i];
    const uint32_t* fetch =
        &regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 6 * binding.fetch_constant];
    if (log_texture_bindings) {
      uint32_t extra[4] = {binding.mag_filter, binding.min_filter, binding.mip_filter,
                           binding.aniso_filter};
      CountBinding(false, binding.fetch_constant, fetch, extra);
    }
    gpu::Sampler* texture_sampler =
        textures.GetSampler(fetch, {binding.fetch_constant, binding.mag_filter, binding.min_filter,
                                    binding.mip_filter, binding.aniso_filter, surface});
    infos[texture_count + i] = {texture_sampler ? texture_sampler : sampler, nullptr,
                                gpu::Layout::kUndefined};
  }

  // One set per distinct contents a frame, keyed by fields, not the structs'
  // padded bytes.
  std::vector<uint64_t>& key = set_key;
  key.clear();
  key.push_back(uint64_t(reinterpret_cast<uintptr_t>(layout)));
  for (const SetBinding& info : infos) {
    key.push_back(uint64_t(reinterpret_cast<uintptr_t>(info.sampler)));
    key.push_back(uint64_t(reinterpret_cast<uintptr_t>(info.view)));
    key.push_back(uint64_t(info.layout));
  }
  auto [set, added] = texture_sets.FindOrAdd(key.data(), uint32_t(key.size()));
  if (log_texture_bindings) {
    binding_counts.sets++;
    binding_counts.sets_found += !added;
  }
  if (!added) {
    return *set;
  }
  Ring& ring = rings[frame];
  *set = gpu_device->AllocateSet(ring.texture_pools[ring.texture_pool], layout);
  if (!*set) {
    // The pool in use is full: next one, made if needed.
    ring.texture_pool++;
    if (ring.texture_pool == ring.texture_pools.size()) {
      if (!CreateTexturePool(ring)) {
        ring.texture_pool--;
        return nullptr;
      }
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: frame {} texture sets: pool {} added ({} sets each)",
                      frame, ring.texture_pools.size(), kTextureSetsPerPool);
    }
    *set = gpu_device->AllocateSet(ring.texture_pools[ring.texture_pool], layout);
    if (!*set) {
      return nullptr;
    }
  }
  std::vector<gpu::BindingWrite>& writes = set_writes;
  writes.assign(infos.size(), {});
  for (size_t i = 0; i < infos.size(); i++) {
    writes[i].set = *set;
    writes[i].binding = uint32_t(i);
    if (i < texture_count) {
      writes[i].type = gpu::BindingType::kSampledTexture;
      writes[i].view = infos[i].view;
    } else {
      writes[i].type = gpu::BindingType::kSampler;
      writes[i].sampler = infos[i].sampler;
    }
  }
  if (!writes.empty()) {
    gpu_device->WriteBindings(writes);
  }
  return *set;
}

void Passes::State::CountBinding(bool view, uint32_t slot, const uint32_t* fetch,
                                 const uint32_t extra[4]) {
  TextureBindingCounts& c = binding_counts;
  uint64_t generation = textures.generation();
  uint32_t words[10];
  std::memcpy(words, fetch, 24);
  std::memcpy(words + 6, extra, 16);
  LastBinding& last = (view ? last_view : last_sampler)[slot & 31];
  bool same_words = last.valid && !std::memcmp(last.words, words, sizeof(words));
  // Samplers don't depend on textures: no generation.
  bool same = same_words && (!view || last.generation == generation);
  std::memcpy(last.words, words, sizeof(words));
  last.generation = generation;
  last.valid = true;
  uint64_t hash = base::Hash64(words, sizeof(words));
  if (view) {
    c.views++;
    c.view_same_slot += same;
    c.view_same_slot_words += same_words;
    auto [it, added] = views_seen.try_emplace(hash, generation);
    c.view_seen += !added && it->second == generation;
    it->second = generation;
    if (views_seen.size() > (1u << 20)) {
      views_seen.clear();
    }
  } else {
    c.samplers++;
    c.sampler_same_slot += same;
    c.sampler_seen += !samplers_seen.insert(hash).second;
  }
}

void Passes::State::CountShaderLookup(const ShaderKey keys[2], const uint64_t hashes[2],
                                      uint32_t program_control, uint32_t context_misc,
                                      bool point, bool rectangle_list) {
  ShaderLookupCounts& c = lookup_counts;
  LastLookup& last = last_lookup;
  c.draws++;
  c.copies += keys[0].copy;
  uint64_t key_hashes[2];
  for (int stage = 0; stage < 2; stage++) {
    key_hashes[stage] = base::Hash64(&keys[stage], sizeof(ShaderKey));
    c.same[stage] += last.valid && last.key[stage] == key_hashes[stage];
    auto [it, added] =
        shaders_seen[stage].try_emplace(key_hashes[stage], ShaderSeen{hashes[stage], 0});
    if (!added) {
      c.seen[stage]++;
      if (it->second.hash != hashes[stage]) {
        bool patched = it->second.patches != g_vertex_shader_patches;
        c.stale[stage]++;
        c.stale_patched[stage] += patched;
        if (!patched && !c.stale_sample[stage].object) {
          c.stale_sample[stage] = keys[stage];
          c.stale_hashes[stage][0] = it->second.hash;
          c.stale_hashes[stage][1] = hashes[stage];
        }
        it->second.hash = hashes[stage];
      }
    }
    it->second.patches = g_vertex_shader_patches;
  }
  // The whole lookup: both stages' keys and what the interface depends on.
  uint64_t lookup[4] = {key_hashes[0], key_hashes[1],
                        uint64_t(program_control) << 32 | context_misc,
                        uint64_t(point) | uint64_t(rectangle_list) << 1};
  uint64_t lookup_hash = base::Hash64(lookup, sizeof(lookup));
  c.lookup_same += last.valid && last.lookup == lookup_hash;
  c.lookup_seen += !lookups_seen.insert(lookup_hash).second;
  last = {{key_hashes[0], key_hashes[1]}, lookup_hash, true};
}

void Passes::State::CountDrawBindings(const TranslatedShader* vertex,
                                      const TranslatedShader* pixel) {
  TextureBindingCounts& c = binding_counts;
  const uint32_t* fetch = &regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0];
  uint64_t generation = textures.generation();
  LastDraw& last = last_draw;
  auto stage_same = [&](const TranslatedShader* shader, const TranslatedShader* last_shader) {
    if (!last.valid || shader != last_shader) {
      return false;
    }
    if (!shader) {
      return true;
    }
    for (const ShaderTexture& texture : shader->textures) {
      uint32_t i = 6 * (texture.fetch_constant & 31);
      if (std::memcmp(last.fetch + i, fetch + i, 24)) {
        return false;
      }
    }
    for (const ShaderSampler& sampler : shader->samplers) {
      uint32_t i = 6 * (sampler.fetch_constant & 31);
      if (std::memcmp(last.fetch + i, fetch + i, 24)) {
        return false;
      }
    }
    return true;
  };
  bool vertex_same = stage_same(vertex, last.vertex);
  bool pixel_same = stage_same(pixel, last.pixel);
  bool same_generation = last.generation == generation;
  c.draws++;
  c.draws_textured += (vertex && (!vertex->textures.empty() || !vertex->samplers.empty())) ||
                      (pixel && (!pixel->textures.empty() || !pixel->samplers.empty()));
  c.draws_same_words += vertex_same && pixel_same;
  c.draws_same += vertex_same && pixel_same && same_generation;
  c.vertex_same += vertex_same && same_generation;
  c.pixel_same += pixel_same && same_generation;
  last.vertex = vertex;
  last.pixel = pixel;
  last.generation = generation;
  std::memcpy(last.fetch, fetch, sizeof(last.fetch));
  last.valid = true;
}

gpu::PipelineLayout* Passes::State::GetPipelineLayout(gpu::BindingLayout* vertex,
                                                      gpu::BindingLayout* pixel) {
  gpu::PipelineLayout*& layout = pipeline_layouts[{vertex, pixel}];
  if (!layout) {
    gpu::BindingLayout* sets[4] = {shared_memory_layout, constants_layout, vertex, pixel};
    layout = gpu_device->CreatePipelineLayout(sets);
    // The same with the ID pass's push constant (its sets stay compatible).
    id_layouts[layout] = gpu_device->CreatePipelineLayout(sets, {gpu::kStagePixel, 0, 4});
  }
  return layout;
}

gpu::Shader* Passes::State::GetModule(TranslatedShader* shader) {
  if (!shader) {
    return nullptr;
  }
  if (!shader->module) {
    shader->module = gpu_device->CreateShader(
        shader->stage == ShaderStage::kVertex ? gpu::kStageVertex : gpu::kStagePixel,
        shader->spirv.data(), shader->spirv.size());
  }
  return shader->module;
}

namespace {

// The game's lines (the garage's power and torque graphs) are one pixel
// wide at 720p; drawn as wide as the resolution scale where the GPU has wide
// lines. Set once by Passes::Init, before any pipeline.
float g_line_width = 1.0f;
float g_line_target[2] = {};  // the frame's size in pixels (D3D12's wide lines)

// Any thread (the warm-up's worker too). Null if it can't be made.
gpu::Pipeline* CreateDrawPipeline(gpu::Device* device, const PipelineKey& key) {
  gpu::GraphicsPipelineDesc info;
  info.layout = key.layout;
  info.vertex.shader = key.vertex;
  // XE_LIGHT (constant 900; shaders/game/xe_interface.glsl): the draw only
  // adds light.
  const gpu::Specialization light{900, key.light ? 1u : 0u};
  info.pixel.shader = key.pixel;
  info.pixel.specializations = {&light, 1};
  info.topology = key.topology;
  info.primitive_restart = key.primitive_restart;
  info.cull = gpu::CullMode(key.cull_mode);
  info.front_clockwise = key.front_clockwise;
  info.line_width = g_line_width;
  info.line_target[0] = g_line_target[0];
  info.line_target[1] = g_line_target[1];
  info.samples = key.samples;
  info.depth_test = key.z_enable;
  info.depth_write = key.z_write;
  info.depth_compare = key.z_func;  // Xenos' order is the layer's (Vulkan's)
  gpu::BlendState attachment;
  attachment.enable = key.blend_enable;
  attachment.src_color = gpu::BlendFactor(key.src_color);
  attachment.dst_color = gpu::BlendFactor(key.dst_color);
  attachment.color_op = gpu::BlendOp(key.color_op);
  attachment.src_alpha = gpu::BlendFactor(key.src_alpha);
  attachment.dst_alpha = gpu::BlendFactor(key.dst_alpha);
  attachment.alpha_op = gpu::BlendOp(key.alpha_op);
  attachment.write_mask = key.write_mask;
  // View targets: normals never blended; light blended like the color.
  info.blend[0] = attachment;
  info.blend[1] = {};
  info.blend[1].write_mask = key.normals_mask;
  info.blend[2] = attachment;
  info.blend[2].write_mask = key.light_mask;
  bool has_color = key.color_format != gpu::Format::kUndefined;
  info.color_count = has_color ? (key.normals ? 3 : 1) : 0;
  info.color_formats[0] = key.color_format;
  info.color_formats[1] = kNormalsFormat;
  info.color_formats[2] = kLightFormat;
  // Depth bias is set per draw.
  info.depth_bias = key.depth;
  info.depth_format = key.depth ? kDepthFormat : gpu::Format::kUndefined;
  return device->CreateGraphicsPipeline(info);
}

}  // namespace

gpu::Pipeline* Passes::State::GetPipeline(const PipelineKey& key, bool* made) {
  if (made) {
    *made = false;
  }
  auto found = pipelines.find(key);
  if (found != pipelines.end()) {
    return found->second;
  }
  // The warm-up may have just made it.
  if (!warm_done || warm_taken < warm_queued) {
    TakeWarmPipelines();
    found = pipelines.find(key);
    if (found != pipelines.end()) {
      return found->second;
    }
  }
  ScopedCost cost(g_frame_costs.pipeline_ns);
  g_frame_costs.pipelines++;
  gpu::Pipeline* pipeline = CreateDrawPipeline(gpu_device, key);
  pipelines.emplace(key, pipeline);
  if (pipeline) {
    stats.pipelines++;
    gpu_memory::Created(gpu_memory::Object::kPipeline);
    if (made) {
      *made = true;
    }
  }
  return pipeline;
}

bool Passes::State::Reserve(uint64_t size, uint32_t& offset, uint8_t*& data) {
  uint64_t alignment =
      std::max<uint64_t>(gpu_device->caps().min_uniform_buffer_offset_alignment, 16);
  uint64_t start = (ring_offset + alignment - 1) / alignment * alignment;
  if (start + size > kConstantBlockSize) {
    return false;
  }
  ring_offset = start + size;
  offset = uint32_t(start);
  data = constant_block().mapped + start;
  return true;
}

bool Passes::State::ReserveDrawConstants() {
  uint64_t alignment =
      std::max<uint64_t>(gpu_device->caps().min_uniform_buffer_offset_alignment, 16);
  constexpr uint64_t kDrawConstants = sizeof(Translator::SystemConstants) +
                                      2 * kFloatConstantsRange + kBoolLoopConstantsRange +
                                      kFetchConstantsRange;
  if (ring_offset + kDrawConstants + 5 * alignment <= kConstantBlockSize) {
    return true;
  }
  Ring& ring = rings[frame];
  if (ring.block + 1 == ring.blocks.size()) {
    if (!CreateConstantBlock(ring)) {
      return false;
    }
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: frame {} constants: block {} added ({} MB each)", frame,
                    ring.blocks.size(), kConstantBlockSize >> 20);
  }
  ring.block++;
  ring_offset = 0;
  std::fill(std::begin(last_constants.valid), std::end(last_constants.valid), false);
  return true;
}

bool Passes::State::PlaceConstants(uint32_t block, const void* bytes, uint32_t size,
                                   uint32_t range, uint32_t& offset, bool copied, bool same) {
  LastConstants& last = last_constants;
  uint8_t* copy = last.bytes[block];
  if (!copied) {
    same = last.valid[block] && last.sizes[block] == size && !std::memcmp(copy, bytes, size);
  }
  // (A block with nothing to read can point anywhere.)
  if (reuse_constants && last.valid[block] &&
      (size == 0 || (same && last.sizes[block] == size))) {
    offset = last.offsets[block];
    stats.constants_reused[block]++;
    return true;
  }
  uint8_t* data;
  if (!Reserve(range, offset, data)) {
    last.valid[block] = false;
    return false;
  }
  if (!copied) {
    std::memcpy(copy, bytes, size);
  }
  std::memcpy(data, copy, size);
  last.valid[block] = true;
  last.offsets[block] = offset;
  last.sizes[block] = size;
  stats.constant_bytes += size;
  return true;
}

void Passes::State::EndRendering(gpu::CommandList* commands) {
  if (rendering) {
    commands->EndRendering();
    rendering = false;
  }
}

void Passes::State::BeginRendering(gpu::CommandList* commands, Target* color, Target* depth) {
  NormalsTarget* normals = NormalsFor(color);
  if (rendering && bound_color == color && bound_depth == depth &&
      bound_normals == (normals != nullptr)) {
    return;
  }
  EndRendering(commands);
  gpu::RenderingDesc info;
  gpu::Extent2D extent{UINT32_MAX, UINT32_MAX};
  if (color) {
    Transition(commands, color->image.image, color->aspects(), color->layout,
               gpu::Layout::kColorTarget);
    info.colors[0].view = color->image.view;
    info.colors[0].load = gpu::LoadOp::kLoad;
    info.color_count = 1;
    extent = color->extent;
    if (normals) {
      // View targets, cleared at their first rendering of the frame.
      Transition(commands, normals->image.image, gpu::kAspectColor, normals->layout,
                 gpu::Layout::kColorTarget);
      Transition(commands, normals->light.image, gpu::kAspectColor, normals->light_layout,
                 gpu::Layout::kColorTarget);
      const gpu::LoadOp load =
          normals->cleared_frame == frame_serial ? gpu::LoadOp::kLoad : gpu::LoadOp::kClear;
      gpu::TextureView* const views[2] = {normals->image.view, normals->light.view};
      for (uint32_t i = 0; i < 2; i++) {
        gpu::ColorAttachment& n = info.colors[1 + i];
        n.view = views[i];
        n.load = load;
      }
      normals->cleared_frame = frame_serial;
      info.color_count = 3;
    }
  }
  if (depth) {
    Transition(commands, depth->image.image, depth->aspects(), depth->layout,
               gpu::Layout::kDepthTarget);
    info.depth.view = depth->image.view;
    info.depth.load = gpu::LoadOp::kLoad;
    extent = {std::min(extent.width, depth->extent.width),
              std::min(extent.height, depth->extent.height)};
  }
  info.area = {{0, 0}, extent};
  commands->BeginRendering(info);
  bound_color = color;
  bound_depth = depth;
  bound_normals = normals != nullptr;
  render_extent = extent;
  rendering = true;
}

Target* Passes::State::GetTarget(gpu::CommandList* commands, uint8_t* base, uint32_t object,
                                 bool depth) {
  Surface surface = ReadSurface(base, object);
  gpu::Format format = depth ? kDepthFormat : ColorFormat(surface.format);
  if (format == gpu::Format::kUndefined || !surface.pitch) {
    return nullptr;
  }
  // Surfaces drawn while tiling get targets of their own, as large as the
  // tiles together (their EDRAM wouldn't hold them).
  // Upscaling: the upscaled views' render-size targets are others than
  // their full-size ones (RenderSized).
  const bool render_res = RenderSized() && IsUpscaledSurface(surface);
  std::array<uint32_t, 7> key{uint32_t(depth), surface.edram_base, surface.pitch, surface.msaa,
                              uint32_t(format), tiling ? 1u : 0u, render_res ? 1u : 0u};
  auto [it, added] = targets.try_emplace(key);
  Target& t = it->second;
  if (!added) {
    return t.image.image ? &t : nullptr;
  }
  t.depth = depth;
  t.surface = surface;
  t.format = format;
  // The upscaler's full-size targets: one sample (its output, and what the
  // frame draws after it); the render-size ones take --msaa's.
  t.upscale_full = upscale && !render_res && IsUpscaledSurface(surface);
  t.samples = t.upscale_full ? gpu::SampleCount::k1 : SampleCount(surface.msaa);
  t.guest_extent = SurfaceExtent(surface, depth);
  if (tiling) {
    t.guest_extent = {std::max(t.guest_extent.width, tiling_extent.width),
                      std::max(t.guest_extent.height, tiling_extent.height)};
  }
  t.screen = !IsMainViewSurface(surface) && surface.pitch == kShownWidth;
  t.render_res = render_res;
  t.scale = render_res && IsMainViewSurface(surface) ? main_view_render_scale
            : render_res                                ? Scale2{scale * upscale_ratio,
                                                                 scale * upscale_ratio}
            : IsMainViewSurface(surface)                ? main_view_scale
            : t.screen                                  ? screen_scale
                                                        : Scale2{scale, scale};
  // The game's small buffers: --shadow_quality and the others, a multiple
  // of their own size instead of the resolution's scale, 4096 a side at most.
  if (const float quality = BufferQuality(surface); quality > 0.0f && !t.screen) {
    const float largest = float(std::max(t.guest_extent.width, t.guest_extent.height));
    const float times = largest > 0.0f ? std::min(quality, 4096.0f / largest) : quality;
    t.scale = {times, times};
  }
  t.extent = ScaledBy(t.guest_extent, t.scale);
  uint32_t usage = gpu::kTextureSampled | gpu::kTextureCopySource | gpu::kTextureCopyDest |
                   (depth ? gpu::kTextureDepthTarget : gpu::kTextureColorTarget);
  // An upscaled view's full size, one sample: the upscaler writes it.
  if (!depth && !render_res && t.samples == gpu::SampleCount::k1 &&
      (IsMainViewSurface(surface) || (tiling && surface.msaa == 2))) {
    usage |= gpu::kTextureStorage;
  }
  if (!CreateImage(t.image, gpu::TextureType::k2D, gpu::ViewType::k2D, format,
                   {t.extent.width, t.extent.height, 1}, 1, usage, t.aspects(), 0, t.samples)) {
    SBX_LOG_ERROR("renderer: couldn't create a {}x{} target", t.extent.width,
                  t.extent.height);
    t.image = {};
    return nullptr;
  }
  t.sample_view = t.image.view;
  if (depth) {
    gpu::TextureViewDesc view;
    view.type = gpu::ViewType::k2D;
    view.format = format;
    view.aspect = gpu::kAspectDepth;
    view.mips = 1;
    view.layers = 1;
    t.sample_view = gpu_device->CreateView(t.image.image, view);
  }
  SBX_LOG_INFO_IF(native_renderer_log_details,
                  "renderer: {} target: EDRAM base {}, pitch {}, MSAA {}, format {}; {}x{}{} "
                  "({}x{} drawn)",
                  depth ? "depth" : "color", surface.edram_base, surface.pitch, surface.msaa,
                  surface.format, t.guest_extent.width, t.guest_extent.height,
                  tiling ? " (tiled)" : "", t.extent.width, t.extent.height);
  stats.targets++;
  ClearValue initial{};
  initial.depth_stencil = {1.0f, 0};
  if (!depth) {
    initial.color = {{0.0f, 0.0f, 0.0f, 0.0f}};
  }
  ClearTarget(commands, t, initial);
  return &t;
}

// At another aspect: the HUD and screens' draws into the frame keep 16:9 in
// its middle; a draw sampling a stretched texture (the 3D view resolved, the
// game's post effects, the garage view, a copy of the frame) fills the frame
// as the texture does. Everything else is placed by its target's scale.
void Passes::State::ClearOutsideHud(gpu::CommandList* commands, Target& target,
                                    gpu::Extent2D extent) {
  if (!UiTarget(target) || target.wide_content) {
    return;
  }
  const int32_t width = int32_t(std::min(extent.width, target.extent.width));
  const int32_t height = int32_t(std::min(extent.height, target.extent.height));
  const int32_t left = std::clamp(int32_t(std::lround(ui_offset[0])), 0, width);
  const int32_t top = std::clamp(int32_t(std::lround(ui_offset[1])), 0, height);
  const int32_t right =
      std::clamp(int32_t(std::lround(ui_offset[0] + kShownWidth * ui_scale)), left, width);
  const int32_t bottom =
      std::clamp(int32_t(std::lround(ui_offset[1] + kShownHeight * ui_scale)), top, height);
  const gpu::Rect2D bars[4] = {{{0, 0}, {uint32_t(left), uint32_t(height)}},
                               {{right, 0}, {uint32_t(width - right), uint32_t(height)}},
                               {{left, 0}, {uint32_t(right - left), uint32_t(top)}},
                               {{left, bottom}, {uint32_t(right - left), uint32_t(height - bottom)}}};
  EndRendering(commands);
  for (const gpu::Rect2D& bar : bars) {
    if (!bar.extent.width || !bar.extent.height) {
      continue;
    }
    Transition(commands, target.image.image, target.aspects(), target.layout,
               gpu::Layout::kColorTarget);
    gpu::RenderingDesc info;
    info.area = bar;
    info.color_count = 1;
    info.colors[0].view = target.image.view;
    info.colors[0].load = gpu::LoadOp::kClear;
    info.colors[0].clear[3] = 1.0f;
    commands->BeginRendering(info);
    commands->EndRendering();
  }
  recorded.valid = false;
}

Passes::State::DrawShape Passes::State::ShapeOf(const DrawCall& call,
                                                const TranslatedShader* vertex,
                                                const TranslatedShader* pixel) const {
  DrawShape shape;
  if (aspect == 1.0f) {
    return shape;
  }
  if (pixel) {
    shape.textured = !pixel->textures.empty();
    for (const ShaderTexture& texture : pixel->textures) {
      if (textures.ResolvedWide(
              &regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 6 * texture.fetch_constant])) {
        shape.samples_wide = true;
        break;
      }
    }
  }
  // The hand-written screen-space shaders without a matrix
  // (shaders/vertex/variants.txt: screen.vert).
  static constexpr uint64_t kScreenVertexShaders[] = {
      0xF5BD719D22A61B14ull, 0x7A210C9DBDC19257ull, 0xEC767F40947991F7ull,
      0x208503E5EA6BEA9Bull, 0x100B3DED4CFC57D1ull, 0x3E4D3F93E10ABFFFull};
  // The UI library's vertex shaders (game/ui_movie_draw.cpp's quads, and the
  // texts), by microcode: the screens, the HUD, the bumper view's mirror.
  static constexpr uint64_t kUiVertexShaders[] = {0x3612A3B0F7BBCBF9ull, 0xF0538A122649121Eull};
  shape.ui_library = vertex && std::find(std::begin(kUiVertexShaders), std::end(kUiVertexShaders),
                                         vertex->hash) != std::end(kUiVertexShaders);
  shape.screen_space =
      shape.ui_library || !regs.Get<reg::PA_CL_VTE_CNTL>().vport_x_scale_ena ||
      (vertex && std::find(std::begin(kScreenVertexShaders), std::end(kScreenVertexShaders),
                           vertex->port_hash) != std::end(kScreenVertexShaders));
  // Inline vertices (the game's quads): the first two floats are the
  // position, in pixels or clip space. Covering the frame either way: a fade.
  if (call.inline_vertices && call.vertex_stride >= 8 && call.vertex_count <= 1024) {
    uint8_t* vertices = mirrors[mirror_by_tick ? front_mirror : frame].mapped;
    float x0 = FLT_MAX, y0 = FLT_MAX, x1 = -FLT_MAX, y1 = -FLT_MAX;
    for (uint32_t i = 0; i < call.vertex_count; i++) {
      const uint32_t at = call.vertex_address + i * call.vertex_stride;
      const float x = guest::LoadFloat(vertices, at), y = guest::LoadFloat(vertices, at + 4);
      x0 = std::min(x0, x);
      y0 = std::min(y0, y);
      x1 = std::max(x1, x);
      y1 = std::max(y1, y);
    }
    const bool pixels = x0 <= 2.0f && y0 <= 2.0f && x1 >= float(kShownWidth) - 2.0f &&
                        y1 >= float(kShownHeight) - 2.0f;
    const bool clip = x0 <= -0.99f && y0 <= -0.99f && x1 >= 0.99f && y1 >= 0.99f;
    shape.full_frame = pixels || clip;
    shape.has_center = !clip && std::isfinite(y0) && std::isfinite(y1);
    shape.center_x = (x0 + x1) * 0.5f;
    shape.center_y = (y0 + y1) * 0.5f;
  }
  return shape;
}

Passes::State::Mapping Passes::State::DrawMapping(const Target& target,
                                                  const DrawShape& shape) const {
  Mapping mapping;
  mapping.scale = BoxedOr(target);
  if (aspect == 1.0f) {
    return mapping;
  }
  if (UiTarget(target)) {
    if (!boxed && (shape.samples_wide || (!shape.textured && shape.full_frame))) {
      return mapping;  // the frame's 3D view, a fade: the whole frame
    }
    mapping.scale = {ui_scale, ui_scale};
    mapping.offset[0] = ui_offset[0];
    mapping.offset[1] = ui_offset[1];
    AnchorToEdge(mapping, shape, float(kShownWidth), float(kShownHeight));
    return mapping;
  }
  // The UI library's draws (not a fade) and screen-space pictures in a
  // stretched target: the screens' own MSAA target with the garage's 3D,
  // the bumper view's mirror in the 3D view.
  const bool fade = shape.full_frame && !shape.textured;
  const bool picture =
      !shape.samples_wide && ((shape.ui_library && !fade) ||
                              (shape.screen_space && shape.textured && !shape.full_frame));
  if (!boxed && target.scale.Stretched() && picture) {
    // Its shape kept, in the middle.
    const bool main = IsMainViewSurface(target.surface);
    const float width = float(main ? kMainViewWidth : kShownWidth);
    const float height = float(main ? kMainViewHeight : kShownHeight);
    const float unit = std::min(target.scale.x, target.scale.y);
    mapping.scale = {unit, unit};
    mapping.offset[0] = width * (target.scale.x - unit) * 0.5f;
    mapping.offset[1] = height * (target.scale.y - unit) * 0.5f;
    AnchorToEdge(mapping, shape, width, height);
  }
  return mapping;
}

void Passes::State::ClearTarget(gpu::CommandList* commands, Target& target, const ClearValue& value,
                                uint32_t aspects) {
  EndRendering(commands);
  if (!target.depth) {
    target.wide_content = false;
  }
  Transition(commands, target.image.image, target.aspects(), target.layout, gpu::Layout::kCopyDest);
  gpu::ClearRange range{aspects ? aspects : target.aspects(), 0, 1, 0, 1};
  if (target.depth) {
    commands->ClearDepthStencilTexture(target.image.image, gpu::Layout::kCopyDest,
                                       value.depth_stencil.depth, value.depth_stencil.stencil,
                                       range);
  } else {
    commands->ClearColorTexture(target.image.image, gpu::Layout::kCopyDest, value.color.float32,
                                range);
  }
}

bool Passes::State::CreateResolveResources() {
  resolve_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel}});
  if (!resolve_set_layout) {
    return false;
  }
  resolve_layout = MakePipelineLayout({resolve_set_layout}, {gpu::kStagePixel, 0, 20});
  if (!resolve_layout) {
    return false;
  }
  resolve_vertex = MakeShader(gpu::kStageVertex, k_resolve_vert, sizeof(k_resolve_vert));
  resolve_pixel = MakeShader(gpu::kStagePixel, k_resolve_frag, sizeof(k_resolve_frag));
  resolve_pixel_ms = MakeShader(gpu::kStagePixel, k_resolve_ms_frag, sizeof(k_resolve_ms_frag));
  if (!resolve_vertex || !resolve_pixel || !resolve_pixel_ms) {
    return false;
  }
  gpu::SamplerDesc sampler_info;
  sampler_info.address_u = sampler_info.address_v = sampler_info.address_w =
      gpu::AddressMode::kClampToEdge;
  resolve_sampler = gpu_device->CreateSampler(sampler_info);
  if (!resolve_sampler) {
    return false;
  }
  resolve_pools.resize(frames_in_flight);
  for (gpu::BindingPool*& pool : resolve_pools) {
    pool = MakePool(kResolvesPerFrame,
                    {{gpu::BindingType::kCombinedTextureSampler, kResolvesPerFrame}});
    if (!pool) {
      return false;
    }
  }
  return true;
}

bool Passes::State::CreateGammaResources() {
  gamma_table = MakeBuffer(256 * sizeof(uint32_t), gpu::kBufferStorage | gpu::kBufferCopyDest);
  if (!gamma_table) {
    return false;
  }
  gamma_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kStorageTexture, 1, gpu::kStageCompute},
                         {1, gpu::BindingType::kStorageBuffer, 1, gpu::kStageCompute, true}});
  if (!gamma_set_layout) {
    return false;
  }
  gamma_layout = MakePipelineLayout({gamma_set_layout}, {gpu::kStageCompute, 0, 8});
  if (!gamma_layout) {
    return false;
  }
  gamma_pool =
      MakePool(1, {{gpu::BindingType::kStorageTexture, 1}, {gpu::BindingType::kStorageBuffer, 1}});
  if (!gamma_pool) {
    return false;
  }
  gamma_set = gpu_device->AllocateSet(gamma_pool, gamma_set_layout);
  if (!gamma_set) {
    return false;
  }
  // `shown` lives as long as the set, so the set is written once.
  Write({TextureWrite(gamma_set, 0, shown.view, gpu::BindingType::kStorageTexture),
         BufferWrite(gamma_set, 1, gamma_table)});
  gpu::Shader* module = MakeShader(gpu::kStageCompute, k_gamma_comp, sizeof(k_gamma_comp));
  if (!module) {
    return false;
  }
  gamma_pipeline = MakeCompute(module, gamma_layout);
  gpu_device->Destroy(module);
  if (!gamma_pipeline) {
    return false;
  }
  SBX_LOG_INFO("renderer: --xbox_gamma={}: the Xbox 360's gamma table for that display is "
               "applied to the frame",
               SBX_GET(xbox_gamma));
  return true;
}

void Passes::State::ApplyGamma(gpu::CommandList* commands) {
  if (!gamma_ready) {  // the first frame: the table into its buffer
    uint32_t table[256];
    std::copy(gamma_values, gamma_values + 256, table);
    commands->UpdateBuffer(gamma_table, 0, sizeof(table), table);
    commands->Barrier(gpu::kSyncTransfer, gpu::kSyncComputeShader, {}, gpu::kAccessTransferWrite,
                      gpu::kAccessShaderRead);
    gamma_ready = true;
  }
  Transition(commands, shown.image, gpu::kAspectColor, shown_layout, gpu::Layout::kGeneral);
  commands->BindPipeline(gamma_pipeline);
  commands->BindSets(gpu::BindPoint::kCompute, gamma_layout, 0, {&gamma_set, 1});
  int32_t extent[2] = {int32_t(shown_extent.width), int32_t(shown_extent.height)};
  commands->PushConstants(gamma_layout, gpu::kStageCompute, 0, sizeof(extent), extent);
  commands->Dispatch((shown_extent.width + 7) / 8, (shown_extent.height + 7) / 8, 1);
}

// CMAA2 (generated_cmaa2.h, shaders/compile_cmaa2.py), made on first use at the
// main view's size. Runs on tonemapped input: blending raw HDR values leaves
// the blends invisible (an edge against a bright pixel stays bright).
bool Passes::State::CreateCmaa2Resources(AaView& v, const Target& main, gpu::Extent2D extent) {
  Cmaa2& c = v.cmaa;
  c.extent = extent;
  const uint32_t w = extent.width, h = extent.height;
  constexpr uint32_t kTransfer = gpu::kTextureCopySource | gpu::kTextureCopyDest;
  if (!CreateAaShared(v, main) ||
      !CreateImage(c.input, gpu::TextureType::k2D, gpu::ViewType::k2D, main.format, {w, h, 1}, 1,
                   gpu::kTextureSampled | gpu::kTextureColorTarget | kTransfer, gpu::kAspectColor,
                   0, gpu::SampleCount::k1) ||
      !CreateImage(c.output, gpu::TextureType::k2D, gpu::ViewType::k2D, main.format, {w, h, 1}, 1,
                   gpu::kTextureSampled | gpu::kTextureStorage | kTransfer, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1) ||
      // Two pixels' 4-bit edges a texel (CMAA_PACK_SINGLE_SAMPLE_EDGE_TO_HALF_WIDTH).
      !CreateImage(c.edges, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR32Uint,
                   {(w + 1) / 2, h, 1}, 1, gpu::kTextureStorage, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1) ||
      !CreateImage(c.heads, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR32Uint,
                   {(w + 1) / 2, (h + 1) / 2, 1}, 1, gpu::kTextureStorage, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1)) {
    return false;
  }
  // As Intel's sample sizes them (vaCMAA2.cpp).
  const uint64_t pixels = uint64_t(w) * h;
  const uint64_t sizes[5] = {std::max<uint64_t>(pixels / 4, 1) * 4,  // shape candidates (uint)
                             std::max<uint64_t>((pixels + 3) / 6, 1) * 4,  // blend locations (uint)
                             std::max<uint64_t>(pixels / 2, 1) * 8,        // blend items (uint2)
                             16 * 4,                                       // control
                             4 * 4};                                       // indirect arguments
  for (uint32_t i = 0; i < 5; i++) {
    c.buffers[i] = MakeBuffer(
        sizes[i], gpu::kBufferStorage | gpu::kBufferCopyDest | (i == 4 ? gpu::kBufferIndirect : 0));
    if (!c.buffers[i]) {
      return false;
    }
  }

  // Set 0 (compile_cmaa2.py's bindings): 0 input, 1 output, 2 edges,
  // 3-5 the lists, 6 heads, 7 control, 8 indirect arguments.
  gpu::BindingDesc bindings[9];
  for (uint32_t i = 0; i < 9; i++) {
    gpu::BindingType type = gpu::BindingType::kStorageBuffer;
    if (i == 0) {
      type = gpu::BindingType::kSampledTexture;
    } else if (i == 1 || i == 2 || i == 6) {
      type = gpu::BindingType::kStorageTexture;
    }
    bindings[i] = {i, type, 1, gpu::kStageCompute};
  }
  c.set_layout = gpu_device->CreateBindingLayout(bindings);
  if (!c.set_layout) {
    return false;
  }
  c.layout = MakePipelineLayout({c.set_layout});
  if (!c.layout) {
    return false;
  }
  c.pool = MakePool(2, {{gpu::BindingType::kSampledTexture, 1},
                        {gpu::BindingType::kStorageTexture, 3},
                        {gpu::BindingType::kStorageBuffer, 5},
                        {gpu::BindingType::kCombinedTextureSampler, 1}});
  if (!c.pool) {
    return false;
  }
  c.set = gpu_device->AllocateSet(c.pool, c.set_layout);
  c.copy_set = gpu_device->AllocateSet(c.pool, resolve_set_layout);
  if (!c.set || !c.copy_set) {
    return false;
  }
  // The images and buffers live as long as the sets: written once.
  std::vector<gpu::BindingWrite> writes = {
      TextureWrite(c.set, 0, c.input.view),
      TextureWrite(c.set, 1, c.output.view, gpu::BindingType::kStorageTexture),
      TextureWrite(c.set, 2, c.edges.view, gpu::BindingType::kStorageTexture),
      TextureWrite(c.set, 6, c.heads.view, gpu::BindingType::kStorageTexture)};
  const uint32_t buffer_bindings[5] = {3, 4, 5, 7, 8};
  for (uint32_t i = 0; i < 5; i++) {
    writes.push_back(BufferWrite(c.set, buffer_bindings[i], c.buffers[i]));
  }
  writes.push_back(TextureWrite(c.copy_set, 0, c.output.view,
                                gpu::BindingType::kCombinedTextureSampler, resolve_sampler));
  gpu_device->WriteBindings(writes);

  struct Kernel {
    const uint32_t* code;
    size_t size;
  };
  const Kernel kernels[4] = {{k_cmaa2_edges, sizeof(k_cmaa2_edges)},
                             {k_cmaa2_dispatch_args, sizeof(k_cmaa2_dispatch_args)},
                             {k_cmaa2_process_candidates, sizeof(k_cmaa2_process_candidates)},
                             {k_cmaa2_deferred_apply, sizeof(k_cmaa2_deferred_apply)}};
  for (uint32_t i = 0; i < 4; i++) {
    c.modules[i] = MakeShader(gpu::kStageCompute, kernels[i].code, kernels[i].size);
    if (!c.modules[i]) {
      return false;
    }
  }
  return UseCmaa2Threshold(c);
}

bool Passes::State::UseCmaa2Threshold(Cmaa2& c) {
  const uint32_t bits = std::bit_cast<uint32_t>(cmaa2_threshold);
  if (c.has_threshold && c.threshold_bits == bits) {
    return true;
  }
  auto [it, added] = c.by_threshold.try_emplace(bits);
  if (added) {
    // Specialization constant 0: the edge threshold (compile_cmaa2.py).
    const gpu::Specialization threshold{0, bits};
    for (uint32_t i = 0; i < 4; i++) {
      it->second[i] = MakeCompute(c.modules[i], c.layout, {&threshold, 1});
    }
  }
  for (gpu::Pipeline* pipeline : it->second) {
    if (!pipeline) {
      return false;
    }
  }
  c.pipelines = it->second;
  c.threshold_bits = bits;
  c.has_threshold = true;
  return true;
}

void Passes::State::ApplyCmaa2(gpu::CommandList* commands, AaView& v, Target& main,
                               gpu::Extent2D extent, float exposure) {
  Cmaa2& c = v.cmaa;
  if (!c.tried) {
    c.tried = true;
    c.ready = CreateCmaa2Resources(v, main, extent);
    if (c.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: cmaa2: the {} ({}x{}, {} samples) is anti-aliased before "
                      "it's resolved, edge threshold {}, exposure {}",
                      v.name, extent.width, extent.height, int(main.samples), cmaa2_threshold,
                      exposure);
    } else {
      SBX_LOG_ERROR("renderer: cmaa2: couldn't create the {}'s resources; off there",
                    v.name);
    }
  }
  if (!c.ready || extent.width != c.extent.width || extent.height != c.extent.height ||
      !UseCmaa2Threshold(c)) {
    return;
  }
  const uint32_t w = extent.width, h = extent.height;
  EndRendering(commands);

  DrawAaInput(commands, v, main, c.input, c.input_layout, extent, exposure);
  aa_before = &c.input;
  Transition(commands, c.input.image, gpu::kAspectColor, c.input_layout, gpu::Layout::kCopySource);
  Transition(commands, c.output.image, gpu::kAspectColor, c.output_layout, gpu::Layout::kCopyDest);
  gpu::TextureCopy copy;
  copy.src = copy.dst = {gpu::kAspectColor, 0, 0, 1};
  copy.extent = {w, h, 1};
  commands->CopyTexture(c.input.image, gpu::Layout::kCopySource, c.output.image,
                        gpu::Layout::kCopyDest, {&copy, 1});
  if (!c.control_cleared) {  // the kernels clear its counters after that
    commands->FillBuffer(c.buffers[3], 0, UINT64_MAX, 0);
    c.control_cleared = true;
  }
  Transition(commands, c.input.image, gpu::kAspectColor, c.input_layout, gpu::Layout::kShaderRead);
  Transition(commands, c.output.image, gpu::kAspectColor, c.output_layout, gpu::Layout::kGeneral);
  Transition(commands, c.edges.image, gpu::kAspectColor, c.edges_layout, gpu::Layout::kGeneral);
  Transition(commands, c.heads.image, gpu::kAspectColor, c.heads_layout, gpu::Layout::kGeneral);
  // Between kernels: their writes (buffers and images) visible to the next
  // one's reads, and to the indirect dispatches' arguments.
  auto barrier = [&] {
    commands->Barrier(gpu::kSyncComputeShader | gpu::kSyncTransfer,
                      gpu::kSyncComputeShader | gpu::kSyncDrawIndirect, {},
                      gpu::kAccessShaderWrite | gpu::kAccessTransferWrite,
                      gpu::kAccessShaderRead | gpu::kAccessShaderWrite | gpu::kAccessIndirectRead);
  };
  commands->BindSets(gpu::BindPoint::kCompute, c.layout, 0, {&c.set, 1});
  // Edges: 16x16 threads of 2x2 pixels a group, the outer ring overlapping
  // the next group's (CMAA2_CS_OUTPUT_KERNEL_SIZE 14).
  constexpr uint32_t kEdgesPixelsPerGroup = (16 - 2) * 2;
  commands->BindPipeline(c.pipelines[0]);
  commands->Dispatch((w + kEdgesPixelsPerGroup - 1) / kEdgesPixelsPerGroup,
                     (h + kEdgesPixelsPerGroup - 1) / kEdgesPixelsPerGroup, 1);
  barrier();
  commands->BindPipeline(c.pipelines[1]);
  commands->Dispatch(2, 1, 1);  // the candidates' dispatch
  barrier();
  commands->BindPipeline(c.pipelines[2]);
  commands->DispatchIndirect(c.buffers[4], 0);
  barrier();
  commands->BindPipeline(c.pipelines[1]);
  commands->Dispatch(1, 2, 1);  // the apply's dispatch (and counters cleared)
  barrier();
  commands->BindPipeline(c.pipelines[3]);
  commands->DispatchIndirect(c.buffers[4], 0);

  // Transition's barriers wait for all commands.
  Transition(commands, c.output.image, gpu::kAspectColor, c.output_layout,
             gpu::Layout::kShaderRead);
  DrawIntoMainView(commands, main, extent, v.shared.out_pipeline, c.copy_set, &exposure,
                   sizeof(exposure));
}

bool Passes::State::CreateFxaaResources(AaView& v, const Target& main, gpu::Extent2D extent) {
  Fxaa& f = v.fxaa;
  f.extent = extent;
  if (!CreateAaShared(v, main) || !CreateImage(f.input, gpu::TextureType::k2D, gpu::ViewType::k2D,
                                               main.format, {extent.width, extent.height, 1}, 1,
                                               gpu::kTextureSampled | gpu::kTextureColorTarget,
                                               gpu::kAspectColor, 0, gpu::SampleCount::k1)) {
    return false;
  }
  gpu::SamplerDesc sampler_info;
  sampler_info.mag = sampler_info.min = gpu::Filter::kLinear;
  sampler_info.address_u = sampler_info.address_v = sampler_info.address_w =
      gpu::AddressMode::kClampToEdge;
  f.sampler = gpu_device->CreateSampler(sampler_info);
  if (!f.sampler) {
    return false;
  }
  f.pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 1}});
  if (!f.pool) {
    return false;
  }
  f.set = gpu_device->AllocateSet(f.pool, resolve_set_layout);
  if (!f.set) {
    return false;
  }
  Write(
      {TextureWrite(f.set, 0, f.input.view, gpu::BindingType::kCombinedTextureSampler, f.sampler)});
  f.pixel = MakeShader(gpu::kStagePixel, k_fxaa_frag, sizeof(k_fxaa_frag));
  if (!f.pixel) {
    return false;
  }
  // The resolve's layout: its 20 bytes of push constants hold FXAA's texel size.
  f.pipeline = MakeFullscreenPipeline(f.pixel, resolve_layout, main.format, main.samples);
  return f.pipeline != nullptr;
}

void Passes::State::ApplyFxaa(gpu::CommandList* commands, AaView& v, Target& main,
                              gpu::Extent2D extent, float exposure) {
  Fxaa& f = v.fxaa;
  if (!f.tried) {
    f.tried = true;
    f.ready = CreateFxaaResources(v, main, extent);
    if (f.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: fxaa: the {} ({}x{}, {} samples) is anti-aliased before "
                      "it's resolved, exposure {}",
                      v.name, extent.width, extent.height, int(main.samples), exposure);
    } else {
      SBX_LOG_ERROR("renderer: fxaa: couldn't create the {}'s resources; off there",
                    v.name);
    }
  }
  if (!f.ready || extent.width != f.extent.width || extent.height != f.extent.height) {
    return;
  }
  EndRendering(commands);
  DrawAaInput(commands, v, main, f.input, f.input_layout, extent, exposure);
  if (!aa_before) {
    aa_before = &f.input;
  }
  struct {
    float texel[2];
    int32_t debug;
    float exposure;
  } constants{{1.0f / float(extent.width), 1.0f / float(extent.height)}, 0, exposure};
  DrawIntoMainView(commands, main, extent, f.pipeline, f.set, &constants, sizeof(constants));
}

void Passes::State::ApplyAntiAliasing(gpu::CommandList* commands, AaView& v, Target& main,
                                      gpu::Extent2D extent, float exposure) {
  aa_before = nullptr;
  if (cmaa2) {
    ApplyCmaa2(commands, v, main, extent, exposure);
  }
  if (fxaa) {
    ApplyFxaa(commands, v, main, extent, exposure);
  }
  if (!aa_debug) {
    return;
  }
  if (aa_before) {
    // Its layout: CMAA2's or FXAA's, whichever input it is.
    gpu::Layout* layout =
        aa_before == &v.cmaa.input ? &v.cmaa.input_layout : &v.fxaa.input_layout;
    MakeAaMask(commands, aa_before, layout, extent, extent, true, main, extent, exposure);
  } else if (main.samples != gpu::SampleCount::k1) {
    MakeAaMask(commands, nullptr, nullptr, {}, {}, false, main, extent, exposure);
  }
}

// The temporal anti-aliasing and upscaling (--anti_aliasing=dlaa, fsr or
// xess, or a --render_scale other than 100) on the race view at
// kXeGtaoRaceResolve and on the garage's view before its first tile is
// resolved, from its color, the depth and motion (built just before) and
// this frame's jitter. The view is drawn into render-size targets (any MSAA
// resolved first); the upscaler writes the full-size target, which the
// resolve and the rest of the frame then take (`upscaled`). Above 100% it
// runs at the render size and its output is scaled down into the full-size
// target.
Target* Passes::State::ApplyUpscaler(gpu::CommandList* commands, uint8_t* base,
                                     uint32_t color_object, Target& main, ViewKind view) {
  upscaled = true;
  if (!main.render_res) {
    return &main;  // the frame it was turned on in
  }
  Target* full = GetTarget(commands, base, color_object, false);
  if (!full || full == &main) {
    return &main;
  }
  if (!upscaler_tried) {
    upscaler_tried = true;
    upscaler = CreateUpscaler(upscaler_kind, gpu_device);
    if (upscaler) {
      SBX_LOG_INFO("renderer: upscaler: {} on the race and garage views", upscaler->name());
    } else {
      SBX_LOG_WARN("renderer: upscaler: {} isn't available (see the lines before); the views "
                   "drawn without anti-aliasing",
                   UpscalerName(upscaler_kind));
    }
  }
  const bool race = view == kRaceView;
  // The drawn parts.
  auto drawn = [&](const Target& t) { return race ? MainViewDrawn(t) : t.extent; };
  const gpu::Extent2D extent = drawn(main), output_extent = drawn(*full);
  EndRendering(commands);

  // One sample: the view itself, or its MSAA resolved into upscale_input.
  Image* input = &main.image;
  gpu::Layout* input_layout = &main.layout;
  if (main.samples != gpu::SampleCount::k1) {
    if (!MakeUpscaleImage(upscale_input, upscale_input_layout, upscale_input_extent,
                          upscale_input_format, main.extent, main.format)) {
      return full;
    }
    Transition(commands, main.image.image, gpu::kAspectColor, main.layout,
               gpu::Layout::kCopySource);
    Transition(commands, upscale_input.image, gpu::kAspectColor, upscale_input_layout,
               gpu::Layout::kCopyDest);
    gpu::TextureCopy region;
    region.src = region.dst = {gpu::kAspectColor, 0, 0, 1};
    region.extent = {extent.width, extent.height, 1};
    commands->ResolveTexture(main.image.image, gpu::Layout::kCopySource, upscale_input.image,
                             gpu::Layout::kCopyDest, region.src, region.dst, region.src_offset,
                             region.dst_offset, region.extent);
    input = &upscale_input;
    input_layout = &upscale_input_layout;
  }
  // `from` (its drawn part `size`) stretched into the full-size target.
  auto stretch = [&](Image& from, gpu::Layout& from_layout, gpu::Extent2D size) {
    Transition(commands, from.image, gpu::kAspectColor, from_layout, gpu::Layout::kCopySource);
    Transition(commands, full->image.image, gpu::kAspectColor, full->layout,
               gpu::Layout::kCopyDest);
    gpu::TextureBlit blit;
    blit.src_offsets[1] = {int32_t(size.width), int32_t(size.height), 1};
    blit.dst_offsets[1] = {int32_t(output_extent.width), int32_t(output_extent.height), 1};
    commands->BlitTexture(from.image, gpu::Layout::kCopySource, full->image.image,
                          gpu::Layout::kCopyDest, {&blit, 1}, gpu::Filter::kLinear);
  };
  auto finish = [&] {
    recorded.valid = false;
    if (aa_debug) {
      MakeAaMask(commands, input, input_layout,
                 input == &upscale_input ? upscale_input_extent : main.extent, extent, false,
                 *full, output_extent, race ? 0.125f : 1.0f);
    }
    return full;
  };

  const DepthMotion& g = depth_motions[view];
  const char* skip = !upscaler                                   ? nullptr
                     : !g.ready || g.built_frame != frame_serial ? "no depth and motion"
                     : g.extent.width != extent.width || g.extent.height != extent.height
                         ? "the depth and motion's size differs"
                         : nullptr;
  if (!upscaler || skip) {
    if (skip && !logged_upscale_skip) {
      logged_upscale_skip = true;
      SBX_LOG_WARN("renderer: upscaler: a {} frame skipped: {} (logged once)", kViewNames[view],
                   skip);
    }
    stretch(*input, *input_layout, extent);
    return finish();
  }
  // Up to 100%: into the full-size target. Above: into upscale_output at the
  // render size, then scaled down.
  const bool supersampled = upscale_ratio > 1.0f;
  UpscalerFrame::Resource output;
  if (supersampled) {
    if (!MakeUpscaleImage(upscale_output, upscale_output_layout, upscale_extent,
                          upscale_output_format, extent, main.format)) {
      stretch(*input, *input_layout, extent);
      return finish();
    }
    Transition(commands, upscale_output.image, gpu::kAspectColor, upscale_output_layout,
               gpu::Layout::kGeneral);
    output = {upscale_output.image, upscale_output.view, main.format, upscale_extent};
  } else {
    Transition(commands, full->image.image, gpu::kAspectColor, full->layout,
               gpu::Layout::kGeneral);
    output = {full->image.image, full->image.view, full->format, full->extent};
  }
  Transition(commands, input->image, gpu::kAspectColor, *input_layout,
             gpu::Layout::kShaderRead);
  UpscalerFrame f;
  f.color = {input->image, input->view, main.format, main.extent};
  f.depth = {g.upscale_depth.image, g.upscale_depth.view, gpu::Format::kR32Float, g.extent};
  f.motion = {g.velocity.image, g.velocity.view, gpu::Format::kR16G16Float, g.extent};
  f.output = output;
  f.render = extent;
  f.output_extent = supersampled ? extent : output_extent;
  f.quality = supersampled ? 0 : upscale_quality;
  f.jitter[0] = jittered ? jitter[0] : 0.0f;
  f.jitter[1] = jittered ? jitter[1] : 0.0f;
  // The motion is now minus last frame in UV; the upscalers take last frame
  // minus now in render pixels.
  f.motion_scale[0] = -float(extent.width);
  f.motion_scale[1] = -float(extent.height);
  f.reset = CameraCutFrame();
  // The game's depth is reversed (greater tests): near is 1.
  f.depth_inverted = true;
  // The camera (FSR): row-vector projection, depth = A + B / z.
  if (const ViewCamera camera = CameraOf(view); camera.projection) {
    const float* p = camera.projection;
    if (p[5] != 0.0f) {
      f.fov_y = 2.0f * std::atan(1.0f / std::fabs(p[5]));
    }
    if (p[11] != 0.0f) {
      const float a = p[10] / p[11], b = p[14] / p[11];
      const float at_one = a != 1.0f ? std::fabs(b / (1.0f - a)) : INFINITY;
      const float at_zero = a != 0.0f ? std::fabs(b / a) : INFINITY;
      f.camera_near = std::max(std::min(at_one, at_zero), 1e-4f);
      f.camera_far = std::max(at_one, at_zero);
    }
  }
  f.frame_ms = frame_ms;
  if (!upscaler->Evaluate(commands, f)) {
    stretch(*input, *input_layout, extent);  // (logged by the upscaler)
    return finish();
  }
  upscaled_frame = frame_serial;
  if (supersampled) {
    // A linear blit: a box filter at 200%.
    stretch(upscale_output, upscale_output_layout, extent);
  }
  return finish();
}

bool Passes::State::CreateAaDebugResources() {
  AaDebug& d = aa_debug_state;
  d.diff_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
                         {1, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel}});
  if (!d.diff_set_layout) {
    return false;
  }
  d.diff_layout = MakePipelineLayout({d.diff_set_layout}, {gpu::kStagePixel, 0, 20});
  // aa_debug_show.frag's constants: 20 bytes (D3D12 refuses a pipeline whose
  // shader reads past its layout's root constants).
  d.show_layout = MakePipelineLayout({resolve_set_layout}, {gpu::kStagePixel, 0, 20});
  d.diff_pixel = MakeShader(gpu::kStagePixel, k_aa_debug_frag, sizeof(k_aa_debug_frag));
  d.ms_pixel = MakeShader(gpu::kStagePixel, k_aa_debug_ms_frag, sizeof(k_aa_debug_ms_frag));
  d.show_pixel =
      MakeShader(gpu::kStagePixel, k_aa_debug_show_frag, sizeof(k_aa_debug_show_frag));
  gpu::SamplerDesc linear;
  linear.mag = linear.min = gpu::Filter::kLinear;
  linear.address_u = linear.address_v = linear.address_w = gpu::AddressMode::kClampToEdge;
  d.linear = gpu_device->CreateSampler(linear);
  if (!d.diff_layout || !d.show_layout || !d.diff_pixel || !d.ms_pixel || !d.show_pixel ||
      !d.linear) {
    return false;
  }
  d.diff = MakeFullscreenPipeline(d.diff_pixel, d.diff_layout, gpu::Format::kR16Float,
                                  gpu::SampleCount::k1);
  d.ms = MakeFullscreenPipeline(d.ms_pixel, d.diff_layout, gpu::Format::kR16Float,
                                gpu::SampleCount::k1);
  if (!d.diff || !d.ms) {
    return false;
  }
  d.pools.resize(frames_in_flight);
  d.pool_frames.assign(frames_in_flight, ~0ull);
  for (gpu::BindingPool*& pool : d.pools) {
    pool = MakePool(8, {{gpu::BindingType::kCombinedTextureSampler, 16}});
    if (!pool) {
      return false;
    }
  }
  return true;
}

void Passes::State::MakeAaMask(gpu::CommandList* commands, Image* before,
                               gpu::Layout* before_layout, gpu::Extent2D before_size,
                               gpu::Extent2D before_extent, bool before_toned, Target& target,
                               gpu::Extent2D extent, float exposure) {
  AaDebug& d = aa_debug_state;
  if (!d.tried) {
    d.tried = true;
    d.ready = CreateAaDebugResources();
    if (!d.ready) {
      SBX_LOG_ERROR("renderer: aa_debug: couldn't make its resources; off");
    }
  }
  // Before against after reads `target` as one sample.
  if (!d.ready || !extent.width || !extent.height ||
      (before && target.samples != gpu::SampleCount::k1)) {
    return;
  }
  EndRendering(commands);
  if (!d.mask.image || d.extent.width != extent.width || d.extent.height != extent.height) {
    if (d.mask.image) {
      gpu_device->WaitIdle();
      FreeImage(d.mask);
    }
    d.extent = extent;
    d.layout = gpu::Layout::kUndefined;
    if (!CreateImage(d.mask, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR16Float,
                     {extent.width, extent.height, 1}, 1,
                     gpu::kTextureSampled | gpu::kTextureColorTarget, gpu::kAspectColor)) {
      d.mask = {};
      d.extent = {};
      return;
    }
  }
  gpu::BindingPool* pool = d.pools[frame];
  if (d.pool_frames[frame] != frame_serial) {
    gpu_device->ResetPool(pool);
    d.pool_frames[frame] = frame_serial;
  }
  const bool ms = !before;
  gpu::BindingSet* set = gpu_device->AllocateSet(pool, d.diff_set_layout);
  if (!set) {
    return;
  }
  Transition(commands, target.image.image, gpu::kAspectColor, target.layout,
             gpu::Layout::kShaderRead);
  struct {
    float before_scale[2];
    float exposure;
    int32_t before_toned;
    float pad;
  } constants{{0.0f, 0.0f}, exposure, before_toned ? 1 : 0, 0.0f};
  if (ms) {
    // The MS variant reads binding 0 only; binding 1 gets the same view.
    Write({CombinedWrite(set, 0, target.image.view, resolve_sampler),
           CombinedWrite(set, 1, target.image.view, resolve_sampler)});
  } else {
    Transition(commands, before->image, gpu::kAspectColor, *before_layout,
               gpu::Layout::kShaderRead);
    constants.before_scale[0] =
        float(before_extent.width) / (float(extent.width) * float(before_size.width));
    constants.before_scale[1] =
        float(before_extent.height) / (float(extent.height) * float(before_size.height));
    Write({CombinedWrite(set, 0, before->view, d.linear),
           CombinedWrite(set, 1, target.image.view, resolve_sampler)});
  }
  Transition(commands, d.mask.image, gpu::kAspectColor, d.layout, gpu::Layout::kColorTarget);
  gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = d.mask.view;
  info.colors[0].load = gpu::LoadOp::kDontCare;
  commands->BeginRendering(info);
  commands->SetViewport({0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f});
  commands->SetScissor(area);
  commands->BindPipeline(ms ? d.ms : d.diff);
  commands->BindSets(gpu::BindPoint::kGraphics, d.diff_layout, 0, {&set, 1});
  commands->PushConstants(d.diff_layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, d.mask.image, gpu::kAspectColor, d.layout, gpu::Layout::kShaderRead);
  d.mask_frame = frame_serial;
}

void Passes::State::ShowAaDebug(gpu::CommandList* commands, Target& target,
                                gpu::Extent2D extent) {
  AaDebug& d = aa_debug_state;
  if (!aa_debug || !d.ready || d.mask_frame != frame_serial || d.shown_frame == frame_serial ||
      !extent.width || !extent.height) {
    return;
  }
  gpu::Pipeline*& pipeline = d.show[{target.format, target.samples}];
  if (!pipeline) {
    gpu::BlendState blend;
    blend.enable = true;
    blend.src_color = gpu::BlendFactor::kSrcAlpha;
    blend.dst_color = gpu::BlendFactor::kOneMinusSrcAlpha;
    blend.src_alpha = gpu::BlendFactor::kZero;
    blend.dst_alpha = gpu::BlendFactor::kOne;
    pipeline = MakeFullscreenPipeline(d.show_pixel, d.show_layout, target.format,
                                      target.samples, 1, nullptr, &blend);
    if (!pipeline) {
      return;
    }
  }
  gpu::BindingSet* set = gpu_device->AllocateSet(d.pools[frame], resolve_set_layout);
  if (!set) {
    return;
  }
  d.shown_frame = frame_serial;
  Write({CombinedWrite(set, 0, d.mask.view, d.linear)});
  struct {
    float texel[2];
    float gain;
    float pad[2];
  } constants{{1.0f / float(extent.width), 1.0f / float(extent.height)}, 6.0f, {}};
  DrawIntoMainView(commands, target, extent, pipeline, set, &constants, sizeof(constants),
                   d.show_layout);
}

// A render-size image for the upscaler (made again when its size or format
// changes); false (logged) if it can't be made.
bool Passes::State::MakeUpscaleImage(Image& image, gpu::Layout& layout, gpu::Extent2D& made,
                                     gpu::Format& made_format, gpu::Extent2D extent,
                                     gpu::Format format) {
  if (image.image && made.width == extent.width && made.height == extent.height &&
      made_format == format) {
    return true;
  }
  if (image.image) {
    gpu_device->WaitIdle();
    FreeImage(image);
  }
  made = extent;
  made_format = format;
  layout = gpu::Layout::kUndefined;
  if (!CreateImage(image, gpu::TextureType::k2D, gpu::ViewType::k2D, format,
                   {extent.width, extent.height, 1}, 1,
                   gpu::kTextureStorage | gpu::kTextureSampled | gpu::kTextureCopySource |
                       gpu::kTextureCopyDest,
                   gpu::kAspectColor)) {
    SBX_LOG_ERROR("renderer: upscaler: couldn't make a {}x{} image", extent.width,
                  extent.height);
    image = {};
    return false;
  }
  return true;
}

// The upscaler changed between DLSS, FSR and XeSS: the next view upscaled
// makes the new one.
void Passes::State::SetUpscalerKind(UpscalerKind kind) {
  if (kind == upscaler_kind) {
    return;
  }
  upscaler_kind = kind;
  if (upscaler) {
    gpu_device->WaitIdle();
    upscaler.reset();
  }
  upscaler_tried = false;
  logged_upscale_skip = false;
}

bool Passes::State::CreateFinalPasses(FinalPasses& f, const Target& main, gpu::Extent2D extent) {
  f.extent = extent;
  constexpr uint32_t kUsage =
      gpu::kTextureSampled | gpu::kTextureColorTarget | gpu::kTextureCopyDest;
  if (!CreateImage(f.input, gpu::TextureType::k2D, gpu::ViewType::k2D, main.format,
                   {extent.width, extent.height, 1}, 1, kUsage, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1) ||
      !CreateImage(f.toned, gpu::TextureType::k2D, gpu::ViewType::k2D, main.format,
                   {extent.width, extent.height, 1}, 1, kUsage, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1)) {
    return false;
  }
  f.exposure = MakeBuffer(16, gpu::kBufferStorage | gpu::kBufferCopyDest);
  if (!f.exposure) {
    return false;
  }
  f.tone_set_layout = MakeBindingLayout(
      {{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
       {1, gpu::BindingType::kStorageBuffer, 1, gpu::kStagePixel, true}});
  f.exposure_set_layout = MakeBindingLayout(
      {{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStageCompute},
       {1, gpu::BindingType::kStorageBuffer, 1, gpu::kStageCompute}});
  if (!f.tone_set_layout || !f.exposure_set_layout) {
    return false;
  }
  f.tone_layout = MakePipelineLayout({f.tone_set_layout}, {gpu::kStagePixel, 0, 16});
  f.exposure_layout = MakePipelineLayout({f.exposure_set_layout}, {gpu::kStageCompute, 0, 48});
  f.pool = MakePool(4, {{gpu::BindingType::kCombinedTextureSampler, 4},
                        {gpu::BindingType::kStorageBuffer, 2}});
  if (!f.tone_layout || !f.exposure_layout || !f.pool) {
    return false;
  }
  f.cas_input_set = gpu_device->AllocateSet(f.pool, resolve_set_layout);
  f.cas_toned_set = gpu_device->AllocateSet(f.pool, resolve_set_layout);
  f.tone_set = gpu_device->AllocateSet(f.pool, f.tone_set_layout);
  f.exposure_set = gpu_device->AllocateSet(f.pool, f.exposure_set_layout);
  if (!f.cas_input_set || !f.cas_toned_set || !f.tone_set || !f.exposure_set) {
    return false;
  }
  Write({CombinedWrite(f.cas_input_set, 0, f.input.view, resolve_sampler),
         CombinedWrite(f.cas_toned_set, 0, f.toned.view, resolve_sampler),
         CombinedWrite(f.tone_set, 0, f.input.view, resolve_sampler),
         BufferWrite(f.tone_set, 1, f.exposure),
         CombinedWrite(f.exposure_set, 0, f.input.view, resolve_sampler),
         BufferWrite(f.exposure_set, 1, f.exposure)});
  gpu::Shader* cas_pixel = MakeShader(gpu::kStagePixel, k_cas_frag, sizeof(k_cas_frag));
  gpu::Shader* tone_pixel =
      MakeShader(gpu::kStagePixel, k_tone_mapping_frag, sizeof(k_tone_mapping_frag));
  gpu::Shader* exposure = MakeShader(gpu::kStageCompute, k_exposure_comp, sizeof(k_exposure_comp));
  if (!cas_pixel || !tone_pixel || !exposure) {
    return false;
  }
  // The resolve's layout: its push constants hold CAS's origin, peak and scales.
  f.cas_pipeline = MakeFullscreenPipeline(cas_pixel, resolve_layout, main.format, main.samples);
  f.tone_into_view = MakeFullscreenPipeline(tone_pixel, f.tone_layout, main.format, main.samples);
  f.tone_into_toned =
      MakeFullscreenPipeline(tone_pixel, f.tone_layout, main.format, gpu::SampleCount::k1);
  f.exposure_pipeline = MakeCompute(exposure, f.exposure_layout);
  gpu_device->Destroy(exposure);
  return f.cas_pipeline && f.tone_into_view && f.tone_into_toned && f.exposure_pipeline;
}

void Passes::State::ApplyFinalPasses(gpu::CommandList* commands, FinalPasses& f, Target& main,
                                     gpu::Extent2D extent, float input_scale) {
  const bool cas = SBX_GET(cas);
  const bool tone = tone_mapping;
  if (!cas && !tone) {
    return;
  }
  if (!f.tried) {
    f.tried = true;
    f.ready = CreateFinalPasses(f, main, extent);
    if (f.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: tone mapping and CAS on the {} ({}x{}, {} samples)",
                      &f == &final_passes ? "race view" : "menu view", extent.width,
                      extent.height, int(main.samples));
    } else {
      SBX_LOG_ERROR("renderer: couldn't create the tone mapping and CAS passes; off");
    }
  }
  if (!f.ready || extent.width != f.extent.width || extent.height != f.extent.height) {
    return;
  }
  EndRendering(commands);
  // The view into `input`.
  Transition(commands, main.image.image, gpu::kAspectColor, main.layout, gpu::Layout::kCopySource);
  Transition(commands, f.input.image, gpu::kAspectColor, f.input_layout, gpu::Layout::kCopyDest);
  gpu::TextureCopy copy;
  copy.src = {gpu::kAspectColor, 0, 0, 1};
  copy.dst = {gpu::kAspectColor, 0, 0, 1};
  copy.extent = {extent.width, extent.height, 1};
  if (main.samples == gpu::SampleCount::k1) {
    commands->CopyTexture(main.image.image, gpu::Layout::kCopySource, f.input.image,
                          gpu::Layout::kCopyDest, {&copy, 1});
  } else {
    commands->ResolveTexture(main.image.image, gpu::Layout::kCopySource, f.input.image,
                             gpu::Layout::kCopyDest, copy.src, copy.dst, copy.src_offset,
                             copy.dst_offset, copy.extent);
  }
  Transition(commands, f.input.image, gpu::kAspectColor, f.input_layout, gpu::Layout::kShaderRead);
  const gpu::Rect2D area{{0, 0}, extent};
  const gpu::Viewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
  if (tone) {
    if (!f.exposure_cleared) {
      const float initial[4] = {1.0f, 0.0f, 0.0f, 0.0f};  // exposure 1, no frames yet
      commands->UpdateBuffer(f.exposure, 0, sizeof(initial), initial);
      commands->Barrier(gpu::kSyncTransfer, gpu::kSyncComputeShader | gpu::kSyncPixelShader, {},
                        gpu::kAccessTransferWrite, gpu::kAccessShaderRead | gpu::kAccessShaderWrite);
      f.exposure_cleared = true;
    }
    const bool use_auto = SBX_GET(auto_exposure);
    if (use_auto) {
      const auto now = std::chrono::steady_clock::now();
      float dt = f.last_exposure.time_since_epoch().count() == 0
                     ? 0.0f
                     : std::chrono::duration<float>(now - f.last_exposure).count();
      f.last_exposure = now;
      const float speed = float(SBX_GET(auto_exposure_speed));
      struct {
        int32_t extent[2];
        float low, high, key_log2, range, up_rate, down_rate, dt;
        int32_t snap;
        float scale, pad;
      } constants{{int32_t(extent.width), int32_t(extent.height)},
                  std::clamp(float(SBX_GET(auto_exposure_low)), 0.0f, 1.0f),
                  std::clamp(float(SBX_GET(auto_exposure_high)), 0.0f, 1.0f),
                  std::log2(std::max(float(SBX_GET(auto_exposure_key)), 1e-4f)),
                  std::max(float(SBX_GET(auto_exposure_range)), 0.0f),
                  speed,
                  speed * 0.5f,
                  std::min(dt, 0.25f),
                  CameraCutFrame() || dt == 0.0f ? 1 : 0,
                  input_scale,
                  0.0f};
      static_assert(sizeof(constants) == 48);
      commands->BindPipeline(f.exposure_pipeline);
      commands->BindSets(gpu::BindPoint::kCompute, f.exposure_layout, 0, {&f.exposure_set, 1});
      commands->PushConstants(f.exposure_layout, gpu::kStageCompute, 0, sizeof(constants),
                              &constants);
      commands->Dispatch(1, 1, 1);
      commands->Barrier(gpu::kSyncComputeShader, gpu::kSyncPixelShader, {},
                        gpu::kAccessShaderWrite, gpu::kAccessShaderRead);
    } else {
      f.last_exposure = {};
    }
    // Into `toned` (the game's values) when CAS follows, else straight back
    // into the view (its stored values).
    struct {
      float exposure;
      int32_t use_auto;
      float input_scale, output_scale;
    } constants{std::exp2(float(SBX_GET(tone_mapping_exposure))), use_auto ? 1 : 0, input_scale,
                cas ? 1.0f : 1.0f / input_scale};
    gpu::RenderingDesc info;
    info.area = area;
    info.color_count = 1;
    if (cas) {
      Transition(commands, f.toned.image, gpu::kAspectColor, f.toned_layout,
                 gpu::Layout::kColorTarget);
      info.colors[0].view = f.toned.view;
      info.colors[0].load = gpu::LoadOp::kDontCare;
    } else {
      Transition(commands, main.image.image, gpu::kAspectColor, main.layout,
                 gpu::Layout::kColorTarget);
      info.colors[0].view = main.image.view;
      info.colors[0].load = gpu::LoadOp::kLoad;
    }
    commands->BeginRendering(info);
    commands->SetViewport(viewport);
    commands->SetScissor(area);
    commands->BindPipeline(cas ? f.tone_into_toned : f.tone_into_view);
    commands->BindSets(gpu::BindPoint::kGraphics, f.tone_layout, 0, {&f.tone_set, 1});
    commands->PushConstants(f.tone_layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
    commands->Draw(3, 1, 0, 0);
    commands->EndRendering();
    recorded.valid = false;
    if (cas) {
      Transition(commands, f.toned.image, gpu::kAspectColor, f.toned_layout,
                 gpu::Layout::kShaderRead);
    }
  }
  if (cas) {
    // CasSetup's const1.x.
    const float sharpness = std::clamp(float(SBX_GET(cas_sharpness)), 0.0f, 1.0f);
    struct {
      int32_t origin[2];
      float peak;
      float input_scale, output_scale;
    } constants{{0, 0}, -1.0f / (8.0f + (5.0f - 8.0f) * sharpness), tone ? 1.0f : input_scale,
                1.0f / input_scale};
    DrawIntoMainView(commands, main, extent, f.cas_pipeline,
                     tone ? f.cas_toned_set : f.cas_input_set, &constants, sizeof(constants));
  }
  if (hdr.on && tone) {
    ApplyHdrScene(commands, f, main, extent, input_scale);
  }
}

void Passes::State::FreeFinalPasses(FinalPasses& f) {
  for (Image* image : {&f.input, &f.toned, &f.scene, &f.sdr}) {
    FreeImage(*image);
  }
  FreeBuffer(f.exposure);
  for (gpu::Pipeline** pipeline : {&f.cas_pipeline, &f.tone_into_view, &f.tone_into_toned,
                                   &f.exposure_pipeline, &f.hdr_tone}) {
    gpu::DestroyAndClear(gpu_device, *pipeline);
  }
  gpu::DestroyAndClear(gpu_device, f.pool);
  gpu::DestroyAndClear(gpu_device, f.hdr_pool);
  gpu::DestroyAndClear(gpu_device, f.tone_layout);
  gpu::DestroyAndClear(gpu_device, f.exposure_layout);
  gpu::DestroyAndClear(gpu_device, f.hdr_tone_layout);
  gpu::DestroyAndClear(gpu_device, f.tone_set_layout);
  gpu::DestroyAndClear(gpu_device, f.exposure_set_layout);
  if (hdr.scene == &f) {
    hdr.scene = nullptr;
  }
  f = FinalPasses{};
}

bool Passes::State::CreateHdrShared() {
  Hdr& h = hdr;
  gpu::SamplerDesc linear;
  linear.mag = linear.min = gpu::Filter::kLinear;
  linear.address_u = linear.address_v = linear.address_w = gpu::AddressMode::kClampToEdge;
  h.linear = gpu_device->CreateSampler(linear);
  h.gain_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
                         {1, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
                         {2, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel}});
  if (!h.linear || !h.gain_set_layout) {
    return false;
  }
  h.gain_layout_ = MakePipelineLayout({h.gain_set_layout}, {gpu::kStagePixel, 0, 16});
  gpu::Shader* gain = MakeShader(gpu::kStagePixel, k_hdr_gain_frag, sizeof(k_hdr_gain_frag));
  h.tone_pixel = MakeShader(gpu::kStagePixel, k_hdr_tone_frag, sizeof(k_hdr_tone_frag));
  if (!h.gain_layout_ || !gain || !h.tone_pixel) {
    return false;
  }
  h.gain_pipeline = MakeFullscreenPipeline(gain, h.gain_layout_,
                                           gpu::Format::kR16G16B16A16Float, gpu::SampleCount::k1);
  return h.gain_pipeline != nullptr;
}

bool Passes::State::CreateHdrScene(FinalPasses& f, gpu::Extent2D extent) {
  Hdr& h = hdr;
  if (!h.shared_tried) {
    h.shared_tried = true;
    h.shared_ready = CreateHdrShared();
  }
  if (!h.shared_ready) {
    return false;
  }
  constexpr uint32_t kUsage =
      gpu::kTextureSampled | gpu::kTextureColorTarget | gpu::kTextureCopyDest;
  if (!CreateImage(f.scene, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR16G16B16A16Float, {extent.width, extent.height, 1}, 1, kUsage,
                   gpu::kAspectColor, 0, gpu::SampleCount::k1) ||
      !CreateImage(f.sdr, gpu::TextureType::k2D, gpu::ViewType::k2D, f.sdr_format,
                   {extent.width, extent.height, 1}, 1, kUsage, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1)) {
    return false;
  }
  f.hdr_tone_layout = MakePipelineLayout({f.tone_set_layout}, {gpu::kStagePixel, 0, 32});
  f.hdr_pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 3}});
  if (!f.hdr_tone_layout || !f.hdr_pool) {
    return false;
  }
  f.gain_set = gpu_device->AllocateSet(f.hdr_pool, h.gain_set_layout);
  if (!f.gain_set) {
    return false;
  }
  Write({CombinedWrite(f.gain_set, 0, shown.view, resolve_sampler),
         CombinedWrite(f.gain_set, 1, f.sdr.view, h.linear),
         CombinedWrite(f.gain_set, 2, f.scene.view, h.linear)});
  f.hdr_tone = MakeFullscreenPipeline(h.tone_pixel, f.hdr_tone_layout,
                                      gpu::Format::kR16G16B16A16Float, gpu::SampleCount::k1);
  return f.hdr_tone != nullptr;
}

void Passes::State::ApplyHdrScene(gpu::CommandList* commands, FinalPasses& f, Target& main,
                                  gpu::Extent2D extent, float input_scale) {
  if (!f.hdr_tried) {
    f.hdr_tried = true;
    f.sdr_format = main.format;
    f.hdr_ready = CreateHdrScene(f, extent);
    if (!f.hdr_ready) {
      SBX_LOG_ERROR("renderer: hdr: couldn't make the scene's resources; the 3D view at paper "
                    "white");
    }
  }
  if (!f.hdr_ready || main.format != f.sdr_format) {
    return;
  }
  EndRendering(commands);
  // The SDR result (after the tone mapping and CAS) into `sdr`.
  Transition(commands, main.image.image, gpu::kAspectColor, main.layout, gpu::Layout::kCopySource);
  Transition(commands, f.sdr.image, gpu::kAspectColor, f.sdr_layout, gpu::Layout::kCopyDest);
  gpu::TextureCopy copy;
  copy.src = copy.dst = {gpu::kAspectColor, 0, 0, 1};
  copy.extent = {extent.width, extent.height, 1};
  if (main.samples == gpu::SampleCount::k1) {
    commands->CopyTexture(main.image.image, gpu::Layout::kCopySource, f.sdr.image,
                          gpu::Layout::kCopyDest, {&copy, 1});
  } else {
    commands->ResolveTexture(main.image.image, gpu::Layout::kCopySource, f.sdr.image,
                             gpu::Layout::kCopyDest, copy.src, copy.dst, copy.src_offset,
                             copy.dst_offset, copy.extent);
  }
  Transition(commands, f.sdr.image, gpu::kAspectColor, f.sdr_layout, gpu::Layout::kShaderRead);
  f.sdr_scale = input_scale;
  // The scene (`f.input`, before the SDR tone mapping) into `scene`.
  Transition(commands, f.scene.image, gpu::kAspectColor, f.scene_layout,
             gpu::Layout::kColorTarget);
  const gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = f.scene.view;
  info.colors[0].load = gpu::LoadOp::kDontCare;
  commands->BeginRendering(info);
  commands->SetViewport({0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f});
  commands->SetScissor(area);
  struct {
    float exposure;
    int32_t use_auto;
    float paper_white, peak;
    float input_scale, pad[3];
  } constants{std::exp2(float(SBX_GET(tone_mapping_exposure))),
              SBX_GET(auto_exposure) ? 1 : 0,
              HdrPaperWhite(),
              HdrPeakNits(hdr.display_peak),
              input_scale,
              {}};
  static_assert(sizeof(constants) == 32);
  commands->BindPipeline(f.hdr_tone);
  commands->BindSets(gpu::BindPoint::kGraphics, f.hdr_tone_layout, 0, {&f.tone_set, 1});
  commands->PushConstants(f.hdr_tone_layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, f.scene.image, gpu::kAspectColor, f.scene_layout,
             gpu::Layout::kShaderRead);
  hdr.scene = &f;
  hdr.scene_frame = frame_serial;
}

bool Passes::State::CreateHdrOutput() {
  Hdr& h = hdr;
  if (!h.shared_tried) {
    h.shared_tried = true;
    h.shared_ready = CreateHdrShared();
  }
  if (!h.shared_ready) {
    return false;
  }
  constexpr uint32_t kUsage = gpu::kTextureSampled | gpu::kTextureColorTarget;
  if (!CreateImage(h.gain, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR16G16B16A16Float,
                   {shown_extent.width, shown_extent.height, 1}, 1, kUsage, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1) ||
      !CreateImage(h.out, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR16G16B16A16Float,
                   {shown_extent.width, shown_extent.height, 1}, 1,
                   kUsage | gpu::kTextureCopySource, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1)) {
    return false;
  }
  h.encode_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
                         {1, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel}});
  if (!h.encode_set_layout) {
    return false;
  }
  h.encode_layout = MakePipelineLayout({h.encode_set_layout}, {gpu::kStagePixel, 0, 16});
  h.out_pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 2}});
  if (!h.encode_layout || !h.out_pool) {
    return false;
  }
  h.encode_set = gpu_device->AllocateSet(h.out_pool, h.encode_set_layout);
  gpu::Shader* encode =
      MakeShader(gpu::kStagePixel, k_hdr_encode_frag, sizeof(k_hdr_encode_frag));
  if (!h.encode_set || !encode) {
    return false;
  }
  Write({CombinedWrite(h.encode_set, 0, shown.view, resolve_sampler),
         CombinedWrite(h.encode_set, 1, h.gain.view, resolve_sampler)});
  h.encode = MakeFullscreenPipeline(encode, h.encode_layout, gpu::Format::kR16G16B16A16Float,
                                    gpu::SampleCount::k1);
  return h.encode != nullptr;
}

// `before_gamma`: the gain (only with this frame's HDR scene); after it, the
// frame into `out`.
void Passes::State::ApplyHdrOutput(gpu::CommandList* commands, gpu::Extent2D extent,
                                   bool before_gamma) {
  Hdr& h = hdr;
  if (!h.out_tried) {
    h.out_tried = true;
    h.out_ready = CreateHdrOutput();
    if (!h.out_ready) {
      SBX_LOG_ERROR("renderer: hdr: couldn't make its resources; the frame isn't converted");
    }
  }
  const FinalPasses* scene = h.scene && h.scene_frame == frame_serial ? h.scene : nullptr;
  if (!h.out_ready || (before_gamma && !scene)) {
    return;
  }
  EndRendering(commands);
  Transition(commands, shown.image, gpu::kAspectColor, shown_layout, gpu::Layout::kShaderRead);
  Image& target = before_gamma ? h.gain : h.out;
  gpu::Layout& target_layout = before_gamma ? h.gain_layout : h.out_layout;
  Transition(commands, target.image, gpu::kAspectColor, target_layout,
             gpu::Layout::kColorTarget);
  const gpu::Rect2D area{{0, 0}, shown_extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = target.view;
  info.colors[0].load = gpu::LoadOp::kClear;  // black outside the drawn part
  commands->BeginRendering(info);
  commands->SetViewport({0.0f, 0.0f, float(shown_extent.width), float(shown_extent.height),
                         0.0f, 1.0f});
  commands->SetScissor({{0, 0}, extent});
  const float paper_white = HdrPaperWhite();
  if (before_gamma) {
    struct {
      float texel[2];
      float paper_white, sdr_scale;
    } constants{{1.0f / float(extent.width), 1.0f / float(extent.height)}, paper_white,
                scene->sdr_scale};
    commands->BindPipeline(h.gain_pipeline);
    gpu::BindingSet* set = scene->gain_set;
    commands->BindSets(gpu::BindPoint::kGraphics, h.gain_layout_, 0, {&set, 1});
    commands->PushConstants(h.gain_layout_, gpu::kStagePixel, 0, sizeof(constants), &constants);
  } else {
    struct {
      float paper_white;
      int32_t use_gain;
      float pad[2];
    } constants{paper_white, scene ? 1 : 0, {}};
    commands->BindPipeline(h.encode);
    commands->BindSets(gpu::BindPoint::kGraphics, h.encode_layout, 0, {&h.encode_set, 1});
    commands->PushConstants(h.encode_layout, gpu::kStagePixel, 0, sizeof(constants),
                            &constants);
  }
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, target.image, gpu::kAspectColor, target_layout,
             before_gamma ? gpu::Layout::kShaderRead : gpu::Layout::kCopySource);
}

bool Passes::State::CreateAaShared(AaView& v, const Target& main) {
  AaShared& a = v.shared;
  if (a.tried) {
    return a.ready;
  }
  a.tried = true;
  a.pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 1}});
  if (!a.pool) {
    return false;
  }
  a.main_set = gpu_device->AllocateSet(a.pool, resolve_set_layout);
  if (!a.main_set) {
    return false;
  }
  // The main view's target lives as long as the renderer: written once.
  Write({CombinedWrite(a.main_set, 0, main.sample_view, resolve_sampler)});
  auto module = [&](const uint32_t* code, size_t code_size, gpu::Shader*& out) {
    out = MakeShader(gpu::kStagePixel, code, code_size);
    return out != nullptr;
  };
  // The input reads the view's samples, or its one sample (--msaa=false).
  const bool multisample = main.samples != gpu::SampleCount::k1;
  if (!(multisample ? module(k_aa_in_ms_frag, sizeof(k_aa_in_ms_frag), a.in_pixel)
                    : module(k_aa_in_frag, sizeof(k_aa_in_frag), a.in_pixel)) ||
      !module(k_aa_out_frag, sizeof(k_aa_out_frag), a.out_pixel)) {
    return false;
  }
  a.in_pipeline =
      MakeFullscreenPipeline(a.in_pixel, resolve_layout, main.format, gpu::SampleCount::k1);
  a.out_pipeline = MakeFullscreenPipeline(a.out_pixel, resolve_layout, main.format, main.samples);
  a.ready = a.in_pipeline && a.out_pipeline;
  return a.ready;
}

void Passes::State::DrawAaInput(gpu::CommandList* commands, AaView& v, Target& main, Image& image,
                                gpu::Layout& layout, gpu::Extent2D extent, float exposure) {
  EndRendering(commands);
  Transition(commands, main.image.image, gpu::kAspectColor, main.layout, gpu::Layout::kShaderRead);
  Transition(commands, image.image, gpu::kAspectColor, layout, gpu::Layout::kColorTarget);
  gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = image.view;
  info.colors[0].load = gpu::LoadOp::kDontCare;
  commands->BeginRendering(info);
  gpu::Viewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(v.shared.in_pipeline);
  commands->BindSets(gpu::BindPoint::kGraphics, resolve_layout, 0, {&v.shared.main_set, 1});
  commands->PushConstants(resolve_layout, gpu::kStagePixel, 0, sizeof(exposure), &exposure);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, image.image, gpu::kAspectColor, layout, gpu::Layout::kShaderRead);
}

void Passes::State::DrawIntoMainView(gpu::CommandList* commands, Target& main, gpu::Extent2D extent,
                                     gpu::Pipeline* pipeline, gpu::BindingSet* set,
                                     const void* push, uint32_t push_size,
                                     gpu::PipelineLayout* layout) {
  if (!layout) {
    layout = resolve_layout;
  }
  EndRendering(commands);
  Transition(commands, main.image.image, gpu::kAspectColor, main.layout, gpu::Layout::kColorTarget);
  gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = main.image.view;
  info.colors[0].load = gpu::LoadOp::kLoad;
  commands->BeginRendering(info);
  gpu::Viewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(pipeline);
  commands->BindSets(gpu::BindPoint::kGraphics, layout, 0, {&set, 1});
  if (push_size) {
    commands->PushConstants(layout, gpu::kStagePixel, 0, push_size, push);
  }
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
}

bool Passes::State::CreateFrameBlendResources(const Target& main, gpu::Extent2D extent) {
  FrameBlend& b = frame_blend;
  b.extent = extent;
  if (!CreateImage(b.ring, gpu::TextureType::k2D, gpu::ViewType::k2DArray, main.format,
                   {extent.width, extent.height, 1}, FrameBlend::kSamples,
                   gpu::kTextureSampled | gpu::kTextureCopyDest, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1)) {
    return false;
  }
  b.pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 1}});
  if (!b.pool) {
    return false;
  }
  b.set = gpu_device->AllocateSet(b.pool, resolve_set_layout);
  if (!b.set) {
    return false;
  }
  Write({CombinedWrite(b.set, 0, b.ring.view, resolve_sampler)});
  b.pixel = MakeShader(gpu::kStagePixel, k_frame_blend_frag, sizeof(k_frame_blend_frag));
  if (!b.pixel) {
    return false;
  }
  b.pipeline = MakeFullscreenPipeline(b.pixel, resolve_layout, main.format, main.samples);
  return b.pipeline != nullptr;
}

void Passes::State::ApplyFrameBlend(gpu::CommandList* commands, Target& main) {
  FrameBlend& b = frame_blend;
  const gpu::Extent2D extent = MainViewDrawn(main);
  if (!b.tried) {
    b.tried = true;
    b.ready = CreateFrameBlendResources(main, extent);
    if (b.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: blur_frame_blend: the main view ({}x{}) blended over a {} s "
                      "shutter (up to {} frames), away from the centre, before its color resolve {} "
                      "of a frame",
                      extent.width, extent.height, b.shutter, FrameBlend::kSamples, cmaa2_at);
    } else {
      SBX_LOG_ERROR("renderer: blur_frame_blend: couldn't create its resources; off");
    }
  }
  if (!b.ready || extent.width != b.extent.width || extent.height != b.extent.height) {
    return;
  }
  // A frame without the main view in between, or a camera cut: restart the ring.
  if (b.last_frame + 1 != frame_serial || CameraCutFrame()) {
    b.count = 0;
  }
  b.last_frame = frame_serial;
  const uint32_t current = b.next;
  b.next = (b.next + 1) % FrameBlend::kSamples;
  b.count = std::min(b.count + 1, FrameBlend::kSamples);
  const double now = std::chrono::duration<double>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  b.stamp[current] = now;
  // The newest frame and those rendered within the last `shutter` seconds.
  uint32_t window = 1;
  while (window < b.count) {
    const uint32_t slot = (current + FrameBlend::kSamples - window) % FrameBlend::kSamples;
    if (now - b.stamp[slot] > b.shutter) {
      break;
    }
    ++window;
  }

  // Into the ring's newest layer untonemapped: the shutter adds light linearly.
  EndRendering(commands);
  Transition(commands, main.image.image, gpu::kAspectColor, main.layout, gpu::Layout::kCopySource);
  Transition(commands, b.ring.image, gpu::kAspectColor, b.ring_layout, gpu::Layout::kCopyDest);
  if (main.samples == gpu::SampleCount::k1) {  // --msaa=false: a copy
    gpu::TextureCopy copy;
    copy.src = {gpu::kAspectColor, 0, 0, 1};
    copy.dst = {gpu::kAspectColor, 0, current, 1};
    copy.extent = {extent.width, extent.height, 1};
    commands->CopyTexture(main.image.image, gpu::Layout::kCopySource, b.ring.image,
                          gpu::Layout::kCopyDest, {&copy, 1});
  } else {
    gpu::TextureCopy resolve;  // a resolve's region
    resolve.src = {gpu::kAspectColor, 0, 0, 1};
    resolve.dst = {gpu::kAspectColor, 0, current, 1};
    resolve.extent = {extent.width, extent.height, 1};
    commands->ResolveTexture(main.image.image, gpu::Layout::kCopySource, b.ring.image,
                             gpu::Layout::kCopyDest, resolve.src, resolve.dst, resolve.src_offset,
                             resolve.dst_offset, resolve.extent);
  }
  Transition(commands, b.ring.image, gpu::kAspectColor, b.ring_layout, gpu::Layout::kShaderRead);
  struct {
    int32_t current;
    int32_t count;
    float inner, outer, strength;
  } constants{int32_t(current), int32_t(window), b.inner, b.outer, b.strength};
  DrawIntoMainView(commands, main, extent, b.pipeline, b.set, &constants, sizeof(constants));
}

namespace {

// 4x4 matrices as 16 floats, row by row (the game's layout).

// By cofactors, in double; false if `m` is singular.
bool InvertMatrixD(const float m[16], double out[16]);
bool InvertMatrix(const float m[16], float out[16]) {
  double d[16];
  if (!InvertMatrixD(m, d)) {
    return false;
  }
  for (int i = 0; i < 16; i++) {
    out[i] = float(d[i]);
  }
  return true;
}

// inverse(now) * previous, all in double, rounded once: a reprojection.
// Done in float, far points (depth near 0) and large world positions came
// out a fraction of a pixel off, and differently each frame.
bool ReprojectionMatrix(const float now[16], const float previous[16], float out[16]) {
  double inverse[16];
  if (!InvertMatrixD(now, inverse)) {
    return false;
  }
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++) {
      double sum = 0.0;
      for (int k = 0; k < 4; k++) {
        sum += inverse[r * 4 + k] * double(previous[k * 4 + c]);
      }
      out[r * 4 + c] = float(sum);
    }
  }
  return true;
}

bool InvertMatrixD(const float m[16], double out[16]) {
  double a[16], inv[16];
  for (int i = 0; i < 16; i++) {
    a[i] = m[i];
  }
  inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] +
           a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
  inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] -
           a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
  inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] +
           a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
  inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] -
            a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
  inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] -
           a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
  inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] +
           a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
  inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] -
           a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
  inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] +
            a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
  inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] +
           a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
  inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] -
           a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
  inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] +
            a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
  inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] -
            a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
  inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] -
           a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
  inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] +
           a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
  inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] -
            a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
  inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] +
            a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
  double det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
  if (!std::isfinite(det) || std::fabs(det) < 1e-30) {
    return false;
  }
  for (int i = 0; i < 16; i++) {
    out[i] = inv[i] / det;
  }
  return true;
}

}  // namespace

const ListCamera& Passes::State::FrameCamera() {
  if (frame_camera_serial != frame_serial) {
    frame_camera_serial = frame_serial;
    frame_camera = Renderer_ReplayingCamera();
    // A list without its camera (none handed over) says nothing about cuts.
    camera_cut = false;
    if (frame_camera.valid) {
      camera_cut = has_cut_serial && frame_camera.cut_serial != last_cut_serial;
      last_cut_serial = frame_camera.cut_serial;
      has_cut_serial = true;
    }
  }
  return frame_camera;
}

Passes::State::ViewCamera Passes::State::CameraOf(ViewKind view) {
  const ListCamera& camera = FrameCamera();
  ViewCamera out;
  if (view == kMirrorView ? camera.valid && camera.in_race && camera.mirror_valid
                          : camera.valid && camera.in_race == (view == kRaceView)) {
    const bool mirror = view == kMirrorView;
    out.view = mirror ? camera.mirror_view : camera.view;
    out.projection = mirror ? camera.mirror_projection : camera.projection;
    out.view_projection = mirror ? camera.mirror_view_projection : camera.view_projection;
  }
  return out;
}

Passes::State::ViewKind Passes::State::ViewOf(const Target& color) {
  if (color.depth) {
    return kViewKinds;
  }
  // The mirror's (8_8_8_8), in races with its camera.
  if (color.surface.msaa == 2 && color.surface.pitch == kMirrorPitch) {
    return CameraOf(kMirrorView).view ? kMirrorView : kViewKinds;
  }
  if (color.format != gpu::Format::kR16G16B16A16Float) {
    return kViewKinds;
  }
  if (IsMainViewSurface(color.surface)) {
    return kRaceView;
  }
  // The guest's 4x (whatever --msaa draws), outside races.
  if (color.surface.msaa == 2) {
    const ListCamera& camera = FrameCamera();
    if (camera.valid && !camera.in_race) {
      return kMenuView;
    }
  }
  return kViewKinds;
}

bool Passes::State::CreateDepthMotionResources(DepthMotion& g, gpu::Extent2D extent) {
  g.extent = extent;
  const uint32_t usage = gpu::kTextureColorTarget | gpu::kTextureSampled | gpu::kTextureCopySource;
  if (!CreateImage(g.depth, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR32G32Float,
                   {extent.width, extent.height, 1}, 1, usage, gpu::kAspectColor) ||
      !CreateImage(g.velocity, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR16G16Float,
                   {extent.width, extent.height, 1}, 1, usage, gpu::kAspectColor) ||
      !CreateImage(g.upscale_depth, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR32Float, {extent.width, extent.height, 1}, 1, usage,
                   gpu::kAspectColor)) {
    return false;
  }
  auto module = [&](const uint32_t* code, size_t size, gpu::Shader*& out) {
    out = MakeShader(gpu::kStagePixel, code, size);
    return out != nullptr;
  };
  if (!module(k_depth_motion_frag, sizeof(k_depth_motion_frag), g.build_pixel) ||
      !module(k_depth_motion_ms_frag, sizeof(k_depth_motion_ms_frag), g.build_pixel_ms)) {
    return false;
  }
  // Set 0 the depth (as a resolve's source), the object IDs and their
  // reprojections, 104 bytes of push constants (shaders/depth_motion.frag).
  g.build_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
                         {1, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
                         {2, gpu::BindingType::kStorageBuffer, 1, gpu::kStagePixel, true}});
  if (!g.build_set_layout) {
    return false;
  }
  g.build_layout = MakePipelineLayout({g.build_set_layout}, {gpu::kStagePixel, 0, 104});
  if (!g.build_layout) {
    return false;
  }
  const gpu::Format formats[3] = {gpu::Format::kR32G32Float, gpu::Format::kR16G16Float,
                                  gpu::Format::kR32Float};
  g.build_pipeline = MakeFullscreenPipeline(g.build_pixel, g.build_layout, formats[0],
                                            gpu::SampleCount::k1, 3, formats);
  g.build_pipeline_ms = MakeFullscreenPipeline(g.build_pixel_ms, g.build_layout, formats[0],
                                               gpu::SampleCount::k1, 3, formats);
  return g.build_pipeline != nullptr && g.build_pipeline_ms != nullptr;
}

bool Passes::State::MakeObjectMotion() {
  ObjectMotion& m = object_motion;
  if (m.made || m.failed) {
    return m.made;
  }
  m.failed = true;
  m.pixel = MakeShader(gpu::kStagePixel, k_object_ids_frag, sizeof(k_object_ids_frag));
  if (!m.pixel ||
      !CreateImage(m.none, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR32G32Uint,
                   {1, 1, 1}, 1, gpu::kTextureSampled | gpu::kTextureColorTarget,
                   gpu::kAspectColor)) {
    SBX_LOG_ERROR("renderer: object motion: couldn't make its resources; off");
    return false;
  }
  for (uint32_t i = 0; i < frames_in_flight; i++) {
    gpu::Buffer* buffer = gpu_device->CreateBuffer({uint64_t(kMaxObjectDraws) * 64,
                                                    gpu::kBufferStorage, gpu::Memory::kUpload,
                                                    "object reprojections"});
    gpu::BindingPool* pool =
        MakePool(kViewKinds, {{gpu::BindingType::kCombinedTextureSampler, 2 * kViewKinds},
                              {gpu::BindingType::kStorageBuffer, kViewKinds}});
    if (!buffer || !pool) {
      SBX_LOG_ERROR("renderer: object motion: couldn't make its buffers; off");
      return false;
    }
    gpu_memory::Allocated(gpu_memory::Kind::kOther, buffer->allocated());
    m.buffers.push_back(buffer);
    m.pools.push_back(pool);
  }
  m.failed = false;
  m.made = true;
  return true;
}

void Passes::State::RecordObjectMotion(ViewKind view, const TranslatedShader& vertex,
                                       const uint32_t* fetch, uint64_t index_address,
                                       bool index_32bit, uint32_t index_count,
                                       const PipelineKey& key, gpu::BindingSet* const sets[4],
                                       const uint32_t offsets[5], const gpu::Viewport& viewport,
                                       const gpu::Rect2D& scissor, float bias_constant,
                                       float bias_slope) {
  ObjectMotion& m = object_motion;
  if (!MakeObjectMotion()) {
    return;
  }
  if (m.current_frame != frame_serial) {
    // The first this frame: last frame's become the previous (if it drew).
    if (m.current_frame + 1 == frame_serial) {
      std::swap(m.previous, m.current);
    } else {
      m.previous.clear();
      m.counts.fresh++;
    }
    m.current.clear();
    for (std::vector<ObjectDraw>& draws : m.draws) {
      draws.clear();
    }
    m.numbers = 0;
    m.current_frame = frame_serial;
    m.counts.frames++;
    LogObjectMotion();
  }
  m.counts.draws++;
  // matWVPVS: the first four packed vertex constants (Draw).
  const float* now = reinterpret_cast<const float*>(last_constants.bytes[1]);
  // The mesh: the view, the shader, its vertex fetches' buffers, the indices.
  std::array<uint32_t, 2 * 96 + 7> words{};
  uint32_t n = 0;
  words[n++] = uint32_t(view);
  words[n++] = uint32_t(vertex.hash);
  words[n++] = uint32_t(vertex.hash >> 32);
  words[n++] = uint32_t(index_address);
  words[n++] = uint32_t(index_address >> 32);
  words[n++] = index_count;
  words[n++] = index_32bit ? 1u : 0u;
  for (uint32_t k = 0; k < 96; k++) {
    if (vertex.vertex_fetch_constants[k >> 5] & (1u << (k & 31))) {
      words[n++] = fetch[2 * k];
      words[n++] = fetch[2 * k + 1];
    }
  }
  const uint64_t mesh = base::Hash64(words.data(), n * sizeof(uint32_t));
  ObjectMatrix& recorded = m.current[mesh].emplace_back();
  std::memcpy(recorded.matrix, now, sizeof(recorded.matrix));
  if (CameraCutFrame()) {
    m.counts.cut++;
    return;
  }
  // Last frame's: the same mesh's nearest matrix not taken yet.
  auto found = m.previous.find(mesh);
  ObjectMatrix* best = nullptr;
  float best_distance = 0.0f;
  if (found != m.previous.end()) {
    for (ObjectMatrix& candidate : found->second) {
      if (candidate.matched) {
        continue;
      }
      float distance = 0.0f;
      for (int i = 0; i < 16; i++) {
        distance += std::abs(candidate.matrix[i] - recorded.matrix[i]);
      }
      if (!best || distance < best_distance) {
        best = &candidate;
        best_distance = distance;
      }
    }
  }
  if (!best) {
    m.counts.unmatched++;
    return;
  }
  best->matched = true;
  float reprojection[16];
  if (!ReprojectionMatrix(recorded.matrix, best->matrix, reprojection)) {
    m.counts.unmatched++;
    return;
  }
  if (m.numbers >= kMaxObjectDraws) {
    m.counts.full++;
    return;
  }
  m.counts.matched++;
  // Row-vector matrices: this frame's inverse, then last frame's. Read
  // transposed by GLSL, as BuildDepthMotion's reprojection.
  const uint32_t number = m.numbers++;
  float* out = reinterpret_cast<float*>(m.buffers[frame]->mapped()) + 16 * number;
  std::memcpy(out, reprojection, sizeof(reprojection));
  ObjectDraw& draw = m.draws[view].emplace_back();
  draw.number = number;
  draw.vertex = key.vertex;
  draw.layout = key.layout;
  std::copy(sets, sets + 4, draw.sets);
  std::copy(offsets, offsets + 5, draw.offsets);
  draw.viewport = viewport;
  draw.scissor = scissor;
  draw.index_offset = index_address;
  draw.index_type = index_32bit ? gpu::IndexType::kUint32 : gpu::IndexType::kUint16;
  draw.index_count = index_count;
  draw.key = key;
  draw.bias_constant = bias_constant;
  draw.bias_slope = bias_slope;
}

bool Passes::State::DrawObjectMotion(gpu::CommandList* commands, ViewKind view) {
  ObjectMotion& m = object_motion;
  DepthMotion& g = depth_motions[view];
  if (!m.made || m.current_frame != frame_serial || m.draws[view].empty()) {
    return false;
  }
  if (!g.ids_tried) {
    g.ids_tried = true;
    g.ids_ready =
        CreateImage(g.ids, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR32G32Uint,
                    {g.extent.width, g.extent.height, 1}, 1,
                    gpu::kTextureColorTarget | gpu::kTextureSampled | gpu::kTextureCopySource,
                    gpu::kAspectColor) &&
        CreateImage(g.ids_depth, gpu::TextureType::k2D, gpu::ViewType::k2D, kDepthFormat,
                    {g.extent.width, g.extent.height, 1}, 1, gpu::kTextureDepthTarget,
                    kDepthStencilAspects);
    if (g.ids_ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: object motion: the {}'s moving objects ({}x{})",
                      kViewNames[view], g.extent.width, g.extent.height);
    } else {
      SBX_LOG_ERROR("renderer: object motion: couldn't make the {}'s IDs; off there",
                    kViewNames[view]);
    }
  }
  if (!g.ids_ready) {
    return false;
  }
  EndRendering(commands);
  Transition(commands, g.ids.image, gpu::kAspectColor, g.ids_layout, gpu::Layout::kColorTarget);
  Transition(commands, g.ids_depth.image, kDepthStencilAspects, g.ids_depth_layout,
             gpu::Layout::kDepthTarget);
  // Depth cleared to far: 0 for the game's reversed depth (greater tests).
  bool reversed = false;
  for (const ObjectDraw& draw : m.draws[view]) {
    reversed |= draw.key.z_func == gpu::CompareOp::kGreater ||
                draw.key.z_func == gpu::CompareOp::kGreaterOrEqual;
  }
  const gpu::Rect2D area{{0, 0}, g.extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = g.ids.view;
  info.colors[0].load = gpu::LoadOp::kClear;
  info.colors[0].clear_is_uint = true;
  info.colors[0].clear_uint[0] = UINT32_MAX;  // none (depth_motion.frag)
  info.depth.view = g.ids_depth.view;
  info.depth.load = gpu::LoadOp::kClear;
  info.depth.store = false;
  info.depth.clear_depth = reversed ? 0.0f : 1.0f;
  commands->BeginRendering(info);
  for (const ObjectDraw& draw : m.draws[view]) {
    PipelineKey key = draw.key;
    key.pixel = m.pixel;
    key.blend_enable = 0;
    key.write_mask = 0x3;
    key.src_color = key.dst_color = key.src_alpha = key.dst_alpha = gpu::BlendFactor(0);
    key.color_op = key.alpha_op = gpu::BlendOp(0);
    key.color_format = gpu::Format::kR32G32Uint;
    key.samples = gpu::SampleCount::k1;
    key.normals = key.normals_mask = key.light_mask = key.light = 0;
    gpu::PipelineLayout* layout = id_layouts[draw.layout];
    auto [it, added] = m.pipelines.try_emplace(key, nullptr);
    if (added && layout) {
      gpu::GraphicsPipelineDesc pipeline;
      pipeline.layout = layout;
      pipeline.vertex.shader = draw.vertex;
      pipeline.pixel.shader = m.pixel;
      pipeline.topology = key.topology;
      pipeline.primitive_restart = key.primitive_restart;
      pipeline.cull = gpu::CullMode(key.cull_mode);
      pipeline.front_clockwise = key.front_clockwise;
      pipeline.depth_bias = true;
      pipeline.line_width = g_line_width;
      pipeline.line_target[0] = g_line_target[0];
      pipeline.line_target[1] = g_line_target[1];
      pipeline.samples = gpu::SampleCount::k1;
      pipeline.depth_test = key.z_enable;
      pipeline.depth_write = key.z_write;
      pipeline.depth_compare = key.z_func;
      pipeline.color_count = 1;
      pipeline.color_formats[0] = gpu::Format::kR32G32Uint;
      pipeline.depth_format = kDepthFormat;
      it->second = gpu_device->CreateGraphicsPipeline(pipeline);
    }
    if (!it->second || !layout) {
      m.counts.no_pipeline++;
      if (!m.logged_pipeline) {
        m.logged_pipeline = true;
        SBX_LOG_WARN("renderer: object motion: couldn't make an ID pipeline; those draws "
                     "keep the camera's motion");
      }
      continue;
    }
    gpu::Rect2D scissor = draw.scissor;
    scissor.extent.width = std::min<uint32_t>(
        scissor.extent.width, uint32_t(std::max(0, int32_t(g.extent.width) - scissor.offset.x)));
    scissor.extent.height = std::min<uint32_t>(
        scissor.extent.height,
        uint32_t(std::max(0, int32_t(g.extent.height) - scissor.offset.y)));
    commands->SetViewport(draw.viewport);
    commands->SetScissor(scissor);
    commands->SetDepthBias(draw.bias_constant, 0.0f, draw.bias_slope);
    commands->BindPipeline(it->second);
    commands->BindSets(gpu::BindPoint::kGraphics, layout, 0, {draw.sets, 4}, {draw.offsets, 5});
    commands->PushConstants(layout, gpu::kStagePixel, 0, 4, &draw.number);
    commands->BindIndexBuffer(draw_mirror().buffer, draw.index_offset, draw.index_type);
    commands->DrawIndexed(draw.index_count, 1, 0, 0, 0);
  }
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, g.ids.image, gpu::kAspectColor, g.ids_layout, gpu::Layout::kShaderRead);
  g.ids_frame = frame_serial;
  m.counts.drawn++;
  return true;
}

// A summary of the object motion now and then (the first after 300 frames
// with object draws, then every 3600).
void Passes::State::LogObjectMotion() {
  ObjectMotion& m = object_motion;
  ObjectMotion::Counts& c = m.counts;
  if (c.frames < (m.summaries == 0 ? 300u : 3600u)) {
    return;
  }
  m.summaries++;
  SBX_LOG_INFO("renderer: object motion over {} frames: {} draws, {} matched to last frame's, "
               "{} not ({} frames without last frame's, {} on cuts, {} past the buffer); "
               "IDs drawn {} times, {} not (no camera motion), {} without a pipeline",
               c.frames, c.draws, c.matched, c.unmatched, c.fresh, c.cut, c.full, c.drawn,
               c.not_drawn, c.no_pipeline);
  c = {};
}

void Passes::State::BuildDepthMotion(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                                     ViewKind view) {
  DepthMotion& g = depth_motions[view];
  const char* name = kViewNames[view];
  if (g.built_frame == frame_serial) {
    return;  // once a frame
  }
  const ViewCamera camera = CameraOf(view);
  if (!camera.view) {
    if (!g.logged_no_camera) {
      g.logged_no_camera = true;
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: depth and motion: a {} frame without its camera (in a "
                      "race, camera pass 0, or the mirror's; in the menus, their 3D scene's); "
                      "skipped until one has it",
                      name);
    }
    g.has_previous = false;
    return;
  }
  uint32_t depth_object = guest::LoadU32(base, device + kDeviceDepthStencil);
  Target* depth = depth_object ? GetTarget(commands, base, depth_object, true) : nullptr;
  const bool view_depth =
      depth && (view == kRaceView    ? IsMainViewSurface(depth->surface)
                : view == kMirrorView ? depth->surface.msaa == 2 &&
                                            depth->surface.pitch == kMirrorPitch
                                      : depth->surface.msaa == 2);
  if (!view_depth) {
    if (!g.logged_no_depth) {
      g.logged_no_depth = true;
      SBX_LOG_WARN("renderer: depth and motion: the depth bound isn't the {}'s ({}); "
                   "skipped",
                   name, depth ? "another surface" : "none");
    }
    return;
  }
  const gpu::Extent2D extent =
      view == kRaceView     ? MainViewDrawn(*depth)
      : view == kMirrorView ? gpu::Extent2D{std::min(ScaledBy(kMirrorExtent.width, depth->scale.x),
                                                     depth->extent.width),
                                            std::min(ScaledBy(kMirrorExtent.height, depth->scale.y),
                                                     depth->extent.height)}
                            : depth->extent;
  if (!g.tried) {
    g.tried = true;
    g.ready = CreateDepthMotionResources(g, extent);
    if (g.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: depth and motion: depth and camera motion vectors "
                      "({}x{}) on the "
                      "{}",
                      extent.width, extent.height, name);
    } else {
      SBX_LOG_ERROR("renderer: depth and motion: couldn't create the {}'s resources; "
                    "off there",
                    name);
    }
  }
  if (!g.ready) {
    return;
  }
  if (extent.width != g.extent.width || extent.height != g.extent.height) {
    if (!g.logged_extent) {
      g.logged_extent = true;
      SBX_LOG_WARN("renderer: depth and motion: the {} is {}x{}, its buffers {}x{}; skipped",
                   name, extent.width, extent.height, g.extent.width, g.extent.height);
    }
    return;
  }
  float inverse[16];
  if (!InvertMatrix(camera.view_projection, inverse)) {
    if (!g.logged_singular) {
      g.logged_singular = true;
      SBX_LOG_WARN("renderer: depth and motion: the {}'s camera view-projection can't be "
                   "inverted; skipped",
                   name);
    }
    g.has_previous = false;
    return;
  }
  // A frame without it in between, or a camera cut: no motion to measure.
  const bool has_previous =
      g.has_previous && g.built_frame + 1 == frame_serial && !CameraCutFrame();
  // The moving objects' IDs, before the view's depth is read.
  const bool has_objects = has_previous && view != kMirrorView && DrawObjectMotion(commands, view);
  if (view != kMirrorView && !has_objects && object_motion.current_frame == frame_serial) {
    object_motion.counts.not_drawn++;
  }
  struct {
    float reprojection[16];  // row by row: read transposed by GLSL (see depth_motion.frag)
    float inverse_w[4];
    float extent[2];
    int32_t has_previous;
    int32_t has_objects;
    float jitter[2];
  } constants{};
  static_assert(sizeof(constants) == 104);
  // GLSL computes previous^T * inverse^T * ndc = (inverse * previous)^T * ndc.
  ReprojectionMatrix(camera.view_projection, has_previous ? g.previous : camera.view_projection,
                     constants.reprojection);
  for (int r = 0; r < 4; r++) {
    constants.inverse_w[r] = inverse[r * 4 + 3];
  }
  constants.extent[0] = float(extent.width);
  constants.extent[1] = float(extent.height);
  constants.has_previous = has_previous ? 1 : 0;
  constants.has_objects = has_objects ? 1 : 0;
  // The race view's draws were jittered (Draw).
  if (view == kRaceView && jittered) {
    constants.jitter[0] = jitter[0] / float(extent.width);
    constants.jitter[1] = jitter[1] / float(extent.height);
  }
  // The IDs, or a 1x1 stand-in (has_objects 0: never read), and this frame's
  // reprojections.
  ObjectMotion& m = object_motion;
  gpu::TextureView* objects = has_objects ? g.ids.view : nullptr;
  if (!has_objects && MakeObjectMotion()) {
    if (m.none_layout != gpu::Layout::kShaderRead) {
      EndRendering(commands);
      Transition(commands, m.none.image, gpu::kAspectColor, m.none_layout,
                 gpu::Layout::kShaderRead);
    }
    objects = m.none.view;
  }
  gpu::BindingSet* set = nullptr;
  set = objects ? gpu_device->AllocateSet(m.pools[frame], g.build_set_layout) : nullptr;
  if (!set) {
    if (!g.logged_no_set) {
      g.logged_no_set = true;
      SBX_LOG_WARN("renderer: depth and motion: no descriptor set for the {} this "
                   "frame; skipped",
                   name);
    }
    return;
  }
  const gpu::Layout read_layout = gpu::Layout::kDepthRead;
  Write({TextureWrite(set, 0, depth->sample_view, gpu::BindingType::kCombinedTextureSampler,
                      resolve_sampler, read_layout),
         TextureWrite(set, 1, objects, gpu::BindingType::kCombinedTextureSampler,
                      resolve_sampler),
         BufferWrite(set, 2, m.buffers[frame])});

  EndRendering(commands);
  Transition(commands, depth->image.image, depth->aspects(), depth->layout, read_layout);
  Transition(commands, g.depth.image, gpu::kAspectColor, g.depth_layout, gpu::Layout::kColorTarget);
  Transition(commands, g.velocity.image, gpu::kAspectColor, g.velocity_layout,
             gpu::Layout::kColorTarget);
  Transition(commands, g.upscale_depth.image, gpu::kAspectColor, g.upscale_depth_layout,
             gpu::Layout::kColorTarget);
  gpu::TextureView* const views[3] = {g.depth.view, g.velocity.view, g.upscale_depth.view};
  gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 3;
  for (uint32_t i = 0; i < 3; i++) {
    info.colors[i].view = views[i];
    info.colors[i].load = gpu::LoadOp::kDontCare;  // every pixel is written
  }
  commands->BeginRendering(info);
  gpu::Viewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(depth->samples == gpu::SampleCount::k1 ? g.build_pipeline
                                                                : g.build_pipeline_ms);
  commands->BindSets(gpu::BindPoint::kGraphics, g.build_layout, 0, {&set, 1});
  commands->PushConstants(g.build_layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, g.depth.image, gpu::kAspectColor, g.depth_layout, gpu::Layout::kShaderRead);
  Transition(commands, g.velocity.image, gpu::kAspectColor, g.velocity_layout,
             gpu::Layout::kShaderRead);
  Transition(commands, g.upscale_depth.image, gpu::kAspectColor, g.upscale_depth_layout,
             gpu::Layout::kShaderRead);
  // The depth target goes back to drawing at the next BeginRendering.

  std::memcpy(g.previous, camera.view_projection, sizeof(g.previous));
  std::memcpy(g.view, camera.view, sizeof(g.view));
  std::memcpy(g.projection, camera.projection, sizeof(g.projection));
  g.has_previous = true;
  g.built_frame = frame_serial;
}

bool Passes::State::CreateXeGTAOResources(ViewKind view, gpu::Extent2D extent) {
  XeGtao& x = xegtaos[view];
  const DepthMotion& depth_motion = depth_motions[view];
  x.extent = extent;
  const uint32_t w = extent.width, h = extent.height;
  constexpr uint32_t kUsage = gpu::kTextureStorage | gpu::kTextureSampled;
  auto image = [&](Image& out, gpu::Format format, uint32_t mips) {
    // All read with texelFetch or point sampling.
    return CreateImage(out, gpu::TextureType::k2D, gpu::ViewType::k2D, format, {w, h, 1}, 1, kUsage,
                       gpu::kAspectColor, 0, gpu::SampleCount::k1, mips);
  };
  if (!image(x.depth, gpu::Format::kR32Float, XeGtao::kDepthMips) ||
      !image(x.ao_depth, gpu::Format::kR32Float, 1) || !image(x.no_ao, gpu::Format::kR8Unorm, 1) ||
      !image(x.normals, gpu::Format::kR32Uint, 1) || !image(x.edges, gpu::Format::kR32Float, 1) ||
      !image(x.ao[0], gpu::Format::kR32Uint, 1) || !image(x.ao[1], gpu::Format::kR32Uint, 1) ||
      !image(x.history[0], gpu::Format::kR16G16B16A16Float, 1) ||
      !image(x.history[1], gpu::Format::kR16G16B16A16Float, 1)) {
    return false;
  }
  // The prefilter writes each MIP through its own view.
  for (uint32_t mip = 0; mip < XeGtao::kDepthMips; mip++) {
    gpu::TextureViewDesc view;
    view.type = gpu::ViewType::k2D;
    view.format = gpu::Format::kR32Float;
    view.base_mip = mip;
    view.mips = 1;
    view.layers = 1;
    x.depth_mip_views[mip] = gpu_device->CreateView(x.depth.image, view);
    if (!x.depth_mip_views[mip]) {
      return false;
    }
  }
  // The sample's g_samplerPointClamp.
  gpu::SamplerDesc sampler_info;
  sampler_info.mag = sampler_info.min = gpu::Filter::kNearest;
  sampler_info.mip = gpu::MipFilter::kNearest;
  sampler_info.address_u = sampler_info.address_v = sampler_info.address_w =
      gpu::AddressMode::kClampToEdge;
  sampler_info.max_lod = gpu::SamplerDesc::kNoLodClamp;
  x.sampler = gpu_device->CreateSampler(sampler_info);
  if (!x.sampler) {
    return false;
  }

  // Set 0 (shaders/xegtao/sbx_xegtao.hlsl's bindings 1-15).
  auto type_of = [](uint32_t binding) {
    switch (binding) {
      case 1: case 8: case 9: case 13: case 14:
        return gpu::BindingType::kSampledTexture;
      case 2:
        return gpu::BindingType::kSampler;
      default:
        return gpu::BindingType::kStorageTexture;
    }
  };
  constexpr uint32_t kBindings = 15;
  gpu::BindingDesc bindings[kBindings];
  for (uint32_t i = 0; i < kBindings; i++) {
    bindings[i] = {i + 1, type_of(i + 1), 1, gpu::kStageCompute};
  }
  x.set_layout = gpu_device->CreateBindingLayout(bindings);
  if (!x.set_layout) {
    return false;
  }
  x.layout =
      MakePipelineLayout({x.set_layout}, {gpu::kStageCompute, 0, sizeof(XeGTAO::GTAOConstants)});
  if (!x.layout) {
    return false;
  }
  // The debug view: the AO term, the normals, the edges, the motion vectors,
  // and 12 bytes (shaders/xegtao/xegtao_debug.frag).
  constexpr gpu::BindingType kCombined = gpu::BindingType::kCombinedTextureSampler;
  x.debug_set_layout = MakeBindingLayout({{0, kCombined, 1, gpu::kStagePixel},
                                          {1, kCombined, 1, gpu::kStagePixel},
                                          {2, kCombined, 1, gpu::kStagePixel},
                                          {3, kCombined, 1, gpu::kStagePixel}});
  if (!x.debug_set_layout) {
    return false;
  }
  x.debug_layout = MakePipelineLayout({x.debug_set_layout}, {gpu::kStagePixel, 0, 12});
  if (!x.debug_layout) {
    return false;
  }

  // The history pass: four images, a storage image and the no-AO mask, 12
  // bytes (shaders/xegtao/xegtao_temporal.comp).
  gpu::BindingDesc temporal_bindings[6];
  for (uint32_t i = 0; i < 6; i++) {
    temporal_bindings[i] = {i, i != 4 ? kCombined : gpu::BindingType::kStorageTexture, 1,
                            gpu::kStageCompute};
  }
  x.temporal_set_layout = gpu_device->CreateBindingLayout(temporal_bindings);
  if (!x.temporal_set_layout) {
    return false;
  }
  x.temporal_layout = MakePipelineLayout({x.temporal_set_layout}, {gpu::kStageCompute, 0, 12});
  if (!x.temporal_layout) {
    return false;
  }

  // Two compute sets (by which ao[] the denoise reads), four history sets
  // and two debug sets (by history[]).
  x.pool = MakePool(8, {{gpu::BindingType::kSampledTexture, 2 * 5},
                        {gpu::BindingType::kSampler, 2},
                        {gpu::BindingType::kStorageTexture, 2 * 9 + 4},
                        {kCombined, 4 * 5 + 2 * 4}});
  if (!x.pool) {
    return false;
  }
  for (uint32_t i = 0; i < 2; i++) {
    x.sets[i] = gpu_device->AllocateSet(x.pool, x.set_layout);
    x.debug_sets[i] = gpu_device->AllocateSet(x.pool, x.debug_set_layout);
    x.temporal_sets[i][0] = gpu_device->AllocateSet(x.pool, x.temporal_set_layout);
    x.temporal_sets[i][1] = gpu_device->AllocateSet(x.pool, x.temporal_set_layout);
    if (!x.sets[i] || !x.debug_sets[i] || !x.temporal_sets[i][0] || !x.temporal_sets[i][1]) {
      return false;
    }
  }
  // The images live as long as the sets: written once. Ours stay in GENERAL;
  // BuildDepthMotion leaves the view's depth in SHADER_READ_ONLY_OPTIMAL.
  constexpr gpu::Layout kGeneral = gpu::Layout::kGeneral;
  constexpr gpu::Layout kRead = gpu::Layout::kShaderRead;
  constexpr gpu::BindingType kSampled = gpu::BindingType::kSampledTexture;
  constexpr gpu::BindingType kStorage = gpu::BindingType::kStorageTexture;
  std::vector<gpu::BindingWrite> writes;
  writes.reserve(96);
  auto write = [&](gpu::BindingSet* set, uint32_t binding, gpu::BindingType type,
                   gpu::TextureView* view, gpu::Sampler* sampler = nullptr,
                   gpu::Layout layout = kGeneral) {
    writes.push_back(TextureWrite(set, binding, view, type, sampler, layout));
  };
  for (uint32_t i = 0; i < 2; i++) {
    gpu::BindingSet* set = x.sets[i];
    write(set, 1, kSampled, x.ao_depth.view);
    write(set, 2, gpu::BindingType::kSampler, nullptr, x.sampler);
    for (uint32_t mip = 0; mip < XeGtao::kDepthMips; mip++) {
      write(set, 3 + mip, kStorage, x.depth_mip_views[mip]);
    }
    write(set, 8, kSampled, x.depth.view);
    write(set, 9, kSampled, x.normals.view);
    write(set, 10, kStorage, x.normals.view);
    write(set, 11, kStorage, x.ao[0].view);
    write(set, 12, kStorage, x.edges.view);
    write(set, 13, kSampled, x.ao[i].view);
    write(set, 14, kSampled, x.edges.view);
    write(set, 15, kStorage, x.ao[1 - i].view);
    write(x.debug_sets[i], 0, kCombined, x.history[i].view, resolve_sampler);
    write(x.debug_sets[i], 1, kCombined, x.normals.view, resolve_sampler);
    write(x.debug_sets[i], 2, kCombined, x.edges.view, resolve_sampler);
    write(x.debug_sets[i], 3, kCombined, depth_motion.velocity.view, resolve_sampler, kRead);
    for (uint32_t j = 0; j < 2; j++) {
      gpu::BindingSet* temporal = x.temporal_sets[i][j];
      write(temporal, 0, kCombined, x.ao[i].view, resolve_sampler);
      write(temporal, 1, kCombined, depth_motion.velocity.view, resolve_sampler, kRead);
      write(temporal, 2, kCombined, depth_motion.depth.view, resolve_sampler, kRead);
      write(temporal, 3, kCombined, x.history[j].view, resolve_sampler);
      write(temporal, 4, kStorage, x.history[1 - j].view);
      write(temporal, 5, kCombined, x.no_ao.view, resolve_sampler);
    }
  }
  gpu_device->WriteBindings(writes);

  struct Kernel {
    const uint32_t* code;
    size_t size;
  };
  const Kernel kernels[8] = {
      {k_xegtao_prefilter_depths, sizeof(k_xegtao_prefilter_depths)},
      {k_xegtao_generate_normals, sizeof(k_xegtao_generate_normals)},
      {k_xegtao_main_low, sizeof(k_xegtao_main_low)},
      {k_xegtao_main_medium, sizeof(k_xegtao_main_medium)},
      {k_xegtao_main_high, sizeof(k_xegtao_main_high)},
      {k_xegtao_main_ultra, sizeof(k_xegtao_main_ultra)},
      {k_xegtao_denoise, sizeof(k_xegtao_denoise)},
      {k_xegtao_denoise_last, sizeof(k_xegtao_denoise_last)}};
  auto compute = [&](const uint32_t* code, size_t size, gpu::PipelineLayout* layout,
                     gpu::Pipeline*& out) {
    gpu::Shader* module = MakeShader(gpu::kStageCompute, code, size);
    if (!module) {
      return false;
    }
    out = MakeCompute(module, layout);
    gpu_device->Destroy(module);
    return out != nullptr;
  };
  auto pixel_module = [&](const uint32_t* code, size_t size, gpu::Shader*& out) {
    out = MakeShader(gpu::kStagePixel, code, size);
    return out != nullptr;
  };
  for (uint32_t i = 0; i < 8; i++) {
    if (!compute(kernels[i].code, kernels[i].size, x.layout, x.pipelines[i])) {
      return false;
    }
  }
  if (!compute(k_xegtao_temporal_comp, sizeof(k_xegtao_temporal_comp), x.temporal_layout,
               x.temporal_pipeline)) {
    return false;
  }
  // The normals merge (xegtao_normals.comp): the normals target (sampled),
  // ours and depth MIP 0 (storage), 64 bytes. Sets made at a target's first merge.
  x.merge_set_layout = MakeBindingLayout({{0, kSampled, 1, gpu::kStageCompute},
                                          {1, kStorage, 1, gpu::kStageCompute},
                                          {2, kStorage, 1, gpu::kStageCompute}});
  if (!x.merge_set_layout) {
    return false;
  }
  x.merge_layout = MakePipelineLayout({x.merge_set_layout}, {gpu::kStageCompute, 0, 64});
  if (!x.merge_layout) {
    return false;
  }
  x.merge_pool = MakePool(4, {{kSampled, 4}, {kStorage, 8}});
  if (!x.merge_pool ||
      !compute(k_xegtao_normals_comp, sizeof(k_xegtao_normals_comp), x.merge_layout,
               x.merge_pipeline) ||
      !compute(k_xegtao_normals_ms_comp, sizeof(k_xegtao_normals_ms_comp), x.merge_layout,
               x.merge_pipeline_ms)) {
    return false;
  }
  // The AO's depth (xegtao_depth.comp): the view's depth and the normals
  // target (sampled), the result (storage), 8 bytes (DepthUnpackConsts).
  // Sets by normals target.
  x.depth_set_layout = MakeBindingLayout({{0, kSampled, 1, gpu::kStageCompute},
                                          {1, kSampled, 1, gpu::kStageCompute},
                                          {2, kStorage, 1, gpu::kStageCompute},
                                          {3, kStorage, 1, gpu::kStageCompute}});
  if (!x.depth_set_layout) {
    return false;
  }
  x.depth_layout = MakePipelineLayout({x.depth_set_layout}, {gpu::kStageCompute, 0, 8});
  if (!x.depth_layout) {
    return false;
  }
  x.depth_pool = MakePool(5, {{kSampled, 10}, {kStorage, 10}});
  if (!x.depth_pool ||
      !compute(k_xegtao_depth_comp, sizeof(k_xegtao_depth_comp), x.depth_layout,
               x.depth_pipeline) ||
      !compute(k_xegtao_depth_normals_comp, sizeof(k_xegtao_depth_normals_comp), x.depth_layout,
               x.depth_pipeline_normals) ||
      !compute(k_xegtao_depth_normals_ms_comp, sizeof(k_xegtao_depth_normals_ms_comp),
               x.depth_layout, x.depth_pipeline_normals_ms)) {
    return false;
  }
  // The apply: the history and the light target (or a black texel), 4 bytes
  // (the strength). Sets per history and light target.
  x.apply_set_layout =
      MakeBindingLayout({{0, kCombined, 1, gpu::kStagePixel}, {1, kCombined, 1, gpu::kStagePixel}});
  if (!x.apply_set_layout) {
    return false;
  }
  x.apply_layout = MakePipelineLayout({x.apply_set_layout}, {gpu::kStagePixel, 0, 4});
  if (!x.apply_layout) {
    return false;
  }
  x.apply_pool = MakePool(8, {{kCombined, 2 * 8}});
  if (!x.apply_pool) {
    return false;
  }
  return pixel_module(k_xegtao_apply_frag, sizeof(k_xegtao_apply_frag), x.apply_pixel) &&
         pixel_module(k_xegtao_apply_ms_frag, sizeof(k_xegtao_apply_ms_frag), x.apply_pixel_ms) &&
         pixel_module(k_xegtao_debug_frag, sizeof(k_xegtao_debug_frag), x.debug_pixel);
}

bool Passes::State::CreateCortaoResources(ViewKind view) {
  XeGtao& x = xegtaos[view];
  const uint32_t w = x.extent.width, h = x.extent.height;
  if (!CreateImage(x.cortao_packed, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR32Uint, {w, h, 1}, 1,
                   gpu::kTextureStorage | gpu::kTextureSampled, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1, XeGtao::kCortaoMips)) {
    return false;
  }
  for (uint32_t mip = 0; mip < XeGtao::kCortaoMips; mip++) {
    gpu::TextureViewDesc desc;
    desc.type = gpu::ViewType::k2D;
    desc.format = gpu::Format::kR32Uint;
    desc.base_mip = mip;
    desc.mips = 1;
    desc.layers = 1;
    x.cortao_mip_views[mip] = gpu_device->CreateView(x.cortao_packed.image, desc);
    if (!x.cortao_mip_views[mip]) {
      return false;
    }
  }
  x.cortao_table = MakeBuffer(sizeof(k_cortao_occluder_table_16),
                              gpu::kBufferStorage | gpu::kBufferCopyDest);
  if (!x.cortao_table) {
    return false;
  }
  gpu::SamplerDesc sampler_info;
  sampler_info.mag = sampler_info.min = gpu::Filter::kNearest;
  sampler_info.mip = gpu::MipFilter::kNearest;
  sampler_info.address_u = sampler_info.address_v = sampler_info.address_w =
      gpu::AddressMode::kClampToEdge;
  sampler_info.max_lod = gpu::SamplerDesc::kNoLodClamp;
  x.cortao_sampler = gpu_device->CreateSampler(sampler_info);
  if (!x.cortao_sampler) {
    return false;
  }
  constexpr gpu::BindingType kSampled = gpu::BindingType::kSampledTexture;
  constexpr gpu::BindingType kStorage = gpu::BindingType::kStorageTexture;
  constexpr gpu::BindingType kSamplerType = gpu::BindingType::kSampler;
  constexpr uint32_t kCompute = gpu::kStageCompute;
  // Prepass: depth, normals (sampled), the packed data's MIPs (storage).
  gpu::BindingDesc prepass[2 + XeGtao::kCortaoMips];
  prepass[0] = {0, kSampled, 1, kCompute};
  prepass[1] = {1, kSampled, 1, kCompute};
  for (uint32_t mip = 0; mip < XeGtao::kCortaoMips; mip++) {
    prepass[2 + mip] = {2 + mip, kStorage, 1, kCompute};
  }
  x.cortao_prepass_set_layout = gpu_device->CreateBindingLayout(prepass);
  // Main: the packed data, normals (sampled), the table (read-only buffer),
  // a sampler, the AO term (storage).
  x.cortao_main_set_layout =
      MakeBindingLayout({{0, kSampled, 1, kCompute},
                         {1, kSampled, 1, kCompute},
                         {2, gpu::BindingType::kStorageBuffer, 1, kCompute, true},
                         {3, kSamplerType, 1, kCompute},
                         {4, kStorage, 1, kCompute}});
  // Filter: the packed data, the AO term (sampled), a sampler, the result (storage).
  x.cortao_filter_set_layout = MakeBindingLayout({{0, kSampled, 1, kCompute},
                                                  {1, kSampled, 1, kCompute},
                                                  {2, kSamplerType, 1, kCompute},
                                                  {3, kStorage, 1, kCompute}});
  if (!x.cortao_prepass_set_layout || !x.cortao_main_set_layout || !x.cortao_filter_set_layout) {
    return false;
  }
  // Push constants: CORTAO's parameter structs (32, 80 and 16 bytes).
  x.cortao_prepass_layout = MakePipelineLayout({x.cortao_prepass_set_layout}, {kCompute, 0, 32});
  x.cortao_main_layout = MakePipelineLayout({x.cortao_main_set_layout}, {kCompute, 0, 80});
  x.cortao_filter_layout = MakePipelineLayout({x.cortao_filter_set_layout}, {kCompute, 0, 16});
  x.cortao_pool = MakePool(3, {{kSampled, 6},
                               {kStorage, XeGtao::kCortaoMips + 2},
                               {kSamplerType, 2},
                               {gpu::BindingType::kStorageBuffer, 1}});
  if (!x.cortao_prepass_layout || !x.cortao_main_layout || !x.cortao_filter_layout ||
      !x.cortao_pool) {
    return false;
  }
  x.cortao_prepass_set = gpu_device->AllocateSet(x.cortao_pool, x.cortao_prepass_set_layout);
  x.cortao_main_set = gpu_device->AllocateSet(x.cortao_pool, x.cortao_main_set_layout);
  x.cortao_filter_set = gpu_device->AllocateSet(x.cortao_pool, x.cortao_filter_set_layout);
  if (!x.cortao_prepass_set || !x.cortao_main_set || !x.cortao_filter_set) {
    return false;
  }
  // XeGTAO's images stay in GENERAL; so does the packed data.
  constexpr gpu::Layout kGeneral = gpu::Layout::kGeneral;
  std::vector<gpu::BindingWrite> writes;
  writes.push_back(TextureWrite(x.cortao_prepass_set, 0, x.depth.view, kSampled, nullptr, kGeneral));
  writes.push_back(
      TextureWrite(x.cortao_prepass_set, 1, x.normals.view, kSampled, nullptr, kGeneral));
  for (uint32_t mip = 0; mip < XeGtao::kCortaoMips; mip++) {
    writes.push_back(
        TextureWrite(x.cortao_prepass_set, 2 + mip, x.cortao_mip_views[mip], kStorage));
  }
  writes.push_back(
      TextureWrite(x.cortao_main_set, 0, x.cortao_packed.view, kSampled, nullptr, kGeneral));
  writes.push_back(TextureWrite(x.cortao_main_set, 1, x.normals.view, kSampled, nullptr, kGeneral));
  writes.push_back(BufferWrite(x.cortao_main_set, 2, x.cortao_table));
  writes.push_back(TextureWrite(x.cortao_main_set, 3, nullptr, kSamplerType, x.cortao_sampler));
  writes.push_back(TextureWrite(x.cortao_main_set, 4, x.ao[0].view, kStorage));
  writes.push_back(
      TextureWrite(x.cortao_filter_set, 0, x.cortao_packed.view, kSampled, nullptr, kGeneral));
  writes.push_back(TextureWrite(x.cortao_filter_set, 1, x.ao[0].view, kSampled, nullptr, kGeneral));
  writes.push_back(TextureWrite(x.cortao_filter_set, 2, nullptr, kSamplerType, x.cortao_sampler));
  writes.push_back(TextureWrite(x.cortao_filter_set, 3, x.ao[1].view, kStorage));
  gpu_device->WriteBindings(writes);
  auto compute = [&](const uint32_t* code, size_t size, gpu::PipelineLayout* layout,
                     gpu::Pipeline*& out) {
    gpu::Shader* module = MakeShader(gpu::kStageCompute, code, size);
    if (!module) {
      return false;
    }
    out = MakeCompute(module, layout);
    gpu_device->Destroy(module);
    return out != nullptr;
  };
  return compute(k_cortao_prepass_comp, sizeof(k_cortao_prepass_comp), x.cortao_prepass_layout,
                 x.cortao_prepass) &&
         compute(k_cortao_main_4_comp, sizeof(k_cortao_main_4_comp), x.cortao_main_layout,
                 x.cortao_main[0]) &&
         compute(k_cortao_main_8_comp, sizeof(k_cortao_main_8_comp), x.cortao_main_layout,
                 x.cortao_main[1]) &&
         compute(k_cortao_main_16_comp, sizeof(k_cortao_main_16_comp), x.cortao_main_layout,
                 x.cortao_main[2]) &&
         compute(k_cortao_main_32_comp, sizeof(k_cortao_main_32_comp), x.cortao_main_layout,
                 x.cortao_main[3]) &&
         compute(k_cortao_filter_comp, sizeof(k_cortao_filter_comp), x.cortao_filter_layout,
                 x.cortao_filter);
}

void Passes::State::RunCortao(gpu::CommandList* commands, ViewKind view,
                              const float tan_half_fov[2], float power) {
  XeGtao& x = xegtaos[view];
  const uint32_t w = x.extent.width, h = x.extent.height;
  auto barrier = [&] {
    commands->Barrier(gpu::kSyncComputeShader, gpu::kSyncComputeShader, {}, gpu::kAccessShaderWrite,
                      gpu::kAccessShaderRead | gpu::kAccessShaderWrite);
  };
  if (!x.cortao_table_loaded) {
    x.cortao_table_loaded = true;
    gpu::Layout layout = gpu::Layout::kUndefined;
    Transition(commands, x.cortao_packed.image, gpu::kAspectColor, layout, gpu::Layout::kGeneral);
    commands->UpdateBuffer(x.cortao_table, 0, sizeof(k_cortao_occluder_table_16),
                           k_cortao_occluder_table_16);
    commands->Barrier(gpu::kSyncTransfer, gpu::kSyncComputeShader, {}, gpu::kAccessTransferWrite,
                      gpu::kAccessShaderRead);
  }
  const uint32_t packed_resolution = w | (h << 16);
  const uint32_t seed = x.temporal < 1.0f ? (x.cortao_seed++) * 0x9E3779B9u : 0x12345678u;
  // Prepass: 1 / view z in, so CORTAO's linearization (1 / (d * 1 + 0)) gives z back.
  struct {
    uint32_t packed_resolution;
    float depth_scale, depth_offset;
    uint32_t random_seed, mip_count, padding[3];
  } prepass{packed_resolution, 1.0f, 0.0f, seed, XeGtao::kCortaoMips, {}};
  static_assert(sizeof(prepass) == 32);
  commands->BindPipeline(x.cortao_prepass);
  commands->BindSets(gpu::BindPoint::kCompute, x.cortao_prepass_layout, 0,
                     {&x.cortao_prepass_set, 1});
  commands->PushConstants(x.cortao_prepass_layout, gpu::kStageCompute, 0, sizeof(prepass),
                          &prepass);
  commands->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
  barrier();
  // Main pass: populateMainPassParameters for a centered perspective, y
  // flipped (texture coordinates go down, view y up).
  const float tan_x = tan_half_fov[0], tan_y = tan_half_fov[1];
  const float proj_x = 1.0f / tan_x, proj_y = 1.0f / tan_y;
  // maxScreenspaceRadiusHeightRatio 0.3 (CORTAO's default 0.2): a car close to
  // the camera needs the wider reach for the shadow under its bumper.
  // compile_xegtao.py gives XeGTAO's main pass the same cap.
  const float max_apparent = tan_y * 0.3f * 2.0f;
  struct {
    uint32_t packed_resolution, random_seed;
    float normal_bias, radius;
    float unproject[4];
    float projection[4];
    float max_apparent_circle_radius_coefficient, mip_bias, inverse_max_slope_compensation,
        backface_threshold;
    float backface_boost;
    uint32_t padding[3];
  } main_pass{packed_resolution,
              seed,
              tan_x / float(w) * std::sqrt(2.0f),
              // Half XeGTAO's reach: over the same radius CORTAO's occlusion
              // spreads about twice as far across the scenery.
              x.radius * XE_GTAO_DEFAULT_RADIUS_MULTIPLIER * XeGtao::kCortaoRadius,
              {2.0f * tan_x, -2.0f * tan_y, -tan_x, tan_y},
              {0.5f * proj_x, -0.5f * proj_y, -0.5f, -0.5f},
              max_apparent / std::sqrt(max_apparent * max_apparent + 1.0f),
              std::log2(proj_y * float(h) * 0.5f) - 4.0f,  // mipBias -4
              1.0f / 4.0f,                                // maxSlopeCompensation 4
              0.5f,                                       // backfaceThreshold
              std::clamp(float(SBX_GET(cortao_backface_boost)), 0.0f, 1.0f),
              // SBX's (sbx_cortao_main.comp): the plane bias, the visibility power.
              {std::bit_cast<uint32_t>(XeGtao::plane_bias), std::bit_cast<uint32_t>(power), 0}};
  static_assert(sizeof(main_pass) == 80);
  commands->BindPipeline(x.cortao_main[std::clamp(x.quality, 0, 3)]);
  commands->BindSets(gpu::BindPoint::kCompute, x.cortao_main_layout, 0, {&x.cortao_main_set, 1});
  commands->PushConstants(x.cortao_main_layout, gpu::kStageCompute, 0, sizeof(main_pass),
                          &main_pass);
  commands->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
  barrier();
  // Filter: ao[0] into ao[1], each thread a 2x2 block.
  struct {
    uint32_t packed_resolution;
    float depth_sensitivity, normal_sensitivity;
    uint32_t padding;
  } filter{packed_resolution, 512.0f, 128.0f, 0};
  static_assert(sizeof(filter) == 16);
  commands->BindPipeline(x.cortao_filter);
  commands->BindSets(gpu::BindPoint::kCompute, x.cortao_filter_layout, 0,
                     {&x.cortao_filter_set, 1});
  commands->PushConstants(x.cortao_filter_layout, gpu::kStageCompute, 0, sizeof(filter), &filter);
  commands->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
  barrier();
  x.final_ao = 1;
}

void Passes::State::ApplyXeGTAO(gpu::CommandList* commands, Target& main, ViewKind view) {
  XeGtao& x = xegtaos[view];
  const DepthMotion& g = depth_motions[view];
  const char* name = kViewNames[view];
  if (x.applied_frame == frame_serial) {
    return;  // once a frame
  }
  if (!g.ready || g.built_frame != frame_serial) {
    if (!x.logged_no_depth_motion) {
      x.logged_no_depth_motion = true;
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: ao: a {} frame without its depth and motion (see their "
                      "log lines); skipped until one has them",
                      name);
    }
    return;
  }
  if (!x.tried) {
    x.tried = true;
    x.ready = CreateXeGTAOResources(view, g.extent);
    if (x.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: ao: ambient occlusion ({}x{}) on the {}",
                      g.extent.width, g.extent.height, name);
    } else {
      SBX_LOG_ERROR("renderer: ao: couldn't create the {}'s resources; off there",
                    name);
    }
  }
  if (!x.ready || g.extent.width != x.extent.width || g.extent.height != x.extent.height) {
    return;
  }
  const uint32_t w = x.extent.width, h = x.extent.height;
  XeGTAO::GTAOSettings settings;
  settings.QualityLevel = x.quality;
  settings.DenoisePasses = x.denoise;
  settings.Radius = x.radius;
  XeGTAO::GTAOConstants constants{};
  // The game's projection is row-vector (D3D style), stored row by row.
  XeGTAO::GTAOUpdateConstants(constants, int(w), int(h), settings, g.projection, true, 0);
  static_assert(sizeof(constants) == 96);
  // With history the noise cycles over 64 frames and averages out; without, it stays put.
  const bool temporal = x.temporal < 1.0f;
  constants.NoiseIndex = temporal ? int32_t(x.noise_frame++ % 64) : 0;
  constants.Padding0 = x.plane_bias;  // unused by XeGTAO; our plane bias
  const bool has_history = temporal && x.history_frame != 0 &&
                           x.history_frame + 1 == frame_serial && !CameraCutFrame();

  EndRendering(commands);
  if (!x.layouts_set) {
    x.layouts_set = true;
    Image* images[9] = {&x.depth,       &x.normals,  &x.edges,
                        &x.ao[0],       &x.ao[1],    &x.history[0],
                        &x.history[1],  &x.ao_depth, &x.no_ao};
    for (Image* image : images) {
      gpu::Layout layout = gpu::Layout::kUndefined;
      Transition(commands, image->image, gpu::kAspectColor, layout, gpu::Layout::kGeneral);
    }
  }
  auto barrier = [&] {
    commands->Barrier(gpu::kSyncComputeShader, gpu::kSyncComputeShader, {}, gpu::kAccessShaderWrite,
                      gpu::kAccessShaderRead | gpu::kAccessShaderWrite);
  };
  auto bind = [&](uint32_t set) {
    commands->BindSets(gpu::BindPoint::kCompute, x.layout, 0, {&x.sets[set], 1});
  };
  // AO depth first: the normals target's view distances over the view's
  // depth (shaders/xegtao/xegtao_depth.comp).
  {
    NormalsTarget* targets = NormalsFor(&main);
    gpu::TextureView* key = targets ? targets->image.view : nullptr;
    auto [it, added] = x.depth_sets.try_emplace(key, nullptr);
    if (added) {
      it->second = gpu_device->AllocateSet(x.depth_pool, x.depth_set_layout);
      if (!it->second) {
        SBX_LOG_ERROR("renderer: ao: no depth descriptor set for the {}", name);
      } else {
        gpu::TextureView* const views[4] = {g.depth.view, key, x.ao_depth.view, x.no_ao.view};
        gpu::BindingWrite writes[4];
        uint32_t count = 0;
        for (uint32_t i = 0; i < 4; i++) {
          if (i == 1 && key == nullptr) {
            continue;  // not read without a normals target
          }
          writes[count++] =
              i >= 2 ? TextureWrite(it->second, i, views[i], gpu::BindingType::kStorageTexture)
                     : TextureWrite(it->second, i, views[i]);
        }
        gpu_device->WriteBindings({writes, count});
      }
    }
    gpu::Pipeline* pipeline = !targets ? x.depth_pipeline
                              : targets->samples != gpu::SampleCount::k1
                                  ? x.depth_pipeline_normals_ms
                                  : x.depth_pipeline_normals;
    if (it->second && pipeline) {
      if (targets) {
        Transition(commands, targets->image.image, gpu::kAspectColor, targets->layout,
                   gpu::Layout::kShaderRead);
      }
      const float unpack[2] = {constants.DepthUnpackConsts.x, constants.DepthUnpackConsts.y};
      commands->BindPipeline(pipeline);
      commands->BindSets(gpu::BindPoint::kCompute, x.depth_layout, 0, {&it->second, 1});
      commands->PushConstants(x.depth_layout, gpu::kStageCompute, 0, sizeof(unpack), unpack);
      commands->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
      barrier();
    }
  }
  bind(0);
  commands->PushConstants(x.layout, gpu::kStageCompute, 0, sizeof(constants), &constants);
  constexpr uint32_t kGroup = XE_GTAO_NUMTHREADS_X;  // 8x8 threads
  static_assert(XE_GTAO_NUMTHREADS_X == XE_GTAO_NUMTHREADS_Y);
  // Depth MIPs: 2x2 pixels a thread.
  commands->BindPipeline(x.pipelines[0]);
  commands->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
  // Normals from depth; no barrier needed before it.
  commands->BindPipeline(x.pipelines[1]);
  commands->Dispatch((w + kGroup - 1) / kGroup, (h + kGroup - 1) / kGroup, 1);
  barrier();
  // Material normals merged over them where written.
  if (NormalsTarget* normals = NormalsFor(&main)) {
    if (MergeNormals(commands, view, *normals, w, h, constants.CameraTanHalfFOV.x,
                     constants.CameraTanHalfFOV.y)) {
      barrier();
      // MergeNormals bound its own set and constants.
      bind(0);
      commands->PushConstants(x.layout, gpu::kStageCompute, 0, sizeof(constants), &constants);
    }
  }
  if (cortao && !x.cortao_tried) {
    x.cortao_tried = true;
    x.cortao_ready = CreateCortaoResources(view);
    if (!x.cortao_ready) {
      SBX_LOG_ERROR("renderer: cortao: couldn't create the {}'s resources; XeGTAO there", name);
    }
  }
  if (cortao && x.cortao_ready) {
    const float tan_half_fov[2] = {constants.CameraTanHalfFOV.x, constants.CameraTanHalfFOV.y};
    RunCortao(commands, view, tan_half_fov, constants.FinalValuePower);
  } else {
    commands->BindPipeline(x.pipelines[2 + x.quality]);
    commands->Dispatch((w + kGroup - 1) / kGroup, (h + kGroup - 1) / kGroup, 1);
    barrier();
    // Without denoising, one pass still writes the final term.
    const uint32_t passes = uint32_t(std::max(x.denoise, 1));
    for (uint32_t pass = 0; pass < passes; pass++) {
      bind(pass % 2);  // reads ao[pass % 2], writes the other
      commands->BindPipeline(x.pipelines[pass + 1 == passes ? 7 : 6]);
      commands->Dispatch((w + 2 * kGroup - 1) / (2 * kGroup), (h + kGroup - 1) / kGroup, 1);
      barrier();
    }
    x.final_ao = passes % 2;
  }
  // Temporal: the final term blended into last frame's history.
  const uint32_t read = x.history_read, written = 1 - read;
  commands->BindPipeline(x.temporal_pipeline);
  commands->BindSets(gpu::BindPoint::kCompute, x.temporal_layout, 0,
                     {&x.temporal_sets[x.final_ao][read], 1});
  struct {
    float current_weight;
    float depth_tolerance;
    int32_t has_history;
  } temporal_constants{temporal ? std::max(x.temporal, 0.01f) : 1.0f,
                       XeGtao::kHistoryDepthTolerance, has_history ? 1 : 0};
  static_assert(sizeof(temporal_constants) == 12);
  commands->PushConstants(x.temporal_layout, gpu::kStageCompute, 0, sizeof(temporal_constants),
                          &temporal_constants);
  commands->Dispatch((w + kGroup - 1) / kGroup, (h + kGroup - 1) / kGroup, 1);
  x.history_read = written;
  x.history_frame = frame_serial;
  // History visible to the apply's pixel shader; earlier main-view drawing done first.
  commands->Barrier(gpu::kSyncComputeShader | gpu::kSyncColorOutput,
                    gpu::kSyncPixelShader | gpu::kSyncColorOutput, {},
                    gpu::kAccessShaderWrite | gpu::kAccessColorWrite,
                    gpu::kAccessShaderRead | gpu::kAccessColorRead | gpu::kAccessColorWrite);

  // --ssgi: the bounce from the view as drawn, before the AO darkens it.
  const float ndc_to_view[4] = {constants.NDCToViewMul.x, constants.NDCToViewMul.y,
                                constants.NDCToViewAdd.x, constants.NDCToViewAdd.y};
  const bool ssgi = SBX_GET(ssgi) && TraceSsgi(commands, main, view, ndc_to_view);

  // Applied to every sample under the light target's light:
  // color * ao + light * (1 - ao), with ao as the output alpha; color alpha kept.
  NormalsTarget* targets = NormalsFor(&main);
  gpu::TextureView* light_view = nullptr;
  bool light_multisampled = false;
  if (targets) {
    Transition(commands, targets->light.image, gpu::kAspectColor, targets->light_layout,
               gpu::Layout::kShaderRead);
    light_view = targets->light.view;
    light_multisampled = targets->samples != gpu::SampleCount::k1;
  } else {
    if (!no_light_ready) {
      no_light_ready = MakeNoLight(commands);
    }
    light_view = no_light_ready ? no_light.view : nullptr;
  }
  auto [it, added] =
      x.apply_pipelines.try_emplace({main.format, main.samples, light_multisampled}, nullptr);
  if (added) {
    gpu::BlendState blend;
    blend.enable = true;
    blend.src_color = gpu::BlendFactor::kOne;
    blend.dst_color = gpu::BlendFactor::kSrcAlpha;
    blend.color_op = gpu::BlendOp::kAdd;
    blend.src_alpha = gpu::BlendFactor::kZero;
    blend.dst_alpha = gpu::BlendFactor::kOne;
    blend.alpha_op = gpu::BlendOp::kAdd;
    blend.write_mask = gpu::kWriteR | gpu::kWriteG | gpu::kWriteB;
    it->second = MakeFullscreenPipeline(light_multisampled ? x.apply_pixel_ms : x.apply_pixel,
                                        x.apply_layout, main.format, main.samples, 1, nullptr,
                                        &blend);
    if (!it->second) {
      SBX_LOG_ERROR("renderer: ao: couldn't create the apply pipeline for format {}",
                    gpu::FormatName(main.format));
    }
  }
  gpu::BindingSet* apply_set = nullptr;
  if (light_view) {
    auto [set_it, set_added] = x.apply_light_sets.try_emplace({written, light_view}, nullptr);
    if (set_added) {
      set_it->second = gpu_device->AllocateSet(x.apply_pool, x.apply_set_layout);
      if (set_it->second) {
        Write({CombinedWrite(set_it->second, 0, x.history[written].view, resolve_sampler,
                             gpu::Layout::kGeneral),
               CombinedWrite(set_it->second, 1, light_view, resolve_sampler)});
      } else {
        SBX_LOG_ERROR("renderer: ao: no descriptor set for the {}'s apply", name);
      }
    }
    apply_set = set_it->second;
  }
  if (it->second && apply_set && x.strength > 0) {
    const gpu::Extent2D extent{std::min(w, main.extent.width), std::min(h, main.extent.height)};
    DrawIntoMainView(commands, main, extent, it->second, apply_set, &x.strength,
                     sizeof(x.strength), x.apply_layout);
  }
  if (ssgi) {
    ApplySsgi(commands, main, view);
  }
  x.applied_frame = frame_serial;
}

bool Passes::State::MergeNormals(gpu::CommandList* commands, ViewKind view, NormalsTarget& normals,
                                 uint32_t w, uint32_t h, float tan_half_x, float tan_half_y) {
  XeGtao& x = xegtaos[view];
  const DepthMotion& g = depth_motions[view];
  auto [it, added] = x.merge_sets.try_emplace(normals.image.view, nullptr);
  if (added) {
    it->second = gpu_device->AllocateSet(x.merge_pool, x.merge_set_layout);
    if (!it->second) {
      SBX_LOG_ERROR("renderer: ao: no descriptor set for the {}'s normals target",
                    kViewNames[view]);
    } else {
      Write({TextureWrite(it->second, 0, normals.image.view),
             TextureWrite(it->second, 1, x.normals.view, gpu::BindingType::kStorageTexture),
             TextureWrite(it->second, 2, x.depth_mip_views[0], gpu::BindingType::kStorageTexture)});
    }
  }
  const bool multisampled = normals.samples != gpu::SampleCount::k1;
  gpu::Pipeline* pipeline = multisampled ? x.merge_pipeline_ms : x.merge_pipeline;
  if (!it->second || !pipeline) {
    return false;
  }
  if (!x.logged_normals) {
    x.logged_normals = true;
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: ao: the {}'s materials' normals ({} samples) merged over "
                    "the ones from depth",
                    kViewNames[view], int(normals.samples));
  }
  Transition(commands, normals.image.image, gpu::kAspectColor, normals.layout,
             gpu::Layout::kShaderRead);
  // World to XeGTAO view space: the game's view is row-vector, so column j of
  // its rotation is view axis j; z flipped to point away from the eye if the
  // projection looks down -z (w = -z there).
  struct {
    float rows[3][4];
    float tan_half[2];
    float pixel_size[2];
  } c{};
  static_assert(sizeof(c) == 64);
  const float z_sign = g.projection[2 * 4 + 3] < 0.0f ? -1.0f : 1.0f;
  for (int j = 0; j < 3; j++) {
    for (int i = 0; i < 3; i++) {
      c.rows[j][i] = g.view[i * 4 + j] * (j == 2 ? z_sign : 1.0f);
    }
  }
  c.tan_half[0] = tan_half_x;
  c.tan_half[1] = tan_half_y;
  c.pixel_size[0] = 1.0f / float(w);
  c.pixel_size[1] = 1.0f / float(h);
  commands->BindPipeline(pipeline);
  commands->BindSets(gpu::BindPoint::kCompute, x.merge_layout, 0, {&it->second, 1});
  commands->PushConstants(x.merge_layout, gpu::kStageCompute, 0, sizeof(c), &c);
  commands->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
  return true;
}

void Passes::State::FreeImage(Image& image) {
  gpu::DestroyAndClear(gpu_device, image.view);
  if (image.image) {
    gpu_memory::Freed(gpu_memory::Kind::kImage, image.image->allocated());
  }
  gpu::DestroyAndClear(gpu_device, image.image);
}

void Passes::State::FreeBuffer(gpu::Buffer*& buffer) {
  if (buffer) {
    gpu_memory::Freed(gpu_memory::Kind::kOther, buffer->allocated());
  }
  gpu::DestroyAndClear(gpu_device, buffer);
}

// An AA view back to unmade (its sets point at its main view's samples).
void Passes::State::ResetAaView(AaView& view) {
  Cmaa2& c = view.cmaa;
  for (Image* image : {&c.input, &c.output, &c.edges, &c.heads}) {
    FreeImage(*image);
  }
  for (gpu::Buffer*& buffer : c.buffers) {
    FreeBuffer(buffer);
  }
  for (auto& [bits, pipelines] : c.by_threshold) {
    for (gpu::Pipeline*& pipeline : pipelines) {
      gpu::DestroyAndClear(gpu_device, pipeline);
    }
  }
  for (gpu::Shader*& module : c.modules) {
    gpu::DestroyAndClear(gpu_device, module);
  }
  gpu::DestroyAndClear(gpu_device, c.pool);
  gpu::DestroyAndClear(gpu_device, c.layout);
  gpu::DestroyAndClear(gpu_device, c.set_layout);
  c = Cmaa2{};
  Fxaa& f = view.fxaa;
  FreeImage(f.input);
  gpu::DestroyAndClear(gpu_device, f.pipeline);
  gpu::DestroyAndClear(gpu_device, f.pixel);
  gpu::DestroyAndClear(gpu_device, f.pool);
  gpu::DestroyAndClear(gpu_device, f.sampler);
  f = Fxaa{};
  AaShared& a = view.shared;
  gpu::DestroyAndClear(gpu_device, a.in_pipeline);
  gpu::DestroyAndClear(gpu_device, a.out_pipeline);
  gpu::DestroyAndClear(gpu_device, a.in_pixel);
  gpu::DestroyAndClear(gpu_device, a.out_pixel);
  gpu::DestroyAndClear(gpu_device, a.pool);
  a = AaShared{};
}

// --msaa changed between frames. The targets the game draws with MSAA (the
// 3D views) whose sample count differs are dropped once the GPU is idle, with
// what was made for them: their normals and light targets, the AA, final
// passes and frame blend drawing into their samples, and XeGTAO's sets on
// their views. The next draws make them again; what they held is lost for
// the frame (the 3D views are drawn again each frame).
void Passes::State::RemakeMultisampledTargets() {
  const size_t dropped = DropTargets([&](const Target& t) {
    return t.surface.msaa != 0 && !t.upscale_full &&
           (!t.image.image || t.samples != SampleCount(t.surface.msaa));
  });
  if (dropped) {
    SBX_LOG_INFO("renderer: msaa: {} targets made again", dropped);
  }
}

size_t Passes::State::DropTargets(const std::function<bool(const Target&)>& drop) {
  std::vector<const Target*> dropped;
  for (const auto& [key, t] : targets) {
    if (drop(t)) {
      dropped.push_back(&t);
    }
  }
  if (dropped.empty()) {
    return 0;
  }
  gpu_device->WaitIdle();
  auto is_dropped = [&](const Target* t) {
    return std::find(dropped.begin(), dropped.end(), t) != dropped.end();
  };
  for (auto it = normals_targets.begin(); it != normals_targets.end();) {
    if (is_dropped(it->first)) {
      FreeImage(it->second.image);
      FreeImage(it->second.light);
      it = normals_targets.erase(it);
    } else {
      ++it;
    }
  }
  for (auto it = tiled_aa.begin(); it != tiled_aa.end();) {
    if (is_dropped(it->first)) {
      ResetAaView(it->second);
      it = tiled_aa.erase(it);
    } else {
      ++it;
    }
  }
  ResetAaView(race_aa);
  FreeFinalPasses(final_passes);
  for (auto it = tiled_final.begin(); it != tiled_final.end();) {
    if (is_dropped(it->first)) {
      FreeFinalPasses(it->second);
      it = tiled_final.erase(it);
    } else {
      ++it;
    }
  }
  {
    FrameBlend& b = frame_blend;
    FreeImage(b.ring);
    gpu::DestroyAndClear(gpu_device, b.pipeline);
    gpu::DestroyAndClear(gpu_device, b.pixel);
    gpu::DestroyAndClear(gpu_device, b.pool);
    FrameBlend kept;  // the settings stay
    kept.shutter = b.shutter;
    kept.strength = b.strength;
    kept.inner = b.inner;
    kept.outer = b.outer;
    b = kept;
  }
  for (XeGtao& x : xegtaos) {
    for (gpu::BindingPool* pool : {x.depth_pool, x.merge_pool, x.apply_pool}) {
      if (pool) {
        gpu_device->ResetPool(pool);
      }
    }
    x.depth_sets.clear();
    x.merge_sets.clear();
    x.apply_light_sets.clear();
  }
  for (Target** pointer : {&bound_color, &bound_depth, &main_view, &front, &last_front,
                           &final_color_target}) {
    if (is_dropped(*pointer)) {
      *pointer = nullptr;
    }
  }
  if (is_dropped(id_target)) {
    id_target = nullptr;
  }
  for (auto it = targets.begin(); it != targets.end();) {
    Target& t = it->second;
    if (!is_dropped(&t)) {
      ++it;
      continue;
    }
    if (t.sample_view != t.image.view) {
      gpu::DestroyAndClear(gpu_device, t.sample_view);
    }
    FreeImage(t.image);
    it = targets.erase(it);
  }
  recorded.valid = false;
  return dropped.size();
}

// A view's depth and motion back to unmade (its size changed); the next
// frame makes them again.
void Passes::State::ReleaseDepthMotion(ViewKind view) {
  DepthMotion& g = depth_motions[view];
  for (Image* image : {&g.depth, &g.velocity, &g.upscale_depth, &g.ids, &g.ids_depth}) {
    FreeImage(*image);
  }
  for (gpu::Pipeline** pipeline : {&g.build_pipeline, &g.build_pipeline_ms}) {
    gpu::DestroyAndClear(gpu_device, *pipeline);
  }
  for (gpu::Shader** shader : {&g.build_pixel, &g.build_pixel_ms}) {
    gpu::DestroyAndClear(gpu_device, *shader);
  }
  gpu::DestroyAndClear(gpu_device, g.build_layout);
  gpu::DestroyAndClear(gpu_device, g.build_set_layout);
  g = DepthMotion{};
}

// A view's AO back to unmade (its size changed), its settings kept.
bool Passes::State::CreateSsgiResources(ViewKind view, const Target& main) {
  XeGtao& x = xegtaos[view];
  const uint32_t w = x.extent.width, h = x.extent.height;
  x.ssgi_half = {std::max((w + 1) / 2, 1u), std::max((h + 1) / 2, 1u)};
  constexpr uint32_t kStored = gpu::kTextureStorage | gpu::kTextureSampled;
  if (!CreateImage(x.ssgi_radiance, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR16G16B16A16Float, {w, h, 1}, 1,
                   gpu::kTextureSampled | gpu::kTextureCopyDest, gpu::kAspectColor) ||
      !CreateImage(x.ssgi_bounce, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR16G16B16A16Float, {x.ssgi_half.width, x.ssgi_half.height, 1},
                   1, kStored, gpu::kAspectColor)) {
    return false;
  }
  for (Image& history : x.ssgi_history) {
    if (!CreateImage(history, gpu::TextureType::k2D, gpu::ViewType::k2D,
                     gpu::Format::kR16G16B16A16Float,
                     {x.ssgi_half.width, x.ssgi_half.height, 1}, 1, kStored, gpu::kAspectColor)) {
      return false;
    }
  }
  gpu::SamplerDesc linear;
  linear.mag = linear.min = gpu::Filter::kLinear;
  linear.address_u = linear.address_v = linear.address_w = gpu::AddressMode::kClampToEdge;
  x.ssgi_linear = gpu_device->CreateSampler(linear);
  constexpr auto kCombined = gpu::BindingType::kCombinedTextureSampler;
  constexpr auto kSampled = gpu::BindingType::kSampledTexture;
  constexpr auto kStorage = gpu::BindingType::kStorageTexture;
  x.ssgi_trace_set_layout = MakeBindingLayout({{0, kSampled, 1, gpu::kStageCompute},
                                               {1, kSampled, 1, gpu::kStageCompute},
                                               {2, kCombined, 1, gpu::kStageCompute},
                                               {3, kStorage, 1, gpu::kStageCompute}});
  x.ssgi_temporal_set_layout = MakeBindingLayout({{0, kCombined, 1, gpu::kStageCompute},
                                                  {1, kCombined, 1, gpu::kStageCompute},
                                                  {2, kCombined, 1, gpu::kStageCompute},
                                                  {3, kStorage, 1, gpu::kStageCompute}});
  x.ssgi_apply_set_layout = MakeBindingLayout(
      {{0, kCombined, 1, gpu::kStagePixel}, {1, kCombined, 1, gpu::kStagePixel}});
  if (!x.ssgi_linear || !x.ssgi_trace_set_layout || !x.ssgi_temporal_set_layout ||
      !x.ssgi_apply_set_layout) {
    return false;
  }
  x.ssgi_trace_layout = MakePipelineLayout({x.ssgi_trace_set_layout}, {gpu::kStageCompute, 0, 32});
  x.ssgi_temporal_layout =
      MakePipelineLayout({x.ssgi_temporal_set_layout}, {gpu::kStageCompute, 0, 8});
  x.ssgi_apply_layout = MakePipelineLayout({x.ssgi_apply_set_layout}, {gpu::kStagePixel, 0, 16});
  x.ssgi_pool = MakePool(5, {{kSampled, 2}, {kCombined, 12}, {kStorage, 3}});
  if (!x.ssgi_trace_layout || !x.ssgi_temporal_layout || !x.ssgi_apply_layout || !x.ssgi_pool) {
    return false;
  }
  x.ssgi_trace_set = gpu_device->AllocateSet(x.ssgi_pool, x.ssgi_trace_set_layout);
  for (uint32_t i = 0; i < 2; i++) {
    x.ssgi_temporal_sets[i] = gpu_device->AllocateSet(x.ssgi_pool, x.ssgi_temporal_set_layout);
    x.ssgi_apply_sets[i] = gpu_device->AllocateSet(x.ssgi_pool, x.ssgi_apply_set_layout);
    if (!x.ssgi_temporal_sets[i] || !x.ssgi_apply_sets[i]) {
      return false;
    }
  }
  if (!x.ssgi_trace_set) {
    return false;
  }
  const DepthMotion& g = depth_motions[view];
  constexpr gpu::Layout kGeneral = gpu::Layout::kGeneral;
  std::vector<gpu::BindingWrite> writes = {
      TextureWrite(x.ssgi_trace_set, 0, x.depth.view, kSampled, nullptr, kGeneral),
      TextureWrite(x.ssgi_trace_set, 1, x.normals.view, kSampled, nullptr, kGeneral),
      CombinedWrite(x.ssgi_trace_set, 2, x.ssgi_radiance.view, x.ssgi_linear),
      TextureWrite(x.ssgi_trace_set, 3, x.ssgi_bounce.view, kStorage, nullptr, kGeneral)};
  for (uint32_t i = 0; i < 2; i++) {
    // Reads history[i], writes the other; the apply reads history[i].
    gpu::BindingSet* t = x.ssgi_temporal_sets[i];
    writes.push_back(CombinedWrite(t, 0, x.ssgi_bounce.view, resolve_sampler, kGeneral));
    writes.push_back(CombinedWrite(t, 1, g.velocity.view, x.ssgi_linear));
    writes.push_back(CombinedWrite(t, 2, x.ssgi_history[i].view, x.ssgi_linear, kGeneral));
    writes.push_back(TextureWrite(t, 3, x.ssgi_history[1 - i].view, kStorage, nullptr, kGeneral));
    writes.push_back(
        CombinedWrite(x.ssgi_apply_sets[i], 0, x.ssgi_history[i].view, x.ssgi_linear, kGeneral));
    writes.push_back(CombinedWrite(x.ssgi_apply_sets[i], 1, x.ssgi_radiance.view,
                                   resolve_sampler));
  }
  gpu_device->WriteBindings(writes);
  gpu::Shader* trace =
      MakeShader(gpu::kStageCompute, k_ssgi_trace_comp, sizeof(k_ssgi_trace_comp));
  gpu::Shader* temporal =
      MakeShader(gpu::kStageCompute, k_ssgi_temporal_comp, sizeof(k_ssgi_temporal_comp));
  x.ssgi_apply_pixel =
      MakeShader(gpu::kStagePixel, k_ssgi_apply_frag, sizeof(k_ssgi_apply_frag));
  if (!trace || !temporal || !x.ssgi_apply_pixel) {
    return false;
  }
  x.ssgi_trace = MakeCompute(trace, x.ssgi_trace_layout);
  x.ssgi_temporal = MakeCompute(temporal, x.ssgi_temporal_layout);
  gpu_device->Destroy(trace);
  gpu_device->Destroy(temporal);
  (void)main;
  return x.ssgi_trace && x.ssgi_temporal;
}

bool Passes::State::TraceSsgi(gpu::CommandList* commands, Target& main, ViewKind view,
                              const float ndc_to_view[4]) {
  XeGtao& x = xegtaos[view];
  if (!x.ssgi_tried) {
    x.ssgi_tried = true;
    x.ssgi_ready = CreateSsgiResources(view, main);
    if (!x.ssgi_ready) {
      SBX_LOG_ERROR("renderer: ssgi: couldn't create the {}'s resources; off there",
                    kViewNames[view]);
    }
  }
  if (!x.ssgi_ready) {
    return false;
  }
  const uint32_t w = x.extent.width, h = x.extent.height;
  EndRendering(commands);
  if (!x.ssgi_layouts_set) {
    x.ssgi_layouts_set = true;
    for (Image* image : {&x.ssgi_bounce, &x.ssgi_history[0], &x.ssgi_history[1]}) {
      gpu::Layout layout = gpu::Layout::kUndefined;
      Transition(commands, image->image, gpu::kAspectColor, layout, gpu::Layout::kGeneral);
    }
  }
  // The view's light, before the AO.
  Transition(commands, main.image.image, gpu::kAspectColor, main.layout, gpu::Layout::kCopySource);
  Transition(commands, x.ssgi_radiance.image, gpu::kAspectColor, x.ssgi_radiance_layout,
             gpu::Layout::kCopyDest);
  gpu::TextureCopy copy;
  copy.src = copy.dst = {gpu::kAspectColor, 0, 0, 1};
  copy.extent = {std::min(w, main.extent.width), std::min(h, main.extent.height), 1};
  if (main.samples == gpu::SampleCount::k1 && main.format == gpu::Format::kR16G16B16A16Float) {
    commands->CopyTexture(main.image.image, gpu::Layout::kCopySource, x.ssgi_radiance.image,
                          gpu::Layout::kCopyDest, {&copy, 1});
  } else if (main.format == gpu::Format::kR16G16B16A16Float) {
    commands->ResolveTexture(main.image.image, gpu::Layout::kCopySource, x.ssgi_radiance.image,
                             gpu::Layout::kCopyDest, copy.src, copy.dst, copy.src_offset,
                             copy.dst_offset, copy.extent);
  } else {
    gpu::TextureBlit blit;
    blit.src_offsets[1] = blit.dst_offsets[1] = {int32_t(copy.extent.width),
                                                 int32_t(copy.extent.height), 1};
    if (main.samples != gpu::SampleCount::k1) {
      Transition(commands, x.ssgi_radiance.image, gpu::kAspectColor, x.ssgi_radiance_layout,
                 gpu::Layout::kShaderRead);
      return false;  // another format with MSAA: not taken
    }
    commands->BlitTexture(main.image.image, gpu::Layout::kCopySource, x.ssgi_radiance.image,
                          gpu::Layout::kCopyDest, {&blit, 1}, gpu::Filter::kNearest);
  }
  Transition(commands, x.ssgi_radiance.image, gpu::kAspectColor, x.ssgi_radiance_layout,
             gpu::Layout::kShaderRead);
  // The bounce.
  struct {
    float mul[2], add[2], pixel_size[2];
    float radius;
    uint32_t frame;
  } trace_constants{{ndc_to_view[0], ndc_to_view[1]},
                    {ndc_to_view[2], ndc_to_view[3]},
                    {1.0f / float(w), 1.0f / float(h)},
                    XeGtao::kSsgiRadius,
                    x.ssgi_noise++};
  static_assert(sizeof(trace_constants) == 32);
  commands->BindPipeline(x.ssgi_trace);
  commands->BindSets(gpu::BindPoint::kCompute, x.ssgi_trace_layout, 0, {&x.ssgi_trace_set, 1});
  commands->PushConstants(x.ssgi_trace_layout, gpu::kStageCompute, 0, sizeof(trace_constants),
                          &trace_constants);
  commands->Dispatch((x.ssgi_half.width + 7) / 8, (x.ssgi_half.height + 7) / 8, 1);
  commands->Barrier(gpu::kSyncComputeShader, gpu::kSyncComputeShader, {}, gpu::kAccessShaderWrite,
                    gpu::kAccessShaderRead | gpu::kAccessShaderWrite);
  // Its history.
  const bool has_history = x.ssgi_frame != 0 && x.ssgi_frame + 1 == frame_serial &&
                           !CameraCutFrame();
  struct {
    float current_weight;
    int32_t has_history;
  } temporal_constants{0.1f, has_history ? 1 : 0};
  commands->BindPipeline(x.ssgi_temporal);
  commands->BindSets(gpu::BindPoint::kCompute, x.ssgi_temporal_layout, 0,
                     {&x.ssgi_temporal_sets[x.ssgi_read], 1});
  commands->PushConstants(x.ssgi_temporal_layout, gpu::kStageCompute, 0,
                          sizeof(temporal_constants), &temporal_constants);
  commands->Dispatch((x.ssgi_half.width + 7) / 8, (x.ssgi_half.height + 7) / 8, 1);
  x.ssgi_read = 1 - x.ssgi_read;  // what was written
  x.ssgi_frame = frame_serial;
  commands->Barrier(gpu::kSyncComputeShader, gpu::kSyncPixelShader | gpu::kSyncComputeShader, {},
                    gpu::kAccessShaderWrite, gpu::kAccessShaderRead);
  return true;
}

void Passes::State::ApplySsgi(gpu::CommandList* commands, Target& main, ViewKind view) {
  XeGtao& x = xegtaos[view];
  const float strength = XeGtao::kSsgiStrength;
  gpu::Pipeline*& pipeline = x.ssgi_apply[{main.format, main.samples}];
  if (!pipeline) {
    gpu::BlendState blend;
    blend.enable = true;
    blend.src_color = gpu::BlendFactor::kOne;
    blend.dst_color = gpu::BlendFactor::kOne;
    blend.color_op = gpu::BlendOp::kAdd;
    blend.src_alpha = gpu::BlendFactor::kZero;
    blend.dst_alpha = gpu::BlendFactor::kOne;
    blend.alpha_op = gpu::BlendOp::kAdd;
    blend.write_mask = gpu::kWriteR | gpu::kWriteG | gpu::kWriteB;
    pipeline = MakeFullscreenPipeline(x.ssgi_apply_pixel, x.ssgi_apply_layout, main.format,
                                      main.samples, 1, nullptr, &blend);
    if (!pipeline) {
      return;
    }
  }
  const uint32_t w = x.extent.width, h = x.extent.height;
  struct {
    float pixel_size[2];
    float strength;
    int32_t debug;
  } constants{{1.0f / float(w), 1.0f / float(h)}, strength, 0};
  const gpu::Extent2D extent{std::min(w, main.extent.width), std::min(h, main.extent.height)};
  DrawIntoMainView(commands, main, extent, pipeline, x.ssgi_apply_sets[x.ssgi_read], &constants,
                   sizeof(constants), x.ssgi_apply_layout);
}

void Passes::State::ReleaseXeGtao(ViewKind view) {
  XeGtao& x = xegtaos[view];
  for (gpu::TextureView*& v : x.depth_mip_views) {
    gpu::DestroyAndClear(gpu_device, v);
  }
  for (gpu::TextureView*& v : x.cortao_mip_views) {
    gpu::DestroyAndClear(gpu_device, v);
  }
  for (Image* image : {&x.depth, &x.normals, &x.edges, &x.ao[0], &x.ao[1], &x.ao_depth, &x.no_ao,
                       &x.history[0], &x.history[1], &x.cortao_packed, &x.ssgi_radiance,
                       &x.ssgi_bounce, &x.ssgi_history[0], &x.ssgi_history[1]}) {
    FreeImage(*image);
  }
  for (auto* pipelines : {&x.ssgi_apply, &x.ssgi_debug}) {
    for (auto& [key, pipeline] : *pipelines) {
      gpu::DestroyAndClear(gpu_device, pipeline);
    }
  }
  for (gpu::Pipeline** pipeline : {&x.ssgi_trace, &x.ssgi_temporal}) {
    gpu::DestroyAndClear(gpu_device, *pipeline);
  }
  gpu::DestroyAndClear(gpu_device, x.ssgi_apply_pixel);
  for (gpu::PipelineLayout** layout :
       {&x.ssgi_trace_layout, &x.ssgi_temporal_layout, &x.ssgi_apply_layout}) {
    gpu::DestroyAndClear(gpu_device, *layout);
  }
  for (gpu::BindingLayout** layout :
       {&x.ssgi_trace_set_layout, &x.ssgi_temporal_set_layout, &x.ssgi_apply_set_layout}) {
    gpu::DestroyAndClear(gpu_device, *layout);
  }
  gpu::DestroyAndClear(gpu_device, x.ssgi_pool);
  gpu::DestroyAndClear(gpu_device, x.ssgi_linear);
  FreeBuffer(x.cortao_table);
  for (gpu::Pipeline*& pipeline : x.pipelines) {
    gpu::DestroyAndClear(gpu_device, pipeline);
  }
  for (gpu::Pipeline*& pipeline : x.cortao_main) {
    gpu::DestroyAndClear(gpu_device, pipeline);
  }
  for (auto& [key, pipeline] : x.apply_pipelines) {
    gpu::DestroyAndClear(gpu_device, pipeline);
  }
  for (auto& [key, pipeline] : x.debug_pipelines) {
    gpu::DestroyAndClear(gpu_device, pipeline);
  }
  for (gpu::Pipeline** pipeline :
       {&x.depth_pipeline, &x.depth_pipeline_normals, &x.depth_pipeline_normals_ms,
        &x.temporal_pipeline, &x.cortao_prepass, &x.cortao_filter, &x.merge_pipeline,
        &x.merge_pipeline_ms}) {
    gpu::DestroyAndClear(gpu_device, *pipeline);
  }
  for (gpu::Shader** shader : {&x.apply_pixel, &x.debug_pixel, &x.apply_pixel_ms}) {
    gpu::DestroyAndClear(gpu_device, *shader);
  }
  for (gpu::PipelineLayout** layout :
       {&x.depth_layout, &x.layout, &x.temporal_layout, &x.debug_layout, &x.cortao_prepass_layout,
        &x.cortao_main_layout, &x.cortao_filter_layout, &x.merge_layout, &x.apply_layout}) {
    gpu::DestroyAndClear(gpu_device, *layout);
  }
  for (gpu::BindingLayout** layout :
       {&x.depth_set_layout, &x.set_layout, &x.temporal_set_layout, &x.debug_set_layout,
        &x.cortao_prepass_set_layout, &x.cortao_main_set_layout, &x.cortao_filter_set_layout,
        &x.merge_set_layout, &x.apply_set_layout}) {
    gpu::DestroyAndClear(gpu_device, *layout);
  }
  for (gpu::BindingPool** pool :
       {&x.depth_pool, &x.pool, &x.cortao_pool, &x.merge_pool, &x.apply_pool}) {
    gpu::DestroyAndClear(gpu_device, *pool);
  }
  for (gpu::Sampler** sampler : {&x.sampler, &x.cortao_sampler}) {
    gpu::DestroyAndClear(gpu_device, *sampler);
  }
  XeGtao kept;  // the settings stay
  kept.enabled = x.enabled;
  kept.quality = x.quality;
  kept.denoise = x.denoise;
  kept.radius = x.radius;
  kept.strength = x.strength;
  kept.debug = x.debug;
  kept.temporal = x.temporal;
  x = kept;
}

// --render_scale changed (or native AA to upscaling and back): the race main
// view's render-size targets dropped (the next draws make them at the new
// size), and the race view's depth and motion and AO, sized to them.
void Passes::State::SetUpscaleRatio(float ratio) {
  ratio = std::clamp(ratio, 0.25f, 2.0f);
  const Scale2 render_scale{main_view_scale.x * ratio, main_view_scale.y * ratio};
  if (ratio == upscale_ratio && render_scale == main_view_render_scale) {
    return;
  }
  upscale_ratio = ratio;
  main_view_render_scale = render_scale;
  gpu_device->WaitIdle();
  DropTargets([](const Target& t) { return t.render_res; });
  for (ViewKind view : {kRaceView, kMenuView}) {
    ReleaseDepthMotion(view);
    ReleaseXeGtao(view);
  }
  logged_upscale_skip = false;
  jitter_index = 0;
  const gpu::Extent2D drawn =
      ScaledBy(gpu::Extent2D{kMainViewWidth, kMainViewHeight}, main_view_render_scale);
  SBX_LOG_INFO("renderer: upscaler: the race view drawn at {}x{} ({:.0f}% a side; the "
               "garage's at the same share)",
               drawn.width, drawn.height, ratio * 100.0f);
}

Passes::State::NormalsTarget* Passes::State::NormalsFor(const Target* color) {
  if (!color || color->depth) {
    return nullptr;
  }
  const ViewKind view = ViewOf(*color);
  if (view == kViewKinds || !xegtaos[view].enabled || !xegtaos[view].material_normals) {
    return nullptr;
  }
  auto [it, added] = normals_targets.try_emplace(color);
  NormalsTarget& n = it->second;
  if (added) {
    n.samples = color->samples;
    const gpu::Extent3D size{color->extent.width, color->extent.height, 1};
    constexpr uint32_t kUsage = gpu::kTextureColorTarget | gpu::kTextureSampled;
    n.ready = CreateImage(n.image, gpu::TextureType::k2D, gpu::ViewType::k2D, kNormalsFormat, size,
                          1, kUsage, gpu::kAspectColor, 0, color->samples) &&
              CreateImage(n.light, gpu::TextureType::k2D, gpu::ViewType::k2D, kLightFormat, size, 1,
                          kUsage, gpu::kAspectColor, 0, color->samples);
    if (n.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: ao: view targets for the {} ({}x{}, {} samples)",
                      kViewNames[view], color->extent.width, color->extent.height,
                      int(color->samples));
    } else {
      SBX_LOG_ERROR("renderer: ao: couldn't make the {}'s view targets",
                    kViewNames[view]);
    }
  }
  return n.ready ? &n : nullptr;
}

const Passes::State::ShaderInfo& Passes::State::InfoOf(const TranslatedShader& shader) {
  auto [it, added] = shader_infos.try_emplace(&shader);
  ShaderInfo& info = it->second;
  // Ports only: a translated shader's locations 1 and 2 are the game's other render targets.
  if (!added || shader.port_hash == 0 || (shader.writes_color_targets & 6)) {
    return info;
  }
  // SPIR-V scan: OpDecorate (71) Location (30) / SpecId (1), OpVariable (59)
  // storage class Output (3), OpSpecConstant (50) defaults.
  std::unordered_map<uint32_t, uint32_t> locations, spec_ids, spec_values;
  std::unordered_set<uint32_t> outputs;
  const std::vector<uint32_t>& words = shader.spirv;
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16, op = words[i] & 0xFFFF;
    if (count == 0 || i + count > words.size()) {
      break;
    }
    if (op == 71 && count >= 4 && words[i + 2] == 30) {
      locations[words[i + 1]] = words[i + 3];
    } else if (op == 71 && count >= 4 && words[i + 2] == 1) {
      spec_ids[words[i + 3]] = words[i + 1];
    } else if (op == 59 && count >= 4 && words[i + 3] == 3) {
      outputs.insert(words[i + 2]);
    } else if (op == 50 && count >= 4) {
      spec_values[words[i + 2]] = words[i + 3];
    }
    i += count;
  }
  for (const auto& [id, location] : locations) {
    if (outputs.count(id)) {
      info.writes_normal |= location == 1;
      info.writes_light |= location == 2;
    }
  }
  info.writes_light &= spec_ids.count(900) != 0;
  if (auto family = spec_ids.find(901); family != spec_ids.end()) {
    if (auto value = spec_values.find(family->second); value != spec_values.end() &&
                                                       value->second <= kModelLitGlassWhenBlended) {
      info.family = ShaderFamily(value->second);
    }
  }
  return info;
}

bool Passes::State::MotionWanted(uint32_t view) const {
  return xegtaos[view].enabled || (upscale && (view == kRaceView || view == kMenuView));
}

void Passes::State::XeGTAOAtResolve(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                                    Target& main, ViewKind view) {
  BuildDepthMotion(commands, base, device, view);
  ApplyXeGTAO(commands, main, view);
}

bool Passes::State::MakeNoLight(gpu::CommandList* commands) {
  if (!CreateImage(no_light, gpu::TextureType::k2D, gpu::ViewType::k2D, kLightFormat, {1, 1, 1}, 1,
                   gpu::kTextureSampled | gpu::kTextureCopyDest, gpu::kAspectColor)) {
    return false;
  }
  EndRendering(commands);
  gpu::Layout layout = gpu::Layout::kUndefined;
  Transition(commands, no_light.image, gpu::kAspectColor, layout, gpu::Layout::kCopyDest);
  const float black[4] = {};
  gpu::ClearRange range{gpu::kAspectColor, 0, 1, 0, 1};
  commands->ClearColorTexture(no_light.image, gpu::Layout::kCopyDest, black, range);
  Transition(commands, no_light.image, gpu::kAspectColor, layout, gpu::Layout::kShaderRead);
  return true;
}

void Passes::State::DrawXeGTAODebug(gpu::CommandList* commands, Target& target,
                                    gpu::Extent2D extent) {
  XeGtao* applied = nullptr;
  for (XeGtao& candidate : xegtaos) {
    if (candidate.ready && candidate.applied_frame == frame_serial) {
      applied = &candidate;
      break;
    }
  }
  if (!applied || applied->debug <= 0) {
    return;
  }
  XeGtao& x = *applied;
  if (x.debug == 5) {
    // --ao_debug=5: what the SSGI adds (ssgi_apply.frag's debug).
    if (x.ssgi_ready && x.ssgi_frame == frame_serial) {
      gpu::Pipeline*& pipeline = x.ssgi_debug[{target.format, target.samples}];
      if (!pipeline) {
        pipeline = MakeFullscreenPipeline(x.ssgi_apply_pixel, x.ssgi_apply_layout, target.format,
                                          target.samples);
      }
      struct {
        float pixel_size[2];
        float strength;
        int32_t debug;
      } constants{{1.0f / float(extent.width), 1.0f / float(extent.height)},
                  XeGtao::kSsgiStrength, 1};
      if (pipeline) {
        DrawIntoMainView(commands, target, extent, pipeline, x.ssgi_apply_sets[x.ssgi_read],
                         &constants, sizeof(constants), x.ssgi_apply_layout);
      }
    }
    return;
  }
  auto [it, added] = x.debug_pipelines.try_emplace({target.format, target.samples}, nullptr);
  if (added) {
    it->second = MakeFullscreenPipeline(x.debug_pixel, x.debug_layout, target.format,
                                        target.samples);
  }
  if (!it->second) {
    return;
  }
  EndRendering(commands);
  Transition(commands, target.image.image, gpu::kAspectColor, target.layout,
             gpu::Layout::kColorTarget);
  gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = target.image.view;
  info.colors[0].load = gpu::LoadOp::kLoad;
  commands->BeginRendering(info);
  gpu::Viewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(it->second);
  commands->BindSets(gpu::BindPoint::kGraphics, x.debug_layout, 0,
                     {&x.debug_sets[x.history_read], 1});
  struct {
    float extent[2];
    int32_t mode;
  } constants{{float(extent.width), float(extent.height)}, x.debug};
  static_assert(sizeof(constants) == 12);
  commands->PushConstants(x.debug_layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
}

gpu::Pipeline* Passes::State::GetResolvePipeline(gpu::Format format, bool multisample) {
  auto [it, added] = resolve_pipelines.try_emplace({format, multisample}, nullptr);
  if (!added) {
    return it->second;
  }
  it->second = MakeFullscreenPipeline(multisample ? resolve_pixel_ms : resolve_pixel,
                                      resolve_layout, format, gpu::SampleCount::k1);
  if (!it->second) {
    SBX_LOG_ERROR("renderer: couldn't create a resolve pipeline for format {}",
                  gpu::FormatName(format));
  }
  return it->second;
}

gpu::Pipeline* Passes::State::MakeFullscreenPipeline(gpu::Shader* pixel,
                                                     gpu::PipelineLayout* layout,
                                                     gpu::Format format, gpu::SampleCount samples,
                                                     uint32_t count, const gpu::Format* formats,
                                                     const gpu::BlendState* blending) {
  if (!formats) {
    formats = &format;
    count = 1;
  }
  gpu::GraphicsPipelineDesc info;
  info.layout = layout;
  info.vertex.shader = resolve_vertex;
  info.pixel.shader = pixel;
  info.topology = gpu::Topology::kTriangleList;
  info.cull = gpu::CullMode::kNone;
  info.samples = samples;
  info.color_count = count;
  for (uint32_t i = 0; i < count; i++) {
    info.color_formats[i] = formats[i];
    info.blend[i] = blending ? *blending : gpu::BlendState{};
  }
  info.dynamic_bias_and_blend = false;
  return gpu_device->CreateGraphicsPipeline(info);
}

bool Passes::State::ResolveInto(gpu::CommandList* commands, uint8_t* base, Target& source,
                                uint32_t destination, const int32_t* rect, const int32_t* point,
                                uint32_t flags) {
  // The destination texture's fetch constant (+28..+48), addresses made
  // physical as SetTexture does.
  uint32_t fetch[6];
  for (uint32_t k = 0; k < 6; k++) {
    fetch[k] = guest::LoadU32(base, destination + 28 + 4 * k);
  }
  fetch[1] = (fetch[1] & 0xFFFu) | GpuPhysicalAddress(fetch[1] & 0xFFFFF000u);
  fetch[5] = (fetch[5] & 0xFFFu) | GpuPhysicalAddress(fetch[5] & 0xFFFFF000u);
  return ResolveFetch(commands, base, source, fetch, rect, point, flags);
}

bool Passes::State::ResolveFetch(gpu::CommandList* commands, uint8_t* base, Target& source,
                                 const uint32_t fetch[6], const int32_t* rect,
                                 const int32_t* point, uint32_t flags) {
  boxed = aspect < 1.0f && !Renderer_ReplayingInRace();
  TextureCache::ResolveDestination dest;
  const Scale2 drawn_scale = BoxedOr(source);
  if (!textures.GetResolveDestination(fetch, drawn_scale, dest)) {
    return false;
  }
  textures.SetResolvedWide(fetch, drawn_scale.Stretched() || source.wide_content);
  // Source rectangle (left, top, right, bottom) and destination point.
  int32_t left = 0, top = 0, right = int32_t(dest.width), bottom = int32_t(dest.height);
  if (rect) {
    left = rect[0];
    top = rect[1];
    right = rect[2];
    bottom = rect[3];
  }
  int32_t x = point ? point[0] : 0, y = point ? point[1] : 0;
  left = std::max(left, 0);
  top = std::max(top, 0);
  right = std::min(right, int32_t(source.guest_extent.width));
  bottom = std::min(bottom, int32_t(source.guest_extent.height));
  int32_t width = std::min(right - left, int32_t(dest.width) - x);
  int32_t height = std::min(bottom - top, int32_t(dest.height) - y);
  uint64_t log_key = uint64_t(reinterpret_cast<uintptr_t>(&source)) * 31 + (fetch[1] >> 12);
  if (logged_resolves.insert(log_key).second) {
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: resolve from {} target (EDRAM base {}, pitch {}, MSAA {}, "
                    "format {}) rect {},{}-{},{} to {:08X} at {},{}, flags {:08X}",
                    source.depth ? "depth" : "color", source.surface.edram_base,
                    source.surface.pitch, source.surface.msaa, source.surface.format, left, top, right,
                    bottom, fetch[1] & 0xFFFFF000u, x, y, flags);
  }
  if (width <= 0 || height <= 0 || x < 0 || y < 0) {
    return false;
  }
  // Host pixels: each edge scaled and rounded the same way in source and
  // destination so the copy stays one to one.
  // Letterboxed (boxed), the frame's screens are in its 16:9 middle: copied
  // from there.
  Mapping from;
  from.scale = drawn_scale;
  if (boxed && UiTarget(source)) {
    from.offset[0] = ui_offset[0];
    from.offset[1] = ui_offset[1];
  }
  const Scale2 dest_scale = dest.scale;
  int32_t host_x = ScaledBy(x, dest_scale.x), host_y = ScaledBy(y, dest_scale.y);
  int32_t host_left = from.RoundX(left), host_top = from.RoundY(top);
  int32_t host_width =
      std::min({ScaledBy(x + width, dest_scale.x) - host_x, from.RoundX(left + width) - host_left,
                int32_t(dest.host_width) - host_x, int32_t(source.extent.width) - host_left});
  int32_t host_height =
      std::min({ScaledBy(y + height, dest_scale.y) - host_y, from.RoundY(top + height) - host_top,
                int32_t(dest.host_height) - host_y, int32_t(source.extent.height) - host_top});
  if (host_width <= 0 || host_height <= 0) {
    return false;
  }
  gpu::Pipeline* pipeline = GetResolvePipeline(dest.format, source.samples != gpu::SampleCount::k1);
  if (!pipeline) {
    return false;
  }
  gpu::BindingSet* set;
  set = gpu_device->AllocateSet(resolve_pools[frame], resolve_set_layout);
  if (!set) {
    return false;
  }
  gpu::Layout read_layout = source.depth ? gpu::Layout::kDepthRead : gpu::Layout::kShaderRead;
  Write({TextureWrite(set, 0, source.sample_view, gpu::BindingType::kCombinedTextureSampler,
                      resolve_sampler, read_layout)});

  EndRendering(commands);
  Transition(commands, source.image.image, source.aspects(), source.layout, read_layout);
  gpu::Layout dest_layout = dest.fresh ? gpu::Layout::kUndefined : gpu::Layout::kShaderRead;
  Transition(commands, dest.image, gpu::kAspectColor, dest_layout, gpu::Layout::kColorTarget);
  gpu::Rect2D area{{host_x, host_y}, {uint32_t(host_width), uint32_t(host_height)}};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = dest.view;
  info.colors[0].load = gpu::LoadOp::kLoad;
  commands->BeginRendering(info);
  gpu::Viewport viewport{float(host_x),      float(host_y), float(host_width),
                         float(host_height), 0.0f,          1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(pipeline);
  commands->BindSets(gpu::BindPoint::kGraphics, resolve_layout, 0, {&set, 1});
  // Exponent bias: flags bits 26-31, signed (likely; 0xF4000000 is -3 on the
  // main view's HDR copies).
  // Red/blue swapped as the library's Resolve sets RB_COPY_DEST_INFO
  // copy_dest_swap: when the destination swizzle takes X from a component
  // other than the first (bits 1-3 of fetch word 3).
  bool swap = !source.depth && ((fetch[3] >> 1) & 7) != 0;
  struct {
    int32_t offset[2];
    int32_t samples;
    float scale;
    int32_t swap_red_blue;
  } constants{{host_left - host_x, host_top - host_y},
              source.depth ? 1 : int32_t(source.samples),
              std::ldexp(1.0f, int32_t(flags) >> 26), swap ? 1 : 0};
  commands->PushConstants(resolve_layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, dest.image, gpu::kAspectColor, dest_layout, gpu::Layout::kShaderRead);
  Resolved& resolved = frame_resolves.emplace_back();
  resolved = {dest.image, {dest.host_width, dest.host_height}, fetch[1] & 0xFFFFF000u,
              fetch[1] & 0x3F, flags, dest.format};
  std::copy(fetch, fetch + 6, resolved.fetch);
  if (!glow_history.ours &&
      (resolved.address & 0x1FFFF000u) == (glow_history.fetch[1] & 0x1FFFF000u)) {
    if (Renderer_ReplayingLogicList()) {
      glow_history.flags = flags;
    } else {
      glow_history.image = nullptr;  // the game wrote it this frame itself: kept
    }
  }
  if (log_glow && dest.width == 256 && dest.height == 144 && !(flags & 0x100)) {
    uint32_t address = resolved.address & 0x1FFFF000u;
    glow_frame.addresses.push_back(address);
    if (address == glow_frame.cross_fade_texture) {
      // The texture the cross-fade reads: the history.
      glow_frame.history_resolves++;
      glow_frame.history_address = address;
    }
  }
  return true;
}

bool Passes::State::CreateMovieResources(gpu::Extent2D extent) {
  if (!movie_layout) {
    constexpr gpu::BindingType kCombined = gpu::BindingType::kCombinedTextureSampler;
    movie_set_layout = MakeBindingLayout({{0, kCombined, 1, gpu::kStagePixel},
                                          {1, kCombined, 1, gpu::kStagePixel},
                                          {2, kCombined, 1, gpu::kStagePixel}});
    movie_layout = movie_set_layout
                       ? MakePipelineLayout({movie_set_layout}, {gpu::kStagePixel, 0, 16})
                       : nullptr;
    movie_pixel = MakeShader(gpu::kStagePixel, k_movie_frag, sizeof(k_movie_frag));
    // Bilinear, as the movie library's sampler states.
    gpu::SamplerDesc sampler_info;
    sampler_info.mag = sampler_info.min = gpu::Filter::kLinear;
    sampler_info.address_u = sampler_info.address_v = sampler_info.address_w =
        gpu::AddressMode::kClampToEdge;
    movie_sampler = gpu_device->CreateSampler(sampler_info);
    movie_pool = MakePool(frames_in_flight, {{kCombined, 3 * frames_in_flight}});
    if (!movie_set_layout || !movie_layout || !movie_pixel || !movie_sampler || !movie_pool) {
      return false;
    }
  }
  // A new size: the game's movies are all 1280x720, but the intro movie
  // (INTRO.mp4, 854x480) plays first. The pool holds one set per frame in
  // flight, so the old sets go back to it (and the old planes are freed)
  // before the new ones; else AllocateSet fails and every later movie is
  // black.
  if (!movie_uploads.empty()) {
    gpu_device->WaitIdle();
    for (MovieUpload& upload : movie_uploads) {
      for (Image& plane : upload.planes) {
        if (plane.view) {
          gpu_device->Destroy(plane.view);
        }
        if (plane.image) {
          gpu_memory::Freed(gpu_memory::Kind::kImage, plane.image->allocated());
          gpu_device->Destroy(plane.image);
        }
      }
      if (upload.staging) {
        gpu_memory::Freed(gpu_memory::Kind::kOther, upload.staging->allocated());
        gpu_device->Destroy(upload.staging);
      }
    }
    gpu_device->ResetPool(movie_pool);
  }
  movie_uploads.assign(frames_in_flight, {});
  movie_extent = extent;
  const gpu::Extent2D sizes[3] = {
      extent, {extent.width / 2, extent.height / 2}, {extent.width / 2, extent.height / 2}};
  const uint64_t staging_size = uint64_t(extent.width) * extent.height * 3 / 2;
  for (MovieUpload& upload : movie_uploads) {
    for (uint32_t i = 0; i < 3; i++) {
      if (!CreateImage(upload.planes[i], gpu::TextureType::k2D, gpu::ViewType::k2D,
                       gpu::Format::kR8Unorm, {sizes[i].width, sizes[i].height, 1}, 1,
                       gpu::kTextureSampled | gpu::kTextureCopyDest, gpu::kAspectColor, 0,
                       gpu::SampleCount::k1)) {
        return false;
      }
    }
    upload.staging = gpu_device->CreateBuffer(
        {staging_size, gpu::kBufferCopySource, gpu::Memory::kUpload, "movie staging"});
    if (!upload.staging) {
      return false;
    }
    upload.mapped = upload.staging->mapped();
    gpu_memory::Allocated(gpu_memory::Kind::kOther, upload.staging->allocated());
    upload.set = gpu_device->AllocateSet(movie_pool, movie_set_layout);
    if (!upload.set) {
      return false;
    }
    Write({CombinedWrite(upload.set, 0, upload.planes[0].view, movie_sampler),
           CombinedWrite(upload.set, 1, upload.planes[1].view, movie_sampler),
           CombinedWrite(upload.set, 2, upload.planes[2].view, movie_sampler)});
  }
  return true;
}

gpu::Pipeline* Passes::State::GetMoviePipeline(gpu::Format format, gpu::SampleCount samples) {
  auto [it, added] = movie_pipelines.try_emplace({format, samples}, nullptr);
  if (added) {
    it->second = MakeFullscreenPipeline(movie_pixel, movie_layout, format, samples);
    if (!it->second) {
      SBX_LOG_ERROR("renderer: couldn't create a movie pipeline for format {}",
                    gpu::FormatName(format));
    }
  }
  return it->second;
}

void Passes::DrawMovie(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                       const MoviePlanes& planes) {
  State& s = *state_;
  if (s.movie_failed || !planes.width || !planes.height) {
    return;
  }
  if (planes.width != s.movie_extent.width || planes.height != s.movie_extent.height) {
    if (!s.CreateMovieResources({planes.width, planes.height})) {
      SBX_LOG_ERROR("renderer: couldn't make the movies' resources; movies aren't drawn");
      s.movie_failed = true;
      return;
    }
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: movies drawn from {}x{} planes", planes.width, planes.height);
  }
  uint32_t object = guest::LoadU32(base, device + kDeviceRenderTarget0);
  Target* target = object ? s.GetTarget(commands, base, object, false) : nullptr;
  if (!target) {
    return;
  }
  gpu::Pipeline* pipeline = s.GetMoviePipeline(target->format, target->samples);
  if (!pipeline) {
    return;
  }
  State::MovieUpload& upload = s.movie_uploads[s.frame];
  const gpu::Extent2D sizes[3] = {{planes.width, planes.height},
                                  {planes.width / 2, planes.height / 2},
                                  {planes.width / 2, planes.height / 2}};
  const uint8_t* sources[3] = {planes.y, planes.u, planes.v};
  uint64_t offsets[3];
  uint64_t offset = 0;
  for (uint32_t i = 0; i < 3; i++) {
    offsets[i] = offset;
    uint64_t bytes = uint64_t(sizes[i].width) * sizes[i].height;
    std::memcpy(upload.mapped + offset, sources[i], bytes);
    offset += bytes;
  }
  s.EndRendering(commands);
  for (uint32_t i = 0; i < 3; i++) {
    Transition(commands, upload.planes[i].image, gpu::kAspectColor, upload.layouts[i],
               gpu::Layout::kCopyDest);
    gpu::BufferTextureCopy copy;
    copy.buffer_offset = offsets[i];
    copy.subresource = {gpu::kAspectColor, 0, 0, 1};
    copy.extent = {sizes[i].width, sizes[i].height, 1};
    commands->CopyBufferToTexture(upload.staging, upload.planes[i].image, gpu::Layout::kCopyDest,
                                  {&copy, 1});
    Transition(commands, upload.planes[i].image, gpu::kAspectColor, upload.layouts[i],
               gpu::Layout::kShaderRead);
  }
  // The movie library's rectangle: the target's top-left 1280x720 guest
  // pixels (the frame's 16:9 middle at another aspect).
  s.boxed = s.aspect < 1.0f && !Renderer_ReplayingInRace();
  const State::Mapping mapping = s.DrawMapping(*target, State::DrawShape{});
  const int32_t left = mapping.RoundX(0), top = mapping.RoundY(0);
  int32_t width = std::min(mapping.RoundX(1280) - left, int32_t(target->extent.width) - left);
  int32_t height = std::min(mapping.RoundY(720) - top, int32_t(target->extent.height) - top);
  if (width <= 0 || height <= 0) {
    return;
  }
  Transition(commands, target->image.image, target->aspects(), target->layout,
             gpu::Layout::kColorTarget);
  gpu::Rect2D area{{left, top}, {uint32_t(width), uint32_t(height)}};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = target->image.view;
  info.colors[0].load = gpu::LoadOp::kLoad;
  commands->BeginRendering(info);
  gpu::Viewport viewport{float(left), float(top), float(width), float(height), 0.0f, 1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(pipeline);
  commands->BindSets(gpu::BindPoint::kGraphics, s.movie_layout, 0, {&upload.set, 1});
  float constants[4] = {float(left), float(top), float(width), float(height)};
  commands->PushConstants(s.movie_layout, gpu::kStagePixel, 0, sizeof(constants), constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  s.recorded.valid = false;
  s.stats.movie_draws++;
}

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
  const std::string& log_level = REXCVAR_GET(log_level);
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
                         : fmt::format("pipelines_{}.bin", gpu::ApiName(caps.api)));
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

void Passes::State::StartPipelineWarmUp() {
  // Shaders, modules and layouts on the render thread (quick: ports and the
  // shader disk cache); only the pipelines on the worker.
  auto start = std::chrono::steady_clock::now();
  std::vector<PipelineKey> keys;
  uint32_t missing = 0;
  for (const PipelineRecord& r : pipeline_list.records()) {
    const std::vector<uint8_t>* vertex_ucode = pipeline_list.Microcode(r.vertex_hash);
    const std::vector<uint8_t>* pixel_ucode =
        r.pixel_hash ? pipeline_list.Microcode(r.pixel_hash) : nullptr;
    if (!vertex_ucode || (r.pixel_hash && !pixel_ucode)) {
      missing++;
      continue;
    }
    ShaderCache::Interface interface;
    interface.interpolator_mask = r.interpolator_mask;
    interface.param_gen_interpolator = r.param_gen_interpolator;
    interface.param_gen_point = r.param_gen_point;
    interface.rectangle_list = r.rectangle_list;
    TranslatedShader* vertex =
        shaders->Get(ShaderStage::kVertex, vertex_ucode->data(), uint32_t(vertex_ucode->size()),
                     r.vertex_hash, r.vertex_num_reg, interface);
    TranslatedShader* pixel =
        pixel_ucode ? shaders->Get(ShaderStage::kPixel, pixel_ucode->data(),
                                   uint32_t(pixel_ucode->size()), r.pixel_hash, r.pixel_num_reg,
                                   interface)
                    : nullptr;
    if (!vertex || (pixel_ucode && !pixel)) {
      missing++;
      continue;
    }
    gpu::BindingLayout* vertex_layout = GetTextureLayout(vertex, gpu::kStageVertex);
    gpu::BindingLayout* pixel_layout = GetTextureLayout(pixel, gpu::kStagePixel);
    if (!vertex_layout || !pixel_layout) {
      missing++;
      continue;
    }
    // Filled as Draw fills it.
    PipelineKey key;
    std::memset(&key, 0, sizeof(key));
    key.vertex = GetModule(vertex);
    key.pixel = GetModule(pixel);
    key.layout = GetPipelineLayout(vertex_layout, pixel_layout);
    SetPipelineStateWords(key, r.state);
    if (!key.vertex || (pixel && !key.pixel) || !key.layout || pipelines.count(key)) {
      continue;
    }
    keys.push_back(key);
  }
  double prepare_ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  SBX_LOG_INFO("renderer: pipeline warm-up: {} pipelines to make ({} of the list's {} "
               "without their shaders), shaders ready in {:.0f} ms",
               keys.size(), missing, pipeline_list.records().size(), prepare_ms);
  if (keys.empty()) {
    return;
  }
  warm_queued = uint32_t(keys.size());
  warm_done = false;
  warm_start = std::chrono::steady_clock::now();
  // Modules and layouts live as long as the renderer; the driver
  // synchronizes the pipeline cache.
  std::thread([this, keys = std::move(keys)] {
    for (const PipelineKey& key : keys) {
      if (warm_stop) {
        break;
      }
      gpu::Pipeline* pipeline = CreateDrawPipeline(gpu_device, key);
      std::lock_guard lock(warm_mutex);
      warm_ready.emplace_back(key, pipeline);
    }
    warm_done = true;
  }).detach();
}

void Passes::State::TakeWarmPipelines() {
  std::vector<std::pair<PipelineKey, gpu::Pipeline*>> ready;
  {
    std::lock_guard lock(warm_mutex);
    ready.swap(warm_ready);
  }
  for (const auto& [key, pipeline] : ready) {
    warm_taken++;
    if (!pipeline) {
      continue;
    }
    auto [it, added] = pipelines.try_emplace(key, pipeline);
    if (added) {
      stats.pipelines++;
      gpu_memory::Created(gpu_memory::Object::kPipeline);
    } else {
      // A draw needed it first and made it itself.
      warm_duplicates++;
      gpu_device->Destroy(pipeline);
    }
  }
  if (!ready.empty() && warm_done && warm_taken == warm_queued) {
    SBX_LOG_INFO("renderer: pipeline warm-up: {} pipelines made in {:.0f} ms ({} were "
                 "needed by draws first)",
                 warm_queued,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                           warm_start)
                     .count(),
                 warm_duplicates);
  }
}

void Passes::State::OpenPipelineCache() {
  std::vector<uint8_t> data;
  if (!pipeline_cache_file.empty()) {
    if (std::FILE* in = OpenFile(pipeline_cache_file, "rb")) {
      uint8_t buffer[65536];
      while (size_t n = std::fread(buffer, 1, sizeof(buffer), in)) {
        data.insert(data.end(), buffer, buffer + n);
      }
      std::fclose(in);
    }
  }
  // The device rejects another device's or driver's data.
  const bool matches = gpu_device->LoadPipelineCache(data);
  pipeline_cache_open = true;
  pipeline_cache_saved = std::chrono::steady_clock::now();
  if (!pipeline_cache_file.empty()) {
    SBX_LOG_INFO("renderer: pipeline disk cache {}: {}", pipeline_cache_file.string(),
                 matches        ? fmt::format("{} KB loaded", data.size() / 1024)
                 : data.empty() ? std::string("new")
                               : std::string("another device's or driver's; starting over"));
  }
}

void Passes::State::MaybeSavePipelineCache() {
  size_t made = pipelines.size() + resolve_pipelines.size() + id_pipelines.size();
  auto now = std::chrono::steady_clock::now();
  if (!pipeline_cache_open || pipeline_cache_file.empty() ||
      made == pipeline_cache_saved_pipelines ||
      now - pipeline_cache_saved < std::chrono::seconds(10)) {
    return;
  }
  pipeline_cache_saved_pipelines = made;
  pipeline_cache_saved = now;
  SavePipelineCache();
}

void Passes::State::SavePipelineCache() {
  if (!pipeline_cache_open || pipeline_cache_file.empty()) {
    return;
  }
  std::lock_guard lock(pipeline_cache_save_mutex);
  std::vector<uint8_t> data = gpu_device->PipelineCacheData();
  const size_t size = data.size();
  if (data.empty()) {
    return;
  }
  // Written aside and renamed over, so an exit mid-write leaves the old file.
  std::filesystem::path temporary = pipeline_cache_file;
  temporary += ".tmp";
  std::FILE* out = OpenFile(temporary, "wb");
  bool written = out && std::fwrite(data.data(), 1, size, out) == size;
  if (out) {
    written = std::fclose(out) == 0 && written;
  }
  std::error_code error;
  if (written) {
    std::filesystem::rename(temporary, pipeline_cache_file, error);
  }
  if (!written || error) {
    SBX_LOG_WARN("renderer: pipeline disk cache: couldn't write {}",
                 pipeline_cache_file.string());
  }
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
  s.texture_sets.Clear();
  for (State::LastTextureSet& last : s.last_texture_sets) {
    last.set = nullptr;
  }
  auto& ring = s.rings[frame_index];
  for (size_t i = 0; i <= ring.texture_pool && i < ring.texture_pools.size(); i++) {
    s.gpu_device->ResetPool(ring.texture_pools[i]);
  }
  ring.texture_pool = 0;
  s.gpu_device->ResetPool(s.resolve_pools[frame_index]);
  if (s.object_motion.made) {
    s.gpu_device->ResetPool(s.object_motion.pools[frame_index]);
  }
  s.textures.BeginFrame(frame_index);
}

gpu::CommandList* Passes::EndUploads() {
  return state_->textures.EndUploads();
}

void Passes::State::Draw(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                         const DrawCall& call) {
  State& s = *this;
  auto& regs = s.regs;
  // The bound surfaces: render target 0 and depth (others aren't drawn).
  uint32_t color_object = guest::LoadU32(base, device + kDeviceRenderTarget0);
  uint32_t depth_object = guest::LoadU32(base, device + kDeviceDepthStencil);
  for (uint32_t i = 1; i < 4; i++) {
    // The same surface in another slot (seen: target 1 = target 0) adds nothing.
    if (uint32_t object = guest::LoadU32(base, device + kDeviceRenderTarget0 + 4 * i);
        object && object != color_object) {
      if (!s.logged_extra_targets) {
        s.logged_extra_targets = true;
        Surface extra = ReadSurface(base, object);
        Surface first = color_object ? ReadSurface(base, color_object) : Surface{};
        SBX_LOG_INFO_IF(native_renderer_log_details,
                        "renderer: render target {} bound ({:08X}: EDRAM base {}, pitch {}, "
                        "MSAA {}, format {}) with target 0 {:08X} (EDRAM base {}, pitch {}, MSAA {}, "
                        "format {})",
                        i, object, extra.edram_base, extra.pitch, extra.msaa, extra.format,
                        color_object, first.edram_base, first.pitch, first.msaa, first.format);
      }
      s.stats.extra_targets++;
      break;
    }
  }
  Target* color = color_object ? s.GetTarget(commands, base, color_object, false) : nullptr;
  Target* depth = depth_object ? s.GetTarget(commands, base, depth_object, true) : nullptr;
  if (!color && !depth) {
    s.stats.failed++;
    s.stats.failed_by[0]++;
    return;
  }
  if (color && depth && color->samples != depth->samples) {
    s.stats.mismatched_samples++;
    return;
  }
  // The area both can be drawn in, in the guest's pixels and the images'.
  gpu::Extent2D guest_extent = color ? color->guest_extent : depth->guest_extent;
  gpu::Extent2D extent = color ? color->extent : depth->extent;
  if (color && depth) {
    guest_extent = {std::min(color->guest_extent.width, depth->guest_extent.width),
                    std::min(color->guest_extent.height, depth->guest_extent.height)};
    extent = {std::min(color->extent.width, depth->extent.width),
              std::min(color->extent.height, depth->extent.height)};
  }

  uint32_t type = call.type;
  uint32_t base_start = call.base_start;
  uint32_t primitive_count = call.primitive_count;
  PrimitiveInfo primitive;
  bool rectangle_list = type == 8, quad_list = type == 13;
  if (!GetPrimitiveInfo(type, primitive) ||
      ((rectangle_list || quad_list) && !call.inline_vertices)) {
    s.stats.unsupported++;
    return;
  }
  // The base vertex is VGT_INDX_OFFSET; the item's upper half is the
  // library's argument, which it may already have applied to the vertex
  // buffers' addresses.
  int32_t item_base_vertex = int32_t(base_start) >> 16;
  int32_t base_vertex = int32_t(regs.values[XE_GPU_REG_VGT_INDX_OFFSET]);
  if (!call.inline_vertices && base_vertex != item_base_vertex) {
    s.stats.base_vertex_differs++;
    if (!s.stats.base_vertex_sample[0] && !s.stats.base_vertex_sample[1]) {
      s.stats.base_vertex_sample = {uint32_t(item_base_vertex), uint32_t(base_vertex)};
    }
  }
  uint32_t start_index = base_start & 0xFFFF;
  // Inline draws: vertices in order; indices only to expand rectangle and quad lists.
  uint32_t index_count = call.inline_vertices ? call.vertex_count
                                              : primitive_count * primitive.a + primitive.b;

  // Shaders, read through physical memory as the GPU reads them.
  uint32_t program_control = regs.values[XE_GPU_REG_SQ_PROGRAM_CNTL];
  uint32_t vertex_object = guest::LoadU32(base, device + kDeviceVertexShader);
  uint32_t pixel_object = guest::LoadU32(base, device + kDevicePixelShader);
  if (!vertex_object) {
    s.stats.failed++;
    s.stats.failed_by[1]++;
    return;
  }
  uint32_t vertex_address = guest::LoadU32(base, vertex_object + 48);
  const uint8_t* vertex_ucode = PhysicalHostAddress(base, GpuPhysicalAddress(vertex_address));
  uint32_t vertex_size = guest::LoadU32(base, vertex_object + 600);
  uint32_t declaration = guest::LoadU32(base, device + kDeviceVertexDeclaration);
  uint32_t declaration_id = declaration ? guest::LoadU32(base, declaration + 48) : 0;
  uint32_t patched_for = guest::LoadU32(base, vertex_object + 24);
  bool patched = g_vertex_shader_patches != s.vertex_shader_patches;
  s.vertex_shader_patches = g_vertex_shader_patches;
  // The object's microcode is patched for another declaration: the GPU runs
  // the copy the library patched in the command buffer instead.
  const LoadedVertexShader& loaded = g_loaded_vertex_shader;
  bool vertex_copy = false;
  if (declaration_id != patched_for && loaded.object == vertex_object &&
      loaded.declaration_id == declaration_id && loaded.microcode.size() == vertex_size) {
    vertex_ucode = loaded.microcode.data();
    patched_for = declaration_id;
    vertex_copy = true;
    s.stats.vertex_shader_copies++;
  }
  if (declaration_id != patched_for) {
    s.stats.declaration_mismatches++;
    s.stats.declaration_mismatches_patched += patched;
    if (s.declaration_lines.size() < 6) {
      s.declaration_lines.push_back(fmt::format(
          "vs object {:08X} patched for {} ({:016X}), bound declaration {:08X} id {}; this "
          "draw patched {}; last patch: object {:08X} declaration {:08X} id {}",
          vertex_object, patched_for, base::Hash64(vertex_ucode, vertex_size), declaration,
          declaration_id, patched, g_last_patch[0], g_last_patch[1], g_last_patch[2]));
    }
    if (!s.stats.declaration_sample[0] && !s.stats.declaration_sample[1]) {
      s.stats.declaration_sample = {patched_for, declaration_id};
    }
  }
  uint32_t pixel_address = pixel_object ? guest::LoadU32(base, pixel_object + 24) : 0;
  const uint8_t* pixel_ucode =
      pixel_object ? PhysicalHostAddress(base, GpuPhysicalAddress(pixel_address)) : nullptr;
  uint32_t pixel_size = pixel_object ? guest::LoadU32(base, pixel_object + 64) : 0;
  uint32_t context_misc = regs.values[XE_GPU_REG_SQ_CONTEXT_MISC];
  // Each microcode hashed once; the interface says which interpolators
  // connect them (an unconnected one the pixel shader reads is undefined).
  auto look_up = [&] {
    ShaderLookup r;
    r.vertex_hash = MicrocodeHash(vertex_ucode, vertex_size);
    r.pixel_hash = pixel_ucode ? MicrocodeHash(pixel_ucode, pixel_size) : 0;
    r.interface = s.shaders->GetInterface(vertex_ucode, vertex_size, r.vertex_hash, pixel_ucode,
                                          pixel_size, r.pixel_hash, program_control,
                                          context_misc);
    r.interface.param_gen_point = type == 1;  // point list
    r.interface.rectangle_list = rectangle_list;
    r.vertex = s.shaders->Get(ShaderStage::kVertex, vertex_ucode, vertex_size, r.vertex_hash,
                              program_control & 0x3F, r.interface);
    if (pixel_object) {
      r.pixel = s.shaders->Get(ShaderStage::kPixel, pixel_ucode, pixel_size, r.pixel_hash,
                               (program_control >> 8) & 0x3F, r.interface);
    }
    return r;
  };
  // Cached by what the draw read from the shader objects, except for the
  // patched copy (its contents change at one address).
  ShaderLookup lookup;
  if (s.cache_shader_lookups && !vertex_copy && !s.log_shader_lookups) {
    ShaderLookupTable::Key key = {{vertex_object, vertex_address, vertex_size, patched_for,
                                   declaration_id, pixel_object, pixel_address, pixel_size,
                                   program_control, context_misc,
                                   uint32_t(type == 1) | uint32_t(rectangle_list) << 1, 0}};
    const ShaderLookup* kept = nullptr;
    bool last = s.last_shader_valid && key == s.last_shader_key;
    if (last) {
      kept = &s.last_shader_lookup;
    } else {
      kept = s.shader_lookups.Find(key);
    }
    if (kept) {
      lookup = *kept;
    } else {
      lookup = look_up();
      // Failed translations aren't kept.
      if (lookup.vertex && (!pixel_object || lookup.pixel)) {
        s.shader_lookups.Add(key, lookup);
      }
    }
    s.last_shader_key = key;
    s.last_shader_lookup = lookup;
    s.last_shader_valid = lookup.vertex && (!pixel_object || lookup.pixel);
  } else {
    lookup = look_up();
  }
  const ShaderCache::Interface& interface = lookup.interface;
  uint64_t pixel_hash = lookup.pixel_hash;
  if (s.log_shader_lookups) {
    State::ShaderKey keys[2] = {
        {vertex_object, vertex_address, vertex_size, patched_for, declaration_id, vertex_copy},
        {pixel_object, pixel_address, pixel_size, 0, 0, 0}};
    uint64_t hashes[2] = {lookup.vertex_hash, pixel_hash};
    s.CountShaderLookup(keys, hashes, program_control, context_misc, type == 1, rectangle_list);
  }
  if (pixel_ucode && interface.param_gen_interpolator < 16) {
    s.stats.param_gen_draws++;
    if (s.collect_interfaces) {
      s.param_gen_by_shader[pixel_hash] |=
          1u << interface.param_gen_interpolator;
    }
  }
  if (pixel_ucode && s.collect_interfaces) {
    s.interpolators_by_shader[pixel_hash] |=
        uint64_t(interface.interpolator_mask) << 16 * (program_control >> 18 & 1);
  }
  TranslatedShader* vertex = lookup.vertex;
  TranslatedShader* pixel = lookup.pixel;
  if (!vertex || (pixel_object && !pixel)) {
    s.stats.failed++;
    s.stats.failed_by[2]++;
    return;
  }
  bool main_view_draw = color && State::IsMainViewSurface(color->surface);
  if (pixel) {
    if (main_view_draw && std::find(frame_pixel_shaders.begin(), frame_pixel_shaders.end(),
                                    pixel->hash) == frame_pixel_shaders.end()) {
      frame_pixel_shaders.push_back(pixel->hash);
    }
    if (pixel->hash == skip_pixel_shader) {
      return;  // debugging aid
    }
    // The game's velocity-based motion blur: skipping its one draw leaves the frame unblurred.
    constexpr uint64_t kMotionBlur = 0x7EB16456AAD56CBAull;
    if (skip_motion_blur && pixel->hash == kMotionBlur) {
      return;
    }
  } else if (skip_pixel_shader == kSkipNoPixelShader) {
    return;
  }
  if (record_draws) {
    // Raw, so recording keeps its usual timing; formatted with the dump.
    frame_dump::Draw& r = dump_frame.draws.emplace_back();
    r.main_view = main_view_draw;
    const Surface& surface = color ? color->surface : depth->surface;
    r.pitch = surface.pitch;
    r.msaa = surface.msaa;
    r.edram_base = surface.edram_base;
    r.surface_format = surface.format;
    r.has_color = color != nullptr;
    r.has_depth = depth != nullptr;
    r.primitive_type = type;
    r.count = call.inline_vertices ? call.vertex_count : primitive_count;
    r.inline_vertices = call.inline_vertices;
    // Each shader's float constants, from the device's copies.
    for (uint32_t stage = 0; stage < 2; stage++) {
      const TranslatedShader* shader = stage == 0 ? vertex : pixel;
      frame_dump::Shader& out = stage == 0 ? r.vertex : r.pixel;
      if (!shader) {
        continue;
      }
      out.hash = shader->hash;
      out.port_hash = shader->port_hash;
      uint32_t source =
          device + (stage == 0 ? kDeviceVertexFloatConstants : kDevicePixelFloatConstants);
      for (uint32_t c = 0; c < 256; c++) {
        if (shader->float_constants[c >> 6] & (uint64_t(1) << (c & 63))) {
          out.registers.push_back(c);
          auto& value = out.values.emplace_back();
          for (uint32_t k = 0; k < 4; k++) {
            value[k] = guest::LoadU32(base, source + 16 * c + 4 * k);
          }
        }
      }
    }
    std::memcpy(r.bool_loop_constants.data(),
                &regs.values[XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031],
                sizeof(r.bool_loop_constants));
    for (uint32_t k = 0; k < 96; k++) {
      const uint32_t w0 = regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 2 * k];
      const uint32_t w1 = regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 2 * k + 1];
      if (vertex->vertex_fetch_constants[k >> 5] & (1u << (k & 31))) {
        r.vertex_fetches.push_back({k, w0, w1});
      } else if (k >= 88 && (w0 & 3) == 3 && (w1 & ~3u) != 0) {
        // Type 3 (a vertex buffer) with a size.
        r.unread_vertex_fetches.push_back({k, w0, w1});
      }
    }
    r.render_state = {regs.values[0x2200], regs.values[0x2201], regs.values[0x2202],
                      regs.values[0x2208], regs.values[0x2104], regs.values[0x2105],
                      regs.values[0x2106], regs.values[0x2107], regs.values[0x2108],
                      regs.values[0x210E]};
    for (const TranslatedShader* shader : {vertex, pixel}) {
      for (size_t i = 0; shader && i < shader->textures.size(); i++) {
        const ShaderTexture& texture = shader->textures[i];
        frame_dump::Texture& t = r.textures.emplace_back();
        t.pixel = shader == pixel;
        t.fetch_constant = texture.fetch_constant;
        t.is_signed = texture.is_signed;
        t.cube = texture.view_type == gpu::ViewType::kCube;
        t.volume = texture.view_type == gpu::ViewType::k3D;
        std::memcpy(t.fetch.data(),
                    &regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 6 * texture.fetch_constant],
                    sizeof(t.fetch));
      }
    }
  }

  if (pixel && pixel->hash == kGlowCrossFade && !pixel->textures.empty() &&
      !Renderer_ReplayingLogicList() && color_object) {
    const uint32_t* words = &regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 +
                                         6 * pixel->textures[0].fetch_constant];
    std::copy(words, words + 6, glow_history.fetch);
    glow_history.target = color_object;
    glow_history.pending = true;
  }
  if (log_glow && pixel && pixel->hash == kGlowCrossFade) {
    glow_frame.cross_fades++;
    glow_frame.constants.clear();
    if (call.inline_vertices) {
      // Its weight is the vertex color alpha.
      uint8_t* vertices = draw_mirror().mapped;
      glow_frame.constants += fmt::format(
          "vertex color {:.4g} {:.4g} {:.4g} {:.4g}; ",
          guest::LoadFloat(vertices, call.vertex_address + 16),
          guest::LoadFloat(vertices, call.vertex_address + 20),
          guest::LoadFloat(vertices, call.vertex_address + 24),
          guest::LoadFloat(vertices, call.vertex_address + 28));
    }
    for (uint32_t c = 0; c < 256; c++) {
      if (pixel->float_constants[c >> 6] & (uint64_t(1) << (c & 63))) {
        uint32_t at = device + kDevicePixelFloatConstants + 16 * c;
        glow_frame.constants += fmt::format(
            "c{} {:.4g} {:.4g} {:.4g} {:.4g}; ", c, guest::LoadFloat(base, at),
            guest::LoadFloat(base, at + 4), guest::LoadFloat(base, at + 8),
            guest::LoadFloat(base, at + 12));
      }
    }
    for (const ShaderTexture& texture : pixel->textures) {
      glow_frame.cross_fade_texture =
          regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 6 * texture.fetch_constant + 1] &
          0x1FFFF000u;
      break;
    }
  }

  current_vertex_shader = vertex->hash;
  current_pixel_shader = pixel ? pixel->hash : 0;
  last_base = base;

  // Index buffer: +0 bit 31 = 32-bit, bits 29-30 = endianness; +24 address.
  bool index_32bit = false;
  uint32_t index_endian = 0, index_address = 0;
  if (!call.inline_vertices) {
    uint32_t index_buffer = guest::LoadU32(base, device + kDeviceIndexBuffer);
    if (!index_buffer) {
      s.stats.failed++;
      s.stats.failed_by[3]++;
      return;
    }
    uint32_t index_word = guest::LoadU32(base, index_buffer);
    index_32bit = index_word >> 31;
    index_endian = (index_word >> 29) & 3;
    index_address = GpuPhysicalAddress(guest::LoadU32(base, index_buffer + 24)) +
                    start_index * (index_32bit ? 4 : 2);
  }

  reg::RB_DEPTHCONTROL depth_control = draw_util::GetNormalizedDepthControl(regs);
  draw_util::ViewportInfo viewport_info;
  draw_util::GetHostViewportInfo(regs, 1, 1, false, 8192, 8192, true, depth_control, false,
                                 false, false, viewport_info);
  // The window scissor registers aren't in the shadow's flushed blocks, so
  // read the library's copy: enabled by render state 200 (device +11600),
  // rectangle (left, top, right, bottom) at +12416 from SetScissorRect.
  draw_util::Scissor scissor{{0, 0}, {guest_extent.width, guest_extent.height}};
  if (guest::LoadU32(base, device + kDeviceScissorEnable)) {
    int32_t left = int32_t(guest::LoadU32(base, device + kDeviceScissorRect));
    int32_t top = int32_t(guest::LoadU32(base, device + kDeviceScissorRect + 4));
    int32_t right = int32_t(guest::LoadU32(base, device + kDeviceScissorRect + 8));
    int32_t bottom = int32_t(guest::LoadU32(base, device + kDeviceScissorRect + 12));
    scissor.offset[0] = uint32_t(std::max(left, 0));
    scissor.offset[1] = uint32_t(std::max(top, 0));
    scissor.extent[0] = uint32_t(std::max(right - int32_t(scissor.offset[0]), 0));
    scissor.extent[1] = uint32_t(std::max(bottom - int32_t(scissor.offset[1]), 0));
  }
  uint32_t scissor_right = std::min(scissor.offset[0] + scissor.extent[0], guest_extent.width);
  uint32_t scissor_bottom = std::min(scissor.offset[1] + scissor.extent[1], guest_extent.height);
  if (!viewport_info.xy_extent[0] || !viewport_info.xy_extent[1] ||
      scissor.offset[0] >= scissor_right || scissor.offset[1] >= scissor_bottom) {
    s.stats.invisible++;
    if (!s.stats.invisible_sample[0]) {  // one example per log line
      s.stats.invisible_sample = {viewport_info.xy_offset[0], viewport_info.xy_offset[1],
                                  viewport_info.xy_extent[0], viewport_info.xy_extent[1],
                                  scissor.offset[0], scissor.offset[1], scissor.extent[0],
                                  scissor.extent[1]};
      s.stats.invisible_sample[0] |= 0x80000000u;  // mark as set
    }
    return;  // nothing visible
  }

  uint32_t max_vertex = 0, min_vertex = UINT32_MAX;
  s.draw_index_newest = State::kNewestUnknown;
  if (call.inline_vertices) {
    min_vertex = 0;
    max_vertex = call.vertex_count - 1;
  }
  bool mirror_per_draw = s.MirrorPerDraw();
  if (!call.inline_vertices && index_count && mirror_per_draw) {
    bool skip_restart = primitive.strip && regs.Get<reg::PA_SU_SC_MODE_CNTL>().multi_prim_ib_ena;
    auto [low, high] = s.DrawIndexRange(base, index_address, index_count, index_32bit,
                                        index_endian, skip_restart);
    if (s.log_index_ranges) {
      s.CountIndexRange(index_address, index_count, index_32bit, index_endian, skip_restart, low,
                        high);
    }
    if (low <= high) {
      // Base vertex added to the extremes keeps their order unless the sum
      // wraps (a negative base vertex); then each index is taken again.
      int64_t low_sum = int64_t(int32_t(low)) + base_vertex;
      int64_t high_sum = int64_t(int32_t(high)) + base_vertex;
      if (low_sum >= 0 && high_sum <= INT32_MAX && int32_t(low) >= 0 && int32_t(high) >= 0) {
        min_vertex = uint32_t(low_sum);
        max_vertex = uint32_t(high_sum);
      } else {
        for (uint32_t i = 0; i < index_count; i++) {
          auto [index, unused] = IndexRange(PhysicalHostAddress(base, index_address) +
                                                (index_32bit ? 4 : 2) * i,
                                            1, index_32bit, index_endian, skip_restart);
          if (index == UINT32_MAX && !unused) {
            continue;  // the restart index
          }
          max_vertex = std::max(max_vertex, uint32_t(int32_t(index) + base_vertex));
          min_vertex = std::min(min_vertex, uint32_t(int32_t(index) + base_vertex));
        }
      }
    }
  }
  // System constants, for what these draws use.
  Translator::SystemConstants system{};
  uint32_t flags = 0;
  auto vte = regs.Get<reg::PA_CL_VTE_CNTL>();
  if (vte.vtx_xy_fmt) {
    flags |= Translator::kSysFlag_XYDividedByW;
  }
  if (vte.vtx_z_fmt) {
    flags |= Translator::kSysFlag_ZDividedByW;
  }
  if (vte.vtx_w0_fmt) {
    flags |= Translator::kSysFlag_WNotReciprocal;
  }
  if (primitive.polygonal) {
    flags |= Translator::kSysFlag_PrimitivePolygonal;
  } else if (type == 2 || type == 3) {
    flags |= Translator::kSysFlag_PrimitiveLine;
  }
  auto color_control = regs.Get<reg::RB_COLORCONTROL>();
  uint32_t alpha_function = color_control.alpha_test_enable ? uint32_t(color_control.alpha_func)
                                                            : 7;  // always
  flags |= alpha_function << Translator::kSysFlag_AlphaPassIfLess_Shift;
  system.flags = flags;
  system.vertex_index_endian = xenos::Endian(index_endian);
  system.vertex_base_index = base_vertex;
  system.vertex_index_min = regs.values[XE_GPU_REG_VGT_MIN_VTX_INDX];
  system.vertex_index_max = regs.values[XE_GPU_REG_VGT_MAX_VTX_INDX];
  if (system.vertex_index_max <= system.vertex_index_min || call.inline_vertices) {
    system.vertex_index_min = 0;
    system.vertex_index_max = xenos::kVertexIndexMask;
  }
  // Indices the clamp changes (the registers may be another draw's).
  if (index_count && (max_vertex > system.vertex_index_max ||
                      min_vertex < system.vertex_index_min)) {
    s.stats.clamped_draws++;
    if (!s.stats.clamped_sample[1]) {
      s.stats.clamped_sample = {min_vertex, max_vertex, system.vertex_index_min,
                                system.vertex_index_max};
    }
  }
  if (s.no_index_clamp) {
    system.vertex_index_min = 0;
    system.vertex_index_max = xenos::kVertexIndexMask;
  }
  for (uint32_t i = 0; i < 3; i++) {
    system.ndc_scale[i] = viewport_info.ndc_scale[i];
    system.ndc_offset[i] = viewport_info.ndc_offset[i];
  }
  // DLSS's jitter: the race view's draws up to the upscaler (its depth-only
  // draws too), moved by this frame's sub-pixel offset. Host clip space has
  // y down (Vulkan's; D3D12's is flipped to match).
  if (s.jittered && !s.upscaled &&
      (color ? s.IsUpscaledSurface(color->surface) : depth && s.IsUpscaledSurface(depth->surface)) &&
      ((color ? !IsMainViewSurface(color->surface) : !IsMainViewSurface(depth->surface)) ||
       s.main_view_resolves < State::kXeGtaoRaceResolve)) {
    // In the target's pixels: NDC spans the host viewport (the guest's
    // viewport extent, which may be wider than the view, at the target's
    // scale; as the viewport below).
    const Scale2 scale = (color ? color : depth)->scale;
    const float width = float(viewport_info.xy_extent[0]) * scale.x;
    const float height = float(viewport_info.xy_extent[1]) * scale.y;
    if (width > 0.0f && height > 0.0f) {
      system.ndc_offset[0] += 2.0f * s.jitter[0] / width;
      system.ndc_offset[1] += 2.0f * s.jitter[1] / height;
    }
  }
  system.alpha_test_reference = regs.Get<float>(XE_GPU_REG_RB_ALPHA_REF);
  // Each sampled texture's post-swizzle signs, a byte per fetch constant.
  for (const TranslatedShader* shader : {vertex, pixel}) {
    if (!shader) {
      continue;
    }
    for (const ShaderTexture& texture : shader->textures) {
      uint32_t index = texture.fetch_constant;
      uint8_t signs = TextureCache::SwizzledSigns(
          &regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 6 * index]);
      system.texture_swizzled_signs[index >> 2] |= uint32_t(signs) << (8 * (index & 3));
    }
  }
  for (uint32_t i = 0; i < 4; i++) {
    auto info = regs.Get<reg::RB_COLOR_INFO>(reg::RB_COLOR_INFO::rt_register_indices[i]);
    int32_t bias = info.color_exp_bias;
    uint32_t scale_bits = uint32_t(0x3F800000 + (bias << 23));
    std::memcpy(&system.color_exp_bias[i], &scale_bits, 4);
  }
  // --ao no-AO draws: those sampling the rear-view mirror's resolved
  // view, and opaque draws without the depth test (the sky). kXeFlagSbxNoAo,
  // bit 30 of the flags, past the translator's; see docs/renderer.md.
  static_assert(Translator::kSysFlag_Count <= 30);
  bool no_ao = false;
  if (s.mirror_texture && pixel) {
    for (const ShaderTexture& texture : pixel->textures) {
      const uint32_t word =
          regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 6 * texture.fetch_constant + 1];
      if (GpuPhysicalAddress(word & 0xFFFFF000u) == s.mirror_texture) {
        no_ao = true;
        break;
      }
    }
  }
  // Effects (TOC 71's TSPEFFECT textures: tire smoke, backfire, particles)
  // write the light target (XE_LIGHT, below) so the AO doesn't darken them;
  // not in the normals target or the dithered depth copy.
  bool effect = false;
  if (pixel) {
    for (const ShaderTexture& texture : pixel->textures) {
      const uint32_t word =
          regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 6 * texture.fetch_constant + 1];
      if (replaced::IsEffectPage(GpuPhysicalAddress(word & 0xFFFFF000u) >> 12)) {
        effect = true;
        break;
      }
    }
  }
  {
    // RB_DEPTHCONTROL (0x2200) bit 1: the depth test; RB_BLENDCONTROL0
    // (0x2201) as ONE, ZERO, ADD for color and alpha: opaque.
    const bool depth_tested = (regs.values[0x2200] & 2) != 0;
    const bool opaque = (regs.values[0x2201] & 0x1FFF1FFF) == 0x00010001;
    no_ao = no_ao || (!depth_tested && opaque);
  }
  if (no_ao) {
    system.flags |= 1u << 30;
  }
  // The 2D sprite shaders' mode (sbx_sprite_mode) in the otherwise unused
  // point_vertex_diameter_min; its glow in point_vertex_diameter_max. 1 menu
  // texture filtering, 2 SDF font sheet, 3 UI library SDF (takes precedence
  // over 1); 4 a camera cut for the eye adaptation; 5 the final color without
  // its clamps (--tone_mapping). Only the ports read it. See docs/shaders.md.
  constexpr uint64_t kSpriteTexturedColored = 0x9567C79307ACC6F5ull;  // k82001070_ps_3_0
  constexpr uint64_t kSpriteTextured = 0x800BAA981E59B832ull;         // k820012E8_ps_3_0
  // The font's four shaders, one per channel of its sheet.
  constexpr uint64_t kFontChannels[4] = {0x958E44CCD28B2BE7ull, 0xCA0FB1474BA9BB09ull,
                                         0x95CDB2FE143FD9E7ull, 0xE2CEF62EAE21A6ABull};
  uint32_t sprite_mode = 0;
  const bool textured_sprite =
      pixel && (pixel->port_hash == kSpriteTexturedColored || pixel->port_hash == kSpriteTextured);
  uint64_t ui_sdf = 0;
  if (textured_sprite && !pixel->textures.empty()) {
    ui_sdf = s.textures.DistanceField(
        base, &regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 +
                           6 * pixel->textures[0].fetch_constant]);
  }
  if (ui_sdf != 0) {
    sprite_mode = uint32_t(ui_sdf);
    const uint32_t glow = uint32_t(ui_sdf >> 32);
    std::memcpy(&system.point_vertex_diameter_max, &glow, sizeof(uint32_t));
  } else if (textured_sprite && s.menu_texture_filtering) {
    sprite_mode = 1;
  } else if (pixel && !pixel->textures.empty() &&
             std::find(std::begin(kFontChannels), std::end(kFontChannels), pixel->port_hash) !=
                 std::end(kFontChannels)) {
    const uint32_t word = regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 +
                                      6 * pixel->textures[0].fetch_constant + 1];
    if (const uint64_t font = DistanceFieldFont(GpuPhysicalAddress(word & 0xFFFFF000u))) {
      const uint32_t spread = uint32_t(font >> 32) & 0xFFF;           // 1/16 pixels
      const uint32_t glow_radius = uint32_t(font) & 0xFFF;            // 1/16 pixels
      const uint32_t glow_strength = (uint32_t(font) >> 16) & 0xFF;   // 1/255
      sprite_mode = 2 | (spread * 16) << 8;
      const uint32_t glow = glow_strength == 0 ? 0 : glow_strength | (glow_radius * 16) << 8;
      std::memcpy(&system.point_vertex_diameter_max, &glow, sizeof(uint32_t));
    }
  }
  // The eye adaptation (adapted_luminance.frag, not a sprite shader) starts
  // from this frame's luminance on a camera cut: mode 4.
  constexpr uint64_t kAdaptedLuminance = 0x89DB3429AA053B0Eull;  // 00000034
  if (pixel && pixel->port_hash == kAdaptedLuminance && s.CameraCutFrame()) {
    sprite_mode = 4;
  }
  // The final color into the main view with --tone_mapping: no clamps
  // (final_color.frag), mode 5.
  if (pixel && pixel->port_hash == kFinalColorShader && s.tone_mapping && color &&
      IsMainViewSurface(color->surface)) {
    sprite_mode = 5;
  }
  if (sprite_mode != 0) {
    std::memcpy(&system.point_vertex_diameter_min, &sprite_mode, sizeof(uint32_t));
  }

  // Constants into this frame's ring: system, vertex float, pixel float,
  // bool/loop, fetch. A block equal to the last one written reuses it.
  static_assert(sizeof(system) <= kFloatConstantsRange);
  uint32_t offsets[5];
  if (!s.ReserveDrawConstants() ||
      !s.PlaceConstants(0, &system, sizeof(system), sizeof(system), offsets[0])) {
    s.stats.failed++;
    s.stats.failed_by[4]++;
    return;
  }
  for (uint32_t stage = 0; stage < 2; stage++) {
    const TranslatedShader* shader = stage == 0 ? vertex : pixel;
    uint32_t source = device + (stage == 0 ? kDeviceVertexFloatConstants
                                           : kDevicePixelFloatConstants);
    // Only the registers the shader reads, packed, copied run by run (bit by
    // bit was ~14% of the render thread, mostly mispredicted branches).
    uint32_t* copy = reinterpret_cast<uint32_t*>(s.last_constants.bytes[1 + stage]);
    bool same = s.last_constants.valid[1 + stage];
    uint32_t packed = 0;
    for (uint32_t w = 0; shader && w < 4; w++) {
      uint64_t bits = shader->float_constants[w];
      while (bits) {
        uint32_t first = std::countr_zero(bits);
        uint32_t count = std::countr_one(bits >> first);
        bits = count == 64 ? 0 : bits & ~(((uint64_t(1) << count) - 1) << first);
        if (guest::CopyU32s(base, source + 16 * (64 * w + first), copy + 4 * packed,
                            4 * count)) {
          same = false;
        }
        packed += count;
      }
    }
    if (!s.PlaceConstants(1 + stage, copy, 16 * packed, kFloatConstantsRange,
                          offsets[1 + stage], true, same)) {
      s.stats.failed++;
      s.stats.failed_by[4]++;
      return;
    }
  }
  // log_constant_changes: whether the fetch block changed in constants the shaders read.
  const uint32_t* fetch = &regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0];
  if (s.log_constant_changes && s.last_constants.valid[4] &&
      s.last_constants.sizes[4] == kFetchConstantsRange) {
    const uint32_t* last = reinterpret_cast<const uint32_t*>(s.last_constants.bytes[4]);
    if (std::memcmp(last, fetch, kFetchConstantsRange)) {
      s.stats.fetch_changed++;
      bool texture_differs = false, vertex_differs = false, vertex_address_only = true;
      for (const TranslatedShader* shader : {vertex, pixel}) {
        if (!shader) {
          continue;
        }
        for (const ShaderTexture& texture : shader->textures) {
          uint32_t i = 6 * texture.fetch_constant;
          texture_differs |= !!std::memcmp(last + i, fetch + i, 24);
        }
        for (const ShaderSampler& sampler : shader->samplers) {
          uint32_t i = 6 * sampler.fetch_constant;
          texture_differs |= !!std::memcmp(last + i, fetch + i, 24);
        }
      }
      for (uint32_t k = 0; vertex && k < 96; k++) {
        if (!(vertex->vertex_fetch_constants[k >> 5] & (1u << (k & 31)))) {
          continue;
        }
        if (last[2 * k + 1] != fetch[2 * k + 1]) {
          vertex_differs = true;
          vertex_address_only = false;
        } else if (last[2 * k] != fetch[2 * k]) {
          vertex_differs = true;
        }
      }
      s.stats.fetch_changed_texture += texture_differs;
      s.stats.fetch_changed_vertex += vertex_differs;
      s.stats.fetch_changed_vertex_address += vertex_differs && vertex_address_only;
      s.stats.fetch_changed_unread += !texture_differs && !vertex_differs;
    }
  }
  if (!s.PlaceConstants(3, &regs.values[XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031],
                        kBoolLoopConstantsRange, kBoolLoopConstantsRange, offsets[3]) ||
      !s.PlaceConstants(4, fetch, kFetchConstantsRange, kFetchConstantsRange, offsets[4])) {
    s.stats.failed++;
    s.stats.failed_by[4]++;
    return;
  }
  s.stats.constants_draws++;

  gpu::BindingLayout* vertex_layout = s.GetTextureLayout(vertex, gpu::kStageVertex);
  gpu::BindingLayout* pixel_layout = s.GetTextureLayout(pixel, gpu::kStagePixel);
  if (!vertex_layout || !pixel_layout) {
    s.stats.failed++;
    s.stats.failed_by[5]++;
    return;
  }
  if (s.log_texture_bindings) {
    s.CountDrawBindings(vertex, pixel);
  }
  gpu::BindingSet* vertex_textures = s.GetTextureSet(base, vertex, vertex_layout, 0);
  gpu::BindingSet* pixel_textures = s.GetTextureSet(base, pixel, pixel_layout, 1);
  if (!vertex_textures || !pixel_textures) {
    s.stats.failed++;
    s.stats.failed_by[6]++;
    return;
  }
  PipelineKey key;
  std::memset(&key, 0, sizeof(key));
  key.vertex = s.GetModule(vertex);
  key.pixel = s.GetModule(pixel);
  key.layout = s.GetPipelineLayout(vertex_layout, pixel_layout);
  key.topology = primitive.topology;
  auto mode = regs.Get<reg::PA_SU_SC_MODE_CNTL>();
  key.primitive_restart = (primitive.strip && mode.multi_prim_ib_ena) || rectangle_list;
  key.cull_mode = (mode.cull_front ? uint32_t(gpu::CullMode::kFront) : 0) |
                  (mode.cull_back ? uint32_t(gpu::CullMode::kBack) : 0);
  key.front_clockwise = mode.face != 0;
  if (depth) {
    key.z_enable = depth_control.z_enable;
    key.z_write = depth_control.z_write_enable;
    key.z_func = gpu::CompareOp(depth_control.zfunc);
  }
  key.color_format = color ? color->format : gpu::Format::kUndefined;
  key.depth = depth != nullptr;
  key.samples = color ? color->samples : depth->samples;
  auto blend = regs.Get<reg::RB_BLENDCONTROL>(reg::RB_BLENDCONTROL::rt_register_indices[0]);
  key.src_color = BlendFactor(uint32_t(blend.color_srcblend));
  key.dst_color = BlendFactor(uint32_t(blend.color_destblend));
  key.color_op = BlendOp(uint32_t(blend.color_comb_fcn));
  key.src_alpha = BlendFactor(uint32_t(blend.alpha_srcblend));
  key.dst_alpha = BlendFactor(uint32_t(blend.alpha_destblend));
  key.alpha_op = BlendOp(uint32_t(blend.alpha_comb_fcn));
  key.blend_enable =
      !(key.src_color == gpu::BlendFactor::kOne && key.dst_color == gpu::BlendFactor::kZero &&
        key.color_op == gpu::BlendOp::kAdd && key.src_alpha == gpu::BlendFactor::kOne &&
        key.dst_alpha == gpu::BlendFactor::kZero && key.alpha_op == gpu::BlendOp::kAdd);
  // Normalized: nothing without a pixel shader, for a target it doesn't
  // write, or in depth-only EDRAM mode. The raw mask wrote undefined
  // fragment output: rainbow buildings from draws without a pixel shader.
  key.write_mask =
      draw_util::GetNormalizedColorMask(regs, pixel ? pixel->writes_color_targets : 0) & 0xF;
  // View targets (attached by BeginRendering). Normals: every depth-writing
  // draw of a shader that writes one, except glass, additive draws and the
  // smooth-alpha solids (their own copy, below). Light: every shader that
  // writes it; XE_LIGHT for draws that only add light. See
  // docs/renderer.md.
  const State::ShaderInfo* info = pixel ? &s.InfoOf(*pixel) : nullptr;
  const bool adds = key.blend_enable && key.dst_color == gpu::BlendFactor::kOne &&
                    key.color_op == gpu::BlendOp::kAdd;
  // Smooth-alpha solids (blended, non-additive model draws) write the
  // normals target from a copy drawn first, color and depth off, with a
  // dithered alpha test (kXeFlagSbxDitheredAlpha). Not course decals,
  // depth-biased or equal-tested draws, or glass.
  bool depth_copy = false;
  PipelineKey copy_key{};
  if (s.NormalsFor(color)) {
    const State::XeGtao& x = s.xegtaos[s.ViewOf(*color)];
    key.normals = 1;
    const bool glass =
        info && (info->family == State::kModelGlass ||
                 (info->family == State::kModelLitGlassWhenBlended && key.blend_enable));
    depth_copy = !glass && !effect && !no_ao && x.alpha_depth && info &&
                 (info->family == State::kModelLit || info->family == State::kModelUnlit) &&
                 info->writes_normal && key.blend_enable && !adds && key.write_mask != 0 &&
                 key.z_enable && key.z_func != gpu::CompareOp::kEqual;
    // Opaque equal-tested draws count too: a second pass over depth that
    // may have come from a draw without a pixel shader.
    const bool sets_depth =
        key.z_enable &&
        (key.z_write || (key.z_func == gpu::CompareOp::kEqual && !key.blend_enable));
    key.normals_mask = info && info->writes_normal && (sets_depth || no_ao) && !adds && !glass &&
                               !effect &&
                               !depth_copy
                           ? 0xF
                           : 0;
    key.light_mask = info && info->writes_light ? key.write_mask : 0;
    key.light = x.light && key.light_mask != 0 &&
                (adds || effect || info->family == State::kModelUnlit);
  }
  if (!key.vertex || (pixel && !key.pixel) || !key.layout) {
    s.stats.failed++;
    return;
  }
  if (depth_copy) {
    copy_key = key;
    copy_key.blend_enable = 0;
    copy_key.src_color = copy_key.src_alpha = gpu::BlendFactor::kOne;
    copy_key.dst_color = copy_key.dst_alpha = gpu::BlendFactor::kZero;
    copy_key.color_op = copy_key.alpha_op = gpu::BlendOp::kAdd;
    copy_key.write_mask = 0;
    copy_key.normals_mask = 0xF;
    copy_key.light_mask = 0;
    copy_key.light = 0;
    copy_key.z_write = 0;
    // Drawn before the draw itself, so it must pass at equal depth.
    if (copy_key.z_func == gpu::CompareOp::kLess) {
      copy_key.z_func = gpu::CompareOp::kLessOrEqual;
    } else if (copy_key.z_func == gpu::CompareOp::kGreater) {
      copy_key.z_func = gpu::CompareOp::kGreaterOrEqual;
    }
  }
  bool made = false;
  gpu::Pipeline* pipeline = s.GetPipeline(key, &made);
  gpu::Pipeline* copy_pipeline = depth_copy ? s.GetPipeline(copy_key) : nullptr;
  if (made) {
    // Kept for the next session's warm-up.
    PipelineRecord record;
    record.vertex_hash = lookup.vertex_hash;
    record.vertex_num_reg = program_control & 0x3F;
    record.pixel_hash = pixel ? lookup.pixel_hash : 0;
    record.pixel_num_reg = (program_control >> 8) & 0x3F;
    record.interpolator_mask = interface.interpolator_mask;
    record.param_gen_interpolator = interface.param_gen_interpolator;
    record.param_gen_point = interface.param_gen_point;
    record.rectangle_list = interface.rectangle_list;
    record.state = PipelineStateWords(key);
    s.pipeline_list.Add(record, vertex_ucode, vertex_size, pixel ? pixel_ucode : nullptr,
                        pixel ? pixel_size : 0);
  }
  if (s.watch_draws && main_view_draw &&
      (!s.watch_pixel_shader || (pixel && pixel->hash == s.watch_pixel_shader))) {
    s.WatchDraw(vertex, pixel, index_address, primitive_count, key,
                reinterpret_cast<const uint32_t*>(s.constant_block().mapped + offsets[0]),
                reinterpret_cast<const uint32_t*>(s.constant_block().mapped + offsets[1]),
                reinterpret_cast<const uint32_t*>(s.constant_block().mapped + offsets[2]),
                &regs.values[XE_GPU_REG_SHADER_CONSTANT_BOOL_000_031],
                &regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0]);
  }
  if (!pipeline) {
    s.stats.failed++;
    return;
  }

  // Indices and vertex buffers into the mirror (inline vertices are there
  // already). Vertex fetch constant: word 0 address (low 2 bits the type),
  // word 1 bits 2-25 the size in words.
  if (!call.inline_vertices && mirror_per_draw) {
    s.Mirror(base, index_address, index_count * (index_32bit ? 4 : 2), true,
             s.draw_index_newest);
  }
  // A vertex buffer is copied up to the highest vertex used, even past its
  // fetch constant's size, as the GPU reads whatever is there.
  for (uint32_t k = 0; k < 96 && !call.inline_vertices && mirror_per_draw; k++) {
    if (!(vertex->vertex_fetch_constants[k >> 5] & (1u << (k & 31)))) {
      continue;
    }
    uint32_t word0 = regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 2 * k];
    uint32_t word1 = regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 2 * k + 1];
    uint32_t size = ((word1 >> 2) & 0xFFFFFFu) * 4;
    for (const auto& [fetch_constant, stride_words] : vertex->vertex_strides) {
      uint64_t needed = (uint64_t(max_vertex) + 1) * stride_words * 4;
      if (fetch_constant == k && needed > size && needed < (64u << 20)) {
        s.stats.vertex_overruns++;
        if (!s.stats.vertex_overrun_sample[1]) {
          s.stats.vertex_overrun_sample = {word0 & 0x1FFFFFFCu, size, uint32_t(needed),
                                           max_vertex, stride_words};
        }
        size = uint32_t(needed);
      }
    }
    if (s.check_mirror_frames) {
      uint64_t begin = UINT64_MAX, end = 0;
      for (const auto& [fetch_constant, stride_words] : vertex->vertex_strides) {
        if (fetch_constant == k && min_vertex <= max_vertex) {
          begin = std::min(begin, uint64_t(min_vertex) * stride_words * 4);
          end = std::max(end, (uint64_t(max_vertex) + 1) * stride_words * 4);
        }
      }
      if (begin >= end) {
        begin = 0;
        end = size;  // stride unknown: the whole buffer
      }
      end = std::min<uint64_t>(end, size);
      if (begin < end) {
        uint32_t address = (word0 & 0x1FFFFFFCu) + uint32_t(begin);
        uint32_t length = uint32_t(end - begin);
        if (s.used_mirrored.insert((uint64_t(address) << 32) | length).second) {
          s.used_vertex_bytes += length;
        }
      }
    }
    s.Mirror(base, word0 & 0x1FFFFFFCu, size, false);
  }

  s.BeginRendering(commands, color, depth);
  if (color && State::IsMainViewSurface(color->surface) &&
      color->format == gpu::Format::kR16G16B16A16Float) {
    s.main_view = color;
  }
  // Placed from guest pixels by the targets' scale (color and depth share
  // one), or in the frame's 16:9 box (DrawMapping); the NDC scale and offset
  // are ratios, unchanged.
  s.boxed = s.aspect < 1.0f && !Renderer_ReplayingInRace();
  const State::DrawShape shape = s.ShapeOf(call, vertex, pixel);
  // The debug camera's HUD off: the UI library's draws, and in races the
  // game's quads into the frame that don't cover it (the 3D view and fades
  // do).
  if (s.hide_hud && !shape.samples_wide &&
      (shape.ui_library ||
       (color && color->screen && color->samples == gpu::SampleCount::k1 &&
        call.inline_vertices && !shape.full_frame && Renderer_ReplayingInRace()))) {
    return;
  }
  if (shape.ui_library && shape.full_frame && !shape.samples_wide) {
    s.screen_frame = true;
  }
  for (Target* drawn : {color, depth}) {
    if (drawn && shape.samples_wide) {
      drawn->wide_content = true;
    }
  }
  const State::Mapping mapping = s.DrawMapping(color ? *color : *depth, shape);
  gpu::Viewport viewport{mapping.X(float(viewport_info.xy_offset[0])),
                         mapping.Y(float(viewport_info.xy_offset[1])),
                         float(viewport_info.xy_extent[0]) * mapping.scale.x,
                         float(viewport_info.xy_extent[1]) * mapping.scale.y,
                         viewport_info.z_min,
                         viewport_info.z_max};
  uint32_t scissor_left = uint32_t(std::max(mapping.RoundX(int32_t(scissor.offset[0])), 0));
  uint32_t scissor_top = uint32_t(std::max(mapping.RoundY(int32_t(scissor.offset[1])), 0));
  uint32_t scissor_right_scaled = uint32_t(std::max(mapping.RoundX(int32_t(scissor_right)), 0));
  uint32_t scissor_bottom_scaled = uint32_t(std::max(mapping.RoundY(int32_t(scissor_bottom)), 0));
  const float draw_scale = std::max(mapping.scale.x, mapping.scale.y);
  gpu::Rect2D scissor_rect{
      {int32_t(scissor_left), int32_t(scissor_top)},
      {std::min(scissor_right_scaled, extent.width) - std::min(scissor_left, extent.width),
       std::min(scissor_bottom_scaled, extent.height) - std::min(scissor_top, extent.height)}};
  // Set for every pipeline (it's dynamic in all of them), used with depth.
  float slope = 0.0f, constant = 0.0f;
  if (depth) {
    // The guest's depth is float24 (24_8_FLOAT) or unorm24, the slope in 1/16 pixels.
    draw_util::GetPreferredFacePolygonOffset(regs, primitive.polygonal, slope, constant);
    constant *= depth->surface.format == uint32_t(xenos::DepthRenderTargetFormat::kD24S8)
                    ? draw_util::kD3D10PolygonOffsetFactorUnorm24
                    : draw_util::kD3D10PolygonOffsetFactorFloat24;
    // Scaled pixels are smaller, so the slope scales too.
    slope *= xenos::kPolygonOffsetScaleSubpixelUnit * std::max(draw_scale, 1.0f);
    if (constant != 0.0f || slope != 0.0f) {
      s.stats.depth_biased++;
    }
    if (key.z_enable && key.z_func == gpu::CompareOp::kEqual) {
      s.stats.depth_equal++;
    }
  }
  // RB_BLEND_RED/GREEN/BLUE/ALPHA, for the constant blend factors.
  float blend_constants[4];
  std::memcpy(blend_constants, &regs.values[0x2105], sizeof(blend_constants));
  gpu::BindingSet* sets[4] = {s.draw_mirror().set, s.constant_block().set, vertex_textures,
                              pixel_textures};

  // Indexed draws bind the mirror at offset 0 and start with firstIndex, so
  // consecutive draws share the binding (unless an address isn't a multiple
  // of the index size).
  State::RecordedState now{};
  now.valid = true;
  now.viewport = viewport;
  now.scissor = scissor_rect;
  now.bias[0] = constant;
  now.bias[1] = slope;
  std::memcpy(now.blend_constants, blend_constants, sizeof(blend_constants));
  now.pipeline = pipeline;
  now.layout = key.layout;
  std::memcpy(now.sets, sets, sizeof(sets));
  std::memcpy(now.offsets, offsets, sizeof(offsets));
  now.indexed = rectangle_list || quad_list || !call.inline_vertices;
  now.index_buffer = s.draw_mirror().buffer;
  now.index_type = rectangle_list || quad_list || index_32bit ? gpu::IndexType::kUint32
                                                              : gpu::IndexType::kUint16;
  uint32_t index_bytes = now.index_type == gpu::IndexType::kUint32 ? 4 : 2;
  uint64_t index_start = rectangle_list ? kRectangleIndices
                         : quad_list    ? kQuadIndices
                                        : index_address;
  // Triangle fans where the back end has none: a list in the mirror.
  uint32_t fan_count = 0;
  if (primitive.topology == gpu::Topology::kTriangleFan &&
      !s.gpu_device->caps().triangle_fans) {
    fan_count = s.FanToList(base, call.inline_vertices, index_32bit, index_address, index_count,
                            key.primitive_restart, index_start, now.index_type);
    if (!fan_count) {
      s.stats.unsupported++;
      return;
    }
    now.indexed = true;
    index_bytes = now.index_type == gpu::IndexType::kUint32 ? 4 : 2;
  }
  uint32_t first_index = 0;
  if (s.skip_repeated_state && index_start % index_bytes == 0) {
    first_index = uint32_t(index_start / index_bytes);
  } else {
    now.index_offset = index_start;
  }

  // State calls that repeat what the command buffer already holds; with
  // skip_repeated_state they aren't recorded again.
  const State::RecordedState& last = s.recorded;
  auto same = [](const auto& a, const auto& b) { return !std::memcmp(&a, &b, sizeof(a)); };
  bool repeated[9] = {};
  bool both_indexed = last.valid && now.indexed && last.indexed;
  if (last.valid) {
    repeated[0] = same(last.viewport, now.viewport);
    repeated[1] = same(last.scissor, now.scissor);
    repeated[2] = same(last.bias, now.bias);
    repeated[3] = same(last.blend_constants, now.blend_constants);
    repeated[4] = last.pipeline == now.pipeline;
    repeated[5] = last.layout == now.layout && same(last.sets, now.sets);
    repeated[6] = both_indexed && last.index_buffer == now.index_buffer &&
                  last.index_offset == now.index_offset && last.index_type == now.index_type;
    repeated[7] = both_indexed && last.index_buffer == now.index_buffer &&
                  last.index_type == now.index_type;
    repeated[8] = repeated[5] && same(last.offsets, now.offsets);
    s.stats.state_compared++;
    for (int i = 0; i < 9; i++) {
      s.stats.state_repeated[i] += repeated[i];
    }
    if (s.log_constant_changes && repeated[5] && !repeated[8]) {
      s.stats.offsets_differ++;
      uint32_t differ = 0;
      for (int i = 0; i < 5; i++) {
        if (last.offsets[i] != now.offsets[i]) {
          s.stats.offset_differs[i]++;
          differ |= 1u << i;
        }
      }
      s.stats.only_fetch_offset_differs += differ == 1u << 4;
    }
  }
  bool skip = s.skip_repeated_state;
  // Smooth-alpha solids: the normals-only copy first (not for depth-biased decals).
  if (copy_pipeline && constant == 0.0f && slope == 0.0f) {
    // Dithered alpha test (kXeFlagSbxDitheredAlpha, bit 31, past the
    // translator's flags), moved each frame by the reference.
    static_assert(Translator::kSysFlag_Count <= 31);
    Translator::SystemConstants copy_system = system;
    copy_system.flags |= 1u << 31;
    copy_system.alpha_test_reference = float(s.frame_serial % 64);
    uint32_t copy_offsets[5];
    std::copy(offsets, offsets + 5, copy_offsets);
    if (s.PlaceConstants(0, &copy_system, sizeof(copy_system), sizeof(copy_system),
                         copy_offsets[0])) {
      commands->SetViewport(viewport);
      commands->SetScissor(scissor_rect);
      commands->SetDepthBias(constant, 0.0f, slope);
      commands->SetBlendConstants(blend_constants);
      commands->BindPipeline(copy_pipeline);
      commands->BindSets(gpu::BindPoint::kGraphics, key.layout, 0, {sets, 4}, {copy_offsets, 5});
      if (now.indexed) {
        commands->BindIndexBuffer(now.index_buffer, now.index_offset, now.index_type);
      }
      if (fan_count) {
        commands->DrawIndexed(fan_count, 1, first_index, 0, 0);
      } else if (rectangle_list) {
        commands->DrawIndexed(RectangleIndexCount(index_count / 3), 1, first_index, 0, 0);
      } else if (quad_list) {
        commands->DrawIndexed(index_count / 4 * 6, 1, first_index, 0, 0);
      } else if (call.inline_vertices) {
        commands->Draw(index_count, 1, 0, 0);
      } else {
        commands->DrawIndexed(index_count, 1, first_index, 0, 0);
      }
      s.recorded.valid = false;
      skip = false;
    }
  }
  if (!(skip && repeated[0])) {
    commands->SetViewport(viewport);
  }
  if (!(skip && repeated[1])) {
    commands->SetScissor(scissor_rect);
  }
  if (!(skip && repeated[2])) {
    commands->SetDepthBias(constant, 0.0f, slope);
  }
  if (!(skip && repeated[3])) {
    commands->SetBlendConstants(blend_constants);
  }
  if (!(skip && repeated[4])) {
    commands->BindPipeline(pipeline);
  }
  if (!(skip && repeated[8])) {
    commands->BindSets(gpu::BindPoint::kGraphics, key.layout, 0, {sets, 4}, {offsets, 5});
  }
  if (now.indexed && !(skip && repeated[6])) {
    commands->BindIndexBuffer(now.index_buffer, now.index_offset, now.index_type);
  }
  if (fan_count) {
    commands->DrawIndexed(fan_count, 1, first_index, 0, 0);
  } else if (rectangle_list) {
    commands->DrawIndexed(RectangleIndexCount(index_count / 3), 1, first_index, 0, 0);
  } else if (quad_list) {
    commands->DrawIndexed(index_count / 4 * 6, 1, first_index, 0, 0);
  } else if (call.inline_vertices) {
    commands->Draw(index_count, 1, 0, 0);
  } else {
    commands->DrawIndexed(index_count, 1, first_index, 0, 0);
  }
  if (!now.indexed && last.valid) {
    // A draw without indices leaves the earlier binding in place.
    now.indexed = last.indexed;
    now.index_buffer = last.index_buffer;
    now.index_offset = last.index_offset;
    now.index_type = last.index_type;
  }
  s.recorded = now;
  s.stats.drawn++;
  // The game's final color into the main view: its resolve after this one
  // takes the tone mapping and CAS (ApplyFinalPasses).
  if (pixel && pixel->port_hash == kFinalColorShader && color &&
      IsMainViewSurface(color->surface)) {
    s.final_color_target = color;
  }
  // The race and menu views' opaque model draws (matWVPVS in c0-c3), for
  // the object motion (motion vectors, made with the AO).
  if (vertex && color && key.z_enable && key.z_write && !call.inline_vertices && !fan_count &&
      !rectangle_list && !quad_list && (vertex->float_constants[0] & 0xF) == 0xF) {
    const State::ViewKind view = s.ViewOf(*color);
    if ((view == State::kRaceView || view == State::kMenuView) && s.MotionWanted(view)) {
      s.RecordObjectMotion(view, *vertex, fetch, index_address, index_32bit, index_count, key,
                           sets, offsets, viewport, scissor_rect, constant, slope);
    }
  }
  // The draw ID pass redraws indexed draws only, of the first 3D view drawn
  // this frame (the race's main view, or the garage's).
  bool id_draw = false;
  if ((s.record_draws || s.id_view > 0) && color && !call.inline_vertices) {
    if (!s.id_target) {
      const State::ViewKind view = s.ViewOf(*color);
      if (view == State::kRaceView || view == State::kMenuView) {
        const gpu::Extent2D drawn =
            view == State::kRaceView ? s.MainViewDrawn(*color) : color->extent;
        s.id_target = color;
        s.id_extent = {std::min({drawn.width, color->extent.width, s.shown_extent.width}),
                       std::min({drawn.height, color->extent.height, s.shown_extent.height})};
      }
    }
    id_draw = color == s.id_target;
  }
  if (id_draw) {
    IdDraw& id = s.id_draws.emplace_back();
    if (s.record_draws) {
      // Frame dump: the draw's number in frame.json.
      id.number = uint32_t(s.dump_frame.draws.size() - 1);
    } else {
      // --shader_id_view: an ID from the pixel shader's hash, the draw's, or
      // the vertex shader's (0xFFFFFFFF is "no draw").
      const uint64_t pixel_hash = pixel ? pixel->hash : 0;
      const uint64_t vertex_hash = vertex ? vertex->hash : 0;
      auto fold = [](uint64_t h) { return uint32_t(h ^ (h >> 32)); };
      uint32_t number = s.id_view == 3 ? fold(vertex_hash) : fold(pixel_hash);
      if (s.id_view == 2) {
        number ^= (s.id_view_draw + 1) * 0x9E3779B9u;
      }
      if (number == UINT32_MAX) {
        number = UINT32_MAX - 1;
      }
      s.id_view_draw++;
      id.number = number;
      auto [at, added] = s.id_legend_index.try_emplace(number, s.id_legend_frame.size());
      if (added) {
        Passes::ShaderIdEntry& entry = s.id_legend_frame.emplace_back();
        entry.id = number;
        Passes::ShaderIdColor(number, entry.color);
        entry.pixel_shader = pixel_hash;
        entry.vertex_shader = vertex_hash;
      }
      s.id_legend_frame[at->second].draws++;
    }
    id.vertex = key.vertex;
    id.layout = key.layout;
    std::copy(sets, sets + 4, id.sets);
    std::copy(offsets, offsets + 5, id.offsets);
    id.viewport = viewport;
    id.scissor = scissor_rect;
    id.index_offset = index_address;
    id.index_type = index_32bit ? gpu::IndexType::kUint32 : gpu::IndexType::kUint16;
    id.index_count = index_count;
    id.key = key;
    id.bias_constant = constant;
    id.bias_slope = slope;
  }
}

gpu::Pipeline* Passes::State::GetIdPipeline(const IdDraw& draw) {
  PipelineKey key = draw.key;
  key.pixel = nullptr;
  key.blend_enable = key.write_mask = 0;
  key.src_color = key.dst_color = key.src_alpha = key.dst_alpha = gpu::BlendFactor(0);
  key.color_op = key.alpha_op = gpu::BlendOp(0);
  key.color_format = gpu::Format::kUndefined;
  key.samples = gpu::SampleCount(0);
  key.normals = key.normals_mask = key.light_mask = key.light = 0;
  auto [it, added] = id_pipelines.try_emplace(key, nullptr);
  if (!added) {
    return it->second;
  }
  if (!id_pixel) {
    id_pixel = MakeShader(gpu::kStagePixel, k_id_frag, sizeof(k_id_frag));
  }
  gpu::GraphicsPipelineDesc info;
  info.layout = id_layouts[draw.layout];
  info.vertex.shader = draw.vertex;
  info.pixel.shader = id_pixel;
  info.topology = key.topology;
  info.primitive_restart = key.primitive_restart;
  info.cull = gpu::CullMode(key.cull_mode);
  info.front_clockwise = key.front_clockwise;
  info.depth_bias = true;
  info.line_width = g_line_width;
  info.line_target[0] = g_line_target[0];
  info.line_target[1] = g_line_target[1];
  info.samples = gpu::SampleCount::k1;
  info.depth_test = key.z_enable;
  info.depth_write = key.z_write;
  info.depth_compare = key.z_func;
  info.color_count = 1;
  info.color_formats[0] = gpu::Format::kR32Uint;
  info.depth_format = kDepthFormat;
  it->second = gpu_device->CreateGraphicsPipeline(info);
  return it->second;
}

bool Passes::State::CreateIdImages() {
  if (id_image.image) {
    return true;
  }
  // The shown extent holds both the race's main view and the garage's.
  return CreateImage(id_image, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR32Uint,
                     {shown_extent.width, shown_extent.height, 1}, 1,
                     gpu::kTextureColorTarget | gpu::kTextureCopySource | gpu::kTextureSampled,
                     gpu::kAspectColor) &&
         CreateImage(id_depth, gpu::TextureType::k2D, gpu::ViewType::k2D, kDepthFormat,
                     {shown_extent.width, shown_extent.height, 1}, 1, gpu::kTextureDepthTarget,
                     kDepthStencilAspects);
}

void Passes::State::DrawIds(gpu::CommandList* commands) {
  if (!CreateIdImages() || !id_extent.width || !id_extent.height) {
    return;
  }
  EndRendering(commands);
  gpu::Layout color_layout = gpu::Layout::kUndefined, depth_layout = gpu::Layout::kUndefined;
  Transition(commands, id_image.image, gpu::kAspectColor, color_layout, gpu::Layout::kColorTarget);
  Transition(commands, id_depth.image, kDepthStencilAspects, depth_layout,
             gpu::Layout::kDepthTarget);
  // Depth cleared to far: 0 for the game's reversed depth (greater tests).
  bool reversed = false;
  for (const IdDraw& draw : id_draws) {
    reversed |= draw.key.z_enable && (draw.key.z_func == gpu::CompareOp::kGreater ||
                                      draw.key.z_func == gpu::CompareOp::kGreaterOrEqual);
  }
  gpu::RenderingDesc info;
  info.area = {{0, 0}, id_extent};
  info.color_count = 1;
  info.colors[0].view = id_image.view;
  info.colors[0].load = gpu::LoadOp::kClear;
  info.colors[0].clear_is_uint = true;
  info.colors[0].clear_uint[0] = UINT32_MAX;
  info.depth.view = id_depth.view;
  info.depth.load = gpu::LoadOp::kClear;
  info.depth.store = false;
  info.depth.clear_depth = reversed ? 0.0f : 1.0f;
  commands->BeginRendering(info);
  for (const IdDraw& draw : id_draws) {
    gpu::Pipeline* pipeline = GetIdPipeline(draw);
    if (!pipeline) {
      continue;
    }
    gpu::Rect2D scissor = draw.scissor;
    scissor.extent.width = std::min<uint32_t>(
        scissor.extent.width,
        uint32_t(std::max(0, int32_t(id_extent.width) - scissor.offset.x)));
    scissor.extent.height = std::min<uint32_t>(
        scissor.extent.height,
        uint32_t(std::max(0, int32_t(id_extent.height) - scissor.offset.y)));
    commands->SetViewport(draw.viewport);
    commands->SetScissor(scissor);
    commands->SetDepthBias(draw.bias_constant, 0.0f, draw.bias_slope);
    commands->BindPipeline(pipeline);
    gpu::PipelineLayout* layout = id_layouts[draw.layout];
    commands->BindSets(gpu::BindPoint::kGraphics, layout, 0, {draw.sets, 4}, {draw.offsets, 5});
    commands->PushConstants(layout, gpu::kStagePixel, 0, 4, &draw.number);
    commands->BindIndexBuffer(draw_mirror().buffer, draw.index_offset, draw.index_type);
    commands->DrawIndexed(draw.index_count, 1, 0, 0, 0);
  }
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, id_image.image, gpu::kAspectColor, color_layout, gpu::Layout::kCopySource);
  id_drawn = true;
}

bool Passes::State::CreateIdViewResources() {
  if (id_view_set) {
    return true;
  }
  if (id_view_failed) {
    return false;
  }
  id_view_failed = true;  // until it's all made
  id_view_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel}});
  if (!id_view_set_layout) {
    return false;
  }
  // Push constants: the frame's extent and the ID image's drawn part.
  id_view_layout = MakePipelineLayout({id_view_set_layout}, {gpu::kStagePixel, 0, 16});
  if (!id_view_layout) {
    return false;
  }
  id_view_pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 1}});
  if (!id_view_pool) {
    return false;
  }
  gpu::BindingSet* set = gpu_device->AllocateSet(id_view_pool, id_view_set_layout);
  if (!set) {
    return false;
  }
  // The ID image lives as long as the set, so it's written once.
  Write({TextureWrite(set, 0, id_image.view, gpu::BindingType::kCombinedTextureSampler,
                      resolve_sampler, gpu::Layout::kShaderRead)});
  id_view_pixel =
      MakeShader(gpu::kStagePixel, k_shader_id_view_frag, sizeof(k_shader_id_view_frag));
  if (!id_view_pixel) {
    return false;
  }
  id_view_set = set;
  id_view_failed = false;
  return true;
}

// --shader_id_view: the ID pass drawn over the front buffer, each ID in its
// color, the frame showing through where no draw wrote.
void Passes::State::DrawShaderIdView(gpu::CommandList* commands, Target& target,
                                     gpu::Extent2D extent) {
  if (id_view <= 0 || id_draws.empty() || !CreateIdImages() || !CreateIdViewResources()) {
    return;
  }
  DrawIds(commands);
  if (!id_drawn) {
    return;
  }
  gpu::BlendState blending;
  blending.enable = true;
  blending.src_color = gpu::BlendFactor::kSrcAlpha;
  blending.dst_color = gpu::BlendFactor::kOneMinusSrcAlpha;
  blending.color_op = gpu::BlendOp::kAdd;
  blending.src_alpha = gpu::BlendFactor::kZero;
  blending.dst_alpha = gpu::BlendFactor::kOne;
  blending.alpha_op = gpu::BlendOp::kAdd;
  blending.write_mask = gpu::kWriteAll;
  auto [it, added] = id_view_pipelines.try_emplace({target.format, target.samples}, nullptr);
  if (added) {
    it->second = MakeFullscreenPipeline(id_view_pixel, id_view_layout, target.format,
                                        target.samples, 1, nullptr, &blending);
  }
  if (!it->second) {
    return;
  }
  // DrawIds leaves the ID image ready to copy; read here, then put back.
  gpu::Layout id_layout = gpu::Layout::kCopySource;
  Transition(commands, id_image.image, gpu::kAspectColor, id_layout, gpu::Layout::kShaderRead);
  Transition(commands, target.image.image, gpu::kAspectColor, target.layout,
             gpu::Layout::kColorTarget);
  gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = target.image.view;
  info.colors[0].load = gpu::LoadOp::kLoad;
  commands->BeginRendering(info);
  gpu::Viewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(it->second);
  commands->BindSets(gpu::BindPoint::kGraphics, id_view_layout, 0, {&id_view_set, 1});
  const float constants[4] = {float(extent.width), float(extent.height), float(id_extent.width),
                              float(id_extent.height)};
  commands->PushConstants(id_view_layout, gpu::kStagePixel, 0, sizeof(constants), constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, id_image.image, gpu::kAspectColor, id_layout, gpu::Layout::kCopySource);
}

void Passes::AfterDraw(gpu::CommandList* commands, uint8_t* base, uint32_t id, uint32_t payload,
                       uint32_t arg1) {
  State& s = *state_;
  // Only indexed draws for now (command 18, 12 bytes an item).
  if (id != 18) {
    s.stats.unsupported += arg1;
    return;
  }
  uint32_t device = guest::LoadU32(base, kDevicePointer);
  s.ReadState(base, device);
  for (uint32_t i = 0; i < arg1; i++) {
    uint32_t item = payload + 12 * i;
    DrawCall call;
    call.type = guest::LoadU32(base, item);
    call.base_start = guest::LoadU32(base, item + 4);
    call.primitive_count = guest::LoadU32(base, item + 8);
    s.Draw(commands, base, device, call);
    if (s.glow_history.pending) {
      s.UpdateGlowHistory(commands, base);
    }
  }
}

uint32_t Passes::State::FanToList(uint8_t* base, bool inline_vertices, bool index_32bit,
                                  uint32_t index_address, uint32_t count, bool restart,
                                  uint64_t& start, gpu::IndexType& type) {
  // Inline vertices are numbered by the host; guest indices are copied as
  // they are (the shaders swap them).
  const uint32_t bytes = inline_vertices || index_32bit ? 4 : 2;
  const uint32_t slot = fan_slot_size();
  const uint32_t offset = (fan_offset + 15) & ~15u;
  if (count < 3 || offset + uint64_t(count - 2) * 3 * bytes > slot) {
    return 0;
  }
  const uint32_t address = kFanIndices + (mirror_by_tick ? frame * slot : 0) + offset;
  uint8_t* out = draw_mirror().mapped + address;
  const uint8_t* in = inline_vertices ? nullptr : PhysicalHostAddress(base, index_address);
  auto read = [&](uint32_t i) {
    uint32_t value = i;
    if (in) {
      value = 0;
      std::memcpy(&value, in + size_t(i) * bytes, bytes);
    }
    return value;
  };
  const uint32_t cut = bytes == 4 ? 0xFFFFFFFFu : 0xFFFFu;
  uint32_t written = 0;
  for (uint32_t first = 0; first < count;) {
    uint32_t end = first;
    while (end < count && !(restart && in && read(end) == cut)) {
      end++;
    }
    const uint32_t hub = read(first);
    for (uint32_t k = first + 1; k + 1 < end; k++) {
      for (uint32_t value : {hub, read(k), read(k + 1)}) {
        std::memcpy(out + size_t(written++) * bytes, &value, bytes);
      }
    }
    first = end + 1;
  }
  fan_offset = offset + written * bytes;
  start = address;
  type = bytes == 4 ? gpu::IndexType::kUint32 : gpu::IndexType::kUint16;
  return written;
}

void Passes::InlineDraw(gpu::CommandList* commands, uint8_t* base, uint32_t type, uint32_t count,
                        uint32_t stride, uint32_t data) {
  State& s = *state_;
  uint32_t size = count * stride;
  uint32_t offset = (s.inline_offset + 15) & ~15u;
  if (!count || !stride || offset + size > s.inline_slot_size()) {
    s.stats.failed++;
    s.stats.failed_by[7]++;
    return;
  }
  s.inline_offset = offset + size;
  DrawCall call;
  call.type = type;
  call.inline_vertices = true;
  call.vertex_count = count;
  call.vertex_stride = stride;
  call.vertex_address =
      kInlineVertices + (s.mirror_by_tick ? s.frame * s.inline_slot_size() : 0) + offset;
  std::memcpy(s.draw_mirror().mapped + call.vertex_address, base + data, size);
  s.stats.mirrored_bytes += size;
  uint32_t device = guest::LoadU32(base, kDevicePointer);
  s.ReadState(base, device);
  // What BeginVertices wrote to the GPU instead of the shadow.
  uint32_t* fetch = &s.regs.values[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0];
  fetch[2 * (kInlineFetchConstant - 2)] = 1;
  fetch[2 * (kInlineFetchConstant - 2) + 1] = 0;
  fetch[2 * (kInlineFetchConstant - 1)] = 1;
  fetch[2 * (kInlineFetchConstant - 1) + 1] = 0;
  fetch[2 * kInlineFetchConstant] = call.vertex_address | 3;
  fetch[2 * kInlineFetchConstant + 1] =
      0x10000000u | ((size / 4) << 2) | uint32_t(xenos::Endian::k8in32);
  s.regs.values[XE_GPU_REG_VGT_INDX_OFFSET] = 0;
  s.Draw(commands, base, device, call);
  if (s.glow_history.pending) {
    s.UpdateGlowHistory(commands, base);
  }
  // Read them from the shadow again next time.
  static_assert((kInlineFetchConstant - 2) / 3 == kInlineFetchConstant / 3);
  MarkFetchConstantsDirty(1ull << (63 - kInlineFetchConstant / 3));
  MarkRegistersDirty(XE_GPU_REG_VGT_INDX_OFFSET, 1ull << 63);
}

void Passes::AfterClear(gpu::CommandList* commands, uint8_t* base, uint32_t payload,
                        uint32_t arg1) {
  State& s = *state_;
  uint32_t device = guest::LoadU32(base, kDevicePointer);
  // Command 26's item (280 bytes): +4 rect count (rects from +12), +8 flags
  // (bits 0-3 render targets 0-3, 0x10 Z, 0x20 stencil), +268 color
  // (D3DCOLOR), +272 Z, +276 stencil. Rects are ignored: the whole target
  // is cleared.
  for (uint32_t i = 0; i < arg1; i++) {
    uint32_t item = payload + 280 * i;
    uint32_t flags = guest::LoadU32(base, item + 8);
    s.stats.clears++;
    if (guest::LoadU32(base, item + 4)) {
      s.stats.clear_rects++;
    }
    if (flags & 0xF) {
      uint32_t color = guest::LoadU32(base, item + 268);
      ClearValue value{};
      value.color = {{float((color >> 16) & 0xFF) / 255.0f, float((color >> 8) & 0xFF) / 255.0f,
                      float(color & 0xFF) / 255.0f, float(color >> 24) / 255.0f}};
      if (flags & 0xE) {
        s.stats.extra_targets++;
      }
      if (uint32_t object = guest::LoadU32(base, device + kDeviceRenderTarget0); object && (flags & 1)) {
        if (Target* target = s.GetTarget(commands, base, object, false)) {
          s.ClearTarget(commands, *target, value);
        }
      }
    }
    if (flags & 0x30) {
      uint32_t object = guest::LoadU32(base, device + kDeviceDepthStencil);
      Target* target = object ? s.GetTarget(commands, base, object, true) : nullptr;
      if (target) {
        ClearValue value{};
        uint32_t z = guest::LoadU32(base, item + 272);
        std::memcpy(&value.depth_stencil.depth, &z, 4);
        value.depth_stencil.stencil = guest::LoadU32(base, item + 276) & 0xFF;
        s.ClearTarget(
            commands, *target, value,
            ((flags & 0x10) ? gpu::kAspectDepth : 0) | ((flags & 0x20) ? gpu::kAspectStencil : 0));
      }
    }
  }
}

void Passes::AfterResolve(gpu::CommandList* commands, uint8_t* base, uint32_t payload,
                          uint32_t arg1) {
  State& s = *state_;
  uint32_t device = guest::LoadU32(base, kDevicePointer);
  // Command 25's item (68 bytes); its flags are State::Resolve's.
  for (uint32_t i = 0; i < arg1; i++) {
    uint32_t item = payload + 68 * i;
    uint32_t fields = guest::LoadU32(base, item);
    uint32_t flags = guest::LoadU32(base, item + 4);
    int32_t rect[4], point[2];
    for (uint32_t k = 0; k < 4; k++) {
      rect[k] = int32_t(guest::LoadU32(base, item + 8 + 4 * k));
    }
    point[0] = int32_t(guest::LoadU32(base, item + 28));
    point[1] = int32_t(guest::LoadU32(base, item + 32));
    // The clear color's 4 bytes, as floats.
    float color[4] = {};
    for (uint32_t c = 0; (fields & 8) && c < 4; c++) {
      color[c] = float(guest::LoadU8(base, item + 44 + c)) / 255.0f;
    }
    uint32_t z = guest::LoadU32(base, item + 48);
    float clear_z;
    std::memcpy(&clear_z, &z, 4);
    s.Resolve(commands, base, device, flags, (fields & 1) ? rect : nullptr,
              (fields & 2) ? guest::LoadU32(base, item + 24) : 0, (fields & 4) ? point : nullptr,
              guest::LoadU32(base, item + 36) || guest::LoadU32(base, item + 40), color, clear_z,
              guest::LoadU32(base, item + 52), true);
  }
}

void Passes::State::Resolve(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                            uint32_t flags, const int32_t* rect, uint32_t destination,
                            const int32_t* point, bool level_or_slice, const float* clear_color,
                            float clear_z, uint32_t clear_stencil, bool apply_clears) {
  // Flags as the XDK's D3DRESOLVE ones, likely: bits 0-1 render target, 0x4
  // depth instead, 0x100 then clear the render target, 0x200 clear depth
  // and stencil, bits 26-31 exponent bias.
  constexpr uint32_t kKnownFlags = 0xFC000000u | 0x300 | 0x7;
  if (flags & ~kKnownFlags) {
    stats.resolve_unknown_flags++;
    stats.resolve_flags_sample = flags;
  }
  bool from_depth = flags & 4;
  uint32_t color_object = guest::LoadU32(base, device + kDeviceRenderTarget0 + 4 * (flags & 3));
  uint32_t depth_object = guest::LoadU32(base, device + kDeviceDepthStencil);
  uint32_t source_object = from_depth ? depth_object : color_object;
  Target* source = source_object ? GetTarget(commands, base, source_object, from_depth) : nullptr;
  if (source && !from_depth && destination && source->surface.msaa == 2 &&
      source->surface.pitch == kMirrorPitch) {
    mirror_texture = GpuPhysicalAddress(guest::LoadU32(base, destination + 32) &
                                        0xFFFFF000u);  // its fetch constant's word 1
  }
  if (source && !from_depth && IsMainViewSurface(source->surface) &&
      source->format == gpu::Format::kR16G16B16A16Float) {
    // The main view's color: in a race, its first resolve is the opaque
    // scene (read by the transparent draws), its second the whole scene, read
    // by the post-processing. CMAA2 goes before that one by default, so the
    // post-processing reads the anti-aliased scene.
    ++main_view_resolves;
    if (main_view_resolves == kXeGtaoRaceResolve) {
      if (xegtaos[kRaceView].enabled) {
        XeGTAOAtResolve(commands, base, device, *source, kRaceView);
      } else if (MotionWanted(kRaceView)) {
        BuildDepthMotion(commands, base, device, kRaceView);
      }
      if (upscale) {
        // The whole scene, before the post-processing reads it. With DLSS
        // the resolve (and the rest of the frame) takes the full-size view.
        source = ApplyUpscaler(commands, base, color_object, *source, kRaceView);
      }
    }
    if (source == final_color_target) {
      // The game's final color is in: the tone mapping and CAS before it's shown.
      final_color_target = nullptr;
      ApplyFinalPasses(commands, final_passes, *source, MainViewDrawn(*source), 1.0f);
      ShowAaDebug(commands, *source, MainViewDrawn(*source));
    }
    if (main_view_resolves == cmaa2_at) {
      // Its drawn part; HDR stored at 8x (the resolves' exponent bias -3).
      const gpu::Extent2D extent = MainViewDrawn(*source);
      if (!upscale) {
        ApplyAntiAliasing(commands, race_aa, *source, extent, 0.125f);
      }
      if (frame_blend.strength > 0) {
        ApplyFrameBlend(commands, *source);
      }
    }
  }
  // --ao_mirror: the rear-view mirror's view, at its resolve.
  if (source && !from_depth && xegtaos[kMirrorView].enabled &&
      ViewOf(*source) == kMirrorView) {
    XeGTAOAtResolve(commands, base, device, *source, kMirrorView);
  }
  if (record_draws) {
    frame_dump::Resolve& r = dump_frame.resolves.emplace_back();
    r.after_draws = uint32_t(dump_frame.draws.size());
    r.flags = flags;
    r.from_depth = from_depth;
    if (source) {
      r.pitch = source->surface.pitch;
      r.msaa = source->surface.msaa;
      r.edram_base = source->surface.edram_base;
      r.surface_format = source->surface.format;
    }
    if (rect) {
      r.has_rect = true;
      std::copy(rect, rect + 4, r.rect.begin());
    }
    r.destination = destination;
    if (destination) {
      r.destination_address = GpuPhysicalAddress(guest::LoadU32(base, destination + 32) &
                                                 0xFFFFF000u);  // its fetch constant's word 1
    }
    r.main_view_resolve = source && !from_depth && IsMainViewSurface(source->surface) &&
                                  source->format == gpu::Format::kR16G16B16A16Float
                              ? main_view_resolves
                              : 0;
  }
  if (source && destination && !level_or_slice &&
      ResolveInto(commands, base, *source, destination, rect, point, flags)) {
    stats.resolves++;
  } else {
    stats.resolves_skipped++;
  }
  if (!apply_clears) {
    return;
  }
  // After upscaling, the target cleared is the full-size one; the next
  // frame draws into its render-size twin, cleared with it.
  auto clear = [&](Target& target, const ClearValue& value) {
    ClearTarget(commands, target, value);
    if (target.render_res || !upscaled || !IsUpscaledSurface(target.surface)) {
      return;
    }
    const std::array<uint32_t, 7> key{uint32_t(target.depth), target.surface.edram_base,
                                      target.surface.pitch,   target.surface.msaa,
                                      uint32_t(target.format), tiling ? 1u : 0u, 1u};
    if (auto it = targets.find(key); it != targets.end() && it->second.image.image) {
      ClearTarget(commands, it->second, value);
    }
  };
  if ((flags & 0x100) && color_object) {
    if (Target* target = GetTarget(commands, base, color_object, false)) {
      ClearValue value{};
      for (uint32_t c = 0; clear_color && c < 4; c++) {
        value.color.float32[c] = clear_color[c];
      }
      clear(*target, value);
    }
  }
  if ((flags & 0x200) && depth_object) {
    if (Target* target = GetTarget(commands, base, depth_object, true)) {
      ClearValue value{};
      value.depth_stencil.depth = clear_z;
      value.depth_stencil.stencil = clear_stencil & 0xFF;
      clear(*target, value);
    }
  }
}

void Passes::BeginTiling(gpu::CommandList* commands, uint8_t* base, uint32_t payload) {
  State& s = *state_;
  uint32_t device = guest::LoadU32(base, kDevicePointer);
  // Command 32's item (16 bytes): +0 flags, +4 tile count, +8 the tiles'
  // rectangles (16 bytes each: left, top, right, bottom). BeginTiling's
  // clear color and Z are the float at 0x82000A24, stencil 0.
  uint32_t flags = guest::LoadU32(base, payload);
  uint32_t count = guest::LoadU32(base, payload + 4);
  uint32_t rects = guest::LoadU32(base, payload + 8);
  uint32_t width = 0, height = 0;
  std::string tiles;
  for (uint32_t i = 0; rects && i < count && i < 16; i++) {
    int32_t r[4];
    for (uint32_t k = 0; k < 4; k++) {
      r[k] = int32_t(guest::LoadU32(base, rects + 16 * i + 4 * k));
    }
    width = std::max(width, uint32_t(std::max(r[2], 0)));
    height = std::max(height, uint32_t(std::max(r[3], 0)));
    tiles += fmt::format(" {},{}-{},{}", r[0], r[1], r[2], r[3]);
  }
  uint32_t clear_bits = guest::LoadU32(base, 0x82000A24);
  float clear;
  std::memcpy(&clear, &clear_bits, 4);
  if (s.logged_tilings.insert(uint64_t(rects) << 32 | count).second) {
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: begin tiling: flags {:X}, {} tiles:{}; clear color and Z {}",
                    flags, count, tiles, clear);
  }
  s.EndRendering(commands);
  s.tiling = true;
  s.tiling_extent = {std::min(width, 8192u), std::min(height, 8192u)};
  s.stats.tilings++;
  // Each tile starts cleared to these.
  if (uint32_t object = guest::LoadU32(base, device + kDeviceRenderTarget0)) {
    if (Target* target = s.GetTarget(commands, base, object, false)) {
      ClearValue value{};
      value.color = {{clear, clear, clear, clear}};
      s.ClearTarget(commands, *target, value);
    }
  }
  if (uint32_t object = guest::LoadU32(base, device + kDeviceDepthStencil)) {
    if (Target* target = s.GetTarget(commands, base, object, true)) {
      ClearValue value{};
      value.depth_stencil = {clear, 0};
      s.ClearTarget(commands, *target, value);
    }
  }
}

void Passes::TiledResolve(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                          uint32_t flags, uint32_t rect_address, uint32_t destination,
                          uint32_t point_address, uint32_t clear_color_address, float clear_z,
                          uint32_t tile, uint32_t tiles) {
  State& s = *state_;
  int32_t rect[4], point[2];
  for (uint32_t k = 0; rect_address && k < 4; k++) {
    rect[k] = int32_t(guest::LoadU32(base, rect_address + 4 * k));
  }
  for (uint32_t k = 0; point_address && k < 2; k++) {
    point[k] = int32_t(guest::LoadU32(base, point_address + 4 * k));
  }
  float color[4] = {};
  for (uint32_t c = 0; clear_color_address && c < 4; c++) {
    uint32_t bits = guest::LoadU32(base, clear_color_address + 4 * c);
    std::memcpy(&color[c], &bits, 4);
  }
  if (s.logged_tiled_resolves.insert(uint64_t(destination) << 8 | tile).second) {
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: tiled resolve {} of {}: flags {:08X}, rect {},{}-{},{}, to "
                    "{:08X} at {},{}",
                    tile + 1, tiles, flags, rect_address ? rect[0] : -1, rect_address ? rect[1] : -1,
                    rect_address ? rect[2] : -1, rect_address ? rect[3] : -1, destination,
                    point_address ? point[0] : -1, point_address ? point[1] : -1);
  }
  // The garage's view (and the menus' car views: pitch 1280, 4x MSAA, 7e3)
  // is drawn whole, so AO and anti-aliasing run once before its first tile
  // is resolved, at the resolve's exponent bias.
  if (tile == 0 && !(flags & 4) && s.xegtaos[State::kMenuView].enabled) {
    uint32_t object = guest::LoadU32(base, device + kDeviceRenderTarget0 + 4 * (flags & 3));
    Target* source = object ? s.GetTarget(commands, base, object, false) : nullptr;
    if (source && s.ViewOf(*source) == State::kMenuView) {
      s.XeGTAOAtResolve(commands, base, device, *source, State::kMenuView);
    }
  }
  if (tile == 0 && !(flags & 4) && (s.cmaa2 || s.fxaa || s.upscale || s.aa_debug)) {
    uint32_t object = guest::LoadU32(base, device + kDeviceRenderTarget0 + 4 * (flags & 3));
    Target* source = object ? s.GetTarget(commands, base, object, false) : nullptr;
    if (source && source->surface.msaa == 2 &&  // the guest's 4x, whatever --msaa draws
        source->format == gpu::Format::kR16G16B16A16Float) {
      if (s.upscale && !s.upscaled) {
        // The upscaler, as on the race view; the tiles are then resolved
        // from the full-size target it wrote (GetTarget after `upscaled`).
        if (s.ViewOf(*source) == State::kMenuView) {
          s.BuildDepthMotion(commands, base, device, State::kMenuView);
        }
        s.ApplyUpscaler(commands, base, object, *source, State::kMenuView);
      } else if (!s.upscale) {
        auto [it, added] = s.tiled_aa.try_emplace(source);
        if (added) {
          it->second.name = "garage view";
        }
        const float exposure = std::ldexp(1.0f, int32_t(flags) >> 26);
        s.ApplyAntiAliasing(commands, it->second, *source, source->extent, exposure);
      }
    }
  }
  // The tone mapping, CAS and HDR scene, as on the race's view: after the
  // AO and anti-aliasing (and the upscaler, whose full-size target the tiles
  // are resolved from), on the part drawn.
  if (tile == 0 && !(flags & 4) && (s.tone_mapping || SBX_GET(cas))) {
    uint32_t object = guest::LoadU32(base, device + kDeviceRenderTarget0 + 4 * (flags & 3));
    Target* source = object ? s.GetTarget(commands, base, object, false) : nullptr;
    if (source && s.IsGarageViewSurface(source->surface) &&
        source->format == gpu::Format::kR16G16B16A16Float) {
      const gpu::Extent2D drawn = State::ScaledBy(s.tiling_extent, source->scale);
      const gpu::Extent2D extent{std::min(drawn.width, source->extent.width),
                                 std::min(drawn.height, source->extent.height)};
      State::FinalPasses& f = s.tiled_final[source];
      if (f.tried && !(f.extent == extent)) {
        s.gpu_device->WaitIdle();  // a new tiling size: made again
        s.FreeFinalPasses(f);
      }
      s.ApplyFinalPasses(commands, f, *source, extent, std::ldexp(1.0f, int32_t(flags) >> 26));
    }
  }
  // --aa_debug on the tiled view (the garage, the menus' car views), as the
  // race shows it on its final color: tiled views never reach the race's
  // spot, and their front buffer may not either.
  if (tile == 0 && !(flags & 4) && s.aa_debug) {
    uint32_t object = guest::LoadU32(base, device + kDeviceRenderTarget0 + 4 * (flags & 3));
    Target* source = object ? s.GetTarget(commands, base, object, false) : nullptr;
    if (source && source->surface.msaa == 2 &&
        source->format == gpu::Format::kR16G16B16A16Float) {
      s.ShowAaDebug(commands, *source, source->extent);
    }
  }
  // The library clears the target between tiles; the whole surface is
  // drawn at once here, so only the last tile's clears are made.
  s.Resolve(commands, base, device, flags, rect_address ? rect : nullptr, destination,
            point_address ? point : nullptr, false, color, clear_z, 0, tile + 1 >= tiles);
  s.stats.tiled_resolves++;
}

void Passes::EndTiling() {
  state_->tiling = false;
}

void Passes::FrontBufferResolve(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                                uint32_t front_buffer) {
  State& s = *state_;
  uint32_t object = guest::LoadU32(base, device + kDeviceRenderTarget0);
  Target* target = object ? s.GetTarget(commands, base, object, false) : nullptr;
  // The front buffer's size, from its fetch constant's word 2 (2D: width - 1
  // in bits 0-12, height - 1 in bits 13-25).
  uint32_t size = front_buffer ? guest::LoadU32(base, front_buffer + 28 + 8) : 0;
  s.front_extent = {(size & 0x1FFF) + 1, ((size >> 13) & 0x1FFF) + 1};
  s.front = target;
  if (target) {
    s.last_front = target;
    // --aa_debug where the race's final color didn't take it (the garage):
    // the whole finished picture, before it's shown.
    s.ShowAaDebug(commands, *target,
                  {std::min(s.front_extent.width, target->extent.width),
                   std::min(s.front_extent.height, target->extent.height)});
  }
  if (!s.logged_front) {
    s.logged_front = true;
    Surface surface = object ? ReadSurface(base, object) : Surface{};
    uint32_t format = front_buffer ? guest::LoadU32(base, front_buffer + 28 + 4) & 0x3F : 0;
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: front buffer resolve: device {:08X} (ours {:08X}), render "
                    "target 0 {:08X} (pitch {}, MSAA {}, format {}, EDRAM base {}), into {:08X}: "
                    "{}x{} format {}",
                    device, guest::LoadU32(base, kDevicePointer), object, surface.pitch, surface.msaa,
                    surface.format, surface.edram_base, front_buffer, s.front_extent.width,
                    s.front_extent.height, format);
  }
}

void Passes::State::LogGlow() {
  bool logic = Renderer_ReplayingLogicList();
  GlowCounts& counts = glow_counts[logic];
  counts.frames++;
  counts.cross_fades += glow_frame.cross_fades;
  counts.history_resolves += glow_frame.history_resolves;
  counts.reads_history += glow_frame.cross_fades && glow_frame.history_resolves &&
                          glow_frame.cross_fade_texture == glow_frame.history_address;
  if (glow_frame.cross_fades) {
    glow_constants[logic] = glow_frame.constants;
  }
  if (glow_addresses[logic].empty()) {
    for (uint32_t address : glow_frame.addresses) {
      glow_addresses[logic] += fmt::format("{:08X} ", address);
    }
  }
  // Per frame: L (logic) or r, then x if it cross-faded, h if it wrote the history.
  if (glow_pattern.size() < 120) {
    glow_pattern += logic ? 'L' : 'r';
    if (glow_frame.cross_fades) {
      glow_pattern += 'x';
    }
    if (glow_frame.history_resolves) {
      glow_pattern += 'h';
    }
    glow_pattern += ' ';
  }
  auto now = std::chrono::steady_clock::now();
  if (now - glow_last_log >= std::chrono::seconds(1)) {
    glow_last_log = now;
    SBX_LOG_INFO("renderer: glow: logic frames {} (cross-fades {}, history resolves {}, "
                 "reading the history {}), render-only frames {} ({}, {}, {}); last read "
                 "{:08X}, last history {:08X}; 256x144 resolves of a logic frame: {}, of a "
                 "render-only frame: {}; frames: {}",
                 glow_counts[1].frames, glow_counts[1].cross_fades,
                 glow_counts[1].history_resolves, glow_counts[1].reads_history,
                 glow_counts[0].frames, glow_counts[0].cross_fades,
                 glow_counts[0].history_resolves, glow_counts[0].reads_history,
                 glow_frame.cross_fade_texture, glow_frame.history_address, glow_addresses[1],
                 glow_addresses[0], glow_pattern);
    SBX_LOG_INFO("renderer: glow cross-fade constants: logic frame: {}render-only "
                 "frame: {}",
                 glow_constants[1], glow_constants[0]);
    glow_counts = {};
    glow_addresses = {};
    glow_pattern.clear();
  }
  glow_frame.cross_fades = glow_frame.history_resolves = 0;
  glow_frame.history_address = 0;
  glow_frame.addresses.clear();
}

void Passes::State::UpdateGlowHistory(gpu::CommandList* commands, uint8_t* base) {
  GlowHistory& g = glow_history;
  g.pending = false;
  // Once a frame, and only for a history the ticks resolve into.
  if (g.image || !textures.IsResolved(g.fetch)) {
    return;
  }
  Target* source = GetTarget(commands, base, g.target, false);
  if (!source) {
    return;
  }
  const Scale2 scale = BoxedOr(*source);
  TextureCache::ResolveDestination dest;
  if (!textures.GetResolveDestination(g.fetch, scale, dest)) {
    return;
  }
  if (dest.fresh) {
    // Made just now (another scale than the ticks'): filled, nothing to keep.
    g.ours = true;
    ResolveFetch(commands, base, *source, g.fetch, nullptr, nullptr, g.flags);
    g.ours = false;
    return;
  }
  const gpu::Extent2D extent{dest.host_width, dest.host_height};
  if (!g.saved.image || g.extent.width != extent.width || g.extent.height != extent.height ||
      g.format != dest.format) {
    FreeImage(g.saved);
    if (!CreateImage(g.saved, gpu::TextureType::k2D, gpu::ViewType::k2D, dest.format,
                     {extent.width, extent.height, 1}, 1,
                     gpu::kTextureSampled | gpu::kTextureCopySource | gpu::kTextureCopyDest,
                     gpu::kAspectColor)) {
      return;
    }
    g.extent = extent;
    g.format = dest.format;
  }
  EndRendering(commands);
  CopyGlowHistory(commands, dest.image, g.saved.image, extent, false);
  g.image = dest.image;
  g.scale = scale;
  g.ours = true;
  if (!ResolveFetch(commands, base, *source, g.fetch, nullptr, nullptr, g.flags)) {
    g.image = nullptr;  // unchanged: nothing to put back
  }
  g.ours = false;
}

void Passes::State::RestoreGlowHistory(gpu::CommandList* commands) {
  GlowHistory& g = glow_history;
  g.pending = false;
  gpu::Texture* image = g.image;
  g.image = nullptr;
  TextureCache::ResolveDestination dest;
  // The same image still (not remade during the frame).
  if (!image || !textures.IsResolved(g.fetch) ||
      !textures.GetResolveDestination(g.fetch, g.scale, dest) || dest.image != image) {
    return;
  }
  EndRendering(commands);
  CopyGlowHistory(commands, image, g.saved.image, g.extent, true);
}

void Passes::State::CopyGlowHistory(gpu::CommandList* commands, gpu::Texture* history,
                                    gpu::Texture* saved, gpu::Extent2D extent, bool put_back) {
  gpu::Layout history_layout = gpu::Layout::kShaderRead;
  gpu::Layout saved_layout = put_back ? gpu::Layout::kCopyDest : gpu::Layout::kUndefined;
  Transition(commands, history, gpu::kAspectColor, history_layout,
             put_back ? gpu::Layout::kCopyDest : gpu::Layout::kCopySource);
  Transition(commands, saved, gpu::kAspectColor, saved_layout,
             put_back ? gpu::Layout::kCopySource : gpu::Layout::kCopyDest);
  gpu::TextureCopy copy;
  copy.src = copy.dst = {gpu::kAspectColor, 0, 0, 1};
  copy.extent = {extent.width, extent.height, 1};
  commands->CopyTexture(put_back ? saved : history, gpu::Layout::kCopySource,
                        put_back ? history : saved, gpu::Layout::kCopyDest, {&copy, 1});
  Transition(commands, history, gpu::kAspectColor, history_layout, gpu::Layout::kShaderRead);
  Transition(commands, saved, gpu::kAspectColor, saved_layout, gpu::Layout::kCopyDest);
}

void Passes::set_log_glow(bool log) {
  state_->log_glow = log;
}

void Passes::set_skip_pixel_shader(uint64_t hash) {
  state_->skip_pixel_shader = hash;
}

void Passes::set_msaa(uint32_t samples) {
  State& s = *state_;
  // 1, 2, 4, 8 or 16, at most what the GPU takes; 0 the game's.
  if (samples != 0) {
    samples = std::min(std::bit_floor(std::clamp(samples, 1u, 16u)),
                       std::max(s.gpu_device->caps().max_samples, 1u));
  }
  if (samples == g_msaa_samples) {
    return;
  }
  g_msaa_samples = samples;
  SBX_LOG_INFO("renderer: msaa: the 3D views drawn with {}",
               samples == 0 ? std::string("the game's MSAA (2x race, 4x garage)")
               : samples == 1 ? std::string("one sample")
                              : fmt::format("{}x MSAA", samples));
  s.RemakeMultisampledTargets();
}

void Passes::set_skip_motion_blur(bool skip) {
  state_->skip_motion_blur = skip;
}

void Passes::set_hide_hud(bool hide) {
  state_->hide_hud = hide;
}

void Renderer_SetDistanceFieldFont(uint32_t base_address, float spread, float glow_strength,
                                   float glow_radius) {
  if (base_address == 0) {
    return;
  }
  const uint64_t page = GpuPhysicalAddress(base_address & 0xFFFFF000u) >> 12;
  auto sixteenths = [](float pixels) {
    return uint64_t(std::clamp(pixels, 0.0f, 255.0f) * 16.0f + 0.5f) & 0xFFF;
  };
  const uint64_t strength =
      glow_radius > 0.0f ? uint64_t(std::clamp(glow_strength, 0.0f, 1.0f) * 255.0f + 0.5f) : 0;
  const uint64_t value = page << 47 | sixteenths(spread) << 32 | strength << 16 |
                         (strength ? sixteenths(glow_radius) : 0);
  // The sheet's entry if it has one, else an empty one, else the oldest.
  int slot = -1;
  for (int i = 0; i < kDistanceFieldFonts && slot < 0; i++) {
    const uint64_t current = g_distance_field_fonts[i].load(std::memory_order_acquire);
    if (current != 0 && (current >> 47) == page) {
      slot = i;
    }
  }
  for (int i = 0; i < kDistanceFieldFonts && slot < 0; i++) {
    if (g_distance_field_fonts[i].load(std::memory_order_acquire) == 0) {
      slot = i;
    }
  }
  if (slot < 0) {
    slot = int(g_distance_field_font_next.fetch_add(1) % kDistanceFieldFonts);
  }
  g_distance_field_fonts[slot].store(value, std::memory_order_release);
}

void Passes::set_frame_blend(float strength, float inner, float outer, float shutter) {
  State::FrameBlend& b = state_->frame_blend;
  b.strength = std::clamp(strength, 0.0f, 1.0f);
  b.inner = inner;
  b.outer = outer;
  b.shutter = std::clamp(shutter, 1e-4f, 1.0f);
}

void Passes::set_anti_aliasing(bool cmaa2, bool fxaa, int32_t upscaler, float render_ratio,
                               bool debug, float cmaa2_threshold) {
  State& s = *state_;
  const bool upscale = upscaler >= 0 && upscaler <= 2;
  if (upscale != s.upscale && s.gpu_device) {
    // The views' targets change shape (render-size and one-sample full-size
    // ones, or back): made again at their next draws.
    s.gpu_device->WaitIdle();
    s.DropTargets([&](const Target& t) {
      return t.render_res || t.upscale_full || State::IsMainViewSurface(t.surface) ||
             t.surface.msaa == 2;
    });
    for (State::ViewKind view : {State::kRaceView, State::kMenuView}) {
      s.ReleaseDepthMotion(view);
      s.ReleaseXeGtao(view);
    }
  }
  if (upscale && s.gpu_device) {
    s.SetUpscalerKind(UpscalerKind(upscaler));
  } else if (upscale) {
    s.upscaler_kind = UpscalerKind(upscaler);
  }
  s.upscale = upscale;
  const float ratio = upscale ? std::clamp(render_ratio, 0.25f, 2.0f) : 1.0f;
  // The upscalers' nearest preset (their ratios: 67%, 58%, 50%, 33%); native
  // at 100% and above.
  s.upscale_quality = ratio >= 0.999f ? 0
                      : ratio >= 0.62f ? 1
                      : ratio >= 0.54f ? 2
                      : ratio >= 0.42f ? 3
                                       : 4;
  if (s.gpu_device) {
    s.SetUpscaleRatio(ratio);
  } else {
    s.upscale_ratio = ratio;
  }
  state_->aa_debug = debug;
  state_->cmaa2_threshold = cmaa2_threshold;
  state_->cmaa2 = cmaa2;
  state_->fxaa = fxaa;
}

void Passes::set_xegtao(bool enabled, int32_t quality, int32_t denoise, float radius,
                        float strength, int32_t debug, float temporal, bool mirror) {
  for (uint32_t view = 0; view < State::kViewKinds; view++) {
    State::XeGtao& x = state_->xegtaos[view];
    x.temporal = std::clamp(temporal, 0.01f, 1.0f);
    x.enabled = enabled && (view != State::kMirrorView || mirror);
    x.quality = std::clamp(quality, 0, 3);
    x.denoise = std::clamp(denoise, 0, 3);
    x.radius = radius > 0 ? radius : 0.75f;
    x.strength = std::clamp(strength, 0.0f, 1.0f);
    x.debug = enabled ? std::clamp(debug, 0, 5) : 0;
  }
}

void Passes::set_record_draws(bool record) {
  state_->record_draws = record;
}

void Passes::set_shader_id_view(int mode) {
  state_->id_view = std::clamp(mode, 0, 3);
}

std::vector<Passes::ShaderIdEntry> Passes::shader_id_legend() const {
  return state_->id_view > 0 ? state_->id_legend : std::vector<ShaderIdEntry>{};
}

void Passes::ShaderIdColor(uint32_t id, float rgb[3]) {
  // Must match IdColor in shaders/shader_id_view.frag.
  uint32_t h = id;
  h ^= h >> 16;
  h *= 0x7FEB352Du;
  h ^= h >> 15;
  h *= 0x846CA68Bu;
  h ^= h >> 16;
  for (int i = 0; i < 3; i++) {
    rgb[i] = 0.2f + 0.8f * float((h >> (8 * i)) & 0xFFu) / 255.0f;
  }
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

void Passes::set_log_constant_changes(bool log) {
  state_->log_constant_changes = log;
}

void Passes::set_log_register_reads(bool log) {
  state_->log_register_reads = log;
}

void Passes::set_cache_index_ranges(bool cache) {
  state_->cache_index_ranges = cache;
}

void Passes::set_log_index_ranges(bool log) {
  state_->log_index_ranges = log;
}

std::string Passes::TakeIndexRanges() {
  State::IndexRangeCounts& c = state_->index_range_counts;
  double frames = double(std::max<uint64_t>(c.frames, 1));
  double scans = double(std::max<uint64_t>(c.scans, 1));
  double asked = double(std::max<uint64_t>(c.newest_asked, 1));
  std::string text = fmt::format(
      "index ranges: {:.1f} scans a frame ({:.0f} indices), {:.1f} distinct; of the scans, "
      "first seen {:.1f}%, seen earlier this frame {:.1f}%, written by memcpy since last "
      "scanned {:.1f}%, unchanged {:.1f}% ({:.0f} indices a frame), unchanged with another "
      "result {}; memcpy writes taken {:.1f} a frame; mirror: {:.1f} calls a frame, {:.1f}% "
      "already copied this frame, {:.1f} asked whether written, {:.1f}% of those with no "
      "write taken since the copy; {} ranges known",
      c.scans / frames, c.indices / frames, c.distinct / frames, 100.0 * c.first / scans,
      100.0 * c.same_frame / scans, 100.0 * c.written / scans, 100.0 * c.unchanged / scans,
      c.unchanged_indices / frames, c.mismatched, c.writes / frames, c.mirror_calls / frames,
      100.0 * c.mirror_repeats / double(std::max<uint64_t>(c.mirror_calls, 1)),
      c.newest_asked / frames, 100.0 * c.nothing_taken / asked,
      state_->index_ranges_seen.size());
  if (c.mismatched) {
    const uint32_t* m = c.mismatch_sample;
    text += fmt::format(" (e.g. {:08X} x{}: {}-{} kept, {}-{} scanned)", m[0], m[1], m[2], m[3],
                        m[4], m[5]);
  }
  uint64_t frame_sequence = c.frame_sequence;
  c = {};
  c.frame_sequence = frame_sequence;
  return text;
}

void Passes::set_reuse_texture_sets(bool reuse) {
  state_->reuse_texture_sets = reuse;
}

void Passes::set_log_texture_bindings(bool log) {
  state_->log_texture_bindings = log;
}

std::string Passes::TakeTextureBindings() {
  State& s = *state_;
  State::TextureBindingCounts& c = s.binding_counts;
  TextureCache::GenerationEvents e = s.textures.TakeGenerationEvents();
  double frames = double(std::max<uint64_t>(c.frames, 1));
  auto share = [](uint64_t n, uint64_t of) { return 100.0 * double(n) / double(std::max<uint64_t>(of, 1)); };
  uint64_t generations = s.textures.generation() - c.generation;
  std::string text = fmt::format(
      "texture bindings: {:.1f} draws a frame ({:.1f} with textures or samplers), repeating the "
      "last draw's shaders and the fetch constants they read {:.1f}% ({:.1f}% ignoring "
      "generations; vertex stage {:.1f}%, pixel {:.1f}%); {:.1f} views a frame, the same as the "
      "fetch constant's last {:.1f}% ({:.1f}% ignoring generations), seen this generation "
      "{:.1f}%; {:.1f} samplers a frame, the same as the fetch constant's last {:.1f}%, seen "
      "before {:.1f}%; {:.1f} sets a frame, found this frame {:.1f}%; in {} frames, {} "
      "generations (frames with textures marked written {}, resolves changing an address's "
      "image {}), {} textures made",
      c.draws / frames, c.draws_textured / frames, share(c.draws_same, c.draws),
      share(c.draws_same_words, c.draws), share(c.vertex_same, c.draws),
      share(c.pixel_same, c.draws), c.views / frames, share(c.view_same_slot, c.views),
      share(c.view_same_slot_words, c.views), share(c.view_seen, c.views), c.samplers / frames,
      share(c.sampler_same_slot, c.samplers), share(c.sampler_seen, c.samplers), c.sets / frames,
      share(c.sets_found, c.sets), c.frames, generations, e.marked_frames,
      e.resolve_changes, e.created);
  c = {};
  c.generation = s.textures.generation();
  return text;
}

void Passes::set_cache_shader_lookups(bool cache) {
  state_->cache_shader_lookups = cache;
}

void Passes::set_log_shader_lookups(bool log) {
  state_->log_shader_lookups = log;
}

std::string Passes::TakeShaderLookups() {
  State& s = *state_;
  State::ShaderLookupCounts& c = s.lookup_counts;
  double frames = double(std::max<uint64_t>(c.frames, 1));
  auto share = [](uint64_t n, uint64_t of) { return 100.0 * double(n) / double(std::max<uint64_t>(of, 1)); };
  std::string text = fmt::format(
      "shader lookups: {:.1f} draws a frame ({:.1f} with the patched copy); the same keys as "
      "the last draw: vertex {:.1f}%, pixel {:.1f}%, whole lookup {:.1f}%; seen before: vertex "
      "{:.1f}%, pixel {:.1f}%, whole lookup {:.1f}%; stale (seen, microcode changed): vertex {} "
      "({} with a patch between), pixel {} ({} with a patch between); {} vertex shader patches; "
      "keys this session: vertex {}, pixel {}, whole lookups {}",
      c.draws / frames, c.copies / frames, share(c.same[0], c.draws), share(c.same[1], c.draws),
      share(c.lookup_same, c.draws), share(c.seen[0], c.draws), share(c.seen[1], c.draws),
      share(c.lookup_seen, c.draws), c.stale[0], c.stale_patched[0], c.stale[1],
      c.stale_patched[1], g_vertex_shader_patches - c.patches, s.shaders_seen[0].size(),
      s.shaders_seen[1].size(), s.lookups_seen.size());
  static const char* const kStage[2] = {"vertex", "pixel"};
  for (int stage = 0; stage < 2; stage++) {
    const State::ShaderKey& k = c.stale_sample[stage];
    if (k.object) {
      text += fmt::format(
          "; stale {} sample without a patch: object {:08X} microcode {:08X} size {} patched for "
          "{} declaration {} copy {}, hash {:016X} then {:016X}",
          kStage[stage], k.object, k.microcode, k.size, k.patched_for, k.declaration_id, k.copy,
          c.stale_hashes[stage][0], c.stale_hashes[stage][1]);
    }
  }
  c = {};
  c.patches = g_vertex_shader_patches;
  return text;
}

void Passes::set_copy_all(bool copy_all) {
  state_->copy_all = copy_all;
}

void Passes::set_mirror_to_both(bool to_both) {
  state_->mirror_to_both = to_both;
}

void Passes::set_mirror_by_tick(bool by_tick) {
  State& s = *state_;
  if (by_tick && s.mirrors.size() != 2) {
    SBX_LOG_WARN("renderer: mirror by tick needs two mirrors, not {}: off",
                 s.mirrors.size());
    return;
  }
  s.mirror_by_tick = by_tick;
  if (by_tick) {
    Buffers_CollectMirrorWrites();
  }
}

std::string Passes::TakeMirrorByTick() {
  State& s = *state_;
  if (!s.mirror_by_tick) {
    return {};
  }
  State::MirrorByTickStats& b = s.by_tick;
  std::string text = fmt::format(
      "{} frames, {} swaps; {} writes applied ({:.1f} MB); drawn ranges missing a write: {} in "
      "logic passes' lists ({:.2f} MB), {} in render-only passes' ({:.2f} MB)",
      b.frames, b.swaps, b.writes, b.bytes / 1048576.0, b.stale[0], b.stale_bytes[0] / 1048576.0,
      b.stale[1], b.stale_bytes[1] / 1048576.0);
  b.frames = b.swaps = b.writes = b.bytes = 0;
  b.stale[0] = b.stale[1] = b.stale_bytes[0] = b.stale_bytes[1] = 0;
  return text;
}

void Passes::set_verify_mirror(bool verify) {
  state_->verify_mirror = verify;
}

void Passes::set_check_mirror_frames(bool check) {
  state_->check_mirror_frames = check;
}

std::string Passes::TakeMirrorChanges() {
  State& s = *state_;
  std::vector<std::pair<uint64_t, State::RangeHistory>> changed;
  uint64_t bytes = 0;
  for (auto& [key, history] : s.range_history) {
    if (history.changes) {
      changed.emplace_back(key, history);
      bytes += key & 0xFFFFFFFF;
      history.changes = 0;
    }
  }
  std::sort(changed.begin(), changed.end(),
            [](const auto& a, const auto& b) { return a.second.changes > b.second.changes; });
  double frames = double(std::max<uint64_t>(s.mirror_frames, 1));
  std::string text = fmt::format(
      "per frame {:.2f} MB copied with changed contents, {:.2f} MB of ranges new, vertex "
      "buffers {:.2f} MB copied but {:.2f} MB within the draws' vertices; {} of {} ranges "
      "changed ({:.1f} MB)",
      s.mirror_changed_bytes / 1048576.0 / frames, s.mirror_new_bytes / 1048576.0 / frames,
      s.mirror_vertex_bytes / 1048576.0 / frames, s.used_vertex_bytes / 1048576.0 / frames,
      changed.size(), s.range_history.size(), bytes / 1048576.0);
  s.mirror_frames = s.mirror_changed_bytes = s.mirror_new_bytes = s.mirror_vertex_bytes =
      s.used_vertex_bytes = 0;
  for (size_t i = 0; i < changed.size() && i < 12; i++) {
    text += fmt::format("; {} {:08X} {} bytes x{}", changed[i].second.index ? "index" : "vertex",
                        uint32_t(changed[i].first >> 32), uint32_t(changed[i].first),
                        changed[i].second.changes);
  }
  return text;
}

namespace {

// The float constant registers a shader reads, in packed order.
std::vector<uint32_t> FloatRegisters(const TranslatedShader* shader) {
  std::vector<uint32_t> registers;
  for (uint32_t i = 0; shader && i < 256; i++) {
    if (shader->float_constants[i >> 6] & (uint64_t(1) << (i & 63))) {
      registers.push_back(i);
    }
  }
  return registers;
}

// "name: word 3 a -> b, ..." for the words that differ (at most 4 shown).
std::string DescribeChange(const char* name, const std::vector<uint32_t>& before,
                           const std::vector<uint32_t>& after,
                           const std::vector<uint32_t>* float_registers) {
  std::string text;
  uint32_t shown = 0, changed = 0;
  for (size_t i = 0; i < before.size() && i < after.size(); i++) {
    if (before[i] == after[i]) {
      continue;
    }
    if (float_registers) {
      // The camera moves in its last digits even standing still: ignore
      // changes under 0.1%.
      float a, b;
      std::memcpy(&a, &before[i], 4);
      std::memcpy(&b, &after[i], 4);
      if (std::abs(a - b) <= 1e-3f * std::max(1.0f, std::abs(a))) {
        continue;
      }
    }
    changed++;
    if (shown++ < 4) {
      float a, b;
      std::memcpy(&a, &before[i], 4);
      std::memcpy(&b, &after[i], 4);
      if (float_registers) {
        text += fmt::format(" c{}.{} {:.4g}->{:.4g}", (*float_registers)[i / 4], "xyzw"[i % 4], a,
                            b);
      } else {
        text += fmt::format(" word {} {:08X}->{:08X}", i, before[i], after[i]);
      }
    }
  }
  return changed ? fmt::format("; {} ({} words):{}", name, changed, text) : std::string();
}

}  // namespace

void Passes::State::WatchDraw(const TranslatedShader* vertex, const TranslatedShader* pixel,
                              uint32_t index_address, uint32_t primitive_count,
                              const PipelineKey& key, const uint32_t* system,
                              const uint32_t* vertex_floats, const uint32_t* pixel_floats,
                              const uint32_t* bool_loop, const uint32_t* fetch) {
  uint64_t ps = pixel ? pixel->hash : 0;
  uint32_t occurrence =
      watched_this_frame[{vertex->hash, ps, index_address, primitive_count}]++;
  WatchedDraw now;
  now.frame = frames;
  now.system.assign(system, system + sizeof(Translator::SystemConstants) / 4);
  std::vector<uint32_t> vertex_registers = FloatRegisters(vertex);
  std::vector<uint32_t> pixel_registers = FloatRegisters(pixel);
  now.vertex_floats.assign(vertex_floats, vertex_floats + 4 * vertex_registers.size());
  now.pixel_floats.assign(pixel_floats, pixel_floats + 4 * pixel_registers.size());
  now.bool_loop.assign(bool_loop, bool_loop + kBoolLoopConstantsRange / 4);
  // Only the fetch constants the shaders read (the space is shared: texture
  // slot n is vertex buffers 3n-3n+2); unused ones are zeroed.
  now.fetch.assign(kFetchConstantsRange / 4, 0);
  for (const TranslatedShader* shader : {vertex, pixel}) {
    for (size_t i = 0; shader && i < shader->textures.size(); i++) {
      uint32_t slot = shader->textures[i].fetch_constant;
      std::copy(fetch + 6 * slot, fetch + 6 * slot + 6, now.fetch.begin() + 6 * slot);
    }
  }
  for (uint32_t k = 0; k < 96; k++) {
    if (vertex->vertex_fetch_constants[k >> 5] & (1u << (k & 31))) {
      std::copy(fetch + 2 * k, fetch + 2 * k + 2, now.fetch.begin() + 2 * k);
    }
  }
  now.key.assign(reinterpret_cast<const char*>(&key), sizeof(key));
  watched_draws++;
  WatchedDraw& last = watched[{vertex->hash, ps, index_address, primitive_count, occurrence}];
  if (last.frame + 1 == frames) {
    std::string change =
        DescribeChange("system", last.system, now.system, nullptr) +
        DescribeChange("vertex floats", last.vertex_floats, now.vertex_floats,
                       &vertex_registers) +
        DescribeChange("pixel floats", last.pixel_floats, now.pixel_floats, &pixel_registers) +
        DescribeChange("bool/loop", last.bool_loop, now.bool_loop, nullptr) +
        DescribeChange("fetch (used)", last.fetch, now.fetch, nullptr) +
        (last.key != now.key ? std::string("; pipeline") : std::string());
    if (!change.empty()) {
      watched_changes++;
      if (watch_lines.size() < (watch_pixel_shader ? 200u : 40u)) {
        watch_lines.push_back(fmt::format("vs {:016X} ps {:016X} indices {:08X} x{} #{}{}",
                                          vertex->hash, ps, index_address, primitive_count,
                                          occurrence, change));
      }
    }
  }
  last = std::move(now);
}

void Passes::set_verify_textures(bool every_frame) {
  state_->textures.set_verify_every_frame(every_frame);
}

void Passes::set_base_level_only(bool base_only) {
  state_->textures.set_base_level_only(base_only);
}

std::string Passes::TakeInterfaces() {
  State& s = *state_;
  std::string text;
  for (const auto& [hash, interpolators] : s.param_gen_by_shader) {
    text += fmt::format(" ps {:016X} param gen in {:04X};", hash, interpolators);
  }
  for (const auto& [hash, masks] : s.interpolators_by_shader) {
    text += fmt::format(" ps {:016X} interpolators {:08X};", hash, masks);
  }
  s.param_gen_by_shader.clear();
  s.interpolators_by_shader.clear();
  return text;
}

void Passes::set_no_index_clamp(bool off) {
  state_->no_index_clamp = off;
}

void Passes::set_hide_cubes(bool hide) {
  state_->hide_cubes = hide;
}

void Passes::set_watch_draws(bool watch, uint64_t pixel_shader) {
  state_->watch_draws = watch;
  state_->watch_pixel_shader = pixel_shader;
}

std::vector<std::string> Passes::TakeWatchLines(uint64_t& changes, uint64_t& draws) {
  State& s = *state_;
  changes = s.watched_changes;
  draws = s.watched_draws;
  s.watched_changes = s.watched_draws = 0;
  return std::exchange(s.watch_lines, {});
}

void Passes::set_check_late_writes(bool check) {
  state_->check_late_writes = check;
}

std::string Passes::TakeLateWrites() {
  State& s = *state_;
  std::string text = fmt::format("{} of {} copied ranges changed by the end of the frame",
                                 s.late_written, s.late_checked);
  if (!s.late_sample.empty()) {
    text += ", e.g. " + s.late_sample + "; by vertex shader:";
    for (const auto& [shader, count] : s.late_by_shader) {
      text += fmt::format(" {:016X} x{}", shader, count);
    }
  }
  s.late_written = s.late_checked = 0;
  s.late_by_shader.clear();
  s.late_sample.clear();
  return text;
}

void Passes::set_check_clobbers(bool check) {
  state_->check_clobbers = check;
}

std::vector<std::string> Passes::TakeDeclarationLines() {
  return std::exchange(state_->declaration_lines, {});
}

std::string Passes::TakeClobbers() {
  State& s = *state_;
  std::string text =
      fmt::format("{} of {} copies changed bytes an earlier copy this frame put in the mirror "
                  "({} bytes)",
                  s.clobbers, s.clobber_copies, s.clobbered_bytes);
  if (!s.clobber_sample.empty()) {
    text += ", e.g. " + s.clobber_sample + "; by shaders (earlier vs/ps, then vs/ps):";
    std::vector<std::pair<uint64_t, std::array<uint64_t, 4>>> pairs;
    for (const auto& [shaders, count] : s.clobbers_by_shaders) {
      pairs.push_back({count, shaders});
    }
    std::sort(pairs.rbegin(), pairs.rend());
    for (size_t i = 0; i < std::min<size_t>(pairs.size(), 12); i++) {
      const auto& [count, k] = pairs[i];
      text += fmt::format(" {:08X}/{:08X} by {:08X}/{:08X} x{};", k[0] >> 32, k[1] >> 32,
                          k[2] >> 32, k[3] >> 32, count);
    }
  }
  s.clobbers = s.clobbered_bytes = s.clobber_copies = 0;
  s.clobbers_by_shaders.clear();
  s.clobber_sample.clear();
  return text;
}

void Passes::set_check_mirror(bool check) {
  state_->check_mirror = check;
}

void Passes::set_debug_hide(TextureCache::Hide hide, uint32_t value) {
  state_->textures.set_debug_hide(hide, value);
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
  State& s = *state_;
  s.EndRendering(commands);
  if (Buffers_LogPhysicalWrites()) {
    Buffers_OnFrameEnd();
  }
  s.RestoreGlowHistory(commands);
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
          s.late_sample = fmt::format("{} {:08X} ({} bytes) of vs {:016X}",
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
      list += fmt::format("{}{}: {:08X} format {} {}x{} flags {:X}", i ? "; " : "", i, r.address,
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
    // --shader_id_view: each 3D surface in its shader's color.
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

namespace {

uint32_t BytesPerPixel(gpu::Format format) {
  switch (format) {
    case gpu::Format::kR16G16B16A16Unorm:
    case gpu::Format::kR16G16B16A16Float:
    case gpu::Format::kR32G32Float:
    case gpu::Format::kR32G32Uint:
      return 8;
    case gpu::Format::kR32G32B32A32Float:
      return 16;
    case gpu::Format::kR8Unorm:
      return 1;
    case gpu::Format::kR8G8Unorm:
    case gpu::Format::kR16Unorm:
    case gpu::Format::kR16Float:
      return 2;
    default:
      return 4;
  }
}

float HalfToFloat(uint16_t h) {
  uint32_t sign = uint32_t(h >> 15) << 31, exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
  float value;
  if (exponent == 0) {
    value = std::ldexp(float(mantissa), -24);
  } else if (exponent == 31) {
    value = mantissa ? NAN : INFINITY;
  } else {
    value = std::ldexp(float(mantissa | 0x400), int(exponent) - 25);
  }
  return sign ? -value : value;
}

// A pixel as RGB floats (missing components 0).
void ToRgb(gpu::Format format, const uint8_t* p, float out[3]) {
  out[0] = out[1] = out[2] = 0.0f;
  uint16_t h[4];
  uint32_t w;
  float f;
  switch (format) {
    case gpu::Format::kR8G8B8A8Unorm:
      for (int c = 0; c < 3; c++) out[c] = p[c] / 255.0f;
      break;
    case gpu::Format::kA2B10G10R10Unorm:
      std::memcpy(&w, p, 4);
      for (int c = 0; c < 3; c++) out[c] = float((w >> (10 * c)) & 0x3FF) / 1023.0f;
      break;
    case gpu::Format::kR16G16B16A16Unorm:
      std::memcpy(h, p, 8);
      for (int c = 0; c < 3; c++) out[c] = h[c] / 65535.0f;
      break;
    case gpu::Format::kR16G16Unorm:
      std::memcpy(h, p, 4);
      for (int c = 0; c < 2; c++) out[c] = h[c] / 65535.0f;
      break;
    case gpu::Format::kR16G16B16A16Float:
      std::memcpy(h, p, 8);
      for (int c = 0; c < 3; c++) out[c] = HalfToFloat(h[c]);
      break;
    case gpu::Format::kR16G16Float:
      std::memcpy(h, p, 4);
      for (int c = 0; c < 2; c++) out[c] = HalfToFloat(h[c]);
      break;
    case gpu::Format::kR32Uint:
      std::memcpy(&w, p, 4);
      out[0] = out[1] = out[2] = w == UINT32_MAX ? -1.0f : float(w);
      break;
    case gpu::Format::kR32Float:
      std::memcpy(&f, p, 4);
      out[0] = out[1] = out[2] = f;
      break;
    case gpu::Format::kR32G32Float:
      std::memcpy(out, p, 8);
      break;
    case gpu::Format::kR32G32Uint:  // object IDs: the number (-1 none), the depth
      std::memcpy(&w, p, 4);
      out[0] = w == UINT32_MAX ? -1.0f : float(w);
      std::memcpy(&out[1], p + 4, 4);
      break;
    default:
      break;
  }
}

}  // namespace

void Passes::State::RecordDump(gpu::CommandList* commands, gpu::Extent2D shown_extent,
                               const std::string& prefix, bool with_resolves) {
  dumped.clear();
  uint64_t size = 0;
  auto add = [&](std::string name, gpu::Format format, gpu::Extent2D extent) {
    dumped.push_back({std::move(name), format, extent, size});
    size += (uint64_t(extent.width) * extent.height * BytesPerPixel(format) + 15) & ~15ull;
  };
  add(prefix, kShownFormat, shown_extent);
  std::vector<gpu::Texture*> images = {shown.image};
  for (size_t i = 0; with_resolves && i < frame_resolves.size(); i++) {
    const Resolved& r = frame_resolves[i];
    add(fmt::format("resolve_{:02}_{:08X}_format{}", i, r.address, r.format), r.host_format,
        r.extent);
    images.push_back(r.image);
  }
  // Each view's depth and motion built this frame (the merged velocity;
  // depth and view distance; the object IDs and their depth if drawn), all
  // in SHADER_READ_ONLY_OPTIMAL.
  for (uint32_t view = 0; view < kViewKinds; view++) {
    const DepthMotion& g = depth_motions[view];
    if (g.ready && g.built_frame == frame_serial) {
      const char* name = view == kRaceView ? "race" : view == kMenuView ? "menu" : "mirror";
      add(fmt::format("velocity_{}", name), gpu::Format::kR16G16Float, g.extent);
      images.push_back(g.velocity.image);
      add(fmt::format("depth_{}", name), gpu::Format::kR32G32Float, g.extent);
      images.push_back(g.depth.image);
      if (g.ids_ready && g.ids_frame == frame_serial) {
        add(fmt::format("object_ids_{}", name), gpu::Format::kR32G32Uint, g.extent);
        images.push_back(g.ids.image);
      }
    }
  }
  const size_t read_end = images.size();
  if (id_drawn) {
    add("draw_ids", gpu::Format::kR32Uint, id_extent);
    images.push_back(id_image.image);
  }
  dump_buffer =
      gpu_device->CreateBuffer({size, gpu::kBufferCopyDest, gpu::Memory::kReadback, "dump"});
  if (!dump_buffer) {
    dumped.clear();
    return;
  }
  for (size_t i = 0; i < dumped.size(); i++) {
    gpu::Texture* image = images[i];
    gpu::Layout layout = gpu::Layout::kShaderRead;
    bool resolve = i && i < read_end;  // in kShaderRead
    if (resolve) {
      Transition(commands, image, gpu::kAspectColor, layout, gpu::Layout::kCopySource);
    }
    gpu::BufferTextureCopy copy;
    copy.buffer_offset = dumped[i].offset;
    copy.subresource = {gpu::kAspectColor, 0, 0, 1};
    copy.extent = {dumped[i].extent.width, dumped[i].extent.height, 1};
    commands->CopyTextureToBuffer(image, gpu::Layout::kCopySource, dump_buffer, {&copy, 1});
    if (resolve) {
      Transition(commands, image, gpu::kAspectColor, layout, gpu::Layout::kShaderRead);
    }
  }
}

// Each of the frame's resolve destinations as guest memory holds it at the
// end of the frame (the last resolve to each address).
void Passes::State::DumpGuestResolves() {
  std::unordered_set<uint32_t> done;
  for (size_t i = frame_resolves.size(); i-- > 0;) {
    const Resolved& r = frame_resolves[i];
    if (!done.insert(r.address).second) {
      continue;
    }
    Dumped d;
    uint32_t width, height;
    if (!TextureCache::DecodeGuest(last_base, r.fetch, d.cpu, d.format, width, height)) {
      continue;
    }
    d.name = fmt::format("guest_resolve_{:02}_{:08X}_format{}", i, r.address, r.format);
    d.extent = {width, height};
    d.offset = 0;
    dumped.push_back(std::move(d));
  }
}

void Passes::WriteDump(const std::string& directory) {
  State& s = *state_;
  uint8_t* data = nullptr;
  if (!s.dumped.empty() && s.dump_buffer) {
    data = s.dump_buffer->mapped();
  }
  for (const State::Dumped& d : s.dumped) {
    std::string path = directory + "/" + d.name + ".pfm";
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
      SBX_LOG_ERROR("renderer: couldn't write {}", path);
      continue;
    }
    // PFM: rows bottom to top, little-endian floats.
    std::fprintf(file, "PF\n%u %u\n-1.0\n", d.extent.width, d.extent.height);
    uint32_t bpp = BytesPerPixel(d.format);
    std::vector<float> row(size_t(d.extent.width) * 3);
    const uint8_t* source = d.cpu.empty() ? data + d.offset : d.cpu.data();
    for (uint32_t y = d.extent.height; y-- > 0;) {
      for (uint32_t x = 0; x < d.extent.width; x++) {
        ToRgb(d.format, source + (size_t(y) * d.extent.width + x) * bpp, &row[3 * x]);
      }
      std::fwrite(row.data(), sizeof(float), row.size(), file);
    }
    std::fclose(file);
  }
  SBX_LOG_INFO("renderer: dumped {} images into {}", s.dumped.size(), directory);
  if (!s.dump_frame.draws.empty() || !s.dump_frame.resolves.empty()) {
    // frame.json and the textures the frame read from guest memory.
    const uint8_t* guest = s.last_base;
    const TextureCache& textures = s.textures;
    frame_dump::Write(directory, s.dump_frame,
                      [&](const std::array<uint32_t, 6>& fetch, frame_dump::Image& out) {
                        if (textures.IsResolved(fetch.data())) {
                          out.resolved = true;
                          return false;
                        }
                        TextureCache::GuestImage image;
                        if (!guest || !TextureCache::ReadGuest(guest, fetch.data(), image)) {
                          return false;
                        }
                        out.dxgi_format = gpu::DdsDxgiFormat(image.format);
                        out.width = image.width;
                        out.height = image.height;
                        out.layers = image.layers;
                        out.levels = image.levels;
                        out.first_level = image.first_level;
                        out.cube = image.cube;
                        out.subresources = std::move(image.subresources);
                        return out.dxgi_format != 0;
                      });
    s.dump_frame = {};
  }
  gpu::DestroyAndClear(s.gpu_device, s.dump_buffer);
  s.dumped.clear();
}

gpu::Texture* Passes::shown() const {
  const State& s = *state_;
  if (s.display_angle.frame == s.frame_serial) {
    return s.display_angle.out.image;
  }
  const State::Hdr& h = s.hdr;
  return h.on && h.out_ready ? h.out.image : s.shown.image;
}

bool Passes::State::CreateDisplayAngle(gpu::Extent2D window, gpu::Format format, Image& source) {
  DisplayAngle& a = display_angle;
  if (a.out.image) {
    gpu_device->WaitIdle();
    FreeImage(a.out);
  }
  a.out_layout = gpu::Layout::kUndefined;
  a.extent = window;
  a.format = format;
  if (!CreateImage(a.out, gpu::TextureType::k2D, gpu::ViewType::k2D, format,
                   {window.width, window.height, 1}, 1,
                   gpu::kTextureColorTarget | gpu::kTextureCopySource, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1)) {
    return false;
  }
  if (!a.pipeline) {
    gpu::SamplerDesc linear;
    linear.mag = linear.min = gpu::Filter::kLinear;
    linear.address_u = linear.address_v = linear.address_w = gpu::AddressMode::kClampToEdge;
    a.linear = gpu_device->CreateSampler(linear);
    a.set_layout =
        MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel}});
    if (!a.linear || !a.set_layout) {
      return false;
    }
    a.layout = MakePipelineLayout({a.set_layout}, {gpu::kStagePixel, 0, 48});
    a.pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 1}});
    gpu::Shader* pixel =
        MakeShader(gpu::kStagePixel, k_display_angle_frag, sizeof(k_display_angle_frag));
    if (!a.layout || !a.pool || !pixel) {
      return false;
    }
    a.pipeline = MakeFullscreenPipeline(pixel, a.layout, format, gpu::SampleCount::k1);
    if (!a.pipeline) {
      return false;
    }
  }
  gpu_device->ResetPool(a.pool);
  a.set = gpu_device->AllocateSet(a.pool, a.set_layout);
  if (!a.set) {
    return false;
  }
  Write({CombinedWrite(a.set, 0, source.view, a.linear)});
  return true;
}

gpu::Extent2D Passes::ApplyDisplayAngle(gpu::CommandList* commands, gpu::Extent2D extent,
                                        gpu::Extent2D window) {
  State& s = *state_;
  // The eye's distance comes from this frame's projection (P11); the
  // frame's shape was made with the one seen before the renderer started.
  const ListCamera& camera = s.FrameCamera();
  const float p11 = camera.valid ? std::abs(camera.projection[5]) : 0.0f;
  NoteViewProjectionScale(p11);
  const AngledLayout layout = CurrentAngledLayout(window, p11);
  if (!layout.On() || !extent.width || !extent.height) {
    return extent;
  }
  State::DisplayAngle& a = s.display_angle;
  const bool hdr_out = s.hdr.on && s.hdr.out_ready;
  Image& source = hdr_out ? s.hdr.out : s.shown;
  gpu::Layout& source_layout = hdr_out ? s.hdr.out_layout : s.shown_layout;
  const gpu::Format format = hdr_out ? gpu::Format::kR16G16B16A16Float : kShownFormat;
  if (!a.tried || !(a.extent == window) || a.format != format) {
    if (a.tried && a.format != format) {
      gpu::DestroyAndClear(s.gpu_device, a.pipeline);  // made for the other format
    }
    a.tried = true;
    a.ready = s.CreateDisplayAngle(window, format, source);
    if (!a.ready) {
      SBX_LOG_ERROR("renderer: display angle: couldn't make its resources; shown flat");
    }
  }
  if (!a.ready) {
    return extent;
  }
  s.EndRendering(commands);
  Transition(commands, source.image, gpu::kAspectColor, source_layout, gpu::Layout::kShaderRead);
  Transition(commands, a.out.image, gpu::kAspectColor, a.out_layout, gpu::Layout::kColorTarget);
  gpu::RenderingDesc info;
  info.area = {{0, 0}, window};
  info.color_count = 1;
  info.colors[0].view = a.out.view;
  info.colors[0].load = gpu::LoadOp::kClear;  // black behind the bezels
  commands->BeginRendering(info);
  commands->BindPipeline(a.pipeline);
  commands->BindSets(gpu::BindPoint::kGraphics, a.layout, 0, {&a.set, 1});
  // The frame may cover only part of `source`: the share it covers.
  const float used_x = float(extent.width) / float(s.shown_extent.width);
  const float used_y = float(extent.height) / float(s.shown_extent.height);
  for (const AngledDisplay& d : layout.displays) {
    struct {
      float origin[2], direction[2];
      float inner, outward, eye, half_width, height, middle;
      float used[2];
    } constants{{d.origin[0], d.origin[1]},
                {d.direction[0], d.direction[1]},
                d.left ? float(d.x + d.width) : float(d.x),
                d.left ? -1.0f : 1.0f,
                layout.eye,
                layout.half_width,
                layout.height,
                float(window.height) * 0.5f,
                {used_x, used_y}};
    static_assert(sizeof(constants) == 48);
    const gpu::Rect2D rect{{int32_t(d.x), 0}, {d.width, window.height}};
    commands->SetViewport({0.0f, 0.0f, float(window.width), float(window.height), 0.0f, 1.0f});
    commands->SetScissor(rect);
    commands->PushConstants(a.layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
    commands->Draw(3, 1, 0, 0);
  }
  commands->EndRendering();
  s.recorded.valid = false;
  Transition(commands, a.out.image, gpu::kAspectColor, a.out_layout, gpu::Layout::kCopySource);
  a.frame = s.frame_serial;
  return window;
}

void Passes::set_hdr(bool on, float display_peak) {
  state_->hdr.on = on;
  state_->hdr.display_peak = display_peak;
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
