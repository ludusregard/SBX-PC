// Calling recompiled code from a hook, from inside a frame made as the
// recompiled function's own was.

#pragma once

#include "guest.h"

namespace guest_call {

// Pushes a `frame_bytes` frame with its back chain, sets LR to `return_address`
// (the recompiled call's), runs `call(frame)` and pops the frame.
template <typename Call>
void InFrame(PPCContext& ctx, uint8_t* base, uint32_t frame_bytes, uint32_t return_address,
             Call call) {
  const uint64_t stack = ctx.r1.u64;
  const uint32_t frame = ctx.r1.u32 - frame_bytes;
  guest::StoreU32(base, frame, ctx.r1.u32);
  ctx.r1.u64 = frame;
  ctx.lr = return_address;
  call(frame);
  ctx.r1.u64 = stack;
}

}  // namespace guest_call
