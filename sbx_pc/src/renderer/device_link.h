// The graphics library's GPU link, answered by renderer::device
// (--native_device): the command buffer's segments in the ring, the data
// rooms between them, the fences written at each segment's end and the
// waits on them, the record lists' blocks, the interrupt command, the
// deferred kicks of a tiling list, and the tiling worker that would run them
// for each tile. The guest words are written exactly as the library writes
// them, GPU commands included: the kick (renderer/gpu_link.cpp) walks each
// kicked segment at once and makes its fences' and interrupts' effects, so a
// fence wait ends as soon as the segment holding its fence is kicked.
//
// The library's own callers (start-up, present, the draws with the flag off)
// reach these through the entry points (renderer/link_hooks.cpp; the
// segment's end, the ring wait, the wait's poll, the tiling kick and the
// tiling worker are wrapped in renderer/gpu_link.cpp and
// renderer/draw_packets.cpp, whose wrappers call the adapters).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace renderer::device {

struct DeviceObject;
struct DeviceRecordList;
struct GpuWait;
struct LinkState;

namespace link {

using guest::Guest;

// The library's device (the kernel's global device variable, through the
// image's import slot).
uint32_t LibraryDevice();

// The GPU's address for a CPU address (memory from 0xE0000000 sits 4 KB on).
uint32_t GpuAddress(uint32_t address);

// Writes GPU commands one word after another from `at` (the first goes at at + 4).
class CommandWriter {
 public:
  explicit CommandWriter(uint32_t at) : at_(at) {}
  void Put(uint32_t word) {
    at_ += 4;
    *guest::At<guest::u32_be>(at_) = word;
  }
  uint32_t at() const { return at_; }

