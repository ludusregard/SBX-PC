// The console GPU's definitions the renderer reads: register numbers, the
// layouts of the registers and fetch constants it decodes, the formats and
// modes in them, and how a draw's registers map to the host's depth,
// viewport and color writes (gpu_defs.cpp). Only what the renderer uses;
// the values are the hardware's (test/gpu_defs_check.cpp in R1's hand-back
// compares every one with the SDK's headers).

#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>

namespace renderer::guest_gpu {

// Register numbers (word indices into the register file).
namespace reg {
constexpr uint32_t kColorInfo0 = 0x2001;  // RB_COLOR_INFO
constexpr uint32_t kColorInfo1 = 0x2003;
constexpr uint32_t kColorInfo2 = 0x2004;
constexpr uint32_t kColorInfo3 = 0x2005;
constexpr uint32_t kWindowOffset = 0x2080;   // PA_SC_WINDOW_OFFSET
constexpr uint32_t kMaxVertexIndex = 0x2100;  // VGT_MAX_VTX_INDX
constexpr uint32_t kMinVertexIndex = 0x2101;  // VGT_MIN_VTX_INDX
constexpr uint32_t kIndexOffset = 0x2102;     // VGT_INDX_OFFSET
constexpr uint32_t kColorMask = 0x2104;       // RB_COLOR_MASK
constexpr uint32_t kAlphaReference = 0x210E;  // RB_ALPHA_REF (float)
// PA_CL_VPORT_XSCALE ... ZOFFSET (floats).
constexpr uint32_t kViewportXScale = 0x210F;
constexpr uint32_t kViewportXOffset = 0x2110;
constexpr uint32_t kViewportYScale = 0x2111;
constexpr uint32_t kViewportYOffset = 0x2112;
constexpr uint32_t kViewportZScale = 0x2113;
constexpr uint32_t kViewportZOffset = 0x2114;
constexpr uint32_t kProgramControl = 0x2180;  // SQ_PROGRAM_CNTL
constexpr uint32_t kContextMisc = 0x2181;     // SQ_CONTEXT_MISC
constexpr uint32_t kDepthControl = 0x2200;    // RB_DEPTHCONTROL
constexpr uint32_t kBlendControl0 = 0x2201;   // RB_BLENDCONTROL0
constexpr uint32_t kColorControl = 0x2202;    // RB_COLORCONTROL
constexpr uint32_t kClipControl = 0x2204;     // PA_CL_CLIP_CNTL
constexpr uint32_t kScanModeControl = 0x2205;  // PA_SU_SC_MODE_CNTL
constexpr uint32_t kViewportTransformControl = 0x2206;  // PA_CL_VTE_CNTL
constexpr uint32_t kModeControl = 0x2208;     // RB_MODECONTROL
constexpr uint32_t kBlendControl1 = 0x2209;
constexpr uint32_t kBlendControl2 = 0x220A;
constexpr uint32_t kBlendControl3 = 0x220B;
constexpr uint32_t kVertexControl = 0x2302;   // PA_SU_VTX_CNTL
// PA_SU_POLY_OFFSET_FRONT/BACK_SCALE/OFFSET (floats).
constexpr uint32_t kPolygonOffsetFrontScale = 0x2380;
constexpr uint32_t kPolygonOffsetFrontOffset = 0x2381;
constexpr uint32_t kPolygonOffsetBackScale = 0x2382;
constexpr uint32_t kPolygonOffsetBackOffset = 0x2383;
// Fetch constants: 32 texture constants of 6 words (or 96 vertex constants
// of 2) from here; then the bool constants, 256 bits.
constexpr uint32_t kFetchConstants = 0x4800;
constexpr uint32_t kBoolConstants = 0x4900;
}  // namespace reg

enum class Endian : uint32_t {
  kNone = 0,
  k8in16 = 1,
  k8in32 = 2,
  k16in32 = 3,
};

enum class CompareFunction : uint32_t {
  kNever = 0,
  kLess = 1,
  kEqual = 2,
  kLessEqual = 3,
  kGreater = 4,
  kNotEqual = 5,
  kGreaterEqual = 6,
  kAlways = 7,
};

// RB_MODECONTROL's EDRAM mode.
enum class EdramMode : uint32_t {
  kNoOperation = 0,
  kColorDepth = 4,
  kDepthOnly = 5,
  kCopy = 6,
};

// PA_SU_VTX_CNTL: pixel centers at integers (Direct3D 9) or halves.
enum class PixelCenter : uint32_t {
  kD3DZero = 0,
  kOGLHalf = 1,
};

enum class ColorRenderTargetFormat : uint32_t {
  k_8_8_8_8 = 0,
  k_8_8_8_8_GAMMA = 1,
  k_2_10_10_10 = 2,
  k_2_10_10_10_FLOAT = 3,
  k_16_16 = 4,
  k_16_16_16_16 = 5,
  k_16_16_FLOAT = 6,
  k_16_16_16_16_FLOAT = 7,
  k_2_10_10_10_AS_10_10_10_10 = 10,
  k_2_10_10_10_FLOAT_AS_16_16_16_16 = 12,
  k_32_FLOAT = 14,
  k_32_32_FLOAT = 15,
};

constexpr bool IsColorRenderTargetFormat64bpp(ColorRenderTargetFormat format) {
  return format == ColorRenderTargetFormat::k_16_16_16_16 ||
         format == ColorRenderTargetFormat::k_16_16_16_16_FLOAT ||
         format == ColorRenderTargetFormat::k_32_32_FLOAT;
}

// Components a color format stores (1, 2 or 4; 0 for the unused numbers).
constexpr uint32_t ColorRenderTargetFormatComponentCount(ColorRenderTargetFormat format) {
  switch (format) {
    case ColorRenderTargetFormat::k_8_8_8_8:
    case ColorRenderTargetFormat::k_8_8_8_8_GAMMA:
    case ColorRenderTargetFormat::k_2_10_10_10:
    case ColorRenderTargetFormat::k_2_10_10_10_FLOAT:
    case ColorRenderTargetFormat::k_16_16_16_16:
    case ColorRenderTargetFormat::k_16_16_16_16_FLOAT:
    case ColorRenderTargetFormat::k_2_10_10_10_AS_10_10_10_10:
    case ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16:
      return 4;
    case ColorRenderTargetFormat::k_16_16:
    case ColorRenderTargetFormat::k_16_16_FLOAT:
    case ColorRenderTargetFormat::k_32_32_FLOAT:
      return 2;
    case ColorRenderTargetFormat::k_32_FLOAT:
      return 1;
    default:
      return 0;
  }
}

enum class DepthRenderTargetFormat : uint32_t {
  kD24S8 = 0,
  kD24FS8 = 1,
};

enum class TextureFormat : uint32_t {
  k_1_REVERSE = 0,
  k_1 = 1,
  k_8 = 2,
  k_1_5_5_5 = 3,
  k_5_6_5 = 4,
  k_6_5_5 = 5,
  k_8_8_8_8 = 6,
  k_2_10_10_10 = 7,
  k_8_A = 8,
  k_8_B = 9,
  k_8_8 = 10,
  k_Cr_Y1_Cb_Y0_REP = 11,
  k_Y1_Cr_Y0_Cb_REP = 12,
  k_16_16_EDRAM = 13,
  k_8_8_8_8_A = 14,
  k_4_4_4_4 = 15,
  k_10_11_11 = 16,
  k_11_11_10 = 17,
  k_DXT1 = 18,
  k_DXT2_3 = 19,
  k_DXT4_5 = 20,
  k_16_16_16_16_EDRAM = 21,
  k_24_8 = 22,
  k_24_8_FLOAT = 23,
  k_16 = 24,
  k_16_16 = 25,
  k_16_16_16_16 = 26,
  k_16_EXPAND = 27,
  k_16_16_EXPAND = 28,
  k_16_16_16_16_EXPAND = 29,
  k_16_FLOAT = 30,
  k_16_16_FLOAT = 31,
  k_16_16_16_16_FLOAT = 32,
  k_32 = 33,
  k_32_32 = 34,
  k_32_32_32_32 = 35,
  k_32_FLOAT = 36,
  k_32_32_FLOAT = 37,
  k_32_32_32_32_FLOAT = 38,
  k_32_AS_8 = 39,
  k_32_AS_8_8 = 40,
  k_16_MPEG = 41,
  k_16_16_MPEG = 42,
  k_8_INTERLACED = 43,
  k_32_AS_8_INTERLACED = 44,
  k_32_AS_8_8_INTERLACED = 45,
  k_16_INTERLACED = 46,
  k_16_MPEG_INTERLACED = 47,
  k_16_16_MPEG_INTERLACED = 48,
  k_DXN = 49,
  k_8_8_8_8_AS_16_16_16_16 = 50,
  k_DXT1_AS_16_16_16_16 = 51,
  k_DXT2_3_AS_16_16_16_16 = 52,
  k_DXT4_5_AS_16_16_16_16 = 53,
  k_2_10_10_10_AS_16_16_16_16 = 54,
  k_10_11_11_AS_16_16_16_16 = 55,
  k_11_11_10_AS_16_16_16_16 = 56,
  k_32_32_32_FLOAT = 57,
  k_DXT3A = 58,
  k_DXT5A = 59,
  k_CTX1 = 60,
  k_DXT3A_AS_1_1_1_1 = 61,
  k_8_8_8_8_GAMMA_EDRAM = 62,
  k_2_10_10_10_FLOAT_EDRAM = 63,
};

enum class FetchConstantType : uint32_t {
  kInvalidTexture = 0,
  kInvalidVertex = 1,
  kTexture = 2,
  kVertex = 3,
};

// A texture fetch constant's dimension.
enum class DataDimension : uint32_t {
  k1D = 0,
  k2DOrStacked = 1,
  k3D = 2,
  kCube = 3,
};

// A texture fetch instruction's dimension.
enum class FetchOpDimension : uint32_t {
  k1D = 0,
  k2D = 1,
  k3DOrStacked = 2,
  kCube = 3,
};

enum class ClampMode : uint32_t {
  kRepeat = 0,
  kMirroredRepeat = 1,
  kClampToEdge = 2,
  kMirrorClampToEdge = 3,
  kClampToHalfway = 4,
  kMirrorClampToHalfway = 5,
  kClampToBorder = 6,
  kMirrorClampToBorder = 7,
};

enum class TextureSign : uint32_t {
  kUnsigned = 0,
  kSigned = 1,
  kUnsignedBiased = 2,
  kGamma = 3,
};

enum class TextureFilter : uint32_t {
  kPoint = 0,
  kLinear = 1,
  kBaseMap = 2,
  kUseFetchConst = 3,
};

enum class AnisoFilter : uint32_t {
  kDisabled = 0,
  kMax_1_1 = 1,
  kMax_2_1 = 2,
  kMax_4_1 = 3,
  kMax_8_1 = 4,
  kMax_16_1 = 5,
  kUseFetchConst = 7,
};

enum class BorderColor : uint32_t {
  k_ABGR_Black = 0,
  k_ABGR_White = 1,
  k_ACBYCR_Black = 2,
  k_ACBCRY_Black = 3,
};

// Vertex indices are 24 bits.
constexpr uint32_t kVertexIndexMask = (1u << 24) - 1;
// The polygon offset slope's unit: 1/16 pixel.
constexpr float kPolygonOffsetScaleSubpixelUnit = 1.0f / 16.0f;
constexpr uint32_t kMaxColorRenderTargets = 4;
constexpr uint32_t kMaxInterpolators = 16;
// The guest's polygon offset constant is absolute; the host's counts the
// depth format's steps: for unorm24, 2^24 - 1 a unit; for float24 drawn as
// float32, 2^21 a unit (the coarsest steps, [0.5, 1)) times 8 (float32's
// three more mantissa bits).
constexpr float kPolygonOffsetFactorUnorm24 = float((1u << 24) - 1);
constexpr float kPolygonOffsetFactorFloat24 = float(1u << (21 + 3));
// The largest render target or 2D texture side.
constexpr uint32_t kMaxTargetSide = 8192;

// Register layouts. Each has the register it lives in (kRegister).

// SQ_PROGRAM_CNTL.
union ProgramControl {
  uint32_t value;
  struct {
    uint32_t vs_num_reg : 6;  // registers minus 1
    uint32_t : 2;
    uint32_t ps_num_reg : 6;  // registers minus 1
    uint32_t : 2;
    uint32_t vs_resource : 1;
    uint32_t ps_resource : 1;
    uint32_t param_gen : 1;
    uint32_t gen_index_pix : 1;
    uint32_t vs_export_count : 4;  // minus 1
    uint32_t vs_export_mode : 3;
    uint32_t ps_export_mode : 4;
    uint32_t gen_index_vtx : 1;
  };
  static constexpr uint32_t kRegister = reg::kProgramControl;
};

// SQ_CONTEXT_MISC.
union ContextMisc {
  uint32_t value;
  struct {
    uint32_t inst_pred_optimize : 1;
    uint32_t sc_output_screen_xy : 1;
    uint32_t sc_sample_cntl : 2;
    uint32_t : 4;
    // The pixel shader interpolator PsParamGen writes.
    uint32_t param_gen_pos : 8;
    uint32_t perfcounter_ref : 1;
    uint32_t yield_optimize : 1;
    uint32_t tx_cache_sel : 1;
    uint32_t : 13;
  };
  static constexpr uint32_t kRegister = reg::kContextMisc;
};

// PA_CL_CLIP_CNTL.
union ClipControl {
  uint32_t value;
  struct {
    uint32_t ucp_ena_0 : 1;
    uint32_t ucp_ena_1 : 1;
    uint32_t ucp_ena_2 : 1;
    uint32_t ucp_ena_3 : 1;
    uint32_t ucp_ena_4 : 1;
    uint32_t ucp_ena_5 : 1;
    uint32_t : 8;
    uint32_t ps_ucp_mode : 2;
    uint32_t clip_disable : 1;
    uint32_t ucp_cull_only_ena : 1;
    uint32_t boundary_edge_flag_ena : 1;
    // 0...W clip space Z (Direct3D's); else -W...W.
    uint32_t dx_clip_space_def : 1;
    uint32_t dis_clip_err_detect : 1;
    uint32_t vtx_kill_or : 1;
    uint32_t xy_nan_retain : 1;
    uint32_t z_nan_retain : 1;
    uint32_t w_nan_retain : 1;
    uint32_t : 7;
  };
  static constexpr uint32_t kRegister = reg::kClipControl;
};

// PA_CL_VTE_CNTL: which viewport terms apply, and whether the vertex shader's
// position is already divided by W.
union ViewportTransformControl {
  uint32_t value;
  struct {
    uint32_t vport_x_scale_ena : 1;
    uint32_t vport_x_offset_ena : 1;
    uint32_t vport_y_scale_ena : 1;
    uint32_t vport_y_offset_ena : 1;
    uint32_t vport_z_scale_ena : 1;
    uint32_t vport_z_offset_ena : 1;
    uint32_t : 2;
    uint32_t vtx_xy_fmt : 1;
    uint32_t vtx_z_fmt : 1;
    uint32_t vtx_w0_fmt : 1;
    uint32_t perfcounter_ref : 1;
    uint32_t : 20;
  };
  static constexpr uint32_t kRegister = reg::kViewportTransformControl;
};

// PA_SU_SC_MODE_CNTL.
union ScanModeControl {
  uint32_t value;
  struct {
    uint32_t cull_front : 1;
    uint32_t cull_back : 1;
    uint32_t face : 1;  // 1: clockwise is the front
    uint32_t poly_mode : 2;
    uint32_t polymode_front_ptype : 3;
    uint32_t polymode_back_ptype : 3;
    uint32_t poly_offset_front_enable : 1;
    uint32_t poly_offset_back_enable : 1;
    uint32_t poly_offset_para_enable : 1;
    uint32_t : 1;
    uint32_t msaa_enable : 1;
    uint32_t vtx_window_offset_enable : 1;
    uint32_t : 2;
    uint32_t provoking_vtx_last : 1;
    uint32_t persp_corr_dis : 1;
    uint32_t multi_prim_ib_ena : 1;
    uint32_t : 1;
    uint32_t quad_order_enable : 1;
    uint32_t sc_one_quad_per_clock : 1;
    uint32_t : 7;
  };
  static constexpr uint32_t kRegister = reg::kScanModeControl;
};

// PA_SU_VTX_CNTL.
union VertexControl {
  uint32_t value;
  struct {
    PixelCenter pix_center : 1;
    uint32_t round_mode : 2;
    uint32_t quant_mode : 3;
    uint32_t : 26;
  };
  static constexpr uint32_t kRegister = reg::kVertexControl;
};

// PA_SC_WINDOW_OFFSET.
union WindowOffset {
  uint32_t value;
  struct {
    int32_t window_x_offset : 15;
    uint32_t : 1;
    int32_t window_y_offset : 15;
    uint32_t : 1;
  };
  static constexpr uint32_t kRegister = reg::kWindowOffset;
};

// RB_MODECONTROL.
union ModeControl {
  uint32_t value;
  struct {
    EdramMode edram_mode : 3;
    uint32_t : 29;
  };
  static constexpr uint32_t kRegister = reg::kModeControl;
};

// RB_DEPTHCONTROL.
union DepthControl {
  uint32_t value;
  struct {
    uint32_t stencil_enable : 1;
    uint32_t z_enable : 1;
    uint32_t z_write_enable : 1;
    uint32_t : 1;
    CompareFunction zfunc : 3;
    uint32_t backface_enable : 1;
    CompareFunction stencilfunc : 3;
    uint32_t stencilfail : 3;
    uint32_t stencilzpass : 3;
    uint32_t stencilzfail : 3;
    CompareFunction stencilfunc_bf : 3;
    uint32_t stencilfail_bf : 3;
    uint32_t stencilzpass_bf : 3;
    uint32_t stencilzfail_bf : 3;
  };
  static constexpr uint32_t kRegister = reg::kDepthControl;
};

// RB_COLORCONTROL.
union ColorControl {
  uint32_t value;
  struct {
    CompareFunction alpha_func : 3;
    uint32_t alpha_test_enable : 1;
    uint32_t alpha_to_mask_enable : 1;
    uint32_t : 19;
    uint32_t alpha_to_mask_offset0 : 2;
    uint32_t alpha_to_mask_offset1 : 2;
    uint32_t alpha_to_mask_offset2 : 2;
    uint32_t alpha_to_mask_offset3 : 2;
  };
  static constexpr uint32_t kRegister = reg::kColorControl;
};

// RB_COLOR_INFO, RB_COLOR1_INFO ... RB_COLOR3_INFO.
union ColorInfo {
  uint32_t value;
  struct {
    uint32_t color_base : 11;  // in EDRAM tiles
    uint32_t color_base_bit_11 : 1;
    uint32_t : 4;
    ColorRenderTargetFormat color_format : 4;
    int32_t color_exp_bias : 6;
    uint32_t : 6;
  };
  static constexpr uint32_t kRegister = reg::kColorInfo0;
  static constexpr uint32_t kTargetRegisters[kMaxColorRenderTargets] = {
      reg::kColorInfo0, reg::kColorInfo1, reg::kColorInfo2, reg::kColorInfo3};
};

// RB_BLENDCONTROL0 ... 3: factors and operations (BlendFactor/BlendOp values).
union BlendControl {
  uint32_t value;
  struct {
    uint32_t color_srcblend : 5;
    uint32_t color_comb_fcn : 3;
    uint32_t color_destblend : 5;
    uint32_t : 3;
    uint32_t alpha_srcblend : 5;
    uint32_t alpha_comb_fcn : 3;
    uint32_t alpha_destblend : 5;
    uint32_t : 3;
  };
  static constexpr uint32_t kRegister = reg::kBlendControl0;
  static constexpr uint32_t kTargetRegisters[kMaxColorRenderTargets] = {
      reg::kBlendControl0, reg::kBlendControl1, reg::kBlendControl2, reg::kBlendControl3};
};

// A texture fetch constant (6 words, host order).
union TextureFetch {
  struct {
    uint32_t dword_0;
    uint32_t dword_1;
    uint32_t dword_2;
    uint32_t dword_3;
    uint32_t dword_4;
    uint32_t dword_5;
  };
  struct {
    FetchConstantType type : 2;
    // Signs of the data components, before the swizzle.
    TextureSign sign_x : 2;
    TextureSign sign_y : 2;
    TextureSign sign_z : 2;
    TextureSign sign_w : 2;
    ClampMode clamp_x : 3;
    ClampMode clamp_y : 3;
    ClampMode clamp_z : 3;
    uint32_t : 3;
    uint32_t pitch : 9;  // the base level's row pitch in texels >> 5
    uint32_t tiled : 1;

