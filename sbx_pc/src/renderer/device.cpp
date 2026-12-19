// renderer::device (device.h): the state, its setters and the per-draw
// compare with the graphics library's device.

#include "renderer/device.h"

#include "base/float_convert.h"
#include "game/guest_types.h"
#include "guest.h"
#include "renderer/device_resources.h"
#include "renderer/state.h"

#include "base/log.h"
#include "base/settings.h"

#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <cstring>
#include <string>
#include <format>


SBX_SETTING_BOOL(device_compare, false, "Logging", "Renderer",
                 "Device API: at each draw, the first state differing from the library's per "
                 "group and frame (with --native_device).");
SBX_SETTING_BOOL(device_draws_from_api, false, "Renderer", "Debugging",
                 "Draws from the device API's state where it knows it, instead of the library's "
                 "(with --native_device).");

namespace renderer::device {
namespace {

// Where SBX's graphics library keeps each group in its device (the fields
// the renderer reads, and the setters' own copies).
namespace library {
constexpr uint32_t kFloatConstants[2] = {1920, 6016};  // 16 bytes a register
constexpr uint32_t kBoolConstants[2] = {10112, 10128};   // a bit a register, low bit first
constexpr uint32_t kIntConstants[2] = {10144, 10208};    // a word a register
constexpr uint32_t kBlendControl0 = 10456;               // register 0x2201
constexpr uint32_t kBlendControl1 = 10488;               // registers 0x2209-0x220B
constexpr uint32_t kScissorEnable = 11712;
constexpr uint32_t kVertexDeclaration = 11664;
constexpr uint32_t kIndexBuffer = 12308;
constexpr uint32_t kRenderTargets = 12312;
constexpr uint32_t kDepthStencil = 12328;
constexpr uint32_t kStreams = 12332;      // offset, buffer; 8 bytes a stream
constexpr uint32_t kStreamStrides = 12464;  // a byte a stream: the stride / 4
constexpr uint32_t kTextures = 12480;
constexpr uint32_t kFetchConstants = 1152;  // 24 bytes a sampler
constexpr uint32_t kViewport = 12584;     // x, y, width, height, min Z, max Z
constexpr uint32_t kScissorRect = 12608;  // left, top, right, bottom
constexpr uint32_t kPixelShader = 12720;
constexpr uint32_t kVertexShader = 12724;
// Stream 0's vertex fetch constant (two words; each next stream's 8 bytes
// lower).
constexpr uint32_t kVertexFetch = 1912;
// A surface's size word: (width - 1) in bits 18-31, (height - 1) in bits 3-17.
constexpr uint32_t kSurfaceSize = 36;
}  // namespace library

// Each register the render states set: the GPU's number, where the library
// keeps it (its register shadow), the name for the log.
struct RegisterInfo {
  uint32_t number;
  uint32_t library_offset;
  const char* name;
};
constexpr RegisterInfo kRegisters[kRegisterCount] = {
    {0x2103, 10360, "primitive reset index"},
    {0x2104, 10364, "color mask"},
    {0x2105, 10368, "blend red"},
    {0x2106, 10372, "blend green"},
    {0x2107, 10376, "blend blue"},
    {0x2108, 10380, "blend alpha"},
    {0x210C, 10396, "back stencil"},
    {0x210D, 10400, "stencil"},
    {0x210E, 10404, "alpha reference"},
    {0x2183, 10444, "wrapping 0"},
    {0x2184, 10448, "wrapping 1"},
    {0x2200, 10452, "depth control"},
    {0x2202, 10460, "color control"},
    {0x2203, 10464, "hi-stencil"},
    {0x2204, 10468, "clip control"},
    {0x2205, 10472, "raster control"},
    {0x2206, 10476, "viewport transform"},
    {0x2280, 10500, "point size"},
    {0x2281, 10504, "point limits"},
    {0x2285, 10520, "tessellation control"},
    {0x2286, 10524, "max tessellation level"},
    {0x2287, 10528, "min tessellation level"},
    {0x2302, 10592, "half pixel offset"},
    {0x2303, 10596, "vertical guard band"},
    {0x2304, 10600, "vertical discard band"},
    {0x2305, 10604, "horizontal guard band"},
    {0x2306, 10608, "horizontal discard band"},
    {0x2312, 10656, "multisample mask"},
    {0x2380, 10736, "polygon offset front scale"},
    {0x2381, 10740, "polygon offset front offset"},
    {0x2382, 10744, "polygon offset back scale"},
    {0x2383, 10748, "polygon offset back offset"},
    {0x2001, 10276, "color info 0"},
    {0x2002, 10280, "depth info"},
    {0x2003, 10284, "color info 1"},
    {0x2004, 10288, "color info 2"},
    {0x2005, 10292, "color info 3"},
};
// The first texture fetch constant's register (six a sampler).
constexpr uint32_t kFetchConstantRegister = 0x4800;
// The blend controls' registers (render targets 0-3).
constexpr uint32_t kBlendControlRegisters[kRenderTargets] = {0x2201, 0x2209, 0x220A, 0x220B};

State g_state;

uint64_t g_frame = 1;
uint64_t g_draws_in_frame = 0;
uint64_t g_logged_frame[kGroupCount] = {};
// Since the last summary: draws compared, and draws a group differed in.
uint64_t g_compared = 0, g_frames = 0;
uint64_t g_differed[kGroupCount] = {};
constexpr uint64_t kSummaryFrames = 600;

const char* const kGroupNames[kGroupCount] = {
    "shaders",         "vertex declaration", "streams",        "index buffer",
    "textures",        "blend",              "float constants", "integer constants",
    "bool constants",  "render targets",     "viewport",       "scissor",
    "render states",   "texture fetch constants", "vertex fetch constants",
};

const char* StageName(uint32_t stage) { return stage == 0 ? "vertex" : "pixel"; }

std::string Hex(const uint8_t* bytes, uint32_t size) {
  std::string out;
  for (uint32_t i = 0; i < size; i += 4) {
    uint32_t word = (uint32_t(bytes[i]) << 24) | (uint32_t(bytes[i + 1]) << 16) |
                    (uint32_t(bytes[i + 2]) << 8) | bytes[i + 3];
    out += std::format("{}{:08X}", i ? " " : "", word);
  }
  return out;
}

// One draw's compare: collects the first difference of each group.
class Compare {
 public:
  Compare(uint8_t* base, uint32_t device) : base_(base), device_(device) {}

  uint32_t Word(uint32_t offset) const { return guest::LoadU32(base_, device_ + offset); }
  uint8_t Byte(uint32_t offset) const { return guest::LoadU8(base_, device_ + offset); }
  // 16 bytes as they are in guest memory.
  void Bytes16(uint32_t offset, uint8_t out[16]) const {
    for (uint32_t i = 0; i < 16; i++) {
      out[i] = guest::LoadU8(base_, device_ + offset + i);
    }
  }

  // The device's and the library's value of one slot.
  void Value(Group group, const std::string& what, uint32_t ours, uint32_t library) {
    if (ours != library) {
      Differs(group, std::format("{}: device {:08X}, library {:08X}", what, ours, library));
    }
  }
  void Differs(Group group, std::string detail) {
    std::string& first = first_[uint32_t(group)];
    if (first.empty()) {
      first = std::move(detail);
    }
  }
  const std::string& First(uint32_t group) const { return first_[group]; }

