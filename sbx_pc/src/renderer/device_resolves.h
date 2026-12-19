// The graphics library's resolves, clears and tiling, answered by
// renderer::device (--native_device, with --device_compare off): Resolve,
// Clear, BeginTiling and EndTiling. The device writes what the library's
// calls write outside their GPU commands, exactly as they did: the register
// words a resolve or clear sets (the copy registers, the clear values), the
// dirty masks, the flags, the destination's fence or pending entry, tiling's
// words and lists; the register words waiting to be sent are sent as the
// library sends them before its own commands (the renderer is told which).
// The GPU commands themselves aren't written (nothing reads them: the
// renderer clears and resolves from the replayed command list, and the GPU
// link's walk only looks for fences and interrupts); the room a clear's or
// resolve's vertices take is still taken and filled (the GPU link's ring).
//
// The game's calls reach these through the library's entry points
// (renderer/resolve_hooks.cpp; Resolve's is wrapped in
// renderer/replay_hooks.cpp).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace renderer::device {

struct DeviceObject;

namespace calls {

using guest::Guest;

// Clear's flags: render targets 0-3 (bits 0-3; none: the depth surface
// only), depth (0x10) and stencil (0x20).
namespace clear_flags {
constexpr uint32_t kTargets = 0xF;
constexpr uint32_t kDepth = 0x10;
constexpr uint32_t kStencil = 0x20;
}  // namespace clear_flags

// Clears `rect_count` rectangles at `rects` (DeviceRects; 0: the whole
// target) to `color` (ARGB), `z` and `stencil`.
void Clear(Guest& g, uint32_t device, uint32_t rect_count, uint32_t rects, uint32_t flags,
           uint32_t color, double z, uint32_t stencil);

// What Resolve is given (D3DRESOLVE's flags and its optional arguments; 0
// for each address not given).
struct ResolveCall {
  // The source (bits 0-2: render target 0-3, or 4 the depth surface), the
  // samples, the clears; bits 26-31 the exponent bias.
  uint32_t flags = 0;
  uint32_t source_rect = 0;  // a DeviceRect
  uint32_t destination = 0;  // a texture
  uint32_t point = 0;        // where in the destination (x, y)
  uint32_t level = 0, slice = 0;
  uint32_t clear_color = 0;  // four floats (flag 0x100)
  double clear_z = 0.0;      // flag 0x200
  uint32_t clear_stencil = 0;
  // Three words: the color and depth clear values' texture formats (bits
  // 0-5 of the first and third); 0: the bound surfaces' formats.
  uint32_t clear_formats = 0;
};
// Resolve's flags.
namespace resolve_flags {
constexpr uint32_t kSource = 0x7;
constexpr uint32_t kSourceDepth = 4;
constexpr uint32_t kSamples = 0x70;  // which samples; none given: from the source's multisampling
constexpr uint32_t kClearColor = 0x100;
constexpr uint32_t kClearDepth = 0x200;
}  // namespace resolve_flags
void Resolve(Guest& g, uint32_t device, const ResolveCall& call);

// Predicated tiling: the draws until EndTiling are recorded once and drawn
// for each of `count` tiles (`rects`: DeviceRects). Unless flags bit 0 is
// set, the tiles are cleared first (to `color`, four floats, or 0; `z`,
// `stencil`).
void BeginTiling(Guest& g, uint32_t device, uint32_t flags, uint32_t count, uint32_t rects,
                 uint32_t color, double z, uint32_t stencil);
// Ends tiling: each tile resolved into `destination` (when given) at its own
// place (`rects`, or BeginTiling's), the last with the clear given here,
// then the recorded commands kicked for each tile. 0, or 0x8007000E when the
// GPU link couldn't take them.
uint32_t EndTiling(Guest& g, uint32_t device, uint32_t flags, uint32_t rects,
                   uint32_t destination, uint32_t clear_color, double clear_z,
                   uint32_t clear_stencil, uint32_t clear_formats);

// Sends the register words waiting (their dirty bits), as the library does
// before its own commands: the renderer is told which, the masks gathered
// in the device's sent masks and cleared.
void SendRegisters(DeviceObject& d);

// The draw state a clear's or resolve's own commands leave (the present's
// state reset's too): the next draw sends these registers again.
void MarkClearState(DeviceObject& d);

}  // namespace calls
}  // namespace renderer::device
