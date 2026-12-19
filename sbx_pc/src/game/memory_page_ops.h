// The page calls' rules (memory_pages.cpp) over either guest memory's page
// tables: SBX's (guest/memory.h, with --sbx_memory) or ReXGlue's. A `Space`
// gives the tables and the memory:
//   using Heap; using Info;          the table and its region description
//   Heap* HeapAt(uint32_t address);  the table an address is in, or null
//   Heap* HeapFor(bool physical, uint32_t page_size);
//   static bool IsImage(Heap*);      the image's tables
//   static uint32_t PhysicalStart(Heap*);  a physical view's first physical address
//   void Zero(uint32_t address, uint32_t size);
//   void Fill(uint32_t address, uint32_t size, uint8_t value);
// Both tables take the same page states and protections (guest::PageState,
// guest::PageProtect) and have the same calls.

#pragma once

#include "game/memory.h"
#include "guest/memory.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace game::memory::page_ops {

constexpr uint32_t kSmallPage = 0x1000;
constexpr uint32_t kLargePage = 0x10000;
constexpr uint32_t kHugePage = 0x1000000;
// A new region (no address given) is reserved in 64 KB steps.
constexpr uint32_t kRegionGranularity = 0x10000;

// The kernel's rounding: 0 rounds up to one step.
inline uint32_t RoundUp(uint32_t value, uint32_t step) {
  return value == 0 ? step : (value + step - 1) / step * step;
}

// PAGE_* to a table's protection.
inline uint32_t ToTableProtect(uint32_t protect) {
  uint32_t result = 0;
  if ((protect & (kPageReadOnly | 0x20)) != 0) {  // read-only, or execute-read
    result |= guest::kProtectRead;
  } else if ((protect & (kPageReadWrite | 0x40)) != 0) {  // read-write, or execute-read-write
    result |= guest::kProtectRead | guest::kProtectWrite;
  }
  if ((protect & kPageNoCache) != 0) {
    result |= guest::kProtectNoCache;
  }
  if ((protect & kPageWriteCombine) != 0) {
    result |= guest::kProtectWriteCombine;
  }
  return result;
}

// A table's protection back to PAGE_*.
inline uint32_t ToPageProtect(uint32_t protect) {
  const bool read = (protect & guest::kProtectRead) != 0;
  const bool write = (protect & guest::kProtectWrite) != 0;
  uint32_t result =
      !read && !write ? kPageNoAccess : (read && !write ? kPageReadOnly : kPageReadWrite);
  if ((protect & guest::kProtectNoCache) != 0) {
    result |= kPageNoCache;
  }
  if ((protect & guest::kProtectWriteCombine) != 0) {
    result |= kPageWriteCombine;
  }
  return result;
}

struct Span {
  uint32_t address;
  uint32_t bytes;
};

// The parts of a range not committed yet (a commit over committed pages keeps
// their contents).
template <typename Heap, typename Info>
std::vector<Span> UncommittedSpans(Heap* heap, uint32_t address, uint32_t bytes) {
  std::vector<Span> spans;
  const uint32_t end = address + bytes;
  for (uint32_t at = address; at < end;) {
    Info info{};
    heap->QueryRegionInfo(at, &info);
    const uint32_t run = std::min(std::max(info.region_size, heap->page_size()), end - at);
    if ((info.state & guest::kPageCommitted) == 0) {
      spans.push_back({at, run});
    }
    at += run;
  }
  return spans;
}

