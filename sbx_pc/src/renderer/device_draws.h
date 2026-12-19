// The graphics library's draws, answered by renderer::device (--native_device,
// with --device_compare off): DrawVertices, DrawIndexedVertices, the inline
// draws' BeginVertices, BeginIndexedVertices and EndVertices, and
// PatchVertexShader. The device writes what the library's draws write outside
// their GPU commands, exactly as they did (the vertex fetch constants, the
// shader load's registers, fences and patched microcode, the dirty masks
// cleared, a predicated draw's records while tiling), and tells the renderer
// which register words changed; the GPU commands themselves aren't written
// (nothing reads them: the renderer draws from the replayed command list,
// and the GPU link's walk only looks for fences and interrupts).
//
// The game's calls reach these through the library's entry points
// (renderer/replay_hooks.cpp's wrappers, renderer/draw_hooks.cpp's adapters).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace renderer::device {

struct DeviceObject;

using guest::u32_be;

// A pixel shader's info block (its file's; the shader object's copy of the
// file header gives its offset): the words the shader load sends.
struct PixelShaderInfo {
  u32_be program_control;  // GPU register 0x2180's bits (with the vertex shader's)
  u32_be context_misc;     // register 0x2181's bits
  uint8_t unknown_8[8];
  // As the vertex shader's (game::VertexShaderInfo): 0-4 a register count,
  // 5-9 the input count, 17 set: the vertex shader is never remapped.
  u32_be interpolators;
  u32_be unknown_20;
  u32_be interpolator_control;  // register 0x2182
  u32_be flags;                 // 0x10, 0x20: writes color (the output mode stays)
  // A word per input follows: its register in bits 0-7, the vertex shader
  // export it reads in bits 8-11.
};
GUEST_SIZE(PixelShaderInfo, 32);

namespace calls {

using guest::Guest;

// The device's draws. `device`: the library's device object.
void DrawVertices(Guest& g, uint32_t device, uint32_t type, uint32_t start, uint32_t count);
void DrawIndexedVertices(Guest& g, uint32_t device, uint32_t type, int32_t base_vertex,
                         uint32_t start_index, uint32_t count);
// An inline draw: room for `count` vertices of `stride` bytes in the command
// buffer (0 when there's none); the caller copies them there, then calls
// EndVertices.
uint32_t BeginVertices(Guest& g, uint32_t device, uint32_t type, uint32_t count,
                       uint32_t stride);
// The same with indices (`index_format` bit 2: 32-bit); the rooms go to
// `index_out` and `vertex_out` (guest addresses of words). 0, or
// 0x8007000E (out of memory) with both set to 0.
uint32_t BeginIndexedVertices(Guest& g, uint32_t device, uint32_t type, uint32_t min_index,
                              uint32_t vertex_count, uint32_t index_count,
                              uint32_t index_format, uint32_t stride, uint32_t index_out,
                              uint32_t vertex_out);
void EndVertices(Guest& g, uint32_t device);

// Rewrites the vertex shader's fetch instructions in `code` (its own
// microcode or a copy) for the declaration's elements and the stream strides
// at `strides` (a byte a stream, as the device keeps them).
void PatchVertexShader(uint32_t shader, uint32_t code, uint32_t declaration, uint32_t strides);

// Shared with the clears (device_resolves.cpp): the output mode for no pixel
// shader, depth only (registers 0x2208 and 0x200D).
void SetDepthOnlyMode(DeviceObject& d);

}  // namespace calls
}  // namespace renderer::device
