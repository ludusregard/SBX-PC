// The graphics library's state calls, answered by renderer::device
// (--native_device): the render and sampler states, the blend controls,
// textures, shaders and declarations, streams and indices, shader constants,
// render targets and the depth surface, the viewport and scissor, and their
// getters. The device writes the device object's words (device_object.h) as
// the library's setters did, without running them, and keeps its own state
// (device.h). With --device_compare (or --native_device off) these call the
// library's entry point instead (renderer/state_hooks.cpp), which runs the
// library's own setter (and with the compare tells the device, which
// compares its state with the library's at each draw).
//
// The game's calls reach these through the library's entry points; the
// replay's and the render queue's handlers call them directly.

#pragma once

#include "game/guest_types.h"
#include "renderer/device.h"

#include <cstdint>

namespace renderer::device {

struct DeviceObject;
struct DeviceViewport;

namespace calls {

using guest::Guest;

// Render state `state` (the byte offset the library indexes its setters
// with) and sampler state `state` of `sampler`.
void SetRenderState(Guest& g, uint32_t device, uint32_t state, uint32_t value);
void SetSamplerState(Guest& g, uint32_t device, uint32_t sampler, uint32_t state,
                     uint32_t value);
// Render state 308 (the viewport transform on): its getter.
uint32_t ViewportEnable(Guest& g, uint32_t device);

void SetBlendControl(Guest& g, uint32_t device, uint32_t target, uint32_t value);
void SetTexture(Guest& g, uint32_t device, uint32_t sampler, uint32_t texture);
void SetVertexShader(Guest& g, uint32_t device, uint32_t shader);
void SetPixelShader(Guest& g, uint32_t device, uint32_t shader);
void SetVertexDeclaration(Guest& g, uint32_t device, uint32_t declaration);
void SetStreamSource(Guest& g, uint32_t device, uint32_t stream, uint32_t buffer,
                     uint32_t offset, uint32_t stride);
void SetIndices(Guest& g, uint32_t device, uint32_t index_buffer);

// `data`: the guest address of count float4s, integer vectors (x, y and z
// are used) or boolean words (bit 0 is used).
void SetFloatConstants(Guest& g, uint32_t device, Stage stage, uint32_t first, uint32_t data,
                       uint32_t count);
void SetIntConstants(Guest& g, uint32_t device, Stage stage, uint32_t first, uint32_t data,
                     uint32_t count);
void SetBoolConstants(Guest& g, uint32_t device, Stage stage, uint32_t first, uint32_t data,
                      uint32_t count);

void SetRenderTarget(Guest& g, uint32_t device, uint32_t index, uint32_t surface);
void SetDepthStencil(Guest& g, uint32_t device, uint32_t surface);
// `viewport`: the guest address of a DeviceViewport.
void SetViewport(Guest& g, uint32_t device, uint32_t viewport);
// Copies the viewport to `out` (a DeviceViewport).
void GetViewport(Guest& g, uint32_t device, uint32_t out);
// The bound surface, referenced once more (0 when none).
uint32_t GetRenderTarget(Guest& g, uint32_t device, uint32_t index);
uint32_t GetDepthStencil(Guest& g, uint32_t device);
void SetScissorEnable(Guest& g, uint32_t device, uint32_t enable);
// `rect`: the guest address of a DeviceRect.
void SetScissorRect(Guest& g, uint32_t device, uint32_t rect);

// Shared with the draws (device_draws.cpp).

// A register word changed: its bit in the dirty mask the draw sends it by.
void MarkDirty(DeviceObject& d, uint32_t reg);
// A resource the device lets go of (a texture, a vertex or index buffer, a
// shader): it gets the current fence, or, with none, goes on the pending
// list when its flags share a bit with the pending mask.
void LetGo(Guest& g, uint32_t device, uint32_t resource);
// Whether the bound targets are tiling's (BeginTiling's, or tiling covers
// them all): the viewport is then clamped to the tile size, and the clears and
// resolves work tile by tile.
bool TargetsAreTiling(const DeviceObject& d);

}  // namespace calls
}  // namespace renderer::device
