// A draw's GPU state, read from the graphics library's register and
// constant shadow in the device after its draw call.

#pragma once

#include <cstdint>
#include <vector>
#include "renderer/gpu_defs.h"

namespace renderer {

// The device pointer and fields read directly.
constexpr uint32_t kDevicePointer = 0x8296E1F0;
constexpr uint32_t kDevicePixelShader = 12720, kDeviceVertexShader = 12724;
constexpr uint32_t kDeviceIndexBuffer = 12308;
// Its id at +48; a vertex shader object's +24 holds the id it was last
// patched for.
constexpr uint32_t kDeviceVertexDeclaration = 11664;  // to check
// Patches by sub_822AB028. Render thread.
extern uint32_t g_vertex_shader_patches;
// The last patch's shader object, declaration and the declaration's id.
extern uint32_t g_last_patch[3];
// The last vertex shader patched as a copy in the command buffer
// (sub_822AB028's wrapper in replay_hooks.cpp). object is 0 after a patch
// in place.
struct LoadedVertexShader {
  uint32_t object = 0, declaration_id = 0;
  std::vector<uint8_t> microcode;
};
extern LoadedVertexShader g_loaded_vertex_shader;
// The command whose handler is running (0: none).
extern uint32_t g_current_command;
// Bumped per handler call, to tell one command's library calls from the
// next's.
extern uint32_t g_command_serial;
constexpr uint32_t kDeviceRenderTarget0 = 12312;
// Scissor: enable (render state 200) and rectangle (left, top, right,
// bottom) from SetScissorRect.
constexpr uint32_t kDeviceScissorEnable = 11712, kDeviceScissorRect = 12608;
// c0-c255, 16 bytes each.
constexpr uint32_t kDeviceVertexFloatConstants = 1920, kDevicePixelFloatConstants = 6016;

// Fills regs (host order) with the register blocks the draw path flushes
// and the fetch, bool and loop constants, copying only words marked dirty
// since the last call. Zero regs once before the first call: clearing all
// 80 KB every draw cost ~10% of the render thread.
void ReadRegisters(uint8_t* base, uint32_t device, guest_gpu::RegisterFile& regs);

// Render thread. The library marks shadow writes dirty in three device
// masks (+16 shader state, +24 render state, +32 other state), cleared by
// its draws after flushing. MarkDeviceDirty takes them before a draw
// clears them; the others take the masks given to the flush helpers
// sub_822AABF0 (first register, top bit first) and sub_822AACB0 (top bit
// fetch constant 0). MarkRegistersDirty also marks words changed by hand.
void MarkDeviceDirty(uint64_t shader_state, uint64_t render_state, uint64_t other_state);
void MarkRegistersDirty(uint32_t first_register, uint64_t mask);
void MarkFetchConstantsDirty(uint64_t mask);

// Blocks: 7 register blocks, then fetch, bool, loop constants.
constexpr size_t kRegisterReadBlocks = 10;
struct RegisterReadStats {
  uint64_t calls = 0, calls_changed = 0, words = 0, words_copied = 0, words_changed = 0;
  uint64_t blocks_changed[kRegisterReadBlocks] = {};
};
void ReadRegisters(uint8_t* base, uint32_t device, guest_gpu::RegisterFile& regs,
                   RegisterReadStats& stats);
// Every register ReadRegisters can write (tick replay keeps them per draw).
void ReadRegisterNumbers(std::vector<uint32_t>& out);

// As the graphics library converts it (IM_LOAD, SetTexture, SetStreamSource).
inline uint32_t GpuPhysicalAddress(uint32_t address) {
  return (address & 0x1FFFFFFFu) + (((address >> 20) + 0x200u) & 0x1000u);
}

// Guest physical memory is one 512 MB mapping 4 GB above the virtual base
// (physical membase = mapping base + 4 GB).
constexpr uint64_t kPhysicalMemoryOffset = 0x100000000ull;
constexpr uint32_t kPhysicalMemorySize = 0x20000000u;

inline uint8_t* PhysicalHostAddress(uint8_t* base, uint32_t physical) {
  return base + kPhysicalMemoryOffset + physical;
}

// The readable parts of [start, start + size) as offsets from `start`,
// merged and in order (guest_ranges.cpp).
std::vector<std::pair<uint32_t, uint32_t>> ReadablePhysicalRanges(const uint8_t* start,
                                                                  uint32_t size);

}  // namespace renderer
