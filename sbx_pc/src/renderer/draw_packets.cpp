// The library's GPU packet writers and its command segment kick.
//
// The packet writers (constants sub_822AADE8, register blocks sub_822AABF0,
// fetch constants sub_822AACB0; r3 the device) run only under the library's
// own draws and register sends, which SBX's device code (device_*.cpp)
// replaces: one reached by address logs and stops.

#include "renderer/draw_packets.h"

#include "guest.h"
#include "renderer/device_link.h"

#define STOPPED_PACKET_WRITER(address)                 \
  extern "C" GUEST_FUNC(sub_##address) {               \
    GUEST_FUNC_PROLOGUE();                             \
    ::guest::NoNativeFunction(ctx, "sub_" #address);   \
  }

STOPPED_PACKET_WRITER(822AADE8)
STOPPED_PACKET_WRITER(822AABF0)
STOPPED_PACKET_WRITER(822AACB0)

uint32_t renderer::EndCommandSegment(guest::Guest& g, uint32_t device) {
  return device::link::EndSegment(g, device);
}

// GpuLink::EndSegment: ends the command segment when full (kicks).
extern "C" GUEST_FUNC(sub_8229C8D8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = renderer::EndCommandSegment(g, ctx.r3.u32);
}