 private:
  uint8_t* base_;
  uint32_t device_;
  std::string first_[kGroupCount];
};

void CompareShaders(Compare& c) {
  const State& s = g_state;
  if (s.known_shaders[0]) {
    c.Value(Group::kShaders, "vertex shader", s.vertex_shader, c.Word(library::kVertexShader));
  }
  if (s.known_shaders[1]) {
    c.Value(Group::kShaders, "pixel shader", s.pixel_shader, c.Word(library::kPixelShader));
  }
  if (s.known_declaration) {
    c.Value(Group::kVertexDeclaration, "declaration", s.vertex_declaration,
            c.Word(library::kVertexDeclaration));
  }
}

void CompareBuffers(Compare& c, bool inline_draw) {
  const State& s = g_state;
  if (inline_draw) {
    return;  // the library draws from its own ring
  }
  if (s.known_indices) {
    c.Value(Group::kIndices, "index buffer", s.index_buffer, c.Word(library::kIndexBuffer));
  }
  for (uint32_t i = 0; i < kStreams; i++) {
    if (!s.known_streams[i]) {
      continue;
    }
    const Stream& stream = s.streams[i];
    const uint32_t at = library::kStreams + 8 * i;
    c.Value(Group::kStreams, std::format("stream {} buffer", i), stream.buffer, c.Word(at + 4));
    c.Value(Group::kStreams, std::format("stream {} offset", i), stream.offset, c.Word(at));
    c.Value(Group::kStreams, std::format("stream {} stride / 4", i), (stream.stride >> 2) & 0xFF,
            c.Byte(library::kStreamStrides + i));
  }
}

void CompareTextures(Compare& c) {
  const State& s = g_state;
  for (uint32_t i = 0; i < kSamplers; i++) {
    if (s.known_textures[i]) {
      c.Value(Group::kTextures, std::format("sampler {}", i), s.textures[i],
              c.Word(library::kTextures + 4 * i));
    }
  }
  for (uint32_t i = 0; i < kRenderTargets; i++) {
    if (s.known_blend[i]) {
      const uint32_t at = i == 0 ? library::kBlendControl0 : library::kBlendControl1 + 4 * (i - 1);
      c.Value(Group::kBlend, std::format("target {}", i), s.blend_controls[i], c.Word(at));
    }
  }
}

void CompareConstants(Compare& c) {
  const State& s = g_state;
  for (uint32_t stage = 0; stage < 2; stage++) {
    for (uint32_t r = 0; r < kFloatConstants; r++) {
      if (!s.known_float_constants[stage][r]) {
        continue;
      }
      uint8_t library[16];
      c.Bytes16(library::kFloatConstants[stage] + 16 * r, library);
      if (std::memcmp(s.float_constants[stage][r], library, 16) != 0) {
        c.Differs(Group::kFloatConstants,
                  std::format("{} c{}: device {}, library {}", StageName(stage), r,
                              Hex(s.float_constants[stage][r], 16), Hex(library, 16)));
      }
    }
    for (uint32_t r = 0; r < kIntConstants; r++) {
      if (s.known_int_constants[stage][r]) {
        c.Value(Group::kIntConstants, std::format("{} i{}", StageName(stage), r),
                s.int_constants[stage][r], c.Word(library::kIntConstants[stage] + 4 * r));
      }
    }
    for (uint32_t r = 0; r < kBoolConstants; r++) {
      if (s.known_bool_constants[stage][r]) {
        const uint32_t word = c.Word(library::kBoolConstants[stage] + 4 * (r >> 5));
        c.Value(Group::kBoolConstants, std::format("{} b{}", StageName(stage), r),
                s.bool_constants[stage][r] ? 1 : 0, (word >> (r & 31)) & 1);
      }
    }
  }
}

void CompareTargets(Compare& c) {
  const State& s = g_state;
  for (uint32_t i = 0; i < kRenderTargets; i++) {
    if (s.known_render_targets[i]) {
      c.Value(Group::kTargets, std::format("render target {}", i), s.render_targets[i],
              c.Word(library::kRenderTargets + 4 * i));
    }
  }
  if (s.known_depth_stencil) {
    c.Value(Group::kTargets, "depth stencil", s.depth_stencil, c.Word(library::kDepthStencil));
  }
  if (s.known_viewport) {
    const Viewport& v = s.viewport;
    const uint32_t ours[6] = {v.x, v.y, v.width, v.height, std::bit_cast<uint32_t>(v.min_z),
                              std::bit_cast<uint32_t>(v.max_z)};
    static const char* const kNames[6] = {"x", "y", "width", "height", "min Z", "max Z"};
    for (uint32_t i = 0; i < 6; i++) {
      c.Value(Group::kViewport, kNames[i], ours[i], c.Word(library::kViewport + 4 * i));
    }
  }
  if (s.known_scissor_enable) {
    c.Value(Group::kScissor, "enable", s.scissor_enable ? 1 : 0,
            c.Word(library::kScissorEnable) != 0 ? 1 : 0);
  }
  if (s.known_scissor) {
    const ScissorRect& r = s.scissor;
    const int32_t ours[4] = {r.left, r.top, r.right, r.bottom};
    static const char* const kNames[4] = {"left", "top", "right", "bottom"};
    for (uint32_t i = 0; i < 4; i++) {
      c.Value(Group::kScissor, kNames[i], uint32_t(ours[i]), c.Word(library::kScissorRect + 4 * i));
    }
  }
}

void CompareRegisters(Compare& c) {
  for (uint32_t r = 0; r < kRegisterCount; r++) {
    const RegisterWord& word = g_state.registers[r];
    if (word.known == 0) {
      continue;
    }
    const uint32_t library = c.Word(kRegisters[r].library_offset);
    if ((word.value ^ library) & word.known) {
      c.Differs(Group::kRenderStates,
                std::format("{} (register {:04X}): device {:08X}, library {:08X}, bits known {:08X}",
                            kRegisters[r].name, kRegisters[r].number, word.value, library,
                            word.known));
    }
  }
}

void CompareFetchConstants(Compare& c) {
  for (uint32_t i = 0; i < kTextureSamplers; i++) {
    for (uint32_t k = 0; k < kFetchConstantWords; k++) {
      const RegisterWord& word = g_state.fetch_constants[i][k];
      if (word.known == 0) {
        continue;
      }
      const uint32_t library = c.Word(library::kFetchConstants + 24 * i + 4 * k);
      if ((word.value ^ library) & word.known) {
        c.Differs(Group::kSamplerStates,
                  std::format("sampler {} word {}: device {:08X}, library {:08X}, bits known {:08X}",
                              i, k, word.value, library, word.known));
      }
    }
  }
}

void CompareVertexFetch(Compare& c) {
  for (uint32_t i = 0; i < kStreams; i++) {
    for (uint32_t k = 0; k < 2; k++) {
      const RegisterWord& word = g_state.vertex_fetch[i][k];
      if (word.known == 0) {
        continue;
      }
      const uint32_t library = c.Word(library::kVertexFetch - 8 * i + 4 * k);
      if ((word.value ^ library) & word.known) {
        c.Differs(Group::kVertexFetch,
                  std::format("stream {} word {}: device {:08X}, library {:08X}", i, k, word.value,
                              library));
      }
    }
  }
}

void LogSummary() {
  std::string groups;
  for (uint32_t g = 0; g < kGroupCount; g++) {
    if (g_differed[g]) {
      groups += std::format(" {} {},", kGroupNames[g], g_differed[g]);
    }
  }
  if (groups.empty()) {
    groups = " none";
  } else {
    groups.pop_back();
  }
  SBX_LOG_INFO("renderer: device: {} frames, {} draws compared; draws differing by group:{}",
               g_frames, g_compared, groups);
  uint64_t resources = 0, resources_differing = 0;
  TakeResourceCounts(resources, resources_differing);
  if (resources != 0) {
    SBX_LOG_INFO("renderer: device: {} resources made and compared, {} differing", resources,
                 resources_differing);
  }
  g_compared = 0;
  g_frames = 0;
  std::fill(std::begin(g_differed), std::end(g_differed), 0);
}

}  // namespace

namespace {

// --- Render states: the register bits the library's setters make of them ---

namespace rs = render_state;

constexpr float kByteToUnit = std::bit_cast<float>(0x3B808081u);  // 1/255, [0x820021C0]
constexpr float kPointSizeScale = 8.0f;   // [0x82000C44]: a radius in 12.4 fixed point
constexpr float kFixedPointScale = 16.0f;  // [0x820021AC]: 12.4 fixed point

RegisterWord& Reg(Register reg) { return g_state.registers[uint32_t(reg)]; }

// Bits shift .. shift + width - 1 set to the value's low bits.
void SetField(Register reg, uint32_t shift, uint32_t width, uint32_t value) {
  const uint32_t mask = (width >= 32 ? ~0u : (1u << width) - 1) << shift;
  RegisterWord& word = Reg(reg);
  word.value = (word.value & ~mask) | ((value << shift) & mask);
  word.known |= mask;
}

// The field cleared and the value (already shifted) ORed in whole: the
// library doesn't mask these states' values, so bits past the field set too.
void SetFieldUnmasked(Register reg, uint32_t mask, uint32_t bits) {
  RegisterWord& word = Reg(reg);
  word.value = (word.value & ~mask) | bits;
  word.known |= mask | bits;
}

void SetWord(Register reg, uint32_t value) {
  Reg(reg) = {value, ~0u};
}

void SetFloat(Register reg, float value) { SetWord(reg, std::bit_cast<uint32_t>(value)); }

void ForgetBits(Register reg, uint32_t mask) { Reg(reg).known &= ~mask; }

bool StateKnown(uint32_t state) { return g_state.known_render_states[state / 4]; }
uint32_t StateValue(uint32_t state) { return g_state.render_states[state / 4]; }

// A field that is the value only when a surface is bound, 0 without one (the
// depth and stencil enables, the color write masks); unknown when the
// surface's slot is.
void SetFieldIfBound(Register reg, uint32_t shift, uint32_t width, bool slot_known,
                     uint32_t surface, uint32_t value) {
  if (!slot_known) {
    ForgetBits(reg, ((1u << width) - 1) << shift);
    return;
  }
  SetField(reg, shift, width, surface != 0 ? value : 0);
}

// A word of a guest object (a surface's header), read as the library reads
// it after its own call.
uint32_t GuestWord(uint32_t address) { return guest::LoadU32(guest::memory_base, address); }

// The surface header word the library loads into a target's info register.
constexpr uint32_t kSurfaceInfoWord = 28;
constexpr uint32_t kSurfaceHiStencilWord = 32;

Register ColorInfoRegister(uint32_t target) {
  return target == 0 ? Register::kColorInfo0
                     : Register(uint32_t(Register::kColorInfo1) + target - 1);
}

// Render target `target`'s info register after SetRenderTarget: the bound
// surface's info word (with the format bits its high precision blend state
// gives it, which the library writes into the surface's header first).
// Without a surface the library leaves the register as it was.
void UpdateColorInfo(uint32_t target) {
  const State& s = g_state;
  if (!s.known_render_targets[target]) {
    ForgetBits(ColorInfoRegister(target), ~0u);
  } else if (s.render_targets[target] != 0) {
    SetWord(ColorInfoRegister(target), GuestWord(s.render_targets[target] + kSurfaceInfoWord));
  }
}

// High precision blending's change to a color surface's format bits (its
// info word's bits 16-19) for the state's value: formats 2, 3, 10 and 12
// switch between their normal and high precision forms unless the format
// already has the bit the value tests. Returns whether the library rewrites
// the bits, and the bits it writes.
bool HighPrecisionFormat(uint32_t format, uint32_t value, uint32_t& out) {
  if (format != 2 && format != 3 && format != 10 && format != 12) {
    return false;
  }
  const uint32_t shift = (value << 1) & 63;
  const uint32_t tested = shift >= 32 ? 0 : 2u << shift;
  if ((tested & format & 0xF) != 0) {
    return false;
  }
  const uint32_t lower = (format >> 1) - 3, higher = (format + 3) << 1;
  const uint32_t choose = value - 1;
  out = ((lower & choose) | (higher & ~choose)) & 0xF;
  return true;
}

// Render state 312-324 for target `target`: the library rewrites the bound
// surface's format bits and, only when it does, the target's info register.
// The device sees the surface's word after the call, so it works out which
// earlier bits could have given it: the register takes the bits when every
// such earlier value was rewritten, keeps its own when none was, and the
// bits become unknown otherwise.
void ApplyHighPrecisionBlend(uint32_t target, uint32_t value) {
  const State& s = g_state;
  const Register reg = ColorInfoRegister(target);
  if (!s.known_render_targets[target]) {
    ForgetBits(reg, ~0u);
    return;
  }
  if (s.render_targets[target] == 0) {
    return;
  }
  const uint32_t now = (GuestWord(s.render_targets[target] + kSurfaceInfoWord) >> 16) & 0xF;
  bool rewritten = false, kept = false;
  for (uint32_t before = 0; before < 16; before++) {
    uint32_t after = before;
    const bool rewrites = HighPrecisionFormat(before, value, after);
    if (after == now) {
      (rewrites ? rewritten : kept) = true;
    }
  }
  if (rewritten && !kept) {
    SetField(reg, 16, 4, now);
  } else if (rewritten) {
    ForgetBits(reg, 0xFu << 16);
  }
}

void ForgetSurfaceInfo() {
  for (uint32_t i = 0; i < kRenderTargets; i++) {
    ForgetBits(ColorInfoRegister(i), ~0u);
  }
  ForgetBits(Register::kDepthInfo, ~0u);
  ForgetBits(Register::kHiStencil, ~0u);
}

// The depth and stencil enables from their states and the depth surface
// (render states 40 and 108, and SetDepthStencilSurface).
void UpdateDepthEnable() {
  const State& s = g_state;
  SetFieldIfBound(Register::kDepthControl, 1, 1,
                  s.known_depth_stencil && StateKnown(rs::kDepthEnable), s.depth_stencil,
                  StateValue(rs::kDepthEnable));
}
void UpdateStencilEnable() {
  const State& s = g_state;
  SetFieldIfBound(Register::kDepthControl, 0, 1,
                  s.known_depth_stencil && StateKnown(rs::kStencilEnable), s.depth_stencil,
                  StateValue(rs::kStencilEnable));
}

// A render target's color write mask (render states 212-224 and
// SetRenderTarget).
void UpdateColorWriteMask(uint32_t target) {
  const State& s = g_state;
  const uint32_t state = rs::kColorWriteMask0 + 4 * target;
  SetFieldIfBound(Register::kColorMask, 4 * target, 4,
                  s.known_render_targets[target] && StateKnown(state), s.render_targets[target],
                  StateValue(state));
}

// The blend controls the library makes of the blend states (60-92): the color
// blend (source, operation, destination) in the low half, the alpha blend in
// the high half. Without a separate alpha blend the alpha blend is the color
// blend with its color factors turned into the matching alpha factors.
// `enabled` and `separate` as the calling setter tests them.
void UpdateBlendControls(bool enabled, bool separate) {
  uint32_t control = 0x00010001;  // blending off: source one, destination zero
  if (enabled) {
    const uint32_t color_states[] = {rs::kSourceBlend, rs::kBlendOperation, rs::kDestinationBlend};
    const uint32_t alpha_states[] = {rs::kSourceBlendAlpha, rs::kBlendOperationAlpha,
                                     rs::kDestinationBlendAlpha};
    bool known = true;
    for (uint32_t state : color_states) {
      known = known && StateKnown(state);
    }
    for (uint32_t state : alpha_states) {
      known = known && (!separate || StateKnown(state));
    }
    if (!known) {
      ForgetGroup(Group::kBlend);
      return;
    }
    const uint32_t color = (StateValue(rs::kSourceBlend) & 0x1F) |
                           (StateValue(rs::kBlendOperation) & 7) << 5 |
                           (StateValue(rs::kDestinationBlend) & 0x1F) << 8;
    if (separate) {
      control = color | (StateValue(rs::kSourceBlendAlpha) & 0x1F) << 16 |
                (StateValue(rs::kBlendOperationAlpha) & 7) << 21 |
                (StateValue(rs::kDestinationBlendAlpha) & 0x1F) << 24;
    } else {
      // The color factors' bit 4 (the color/alpha choice) moves to bit 0 of
      // the alpha factor.
      const uint32_t alpha = ((color << 16) | ((color & 0x1010) << 12)) & ~0x10100000u;
      control = alpha | color;
    }
  }
  for (uint32_t target = 0; target < kRenderTargets; target++) {
    SetBlendControl(target, control);
  }
}

// After a color blend state (72, 76, 80) or an alpha blend state (84, 88,
// 92): the library rewrites the blend controls only while blending is on
// (and, for the alpha states, separate).
void UpdateBlendAfterFactor(bool alpha_state) {
  if (!StateKnown(rs::kBlendEnable)) {
    ForgetGroup(Group::kBlend);
    return;
  }
  if ((StateValue(rs::kBlendEnable) & 1) == 0) {
    return;
  }
  if (!StateKnown(rs::kSeparateAlphaBlendEnable)) {
    ForgetGroup(Group::kBlend);
    return;
  }
  const bool separate = (StateValue(rs::kSeparateAlphaBlendEnable) & 1) != 0;
  if (alpha_state && !separate) {
    return;
  }
  UpdateBlendControls(true, separate);
}

// The polygon offset enables (raster control bits 11 and 12, front and
// back): on when the side's scale or offset isn't 0.
void UpdatePolygonOffsetEnables() {
  const auto enable_bit = [](Register scale, Register offset, uint32_t shift) {
    const RegisterWord& s = Reg(scale);
    const RegisterWord& o = Reg(offset);
    const bool scale_set = s.known == ~0u && !(std::bit_cast<float>(s.value) == 0.0f);
    const bool offset_set = o.known == ~0u && !(std::bit_cast<float>(o.value) == 0.0f);
    if (scale_set || offset_set) {
      SetField(Register::kRasterControl, shift, 1, 1);
    } else if (s.known == ~0u && o.known == ~0u) {
      SetField(Register::kRasterControl, shift, 1, 0);
    } else {
      ForgetBits(Register::kRasterControl, 1u << shift);
    }
  };
  enable_bit(Register::kPolygonOffsetFrontScale, Register::kPolygonOffsetFrontOffset, 11);
  enable_bit(Register::kPolygonOffsetBackScale, Register::kPolygonOffsetBackOffset, 12);
}

// The register bits render state `state` sets (its setter in the library's
// table at 0x82628848).
void ApplyRenderState(uint32_t state, uint32_t value) {
  switch (state) {
    // Depth and stencil tests.
    case rs::kDepthEnable:
      UpdateDepthEnable();
      break;
    case rs::kStencilEnable:
      UpdateStencilEnable();
      break;
    case rs::kDepthWriteEnable:
      SetField(Register::kDepthControl, 2, 1, value);
      break;
    case rs::kDepthFunction:
      SetField(Register::kDepthControl, 4, 3, value);
      break;
    case rs::kTwoSidedStencil:
      SetField(Register::kDepthControl, 7, 1, value);
      break;
    case rs::kStencilFunction:
      SetField(Register::kDepthControl, 8, 3, value);
      break;
    case rs::kStencilFail:
      SetField(Register::kDepthControl, 11, 3, value);
      break;
    case rs::kStencilPass:
      SetField(Register::kDepthControl, 14, 3, value);
      break;
    case rs::kStencilDepthFail:
      SetField(Register::kDepthControl, 17, 3, value);
      break;
    case rs::kBackStencilFunction:
      SetField(Register::kDepthControl, 20, 3, value);
      break;
    case rs::kBackStencilFail:
      SetField(Register::kDepthControl, 23, 3, value);
      break;
    case rs::kBackStencilPass:
      SetField(Register::kDepthControl, 26, 3, value);
      break;
    case rs::kBackStencilDepthFail:
      SetField(Register::kDepthControl, 29, 3, value);
      break;
    case rs::kStencilReference:
      SetField(Register::kStencil, 0, 8, value);
      break;
    case rs::kStencilMask:
      SetField(Register::kStencil, 8, 8, value);
      break;
    case rs::kStencilWriteMask:
      SetField(Register::kStencil, 16, 8, value);
      break;
    case rs::kBackStencilReference:
      SetField(Register::kBackStencil, 0, 8, value);
      break;
    case rs::kBackStencilMask:
      SetField(Register::kBackStencil, 8, 8, value);
      break;
    case rs::kBackStencilWriteMask:
      SetField(Register::kBackStencil, 16, 8, value);
      break;

    // Rasterizing.
    case rs::kCullMode:
      SetField(Register::kRasterControl, 0, 3, value);
      break;
    case rs::kFillMode:
      SetField(Register::kRasterControl, 3, 8, value);
      break;
    case rs::kMultisampleEnable:
      SetField(Register::kRasterControl, 15, 1, value);
      break;
    case rs::kPrimitiveResetEnable:
      SetField(Register::kRasterControl, 21, 1, value);
      break;
    case rs::kSlopeScaleDepthBias: {
      const float scale = std::bit_cast<float>(value) * kFixedPointScale;
      SetFloat(Register::kPolygonOffsetFrontScale, scale);
      SetFloat(Register::kPolygonOffsetBackScale, scale);
      UpdatePolygonOffsetEnables();
      break;
    }
    case rs::kDepthBias:
      SetWord(Register::kPolygonOffsetFrontOffset, value);
      SetWord(Register::kPolygonOffsetBackOffset, value);
      UpdatePolygonOffsetEnables();
      break;
    case rs::kClipPlaneEnable:
      SetFieldUnmasked(Register::kClipControl, 0x3F, value);
      break;
    case rs::kViewportEnable:
      SetWord(Register::kViewportTransform, value != 0 ? 0x43F : 0x400);
      SetField(Register::kClipControl, 16, 1, value == 0 ? 1 : 0);  // clipping off
      break;
    case rs::kHalfPixelOffset:
      SetField(Register::kHalfPixelOffset, 0, 1, value);
      break;
    case rs::kPrimitiveResetIndex:
      SetWord(Register::kPrimitiveResetIndex, value);
      break;
    case rs::kGuardBandX:
      SetWord(Register::kGuardBandHorizontal, value);
      break;
    case rs::kGuardBandY:
      SetWord(Register::kGuardBandVertical, value);
      break;
    case rs::kDiscardBandX:
      SetWord(Register::kDiscardBandHorizontal, value);
      break;
    case rs::kDiscardBandY:
      SetWord(Register::kDiscardBandVertical, value);
      break;
    case rs::kMultisampleMask:
      SetWord(Register::kMultisampleMask, value & 0xFFFF);
      break;

    // Points: sizes in 12.4 fixed point (the point size a radius).
    case rs::kPointSize: {
      const uint32_t size = uint32_t(base::TruncateToInt32(std::bit_cast<float>(value) * kPointSizeScale));
      SetWord(Register::kPointSize, (size & 0xFFFF) << 16 | (size & 0xFFFF));
      break;
    }
    case rs::kPointSizeMin:
      SetField(Register::kPointLimits, 0, 16,
               uint32_t(base::TruncateToInt32(std::bit_cast<float>(value) * kFixedPointScale)));
      break;
    case rs::kPointSizeMax:
      SetField(Register::kPointLimits, 16, 16,
               uint32_t(base::TruncateToInt32(std::bit_cast<float>(value) * kFixedPointScale)));
      break;

    // Tessellation.
    case rs::kTessellationControl:
      SetField(Register::kTessellationControl, 0, 2, value);
      break;
    case rs::kMinTessellationLevel:
      SetWord(Register::kMinTessellationLevel, value);
      break;
    case rs::kMaxTessellationLevel:
      SetWord(Register::kMaxTessellationLevel, value);
      break;

    // Alpha test and alpha to mask.
    case rs::kAlphaFunction:
      SetField(Register::kColorControl, 0, 3, value);
      break;
    case rs::kAlphaTestEnable:
      SetField(Register::kColorControl, 3, 1, value);
      break;
    case rs::kAlphaToMaskEnable:
      SetField(Register::kColorControl, 4, 1, value);
      break;
    case rs::kAlphaToMaskOffsets:
      SetField(Register::kColorControl, 24, 8, value);
      break;
    case rs::kAlphaReference:
      SetFloat(Register::kAlphaReference, float(value) * kByteToUnit);
      break;

    // Hi-stencil.
    case rs::kHiStencilWriteEnable:
      SetField(Register::kHiStencil, 2, 1, value);
      break;
    case rs::kHiStencilEnable:
      SetField(Register::kHiStencil, 3, 1, value);
      break;
    case rs::kHiStencilFunction:
      SetField(Register::kHiStencil, 5, 1, value);
      break;
    case rs::kHiStencilReference:
      SetField(Register::kHiStencil, 8, 8, value);
      break;

    // Blending.
    case rs::kBlendEnable:
      // Off (0) needs nothing else; on takes the separate alpha choice.
      if (value != 0 && !StateKnown(rs::kSeparateAlphaBlendEnable)) {
        ForgetGroup(Group::kBlend);
        break;
      }
      UpdateBlendControls(value != 0, (StateValue(rs::kSeparateAlphaBlendEnable) & 1) != 0);
      break;
    case rs::kSeparateAlphaBlendEnable:
      if (!StateKnown(rs::kBlendEnable)) {
        ForgetGroup(Group::kBlend);
        break;
      }
      UpdateBlendControls((StateValue(rs::kBlendEnable) & 1) != 0, value != 0);
      break;
    case rs::kSourceBlend:
    case rs::kDestinationBlend:
    case rs::kBlendOperation:
      UpdateBlendAfterFactor(false);
      break;
    case rs::kSourceBlendAlpha:
    case rs::kDestinationBlendAlpha:
    case rs::kBlendOperationAlpha:
      UpdateBlendAfterFactor(true);
      break;
    case rs::kBlendFactor:
      // A byte a channel: alpha, red, green, blue from the top.
      SetFloat(Register::kBlendRed, float((value >> 16) & 0xFF) * kByteToUnit);
      SetFloat(Register::kBlendGreen, float((value >> 8) & 0xFF) * kByteToUnit);
      SetFloat(Register::kBlendBlue, float(value & 0xFF) * kByteToUnit);
      SetFloat(Register::kBlendAlpha, float(value >> 24) * kByteToUnit);
      break;

    default:
      if (state >= rs::kColorWriteMask0 && state < rs::kColorWriteMask0 + 4 * kRenderTargets) {
        UpdateColorWriteMask((state - rs::kColorWriteMask0) / 4);
      } else if (state >= rs::kWrapping0 && state < rs::kWrapping0 + 64) {
        // A nibble each: 244-272 the first register, 276-304 the second.
        const uint32_t index = (state - rs::kWrapping0) / 4;
        const uint32_t shift = 4 * (index & 7);
        SetFieldUnmasked(index < 8 ? Register::kWrapping0 : Register::kWrapping1, 0xFu << shift,
                         value << shift);
      } else if (state >= rs::kHighPrecisionBlend0 &&
                 state < rs::kHighPrecisionBlend0 + 4 * kRenderTargets) {
        // High precision blending: the library rewrites the bound target's
        // format bits in its header and its info register.
        ApplyHighPrecisionBlend((state - rs::kHighPrecisionBlend0) / 4, value);
      }
      // 0-36 do nothing; 184, 228, 380 and 384 only keep the value in the
      // library's own words; 200 is the scissor (SetScissorEnable).
      break;
  }
}

}  // namespace

namespace {

// --- Sampler states and textures: the texture fetch constants ---

namespace ss = sampler_state;

// The library's anisotropy table: the fetch constant's anisotropy field per
// max anisotropy state ([0x82013348], read through guest memory as the library
// reads it, past its end too).
constexpr uint32_t kAnisotropyTable = 0x82013348;
constexpr float kLodBiasScale = 32.0f;          // [0x820029A4]: 5.5 fixed point
constexpr float kAnisotropyBiasScale = -8.0f;   // [0x82000F10]

// The fetch constant words SetTexture takes from the texture's header and
// the bits it keeps from the sampler states.
constexpr uint32_t kKeptWord0 = 0x003FFC00;  // the address modes and more
constexpr uint32_t kKeptWord1 = 0x00000800;  // the point border choice
constexpr uint32_t kKeptWord3 = 0x7FF80000;  // the filters and anisotropy
constexpr uint32_t kHeaderWord4 = 0x000003FC;  // the mip levels (then clamped)
constexpr uint32_t kKeptWord5 = 0x000001FF;  // border, trilinear, anisotropy bias
// Where in the texture object its fetch constant template starts.
constexpr uint32_t kTextureHeader = 28;

bool Known(const RegisterWord& word, uint32_t mask) { return (word.known & mask) == mask; }

// RegisterWord versions of the register helpers above.
void SetBits(RegisterWord& word, uint32_t shift, uint32_t width, uint32_t value) {
  const uint32_t mask = (width >= 32 ? ~0u : (1u << width) - 1) << shift;
  word.value = (word.value & ~mask) | ((value << shift) & mask);
  word.known |= mask;
}
void ForgetBits(RegisterWord& word, uint32_t shift, uint32_t width) {
  word.known &= ~((width >= 32 ? ~0u : (1u << width) - 1) << shift);
}

RegisterWord* FetchConstant(uint32_t sampler) { return g_state.fetch_constants[sampler]; }

bool SamplerByteKnown(uint32_t sampler, SamplerByte which) {
  return g_state.known_sampler_bytes[sampler][uint32_t(which)];
}
uint32_t SamplerByteValue(uint32_t sampler, SamplerByte which) {
  return g_state.sampler_bytes[sampler][uint32_t(which)];
}
void SetSamplerByte(uint32_t sampler, SamplerByte which, uint32_t value) {
  g_state.sampler_bytes[sampler][uint32_t(which)] = value & 0xFF;
  g_state.known_sampler_bytes[sampler][uint32_t(which)] = true;
}

// A texture address from its header as the GPU takes it: the 0x1000 the
// library adds for addresses from 0xE0000000 up (physical memory mapped with
// 4 KB pages), the top three bits dropped.
uint32_t FetchAddress(uint32_t header_word, uint32_t address_mask) {
  return (((header_word >> 20) + 0x200) & 0x1000) + (header_word & address_mask);
}

// The bound texture's mip levels from its header word 4 (max in bits 2-5,
// min in bits 6-9), clamped by the max and min mip level states: the larger
// of the max levels, the smaller of the min levels.
void UpdateMaxMipLevel(uint32_t sampler, uint32_t header_word4) {
  RegisterWord& word4 = FetchConstant(sampler)[4];
  if (!SamplerByteKnown(sampler, SamplerByte::kMaxMipLevel)) {
    ForgetBits(word4, 2, 4);
    return;
  }
  SetBits(word4, 2, 4,
          std::max((header_word4 >> 2) & 0xF, SamplerByteValue(sampler, SamplerByte::kMaxMipLevel)));
}
void UpdateMinMipLevel(uint32_t sampler, uint32_t header_word4) {
  RegisterWord& word4 = FetchConstant(sampler)[4];
  if (!SamplerByteKnown(sampler, SamplerByte::kMinMipLevel)) {
    ForgetBits(word4, 6, 4);
    return;
  }
  SetBits(word4, 6, 4,
          std::min((header_word4 >> 6) & 0xF, SamplerByteValue(sampler, SamplerByte::kMinMipLevel)));
}

// The Z filter bits (word 4 bits 0 and 1) after a filter state: from the
// Z filter byte `z` (untruncated as the setter has it) and word 3's filter
// bits. z / 4 picks per bit: 0 the filters (word 3 bits 19 and 21), 1 the
// byte's own low bits.
void UpdateZFilter(uint8_t* /*base*/, uint32_t sampler, bool z_known, uint32_t z) {
  RegisterWord* words = FetchConstant(sampler);
  const uint32_t filter_bits = 0xFFE80000;  // word 3 bits 19 and 21-31
  if (!z_known || !Known(words[3], filter_bits)) {
    ForgetBits(words[4], 0, 2);
    return;
  }
  const uint32_t w3 = words[3].value;
  const uint32_t filters = ((w3 >> 19) & 1) | (((w3 >> 21) & 0x7FF) << 1);
  const uint32_t mask = (z >> 2) - 1;
  SetBits(words[4], 0, 2, (filters & mask) + (z & ~mask));
}

// The mag or min filter (word 3 bits 19-20 or 21-22, and the anisotropy
// field bits 25-27): bit 2 of the state turns anisotropic filtering on for it
// (word 4 bit 10 or 11); the anisotropy field is the table's value for the
// max anisotropy state while either filter is anisotropic.
void SetFilter(uint8_t* base, uint32_t sampler, bool mag, uint32_t value) {
  RegisterWord* words = FetchConstant(sampler);
  const uint32_t anisotropic = value >> 2;
  const uint32_t own_bit = mag ? 10 : 11, other_bit = mag ? 11 : 10;
  const bool other_known = Known(words[4], 1u << other_bit);
  const uint32_t other = (words[4].value >> other_bit) & 1;
  SetBits(words[4], own_bit, 1, anisotropic);
  const uint32_t shift = mag ? 6 : 4;  // where the table value sits in the combined bits
  const uint32_t filter_shift = mag ? 19 : 21;
  SetBits(words[3], filter_shift, 2, anisotropic | value);
  if (other_known && SamplerByteKnown(sampler, SamplerByte::kAnisotropy)) {
    uint32_t level = guest::LoadU32(
        base, kAnisotropyTable + 4 * SamplerByteValue(sampler, SamplerByte::kAnisotropy));
    level &= ~((other | anisotropic) - 1);
    const uint32_t combined = (level << shift) | anisotropic | value;
    SetBits(words[3], 25, 3, combined >> shift);
  } else {
    ForgetBits(words[3], 25, 3);
  }
  UpdateZFilter(base, sampler, SamplerByteKnown(sampler, SamplerByte::kZFilter),
                SamplerByteValue(sampler, SamplerByte::kZFilter));
}

// One of the Z filter byte's bits (bit 0 mag, 1 min, 2 separate Z filtering):
// the value ORed in unmasked as the library does, then the Z filter bits.
void SetZFilterBit(uint8_t* base, uint32_t sampler, uint32_t bit, uint32_t value) {
  const bool known = SamplerByteKnown(sampler, SamplerByte::kZFilter);
  const uint32_t z = (SamplerByteValue(sampler, SamplerByte::kZFilter) & ~(1u << bit)) |
                     (value << bit);
  UpdateZFilter(base, sampler, known, z);
  if (known) {
    SetSamplerByte(sampler, SamplerByte::kZFilter, z);
  }
}

// The fetch constant bits sampler state `state` sets (its setter in the
// library's table, after the render states').
void ApplySamplerState(uint8_t* base, uint32_t sampler, uint32_t state, uint32_t value) {
  RegisterWord* words = FetchConstant(sampler);
  const State& s = g_state;
  switch (state) {
    case ss::kAddressU:
      SetBits(words[0], 10, 3, value);
      break;
    case ss::kAddressV:
      SetBits(words[0], 13, 3, value);
      break;
    case ss::kAddressW:
      SetBits(words[0], 16, 3, value);
      break;
    case ss::kBorderColor:
      SetBits(words[5], 0, 2, value != 0 ? 1 : 0);  // white or black border
      break;
    case ss::kMagFilter:
      SetFilter(base, sampler, true, value);
      break;
    case ss::kMinFilter:
      SetFilter(base, sampler, false, value);
      break;
    case ss::kMipFilter:
      SetBits(words[3], 23, 2, value);
      break;
    case ss::kMipLodBias:
      SetBits(words[4], 12, 10,
              uint32_t(base::TruncateToInt64(std::bit_cast<float>(value) * kLodBiasScale)));
      break;
    case ss::kMaxMipLevel:
    case ss::kMinMipLevel: {
      const bool max = state == ss::kMaxMipLevel;
      SetSamplerByte(sampler, max ? SamplerByte::kMaxMipLevel : SamplerByte::kMinMipLevel, value);
      if (!s.known_textures[sampler]) {
        ForgetBits(words[4], max ? 2 : 6, 4);
      } else if (s.textures[sampler] != 0) {
        // Against the bound texture's levels, with the state's whole value.
        const uint32_t header4 = guest::LoadU32(base, s.textures[sampler] + kTextureHeader + 16);
        const uint32_t levels = max ? (header4 >> 2) & 0xF : (header4 >> 6) & 0xF;
        SetBits(words[4], max ? 2 : 6, 4, max ? std::max(levels, value) : std::min(levels, value));
      }
      break;
    }
    case ss::kMaxAnisotropy:
      SetSamplerByte(sampler, SamplerByte::kAnisotropy, value);
      // Only while a filter is anisotropic (word 4 bit 11 or 10).
      if (Known(words[4], 0xC00) && (words[4].value & 0xC00) == 0) {
        break;
      }
      if ((words[4].value & words[4].known & 0xC00) != 0) {
        SetBits(words[3], 25, 3, guest::LoadU32(base, kAnisotropyTable + 4 * value));
      } else {
        ForgetBits(words[3], 25, 3);
      }
      break;
    case ss::kMagFilterZ:
      SetZFilterBit(base, sampler, 0, value);
      break;
    case ss::kMinFilterZ:
      SetZFilterBit(base, sampler, 1, value);
      break;
    case ss::kSeparateZFilterEnable:
      SetZFilterBit(base, sampler, 2, value);
      break;
    case ss::kTrilinearThreshold:
      SetBits(words[5], 3, 2, value);
      break;
    case ss::kAnisotropyBias:
      SetBits(words[5], 5, 4,
              uint32_t(base::TruncateToInt64(std::bit_cast<float>(value) * kAnisotropyBiasScale)));
      break;
    case ss::kHorizontalGradientBias:
      SetBits(words[4], 22, 5, value);
      break;
    case ss::kVerticalGradientBias:
      SetBits(words[4], 27, 5, value);
      break;
    case ss::kWhiteBorderAlpha:
      SetBits(words[5], 2, 1, value);
      break;
    case ss::kPointBorderEnable:
      SetBits(words[1], 11, 1, value == 0 ? 1 : 0);
      break;
    default:
      break;
  }
}

// SetTexture's fetch constant: the texture header's words with the sampler
// states' bits kept, its mip levels clamped by the states.
void BuildFetchConstant(uint8_t* base, uint32_t sampler, uint32_t texture) {
  RegisterWord* words = FetchConstant(sampler);
  uint32_t header[kFetchConstantWords];
  for (uint32_t k = 0; k < kFetchConstantWords; k++) {
    header[k] = guest::LoadU32(base, texture + kTextureHeader + 4 * k);
  }
  const auto merge = [](RegisterWord& word, uint32_t from_header, uint32_t kept) {
    word.value = (from_header & ~kept) | (word.value & kept);
    word.known = ~kept | (word.known & kept);
  };
  merge(words[0], header[0], kKeptWord0);
  merge(words[1], FetchAddress(header[1], 0x1FFFFFFF), kKeptWord1);
  words[2] = {header[2], ~0u};
  merge(words[3], header[3], kKeptWord3);
  merge(words[4], header[4], ~kHeaderWord4);
  merge(words[5], FetchAddress(header[5], 0x1FFFFE00), kKeptWord5);
  UpdateMaxMipLevel(sampler, header[4]);
  UpdateMinMipLevel(sampler, header[4]);
}

}  // namespace

const char* GroupName(Group group) {
  return uint32_t(group) < kGroupCount ? kGroupNames[uint32_t(group)] : "?";
}

const State& Current() { return g_state; }

uint32_t RegisterNumber(Register reg) { return kRegisters[uint32_t(reg)].number; }
const char* RegisterName(Register reg) { return kRegisters[uint32_t(reg)].name; }

bool DrawsFromApi() { return SBX_GET(device_draws_from_api); }

void MergeRegisters(uint32_t* register_values) {
  if (!DrawsFromApi()) {
    return;
  }
  const State& s = g_state;
  for (uint32_t r = 0; r < kRegisterCount; r++) {
    const RegisterWord& word = s.registers[r];
    uint32_t& value = register_values[kRegisters[r].number];
    value = (value & ~word.known) | (word.value & word.known);
  }
  for (uint32_t i = 0; i < kRenderTargets; i++) {
    if (s.known_blend[i]) {
      register_values[kBlendControlRegisters[i]] = s.blend_controls[i];
    }
  }
  for (uint32_t i = 0; i < kTextureSamplers; i++) {
    for (uint32_t k = 0; k < kFetchConstantWords; k++) {
      const RegisterWord& word = s.fetch_constants[i][k];
      uint32_t& value = register_values[kFetchConstantRegister + kFetchConstantWords * i + k];
      value = (value & ~word.known) | (word.value & word.known);
    }
  }
  for (uint32_t i = 0; i < kStreams; i++) {
    for (uint32_t k = 0; k < 2; k++) {
      const RegisterWord& word = s.vertex_fetch[i][k];
      const uint32_t at = (library::kVertexFetch - 8 * i + 4 * k - library::kFetchConstants) / 4;
      uint32_t& value = register_values[kFetchConstantRegister + at];
      value = (value & ~word.known) | (word.value & word.known);
    }
  }
}

void MergedRegisterNumbers(std::vector<uint32_t>& out) {
  for (uint32_t r = 0; r < kRegisterCount; r++) {
    out.push_back(kRegisters[r].number);
  }
  out.insert(out.end(), std::begin(kBlendControlRegisters), std::end(kBlendControlRegisters));
  // The texture and vertex fetch constants: all of the fetch constant block.
  for (uint32_t i = 0; i < 32 * kFetchConstantWords; i++) {
    out.push_back(kFetchConstantRegister + i);
  }
  for (uint32_t i = 0; i < kStreams; i++) {
    for (uint32_t k = 0; k < 2; k++) {
      out.push_back(kFetchConstantRegister +
                    (library::kVertexFetch - 8 * i + 4 * k - library::kFetchConstants) / 4);
    }
  }
}

uint32_t LibraryWord(uint8_t* base, uint32_t device, uint32_t offset) {
  const State& s = g_state;
  if (DrawsFromApi()) {
    if (offset >= library::kRenderTargets &&
        offset < library::kRenderTargets + 4 * kRenderTargets && offset % 4 == 0) {
      const uint32_t i = (offset - library::kRenderTargets) / 4;
      if (s.known_render_targets[i]) {
        return s.render_targets[i];
      }
    }
    switch (offset) {
      case library::kDepthStencil:
        if (s.known_depth_stencil) {
          return s.depth_stencil;
        }
        break;
      case library::kVertexShader:
        if (s.known_shaders[0]) {
          return s.vertex_shader;
        }
        break;
      case library::kPixelShader:
        if (s.known_shaders[1]) {
          return s.pixel_shader;
        }
        break;
      case library::kVertexDeclaration:
        if (s.known_declaration) {
          return s.vertex_declaration;
        }
        break;
      case library::kIndexBuffer:
        if (s.known_indices) {
          return s.index_buffer;
        }
        break;
      case library::kScissorEnable:
        if (s.known_scissor_enable) {
          return s.scissor_enable ? 1 : 0;
        }
        break;
      case library::kScissorRect:
      case library::kScissorRect + 4:
      case library::kScissorRect + 8:
      case library::kScissorRect + 12:
        if (s.known_scissor) {
          const int32_t sides[4] = {s.scissor.left, s.scissor.top, s.scissor.right,
                                    s.scissor.bottom};
          return uint32_t(sides[(offset - library::kScissorRect) / 4]);
        }
        break;
      default:
        break;
    }
  }
  return guest::LoadU32(base, device + offset);
}

bool CopyFloatConstants(Stage stage, uint32_t first, uint32_t count, uint32_t* out,
                        bool& changed) {
  if (!DrawsFromApi()) {
    return false;
  }
  const uint32_t s = uint32_t(stage);
  for (uint32_t i = 0; i < count; i++) {
    if (first + i >= kFloatConstants || !g_state.known_float_constants[s][first + i]) {
      return false;
    }
  }
  for (uint32_t i = 0; i < count; i++) {
    const uint8_t* bytes = g_state.float_constants[s][first + i];
    for (uint32_t k = 0; k < 4; k++) {
      const uint32_t word = (uint32_t(bytes[4 * k]) << 24) | (uint32_t(bytes[4 * k + 1]) << 16) |
                            (uint32_t(bytes[4 * k + 2]) << 8) | bytes[4 * k + 3];
      changed |= out[4 * i + k] != word;
      out[4 * i + k] = word;
    }
  }
  return true;
}

void SetRenderState(uint32_t state, uint32_t value) {
  const uint32_t index = state / 4;
  if (index >= kRenderStates) {
    return;
  }
  g_state.render_states[index] = value;
  g_state.known_render_states[index] = true;
  ApplyRenderState(state, value);
}

void SetSamplerState(uint8_t* base, uint32_t sampler, uint32_t state, uint32_t value) {
  const uint32_t index = state / 4;
  if (sampler >= kSamplers || index >= kSamplerStates) {
    return;
  }
  g_state.sampler_states[sampler][index] = value;
  if (sampler < kTextureSamplers) {
    ApplySamplerState(base, sampler, state, value);
  }
}

void SetBlendControl(uint32_t target, uint32_t value) {
  if (target >= kRenderTargets) {
    return;
  }
  g_state.blend_controls[target] = value;
  g_state.known_blend[target] = true;
}

void SetTexture(uint8_t* base, uint32_t sampler, uint32_t texture) {
  if (sampler >= kSamplers) {
    return;
  }
  g_state.textures[sampler] = texture;
  g_state.known_textures[sampler] = true;
  // Unbinding (0) leaves the fetch constant as it is.
  if (sampler < kTextureSamplers && texture != 0) {
    BuildFetchConstant(base, sampler, texture);
  }
}

void SetVertexShader(uint32_t shader) {
  g_state.vertex_shader = shader;
  g_state.known_shaders[0] = true;
}

void SetPixelShader(uint32_t shader) {
  g_state.pixel_shader = shader;
  g_state.known_shaders[1] = true;
}

void SetVertexDeclaration(uint32_t declaration) {
  g_state.vertex_declaration = declaration;
  g_state.known_declaration = true;
  g_state.vertex_fetch_dirty = g_state.known_vertex_fetch_dirty = true;
}

void SetStreamSource(uint32_t stream, uint32_t buffer, uint32_t offset, uint32_t stride) {
  if (stream >= kStreams) {
    return;
  }
  g_state.streams[stream] = {buffer, offset, stride};
  g_state.known_streams[stream] = true;
  // Unbinding (0) doesn't make the next draw make them again.
  if (buffer != 0) {
    g_state.vertex_fetch_dirty = g_state.known_vertex_fetch_dirty = true;
  }
}

void SetIndices(uint32_t index_buffer) {
  g_state.index_buffer = index_buffer;
  g_state.known_indices = true;
}

void SetFloatConstants(Stage stage, uint32_t first, const uint8_t* data, uint32_t count) {
  const uint32_t s = uint32_t(stage);
  for (uint32_t i = 0; i < count && first + i < kFloatConstants; i++) {
    std::memcpy(g_state.float_constants[s][first + i], data + 16 * i, 16);
    g_state.known_float_constants[s][first + i] = true;
  }
}

void SetIntConstants(Stage stage, uint32_t first, const uint8_t* data, uint32_t count) {
  const uint32_t s = uint32_t(stage);
  for (uint32_t i = 0; i < count && first + i < kIntConstants; i++) {
    // The low bytes of x, y and z (big-endian words): count, start, step.
    const uint8_t* vector = data + 16 * i;
    g_state.int_constants[s][first + i] =
        (uint32_t(vector[11]) << 16) | (uint32_t(vector[7]) << 8) | vector[3];
    g_state.known_int_constants[s][first + i] = true;
  }
}

void SetBoolConstants(Stage stage, uint32_t first, const uint8_t* data, uint32_t count) {
  const uint32_t s = uint32_t(stage);
  for (uint32_t i = 0; i < count; i++) {
    // The library keeps 32 a word and wraps within a word's bits by the
    // register's low five bits; past b127 it writes the other stage's words.
    const uint32_t r = (first + i) & (kBoolConstants - 1);
    if (first + i >= kBoolConstants) {
      ForgetGroup(Group::kBoolConstants);
      continue;
    }
    g_state.bool_constants[s][r] = (data[4 * i + 3] & 1) != 0;
    g_state.known_bool_constants[s][r] = true;
  }
}

void SetRenderTarget(uint32_t index, uint32_t surface) {
  if (index >= kRenderTargets) {
    return;
  }
  g_state.render_targets[index] = surface;
  g_state.known_render_targets[index] = true;
  UpdateColorWriteMask(index);
  UpdateColorInfo(index);
}

void SetDepthStencil(uint32_t surface) {
  g_state.depth_stencil = surface;
  g_state.known_depth_stencil = true;
  UpdateDepthEnable();
  UpdateStencilEnable();
  // The depth info and hi-stencil registers: the surface's own words, or
  // without one the hi-stencil's low four bits cleared (the depth info stays).
  // Bits 0 and 1 of the hi-stencil are the draw's (it sets them from the
  // pixel shader), never known here.
  if (surface != 0) {
    SetWord(Register::kDepthInfo, GuestWord(surface + kSurfaceInfoWord));
    RegisterWord& hi_stencil = Reg(Register::kHiStencil);
    hi_stencil.value = (GuestWord(surface + kSurfaceHiStencilWord) & ~3u) | (hi_stencil.value & 3);
    hi_stencil.known = ~3u;
  } else {
    SetField(Register::kHiStencil, 2, 2, 0);
  }
}

void SetViewport(uint8_t* base, const Viewport& viewport) {
  State& s = g_state;
  // Clamped to render target 0, or without one the depth surface; the
  // library ignores a viewport with neither. Unknown targets: what it does
  // can't be told.
  uint32_t surface = 0;
  if (s.known_render_targets[0] && s.render_targets[0] != 0) {
    surface = s.render_targets[0];
  } else if (s.known_render_targets[0] && s.known_depth_stencil) {
    surface = s.depth_stencil;
    if (surface == 0) {
      return;
    }
  } else {
    s.known_viewport = false;
    return;
  }
  if (s.tiling) {
    // Clamped to the tiling's surface, which the library keeps to itself.
    s.viewport = viewport;
    s.known_viewport = false;
    return;
  }
  const uint32_t size = guest::LoadU32(base, surface + library::kSurfaceSize);
  const uint32_t width_limit = ((size >> 18) & 0x3FFF) + 1;
  const uint32_t height_limit = ((size >> 3) & 0x7FFF) + 1;
  const uint32_t right = std::min(viewport.x + viewport.width, width_limit);
  const uint32_t bottom = std::min(viewport.y + viewport.height, height_limit);
  s.viewport = viewport;
  s.viewport.width = right - viewport.x;
  s.viewport.height = bottom - viewport.y;
  s.known_viewport = true;
}

void SetScissorEnable(bool enable) {
  g_state.scissor_enable = enable;
  g_state.known_scissor_enable = true;
}

void SetScissorRect(const ScissorRect& rect) {
  g_state.scissor = rect;
  g_state.known_scissor = true;
}

void BeginTiling() {
  // The library sets its own viewport and scissor for the tiles, and may
  // move the surfaces' tile memory.
  g_state.tiling = true;
  ForgetGroup(Group::kViewport);
  ForgetGroup(Group::kScissor);
  ForgetSurfaceInfo();
}

void EndTiling() {
  g_state.tiling = false;
  ForgetGroup(Group::kViewport);
  ForgetGroup(Group::kScissor);
  ForgetSurfaceInfo();
}

void ForgetGroup(Group group) {
  State& s = g_state;
  switch (group) {
    case Group::kShaders:
      s.known_shaders[0] = s.known_shaders[1] = false;
      break;
    case Group::kVertexDeclaration:
      s.known_declaration = false;
      s.known_vertex_fetch_dirty = false;  // set past the device: made again at the draw
      break;
    case Group::kStreams:
      s.known_streams.reset();
      s.known_vertex_fetch_dirty = false;
      break;
    case Group::kIndices:
      s.known_indices = false;
      break;
    case Group::kTextures:
      s.known_textures.reset();
      break;
    case Group::kBlend:
      s.known_blend.reset();
      break;
    case Group::kFloatConstants:
      s.known_float_constants[0].reset();
      s.known_float_constants[1].reset();
      break;
    case Group::kIntConstants:
      s.known_int_constants[0].reset();
      s.known_int_constants[1].reset();
      break;
    case Group::kBoolConstants:
      s.known_bool_constants[0].reset();
      s.known_bool_constants[1].reset();
      break;
    case Group::kTargets:
      s.known_render_targets.reset();
      s.known_depth_stencil = false;
      ForgetSurfaceInfo();
      break;
    case Group::kViewport:
      s.known_viewport = false;
      break;
    case Group::kScissor:
      s.known_scissor_enable = false;
      s.known_scissor = false;
      break;
    case Group::kRenderStates:
      s.known_render_states.reset();
      for (RegisterWord& word : s.registers) {
        word.known = 0;
      }
      break;
    case Group::kSamplerStates:
      for (uint32_t i = 0; i < kTextureSamplers; i++) {
        for (RegisterWord& word : s.fetch_constants[i]) {
          word.known = 0;
        }
        s.known_sampler_bytes[i].reset();
      }
      break;
    case Group::kVertexFetch:
      for (auto& words : s.vertex_fetch) {
        words[0].known = words[1].known = 0;
      }
      s.known_vertex_fetch_dirty = false;
      break;
    case Group::kCount:
      break;
  }
}

void ForgetAll() {
  for (uint32_t g = 0; g < kGroupCount; g++) {
    ForgetGroup(Group(g));
  }
}

namespace {

// The vertex fetch constants as a draw makes them when a stream or the
// declaration changed since the last (DrawVertices and DrawIndexedVertices;
// inline draws send their own and leave the next draw to make them): for
// each stream the declaration reads up to its last, from the stream's
// buffer header (its address and size words) and offset; streams without a
// buffer keep theirs.
void MakeVertexFetch(uint8_t* base, DrawKind kind) {
  State& s = g_state;
  if (kind == DrawKind::kInlineVertices || kind == DrawKind::kInlineIndexed) {
    s.vertex_fetch_dirty = s.known_vertex_fetch_dirty = true;
    return;
  }
  const bool dirty = s.vertex_fetch_dirty, dirty_known = s.known_vertex_fetch_dirty;
  s.vertex_fetch_dirty = false;
  s.known_vertex_fetch_dirty = true;
  if (dirty_known && !dirty) {
    return;
  }
  if (!dirty_known || !s.known_declaration) {
    for (auto& words : s.vertex_fetch) {
      words[0].known = words[1].known = 0;
    }
    return;
  }
  if (s.vertex_declaration == 0) {
    return;
  }
  // The declaration's last stream (the game's declarations read streams 0-15).
  const uint32_t last_stream = guest::LoadU32(base, s.vertex_declaration + 28);
  for (uint32_t i = 0; i < kStreams && i <= last_stream; i++) {
    if (!s.known_streams[i]) {
      s.vertex_fetch[i][0].known = s.vertex_fetch[i][1].known = 0;
      continue;
    }
    const Stream& stream = s.streams[i];
    if (stream.buffer == 0) {
      continue;
    }
    const uint32_t address = guest::LoadU32(base, stream.buffer + 24) + stream.offset;
    const uint32_t size = guest::LoadU32(base, stream.buffer + 28) - stream.offset;
    s.vertex_fetch[i][0] = {((((address >> 20) + 0x200) & 0x1000)) + (address & 0x1FFFFFFF), ~0u};
    s.vertex_fetch[i][1] = {(size & ~0x30000000u) | 0x10000000u, ~0u};
  }
}

}  // namespace

void Draw(uint8_t* base, DrawKind kind, uint32_t command, bool single) {
  g_draws_in_frame++;
  MakeVertexFetch(base, kind);
  if (!SBX_GET(device_compare)) {
    return;
  }
  const uint32_t device = guest::LoadU32(base, kDevicePointer);
  if (device == 0) {
    return;
  }
  Compare c(base, device);
  CompareShaders(c);
  CompareBuffers(c, kind == DrawKind::kInlineVertices || kind == DrawKind::kInlineIndexed);
  CompareTextures(c);
  CompareConstants(c);
  CompareTargets(c);
  CompareRegisters(c);
  CompareFetchConstants(c);
  CompareVertexFetch(c);
  g_compared++;
  for (uint32_t g = 0; g < kGroupCount; g++) {
    const std::string& first = c.First(g);
    if (first.empty()) {
      continue;
    }
    g_differed[g]++;
    if (g_logged_frame[g] != g_frame) {
      g_logged_frame[g] = g_frame;
      SBX_LOG_INFO("renderer: device: {} differs at draw {} of frame {} ({}command {}): {}",
                   kGroupNames[g], g_draws_in_frame, g_frame, single ? "single " : "", command,
                   first);
    }
  }
}

void EndFrame() {
  g_frame++;
  g_draws_in_frame = 0;
  if (SBX_GET(device_compare) && ++g_frames >= kSummaryFrames) {
    LogSummary();
  }
}

}  // namespace renderer::device
