// The graphics library's draw, resolve and shader calls the renderer wraps
// (replay_hooks.cpp), around the native code (hooks' Native*, which reads its
// arguments from the registers). `caller`, where given, is the call's return
// address (the adapters' lr) or the calling function, for the logs; 0 from
// native code that doesn't name itself. Guest addresses throughout.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace renderer {

// PatchVertexShader (sub_822AB028): the patched copy kept for the renderer.
void PatchVertexShader(guest::Guest& g, uint32_t shader, uint32_t microcode, uint32_t declaration,
                       uint32_t strides);
// BeginVertices (sub_825A31A0): the room for the inline vertices, or 0;
// EndVertices (sub_825A3AE0) draws them.
uint32_t BeginVertices(guest::Guest& g, uint32_t device, uint32_t type, uint32_t count,
                       uint32_t stride, uint32_t caller = 0);
void EndVertices(guest::Guest& g, uint32_t device);
// BeginIndexedVertices (sub_825A35F0): the rooms go to the words at `index_out`
// and `vertex_out` (the original's ninth argument, on its caller's stack).
// 0, or the device's error.
uint32_t BeginIndexedVertices(guest::Guest& g, uint32_t device, uint32_t type, uint32_t min_index,
                              uint32_t vertex_count, uint32_t index_count, uint32_t index_format,
                              uint32_t stride, uint32_t index_out, uint32_t vertex_out,
                              uint32_t caller);
// DrawVertices (sub_825A3B00) and DrawIndexedVertices (sub_825A3ED0).
void DrawVertices(guest::Guest& g, uint32_t device, uint32_t type, uint32_t start, uint32_t count,
                  uint32_t caller = 0);
void DrawIndexedVertices(guest::Guest& g, uint32_t device, uint32_t type, int32_t base_index,
                         uint32_t start, uint32_t count, uint32_t caller = 0);
// Resolve (sub_822AC858): the clear stencil and parameters are on the
// caller's stack frame, read there by the native code.
void Resolve(guest::Guest& g, uint32_t device, uint32_t flags, uint32_t source_rect,
             uint32_t destination, uint32_t destination_point, uint32_t level, uint32_t slice,
             uint32_t clear_color, double clear_z, uint32_t caller = 0);
// VideoOutput::ResolveFrontBuffer (sub_82573538): the intro movie drawn, the
// front buffer resolved, the frame ended.
void ResolveFrontBuffer(guest::Guest& g, uint32_t video_output);

}  // namespace renderer