// NtAllocateVirtualMemory's rules: reserves and/or commits virtual pages;
// `address` 0 picks a place; committed pages are zeroed unless kNoZero.
template <typename Space>
PageRange AllocatePages(Space& space, uint32_t address, uint32_t bytes, uint32_t type,
                        uint32_t protect) {
  using Heap = typename Space::Heap;
  using Info = typename Space::Info;
  PageRange result;
  if ((type & (kCommit | kReserve | kReset)) == 0 || ((type & kReset) != 0 && type != kReset)) {
    result.status = kStatusInvalidParameter;
    return result;
  }
  if ((protect & kPageExecuteAny) != 0) {
    result.status = kStatusAccessDenied;
    return result;
  }
  const uint32_t page = (type & kLargePages) != 0 ? kLargePage : kSmallPage;
  const uint32_t base_address = address - address % page;
  // Some callers pass the size negated.
  uint32_t size = int32_t(bytes) < 0 ? uint32_t(-int32_t(bytes)) : bytes;
  // An address inside a page takes every page up to its last byte's.
  size = RoundUp(size + (address - base_address), base_address != 0 ? page : kRegionGranularity);

  if (type == kReset) {
    // The contents may go: nothing to do on pages that stay mapped.
    Heap* heap = base_address != 0 ? space.HeapAt(base_address) : nullptr;
    if (heap == nullptr) {
      result.status = kStatusInvalidParameter;
      return result;
    }
    result.address = base_address;
    result.bytes = size;
    return result;
  }

  uint32_t allocation = 0;
  if ((type & kReserve) != 0) {
    allocation |= guest::kPageReserved;
  }
  if ((type & kCommit) != 0) {
    allocation |= guest::kPageCommitted;
  }
  const uint32_t table_protect = ToTableProtect(protect);

  uint32_t placed = 0;
  std::vector<Span> to_zero;
  if (base_address != 0) {
    Heap* heap = space.HeapAt(base_address);
    if (heap == nullptr) {
      result.status = kStatusInvalidParameter;
      return result;
    }
    if (heap->page_size() != page) {
      result.status = kStatusAccessDenied;
      return result;
    }
    to_zero = UncommittedSpans<Heap, Info>(heap, base_address, size);
    if (heap->AllocFixed(base_address, size, page, allocation, table_protect)) {
      placed = base_address;
    }
  } else {
    Heap* heap = space.HeapFor(false, page);
    heap->Alloc(size, page, allocation, table_protect, (type & kTopDown) != 0, &placed);
    to_zero.push_back({placed, size});
  }
  if (placed == 0) {
    result.status = kStatusNoMemory;
    return result;
  }
  if ((type & kCommit) != 0 && (type & kNoZero) == 0) {
    for (const Span& span : to_zero) {
      space.Zero(span.address, span.bytes);
    }
  }
  result.address = placed;
  result.bytes = size;
  return result;
}

// NtFreeVirtualMemory's rules: decommits a range (kDecommit) or releases a
// whole region.
template <typename Space>
PageRange FreePages(Space& space, uint32_t address, uint32_t bytes, uint32_t type) {
  using Heap = typename Space::Heap;
  PageRange result;
  if (address == 0) {
    result.status = kStatusNotAllocated;
    return result;
  }
  Heap* heap = space.HeapAt(address);
  if (heap == nullptr) {
    result.status = kStatusNotAllocated;
    return result;
  }
  if (Space::IsImage(heap)) {
    result.status = kStatusUnsuccessful;  // the image's pages
    return result;
  }
  uint32_t size = 0;
  bool done;
  if (type == kDecommit) {
    // Every page holding a byte of the range.
    const uint32_t offset = address % heap->page_size();
    address -= offset;
    size = RoundUp(bytes + offset, heap->page_size());
    done = heap->Decommit(address, size);
  } else {
    done = heap->Release(address, &size);
  }
  if (!done) {
    result.status = kStatusUnsuccessful;
    return result;
  }
  result.address = address;
  result.bytes = size;
  return result;
}

// MmAllocatePhysicalMemoryEx's rules: the page size picks the view, from the
// top of the range; 0 when out of memory.
template <typename Space>
uint32_t AllocatePhysicalPages(Space& space, uint32_t bytes, uint32_t protect, uint32_t lowest,
                               uint32_t highest, uint32_t alignment) {
  using Heap = typename Space::Heap;
  if ((protect & (kPageReadOnly | kPageReadWrite)) == 0) {
    return 0;
  }
  uint32_t page = kSmallPage;
  if ((protect & kLargePages) != 0) {
    page = kLargePage;
  } else if ((protect & kHugePages) != 0) {
    page = kHugePage;
  }
  const uint32_t size = RoundUp(bytes, page);
  const uint32_t step = RoundUp(alignment, page);

  Heap* heap = space.HeapFor(true, page);
  const uint32_t heap_base = heap->heap_base();
  const uint32_t heap_size = heap->heap_size();
  // Physical addresses to the view's: the 4 KB view starts 4 KB into physical
  // memory, but a range given at both ends is taken as the view's own.
  uint32_t first_physical = Space::PhysicalStart(heap);
  if (lowest != 0 && highest != 0) {
    first_physical = 0;
  }
  const uint32_t low = lowest > first_physical ? lowest - first_physical : 0;
  const uint32_t high = highest > first_physical ? highest - first_physical : 0;
  const uint32_t low_address = heap_base + std::min(low, heap_size - 1);
  const uint32_t high_address = heap_base + std::min(high, heap_size - 1);

  uint32_t address = 0;
  if (!heap->AllocRange(low_address, high_address, size, step,
                        guest::kPageReserved | guest::kPageCommitted, ToTableProtect(protect), true,
                        &address)) {
    return 0;
  }
  // Released physical pages keep what was in them; new ones start clear.
  space.Zero(address, size);
  return address;
}

