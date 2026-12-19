// ReXGlue's guest memory as a page_ops Space (memory_page_ops.h): its page
// tables while --sbx_memory is off. Goes at the cut.

#pragma once

#include "game/memory_page_ops.h"

#include <rex/system/xmemory.h>

namespace game::memory::page_ops {

// The two sides' page states and protections are the same bits.
static_assert(uint32_t(rex::memory::kMemoryAllocationReserve) == guest::kPageReserved);
static_assert(uint32_t(rex::memory::kMemoryAllocationCommit) == guest::kPageCommitted);
static_assert(uint32_t(rex::memory::kMemoryProtectRead) == guest::kProtectRead);
static_assert(uint32_t(rex::memory::kMemoryProtectWrite) == guest::kProtectWrite);
static_assert(uint32_t(rex::memory::kMemoryProtectNoCache) == guest::kProtectNoCache);
static_assert(uint32_t(rex::memory::kMemoryProtectWriteCombine) == guest::kProtectWriteCombine);

struct SdkSpace {
  using Heap = rex::memory::BaseHeap;
  using Info = rex::memory::HeapAllocationInfo;

  rex::memory::Memory& memory;

  Heap* HeapAt(uint32_t address) { return memory.LookupHeap(address); }
  Heap* HeapFor(bool physical, uint32_t page_size) {
    return memory.LookupHeapByType(physical, page_size);
  }
  static bool IsImage(Heap* heap) {
    return heap->heap_type() == rex::memory::HeapType::kGuestXex;
  }
  static uint32_t PhysicalStart(Heap* heap) {
    return static_cast<rex::memory::PhysicalHeap*>(heap)->GetPhysicalAddress(heap->heap_base());
  }
  void Zero(uint32_t address, uint32_t size) { memory.Zero(address, size); }
  void Fill(uint32_t address, uint32_t size, uint8_t value) { memory.Fill(address, size, value); }
};

}  // namespace game::memory::page_ops
