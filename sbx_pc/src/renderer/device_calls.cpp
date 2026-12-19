// renderer::device's answers to the library's state calls (device_calls.h):
// the device object's words written as the library's setters write them.

#include "renderer/device_calls.h"

#include "base/float_convert.h"
#include "base/integer_ops.h"
#include "renderer/device_link.h"
#include "renderer/device_object.h"
#include "renderer/device_resources.h"

#include "base/settings.h"

#include <bit>
#include <climits>
#include <cmath>
#include <cstring>

SBX_SETTING_DECLARE(bool, native_device);   // game/render_commands.cpp
SBX_SETTING_DECLARE(bool, device_compare);  // renderer/device.cpp


namespace renderer::device {

u32_be& DeviceObject::Register(uint32_t number) {
  if (number >= 0x2380) {
    return registers_2380[number - 0x2380];
  }
  if (number >= 0x2300) {
    return registers_2300[number - 0x2300];
  }
  if (number >= 0x2280) {
    return registers_2280[number - 0x2280];
  }
  if (number >= 0x2200) {
    return registers_2200[number - 0x2200];
  }
  if (number >= 0x2180) {
    return registers_2180[number - 0x2180];
  }
  if (number >= 0x2100) {
    return registers_2100[number - 0x2100];
  }
  return registers_2000[number - 0x2000];
}

namespace calls {
namespace {

using guest::At;

namespace rs = render_state;
namespace ss = sampler_state;

// The register words the setters write.
constexpr uint32_t kSurfaceInfo = 0x2000;
constexpr uint32_t kColorInfo0 = 0x2001, kDepthInfo = 0x2002;
constexpr uint32_t kPrimitiveResetIndex = 0x2103, kColorMask = 0x2104;
constexpr uint32_t kBlendRed = 0x2105, kBlendGreen = 0x2106, kBlendBlue = 0x2107;
constexpr uint32_t kBlendAlpha = 0x2108;
constexpr uint32_t kBackStencil = 0x210C, kStencil = 0x210D, kAlphaReference = 0x210E;
constexpr uint32_t kViewportScaleX = 0x210F;  // then offset X, scale and offset Y, then Z
constexpr uint32_t kWrapping0 = 0x2183, kWrapping1 = 0x2184;
constexpr uint32_t kDepthControl = 0x2200, kBlendControl0 = 0x2201, kColorControl = 0x2202;
constexpr uint32_t kHiStencil = 0x2203, kClipControl = 0x2204, kRasterControl = 0x2205;
constexpr uint32_t kViewportTransform = 0x2206;
constexpr uint32_t kBlendControl1 = 0x2209;  // 0x2209-0x220B: render targets 1-3
constexpr uint32_t kPointSize = 0x2280, kPointLimits = 0x2281;
constexpr uint32_t kTessellationControl = 0x2285, kMaxTessellationLevel = 0x2286;
constexpr uint32_t kMinTessellationLevel = 0x2287;
constexpr uint32_t kMultisampleConfig = 0x2301, kHalfPixelOffset = 0x2302;
constexpr uint32_t kGuardBandVertical = 0x2303, kDiscardBandVertical = 0x2304;
constexpr uint32_t kGuardBandHorizontal = 0x2305, kDiscardBandHorizontal = 0x2306;
constexpr uint32_t kMultisampleMask = 0x2312;
constexpr uint32_t kPolygonOffsetFrontScale = 0x2380, kPolygonOffsetFrontOffset = 0x2381;
constexpr uint32_t kPolygonOffsetBackScale = 0x2382, kPolygonOffsetBackOffset = 0x2383;

// Read-only image data the setters use.
constexpr float kByteToUnit = std::bit_cast<float>(0x3B808081u);  // 1/255, [0x820021C0]
constexpr float kHalf = 0.5f;                  // [0x82001BDC]
constexpr float kPointSizeScale = 8.0f;        // [0x82000C44]: a radius in 12.4 fixed point
constexpr float kFixedPointScale = 16.0f;      // [0x820021AC]: 12.4 fixed point
constexpr float kLodBiasScale = 32.0f;         // [0x820029A4]
constexpr float kAnisotropyBiasScale = -8.0f;  // [0x82000F10]
// The fetch constant's anisotropy field per max anisotropy state, read
// through guest memory (the index isn't bounded).
constexpr uint32_t kAnisotropyTable = 0x82013348;
uint32_t AnisotropyField(uint32_t state) { return guest::Element<u32_be>(kAnisotropyTable, state)[0]; }
// What a new render target 0 (or depth surface without one) resets the
// scissor and viewport to.
const DeviceViewport kFullViewport = {0, 0, 0x7FFFFFFF, 0x7FFFFFFF, 0.0f, 1.0f};  // [0x82013320]
const DeviceRect kFullScissor = {0, 0, 0x7FFFFFFF, 0x7FFFFFFF};  // [0x82013338]

// Where a fetch constant's sampler bits sit (DeviceObject::fetch_constants).
constexpr uint32_t kBorderColorBits = 0x3;  // word 5

DeviceObject& Object(uint32_t device) { return *At<DeviceObject>(device); }

// --- Bit helpers as the library's code shifts ---

uint32_t Insert(uint32_t word, uint32_t bits, uint32_t mask) {
  return (word & ~mask) | (bits & mask);
}
// A 64-bit mask's shift: 0 once the amount's low seven bits reach 64.
uint64_t ShiftRight64(uint64_t value, uint32_t amount) {
  amount &= 127;
  return amount >= 64 ? 0 : value >> amount;
}
// The sign copied in from the top; all of it once the amount's low seven
// bits reach 64.
uint64_t ShiftRightSigned64(uint64_t value, uint32_t amount) {
  amount &= 127;
  const int64_t v = int64_t(value);
  return uint64_t(amount >= 64 ? (v < 0 ? -1 : 0) : v >> amount);
}
constexpr uint64_t kTopBit = 1ull << 63;

float AsFloat(uint32_t bits) { return std::bit_cast<float>(bits); }
uint32_t FloatWord(float value) { return std::bit_cast<uint32_t>(value); }

}  // namespace

// --- Dirty marks ---

void MarkDirty(DeviceObject& d, uint32_t reg) {
  if (reg >= 0x2380) {
    d.other_state_dirty |= 1ull << (25 - (reg - 0x2380));
  } else if (reg >= 0x2300) {
    d.other_state_dirty |= 1ull << (63 - (reg - 0x2300));
  } else if (reg >= 0x2280) {
    d.render_state_dirty |= 1ull << (25 - (reg - 0x2280));
  } else if (reg >= 0x2200) {
    d.render_state_dirty |= 1ull << (37 - (reg - 0x2200));
  } else if (reg >= 0x2180) {
    d.render_state_dirty |= 1ull << (42 - (reg - 0x2180));
  } else if (reg >= 0x2100) {
    d.render_state_dirty |= 1ull << (63 - (reg - 0x2100));
  } else {
    d.shader_state_dirty |= 1ull << (29 - (reg - 0x2000));
  }
}

namespace {

void MarkOther(DeviceObject& d, uint64_t flags) { d.other_state_dirty |= flags; }
// A sampler's fetch constant changed.
void MarkFetchConstant(DeviceObject& d, uint32_t sampler) {
  d.shader_state_dirty |= ShiftRight64(kTopBit, sampler);
}
// The bool or loop constants changed.
constexpr uint64_t kConstantsBit = 1ull << 31;

// The color info register of render target `target` (0x2001, 0x2003-0x2005).
uint32_t ColorInfoRegister(uint32_t target) {
  return target == 0 ? kColorInfo0 : kColorInfo0 + target + 1;
}

}  // namespace

// --- Resources the GPU stops using ---

void LetGo(Guest& g, uint32_t device, uint32_t resource) {
  if (resource == 0) {
    return;
  }
  DeviceObject& d = Object(device);
  ResourceHeader* header = At<ResourceHeader>(resource);
  if (d.current_fence != 0) {
    header->fence = uint32_t(d.current_fence);
    return;
  }
  if ((d.pending_mask & header->flags) == 0) {
    return;
  }
  uint32_t entry = d.pending_write;
  if (entry >= d.pending_end) {
    entry = link::NextPendingBlock(g, device);  // a new block for the list
  }
  u32_be* words = At<u32_be>(entry);
  words[1] = 0xFFFFFFFF;
  words[0] = (words[0] & 0x80000000) | (resource >> 2);
  d.pending_write = entry + 8;
}

// --- Tiling ---

bool TargetsAreTiling(const DeviceObject& d) {
  if (d.flags & 0x10) {
    return true;
  }
  if ((d.flags & device_flags::kTiling) == 0) {
    return false;
  }
  for (uint32_t i = 0; i < 4; i++) {
    if (d.tiling_targets[i] != d.render_targets[i] && d.render_targets[i] != 0) {
      return false;
    }
  }
  return d.tiling_targets[4] == d.depth_stencil || d.depth_stencil == 0;
}

namespace {

// The flag the draws read, after a target changes.
void UpdateTilingFlag(DeviceObject& d) {
  const bool tiling = d.tile_select == 0 && TargetsAreTiling(d);
  d.flags = uint8_t((d.flags & ~0x4) | (tiling ? 0x4 : 0));
}

// --- Scissor and viewport ---

// The screen scissor from the scissor rectangle (when on) and the viewport.
void WriteScissor(DeviceObject& d, const DeviceRect& rect) {
  const int32_t left = rect.left, top = rect.top, right = rect.right, bottom = rect.bottom;
  int32_t x0 = int32_t(uint32_t(d.viewport.x));
  int32_t y0 = int32_t(uint32_t(d.viewport.y));
  int32_t x1 = int32_t(uint32_t(d.viewport.width) + uint32_t(d.viewport.x));
  int32_t y1 = int32_t(uint32_t(d.viewport.height) + uint32_t(d.viewport.y));
  d.scissor_rect.left = left;
  d.scissor_rect.top = top;
  d.scissor_rect.right = right;
  d.scissor_rect.bottom = bottom;
  if (int32_t(uint32_t(d.scissor_enable)) != 0) {
    x0 = std::max(x0, left);
    y0 = std::max(y0, top);
    x1 = std::min(x1, right);
    y1 = std::min(y1, bottom);
  }
  d.window_scissor[0] = Insert(Insert(d.window_scissor[0], uint32_t(y0) << 16, 0x7FFF0000),
                               uint32_t(x0), 0x00007FFF);
  d.window_scissor[1] = Insert(Insert(d.window_scissor[1], uint32_t(y1) << 16, 0x7FFF0000),
                               uint32_t(x1), 0x00007FFF);
  // The scissor's commands for the GPU (sub_8229E560) aren't written: the
  // renderer takes the scissor from the rectangle. Their registers are marked.
  d.shader_state_dirty |= 0x3800;
}

// The viewport clamped to the render target (or, without one, the depth
// surface; or tiling's size) and its transform registers.
void WriteViewport(DeviceObject& d, const DeviceViewport& viewport) {
  uint32_t surface = d.render_targets[0];
  if (surface == 0) {
    surface = d.depth_stencil;
    if (surface == 0) {
      return;
    }
  }
  uint32_t width, height;
  if (TargetsAreTiling(d)) {
    width = d.tiling_width;
    height = d.tiling_height;
  } else {
    const uint32_t size = At<SurfaceHeader>(surface)->size;
    width = ((size >> 18) & 0x3FFF) + 1;
    height = ((size >> 3) & 0x7FFF) + 1;
  }
  const uint32_t x = viewport.x, y = viewport.y;
  const uint32_t right = std::min(x + uint32_t(viewport.width), width);
  const uint32_t bottom = std::min(y + uint32_t(viewport.height), height);
  const uint32_t clamped_width = right - x, clamped_height = bottom - y;
  d.viewport.x = x;
  d.viewport.y = y;
  d.viewport.width = clamped_width;
  d.viewport.height = clamped_height;
  d.viewport.min_z = AsFloat(FloatWord(viewport.min_z));
  d.viewport.max_z = AsFloat(FloatWord(viewport.max_z));
  WriteScissor(d, d.scissor_rect);
  const float half_width = float(clamped_width) * kHalf;
  const float half_height = float(clamped_height) * kHalf;
  d.Register(kViewportScaleX) = FloatWord(half_width);
  d.Register(kViewportScaleX + 1) = FloatWord(float(x) + half_width);
  d.Register(kViewportScaleX + 2) = FloatWord(-half_height);
  d.Register(kViewportScaleX + 3) = FloatWord(float(y) + half_height);
  const float min_z = viewport.min_z, max_z = viewport.max_z;
  d.Register(kViewportScaleX + 4) = FloatWord(max_z - min_z);
  d.Register(kViewportScaleX + 5) = FloatWord(min_z);
  for (uint32_t i = 0; i < 6; i++) {
    MarkDirty(d, kViewportScaleX + i);
  }
}

// A new render target 0 (or depth surface with none): the surface's
// multisampling, the scissor and viewport reset to the whole surface.
void ResetToSurface(DeviceObject& d, uint32_t surface) {
  const uint32_t surface_info = At<SurfaceHeader>(surface)->surface_info;
  const uint32_t multisample = (surface_info >> 16) & 3;
  d.Register(kMultisampleConfig) =
      multisample == 0 ? 0u : multisample == 1 ? 0x8001u : 0xC003u;
  d.Register(kSurfaceInfo) = surface_info;
  MarkDirty(d, kSurfaceInfo);
  MarkDirty(d, kMultisampleConfig);
  d.scissor_rect = kFullScissor;
  WriteViewport(d, kFullViewport);
}

// --- Render targets ---

// High precision blending's format for a color surface (formats 2, 3, 10
// and 12 have a high precision form): the surface's info word and the
// target's info register take it unless the format already has the bit the
// state's value tests.
void ApplyHighPrecisionBlend(DeviceObject& d, uint32_t target, uint32_t surface,
                             uint32_t value) {
  SurfaceHeader* header = At<SurfaceHeader>(surface);
  const uint32_t info = header->info;
  const uint32_t format = (info >> 16) & 0xF;
  if (format != 2 && format != 3 && format != 10 && format != 12) {
    return;
  }
  if ((base::ShiftLeft(2, value << 1) & (info >> 16) & 0xF) != 0) {
    return;
  }
  const uint32_t choose = value - 1;
  const uint32_t lower = (format >> 1) - 3, higher = (format + 3) << 1;
  const uint32_t bits = (((lower & choose) | (higher & ~choose)) << 16) & 0x000F0000;
  header->info = (info & ~0x000F0000u) | bits;
  const uint32_t reg = ColorInfoRegister(target);
  d.Register(reg) = (d.Register(reg) & ~0x000F0000u) | bits;
  MarkDirty(d, reg);
}

// The color write mask field of render target `target` in 0x2104: the
// state's mask when a surface is bound, 0 without one.
void WriteColorMask(DeviceObject& d, uint32_t target) {
  const uint32_t mask = d.render_targets[target] != 0 ? uint32_t(d.color_write_masks[target]) : 0;
  const uint32_t shift = 4 * target;
  d.Register(kColorMask) = Insert(d.Register(kColorMask), mask << shift, 0xFu << shift);
  MarkDirty(d, kColorMask);
}

void WriteRenderTarget(DeviceObject& d, uint32_t index, uint32_t surface) {
  d.render_targets[index] = surface;
  if (surface != 0) {
    const uint32_t reg = ColorInfoRegister(index);
    d.Register(reg) = uint32_t(At<SurfaceHeader>(surface)->info);
    MarkDirty(d, reg);
    ApplyHighPrecisionBlend(d, index, surface, d.high_precision_blend[index]);
  }
  if (index == 0) {
    const uint32_t sized = surface != 0 ? surface : uint32_t(d.depth_stencil);
    if (sized != 0) {
      ResetToSurface(d, sized);
    }
    UpdateTilingFlag(d);
  }
  if (index < 4) {
    WriteColorMask(d, index);
  }
}

// The depth and stencil enables (render states 40 and 108): on only with a
// depth surface.
void WriteDepthEnables(DeviceObject& d) {
  const bool bound = d.depth_stencil != 0;
  const uint32_t depth = bound ? uint32_t(d.depth_enable) : 0;
  d.Register(kDepthControl) = Insert(d.Register(kDepthControl), depth << 1, 0x2);
  MarkDirty(d, kDepthControl);
  MarkOther(d, other_state::kDepthSurface);
  const uint32_t stencil = bound ? uint32_t(d.stencil_enable) : 0;
  d.Register(kDepthControl) = Insert(d.Register(kDepthControl), stencil, 0x1);
  MarkDirty(d, kDepthControl);
  MarkOther(d, other_state::kDepthSurface);
}

void WriteDepthStencil(DeviceObject& d, uint32_t surface) {
  d.depth_stencil = surface;
  if (surface != 0) {
    if (d.render_targets[0] == 0) {
      ResetToSurface(d, surface);
    }
    const SurfaceHeader* header = At<SurfaceHeader>(surface);
    d.Register(kDepthInfo) = uint32_t(header->info);
    const uint32_t hi_stencil = header->hi_stencil;
    d.Register(kHiStencil) = hi_stencil;
    d.flags_10930 = uint8_t((d.flags_10930 & 0x7F) | ((hi_stencil & 1) << 7));
    MarkDirty(d, kDepthInfo);
    MarkDirty(d, kHiStencil);
    MarkOther(d, other_state::kDepthSurface);
  } else {
    d.Register(kHiStencil) = d.Register(kHiStencil) & ~0xFu;
    d.flags_10930 = uint8_t(d.flags_10930 & 0x7F);
    MarkDirty(d, kHiStencil);
  }
  UpdateTilingFlag(d);
  WriteDepthEnables(d);
}

// --- Blending ---

// The blend control the blend states make (blending on, separate alpha):
// off is one and zero; without separate alpha the alpha blend is the color
// blend with its color factors turned into the matching alpha factors.
uint32_t BlendControl(uint32_t blend_states, bool enabled, bool separate) {
  if (!enabled) {
    return 0x00010001;
  }
  if (separate) {
    return blend_states;
  }
  const uint32_t color = blend_states & 0xFFFF;
  const uint32_t alpha = (((color << 4) | (color & 0x1010)) << 12) & ~0x10100000u;
  return alpha | color;
}
void WriteBlendControls(DeviceObject& d, uint32_t control) {
  d.Register(kBlendControl0) = control;
  d.Register(kBlendControl1) = control;
  d.Register(kBlendControl1 + 1) = control;
  d.Register(kBlendControl1 + 2) = control;
  MarkDirty(d, kBlendControl0);
  MarkDirty(d, kBlendControl1);
  MarkDirty(d, kBlendControl1 + 1);
  MarkDirty(d, kBlendControl1 + 2);
}
constexpr uint32_t kBlendOn = 0x80000000, kSeparateAlpha = 0x40000000;

// A color (alpha: false) or alpha blend state's field of blend_states; the
// controls are rewritten while blending is on (and, for alpha, separate).
void WriteBlendState(DeviceObject& d, uint32_t bits, uint32_t mask, bool alpha) {
  const uint32_t enables = d.blend_enables;
  d.blend_states = Insert(d.blend_states, bits, mask);
  if ((enables & kBlendOn) == 0) {
    return;
  }
  const bool separate = (enables & kSeparateAlpha) != 0;
  if (alpha && !separate) {
    return;
  }
  WriteBlendControls(d, BlendControl(d.blend_states, true, separate));
}

// --- Polygon offset ---

// The raster control's polygon offset enables (bits 11 front, 12 back): on
// when the side's scale or offset isn't 0.
void WritePolygonOffsetEnables(DeviceObject& d, float front_scale, float front_offset,
                               float back_scale, float back_offset) {
  const uint32_t front = !(front_scale == 0.0f) || !(front_offset == 0.0f);
  const uint32_t back = !(back_scale == 0.0f) || !(back_offset == 0.0f);
  uint32_t raster = d.Register(kRasterControl);
  raster = Insert(raster, front << 11, 0x800);
  raster = Insert(raster, back << 12, 0x1000);
  d.Register(kRasterControl) = raster;
}

// A field of a register word, masked, and the word marked.
void WriteField(DeviceObject& d, uint32_t reg, uint32_t bits, uint32_t mask) {
  d.Register(reg) = Insert(d.Register(reg), bits, mask);
  MarkDirty(d, reg);
}
// The field cleared and the value ORed in whole (the library doesn't mask
// these states' values).
void WriteFieldUnmasked(DeviceObject& d, uint32_t reg, uint32_t bits, uint32_t mask) {
  d.Register(reg) = (d.Register(reg) & ~mask) | bits;
  MarkDirty(d, reg);
}
void WriteFloat(DeviceObject& d, uint32_t reg, uint32_t bits) {
  d.Register(reg) = bits;
  MarkDirty(d, reg);
}

// The render state's words (the library's setter for it).
void WriteRenderState(Guest& g, DeviceObject& d, uint32_t state, uint32_t value) {
  switch (state) {
    // Depth and stencil tests.
    case rs::kDepthEnable:
      d.depth_enable = value;
      WriteField(d, kDepthControl, (d.depth_stencil != 0 ? value : 0) << 1, 0x2);
      MarkOther(d, other_state::kDepthSurface);
      break;
    case rs::kStencilEnable:
      d.stencil_enable = value;
      WriteField(d, kDepthControl, d.depth_stencil != 0 ? value : 0, 0x1);
      MarkOther(d, other_state::kDepthSurface);
      break;
    case rs::kDepthWriteEnable:
      WriteField(d, kDepthControl, value << 2, 0x4);
      break;
    case rs::kDepthFunction:
      WriteField(d, kDepthControl, value << 4, 0x70);
      MarkOther(d, other_state::kDepthSurface);
      break;
    case rs::kTwoSidedStencil:
      WriteField(d, kDepthControl, value << 7, 0x80);
      MarkOther(d, other_state::kDepthSurface);
      break;
    case rs::kStencilFunction:
      WriteField(d, kDepthControl, value << 8, 0x700);
      break;
    case rs::kStencilFail:
      WriteField(d, kDepthControl, value << 11, 0x3800);
      MarkOther(d, other_state::kDepthSurface);
      break;
    case rs::kStencilPass:
      WriteField(d, kDepthControl, value << 14, 0x1C000);
      break;
    case rs::kStencilDepthFail:
      WriteField(d, kDepthControl, value << 17, 0xE0000);
      MarkOther(d, other_state::kDepthSurface);
      break;
    case rs::kBackStencilFunction:
      WriteField(d, kDepthControl, value << 20, 0x700000);
      break;
    case rs::kBackStencilFail:
      WriteField(d, kDepthControl, value << 23, 0x3800000);
      MarkOther(d, other_state::kDepthSurface);
      break;
    case rs::kBackStencilPass:
      WriteField(d, kDepthControl, value << 26, 0x1C000000);
      break;
    case rs::kBackStencilDepthFail:
      WriteField(d, kDepthControl, value << 29, 0xE0000000);
      MarkOther(d, other_state::kDepthSurface);
      break;
    case rs::kStencilReference:
      WriteField(d, kStencil, value, 0xFF);
      break;
    case rs::kStencilMask:
      WriteField(d, kStencil, value << 8, 0xFF00);
      break;
    case rs::kStencilWriteMask:
      WriteField(d, kStencil, value << 16, 0xFF0000);
      break;
    case rs::kBackStencilReference:
      WriteField(d, kBackStencil, value, 0xFF);
      break;
    case rs::kBackStencilMask:
      WriteField(d, kBackStencil, value << 8, 0xFF00);
      break;
    case rs::kBackStencilWriteMask:
      WriteField(d, kBackStencil, value << 16, 0xFF0000);
      break;

    // Rasterizing.
    case rs::kFillMode:
      WriteField(d, kRasterControl, value << 3, 0x7F8);
      break;
    case rs::kCullMode:
      WriteField(d, kRasterControl, value, 0x7);
      break;
    case rs::kMultisampleEnable:
      WriteField(d, kRasterControl, value << 15, 0x8000);
      break;
    case rs::kPrimitiveResetEnable:
      WriteField(d, kRasterControl, value << 21, 0x200000);
      break;
    case rs::kClipPlaneEnable:
      WriteFieldUnmasked(d, kClipControl, value, 0x3F);
      break;
    case rs::kViewportEnable:
      d.Register(kViewportTransform) = value != 0 ? 0x43Fu : 0x400u;
      d.Register(kClipControl) = Insert(d.Register(kClipControl), (value == 0) << 16, 0x10000);
      MarkDirty(d, kViewportTransform);
      MarkDirty(d, kClipControl);
      break;
    case rs::kSlopeScaleDepthBias: {
      g.ctx.fpscr.disableFlushMode();
      const float scale = AsFloat(value) * kFixedPointScale;
      d.Register(kPolygonOffsetFrontScale) = FloatWord(scale);
      d.Register(kPolygonOffsetBackScale) = FloatWord(scale);
      WritePolygonOffsetEnables(d, scale, AsFloat(d.Register(kPolygonOffsetFrontOffset)), scale,
                                AsFloat(d.Register(kPolygonOffsetBackOffset)));
      MarkDirty(d, kPolygonOffsetFrontScale);
      MarkDirty(d, kPolygonOffsetBackScale);
      MarkDirty(d, kRasterControl);
      break;
    }
    case rs::kDepthBias: {
      g.ctx.fpscr.disableFlushMode();
      const uint32_t offset_bits = value;
      const float offset = AsFloat(offset_bits);
      d.Register(kPolygonOffsetFrontOffset) = offset_bits;
      d.Register(kPolygonOffsetBackOffset) = offset_bits;
      WritePolygonOffsetEnables(d, AsFloat(d.Register(kPolygonOffsetFrontScale)), offset,
                                AsFloat(d.Register(kPolygonOffsetBackScale)), offset);
      MarkDirty(d, kPolygonOffsetFrontOffset);
      MarkDirty(d, kPolygonOffsetBackOffset);
      MarkDirty(d, kRasterControl);
      break;
    }
    case rs::kHalfPixelOffset:
      d.Register(kHalfPixelOffset) = Insert(d.Register(kHalfPixelOffset), value, 0x1);
      MarkDirty(d, kHalfPixelOffset);
      break;
    case rs::kPrimitiveResetIndex:
      d.Register(kPrimitiveResetIndex) = value;
      MarkDirty(d, kPrimitiveResetIndex);
      break;
    case rs::kGuardBandX:
      WriteFloat(d, kGuardBandHorizontal, value);
      break;
    case rs::kGuardBandY:
      WriteFloat(d, kGuardBandVertical, value);
      break;
    case rs::kDiscardBandX:
      WriteFloat(d, kDiscardBandHorizontal, value);
      break;
    case rs::kDiscardBandY:
      WriteFloat(d, kDiscardBandVertical, value);
      break;
    case rs::kMultisampleMask:
      d.Register(kMultisampleMask) = value & 0xFFFF;
      MarkDirty(d, kMultisampleMask);
      break;

    // Points: sizes in 12.4 fixed point (the point size a radius).
    case rs::kPointSize: {
      g.ctx.fpscr.disableFlushMode();
      d.point_size = AsFloat(value);
      const uint32_t size = uint32_t(base::TruncateToInt32(AsFloat(value) * kPointSizeScale)) & 0xFFFF;
      d.Register(kPointSize) = size << 16 | size;
      MarkDirty(d, kPointSize);
      break;
    }
    case rs::kPointSizeMin: {
      g.ctx.fpscr.disableFlushMode();
      d.point_size_min = AsFloat(value);
      const uint32_t size = uint32_t(base::TruncateToInt32(AsFloat(value) * kFixedPointScale));
      d.Register(kPointLimits) = Insert(d.Register(kPointLimits), size, 0xFFFF);
      MarkDirty(d, kPointLimits);
      break;
    }
    case rs::kPointSizeMax: {
      g.ctx.fpscr.disableFlushMode();
      d.point_size_max = AsFloat(value);
      const uint32_t size = uint32_t(base::TruncateToInt32(AsFloat(value) * kFixedPointScale));
      d.Register(kPointLimits) = Insert(d.Register(kPointLimits), size << 16, 0xFFFF0000);
      MarkDirty(d, kPointLimits);
      break;
    }
    case rs::kPointSpriteEnable:
      d.point_sprite_enable = value;
      break;

    // Tessellation.
    case rs::kTessellationControl:
      d.Register(kTessellationControl) = Insert(d.Register(kTessellationControl), value, 0x3);
      MarkDirty(d, kTessellationControl);
      break;
    case rs::kMinTessellationLevel:
      WriteFloat(d, kMinTessellationLevel, value);
      break;
    case rs::kMaxTessellationLevel:
      WriteFloat(d, kMaxTessellationLevel, value);
      break;

    // Alpha test and alpha to mask.
    case rs::kAlphaFunction:
      WriteField(d, kColorControl, value, 0x7);
      break;
    case rs::kAlphaTestEnable:
      WriteField(d, kColorControl, value << 3, 0x8);
      MarkOther(d, other_state::kAlphaTest);
      break;
    case rs::kAlphaToMaskEnable:
      WriteField(d, kColorControl, value << 4, 0x10);
      break;
    case rs::kAlphaToMaskOffsets:
      WriteField(d, kColorControl, value << 24, 0xFF000000);
      break;
    case rs::kAlphaReference:
      g.ctx.fpscr.disableFlushMode();
      d.Register(kAlphaReference) = FloatWord(float(value) * kByteToUnit);
      MarkDirty(d, kAlphaReference);
      break;

    // Hi-stencil.
    case rs::kHiStencilWriteEnable:
      WriteField(d, kHiStencil, value << 2, 0x4);
      break;
    case rs::kHiStencilEnable:
      WriteField(d, kHiStencil, value << 3, 0x8);
      break;
    case rs::kHiStencilFunction:
      WriteField(d, kHiStencil, value << 5, 0x20);
      break;
    case rs::kHiStencilReference:
      WriteField(d, kHiStencil, value << 8, 0xFF00);
      break;

    // Blending.
    case rs::kBlendEnable: {
      const uint32_t enables = Insert(d.blend_enables, value << 31, kBlendOn);
      d.blend_enables = enables;
      WriteBlendControls(d, BlendControl(d.blend_states, value != 0,
                                         (enables & kSeparateAlpha) != 0));
      break;
    }
    case rs::kSeparateAlphaBlendEnable: {
      const uint32_t enables = Insert(d.blend_enables, value << 30, kSeparateAlpha);
      d.blend_enables = enables;
      WriteBlendControls(d, BlendControl(d.blend_states, (enables & kBlendOn) != 0, value != 0));
      break;
    }
    case rs::kSourceBlend:
      WriteBlendState(d, value, 0x1F, false);
      break;
    case rs::kBlendOperation:
      WriteBlendState(d, value << 5, 0xE0, false);
      break;
    case rs::kDestinationBlend:
      WriteBlendState(d, value << 8, 0x1F00, false);
      break;
    case rs::kSourceBlendAlpha:
      WriteBlendState(d, value << 16, 0x1F0000, true);
      break;
    case rs::kBlendOperationAlpha:
      WriteBlendState(d, value << 21, 0xE00000, true);
      break;
    case rs::kDestinationBlendAlpha:
      WriteBlendState(d, value << 24, 0x1F000000, true);
      break;
    case rs::kBlendFactor:
      // A byte a channel: alpha, red, green, blue from the top.
      g.ctx.fpscr.disableFlushMode();
      d.Register(kBlendGreen) = FloatWord(float((value >> 8) & 0xFF) * kByteToUnit);
      d.Register(kBlendRed) = FloatWord(float((value >> 16) & 0xFF) * kByteToUnit);
      d.Register(kBlendBlue) = FloatWord(float(value & 0xFF) * kByteToUnit);
      d.Register(kBlendAlpha) = FloatWord(float(value >> 24) * kByteToUnit);
      for (uint32_t reg = kBlendRed; reg <= kBlendAlpha; reg++) {
        MarkDirty(d, reg);
      }
      break;

    case rs::kScissorEnable:
      d.scissor_enable = value;
      WriteScissor(d, d.scissor_rect);
      break;
    case rs::kPresentInterval:
      d.present_interval = value;
      break;
    case rs::kPresentImmediateThreshold:
      d.blend_enables = Insert(d.blend_enables, value << 23, 0x3F800000);
      break;
    case 228:
      for (u32_be& word : d.render_state_228) {
        word = value;
      }
      break;

    default:
      if (state >= rs::kColorWriteMask0 && state < rs::kColorWriteMask0 + 16) {
        const uint32_t target = (state - rs::kColorWriteMask0) / 4;
        d.color_write_masks[target] = value;
        WriteColorMask(d, target);
      } else if (state >= rs::kWrapping0 && state < rs::kWrapping0 + 64) {
        // A nibble each, the value ORed in whole (but the top nibble's):
        // 244-272 the first register, 276-304 the second. The library marks
        // the first register's bit for both.
        const uint32_t index = (state - rs::kWrapping0) / 4;
        const uint32_t reg = index < 8 ? kWrapping0 : kWrapping1;
        const uint32_t shift = 4 * (index & 7);
        if (shift == 28) {
          d.Register(reg) = Insert(d.Register(reg), value << 28, 0xF0000000);
        } else {
          d.Register(reg) = (d.Register(reg) & ~(0xFu << shift)) | (value << shift);
        }
        MarkDirty(d, kWrapping0);
      } else if (state >= rs::kHighPrecisionBlend0 && state < rs::kHighPrecisionBlend0 + 16) {
        const uint32_t target = (state - rs::kHighPrecisionBlend0) / 4;
        d.high_precision_blend[target] = value;
        if (const uint32_t surface = d.render_targets[target]; surface != 0) {
          ApplyHighPrecisionBlend(d, target, surface, value);
        }
      }
      // 0-36 do nothing.
      break;
  }
}

// --- Sampler states ---

// The filters' share of fetch constant word 4 after a filter or Z filter
// state: word 3's filter bits, the Z filter byte's choice.
uint32_t FilterWord4(uint32_t word3, uint32_t word4, uint32_t z_filter) {
  uint32_t shifted = word3;
  const uint32_t rotated = std::rotl(word3, 31);
  shifted = Insert(shifted, rotated, 0x0007FFFF);
  shifted = Insert(shifted, rotated, 0x7FF00000);
  const uint32_t filters = (shifted >> 19) & 0xFFF;
  const uint32_t choose = (z_filter >> 2) - 1;
  const uint32_t bits = (filters & choose) + (z_filter & ~choose);
  return (bits & 0x3) | (word4 & ~0x3u);
}

// The mag (`min` false) or min filter state.
void WriteFilter(DeviceObject& d, uint32_t sampler, uint32_t value, bool min) {
  u32_be* words = d.fetch_constants[sampler];
  const uint32_t anisotropy = d.max_anisotropy[sampler];
  const uint32_t table = AnisotropyField(anisotropy);
  const uint32_t word3 = words[3];
  const uint32_t word4 = words[4];
  const uint32_t high = value >> 2;  // the anisotropic choice
  const uint32_t other = (word4 >> (min ? 10 : 11)) & 1;
  const uint32_t new_word4 = Insert(word4, high << (min ? 11 : 10), min ? 0x800 : 0x400);
  const uint32_t aniso = table & ~((other | high) - 1);
  words[4] = new_word4;
  const uint32_t combined = (aniso << (min ? 4 : 6)) | high | value;
  uint32_t new_word3 = word3;
  if (min) {
    new_word3 = Insert(new_word3, std::rotl(combined, 21), 0x00600000);
    new_word3 = Insert(new_word3, std::rotl(combined, 21), 0x0E000000);
  } else {
    new_word3 = Insert(new_word3, std::rotl(combined, 19), 0x00180000);
    new_word3 = Insert(new_word3, std::rotl(combined, 19), 0x0E000000);
  }
  words[3] = new_word3;
  words[4] = FilterWord4(new_word3, new_word4, d.z_filter[sampler]);
  MarkFetchConstant(d, sampler);
}

// A Z filter bit (0 mag, 1 min, 2 separate).
void WriteZFilter(DeviceObject& d, uint32_t sampler, uint32_t bit, uint32_t value) {
  u32_be* words = d.fetch_constants[sampler];
  const uint32_t z_filter = (d.z_filter[sampler] & ~(1u << bit)) | (value << bit);
  words[4] = FilterWord4(words[3], words[4], z_filter);
  d.z_filter[sampler] = uint8_t(z_filter);
  MarkFetchConstant(d, sampler);
}

void WriteSamplerState(Guest& g, DeviceObject& d, uint32_t sampler, uint32_t state,
                       uint32_t value) {
  u32_be* words = d.fetch_constants[sampler];
  const auto field = [&](uint32_t word, uint32_t bits, uint32_t mask) {
    words[word] = Insert(words[word], bits, mask);
    MarkFetchConstant(d, sampler);
  };
  switch (state) {
    case ss::kAddressU:
      field(0, value << 10, 0x1C00);
      break;
    case ss::kAddressV:
      field(0, value << 13, 0xE000);
      break;
    case ss::kAddressW:
      field(0, value << 16, 0x70000);
      break;
    case ss::kBorderColor:
      field(5, value != 0 ? 1 : 0, kBorderColorBits);
      break;
    case ss::kMagFilter:
      WriteFilter(d, sampler, value, false);
      break;
    case ss::kMinFilter:
      WriteFilter(d, sampler, value, true);
      break;
    case ss::kMipFilter:
      field(3, value << 23, 0x01800000);
      break;
    case ss::kMipLodBias: {
      g.ctx.fpscr.disableFlushMode();
      const uint32_t bias = uint32_t(base::TruncateToInt64(AsFloat(value) * kLodBiasScale));
      field(4, bias << 12, 0x003FF000);
      break;
    }
    case ss::kMaxMipLevel:
      if (const uint32_t texture = d.textures[sampler]; texture != 0) {
        const uint32_t levels = (At<TextureHeader>(texture)->fetch[4] >> 2) & 0xF;
        field(4, std::max(levels, value) << 2, 0x3C);
      }
      d.max_mip_level[sampler] = uint8_t(value);
      break;
    case ss::kMinMipLevel:
      if (const uint32_t texture = d.textures[sampler]; texture != 0) {
        const uint32_t levels = (At<TextureHeader>(texture)->fetch[4] >> 6) & 0xF;
        field(4, std::min(levels, value) << 6, 0x3C0);
      }
      d.min_mip_level[sampler] = uint8_t(value);
      break;
    case ss::kMaxAnisotropy:
      if (words[4] & 0xC00) {  // an anisotropic filter
        field(3, AnisotropyField(value) << 25, 0x0E000000);
      }
      d.max_anisotropy[sampler] = uint8_t(value);
      break;
    case ss::kMagFilterZ:
      WriteZFilter(d, sampler, 0, value);
      break;
    case ss::kMinFilterZ:
      WriteZFilter(d, sampler, 1, value);
      break;
    case ss::kSeparateZFilterEnable:
      WriteZFilter(d, sampler, 2, value);
      break;
    case ss::kTrilinearThreshold:
      field(5, value << 3, 0x18);
      break;
    case ss::kAnisotropyBias: {
      g.ctx.fpscr.disableFlushMode();
      const uint32_t bias = uint32_t(base::TruncateToInt64(AsFloat(value) * kAnisotropyBiasScale));
      field(5, bias << 5, 0x1E0);
      break;
    }
    case ss::kHorizontalGradientBias:
      field(4, value << 22, 0x07C00000);
      break;
    case ss::kVerticalGradientBias:
      field(4, value << 27, 0xF8000000);
      break;
    case ss::kWhiteBorderAlpha:
      field(5, value << 2, 0x4);
      break;
    case ss::kPointBorderEnable:
      field(1, (value == 0 ? 1u : 0u) << 11, 0x800);
      break;
    default:
      break;
  }
}

// --- Textures ---

// The GPU's address for a texture's base or mip address word.
uint32_t FetchAddress(uint32_t word, uint32_t mask) {
  return ((((word >> 20) & 0xFFF) + 512) & 0x1000) + (word & mask);
}

void WriteTexture(Guest& g, uint32_t device, uint32_t sampler, uint32_t texture) {
  DeviceObject& d = Object(device);
  const uint32_t old = d.textures[sampler];
  if (texture != 0) {
    const TextureHeader* header = At<TextureHeader>(texture);
    u32_be* words = d.fetch_constants[sampler];
    const uint32_t kept0 = words[0], kept1 = words[1], kept3 = words[3];
    const uint32_t kept4 = words[4], kept5 = words[5];
    words[0] = Insert(header->fetch[0], kept0, 0x003FFC00);
    words[1] = Insert(FetchAddress(header->fetch[1], 0x1FFFFFFF), kept1, 0x00000800);
    words[2] = uint32_t(header->fetch[2]);
    words[3] = Insert(header->fetch[3], kept3, 0x7FF80000);
    uint32_t word4 = Insert(kept4, header->fetch[4], 0x000003FC);
    words[4] = word4;
    words[5] = Insert(FetchAddress(header->fetch[5], 0x1FFFFE00), kept5, 0x000001FF);
    // The mip levels clamped by the max and min mip level states.
    const uint32_t max_mip = std::max((uint32_t(header->fetch[4]) >> 2) & 0xF,
                                      uint32_t(d.max_mip_level[sampler]));
    word4 = Insert(word4, max_mip << 2, 0x3C);
    words[4] = word4;
    const uint32_t min_mip = std::min((uint32_t(header->fetch[4]) >> 6) & 0xF,
                                      uint32_t(d.min_mip_level[sampler]));
    words[4] = Insert(word4, min_mip << 6, 0x3C0);
    MarkFetchConstant(d, sampler);
  }
  d.textures[sampler] = texture;
  LetGo(g, device, old);
}

// --- Shaders ---

// What a shader object says it uses (its info at +592 for a vertex shader,
// +56 for a pixel shader): the offset from the info to its constants block.
struct ShaderConstantsInfo {
  uint8_t unknown_0[12];
  u32_be block_offset;  // 0: none
};
GUEST_OFFSET(ShaderConstantsInfo, block_offset, 12);

// The block: the float constants it uses (a bit for four registers), whether
// it uses bool or loop constants, then the fetch constant patches.
struct ShaderConstantsBlock {
  u64_be float_constants;
  u64_be other_constants;
  u32_be patch_bytes;
  u32_be unknown_20;
};
GUEST_SIZE(ShaderConstantsBlock, 24);

// A fetch constant patch: `count` words at `offset` bytes into the fetch
// constants (then the words copied); in the second list a mask and a value a
// word, the count two a word.
struct FetchConstantPatch {
  guest::u16_be offset;
  guest::u16_be count;
};
struct MaskedWord {
  u32_be mask;
  u32_be value;
};

// The fetch constants a shader patches (copied words until an entry of none,
// then masked words until another), and the constants it uses marked.
void ApplyShaderFetchConstants(Guest& g, DeviceObject& d, uint32_t info,
                               u64_be& constants_dirty) {
  const uint32_t offset = At<ShaderConstantsInfo>(info)->block_offset;
  if (offset == 0) {
    return;
  }
  const ShaderConstantsBlock* block = At<ShaderConstantsBlock>(info + offset);
  constants_dirty |= uint64_t(block->float_constants);
  if (uint64_t(block->other_constants) != 0) {
    d.shader_state_dirty |= kConstantsBit;
  }
  uint32_t at = guest::AddressOf(block + 1);
  const uint32_t end = at + block->patch_bytes;
  const uint32_t fetch_base = guest::AddressOf(&d.fetch_constants[0][0]);
  while (at < end) {
    const FetchConstantPatch* patch = At<FetchConstantPatch>(at);
    const uint32_t count = patch->count;
    const uint32_t to = fetch_base + patch->offset;
    at += uint32_t(sizeof(FetchConstantPatch));
    if (count == 0) {
      break;
    }
    g.Call(sub_8258CB90, to, at, count * 4);  // memcpy
    at += count * 4;
  }
  while (at < end) {
    const FetchConstantPatch* patch = At<FetchConstantPatch>(at);
    uint32_t count = patch->count;
    u32_be* to = At<u32_be>(fetch_base + patch->offset);
    const MaskedWord* word = At<MaskedWord>(at + uint32_t(sizeof(FetchConstantPatch)));
    if (count == 0) {
      return;
    }
    do {
      *to = (*to & word->mask) | word->value;
      to++;
      word++;
      count = (count - 2) & 0xFFFF;
    } while (count != 0);
    at = guest::AddressOf(word);
  }
}

void WriteVertexShader(Guest& g, uint32_t device, uint32_t shader) {
  DeviceObject& d = Object(device);
  d.pending_vertex_shader = shader;
  if (shader != 0) {
    AddRef(At<ResourceHeader>(shader));
  }
  if (const uint32_t old = d.vertex_shader; old != 0) {
    Release(g, At<ResourceHeader>(old));
  }
  d.flags_10929 = uint8_t(d.flags_10929 & ~1);
  d.vertex_shader = shader;
  MarkOther(d, other_state::kVertexShader | other_state::kVertexFetch);
  if (shader != 0) {
    ApplyShaderFetchConstants(g, d, shader + 592, d.vertex_constants_dirty);
  }
}

void WritePixelShader(Guest& g, uint32_t device, uint32_t shader) {
  DeviceObject& d = Object(device);
  d.pixel_shader = shader;
  MarkOther(d, other_state::kPixelShader | other_state::kDepthSurface);
  if (shader != 0) {
    ApplyShaderFetchConstants(g, d, shader + 56, d.pixel_constants_dirty);
  }
}

// --- Constants ---

// The constants' dirty bits: one for each four registers, from the top.
uint64_t ConstantGroups(uint32_t first, uint32_t count) {
  const uint32_t first_group = first >> 2, last_group = (first + count - 1) >> 2;
  return ShiftRight64(ShiftRightSigned64(kTopBit, last_group - first_group), first_group);
}

// The library answers with --native_device off and, under the device's
// compare, with --device_compare.
bool LibraryAnswers() { return !SBX_GET(native_device) || SBX_GET(device_compare); }

}  // namespace

// --- The calls ---
//
// With --native_device off or --device_compare on, each goes to the
// library's entry point (state_hooks.cpp), which runs the library's code
// (and with the compare tells the device).

void SetRenderState(Guest& g, uint32_t device, uint32_t state, uint32_t value) {
  if (LibraryAnswers()) {
    // The device's setter table (the library's, filled at start-up).
    g.CallAddress(Object(device).render_state_setters[state / 4], device, value);
    return;
  }
  WriteRenderState(g, Object(device), state, value);
  device::SetRenderState(state, value);
}

void SetSamplerState(Guest& g, uint32_t device, uint32_t sampler, uint32_t state,
                     uint32_t value) {
  if (LibraryAnswers()) {
    g.CallAddress(Object(device).sampler_state_setters[state / 4], device, sampler, value);
    return;
  }
  WriteSamplerState(g, Object(device), sampler, state, value);
  device::SetSamplerState(g.base, sampler, state, value);
}

uint32_t ViewportEnable(Guest& g, uint32_t device) {
  if (LibraryAnswers()) {
    return g.Call(sub_8229FAE0, device);
  }
  return Object(device).Register(kViewportTransform) & 1;
}

void SetBlendControl(Guest& g, uint32_t device, uint32_t target, uint32_t value) {
  if (LibraryAnswers()) {
    g.Call(sub_822A1210, device, target, value);
    return;
  }
  DeviceObject& d = Object(device);
  const uint32_t reg = target == 0 ? kBlendControl0 : kBlendControl1 + target - 1;
  d.Register(reg) = value;
  MarkDirty(d, reg);
  MarkOther(d, other_state::kDepthSurface);
  device::SetBlendControl(target, value);
}

void SetTexture(Guest& g, uint32_t device, uint32_t sampler, uint32_t texture) {
  if (LibraryAnswers()) {
    g.Call(sub_822A35F0, device, sampler, texture);
    return;
  }
  WriteTexture(g, device, sampler, texture);
  device::SetTexture(g.base, sampler, texture);
}

void SetVertexShader(Guest& g, uint32_t device, uint32_t shader) {
  if (LibraryAnswers()) {
    g.Call(sub_822A5F00, device, shader);
    return;
  }
  WriteVertexShader(g, device, shader);
  device::SetVertexShader(shader);
}

void SetPixelShader(Guest& g, uint32_t device, uint32_t shader) {
  if (LibraryAnswers()) {
    g.Call(sub_822A5BB8, device, shader);
    return;
  }
  WritePixelShader(g, device, shader);
  device::SetPixelShader(shader);
}

void SetVertexDeclaration(Guest& g, uint32_t device, uint32_t declaration) {
  if (LibraryAnswers()) {
    g.Call(sub_822A5F08, device, declaration);
    return;
  }
  DeviceObject& d = Object(device);
  d.vertex_declaration = declaration;
  MarkOther(d, other_state::kVertexShader | other_state::kVertexFetch);
  device::SetVertexDeclaration(declaration);
}

void SetStreamSource(Guest& g, uint32_t device, uint32_t stream, uint32_t buffer,
                     uint32_t offset, uint32_t stride) {
  if (LibraryAnswers()) {
    g.Call(sub_822A0DE8, device, stream, buffer, offset, stride);
    return;
  }
  DeviceObject& d = Object(device);
  if (buffer != 0) {
    MarkOther(d, other_state::kVertexFetch);
  }
  DeviceStream& slot = d.streams[stream];
  LetGo(g, device, slot.buffer);
  slot.buffer = buffer;
  slot.offset = offset;
  d.stream_strides[stream] = uint8_t(stride >> 2);
  device::SetStreamSource(stream, buffer, offset, stride);
}

void SetIndices(Guest& g, uint32_t device, uint32_t index_buffer) {
  if (LibraryAnswers()) {
    g.Call(sub_822A0F10, device, index_buffer);
    return;
  }
  DeviceObject& d = Object(device);
  LetGo(g, device, d.index_buffer);
  d.index_buffer = index_buffer;
  device::SetIndices(index_buffer);
}

void SetFloatConstants(Guest& g, uint32_t device, Stage stage, uint32_t first, uint32_t data,
                       uint32_t count) {
  const uint32_t s = uint32_t(stage);
  if (LibraryAnswers()) {
    g.Call(s == 0 ? sub_822A5728 : sub_822A5870, device, first, data, count);
    return;
  }
  DeviceObject& d = Object(device);
  std::memcpy(&d.float_constants[s][first][0], At<uint8_t>(data), size_t(count) * 16);
  (s == 0 ? d.vertex_constants_dirty : d.pixel_constants_dirty) |= ConstantGroups(first, count);
  device::SetFloatConstants(stage, first, At<uint8_t>(data), count);
}

void SetIntConstants(Guest& g, uint32_t device, Stage stage, uint32_t first, uint32_t data,
                     uint32_t count) {
  const uint32_t s = uint32_t(stage);
  if (LibraryAnswers()) {
    g.Call(s == 0 ? sub_822A5A68 : sub_822A5AB8, device, first, data, count);
    return;
  }
  DeviceObject& d = Object(device);
  // x, y and z a byte each (their low bytes), x lowest.
  u32_be* to = &d.loop_constants[s][first];
  const uint8_t* from = At<uint8_t>(data);
  uint32_t left = count;
  do {
    *to++ = uint32_t(from[11]) << 16 | uint32_t(from[7]) << 8 | from[3];
    from += 16;
  } while (--left != 0);
  d.shader_state_dirty |= kConstantsBit;
  device::SetIntConstants(stage, first, At<uint8_t>(data), count);
}

void SetBoolConstants(Guest& g, uint32_t device, Stage stage, uint32_t first, uint32_t data,
                      uint32_t count) {
  const uint32_t s = uint32_t(stage);
  if (LibraryAnswers()) {
    g.Call(s == 0 ? sub_822A59B8 : sub_822A5A10, device, first, data, count);
    return;
  }
  DeviceObject& d = Object(device);
  u32_be* words = &d.bool_constants[s][0];
  uint32_t at = data, index = first, left = count;
  do {
    const uint32_t bit = *At<u32_be>(at) & 1;
    u32_be& word = words[index >> 5];
    word = Insert(word, bit << (index & 31), 1u << (index & 31));
    at += 4;
    index++;
  } while (--left != 0);
  d.shader_state_dirty |= kConstantsBit;
  device::SetBoolConstants(stage, first, At<uint8_t>(data), count);
}

void SetRenderTarget(Guest& g, uint32_t device, uint32_t index, uint32_t surface) {
  if (LibraryAnswers()) {
    g.Call(sub_822A1928, device, index, surface);
    return;
  }
  g.ctx.fpscr.disableFlushMode();
  WriteRenderTarget(Object(device), index, surface);
  device::SetRenderTarget(index, surface);
}

void SetDepthStencil(Guest& g, uint32_t device, uint32_t surface) {
  if (LibraryAnswers()) {
    g.Call(sub_822A1710, device, surface);
    return;
  }
  g.ctx.fpscr.disableFlushMode();
  WriteDepthStencil(Object(device), surface);
  device::SetDepthStencil(surface);
}

void SetViewport(Guest& g, uint32_t device, uint32_t viewport) {
  if (LibraryAnswers()) {
    g.Call(sub_822A0B78, device, viewport);
    return;
  }
  const DeviceViewport* given = At<DeviceViewport>(viewport);
  g.ctx.fpscr.disableFlushMode();
  WriteViewport(Object(device), *given);
  device::SetViewport(g.base, {given->x, given->y, given->width, given->height, given->min_z,
                               given->max_z});
}

void GetViewport(Guest& g, uint32_t device, uint32_t out) {
  if (LibraryAnswers()) {
    g.Call(sub_822A0DD0, device, out);
    return;
  }
  g.Call(sub_8258CB90, out, guest::AddressOf(&Object(device).viewport),
         uint32_t(sizeof(DeviceViewport)));  // memcpy
}

uint32_t GetRenderTarget(Guest& g, uint32_t device, uint32_t index) {
  if (LibraryAnswers()) {
    return g.Call(sub_822A0FA0, device, index);
  }
  const uint32_t surface = Object(device).render_targets[index];
  if (surface != 0) {
    AddRef(At<ResourceHeader>(surface));
  }
  return surface;
}

uint32_t GetDepthStencil(Guest& g, uint32_t device) {
  if (LibraryAnswers()) {
    return g.Call(sub_822A0FE8, device);
  }
  const uint32_t surface = Object(device).depth_stencil;
  if (surface != 0) {
    AddRef(At<ResourceHeader>(surface));
  }
  return surface;
}

void SetScissorEnable(Guest& g, uint32_t device, uint32_t enable) {
  SetRenderState(g, device, rs::kScissorEnable, enable);
}

void SetScissorRect(Guest& g, uint32_t device, uint32_t rect) {
  if (LibraryAnswers()) {
    g.Call(sub_822A0AB0, device, rect);
    return;
  }
  const DeviceRect* given = At<DeviceRect>(rect);
  WriteScissor(Object(device), *given);
  device::SetScissorRect({given->left, given->top, given->right, given->bottom});
}

}  // namespace calls
}  // namespace renderer::device
