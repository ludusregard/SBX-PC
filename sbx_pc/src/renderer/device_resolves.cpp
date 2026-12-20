// renderer::device's resolves, clears and tiling (device_resolves.h): what the
// library's Resolve, Clear, BeginTiling and EndTiling write outside their GPU
// commands, written as the library writes it.

#include "renderer/device_resolves.h"

#include "base/float_convert.h"
#include "base/integer_ops.h"
#include "renderer/buffers.h"
#include "renderer/device_calls.h"
#include "renderer/device_draws.h"
#include "renderer/device_link.h"
#include "renderer/device_object.h"
#include "renderer/device_resources.h"
#include "renderer/gpu_link.h"
#include "renderer/replay_hooks.h"
#include "renderer/state.h"

#include "game/threads.h"
#include "renderer/draw_packets.h"

#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <cstring>

namespace renderer::device {
namespace calls {
namespace {

using guest::AddressOf;
using guest::At;
using guest::f32_be;
using guest::i32_be;
using guest::StackFrame;

// The register words these write or read.
constexpr uint32_t kColorInfo0 = 0x2001;     // render target 0's info (bits 16-19 its format)
constexpr uint32_t kDepthInfo = 0x2002;      // bit 16: a float depth format
constexpr uint32_t kHiZControl = 0x2203;     // bits 8-15 a stencil value, bit 5
constexpr uint32_t kOutputMode = 0x2208;     // bits 0-2
constexpr uint32_t kDepthOnlyMode = 5;
constexpr uint32_t kPixelCenter = 0x2302;    // bit 0: pixel centers at whole coordinates
constexpr uint32_t kCopyControl = 0x2318;
constexpr uint32_t kCopyDestBase = 0x2319;
constexpr uint32_t kCopyDestPitch = 0x231A;
constexpr uint32_t kCopyDestInfo = 0x231B;
constexpr uint32_t kDepthClear = 0x231C;
constexpr uint32_t kDepthStencilClear = 0x231D;
constexpr uint32_t kColorClear = 0x231E;
constexpr uint32_t kColorClearHigh = 0x231F;
constexpr uint32_t kCopySlicePitch = 0x2323;

// Fetch constant 0 (the clears' and resolves' vertices) in the shader state mask.
constexpr uint64_t kFetchConstant0 = 1ull << 63;

// The library's texture format table (two bytes a format: the surface color
// format in bits 8-11, the bits a texel in 0-7), and the color format to
// texture format table (a byte a color format).
constexpr uint32_t kTextureFormats = 0x82013188;
constexpr uint32_t kColorToTextureFormat = 0x82013CF0;
// The color formats' bits a channel (color, alpha), a byte each.
constexpr uint32_t kChannelBits = 0x82013D70;
constexpr uint32_t kAlphaBits = 0x82013D74;
// The tiles' viewport and scissor rectangle (as large as can be).
constexpr uint32_t kWholeViewport = 0x82013320;
constexpr uint32_t kWholeScissor = 0x82013338;
// EndTiling's interrupt runs this (the GPU link's deferred kick worker).
constexpr uint32_t kTilingWorkerCallback = 0x822B1748;

// Tiling list records (only the GPU link reads them).
constexpr uint32_t kTilingBeginMark = 0x86000000;
constexpr uint32_t kTilingEndMark = 0x87000000;
constexpr uint32_t kTilingBeginRecordBytes = 248;  // the predicated list's address, the count, 15 rects
constexpr uint32_t kMaxTiles = 15;

constexpr uint32_t kOutOfMemory = 0x8007000E;

DeviceObject& Device(uint32_t device) { return *At<DeviceObject>(device); }

// An object at a guest address as the library reads it (no address check).
template <typename T>
T& Object(uint32_t address) {
  return *reinterpret_cast<T*>(guest::Host(address));
}

float AsFloat(uint32_t bits) { return std::bit_cast<float>(bits); }
uint32_t FloatBits(float value) { return std::bit_cast<uint32_t>(value); }

using base::ShiftLeft;
using base::ShiftRight;

// A vector lane to an integer: toward zero, saturated, NaN to 0.
int32_t ToInteger32Saturated(float value) {
  if (std::isnan(value)) {
    return 0;
  }
  if (value >= 2147483648.0f) {
    return INT32_MAX;
  }
  if (value < -2147483648.0f) {
    return INT32_MIN;
  }
  return int32_t(value);
}
// Rounds half to even (a vector lane's), NaN kept.
float RoundHalfEven(float value) {
  if (std::isnan(value) || std::isinf(value) || std::fabs(value) >= 8388608.0f) {
    return value;
  }
  float whole = std::floor(value);
  const float fraction = value - whole;
  if (fraction > 0.5f || (fraction == 0.5f && std::fmod(whole, 2.0f) != 0.0f)) {
    whole += 1.0f;
  }
  return whole == 0.0f ? std::copysign(0.0f, value) : whole;
}
// A lane's max and min as the library's vector code takes them: the second
// operand when either is NaN.
float LaneMax(float a, float b) { return a > b ? a : b; }
float LaneMin(float a, float b) { return a < b ? a : b; }

// A float to half (a vector pack's): too large or NaN gives 0x7FFF, small
// values shift into denormals, the sign kept.
uint16_t ToHalf(uint32_t bits) {
  const float magnitude = AsFloat(bits & 0x7FFFFFFF);
  const uint32_t exponent =
      (std::isnan(magnitude) || magnitude > 65504.0f) ? 0xFF : (bits & 0x7F800000) >> 23;
  uint32_t half;
  if (exponent == 0xFF) {
    half = 0x7FFF;
  } else {
    const uint32_t mantissa = (bits & 0x7FE000) >> 13;
    if (exponent > 0x70) {
      half = ((exponent - 0x70) << 10) + mantissa;
    } else if (0x71 - exponent > 31) {
      half = 0;
    } else {
      half = (0x400 + mantissa) >> (0x71 - exponent);
    }
  }
  return uint16_t(half | ((bits & 0x80000000) >> 16));
}

using game::kernel::GraphicsMonitorRoutine;

// --- Sending registers and the clears' and resolves' state ---

}  // namespace

void MarkClearState(DeviceObject& d) {
  MarkDirty(d, 0x2100);
  MarkDirty(d, 0x2101);
  MarkDirty(d, 0x2204);
  MarkDirty(d, 0x2205);
  MarkDirty(d, 0x2206);
  MarkDirty(d, 0x2312);
}

namespace {

// The registers and shaders a clear's or resolve's own draw replaces.
void MarkDrawState(DeviceObject& d) {
  MarkDirty(d, kOutputMode);
  d.other_state_dirty |= other_state::kVertexShader;
}

// --- Clear ---

// The clear color's ARGB as four floats (red, green, blue, alpha), as the
// library's vector code makes them: each byte as 1 + byte / 2^23, then
// -(x * c - c) for the image's constant.
constexpr uint32_t kColorUnpack = 0xC7008081;  // -32896.504
void UnpackColor(Guest& g, uint32_t color, u32_be out[4]) {
  g.ctx.fpscr.enableFlushMode();
  const uint32_t bytes[4] = {(color >> 16) & 0xFF, (color >> 8) & 0xFF, color & 0xFF,
                             color >> 24};
  const float c = AsFloat(kColorUnpack);
  for (uint32_t i = 0; i < 4; i++) {
    float value = AsFloat(0x3F800000 | bytes[i]) * c;
    value = value - c;
    out[i] = FloatBits(value) ^ 0x80000000;
  }
}

// The size of the surface (its width and height).
void SurfaceSize(uint32_t surface, int32_t& width, int32_t& height) {
  const uint32_t size = Object<SurfaceHeader>(surface).size;
  width = int32_t(((size >> 18) & 0x3FFF) + 1);
  height = int32_t(((size >> 3) & 0x7FFF) + 1);
}

// Room in the GPU link's ring for a clear's or resolve's vertices (0 when
// there's none).
uint32_t VertexRoom(Guest& g, uint32_t device, uint32_t words) {
  return link::Room(g, device, words, 4);
}

// The offset the vertices' coordinates take: half a pixel, unless the pixel
// centers are whole.
float PixelOffset(DeviceObject& d) {
  return (d.Register(kPixelCenter) & 1) != 0 ? 0.0f : 0.5f;
}

// One rectangle: clamped to the viewport (and the scissor rectangle when
// on), the waiting registers sent, then a draw for each target cleared (a
// depth-only one when no color target is): its vertices into the ring.
void ClearRect(Guest& g, uint32_t device, uint32_t flags, const DeviceRect* rect,
               const u32_be* color, double z, uint32_t stencil) {
  DeviceObject& d = Device(device);
  DeviceRect whole;
  if (rect == nullptr) {
    uint32_t surface = d.render_targets[0];
    if (surface == 0) {
      surface = d.depth_stencil;
    }
    int32_t width, height;
    SurfaceSize(surface, width, height);
    if (TargetsAreTiling(d)) {
      width = int32_t(uint32_t(d.tiling_width));
      height = int32_t(uint32_t(d.tiling_height));
    }
    whole.left = 0;
    whole.top = 0;
    whole.right = width;
    whole.bottom = height;
    rect = &whole;
  }
  const u32_be no_color[4] = {};
  if (color == nullptr) {
    color = no_color;
  }
  if (d.depth_stencil == 0) {
    flags &= ~(clear_flags::kDepth | clear_flags::kStencil);
    if (flags == 0) {
      return;
    }
  }
  const int32_t viewport_x = int32_t(uint32_t(d.viewport.x));
  const int32_t viewport_y = int32_t(uint32_t(d.viewport.y));
  int32_t left = std::max(int32_t(rect->left), viewport_x);
  int32_t top = std::max(int32_t(rect->top), viewport_y);
  int32_t right = std::min(int32_t(rect->right), int32_t(uint32_t(d.viewport.width) + viewport_x));
  int32_t bottom =
      std::min(int32_t(rect->bottom), int32_t(uint32_t(d.viewport.height) + viewport_y));
  if (int32_t(uint32_t(d.scissor_enable)) != 0) {
    left = std::max(left, int32_t(d.scissor_rect.left));
    top = std::max(top, int32_t(d.scissor_rect.top));
    right = std::min(right, int32_t(d.scissor_rect.right));
    bottom = std::min(bottom, int32_t(d.scissor_rect.bottom));
  }
  if (right <= left || bottom <= top) {
    return;
  }
  SendRegisters(d);
  MarkClearState(d);
  if ((flags & clear_flags::kStencil) != 0) {
    MarkDirty(d, 0x210D);  // the stencil reference
  }
  MarkDirty(d, kOutputMode);
  d.other_state_dirty |= other_state::kVertexShader | other_state::kPixelShader;
  d.shader_state_dirty |= kFetchConstant0;
  MarkDirty(d, 0x2200);
  MarkDirty(d, kHiZControl);
  g.ctx.fpscr.disableFlushMode();
  const float offset = PixelOffset(d);

  // The targets: each color target asked for that is bound, or the depth
  // surface alone (-1).
  int32_t targets[4];
  uint32_t target_count = 0;
  if ((flags & clear_flags::kTargets) == 0) {
    targets[target_count++] = -1;
  } else {
    for (uint32_t i = 0; i < 4; i++) {
      if ((flags & (1u << i)) != 0 && d.render_targets[i] != 0) {
        targets[target_count++] = int32_t(i);
      }
    }
  }
  for (uint32_t t = 0; t < target_count; t++) {
    if (targets[t] == -1 && (d.Register(kOutputMode) & 7) != kDepthOnlyMode) {
      SetDepthOnlyMode(d);
    }
    // Three vertices: x, y, z and the color.
    const uint32_t room = VertexRoom(g, device, 21);
    if (room == 0) {
      return;
    }
    g.ctx.fpscr.disableFlushMode();
    f32_be* vertex = At<f32_be>(room);
    u32_be* words = At<u32_be>(room);
    const float x0 = float(left) - offset, y0 = float(top) - offset;
    const float x1 = float(right) - offset, y1 = float(bottom) - offset;
    const float depth = float(z);
    const float corners[3][2] = {{x0, y0}, {x1, y0}, {x1, y1}};
    for (uint32_t v = 0; v < 3; v++) {
      vertex[7 * v] = corners[v][0];
      vertex[7 * v + 1] = corners[v][1];
      vertex[7 * v + 2] = depth;
      for (uint32_t c = 0; c < 4; c++) {
        words[7 * v + 3 + c] = uint32_t(color[c]);
      }
    }
    if (targets[t] != -1) {
      MarkDirty(d, 0x2104);
      MarkDirty(d, 0x2202);
      MarkDirty(d, 0x2201);
      MarkDirty(d, kColorInfo0);
    }
  }
  d.flags_10929 |= device_flags_10929::kHiZOff;
  d.other_state_dirty |= other_state::kDepthSurface;
}

// --- Resolve's clear values ---

// A linear color channel to gamma (the library's piecewise curve).
float ToGamma(float value) {
  const float kStep = AsFloat(0x3B808081);  // 1 / 255
  if (AsFloat(0x3D802008) > value) {
    return std::trunc(value * 1023.0f) * kStep;
  }
  float scaled;
  float base;
  if (AsFloat(0x3E002008) > value) {
    scaled = std::trunc(value * 511.5f);
    base = AsFloat(0x3E008081);
  } else if (AsFloat(0x3F002008) > value) {
    scaled = std::trunc(value * 255.75f);
    base = AsFloat(0x3E808081);
  } else {
    scaled = std::trunc(value * 127.875f);
    base = AsFloat(0x3F008081);
  }
  const float step = scaled * kStep;
  return step + base;
}

// The color packed in a surface color format (0-7, 10, 12, 14, 15): one or
// two words. Formats with no packing give 0.
void PackColor(Guest& g, uint32_t format, const uint32_t color_bits[4], uint32_t& first,
               uint32_t& second) {
  float color[4];
  for (uint32_t c = 0; c < 4; c++) {
    color[c] = AsFloat(color_bits[c]);
  }
  first = second = 0;
  switch (format) {
    case 1:  // 8:8:8:8 gamma
      g.ctx.fpscr.enableFlushMode();
      for (uint32_t c = 0; c < 3; c++) {
        color[c] = ToGamma(color[c]);
      }
      [[fallthrough]];
    case 0:   // 8:8:8:8
    case 2:   // 2:10:10:10
    case 10: {  // 2:10:10:10 as 10:10:10:10
      const uint32_t table_format = format == 10 ? 2 : format;
      const uint32_t alpha_bits = Object<uint8_t>(kAlphaBits + table_format);
      const uint32_t channel_bits = Object<uint8_t>(kChannelBits + table_format);
      g.ctx.fpscr.disableFlushMode();
      const float alpha_max = float(int32_t(ShiftLeft(1, alpha_bits))) - 1.0f;
      const float channel_max = float(int32_t(ShiftLeft(1, channel_bits))) - 1.0f;
      const float scale[4] = {channel_max, channel_max, channel_max, alpha_max};
      g.ctx.fpscr.enableFlushMode();
      int32_t channels[4];
      for (uint32_t c = 0; c < 4; c++) {
        float value = color[c] * scale[c];
        value = LaneMax(0.0f, value);
        value = LaneMin(scale[c], value);
        channels[c] = ToInteger32Saturated(RoundHalfEven(value));
      }
      first = ShiftLeft(uint32_t(channels[3]), channel_bits * 3) |
              ShiftLeft(uint32_t(channels[2]), channel_bits * 2) |
              ShiftLeft(uint32_t(channels[1]), channel_bits) | uint32_t(channels[0]);
      second = first;
      return;
    }
    case 4:   // 16:16 (fixed, -32 to 32)
    case 5: {  // 16:16:16:16
      g.ctx.fpscr.enableFlushMode();
      uint32_t channels[4];
      for (uint32_t c = 0; c < 4; c++) {
        float value = color[c] * 0.03125f;
        value = LaneMax(-1.0f, value);
        value = LaneMin(1.0f, value);
        value = value * 32767.0f;
        value = value + 32768.0f;
        channels[c] = uint32_t(ToInteger32Saturated(RoundHalfEven(value))) ^ 0x8000;
      }
      second = (channels[1] << 16) | channels[0];
      first = format == 5 ? (channels[3] << 16) | channels[2] : second;
      return;
    }
    case 6:  // 16:16 float
      g.ctx.fpscr.enableFlushMode();
      first = second = (uint32_t(ToHalf(color_bits[1])) << 16) | ToHalf(color_bits[0]);
      return;
    case 7:  // 16:16:16:16 float
      g.ctx.fpscr.enableFlushMode();
      second = (uint32_t(ToHalf(color_bits[1])) << 16) | ToHalf(color_bits[0]);
      first = (uint32_t(ToHalf(color_bits[3])) << 16) | ToHalf(color_bits[2]);
      return;
    case 3:    // 2:10:10:10 float
    case 12: {  // as 16:16:16:16
      // Each channel as a 7e3 float: its float of x * 2^-124 rounded to 16
      // bits of fraction; 1023 (negative) or 511 when it doesn't fit.
      uint32_t channels[4];
      for (uint32_t c = 0; c < 4; c++) {
        g.ctx.fpscr.disableFlushMode();
        // The C runtime's ldexp: exact in double (no float is small enough to
        // leave double's range at 2^-124).
        const double scaled = std::ldexp(double(color[c]), -124);
        uint32_t bits = FloatBits(float(scaled)) + 0x8000;
        if ((bits & 0x7C000000) != 0) {
          bits = AsFloat(bits) < 0.0f ? 1023 : 511;
        } else {
          bits = (bits >> 16) & 0x3FF;
        }
        channels[c] = bits;
      }
      uint32_t word = (channels[3] << 10) | channels[2];
      word = (word << 10) | channels[1];
      first = second = (word << 10) | channels[0];
      return;
    }
    case 14:  // 32 float
      first = second = color_bits[0];
      return;
    case 15:  // 32:32 float
      second = color_bits[0];
      first = color_bits[1];
      return;
    default:
      // The library leaves the first word as its stack held it (no format
      // the game resolves to).
      return;
  }
}

// The color clear value (registers 0x231E-0x231F) in the format of render
// target `target`, or of the texture format `clear_formats` names.
void WriteColorClear(Guest& g, DeviceObject& d, uint32_t clear_formats, uint32_t target,
                     const uint32_t color[4]) {
  const uint32_t info = target == 0 ? uint32_t(d.Register(kColorInfo0))
                                    : uint32_t(d.registers_2000[2 + target]);
  const uint32_t color_format = (info >> 16) & 0xF;
  uint32_t first, second;
  if (clear_formats == 0) {
    PackColor(g, color_format, color, first, second);
  } else {
    // The texture format the surface's color format stands for, its bits a
    // texel against the clear format's.
    const uint32_t surface_format = Object<uint8_t>(kColorToTextureFormat + color_format);
    const uint32_t surface_bits = Object<uint8_t>(kTextureFormats + 2 * surface_format + 1);
    uint32_t texture_format = Object<u32_be>(clear_formats) & 0x3F;
    if (texture_format == 54) {
      texture_format = 7;
    }
    const uint32_t entry = Object<guest::u16_be>(kTextureFormats + 2 * texture_format);
    PackColor(g, (entry >> 8) & 0xF, color, first, second);
    if (surface_bits > (entry & 0xFF)) {
      second = first;
    }
  }
  d.Register(kColorClear) = first;
  d.Register(kColorClearHigh) = second;
  MarkDirty(d, kColorClear);
  MarkDirty(d, kColorClearHigh);
}

// A depth as a 24-bit float (20 bits of fraction) for a float depth surface,
// shifted over the stencil's byte.
uint32_t FloatDepthWord(Guest& g, double z, uint32_t stencil) {
  g.ctx.fpscr.disableFlushMode();
  const uint32_t bits = FloatBits(float(z));
  uint32_t value = 0;
  if ((bits & 0x80000000) == 0) {
    const uint32_t exponent = (bits >> 23) & 0x1FF;
    if (exponent >= 113) {
      value = ((bits & 0x07800000) | (bits + 4)) >> 3;
    } else {
      const uint32_t shift = 113 - (exponent & 0xFF);
      const uint32_t rounded = (ShiftLeft(1, shift - 1) + (bits & 0x7FFFFF)) | 0x800000;
      value = ShiftRight(rounded, shift);
    }
  }
  return (value << 8) | (stencil & 0xFF);
}

// The depth and stencil clear values (registers 0x231C-0x231D) in the depth
// surface's format, or the texture format `clear_formats` names (its third
// word).
void WriteDepthClear(Guest& g, DeviceObject& d, uint32_t clear_formats, double z,
                     uint32_t stencil) {
  bool float_depth;
  if (clear_formats == 0) {
    float_depth = (d.Register(kDepthInfo) & 0x10000) != 0;
  } else {
    const uint32_t texture_format = Object<u32_be>(clear_formats + 8) & 0x3F;
    float_depth = (Object<guest::u16_be>(kTextureFormats + 2 * texture_format) & 0xF00) != 0;
  }
  uint32_t depth_stencil, depth;
  if (float_depth) {
    depth_stencil = FloatDepthWord(g, z, stencil);
    depth = (depth_stencil >> 21) & 0x7FF;
  } else {
    g.ctx.fpscr.disableFlushMode();
    const double fixed24 = double(float(z * double(AsFloat(0x4B7FFFFF))));  // 16777215
    const double fixed11 = double(float(z * double(AsFloat(0x44FFE000))));  // 2047
    depth_stencil = (uint32_t(base::TruncateToInt64(fixed24)) << 8) | stencil;
    depth = uint32_t(base::TruncateToInt64(fixed11));
  }
  const uint32_t hi_z = d.Register(kHiZControl);
  uint32_t bits = stencil != ((hi_z >> 8) & 0xFF) ? 0x800 : 0;
  bits ^= ((~hi_z >> 5) & 1) << 11;
  d.Register(kDepthStencilClear) = depth_stencil;
  d.Register(kDepthClear) = depth | bits;
  MarkDirty(d, kDepthClear);
  MarkDirty(d, kDepthStencilClear);
}

// --- Resolve ---

// The destination's info as the copy registers take it.
struct ResolveDestination {
  uint32_t width = 0, height = 0;
  uint32_t address = 0;
  uint32_t pitch = 0;        // in texels
  uint32_t texel_bytes = 0;  // the format's bits a texel / 8
};

// The surface color format of a texture format the copy writes (the
// library's mapping of its own formats).
uint32_t CopyFormat(uint32_t format) {
  switch (format) {
    case 54: return 7;
    case 55: return 16;
    case 56: return 17;
    case 27: return 30;
    case 28: return 31;
    case 29: return 32;
    case 22:
    case 23: return 6;
    default: return format;
  }
}

// Formats the copy writes without an endian swap of its own.
bool CopyKeepsEndian(uint32_t format) {
  switch (format) {
    case 30: case 31: case 32: case 36: case 37: case 38: case 57: case 63:
      return true;
    default:
      return false;
  }
}

// The resource the GPU is done with: it gets the current fence (also as its
// read fence), or with none, goes on the pending list (marked as written)
// when its flags share a bit with the pending mask.
void LetGoWritten(Guest& g, uint32_t device, uint32_t resource) {
  DeviceObject& d = Device(device);
  ResourceHeader& header = Object<ResourceHeader>(resource);
  header.fence = uint32_t(d.current_fence);
  if (d.current_fence != 0) {
    header.read_fence = uint32_t(d.current_fence);
    return;
  }
  if ((d.pending_mask & header.flags) == 0) {
    return;
  }
  uint32_t entry = d.pending_write;
  if (entry >= d.pending_end) {
    entry = link::NextPendingBlock(g, device);  // a new block for the list
  }
  u32_be* words = At<u32_be>(entry);
  words[1] = 0xFFFFFFFF;
  words[0] = (words[0] & 0xC0000000) | 0x40000000 | ((resource >> 2) & 0x3FFFFFFF);
  d.pending_write = entry + 8;
}

}  // namespace

// --- Sending registers ---

void SendRegisters(DeviceObject& d) {
  uint64_t shader = d.shader_state_dirty;
  if (shader != 0) {
    d.sent_shader_state |= shader;
    // The surface registers 0x2000-0x200F.
    if ((shader & 0x3FFFC000) != 0) {
      MarkRegistersDirty(0x2000, (shader << 34) & 0xFFFF000000000000ull);
      d.shader_state_dirty = shader & 0xFFFFFFFFC0003FFFull;
    }
  }
  uint64_t render = d.render_state_dirty;
  if (render != 0) {
    d.sent_render_state |= render;
    if ((render & 0xFFFFF80000000000ull) != 0) {
      MarkRegistersDirty(0x2100, render & 0xFFFFF80000000000ull);
      d.render_state_dirty = render & 0x000007FFFFFFFFFFull;
    }
    render = d.render_state_dirty;
    if ((render & (0x1Full << 38)) != 0) {
      MarkRegistersDirty(0x2180, (render << 21) & 0xF800000000000000ull);
      d.render_state_dirty = render & ~(0x1Full << 38);
    }
    render = d.render_state_dirty;
    if ((render & (0xFFFull << 26)) != 0) {
      MarkRegistersDirty(0x2200, (render << 26) & 0xFFF0000000000000ull);
      d.render_state_dirty = render & ~(0xFFFull << 26);
    }
    render = d.render_state_dirty;
    if ((render & (0x1FFFFFull << 5)) != 0) {
      MarkRegistersDirty(0x2280, (render << 38) & 0xFFFFF80000000000ull);
      d.render_state_dirty = render & ~(0x1FFFFFull << 5);
    }
  }
  uint64_t other = d.other_state_dirty;
  if (other != 0) {
    d.sent_other_state |= other;
    if ((other & 0xFFFFFFFFFC000000ull) != 0) {
      MarkRegistersDirty(0x2300, other & 0xFFFFFFFFFC000000ull);
      d.other_state_dirty = other & 0x3FFFFFFull;
    }
    other = d.other_state_dirty;
    if ((other & (0xFFull << 18)) != 0) {
      MarkRegistersDirty(0x2380, (other << 38) & 0xFF00000000000000ull);
      d.other_state_dirty = other & ~(0xFFull << 18);
    }
  }
}

// --- Clear ---

void Clear(Guest& g, uint32_t device, uint32_t rect_count, uint32_t rects, uint32_t flags,
           uint32_t color, double z, uint32_t stencil) {
  u32_be color_floats[4];
  UnpackColor(g, color, color_floats);
  if (rects == 0) {
    ClearRect(g, device, flags, nullptr, color_floats, z, stencil);
    return;
  }
  for (uint32_t i = 0; i < rect_count; i++) {
    ClearRect(g, device, flags, guest::Element<DeviceRect>(rects, i), color_floats, z, stencil);
  }
}

// --- Resolve ---

void Resolve(Guest& g, uint32_t device, const ResolveCall& call) {
  DeviceObject& d = Device(device);
  uint32_t flags = call.flags;
  const uint32_t source = flags & resolve_flags::kSource;
  // The samples, from the source's multisampling when not given.
  if ((flags & resolve_flags::kSamples) == 0) {
    const uint32_t surface =
        source == resolve_flags::kSourceDepth ? uint32_t(d.depth_stencil)
                                              : uint32_t(d.render_targets[source]);
    const uint32_t multisampling = (Object<SurfaceHeader>(surface).surface_info >> 16) & 3;
    flags |= multisampling == 0 ? 0x10 : multisampling == 1 ? 0x50 : 0x70;
  }
  const uint32_t clear_color_address = call.clear_color;

  // The destination: its size (a border adds 2), address, pitch and texel size.
  const TextureHeader& texture = Object<TextureHeader>(call.destination);
  const bool volume = (uint32_t(texture.fetch[5]) & 0x600) == 0x400;
  const uint32_t border = ((uint32_t(texture.fetch[3]) >> 31) << 1) + 1;
  const uint32_t size = texture.fetch[2];
  ResolveDestination destination;
  if (volume) {
    destination.width = (size & 0x7FF) + border;
    destination.height = ((size >> 11) & 0x7FF) + border;
  } else {
    destination.width = (size & 0x1FFF) + border;
    destination.height = ((size >> 13) & 0x1FFF) + border;
  }
  const uint32_t format_word = texture.fetch[1];
  destination.address = format_word & 0xFFFFF000;
  const uint32_t format_entry =
      Object<guest::u16_be>(kTextureFormats + 2 * (format_word & 0x3F));
  destination.texel_bytes = (format_entry >> 3) & 0x1F;
  destination.pitch = ((uint32_t(texture.fetch[0]) >> 22) & 0x1FF) << 5;
  if (call.level != 0 || call.slice != 0) {
    const LevelPlace place = TextureLevelPlace(&texture, call.slice, call.level);
    destination.width = place.width;
    destination.height = place.height;
    destination.address = place.address;
    destination.pitch =
        destination.texel_bytes != 0 ? place.row_bytes / destination.texel_bytes : 0;
  }
  DeviceRect whole_rect;
  const DeviceRect* rect;
  if (call.source_rect == 0) {
    whole_rect.left = 0;
    whole_rect.top = 0;
    whole_rect.right = int32_t(destination.width);
    whole_rect.bottom = int32_t(destination.height);
    rect = &whole_rect;
  } else {
    rect = At<DeviceRect>(call.source_rect);
  }
  int32_t point_x = 0, point_y = 0;
  if (call.point != 0) {
    point_x = At<i32_be>(call.point)[0];
    point_y = At<i32_be>(call.point)[1];
  }

  // The copy registers: where the copy starts in the destination, its
  // pitch and rows left, the format and swaps, the exponent bias.
  const uint32_t rows_left = destination.height - uint32_t(point_y);
  const uint32_t offset = (uint32_t(point_y - int32_t(rect->top)) * destination.pitch +
                           (uint32_t(point_x - int32_t(rect->left)) << 5)) *
                          destination.texel_bytes;
  const uint32_t base = offset + (((destination.address >> 20) + 0x200) & 0x1000) +
                        (destination.address & 0x1FFFFFFF);
  const uint32_t format_bits = texture.fetch[1];
  const uint32_t swizzle_word = texture.fetch[3];
  const uint32_t signs = (uint32_t(texture.fetch[0]) >> 2) & 3;
  const uint32_t copy_format = CopyFormat(format_bits & 0x3F);
  const uint32_t swap_red_blue = (swizzle_word & 0xE) != 0 ? 1 : 0;
  const uint32_t exponent_bias = (flags >> 26) & 0x3F;
  uint32_t endian;
  if ((swizzle_word & 1) == 1) {
    endian = (signs == 1 ? 1 : 0) + 2;
  } else {
    endian = signs == 1 ? 1 : 0;
  }
  if (CopyKeepsEndian(copy_format)) {
    endian = 7;
  }
  const uint32_t number_bits = exponent_bias | (swap_red_blue << 8);
  endian = (endian & 7) | ((number_bits & 0x13F) << 3);
  const uint32_t format_and_endian = (endian << 6) | copy_format;
  uint32_t destination_info = (format_and_endian << 7) | ((format_bits >> 6) & 3);
  const uint32_t destination_pitch = ((rows_left << 16) & 0x3FFF0000) | (destination.pitch & 0x3FFF);
  if (volume) {
    d.Register(kCopySlicePitch) = destination.pitch * destination.height;
    destination_info |= ((call.slice << 4) & 0x70) | 8;
    MarkDirty(d, kCopySlicePitch);
  }
  const uint32_t sample_select = (flags & 0x2000) != 0 ? 3 : source == resolve_flags::kSourceDepth ? 0 : 1;
  const uint32_t copy_control = ((sample_select << 20) & 0x300000) | ((flags & 0x377) - 16);
  d.Register(kCopyDestInfo) = destination_info;
  d.Register(kCopyDestBase) = base;
  d.Register(kCopyDestPitch) = destination_pitch;
  d.Register(kCopyControl) = copy_control;
  MarkDirty(d, kCopyControl);
  MarkDirty(d, kCopyDestBase);
  MarkDirty(d, kCopyDestPitch);
  MarkDirty(d, kCopyDestInfo);

  // The clears that follow the copy.
  if ((flags & resolve_flags::kClearDepth) != 0) {
    WriteDepthClear(g, d, call.clear_formats, call.clear_z, call.clear_stencil);
  }
  if ((flags & resolve_flags::kClearColor) != 0) {
    // The library loads the four floats as a vector (16-byte aligned).
    uint32_t color[4] = {};
    if (clear_color_address != 0) {
      const u32_be* words = At<u32_be>(clear_color_address & ~0xFu);
      for (uint32_t c = 0; c < 4; c++) {
        color[c] = words[c];
      }
    }
    WriteColorClear(g, d, call.clear_formats, copy_control & 7, color);
  }

  // The area copied, its right and bottom rounded up to 8; the screen
  // scissor widened to it when it doesn't cover it (and put back after).
  const int32_t left = rect->left, top = rect->top;
  const int32_t right = (int32_t(rect->right) + 7) & ~7;
  const int32_t bottom = (int32_t(rect->bottom) + 7) & ~7;
  const uint32_t scissor_top_left = d.window_scissor[0];
  const uint32_t scissor_bottom_right = d.window_scissor[1];
  auto low = [](uint32_t word) { return int32_t(word << 17) >> 17; };
  auto high = [](uint32_t word) { return int32_t(word << 1) >> 17; };
  const bool scissor_changed = left < low(scissor_top_left) || top < high(scissor_top_left) ||
                               right > low(scissor_bottom_right) ||
                               bottom > high(scissor_bottom_right);
  if (scissor_changed) {
    d.shader_state_dirty |= 0x3800;  // the screen scissor's registers (its commands aren't written)
  }
  SendRegisters(d);
  if ((d.flags_10930 & 0x20) != 0) {
    d.flags_10930 &= uint8_t(~0x20);
  }
  if ((flags & resolve_flags::kClearDepth) != 0) {
    d.flags_10929 |= device_flags_10929::kHiZOff;
    d.other_state_dirty |= other_state::kDepthSurface;
  }
  MarkClearState(d);
  // With the destination's format signs 3, a source color target whose
  // format is 1 (8:8:8:8 gamma) has its info register changed for the copy:
  // sent again after.
  if (signs == 3 && source != resolve_flags::kSourceDepth) {
    const uint32_t index = source == 0 ? 0 : source + 1;
    const uint32_t info = d.registers_2000[1 + index];
    if ((info & 0xF0000) == 0x10000) {
      d.shader_state_dirty |= 1ull << (28 - index);
    }
  }

  // The copy's vertices: a rectangle by three corners.
  const uint32_t room = VertexRoom(g, device, 6);
  if (room == 0) {
    return;
  }
  g.ctx.fpscr.disableFlushMode();
  const float pixel_offset = PixelOffset(d);
  const float x0 = float(left) - pixel_offset;
  const float y0 = float(top) - pixel_offset;
  const float x1 = float(right - left) + x0;
  const float y1 = float(bottom - top) + y0;
  f32_be* vertex = At<f32_be>(room);
  vertex[0] = x0;
  vertex[1] = y0;
  vertex[2] = x1;
  vertex[3] = y0;
  vertex[4] = x1;
  vertex[5] = y1;
  if (scissor_changed) {
    d.shader_state_dirty |= 0x3800;
  }
  Object<ResourceHeader>(call.destination).fence = uint32_t(d.current_fence);
  MarkDrawState(d);
  d.shader_state_dirty |= kFetchConstant0;
  MarkDirty(d, 0x2180);
  MarkDirty(d, 0x2181);
  MarkDirty(d, 0x2200);
  MarkDirty(d, kHiZControl);
  d.Register(kCopyControl) = 0;
  d.Register(kCopyDestInfo) = 0;
  LetGoWritten(g, device, call.destination);
}

// --- Tiling ---

namespace {

// A record list emptied, given its first block (the GPU link's).
void ResetRecordList(Guest& g, DeviceRecordList& list, uint32_t device) {
  list.device = device;
  list.write = 0;
  list.end = 0;
  list.block = 0;
  link::NextListBlock(g, AddressOf(&list));  // the next block
  list.first_block = uint32_t(list.block);
}

// Room for `bytes` in a record list (a new block when past its end).
uint32_t RecordRoom(Guest& g, DeviceRecordList& list, uint32_t bytes) {
  uint32_t record = list.write;
  if (record + bytes > list.end) {
    record = link::NextListBlock(g, AddressOf(&list));  // the next block
  }
  return record;
}

// Tiling's lists begun: the commands so far kicked, the command buffer's
// place and the tiling list saved, the predicated draws' and the tiling
// list emptied, the tiles recorded for the GPU link.
void BeginTilingLists(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  renderer::EndCommandSegment(g, device);  // the segment ends (the GPU link's kick)
  d.saved_ring[0] = uint32_t(d.command_write);
  d.saved_ring[1] = uint32_t(d.command_end);
  d.saved_ring[2] = uint32_t(d.ring.segment_start);
  d.saved_ring[3] = uint32_t(d.ring.low_end);
  d.saved_ring[4] = uint32_t(d.ring.data_end);
  d.saved_ring[5] = uint32_t(d.ring.wraps);
  d.recorded_start = uint32_t(d.fenced_write);
  d.recorded_wraps = uint32_t(d.fenced_wraps) + 1;
  d.saved_tiling_list = d.tiling_list;
  ResetRecordList(g, d.tiling_list, device);
  ResetRecordList(g, d.predicated_draws, device);
  const uint32_t record = RecordRoom(g, d.tiling_list, kTilingBeginRecordBytes);
  u32_be* words = At<u32_be>(record);
  words[0] = GpuPhysicalAddress(d.predicated_draws.first_block) + 0xC0000000;
  words[1] = uint32_t(d.tile_count);
  renderer::Memcpy(g, record + 8, AddressOf(d.tile_rects), kMaxTiles * 16);  // memcpy
  d.tiling_list.write = record + kTilingBeginRecordBytes;
}

// Which tiles the next commands draw to (0: all); the predicate's GPU
// command isn't written.
void SelectTiles(DeviceObject& d, uint32_t mask) {
  d.tile_select = mask;
  if (mask == 0) {
    const bool tiling = TargetsAreTiling(d);
    d.flags = uint8_t((d.flags & ~device_flags::kTilingTargets) |
                      (tiling ? device_flags::kTilingTargets : 0));
    d.tile_selected = 0;
  } else {
    d.tile_selected = 1;
    d.flags &= uint8_t(~device_flags::kTilingTargets);
  }
}

// The state set again after tiling: the scissor rectangle and every
// register marked to be sent (the clip planes, the library's other step,
// are copied onto themselves).
void ResetState(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  SetScissorRect(g, device, AddressOf(&d.scissor_rect));
  d.vertex_constants_dirty = ~0ull;
  d.pixel_constants_dirty = ~0ull;
  d.shader_state_dirty = ~0ull;
  d.render_state_dirty = ~0ull;
  d.other_state_dirty = ~0ull;
}

// The tiling notification the monitor gets (when there is one): event 43
// with a record of {1, 86, 1, the tile count's address}.
void NotifyBeginTiling(Guest& g, uint32_t& count) {
  const uint32_t routine = GraphicsMonitorRoutine();
  if (routine == 0) {
    return;
  }
  // The original's frame: the record at +80, the count in its caller's
  // argument word (+276).
  StackFrame frame(g.ctx, 240);
  u32_be* record = At<u32_be>(frame.Local(80));
  *At<u32_be>(frame.Local(276)) = count;
  record[0] = 1;
  record[1] = 86;
  record[2] = 1;
  record[3] = frame.Local(276);
  g.CallAddress(routine, 43u, frame.Local(80));
  count = *At<u32_be>(frame.Local(276));
}

}  // namespace

void BeginTiling(Guest& g, uint32_t device, uint32_t flags, uint32_t count, uint32_t rects,
                 uint32_t color, double z, uint32_t stencil) {
  NotifyBeginTiling(g, count);
  DeviceObject& d = Device(device);
  d.tile_count = count;
  // The game's tilings have at most 15 tiles (the library writes on past
  // the rectangles with more).
  count = std::min(count, kMaxTiles);
  uint32_t max_right = 0, max_bottom = 0;
  for (uint32_t i = 0; i < count; i++) {
    const DeviceRect& rect = *guest::Element<DeviceRect>(rects, i);
    const uint32_t left = uint32_t(int32_t(rect.left)), top = uint32_t(int32_t(rect.top));
    const uint32_t right = uint32_t(int32_t(rect.right)), bottom = uint32_t(int32_t(rect.bottom));
    max_right = std::max(max_right, right);
    max_bottom = std::max(max_bottom, bottom);
    d.tile_rects[i].left = int32_t(left);
    d.tile_rects[i].top = int32_t(top);
    d.tile_rects[i].right = int32_t(right);
    d.tile_rects[i].bottom = int32_t(bottom);
    d.tile_origins[i][0] = left & ~31u;
    d.tile_origins[i][1] = top & ~31u;
  }
  d.tiling_width = max_right;
  d.tiling_height = max_bottom;
  d.tiling_flags = flags;

  // The tiles cleared (unless flags bit 0), as large as the largest tile
  // from its rounded corner, with the whole viewport and scissor; the
  // viewport and scissor then put back.
  if ((flags & 1) == 0) {
    uint32_t width = 0, height = 0;
    for (uint32_t i = 0; i < count; i++) {
      width = std::max(width, uint32_t(int32_t(d.tile_rects[i].right)) - d.tile_origins[i][0]);
      height = std::max(height, uint32_t(int32_t(d.tile_rects[i].bottom)) - d.tile_origins[i][1]);
    }
    StackFrame frame(g.ctx, 240);
    const uint32_t saved_viewport = frame.Local(128);
    const uint32_t saved_scissor = frame.Local(112);
    renderer::Memcpy(g, saved_viewport, AddressOf(&d.viewport), 24u);  // memcpy
    *At<DeviceRect>(saved_scissor) = d.scissor_rect;
    SetViewport(g, device, kWholeViewport);
    SetScissorRect(g, device, kWholeScissor);
    DeviceRect tile;
    tile.left = 0;
    tile.top = 0;
    tile.right = int32_t(width);
    tile.bottom = int32_t(height);
    ClearRect(g, device, clear_flags::kTargets | clear_flags::kDepth | clear_flags::kStencil,
              &tile, color != 0 ? At<u32_be>(color) : nullptr, z, stencil);
    SetViewport(g, device, saved_viewport);
    SetScissorRect(g, device, saved_scissor);
  }

  // The clear for EndTiling's resolves (the library copies the color as a
  // 16-byte aligned vector).
  if (color != 0) {
    std::memcpy(d.tiling_clear_color, At<uint8_t>(color & ~0xFu), 16);
  } else {
    std::memset(d.tiling_clear_color, 0, 16);
  }
  g.ctx.fpscr.disableFlushMode();
  d.tiling_clear_z = float(z);
  d.tiling_clear_stencil = stencil;

  // Tiling's targets: the bound ones.
  const uint32_t first = d.render_targets[0];
  for (uint32_t i = 0; i < 4; i++) {
    d.tiling_targets[i] = uint32_t(d.render_targets[i]);
  }
  d.tiling_targets[4] = uint32_t(d.depth_stencil);
  d.tiling_first_target = first != 0 ? first : uint32_t(d.depth_stencil);
  d.unknown_12744 = 2;
  d.tile_select = 0;
  // Tiling begun: the bound targets are tiling's, so the draws are predicated.
  d.flags |= device_flags::kTiling | device_flags::kTilingTargets;
  BeginTilingLists(g, device);
  const uint32_t mark = RecordRoom(g, d.tiling_list, 4);
  *At<u32_be>(mark) = kTilingBeginMark;
  d.tiling_list.write = mark + 4;
  SetViewport(g, device, kWholeViewport);
  ResetState(g, device);
}

uint32_t EndTiling(Guest& g, uint32_t device, uint32_t flags, uint32_t rects,
                   uint32_t destination, uint32_t clear_color, double clear_z,
                   uint32_t clear_stencil, uint32_t clear_formats) {
  DeviceObject& d = Device(device);
  if (rects == 0 && destination != 0) {
    rects = AddressOf(d.tile_rects);
  }
  // Each tile resolved at its own place in the destination (selecting the
  // tile; the rectangle's right and bottom rounded up to 8 at the surface's
  // edge). Through Resolve's entry point (its wrapper tells the renderer);
  // the original's frame holds the rectangle and the stack arguments.
  if (destination != 0) {
    StackFrame frame(g.ctx, 224);
    const uint32_t rect = frame.Local(112);
    u32_be* rect_words = At<u32_be>(rect);
    for (uint32_t i = 0; i < d.tile_count; i++) {
      const uint32_t tile = AddressOf(guest::Element<DeviceRect>(rects, i));
      for (uint32_t w = 0; w < 4; w++) {
        rect_words[w] = uint32_t(At<u32_be>(tile)[w]);
      }
      const uint32_t size = Object<SurfaceHeader>(d.tiling_first_target).size;
      if (rect_words[2] == ((size >> 18) & 0x3FFF) + 1) {
        rect_words[2] = (uint32_t(rect_words[2]) + 7) & ~7u;
      }
      if (rect_words[3] == ((size >> 3) & 0x7FFF) + 1) {
        rect_words[3] = (uint32_t(rect_words[3]) + 7) & ~7u;
      }
      SelectTiles(d, ShiftLeft(3, 2 * i));
      if (i < d.tile_count - 1) {
        uint32_t tile_flags = flags;
        if (d.render_targets[0] != 0) {
          tile_flags |= resolve_flags::kClearColor;
        }
        if (d.depth_stencil != 0) {
          tile_flags |= resolve_flags::kClearDepth;
        }
        *At<u32_be>(frame.Local(100)) = 0;
        *At<u32_be>(frame.Local(92)) = uint32_t(d.tiling_clear_stencil);
        g.ctx.fpscr.disableFlushMode();
        renderer::Resolve(g, device, tile_flags, rect, destination, tile, 0u, 0u,
                          AddressOf(d.tiling_clear_color), double(float(d.tiling_clear_z)));  // Resolve
      } else {
        *At<u32_be>(frame.Local(100)) = clear_formats;
        *At<u32_be>(frame.Local(92)) = clear_stencil;
        renderer::Resolve(g, device, flags, rect, destination, tile, 0u, 0u, clear_color, clear_z);  // Resolve
      }
    }
  }
  SelectTiles(d, 0);
  renderer::EndCommandSegment(g, device);  // the segment ends (the GPU link's kick)
  uint32_t processors = ShiftLeft(0x01000000, d.worker_processor);
  if ((d.tiling_flags & 0x3F000000) != 0) {
    processors = d.tiling_flags & 0x3F000000;
  }
  if (d.tile_count != 1) {
    // The interrupt that runs the tiling worker (the GPU link's command).
    SelectTiles(d, 3);
    link::Interrupt(g, device, processors | 1, kTilingWorkerCallback,
                    GpuPhysicalAddress(d.tiling_list.first_block) + 0xC0000000);
    SelectTiles(d, 0);
  }
  renderer::EndCommandSegment(g, device);  // the segment ends (the GPU link's kick)
  const uint32_t mark = RecordRoom(g, d.tiling_list, 4);
  *At<u32_be>(mark) = kTilingEndMark;
  d.tiling_list.write = mark + 4;
  d.tiling_first_target = 0;
  d.tile_select = 0;
  d.flags &= uint8_t(~(device_flags::kTiling | device_flags::kTilingTargets));
  if (TargetsAreTiling(d)) {
    d.flags |= device_flags::kTilingTargets;
  }
  const uint32_t failed = renderer::KickTiling(g, device, uint32_t(d.tile_count), processors);  // the deferred kick (wrapped)
  SetViewport(g, device, kWholeViewport);
  if (int32_t(failed) != 0) {
    ResetState(g, device);
    return kOutOfMemory;
  }
  return 0;
}

}  // namespace calls
}  // namespace renderer::device
