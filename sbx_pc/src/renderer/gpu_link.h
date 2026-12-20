// The GPU link's wrapped library calls (gpu_link.cpp): the waits, the kicks
// and the tiling worker, logged around the native code (hooks' Native*,
// which reads its arguments from the registers). `caller` is the call's
// return address (the adapters' lr, or the original's for native callers; 0
// from native code that doesn't name itself), for the logs. Guest addresses
// throughout.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace renderer {

// The wait's poll (sub_8229B2A0): 1 to keep waiting.
uint32_t PollGpuWait(guest::Guest& g, uint32_t wait);
// The ring wait (sub_8229B600): `end` the ring address, `pass` its pass; the
// ring allocator's own call (`caller` 0x8229BBD0) skipped.
void WaitForRing(guest::Guest& g, uint32_t device, uint32_t end, uint32_t pass, uint32_t caller);
// The kick (sub_8229BDA8): `count` (size, address) pairs at `pairs`.
void KickGpu(guest::Guest& g, uint32_t device, uint32_t pairs, uint32_t count,
             uint32_t caller = 0);
// The deferred kick (sub_8229C1F8): `room` back.
uint32_t KickDeferred(guest::Guest& g, uint32_t device, uint32_t room, uint32_t address,
                      uint32_t words, uint32_t interrupts, uint32_t list, uint32_t caller = 0);
// The tiling kick (sub_822B1888): 1 when out of memory.
uint32_t KickTiling(guest::Guest& g, uint32_t device, uint32_t tiles, uint32_t processors,
                    uint32_t caller = 0);
// The tiling worker's job (sub_822B1450): its worker record.
void RunTilingWorkerJob(guest::Guest& g, uint32_t worker);

}  // namespace renderer
