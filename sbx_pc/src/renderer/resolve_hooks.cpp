// The graphics library's Resolve, Clear, BeginTiling and EndTiling, answered
// by renderer::device (device_resolves.h). Resolve's entry point is wrapped in
// renderer/replay_hooks.cpp, which calls renderer::device::calls::Resolve
// directly. The adapters only take the arguments: r3 the device, then the
// call's own.

#include "renderer/device_resolves.h"

#include "base/settings.h"


namespace {

namespace calls = renderer::device::calls;


}  // namespace

// Clear: r4 the rect count, r5 the rects, r6 the flags, r7 the color (ARGB),
// f1 Z, r9 the stencil.
extern "C" GUEST_FUNC(sub_8229DB38) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  calls::Clear(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.f1.f64,
               ctx.r9.u32);
}

// BeginTiling: r4 the flags, r5 the tile count, r6 the tiles' rects, r7 the
// clear color (four floats), f1 the clear Z, r9 the clear stencil.
extern "C" GUEST_FUNC(sub_825A4460) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  calls::BeginTiling(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.f1.f64,
                     ctx.r9.u32);
}

// EndTiling: r4 the flags, r5 the tiles' rects (0: BeginTiling's), r6 the
// destination texture, r7 the last resolve's clear color, f1 its clear Z, r9
// its clear stencil, r10 its clear formats. r3 back 0 or the error.
extern "C" GUEST_FUNC(sub_825A47F0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = calls::EndTiling(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                                ctx.f1.f64, ctx.r9.u32, ctx.r10.u32);
}