 private:
  uint32_t at_;
};

// --- Waits ---

// What the timed waits are counted under.
namespace wait_reason {
constexpr uint32_t kNone = 0;
constexpr uint32_t kPrimaryRing = 1;
constexpr uint32_t kRingRoom = 2;
constexpr uint32_t kSegment = 3;
constexpr uint32_t kFinish = 4;
}  // namespace wait_reason

// Starts a wait: the device, the reason, the clocks.
void BeginWait(Guest& g, GpuWait& wait, uint32_t device, uint32_t reason);
// One poll of a wait: true to keep waiting. A wait that sees no progress
// for 5000 of the thread's clock steps reports the GPU hung and ends.
bool PollWait(Guest& g, GpuWait& wait);
// Ends a timed wait (its length to the device's wait callback, if any).
void EndWait(Guest& g, GpuWait& wait);
// The GPU is hung: with a hang callback the device carries on without the
// GPU (device_flags_10929::kNoGpu); without one the library traps (logged;
// the wait ends).
void GpuHung(Guest& g, uint32_t device);

// Waits until the GPU is past `fence` (0: none); a fence in the segment
// being written ends the segment first.
void WaitForFence(Guest& g, uint32_t device, uint32_t fence, uint32_t reason);

// Waits until the GPU's ring position (progress block +4) is past
// `address` of ring pass `wraps`.
void RingWait(Guest& g, uint32_t device, uint32_t address, uint32_t wraps);

// --- The ring ---

// The ring's allocator (`kind` bit 0: a data room past the segment; else
// the next segment, `bytes` its size in and out, 0 for the smallest):
// the room's address, or 0 when there is none.
uint32_t AllocateRing(Guest& g, uint32_t device, uint32_t kind, uint32_t& bytes,
                      uint32_t alignment);
// A data room of `words` (the clears', resolves' and inline draws'
// vertices; the lists' blocks): its address, or 0 (out of memory: the flag
// is set and the next segments go to the spare buffer).
uint32_t Room(Guest& g, uint32_t device, uint32_t words, uint32_t alignment);

// --- Segments ---

// Ends the command segment being written (its cache flushes and fences
// written, kicked) and begins the next: the command write position.
uint32_t EndSegment(Guest& g, uint32_t device);
// Begins a segment with room for `words` more (0: the smallest): its start,
// or 0 when the ring has no room (the spare buffer takes the commands).
uint32_t BeginSegment(Guest& g, uint32_t device, uint32_t words);
// Closes the segment being written: its fences and kick (or, while tiling,
// its place in the tiling list), then the next segment's start.
void CloseSegment(Guest& g, uint32_t device);
// Writes the segment's two fences at `write` (the ring position into the
// progress block's +4, the fence into +0) and advances the device's fence:
// where the commands go on.
uint32_t WriteFences(DeviceObject& d, uint32_t write);

// The GPU cache flushes waiting (other threads' locks, a wrapped ring):
// written into a room of their own, its GPU address and size in words (0:
// none).
struct CacheFlushes {
  uint32_t address = 0;
  uint32_t words = 0;
};
CacheFlushes WriteCacheFlushes(Guest& g, uint32_t device);
// Takes the range other threads' locks left to flush (start, end), leaving
// it empty.
struct FlushRange {
  uint32_t start;
  uint32_t end;
};
FlushRange TakeDeferredFlush(uint32_t range);

// Room for `words` in the segment (ending it, or beginning a larger one):
// the command write position, or 0.
uint32_t CommandRoom(Guest& g, uint32_t device, uint32_t words);
// Waits until the GPU has done everything written so far.
void FinishCommands(Guest& g, uint32_t device);

// --- Lists ---

// The next block of a record list (DeviceRecordList; linked from the last):
// where its records go.
uint32_t NextListBlock(Guest& g, uint32_t list);
// The next block of the pending list (resources waiting for a fence).
uint32_t NextPendingBlock(Guest& g, uint32_t device);
// The next block of a capture's segment list.
uint32_t NextCaptureBlock(Guest& g, uint32_t device);
// Ends a record list: its last block links to the end mark.
void CloseList(DeviceRecordList& list);

// --- Interrupts and tiling ---

// Writes the interrupt command at `write` (the words go after it): the
// processors in `processors` bits 24-29 (none: processor 2) call `callback`
// with `argument`. With none of bits 0-23 and 30-31 set, the GPU is idle
// first.
// The last word written.
uint32_t WriteInterrupt(DeviceObject& d, uint32_t write, uint32_t processors, uint32_t callback,
                        uint32_t argument);
// The same at the command write position.
void Interrupt(Guest& g, uint32_t device, uint32_t processors, uint32_t callback,
               uint32_t argument);
// Kicks the tiling list (EndTiling's end): the waiting cache flushes, the
// worker's interrupt, the list closed. 1 when out of memory (the ring put
// back as tiling began), else 0.
uint32_t KickTiling(Guest& g, uint32_t device, uint32_t tile_count, uint32_t processors);
// The ring and command words as tiling began.
void RestoreRing(DeviceObject& d);

// The tiling worker's interrupt: the list for the worker, whose event is set.
uint32_t WakeTilingWorker(Guest& g, uint32_t list);
// The worker's job (`worker` its TilingWorker): runs the tiling list for each
// tile.
void RunTilingJob(Guest& g, uint32_t worker);
// The tiles each predicated record's extent touches (two bits a tile) into
// its command, from the begin record at `record`.
void MarkTiles(uint32_t record);
// Writes the tile select for the worker's tile into the primary ring when
// it changed.
void WriteTileSelect(Guest& g, LinkState& state);
// Runs the tiling list's commands from `at` (sections, kicks, the locked
// cache): where it stopped.
uint32_t RunTilingCommands(Guest& g, uint32_t at, LinkState& state);
// The worker's next list block after the one ending at `at` (0: the list
// ended; the worker waits for the next).
uint32_t NextTilingBlock(Guest& g, LinkState& state, uint32_t at);
// Waits until each tiling processor's fence word reaches its value.
void WaitForTilingWorkers(Guest& g);
// Locks the cache's 128 KB at 0x7F100000 and clears it.
void ClearLockedCache(Guest& g);

// --- The primary ring ---

// Waits until the primary ring has room for `words` from `write`: where
// they end.
uint32_t PrimaryRoom(Guest& g, uint32_t device, uint32_t write, uint32_t words);
// Writes `count` words from `words` into the primary ring.
void WritePrimary(Guest& g, uint32_t device, uint32_t words, uint32_t count);

// --- Ownership ---

// The thread that writes commands (AcquireThreadOwnership,
// ReleaseThreadOwnership), and the vertical blank callback.
void AcquireThreadOwnership(Guest& g, uint32_t device);
void ReleaseThreadOwnership(uint32_t device);
void SetVerticalBlankCallback(uint32_t device, uint32_t callback);

}  // namespace link
}  // namespace renderer::device