    TextureFormat format : 6;
    Endian endianness : 2;
    uint32_t request_size : 2;
    uint32_t stacked : 1;
    uint32_t nearest_clamp_policy : 1;
    uint32_t base_address : 20;  // physical address >> 12

    // Sizes minus 1.
    union {
      struct {
        uint32_t width : 24;
        uint32_t : 8;
      } size_1d;
      struct {
        uint32_t width : 13;
        uint32_t height : 13;
        uint32_t stack_depth : 6;
      } size_2d;
      struct {
        uint32_t width : 11;
        uint32_t height : 11;
        uint32_t depth : 10;
      } size_3d;
    };

    uint32_t num_format : 1;
    uint32_t swizzle : 12;  // 3 bits a component, xyzw
    int32_t exp_adjust : 6;
    TextureFilter mag_filter : 2;
    TextureFilter min_filter : 2;
    TextureFilter mip_filter : 2;
    AnisoFilter aniso_filter : 3;
    uint32_t arbitrary_filter : 3;
    uint32_t border_size : 1;

    uint32_t vol_mag_filter : 1;
    uint32_t vol_min_filter : 1;
    uint32_t mip_min_level : 4;
    uint32_t mip_max_level : 4;
    uint32_t mag_aniso_walk : 1;
    uint32_t min_aniso_walk : 1;
    int32_t lod_bias : 10;  // 5 fractional bits
    int32_t grad_exp_adjust_h : 5;
    int32_t grad_exp_adjust_v : 5;

