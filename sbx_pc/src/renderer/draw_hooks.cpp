// The graphics library's draws (DrawVertices, DrawIndexedVertices,
// BeginVertices, BeginIndexedVertices, EndVertices) and PatchVertexShader,
// answered by renderer::device (device_draws.h) with --native_device; the
// recompiled library with it off or with --device_compare (which compares the
// device with the library's own state calls and draws). Their entry points
// are wrapped in renderer/replay_hooks.cpp, whose wrappers call these. The
// adapters only take the arguments: r3 the device, then the call's own.

#include "renderer/device_draws.h"
#include "renderer/draw_packets.h"
#include "hooks/native_calls.h"

#include "base/settings.h"

SBX_SETTING_DECLARE(bool, native_device);   // game/render_commands.cpp
SBX_SETTING_DECLARE(bool, device_compare);  // renderer/device.cpp

namespace {

namespace calls = renderer::device::calls;

bool On() { return SBX_GET(native_device) && !SBX_GET(device_compare); }

}  // namespace

namespace hooks {

// r4 the primitive type, r5 the first vertex, r6 the vertex count.
void NativeDeviceDraws_DrawVertices(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_825A3B00(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  calls::DrawVertices(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// r4 the primitive type, r5 the base vertex, r6 the first index, r7 the
// index count. Flag off: the draw without its commands in exclusive mode
// (draw_packets.cpp), else the library's.
void NativeDeviceDraws_DrawIndexedVertices(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    renderer::DrawPackets_IndexedDraw(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  calls::DrawIndexedVertices(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.s32, ctx.r6.u32, ctx.r7.u32);
}

// r4 the primitive type, r5 the vertex count, r6 the stride; r3 back the
// vertices' room.
void NativeDeviceDraws_BeginVertices(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_825A31A0(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  ctx.r3.u64 = calls::BeginVertices(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// r4 the primitive type, r5 the lowest index, r6 the vertex count, r7 the
// index count, r8 the index format, r9 the stride, r10 where the indices'
// room goes; the ninth argument (where the vertices' room goes) on the
// caller's stack. r3 back 0 or the error.
void NativeDeviceDraws_BeginIndexedVertices(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_825A35F0(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  const uint32_t vertex_out = guest::LoadU32(base, ctx.r1.u32 + 84);
  ctx.r3.u64 = calls::BeginIndexedVertices(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                           ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32,
                                           vertex_out);
}

void NativeDeviceDraws_EndVertices(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_825A3AE0(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  calls::EndVertices(g, ctx.r3.u32);
}

// r3 the vertex shader, r4 the code to patch, r5 the declaration, r6 the
// stream strides.
void NativeDeviceDraws_PatchVertexShader(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_822AB028(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  calls::PatchVertexShader(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

}  // namespace hooks
