// In exclusive mode nothing reads the indexed draw's GPU packets but our kick
// (fences and interrupts only), so the draw (sub_825A3ED0) can be replaced by
// one that keeps only the shader load (sub_822ABA90) and clears the dirty
// masks. Predicated draws keep the library's path: EndTiling reads their
// packets.
//
// --native_renderer_library_packets (default on) keeps the library's draw.
// Leave it on: the replacement assumes a dirty-mask layout that isn't SBX's.
// SBX keeps its shader load in other state (+32) bits 5-8 and the HiZ store
// under shader state (+16) bit 31.

#include "renderer/draw_packets.h"
#include "hooks/native_calls.h"
#include "guest.h"
#include "renderer/renderer.h"
#include "renderer/state.h"

#include "base/log.h"
#include "base/settings.h"

#include <array>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <format>


SBX_SETTING_BOOL(native_renderer_check_draw_writes, false, "Renderer", "Validation",
                 "Device fields the library's draw changes.");
SBX_SETTING_BOOL(native_renderer_library_packets, true, "Renderer", "Debugging",
                 "Lets the library write GPU packets for indexed draws.");

namespace renderer {
namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kDeviceSize = 16384;  // past the last field known (+15156)
constexpr uint32_t kDeviceVertexConstantsDirty = 0;
constexpr uint32_t kDevicePixelConstantsDirty = 8;
constexpr uint32_t kDeviceShaderStateDirty = 16;
constexpr uint32_t kDeviceRenderStateDirty = 24;
constexpr uint32_t kDeviceOtherStateDirty = 32;
constexpr uint32_t kDeviceCommandPointer = 80;
constexpr uint32_t kDeviceTilingFlags = 10928;  // bit 1 (0x2): predicated draws, to check
constexpr uint32_t kDeviceHizState = 11696;
constexpr uint32_t kShaderFence = 8;  // in a shader object
// Shader state dirty bits 49-52 (vertex and pixel shaders): sub_822ABA90.
constexpr uint64_t kShaderBits = 0xFull << 49;

enum Helper { kConstants, kRegisters, kRegisters2, kFetchConstants, kHiz, kDraw, kHelpers };
const char* const kHelperNames[kHelpers] = {
    "constants (sub_822AADE8)",     "register blocks (sub_822AABF0)",
    "register blocks 2 (none in SBX)", "fetch constants (sub_822AACB0)",
    "HiZ (none in SBX)",            "the draw without the shader load (sub_825A3ED0)",
};

struct HelperStats {
  uint64_t calls = 0, segment_ends = 0;
  std::map<uint32_t, uint64_t> changed;  // device offset: calls changing it
};
struct CheckStats {
  std::array<HelperStats, kHelpers> helpers;
  uint64_t draws = 0, predicated = 0, shader_loads = 0;
};
CheckStats g_check;
std::mutex g_mutex;
Clock::time_point g_last_log = Clock::now();
thread_local uint32_t t_segment_ends = 0;  // sub_8229C8D8 calls

bool Checking() {
  return SBX_GET(native_renderer_check_draw_writes);
}

uint8_t* DevicePointer(uint8_t* base, uint32_t device) {
  return REX_RAW_ADDR(device);
}

// Records which device words `call` changed, besides the command pointer.
template <typename Call>
void Checked(Helper helper, uint8_t* base, uint32_t device, Call call) {
  std::vector<uint8_t> before(DevicePointer(base, device),
                              DevicePointer(base, device) + kDeviceSize);
  uint32_t segment_ends = t_segment_ends;
  call();
  const uint8_t* after = DevicePointer(base, device);
  std::lock_guard lock(g_mutex);
  HelperStats& s = g_check.helpers[helper];
  s.calls++;
  if (t_segment_ends != segment_ends) {
    s.segment_ends++;
    return;  // the kick's changes would hide the helper's
  }
  for (uint32_t offset = 0; offset < kDeviceSize; offset += 4) {
    if (offset != kDeviceCommandPointer && std::memcmp(&before[offset], after + offset, 4)) {
      s.changed[offset]++;
    }
  }
}

void LogCheck() {
  CheckStats& c = g_check;
  SBX_LOG_INFO("renderer: draw writes: {} indexed draws ({} predicated, {} with a shader "
               "load)",
               c.draws, c.predicated, c.shader_loads);
  for (int i = 0; i < kHelpers; i++) {
    HelperStats& s = c.helpers[i];
    std::string changed;
    for (auto& [offset, count] : s.changed) {
      changed += std::format(" +{}={}", offset, count);
    }
    SBX_LOG_INFO("renderer: draw writes: {}: {} calls ({} ending a segment, not "
                 "compared); device fields changed:{}",
                 kHelperNames[i], s.calls, s.segment_ends, changed.empty() ? " none" : changed);
  }
  c = {};
}

}  // namespace
}  // namespace renderer