    BorderColor border_color : 2;
    uint32_t force_bc_w_to_max : 1;
    uint32_t tri_clamp : 2;
    int32_t aniso_bias : 4;
    DataDimension dimension : 2;
    uint32_t packed_mips : 1;
    uint32_t mip_address : 20;  // physical address >> 12
  };
};
static_assert(sizeof(TextureFetch) == 24);

// The GPU's registers as the renderer reads them for a draw (host order).
struct RegisterFile {
  static constexpr size_t kRegisterCount = 0x5003;
  uint32_t values[kRegisterCount];

  // A register layout from its register.
  template <typename T>
  T Get() const {
    return Get<T>(T::kRegister);
  }
  // A register layout from another register of its kind (kTargetRegisters).
  template <typename T>
  T Get(uint32_t index) const {
    T result;
    result.value = values[index];
    return result;
  }
  float GetFloat(uint32_t index) const { return std::bit_cast<float>(values[index]); }
};

// What a draw's registers say about depth, its viewport, polygon offset and
// color writes, for the host: gpu_defs.cpp.

// RB_DEPTHCONTROL as the draw uses it: all off unless the EDRAM mode draws
// depth, and the test off when it can't fail or write.
DepthControl NormalizedDepthControl(const RegisterFile& regs);

// The guest viewport as a host one: an integer rectangle in the target's
// pixels (at most kMaxTargetSide a side), the depth range, and the scale and
// offset the vertex shaders apply to the position to fit it (the fraction,
// the half-pixel offset, a viewport cropped to the target, and -W...W clip
// space Z made 0...W). Clipping off (screen-space draws): a viewport over the
// largest target, the viewport and offsets applied in the shader.
struct HostViewport {
  uint32_t xy_offset[2];
  uint32_t xy_extent[2];  // may be 0: nothing visible
  float z_min, z_max;
  float ndc_scale[3];
  float ndc_offset[3];
};
HostViewport GetHostViewport(const RegisterFile& regs, bool half_pixel_offset);

// The polygon offset of the face most likely drawn (fronts first), in the
// registers' units: the slope in 1/16 pixels (kPolygonOffsetScaleSubpixelUnit).
void PreferredFacePolygonOffset(const RegisterFile& regs, bool primitive_polygonal, float& scale,
                                float& offset);

// RB_COLOR_MASK as the draw writes it: nothing unless the EDRAM mode draws
// color; per target, nothing if the pixel shader doesn't write it or writes
// none of its format's components, else the components it writes plus those
// the format lacks. 4 bits a target.
uint32_t NormalizedColorMask(const RegisterFile& regs, uint32_t pixel_shader_writes_color_targets);

}  // namespace renderer::guest_gpu
