// renderer::device's GPU link (device_link.h): the library's command
// segments, ring, fences, waits, lists, interrupts and tiling worker, written
// as the library writes them.

#include "renderer/device_link.h"

#include "renderer/buffers.h"
#include "renderer/device_object.h"

#include "game/threads.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/sync.h"

#include "base/log.h"
#include "renderer/draw_packets.h"
#include "renderer/gpu_link.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace renderer::device {
namespace link {
namespace {

using guest::AddressOf;
using guest::At;
using guest::StackFrame;
using guest::u32_be;

// The image's import slot holding the address of the kernel's global
// device variable.
constexpr uint32_t kDevicePointerSlot = 0x820007A0;
// The library's ring allocator (the device's ring_allocator at start-up).
constexpr uint32_t kRingAllocator = 0x8229BAD8;
// The library's word: nonzero, the first segment's end waits for the GPU.
constexpr uint32_t kWaitAtFirstSegment = 0x82955D2C;
// The library's hang state (15 once a hang was reported).
constexpr uint32_t kHangState = 0x82956270;
constexpr uint32_t kHangReported = 15;
constexpr uint32_t kHangAgain = 0x80004005;  // E_FAIL
// The tiling list's interrupt runs this (WakeTilingWorker).
constexpr uint32_t kTilingWorkerCallback = 0x822B1748;
// The ring allocator's waits, by the return address the GPU link's ring wait
// (renderer/gpu_link.cpp) tells them apart by: it skips the data rooms'.
constexpr uint32_t kDataRoomWaitReturn = 0x8229BBD0;
constexpr uint32_t kSegmentWaitReturn = 0x8229BCC0;

// A wait's clock steps without progress before the GPU counts as hung.
constexpr uint32_t kHangSteps = 5000;
// The wait callback's unit (0x82001BD4, read-only).
constexpr float kMillisecondsPerSecond = 1000.0f;

// The command segment keeps this much room past its limit.
constexpr uint32_t kSegmentReserve = 160;
// The spare buffer's size.
constexpr uint32_t kSpareBytes = 4800;
// A segment's end leaves room for its cache flushes and fences (13 words).
constexpr uint32_t kSegmentTailWords = 12;

// GPU command words.
constexpr uint32_t kCacheStatusRegister = 0x00000A31;  // one register (0xA31)
constexpr uint32_t kCacheRangeRegisters = 0x00010A2F;  // two registers from 0xA2F: size, base
constexpr uint32_t kWaitForCache = 0xC0043C00;         // WAIT_REG_MEM, five words
constexpr uint32_t kFlushLocked = 0x03000000;          // the status that flushes a locked range
constexpr uint32_t kFlushRing = 0x01000000;            // the status that flushes the ring
constexpr uint32_t kFenceWrite = 0xC0025800;           // EVENT_WRITE_SHD, three words
constexpr uint32_t kFenceEvent = 3;
constexpr uint32_t kWaitUntilRegister = 0x000005C8;    // one register (0x5C8)
constexpr uint32_t kWaitUntilIdle = 0x00020000;
constexpr uint32_t kInterruptRegisters = 0x0001057C;   // two registers from 0x57C
constexpr uint32_t kInterruptMaskRegister = 0x00000578;
constexpr uint32_t kInterruptWait = 0xC0043C01;        // WAIT_REG_MEM on memory, five words
constexpr uint32_t kInterruptCommand = 0xC0005401;     // INTERRUPT, one word
constexpr uint32_t kInterruptCpuRegister = 0x0000045E;
constexpr uint32_t kCallbackRegister = 0x0000057C;
constexpr uint32_t kNoCallback = 0x0BADF00D;
constexpr uint32_t kTileSelectCommand = 0xC0006200;
// Linked block and list marks.
constexpr uint32_t kListEnd = 0xC0000000;
constexpr uint32_t kListLink = 0x40000000;  // a block's link: its GPU address less this
constexpr uint32_t kSegmentRecord = 0x81000000;

DeviceObject& Device(uint32_t device) { return *At<DeviceObject>(device); }

// An object at a guest address as the library reads it (no address check).
template <typename T>
T& Object(uint32_t address) {
  return *reinterpret_cast<T*>(guest::Host(address));
}
u32_be& Word(uint32_t address) { return Object<u32_be>(address); }

// A guest word another thread changes, read again each time.
uint32_t LoadShared(const u32_be& word) {
  return std::byteswap(__atomic_load_n(&word.raw, __ATOMIC_SEQ_CST));
}
// Takes a spin lock word (0 free, 1 taken).
void TakeLock(u32_be& word) {
  const uint32_t taken = std::byteswap(uint32_t(1));
  for (;;) {
    uint32_t expected = 0;
    if (__atomic_compare_exchange_n(&word.raw, &expected, taken, false, __ATOMIC_SEQ_CST,
                                    __ATOMIC_SEQ_CST)) {
      return;
    }
  }
}

// A cache flush of [base, base + size) (the GPU's addresses): the flush
// status, the range, then a wait until the flush is done (11 words at `at`).
void WriteCacheFlush(uint32_t at, uint32_t status, uint32_t base, uint32_t size) {
  const uint32_t words[] = {kCacheStatusRegister, status, kCacheRangeRegisters, size, base,
                            kWaitForCache, 3, kCacheStatusRegister, 0, 0x80000000, 8};
  for (uint32_t i = 0; i < 11; i++) {
    Word(at + 4 * i) = words[i];
  }
}

// The waiting thread's clock word.
uint32_t ThreadClock(Guest& g) {
  return Object<game::KernelThread>(game::kernel::CurrentProcessor(g)->current_thread.address)
      .unknown_58;
}

uint32_t CurrentThreadId(Guest& g) {
  return game::threads::CurrentThreadId(g);  // GetCurrentThreadId
}

// The ring's allocator through the device's pointer (the library's, unless
// something replaced it).
uint32_t CallRingAllocator(Guest& g, DeviceObject& d, uint32_t kind, uint32_t& bytes,
                           uint32_t alignment) {
  const uint32_t allocator = d.ring_allocator;
  if (allocator == kRingAllocator) {
    return AllocateRing(g, d.ring_allocator_object, kind, bytes, alignment);
  }
  StackFrame frame(g.ctx, 112);
  const uint32_t size = frame.Local(80);
  Word(size) = bytes;
  const uint32_t room = g.CallAddress(allocator, uint32_t(d.ring_allocator_object), kind, size,
                                      alignment);
  bytes = Word(size);
  return room;
}

// The library's hang report state (sub_822ADC10): 0 the first time.
uint32_t MarkHangReported() {
  u32_be& state = Word(kHangState);
  if (state != 0) {
    return kHangAgain;
  }
  state = kHangReported;
  return 0;
}

}  // namespace

uint32_t LibraryDevice() { return Word(Word(kDevicePointerSlot)); }

uint32_t GpuAddress(uint32_t address) {
  return ((((address >> 20) & 0xFFF) + 512) & 0x1000) + (address & 0x1FFFFFFF);
}

// --- Waits ---

void BeginWait(Guest& g, GpuWait& wait, uint32_t device, uint32_t reason) {
  wait.device = device;
  wait.reason = reason;
  const uint32_t clock = ThreadClock(g);
  wait.fence_seen = uint32_t(Word(Device(device).progress_block));
  wait.last_progress = clock;
  wait.start = clock;
  wait.start_time = uint32_t(game::kernel::TimeBase());
}

bool PollWait(Guest& g, GpuWait& wait) {
  // (The library pauses for 32 short delays first.)
  const uint32_t device = wait.device;
  DeviceObject& d = Device(device);
  if ((d.flags_10929 & device_flags_10929::kNoGpu) != 0) {
    return false;
  }
  const uint32_t clock = ThreadClock(g);
  const uint32_t fence = LoadShared(Word(d.progress_block));
  if (wait.fence_seen != fence) {
    // The GPU moved on: the hang clock starts again.
    wait.last_progress = clock;
    wait.fence_seen = fence;
  }
  if (d.owner_thread == CurrentThreadId(g) && d.link.busy != 0) {
    wait.last_progress = clock;
  }
  if (clock - wait.last_progress < kHangSteps) {
    return true;
  }
  GpuHung(g, device);
  return false;
}

void EndWait(Guest& g, GpuWait& wait) {
  if (wait.reason == wait_reason::kNone) {
    return;
  }
  const uint32_t time = uint32_t(game::kernel::TimeBase());
  const uint32_t clock = ThreadClock(g);
  DeviceObject& d = Device(wait.device);
  if (d.wait_callback == 0) {
    return;
  }
  // The wait's length in milliseconds (f1), the thread's clock steps (r6).
  const float ticks = float(double(time - wait.start_time));
  const float milliseconds = ticks * float(d.time_base_scale) * kMillisecondsPerSecond;
  g.ctx.f1.f64 = double(milliseconds);
  g.CallAddress(d.wait_callback, 0u, uint32_t(wait.reason), 0u, clock - uint32_t(wait.start));
}

void GpuHung(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  // The library prints its report of the GPU's registers here (read through
  // the GPU's register window; a log line on the PC).
  SBX_LOG_ERROR("renderer: gpu: the graphics library saw no GPU progress past fence {:08X} "
                "(the device's fence {:08X}): the GPU counts as hung",
                uint32_t(Word(d.progress_block)), uint32_t(d.current_fence));
  if (d.hang_callback != 0) {
    // Carries on without the GPU: every fence counts as passed.
    d.flags_10929 |= device_flags_10929::kNoGpu | 0x2;
    Word(d.progress_block) = uint32_t(d.current_fence) - 2;
    d.link.pending_kicks = 0;
    MarkHangReported();
    return;
  }
  SBX_LOG_ERROR("renderer: gpu: the GPU is hung and can't be recovered (the graphics "
                "library's debugger break)");
  ::guest::Trap(g.ctx, g.base, 22);  // the library's trap: logged, and the wait ends
}

void WaitForFence(Guest& g, uint32_t device, uint32_t fence, uint32_t reason) {
  if (fence == 0) {
    return;
  }
  DeviceObject& d = Device(device);
  // Passed once the GPU's last fence is at or past it (counted back from
  // the device's next fence).
  auto passed = [&] {
    const uint32_t current = d.current_fence;
    return current - fence >= current - LoadShared(Word(d.progress_block));
  };
  if (passed()) {
    return;
  }
  if (fence == d.current_fence) {
    // Its fence is in the segment being written.
    if (d.recorded_start != 0) {
      return;
    }
    renderer::EndCommandSegment(g, device);  // ends the segment (wrapped: renderer/draw_packets.cpp)
  }
  if (passed()) {
    return;
  }
  StackFrame frame(g.ctx, 144);
  const uint32_t wait_address = frame.Local(80);
  GpuWait& wait = Object<GpuWait>(wait_address);
  BeginWait(g, wait, device, reason);
  while (!passed()) {
    if (renderer::PollGpuWait(g, wait_address) == 0) {  // the wait's poll (wrapped: renderer/gpu_link.cpp)
      break;
    }
  }
  EndWait(g, wait);
}

void RingWait(Guest& g, uint32_t device, uint32_t address, uint32_t wraps) {
  DeviceObject& d = Device(device);
  // Free once the GPU's ring position is in the same pass, or one pass
  // behind and past the address.
  auto free = [&] {
    const uint32_t position = LoadShared(Word(uint32_t(d.progress_block) + 4));
    const uint32_t behind = (wraps - position) & 3;
    return behind == 0 || (behind == 1 && address <= (position & ~3u));
  };
  if (free()) {
    return;
  }
  StackFrame frame(g.ctx, 144);
  const uint32_t wait_address = frame.Local(80);
  GpuWait& wait = Object<GpuWait>(wait_address);
  BeginWait(g, wait, device, wait_reason::kRingRoom);
  while (renderer::PollGpuWait(g, wait_address) != 0 && !free()) {  // the poll (wrapped)
  }
  EndWait(g, wait);
}

// --- The ring ---

uint32_t AllocateRing(Guest& g, uint32_t device, uint32_t kind, uint32_t& bytes,
                      uint32_t alignment) {
  DeviceObject& d = Device(device);
  DeviceRing& ring = d.ring;
  const uint32_t words = bytes >> 2;
  if ((kind & 1) != 0) {
    // A data room: after the segment's end, or at the ring's start.
    uint32_t data_end = ring.data_end;
    if (data_end == 0) {
      data_end = uint32_t(d.command_end) + 52;
    }
    const uint32_t mask = alignment - 1;
    uint32_t start = (data_end + alignment - 1) & ~mask;
    uint32_t end = words * 4 + start;
    const uint32_t wraps = ring.wraps;
    if (end <= ring.end) {
      if (d.recorded_start != 0) {
        // The recorded commands mustn't be overwritten.
        const int32_t passes = int32_t(uint32_t(d.recorded_wraps) - wraps);
        if (passes == -1 || (passes == 0 && d.recorded_start < end)) {
          return 0;
        }
      }
      ring.data_end = end;
      renderer::WaitForRing(g, device, end, wraps,
                            kDataRoomWaitReturn);  // the ring wait (wrapped: renderer/gpu_link.cpp)
      return start;
    }
    start = (uint32_t(ring.low_end) + alignment - 1) & ~mask;
    end = words * 4 + start;
    if (d.recorded_start != 0) {
      const int32_t passes = int32_t(uint32_t(d.recorded_wraps) - wraps - 1);
      if (passes == -1 || (passes == 0 && d.recorded_start < end)) {
        return 0;
      }
    }
    if (end > ring.segment_start) {
      return 0;
    }
    ring.low_end = end;
    renderer::WaitForRing(g, device, end, wraps + 1, kDataRoomWaitReturn);  // the ring wait (wrapped)
    return start;
  }

  // A segment: after the last segment's data, or at the ring's start.
  uint32_t after = ring.data_end;
  if (after == 0) {
    after = uint32_t(d.command_write) + 4;
  }
  uint32_t start = (after + 31) & ~31u;
  const uint32_t wanted = words != 0 ? words : 52;
  const uint32_t room_words = std::max(wanted, uint32_t(ring.segment_min_bytes) >> 2);
  const uint32_t room_bytes = room_words * 4;
  uint32_t end = std::min(room_bytes + start, uint32_t(ring.end));
  if (int32_t(end - start) >> 2 < int32_t(wanted)) {
    // Wraps to the ring's start.
    start = (uint32_t(ring.low_end) + 31) & ~31u;
    end = room_bytes + start;
    ring.low_end = uint32_t(ring.start);
    ring.wraps = uint32_t(ring.wraps) + 1;
    d.flags_10930 |= device_flags_10930::kRingWrapped;
  }
  if (d.recorded_start != 0) {
    const int32_t passes = int32_t(uint32_t(d.recorded_wraps) - uint32_t(ring.wraps));
    if (passes == -1 || (passes == 0 && d.recorded_start < end)) {
      // Up to the recorded commands only.
      end = d.recorded_start;
      if (ring.wraps != d.recorded_wraps || int32_t(end - start) >> 2 < int32_t(wanted)) {
        return 0;
      }
    }
  }
  renderer::WaitForRing(g, device, end, uint32_t(ring.wraps),
                        kSegmentWaitReturn);  // the ring wait (wrapped)
  bytes = uint32_t(int32_t(end - start) >> 2) << 2;
  return start;
}

uint32_t Room(Guest& g, uint32_t device, uint32_t words, uint32_t alignment) {
  DeviceObject& d = Device(device);
  uint32_t bytes = words * 4;
  if ((d.flags_10929 & device_flags_10929::kOutOfMemory) != 0) {
    return 0;
  }
  const uint32_t room = CallRingAllocator(g, d, 1, bytes, alignment);
  d.ring.data_used = uint32_t(d.ring.data_used) + bytes;
  if (d.ring.data_used > d.ring.data_budget && d.recorded_start == 0) {
    // The segment ends at the next check.
    d.command_limit = uint32_t(d.command_write);
    d.command_end = uint32_t(d.command_write) + kSegmentReserve;
    if (d.ring.low_end != d.ring.start) {
      d.ring.data_end = uint32_t(d.ring.end);
    }
  }
  if (room == 0) {
    d.flags_10929 |= device_flags_10929::kOutOfMemory;
  }
  return room;
}

// --- Segments ---

uint32_t EndSegment(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  if (d.recorded_start == 0 && (d.flags & device_flags::kRecording) == 0) {
    // The cache flushes waiting go first, in a kick of their own.
    const CacheFlushes flushes = WriteCacheFlushes(g, device);
    if (flushes.words != 0) {
      if (const uint32_t room = Room(g, device, 4, 4); room != 0) {
        renderer::KickDeferred(g, device, room, flushes.address, flushes.words, 0u,
                               AddressOf(&d.tiling_list));  // the deferred kick (renderer/gpu_link.cpp)
      }
    }
  }
  CloseSegment(g, device);
  if ((d.flags & device_flags::kRecording) == 0 && Word(kWaitAtFirstSegment) != 0 &&
      (d.flags_10929 & device_flags_10929::kNoGpu) == 0) {
    WaitForFence(g, device, uint32_t(d.current_fence) - 2, wait_reason::kNone);
    d.flags_10929 |= device_flags_10929::kNoGpu;
  }
  return d.command_write;
}

uint32_t BeginSegment(Guest& g, uint32_t device, uint32_t words) {
  DeviceObject& d = Device(device);
  if ((d.flags_10929 & device_flags_10929::kOutOfMemory) != 0) {
    const uint32_t spare = d.spare_commands;
    d.command_write = spare;
    d.command_end = spare + kSpareBytes;
    d.command_limit = spare + kSpareBytes - kSegmentReserve;
    return 0;
  }
  uint32_t bytes = words != 0 ? (words + kSegmentTailWords) * 4 : 0;
  if (const uint32_t capture = d.capture; capture != 0 && Word(capture + 164) != 0 &&
                                          bytes <= d.ring.segment_min_bytes) {
    bytes = d.ring.segment_min_bytes;
  }
  const uint32_t start = CallRingAllocator(g, d, 2, bytes, 32);
  uint32_t write, end;
  if (start == 0) {
    d.flags_10929 |= device_flags_10929::kOutOfMemory;
    write = d.spare_commands;
    end = write + kSpareBytes;
  } else {
    write = start - 4;
    d.ring.segment_start = start;
    d.ring.data_end = 0;
    d.ring.data_used = 0;
    end = ((bytes >> 2) - kSegmentTailWords) * 4 + write;
  }
  d.command_write = write;
  d.command_end = end;
  d.command_limit = end - kSegmentReserve;
  // The ring's half this segment reuses: its last fence.
  u32_be& fence = d.segment_fences[(d.creation_flags & 1) != 0 ? 1 : 0];
  WaitForFence(g, device, fence, wait_reason::kSegment);
  fence = 0;
  return start;
}

void CloseSegment(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  const uint32_t start = d.ring.segment_start;
  uint32_t end = uint32_t(d.command_write) + 4;
  if ((d.flags_10929 & device_flags_10929::kOutOfMemory) == 0) {
    if ((d.flags & device_flags::kRecording) != 0) {
      // A capture keeps the segment's place.
      const uint32_t capture = d.capture;
      const int32_t words = int32_t(end - start) >> 2;
      if (capture != 0 && Word(capture + 164) != 0 && words != 0) {
        uint32_t record = d.extra_write;
        if (record >= d.extra_end) {
          record = NextCaptureBlock(g, device);
        }
        Word(record) = GpuAddress(start);
        Word(record + 4) = uint32_t(words);
        d.extra_write = record + 8;
      }
    } else if (d.recorded_start != 0) {
      // While tiling: the segment's place in the tiling list.
      const int32_t words = int32_t(end - start) >> 2;
      if (words != 0) {
        DeviceRecordList& list = d.tiling_list;
        uint32_t record = list.write;
        if (record + 8 > list.end) {
          record = NextListBlock(g, AddressOf(&list));
        }
        Word(record) = uint32_t(words) | kSegmentRecord;
        Word(record + 4) = GpuAddress(start);
        list.write = record + 8;
      }
    } else {
      const uint32_t fenced_end = WriteFences(d, end);
      end = renderer::KickDeferred(g, device, fenced_end, GpuAddress(start),
                                   uint32_t(int32_t(fenced_end - start) >> 2), 0u,
                                   AddressOf(&d.tiling_list));  // the kick (renderer/gpu_link.cpp)
    }
  }
  const uint32_t next = (end + 31) & ~31u;
  if (next > d.command_limit) {
    d.command_write = end - 4;
    BeginSegment(g, device, 0);
    return;
  }
  d.ring.segment_start = next;
  d.command_write = next - 4;
  if (d.capture_object != 0 && d.ring.data_end != 0) {
    d.ring.data_end = (uint32_t(d.ring.data_end) + 4095) & ~4095u;
  }
}

uint32_t WriteFences(DeviceObject& d, uint32_t write) {
  const uint32_t wraps = d.ring.wraps;
  const uint32_t command_write = d.command_write;
  const uint32_t block = d.progress_block;
  const uint32_t position = (wraps & 3) | command_write;
  const uint32_t fence = d.current_fence;
  d.fenced_wraps = wraps;
  d.fenced_write = command_write;
  // The ring position into the progress block's +4, then the fence into +0.
  const uint32_t words[] = {kFenceWrite, kFenceEvent, GpuAddress(block + 4) | 2, position,
                            kFenceWrite, kFenceEvent, GpuAddress(block) | 2,     fence};
  for (uint32_t i = 0; i < 8; i++) {
    Word(write + 4 * i) = words[i];
  }
  if (d.capture_object == 0 && (d.flags_10929 & device_flags_10929::kNoGpu) != 0) {
    // No GPU: the processor writes them.
    Word(block) = fence;
    Word(block + 4) = position;
  }
  d.current_fence = fence + 2;
  return write + 32;
}

CacheFlushes WriteCacheFlushes(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  const uint32_t range = AddressOf(&d.deferred_flush_end);
  const uint64_t empty = 0x00000000FFFFFFFFull;
  const bool locked = std::byteswap(*reinterpret_cast<uint64_t*>(guest::Host(range))) != empty;
  const bool wrapped = (d.flags_10930 & device_flags_10930::kRingWrapped) != 0;
  const uint32_t words = (uint32_t(wrapped) + uint32_t(locked)) * 11;
  CacheFlushes flushes;
  if (words == 0) {
    return flushes;
  }
  const uint32_t room = Room(g, device, words, 32);
  if (room == 0) {
    return flushes;
  }
  uint32_t at = room;
  if (locked) {
    // What other threads' locks wrote.
    const FlushRange taken = TakeDeferredFlush(range);
    const uint32_t base = taken.start & 0xFFFFF000;
    WriteCacheFlush(at, kFlushLocked, base, ((taken.end + 4095) & 0xFFFFF000) - base);
    at += 44;
  }
  if (wrapped) {
    // The whole ring.
    const uint32_t base = GpuAddress(d.ring.start) & 0xFFFFF000;
    WriteCacheFlush(at, kFlushRing, base, ((GpuAddress(d.ring.end) + 4095) & 0xFFFFF000) - base);
  }
  flushes.address = GpuAddress(room);
  flushes.words = words;
  return flushes;
}

FlushRange TakeDeferredFlush(uint32_t range) {
  uint64_t* both = reinterpret_cast<uint64_t*>(guest::Host(range));
  const uint64_t taken =
      std::byteswap(__atomic_exchange_n(both, std::byteswap(uint64_t(0x00000000FFFFFFFFull)),
                                        __ATOMIC_SEQ_CST));
  return {uint32_t(taken), uint32_t(taken >> 32)};
}

uint32_t CommandRoom(Guest& g, uint32_t device, uint32_t words) {
  DeviceObject& d = Device(device);
  const uint32_t bytes = words * 4;
  if (uint32_t(d.command_write) + bytes > d.command_end) {
    renderer::EndCommandSegment(g, device);  // ends the segment (wrapped: renderer/draw_packets.cpp)
    if (uint32_t(d.command_write) + bytes > d.command_end &&
        BeginSegment(g, device, words) == 0) {
      return 0;
    }
  }
  return d.command_write;
}

void FinishCommands(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  uint32_t write = d.command_write;
  if (write > d.command_limit) {
    write = renderer::EndCommandSegment(g, device);  // ends the segment (wrapped)
  }
  CommandWriter commands(write);
  commands.Put(kWaitUntilRegister);
  commands.Put(kWaitUntilIdle);
  d.command_write = commands.at();
  WaitForFence(g, device, d.current_fence, wait_reason::kFinish);
  while (LoadShared(d.link.pending_kicks) != 0) {
  }
}

// --- Lists ---

uint32_t NextListBlock(Guest& g, uint32_t list_address) {
  DeviceRecordList& list = Object<DeviceRecordList>(list_address);
  if (const uint32_t block = list.block; block != 0) {
    Word(block) = GpuAddress(list.write) - kListLink;
  }
  constexpr uint32_t kBlockWords = 4224;
  uint32_t block = Room(g, list.device, kBlockWords, 128);
  if (block == 0) {
    block = Device(list.device).spare_commands;
    list.first_block = 0;
  } else {
    Word(block) = GpuAddress(block + 4) - kListLink;
    if (const uint32_t write = list.write; write != 0) {
      Word(write) = GpuAddress(block) - kListLink;
    }
    // (The library flushes the new block from the data cache: nothing on the PC.)
  }
  list.block = block;
  list.write = block + 4;
  list.end = block + 4220;
  return block + 4;
}

namespace {

// A new block of `words` for a list the device keeps (its block, write and
// end words, and the capture's word for its first block's link).
uint32_t NextDeviceBlock(Guest& g, uint32_t device, uint32_t words, u32_be& block_word,
                         u32_be& write_word, u32_be& end_word, uint32_t capture_link,
                         bool keep_top_bit) {
  DeviceObject& d = Device(device);
  const uint32_t previous = block_word;
  const uint32_t room = Room(g, device, words, 128);
  uint32_t block;
  if ((d.flags_10929 & device_flags_10929::kOutOfMemory) != 0) {
    block = d.spare_commands;
  } else {
    block = room;
    block_word = room;
    Word(room) = 0;
    if (keep_top_bit) {
      Word(room + 4) = Word(room + 4) & 0x7FFFFFFF;
    }
    const uint32_t link = GpuAddress(room) - kListLink;
    if (previous == 0) {
      Word(uint32_t(d.capture) + capture_link) = link;
    } else {
      Word(previous) = link;
      const uint32_t records = uint32_t(int32_t(uint32_t(write_word) - previous - 8) >> 3);
      if (keep_top_bit) {
        Word(previous + 4) = (Word(previous + 4) & 0x80000000) | (records & 0x7FFFFFFF);
      } else {
        Word(previous + 4) = records;
      }
    }
  }
  write_word = block + 8;
  end_word = block + words * 4;
  return block + 8;
}

}  // namespace

uint32_t NextPendingBlock(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  // 502 words: 250 records of two words after the link and count.
  return NextDeviceBlock(g, device, 502, d.pending_block, d.pending_write, d.pending_end, 112,
                         true);
}

uint32_t NextCaptureBlock(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  return NextDeviceBlock(g, device, 18, d.extra_block, d.extra_write, d.extra_end, 116, false);
}

void CloseList(DeviceRecordList& list) {
  Word(list.block) = GpuAddress(list.write) - kListLink;
  Word(list.write) = kListEnd;
  list.end = 0;
}

// --- Interrupts and tiling ---

uint32_t WriteInterrupt(DeviceObject& d, uint32_t write, uint32_t processors, uint32_t callback,
                        uint32_t argument) {
  CommandWriter commands(write);
  if ((processors & 0xC0FFFFFF) == 0) {
    commands.Put(kWaitUntilRegister);
    commands.Put(kWaitUntilIdle);
  }
  uint32_t cpus = (processors >> 24) & 0x3F;
  // The callback and its argument into the callback registers.
  commands.Put(kInterruptRegisters);
  commands.Put(callback);
  commands.Put(argument);
  if (cpus == 0) {
    cpus = 4;
  }
  const uint32_t block = GpuAddress(d.interrupt_block) | 2;
  // The processors' mask; a wait until the callback block has none left;
  // the interrupt; the same wait; the callback register reset.
  const uint32_t words[] = {kInterruptMaskRegister, cpus,  kInterruptWait, 19,
                            block,                  cpus,  0xFFFFFFFF,     256,
                            kInterruptCommand,      cpus,  kInterruptCpuRegister, cpus,
                            kInterruptWait,         19,    block,          0,
                            0xFFFFFFFF,             256,   kCallbackRegister, kNoCallback};
  for (const uint32_t word : words) {
    commands.Put(word);
  }
  return commands.at();
}

void Interrupt(Guest& g, uint32_t device, uint32_t processors, uint32_t callback,
               uint32_t argument) {
  DeviceObject& d = Device(device);
  uint32_t write = d.command_write;
  if (write > d.command_limit) {
    write = renderer::EndCommandSegment(g, device);  // ends the segment (wrapped)
  }
  d.command_write = WriteInterrupt(d, write, processors, callback, argument);
}

uint32_t KickTiling(Guest& g, uint32_t device, uint32_t tile_count, uint32_t processors) {
  DeviceObject& d = Device(device);
  CacheFlushes flushes;
  if ((d.flags_10929 & device_flags_10929::kOutOfMemory) == 0) {
    flushes = WriteCacheFlushes(g, device);
  }
  // The worker's interrupt, with the tiling list's first block.
  const uint32_t interrupt = Room(g, device, 100, 32);
  uint32_t interrupt_end = flushes.address;
  if (interrupt != 0) {
    const uint32_t list = GpuAddress(d.tiling_list.first_block) - kListLink;
    interrupt_end =
        WriteInterrupt(d, interrupt - 4, processors | 1, kTilingWorkerCallback, list) + 4;
  }
  uint32_t kick_room = Room(g, device, 32, 4);
  if (kick_room == 0) {
    kick_room = flushes.address;
  }
  d.recorded_start = 0;
  d.recorded_wraps = 0;
  if ((d.flags_10929 & device_flags_10929::kOutOfMemory) != 0) {
    RestoreRing(d);
    d.flags_10929 &= uint8_t(~device_flags_10929::kOutOfMemory);
    return 1;
  }
  CloseList(d.tiling_list);
  CloseList(d.predicated_draws);
  const uint32_t saved_list = AddressOf(&d.saved_tiling_list);
  if (flushes.words != 0) {
    kick_room = renderer::KickDeferred(g, device, kick_room, flushes.address, flushes.words, 0u,
                                       saved_list);  // the deferred kick (renderer/gpu_link.cpp)
  }
  if (d.capture_object != 0 || (d.flags_10929 & device_flags_10929::kNoGpu) == 0) {
    const uint32_t interrupts = tile_count <= 1 ? 1 : 2;
    renderer::KickDeferred(g, device, kick_room, GpuAddress(interrupt),
                           uint32_t(int32_t(interrupt_end - interrupt) >> 2), interrupts,
                           saved_list);  // the deferred kick
  }
  return 0;
}

void RestoreRing(DeviceObject& d) {
  d.command_write = uint32_t(d.saved_ring[0]);
  d.command_end = uint32_t(d.saved_ring[1]);
  d.command_limit = uint32_t(d.saved_ring[1]) - kSegmentReserve;
  d.ring.segment_start = uint32_t(d.saved_ring[2]);
  d.ring.low_end = uint32_t(d.saved_ring[3]);
  d.ring.data_end = uint32_t(d.saved_ring[4]);
  d.ring.wraps = uint32_t(d.saved_ring[5]);
}

uint32_t WakeTilingWorker(Guest& g, uint32_t list) {
  DeviceObject& d = Device(LibraryDevice());
  d.link.queued_list = list;
  const uint32_t processor = game::kernel::CurrentProcessor(g)->processor_number;
  return guest::kernel::SetEvent(AddressOf(d.workers[processor].event));
}

void RunTilingJob(Guest& g, uint32_t worker) {
  LinkState& state = Object<LinkState>(Object<TilingWorker>(worker).link);
  // Calls the job function for the run's command at job_index.
  auto call_job = [&] {
    const uint32_t function = state.job_function;
    state.lock = 0;
    g.CallAddress(function, worker, uint32_t(state.job_argument), uint32_t(state.job_data),
                  uint32_t(state.job_index));
  };
  TakeLock(state.lock);
  state.depth = uint32_t(state.depth) + 1;
  uint32_t at = 0;
  // A nested job carries on with the run of commands being called.
  bool in_run = int32_t(uint32_t(state.depth)) > 1;
  if (!in_run) {
    const uint32_t list = state.queued_list;
    if (list == 0) {
      state.depth = 0;
      state.lock = 0;
      return;
    }
    const uint32_t record = list + 4;
    state.busy = 1;
    state.queued_list = 0;
    state.list = list;
    renderer::Memcpy(g, AddressOf(&state.begin), record,
           uint32_t(sizeof(TilingBeginRecord)));  // memcpy (wrapped)
    at = record + uint32_t(sizeof(TilingBeginRecord));
    if (state.tile_index == 1) {
      MarkTiles(record);
    }
    state.tile_select = 0x7FFFFFFF;
    WriteTileSelect(g, state);
  }
  for (;;) {
    if (in_run) {
      state.job_index = uint32_t(state.job_index) + 1;
      if (state.job_index < state.job_count) {
        call_job();
        continue;
      }
      at = state.resume;
      state.job_index = 0;
      in_run = false;
      continue;
    }
    const uint32_t word = Word(at);
    if ((word & 0x80000000) == 0) {
      // A run of commands for the job function: the count, then the data.
      state.job_index = 0;
      state.job_count = word & 0xFFFF;
      state.job_data = at + 4;
      state.resume = at + 4 + ((word >> 16) & 0x7FFF);
      call_job();
      in_run = true;
      continue;
    }
    if (word == 0x80000000) {
      // The job function and its argument.
      state.job_function = uint32_t(Word(at + 4));
      state.job_argument = uint32_t(Word(at + 8));
      at += 12;
      continue;
    }
    if ((word & 0xC0000000) == 0xC0000000) {
      // The block's end: the next block, or the list ends.
      uint32_t next = word;
      if (word == kListEnd) {
        next = NextTilingBlock(g, state, at);
        if (next == 0) {
          return;
        }
      }
      at = next + 4;
      state.list = next;
      continue;
    }
    // Tiling commands.
    state.waiting = 1;
    state.depth = uint32_t(state.depth) - 1;
    if (state.depth != 0) {
      // A job below runs them: wait for it.
      state.resume = at;
      state.lock = 0;
      while (LoadShared(state.waiting) != 0) {
      }
      TakeLock(state.lock);
    } else {
      at = RunTilingCommands(g, at, state);
      state.waiting = 0;
    }
    state.depth = uint32_t(state.depth) + 1;
  }
}

void MarkTiles(uint32_t record_address) {
  const TilingBeginRecord& record = Object<TilingBeginRecord>(record_address);
  const uint32_t tile_count = record.tile_count;
  uint32_t block = record.predicated_list;
  for (;;) {
    // Each block: its end, then 16-byte records (the command's predicate
    // word, the extent in 8-pixel units: left, right, top, bottom).
    const uint32_t end = Word(block);
    uint32_t at = block + 4;
    for (; at < end; at += 16) {
      const uint32_t left = uint32_t(Object<guest::u16_be>(at + 4)) * 8;
      const uint32_t right = (uint32_t(Object<guest::u16_be>(at + 6)) + 1) * 8;
      const uint32_t top = uint32_t(Object<guest::u16_be>(at + 8)) * 8;
      const uint32_t bottom = (uint32_t(Object<guest::u16_be>(at + 10)) + 1) * 8;
      uint32_t mask = 0;
      for (uint32_t tile = tile_count - 1;; tile--) {
        const DeviceRect& rect = Object<DeviceRect>(record_address + 8 + 16 * tile);
        mask <<= 2;
        if (uint32_t(rect.left) < right && uint32_t(rect.right) > left &&
            uint32_t(rect.top) < bottom && uint32_t(rect.bottom) > top) {
          mask |= 3;
        }
        if (tile == 0) {
          break;
        }
      }
      Word(uint32_t(Word(at)) + 8) = mask;
    }
    block = Word(at);
    if (block == kListEnd) {
      return;
    }
  }
}

void WriteTileSelect(Guest& g, LinkState& state) {
  const uint32_t flags = state.tile_flags;
  const bool all = int32_t(flags) < 0;
  uint32_t select = (!all && (flags & 0x40000000) != 0) ? 1 : 2;
  const uint32_t shift = (uint32_t(state.tile_index) * 2) & 0x3F;
  select = shift >= 32 ? 0 : select << shift;
  if (state.tile_index == 0 && !all) {
    select |= 0x80000000;
  }
  const uint32_t device = LibraryDevice();
  DeviceObject& d = Device(device);
  if (select == state.tile_select) {
    return;
  }
  StackFrame frame(g.ctx, 112);
  const uint32_t words = frame.Local(80);
  Word(words + 4) = select;
  state.tile_select = select;
  Word(words) = kTileSelectCommand;
  if (const uint32_t object = d.capture_object; object != 0) {
    g.CallVirtual(At<u32_be>(object), 6, words, 2u, 0u);  // the capture's primary ring write
  }
  if (const uint32_t callback = d.debug_callback; callback != 0) {
    g.CallAddress(callback, 1u, words, 2u, 0u);
  }
  WritePrimary(g, device, words, 2);
  if (const uint32_t object = d.capture_object; object != 0) {
    g.CallVirtual(At<u32_be>(object), 7);  // written
  }
  if (const uint32_t callback = d.debug_callback; callback != 0) {
    g.CallAddress(callback, 2u, 0u, 0u, 0u);
  }
}

uint32_t RunTilingCommands(Guest& g, uint32_t at, LinkState& state) {
  const uint32_t device = LibraryDevice();
  uint32_t word = Word(at);
  if ((word & 0x80000000) == 0) {
    return at;
  }
  for (;;) {
    const uint32_t command = word & 0xFF000000;
    switch (command) {
      case 0x80000000:  // the commands for the job function: stop here
        return at;
      case 0x81000000: {  // a segment to kick: its size in words and address
        StackFrame frame(g.ctx, 128);
        const uint32_t pair = frame.Local(80);
        Word(pair) = word & 0x00FFFFFF;
        Word(pair + 4) = uint32_t(Word(at + 4));
        renderer::KickGpu(g, device, pair, 1u);  // the kick (renderer/gpu_link.cpp)
        at += 8;
        break;
      }
      case 0x82000000:  // (stays on the same word, as the library does)
        break;
      case 0x83000000:  // a section drawn once per tile
        state.list_83 = uint32_t(state.list);
        state.resume_83 = at;
        state.tile_flags = uint32_t(state.tile_flags) | 0x40000000;
        at += 4;
        break;
      case 0x84000000:  // the section's end
        at += 4;
        state.tile_flags = uint32_t(state.tile_flags) & ~0x40000000u;
        if ((state.tile_flags & 0x80000000) != 0) {
          at = state.resume_85;
          state.list = uint32_t(state.list_85);
        }
        break;
      case 0x85000000: {  // toggles the tile pass
        const uint32_t list = state.list;
        state.resume_85 = at;
        at += 4;
        state.list_85 = list;
        uint32_t flags = state.tile_flags;
        if (int32_t(flags) >= 0) {
          state.list = uint32_t(state.list_83);
          at = state.resume_83;
        }
        flags = (flags & 0x7FFFFFFF) | (int32_t(flags) >= 0 ? 0x80000000 : 0);
        state.tile_flags = flags;
        break;
      }
      case 0x86000000:  // the tiles' loop begins
        state.list_86 = uint32_t(state.list);
        state.resume_86 = at;
        state.tile_flags = uint32_t(state.tile_flags) | 0x20000000;
        at += 4;
        break;
      case 0x87000000: {  // the tiles' loop ends: the next tile, from the loop's start
        const uint32_t tile = uint32_t(state.tile_index) + 1;
        at += 4;
        const uint32_t count = state.begin.tile_count;
        state.tile_index = tile;
        state.tile_flags = uint32_t(state.tile_flags) & ~0x20000000u;
        if (tile < count) {
          if (tile == 1 && count != 1) {
            state.list = AddressOf(&state.unknown_88);
            at = AddressOf(&state.end_mark);
          } else {
            state.list = uint32_t(state.list_86);
            at = state.resume_86;
          }
        } else if (tile == count) {
          state.tile_index = 0;
        }
        break;
      }
      case 0x88000000:  // the locked cache cleared
        ClearLockedCache(g);
        at += 4;
        break;
      case 0x89000000:  // the tiling processors waited for, the cache unlocked
        WaitForTilingWorkers(g);
        guest::kernel::UnlockCache();
        at += 4;
        break;
      default:
        if (word == kListEnd) {
          return at;
        }
        // A link to the list's next block.
        at = word + 4;
        state.list = word;
        break;
    }
    WriteTileSelect(g, state);
    word = Word(at);
    if ((word & 0x80000000) == 0) {
      return at;
    }
  }
}

uint32_t NextTilingBlock(Guest& g, LinkState& state, uint32_t at) {
  const uint32_t lock = AddressOf(&state.spin_lock);
  game::ProcessorBlock* processor = game::kernel::CurrentProcessor(g);
  const uint32_t level = guest::kernel::AcquireSpinLockAtDispatchLevel(processor, lock);
  const uint32_t next = Word(at);
  if (next != kListEnd) {
    guest::kernel::ReleaseSpinLockToLevel(processor, lock, level);
    return next;
  }
  // The list ended: the worker waits for the next.
  const uint32_t event = AddressOf(state.event);
  state.depth = uint32_t(state.depth) - 1;
  if (state.depth != 0) {
    guest::kernel::ResetEvent(event);
  } else {
    state.pending_kicks = uint32_t(state.pending_kicks) - 1;
    guest::kernel::SetEvent(event);
    state.busy = 0;
  }
  state.resume = at;
  guest::kernel::ReleaseSpinLockToLevel(processor, lock, level);
  state.lock = 0;
  guest::kernel::WaitForObject(event, 0u, 0u, game::kernel::Caller(g));
  return 0;
}

void WaitForTilingWorkers(Guest& g) {
  const uint32_t device = LibraryDevice();
  DeviceObject& d = Device(device);
  for (TilingWorker& worker : d.workers) {
    if (worker.work == 0) {
      continue;
    }
    const uint32_t value = (uint32_t(worker.fence_value) & ~3u) | (worker.fence_flags & 3);
    StackFrame frame(g.ctx, 144);
    const uint32_t wait_address = frame.Local(80);
    GpuWait& wait = Object<GpuWait>(wait_address);
    BeginWait(g, wait, device, wait_reason::kNone);
    while (renderer::PollGpuWait(g, wait_address) != 0 &&  // the poll (wrapped)
           LoadShared(Word(worker.fence_word)) != value) {
    }
    EndWait(g, wait);
  }
}

void ClearLockedCache(Guest& g) {
  constexpr uint32_t kLockedCache = 0x7F100000;
  constexpr uint32_t kLockedBytes = 0x20000;
  guest::kernel::LockCache();
  std::memset(guest::Host(kLockedCache), 0, kLockedBytes);
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

// --- The primary ring ---

uint32_t PrimaryRoom(Guest& g, uint32_t device, uint32_t write, uint32_t words) {
  DeviceObject& d = Device(device);
  const uint32_t end = (write + words) & d.primary_mask;
  // Full while the GPU's read position (progress block +60) is inside the
  // words to write.
  auto full = [&] {
    const uint32_t read = LoadShared(Word(uint32_t(d.progress_block) + 60));
    if (write >= end) {
      return write < read || read <= end;
    }
    return write < read && read <= end;
  };
  if (!full()) {
    return end;
  }
  StackFrame frame(g.ctx, 144);
  const uint32_t wait_address = frame.Local(80);
  GpuWait& wait = Object<GpuWait>(wait_address);
  BeginWait(g, wait, device, wait_reason::kPrimaryRing);
  while (renderer::PollGpuWait(g, wait_address) != 0 && full()) {  // the poll (wrapped)
  }
  EndWait(g, wait);
  return end;
}

void WritePrimary(Guest& g, uint32_t device, uint32_t words, uint32_t count) {
  DeviceObject& d = Device(device);
  uint32_t write = d.link.primary_write;
  const uint32_t mask = d.primary_mask;
  const uint32_t ring = d.primary_ring;
  PrimaryRoom(g, device, write, count);
  for (uint32_t i = 0; i < count; i++) {
    Word(ring + write * 4) = uint32_t(Word(words + 4 * i));
    write = (write + 1) & mask;
  }
  d.link.primary_write = write;
}

// --- Ownership ---

void AcquireThreadOwnership(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  if (d.owner_thread != 0) {
    CurrentThreadId(g);  // (the library's owner check, compiled out)
  }
  d.owner_thread = CurrentThreadId(g);
}

void ReleaseThreadOwnership(uint32_t device) {
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  Device(device).owner_thread = 0;
}

void SetVerticalBlankCallback(uint32_t device, uint32_t callback) {
  Device(device).vblank_callback = callback;
}

}  // namespace link
}  // namespace renderer::device
