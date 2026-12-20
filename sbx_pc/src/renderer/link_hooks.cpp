// The graphics library's GPU link (device_link.h), answered by
// renderer::device. The adapters only take the arguments: r3 the device (or
// the list), then the call's own. The wrapped entry points (the segment's
// end, the ring wait and its poll, the tiling kick, the tiling worker) are
// renderer/gpu_link.cpp's and renderer/draw_packets.cpp's wrappers, which
// call renderer::device::link directly.

#include "renderer/device_link.h"
#include "renderer/device_object.h"

#include "base/settings.h"


namespace {

namespace link = renderer::device::link;
using renderer::device::GpuWait;


}  // namespace

#define SBX_DEVICE_LINK_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();               \
  guest::Guest g(ctx, base);

// The ring's allocator (called through the device's pointer): r3 its object
// (the device), r4 the kind, r5 the size in bytes (in and out), r6 the
// alignment. r3 back the room, or 0.
extern "C" GUEST_FUNC(sub_8229BAD8) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229BAD8)
  guest::u32_be* size = guest::At<guest::u32_be>(ctx.r5.u32);
  uint32_t bytes = *size;
  const uint32_t room = link::AllocateRing(g, ctx.r3.u32, ctx.r4.u32, bytes, ctx.r6.u32);
  *size = bytes;  // (a data room's is unchanged)
  ctx.r3.u64 = room;
}

// A data room: r3 the device, r4 the words, r5 the alignment.
extern "C" GUEST_FUNC(sub_8229BCE0) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229BCE0)
  ctx.r3.u64 = link::Room(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// The next segment: r3 the device, r4 the words wanted.
extern "C" GUEST_FUNC(sub_8229C5B0) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229C5B0)
  ctx.r3.u64 = link::BeginSegment(g, ctx.r3.u32, ctx.r4.u32);
}

// Command room: r3 the device, r4 the words.
extern "C" GUEST_FUNC(sub_8229CAA0) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229CAA0)
  ctx.r3.u64 = link::CommandRoom(g, ctx.r3.u32, ctx.r4.u32);
}

// The fence wait: r3 the device, r4 the fence, r5 the reason.
extern "C" GUEST_FUNC(sub_8229C2B8) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229C2B8)
  link::WaitForFence(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// BlockUntilIdle: r3 the device.
extern "C" GUEST_FUNC(sub_8229CB08) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229CB08)
  link::FinishCommands(g, ctx.r3.u32);
}

// A record list's next block: r3 the list.
extern "C" GUEST_FUNC(sub_8229C4C0) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229C4C0)
  ctx.r3.u64 = link::NextListBlock(g, ctx.r3.u32);
}

// The pending list's next block: r3 the device.
extern "C" GUEST_FUNC(sub_822AA5E0) {
  SBX_DEVICE_LINK_FALLBACK(sub_822AA5E0)
  ctx.r3.u64 = link::NextPendingBlock(g, ctx.r3.u32);
}

// The interrupt command at r4: r3 the device, r5 the processors, r6 the
// callback, r7 its argument. r3 back the last word written.
extern "C" GUEST_FUNC(sub_8229C380) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229C380)
  (void)g;
  ctx.r3.u64 = link::WriteInterrupt(*guest::At<renderer::device::DeviceObject>(ctx.r3.u32),
                                    ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// The interrupt command at the write position: r3 the device, r4 the
// processors, r5 the callback, r6 its argument.
extern "C" GUEST_FUNC(sub_8229CB80) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229CB80)
  link::Interrupt(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// The primary ring write: r3 the device, r4 the words, r5 their count.
extern "C" GUEST_FUNC(sub_8229B748) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229B748)
  link::WritePrimary(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// AcquireThreadOwnership, ReleaseThreadOwnership: r3 the device.
extern "C" GUEST_FUNC(sub_8229B3D0) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229B3D0)
  link::AcquireThreadOwnership(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8229B410) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229B410)
  (void)g;
  link::ReleaseThreadOwnership(ctx.r3.u32);
}

// SetVerticalBlankCallback: r3 the device, r4 the callback.
extern "C" GUEST_FUNC(sub_8229B420) {
  SBX_DEVICE_LINK_FALLBACK(sub_8229B420)
  (void)g;
  link::SetVerticalBlankCallback(ctx.r3.u32, ctx.r4.u32);
}
