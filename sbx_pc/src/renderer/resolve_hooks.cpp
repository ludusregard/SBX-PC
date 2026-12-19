// The graphics library's Resolve, Clear, BeginTiling and EndTiling, answered
// by renderer::device (device_resolves.h) with --native_device; the
// recompiled library with it off or with --device_compare (which compares the
// device with the library's own calls). Resolve's entry point is wrapped in
// renderer/replay_hooks.cpp, whose wrapper calls its adapter here. The
// adapters only take the arguments: r3 the device, then the call's own.

#include "renderer/device_resolves.h"
#include "hooks/native_calls.h"

#include "base/settings.h"

SBX_SETTING_DECLARE(bool, native_device);   // game/render_commands.cpp
SBX_SETTING_DECLARE(bool, device_compare);  // renderer/device.cpp

namespace {

namespace calls = renderer::device::calls;

bool On() { return SBX_GET(native_device) && !SBX_GET(device_compare); }

}  // namespace

namespace hooks {

// r4 the flags, r5 the source rect, r6 the destination texture, r7 the
// destination point, r8 the level, r9 the slice, r10 the clear color, f1 the
// clear Z; on the caller's stack (+92, +100) the clear stencil and the clear
// formats.
void NativeDeviceResolves_Resolve(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_822AC858(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  calls::ResolveCall call;
  call.flags = ctx.r4.u32;
  call.source_rect = ctx.r5.u32;
  call.destination = ctx.r6.u32;
  call.point = ctx.r7.u32;
  call.level = ctx.r8.u32;
  call.slice = ctx.r9.u32;
  call.clear_color = ctx.r10.u32;
  call.clear_z = ctx.f1.f64;
  call.clear_stencil = guest::LoadU32(base, ctx.r1.u32 + 92);
  call.clear_formats = guest::LoadU32(base, ctx.r1.u32 + 100);
  calls::Resolve(g, ctx.r3.u32, call);
}

}  // namespace hooks

// Clear: r4 the rect count, r5 the rects, r6 the flags, r7 the color (ARGB),
// f1 Z, r9 the stencil.
extern "C" REX_FUNC(sub_8229DB38) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8229DB38(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  calls::Clear(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.f1.f64,
               ctx.r9.u32);
}

// BeginTiling: r4 the flags, r5 the tile count, r6 the tiles' rects, r7 the
// clear color (four floats), f1 the clear Z, r9 the clear stencil.
extern "C" REX_FUNC(sub_825A4460) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_825A4460(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  calls::BeginTiling(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.f1.f64,
                     ctx.r9.u32);
}

// EndTiling: r4 the flags, r5 the tiles' rects (0: BeginTiling's), r6 the
// destination texture, r7 the last resolve's clear color, f1 its clear Z, r9
// its clear stencil, r10 its clear formats. r3 back 0 or the error.
extern "C" REX_FUNC(sub_825A47F0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_825A47F0(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  ctx.r3.u64 = calls::EndTiling(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                                ctx.f1.f64, ctx.r9.u32, ctx.r10.u32);
}