// The packet writers run only under the library's draws and register send
// (with --native_device off or --device_compare on).
#define NATIVE_CHECKED_HELPER(address, helper, mark)                                      \
  extern "C" REX_FUNC(sub_##address) {                                                    \
    REX_FUNC_PROLOGUE();                                                                  \
    mark;                                                                                 \
    if (!renderer::Checking()) {                                                            \
      /* reach: unused with native_device (only from __imp__sub_825A31A0, __imp__sub_825A35F0, __imp__sub_825A3B00, __imp__sub_825A3ED0, sub_822AB8A0) */ \
      __imp__sub_##address(ctx, base);                                                    \
      return;                                                                             \
    }                                                                                     \
    /* reach: unused with native_device (only from __imp__sub_825A31A0, __imp__sub_825A35F0, __imp__sub_825A3B00, __imp__sub_825A3ED0, sub_822AB8A0) */ \
    renderer::Checked(helper, base, ctx.r3.u32, [&] { __imp__sub_##address(ctx, base); }); \
  }

// The draw's packet writers, r3 the device. Their masks (r4; r5 the first
// register) are what the renderer reads again. Register 0x2203 is in the
// 0x2200 block.
NATIVE_CHECKED_HELPER(822AADE8, renderer::kConstants, )
NATIVE_CHECKED_HELPER(822AABF0, renderer::kRegisters,
                      renderer::MarkRegistersDirty(ctx.r5.u32, ctx.r4.u64))
NATIVE_CHECKED_HELPER(822AACB0, renderer::kFetchConstants,
                      renderer::MarkFetchConstantsDirty(ctx.r4.u64))

// Ends the command segment when full (kicks); counted so the check skips it.
extern "C" REX_FUNC(sub_8229C8D8) {
  REX_FUNC_PROLOGUE();
  renderer::t_segment_ends++;
  hooks::NativeDeviceLink_EndSegment(ctx, base);
}

// DrawIndexedVertices (sub_825A3ED0, wrapped in replay_hooks.cpp): r3
// device, r4 primitive type, r5 base vertex, r6 start index, r7 index count.
// Only with --native_device off (draw_hooks.cpp).
// reach: unused with native_device
void renderer::DrawPackets_IndexedDraw(PPCContext& ctx, uint8_t* base) {
  uint32_t device = ctx.r3.u32;
  bool predicated = guest::LoadU8(base, device + kDeviceTilingFlags) & 0x2;
  if (Checking()) {
    bool shader_load = REX_LOAD_U64(device + kDeviceShaderStateDirty) & kShaderBits;
    {
      std::lock_guard lock(g_mutex);
      g_check.draws++;
      g_check.predicated += predicated;
      g_check.shader_loads += shader_load;
      if (auto now = Clock::now(); now - g_last_log >= std::chrono::seconds(5)) {
        g_last_log = now;
        LogCheck();
      }
    }
    if (shader_load) {
      __imp__sub_825A3ED0(ctx, base);  // its writes are expected
    } else {
      Checked(kDraw, base, device, [&] { __imp__sub_825A3ED0(ctx, base); });
    }
    return;
  }
  if (SBX_GET(native_renderer_library_packets) || predicated) {
    __imp__sub_825A3ED0(ctx, base);
    return;
  }
  REX_STORE_U64(device + kDeviceVertexConstantsDirty, 0);
  REX_STORE_U64(device + kDevicePixelConstantsDirty, 0);
  uint64_t shader_state = REX_LOAD_U64(device + kDeviceShaderStateDirty);
  if (shader_state & kShaderBits) {
    // Cleared fences (+8) make the library patch vertex shaders in place
    // instead of copying them into the command buffer.
    for (uint32_t field : {kDeviceVertexShader, kDevicePixelShader}) {
      if (uint32_t shader = guest::LoadU32(base, device + field)) {
        guest::StoreU32(base, shader + kShaderFence, 0);
      }
    }
    PPCContext saved = ctx;
    ctx.r3.u64 = device;
    ctx.r4.u64 = shader_state;
    sub_822ABA90(ctx, base);
    shader_state |= ctx.r3.u64;
    ctx = saved;
  }
  MarkDeviceDirty(shader_state, REX_LOAD_U64(device + kDeviceRenderStateDirty),
                  REX_LOAD_U64(device + kDeviceOtherStateDirty));
  REX_STORE_U64(device + kDeviceShaderStateDirty, 0);
  if (REX_LOAD_U64(device + kDeviceRenderStateDirty) & 0x2) {
    REX_STORE_U64(device + kDeviceHizState, 0xFFFFFFFFFF000000ull);  // lis r11,-256; std
  }
  REX_STORE_U64(device + kDeviceRenderStateDirty, 0);
  REX_STORE_U64(device + kDeviceOtherStateDirty, 0);
}