template <typename Space>
void FreePhysicalPages(Space& space, uint32_t address) {
  if (auto* heap = space.HeapAt(address)) {
    heap->Release(address);
  }
}

// MmQueryAllocationSize: the region's size in bytes, 0 if none.
template <typename Space>
uint32_t PhysicalRegionSize(Space& space, uint32_t address) {
  auto* heap = space.HeapAt(address);
  uint32_t size = 0;
  if (heap == nullptr || !heap->QuerySize(address, &size)) {
    return 0;
  }
  return size;
}

// MmQueryAddressProtect: the page's protection as PAGE_* values, 0 if none.
template <typename Space>
uint32_t PageProtection(Space& space, uint32_t address) {
  auto* heap = space.HeapAt(address);
  uint32_t protect = 0;
  if (heap == nullptr || !heap->QueryProtect(address, &protect) || protect == 0) {
    return 0;
  }
  return ToPageProtect(protect);
}

// Committed, zeroed 4 KB pages for the heap.
template <typename Space>
uint32_t AllocateHeapPages(Space& space, uint32_t bytes) {
  auto* heap = space.HeapFor(false, kSmallPage);
  const uint32_t size = RoundUp(bytes, kSmallPage);
  uint32_t address = 0;
  if (!heap->Alloc(size, kSmallPage, guest::kPageReserved | guest::kPageCommitted,
                   guest::kProtectRead | guest::kProtectWrite, false, &address)) {
    return 0;
  }
  space.Zero(address, size);
  return address;
}

template <typename Space>
void FreeHeapPages(Space& space, uint32_t address) {
  if (auto* heap = space.HeapAt(address)) {
    heap->Release(address);
  }
}

// A thread's guest stack in the stack range (0x70000000-0x7F000000), as the
// kernel makes one: `size` rounded up to the range's page, a no-access guard
// page below and above, the whole filled with `fill`.
struct StackPages {
  uint32_t allocation = 0;
  uint32_t limit = 0;  // the lowest usable address
  uint32_t top = 0;    // one past the highest
};
constexpr uint32_t kStackRangeBegin = 0x70000000;
constexpr uint32_t kStackRangeEnd = 0x7F000000;

template <typename Space>
bool AllocateStack(Space& space, uint32_t size, uint8_t fill, StackPages* stack) {
  auto* heap = space.HeapAt(kStackRangeBegin);
  const uint32_t page = heap->page_size();
  const uint32_t usable = (size + page - 1) / page * page;
  const uint32_t whole = usable + 2 * page;
  uint32_t address = 0;
  if (!heap->AllocRange(kStackRangeBegin, kStackRangeEnd, whole, page,
                        guest::kPageReserved | guest::kPageCommitted,
                        guest::kProtectRead | guest::kProtectWrite, false, &address)) {
    return false;
  }
  stack->allocation = address;
  stack->limit = address + page;
  stack->top = stack->limit + usable;
  space.Fill(address, whole, fill);
  heap->Protect(address, page, guest::kProtectNoAccess);
  heap->Protect(stack->top, page, guest::kProtectNoAccess);
  return true;
}

template <typename Space>
void FreeStack(Space& space, uint32_t allocation) {
  if (allocation != 0) {
    space.HeapAt(kStackRangeBegin)->Release(allocation);
  }
}

// SBX's memory as a Space.
struct SbxSpace {
  using Heap = guest::PageHeap;
  using Info = guest::RegionInfo;

  guest::Memory& memory;

  Heap* HeapAt(uint32_t address) { return memory.LookupHeap(address); }
  Heap* HeapFor(bool physical, uint32_t page_size) {
    return memory.LookupHeapByType(physical, page_size);
  }
  static bool IsImage(Heap* heap) { return heap->kind() == guest::HeapKind::kImage; }
  static uint32_t PhysicalStart(Heap* heap) { return heap->GetPhysicalAddress(heap->heap_base()); }
  void Zero(uint32_t address, uint32_t size) { memory.Zero(address, size); }
  void Fill(uint32_t address, uint32_t size, uint8_t value) { memory.Fill(address, size, value); }
};

}  // namespace game::memory::page_ops
