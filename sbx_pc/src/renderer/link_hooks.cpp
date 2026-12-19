// The graphics library's GPU link (device_link.h), answered by
// renderer::device with --native_device; the recompiled library with it off.
// The adapters only take the arguments: r3 the device (or the list, the
// wait), then the call's own. The wrapped entry points (the segment's end,
// the ring wait and its poll, the tiling kick, the tiling worker) are
// renderer/gpu_link.cpp's and renderer/draw_packets.cpp's wrappers, which
// call the hooks:: adapters here.

#include "renderer/device_link.h"
#include "renderer/device_object.h"
#include "hooks/native_calls.h"

#include "base/settings.h"

SBX_SETTING_DECLARE(bool, native_device);  // game/render_commands.cpp

namespace {

namespace link = renderer::device::link;
using renderer::device::GpuWait;

bool On() { return SBX_GET(native_device); }

}  // namespace

#define SBX_DEVICE_LINK_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                 \
  if (!On()) {                         \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  guest::Guest g(ctx, base);

#define SBX_DEVICE_LINK_HOOK(name)    \
  if (!On()) {                        \
    __imp__##name(ctx, base);         \
    return;                           \
  }                                   \
  guest::Guest g(ctx, base);

namespace hooks {

// The wait's poll: r3 the wait. r3 back 1 to keep waiting.
void NativeDeviceLink_PollWait(PPCContext& ctx, uint8_t* base) {
  SBX_DEVICE_LINK_HOOK(sub_8229B2A0)
  ctx.r3.u64 = link::PollWait(g, *guest::At<GpuWait>(ctx.r3.u32)) ? 1 : 0;
}

// The ring wait: r3 the device, r4 the ring address, r5 its pass.
void NativeDeviceLink_RingWait(PPCContext& ctx, uint8_t* base) {
  SBX_DEVICE_LINK_HOOK(sub_8229B600)
  link::RingWait(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// The segment's end: r3 the device; r3 back the command write position.
void NativeDeviceLink_EndSegment(PPCContext& ctx, uint8_t* base) {
  SBX_DEVICE_LINK_HOOK(sub_8229C8D8)
  ctx.r3.u64 = link::EndSegment(g, ctx.r3.u32);
}

// The tiling kick: r3 the device, r4 the tile count, r5 the processors; r3
// back 1 when out of memory.
void NativeDeviceLink_KickTiling(PPCContext& ctx, uint8_t* base) {
  SBX_DEVICE_LINK_HOOK(sub_822B1888)
  ctx.r3.u64 = link::KickTiling(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// The tiling worker's interrupt callback: r3 the list.
void NativeDeviceLink_WakeTilingWorker(PPCContext& ctx, uint8_t* base) {
  SBX_DEVICE_LINK_HOOK(sub_822B1748)
  ctx.r3.u64 = link::WakeTilingWorker(g, ctx.r3.u32);
}

// The tiling worker's job: r3 its worker record.
void NativeDeviceLink_RunTilingJob(PPCContext& ctx, uint8_t* base) {
  SBX_DEVICE_LINK_HOOK(sub_822B1450)
  link::RunTilingJob(g, ctx.r3.u32);
}

}  // namespace hooks

// The ring's allocator (called through the device's pointer): r3 its object
// (the device), r4 the kind, r5 the size in bytes (in and out), r6 the
// alignment. r3 back the room, or 0.
extern "C" REX_FUNC(sub_8229BAD8) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229BAD8)
  guest::u32_be* size = guest::At<guest::u32_be>(ctx.r5.u32);
  uint32_t bytes = *size;
  const uint32_t room = link::AllocateRing(g, ctx.r3.u32, ctx.r4.u32, bytes, ctx.r6.u32);
  *size = bytes;  // (a data room's is unchanged)
  ctx.r3.u64 = room;
}

// A data room: r3 the device, r4 the words, r5 the alignment.
extern "C" REX_FUNC(sub_8229BCE0) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229BCE0)
  ctx.r3.u64 = link::Room(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// The next segment: r3 the device, r4 the words wanted.
extern "C" REX_FUNC(sub_8229C5B0) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229C5B0)
  ctx.r3.u64 = link::BeginSegment(g, ctx.r3.u32, ctx.r4.u32);
}

// Command room: r3 the device, r4 the words.
extern "C" REX_FUNC(sub_8229CAA0) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229CAA0)
  ctx.r3.u64 = link::CommandRoom(g, ctx.r3.u32, ctx.r4.u32);
}

// The fence wait: r3 the device, r4 the fence, r5 the reason.
extern "C" REX_FUNC(sub_8229C2B8) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229C2B8)
  link::WaitForFence(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// BlockUntilIdle: r3 the device.
extern "C" REX_FUNC(sub_8229CB08) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229CB08)
  link::FinishCommands(g, ctx.r3.u32);
}

// A record list's next block: r3 the list.
extern "C" REX_FUNC(sub_8229C4C0) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229C4C0)
  ctx.r3.u64 = link::NextListBlock(g, ctx.r3.u32);
}

// The pending list's next block: r3 the device.
extern "C" REX_FUNC(sub_822AA5E0) {
  SBX_DEVICE_LINK_FALLBACK(sub_822AA5E0)
  ctx.r3.u64 = link::NextPendingBlock(g, ctx.r3.u32);
}

// The interrupt command at r4: r3 the device, r5 the processors, r6 the
// callback, r7 its argument. r3 back the last word written.
extern "C" REX_FUNC(sub_8229C380) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229C380)
  (void)g;
  ctx.r3.u64 = link::WriteInterrupt(*guest::At<renderer::device::DeviceObject>(ctx.r3.u32),
                                    ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// The interrupt command at the write position: r3 the device, r4 the
// processors, r5 the callback, r6 its argument.
extern "C" REX_FUNC(sub_8229CB80) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229CB80)
  link::Interrupt(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// The primary ring write: r3 the device, r4 the words, r5 their count.
extern "C" REX_FUNC(sub_8229B748) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229B748)
  link::WritePrimary(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// AcquireThreadOwnership, ReleaseThreadOwnership: r3 the device.
extern "C" REX_FUNC(sub_8229B3D0) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229B3D0)
  link::AcquireThreadOwnership(g, ctx.r3.u32);
}

extern "C" REX_FUNC(sub_8229B410) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229B410)
  (void)g;
  link::ReleaseThreadOwnership(ctx.r3.u32);
}

// SetVerticalBlankCallback: r3 the device, r4 the callback.
extern "C" REX_FUNC(sub_8229B420) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229B420)
  (void)g;
  link::SetVerticalBlankCallback(ctx.r3.u32, ctx.r4.u32);
}
