// SBX's memory calls (--sbx_memory): virtual pages (NtAllocateVirtualMemory,
// NtFreeVirtualMemory, NtQueryVirtualMemory), physical pages
// (MmAllocatePhysicalMemoryEx, MmFreePhysicalMemory, MmGetPhysicalAddress,
// MmQueryAddressProtect, MmQueryAllocationSize), the cache lock
// (KeLockL2, KeUnlockL2) and the image header's fields
// (RtlImageXexHeaderField), on SBX's page tables (guest/memory.h). Each gives
// what ReXGlue's kernel gives for the same input: the game was tested against
// those answers.

#include "base/log.h"
#include "game/guest_types.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/title.h"
#include "guest/memory.h"

#include <algorithm>
#include <cstdint>

namespace guest::kernel {

namespace {

// Kernel statuses.
constexpr uint32_t kSuccess = 0;
constexpr uint32_t kUnsuccessful = 0xC0000001;
constexpr uint32_t kInvalidParameter = 0xC000000D;
constexpr uint32_t kNoMemory = 0xC0000017;
constexpr uint32_t kAccessDenied = 0xC0000022;
constexpr uint32_t kNotAllocated = 0xC00000A0;

// The calls' allocation types (MEM_*).
constexpr uint32_t kMemCommit = 0x00001000;
constexpr uint32_t kMemReserve = 0x00002000;
constexpr uint32_t kMemDecommit = 0x00004000;
constexpr uint32_t kMemFree = 0x00010000;
constexpr uint32_t kMemPrivate = 0x00020000;
constexpr uint32_t kMemReset = 0x00080000;
constexpr uint32_t kMemTopDown = 0x00100000;
constexpr uint32_t kMemNoZero = 0x00800000;
constexpr uint32_t kMemLargePages = 0x20000000;
constexpr uint32_t kMemHugePages = 0x80000000;

// The calls' protections (PAGE_*).
constexpr uint32_t kPageNoAccess = 0x001;
constexpr uint32_t kPageReadOnly = 0x002;
constexpr uint32_t kPageReadWrite = 0x004;
constexpr uint32_t kPageExecuteRead = 0x020;
constexpr uint32_t kPageExecuteReadWrite = 0x040;
constexpr uint32_t kPageNoCache = 0x200;
constexpr uint32_t kPageWriteCombine = 0x400;

Memory& Sbx() { return *SbxMemory(); }

uint32_t RoundUp(uint32_t value, uint32_t step) {
  return value == 0 ? step : (value + step - 1) / step * step;
}

// PAGE_* to the page tables' protection.
uint32_t FromPageProtect(uint32_t protect) {
  uint32_t result = 0;
  if ((protect & (kPageReadOnly | kPageExecuteRead)) != 0) {
    result = kProtectRead;
  } else if ((protect & (kPageReadWrite | kPageExecuteReadWrite)) != 0) {
    result = kProtectRead | kProtectWrite;
  }
  if ((protect & kPageNoCache) != 0) {
    result |= kProtectNoCache;
  }
  if ((protect & kPageWriteCombine) != 0) {
    result |= kProtectWriteCombine;
  }
  return result;
}

// The page tables' protection to PAGE_*.
uint32_t ToPageProtect(uint32_t protect) {
  uint32_t result;
  if ((protect & (kProtectRead | kProtectWrite)) == 0) {
    result = kPageNoAccess;
  } else if ((protect & kProtectWrite) == 0) {
    result = kPageReadOnly;
  } else {
    result = kPageReadWrite;
  }
  if ((protect & kProtectNoCache) != 0) {
    result |= kPageNoCache;
  }
  if ((protect & kProtectWriteCombine) != 0) {
    result |= kPageWriteCombine;
  }
  return result;
}

// The region description NtQueryVirtualMemory fills (MEMORY_BASIC_INFORMATION).
struct MemoryInformation {
  u32_be base_address;
  u32_be allocation_base;
  u32_be allocation_protect;
  u32_be region_size;
  u32_be state;
  u32_be protect;
  u32_be type;
};
GUEST_SIZE(MemoryInformation, 28);

// NtAllocateVirtualMemory: reserves and/or commits virtual pages at
// [base_out] (0 picks a place) for [size_out] bytes; both words get what was
// done. Committed pages are zeroed unless MEM_NOZERO.
uint32_t AllocateVirtualMemory(uint32_t base_out, uint32_t size_out, uint32_t type,
                               uint32_t protect_bits) {
  if (base_out == 0 || size_out == 0 || *At<u32_be>(size_out) == 0) {
    return kInvalidParameter;
  }
  if ((type & (kMemCommit | kMemReset | kMemReserve)) == 0) {
    return kInvalidParameter;
  }
  if ((type & kMemReset) != 0 && (type & ~kMemReset) != 0) {
    return kInvalidParameter;
  }
  const uint32_t requested_base = *At<u32_be>(base_out);
  uint32_t page_size;
  if (requested_base != 0) {
    // A given address takes its table's page size.
    PageHeap* heap = Sbx().LookupHeap(requested_base);
    if (heap == nullptr || heap->kind() != HeapKind::kVirtual) {
      return kInvalidParameter;
    }
    page_size = heap->page_size();
  } else {
    page_size = (type & kMemLargePages) != 0 ? 0x10000u : 0x1000u;
  }
  const uint32_t base = requested_base - requested_base % page_size;
  // Some callers pass the size negated.
  const uint32_t requested_size = *At<u32_be>(size_out);
  uint32_t size = int32_t(requested_size) < 0 ? uint32_t(-int32_t(requested_size)) : requested_size;
  // With no address, regions are in 64 KB steps. An address inside a page
  // takes every page up to its last byte's.
  size = RoundUp(size + (requested_base - base), base != 0 ? page_size : 0x10000u);

  // MEM_RESET alone asks for neither: nothing is made (no memory).
  uint32_t allocation = 0;
  if ((type & kMemReset) != 0) {
    SBX_LOG_WARN("memory: NtAllocateVirtualMemory with MEM_RESET isn't done");
  }
  if ((type & kMemReserve) != 0) {
    allocation |= kPageReserved;
  }
  if ((type & kMemCommit) != 0) {
    allocation |= kPageCommitted;
  }
  const uint32_t protect = FromPageProtect(protect_bits);
  uint32_t address = 0;
  PageHeap* heap;
  bool was_committed = false;
  if (base != 0) {
    heap = Sbx().LookupHeap(base);
    if (heap == nullptr) {
      return kInvalidParameter;
    }
    if (heap->page_size() != page_size) {
      return kAccessDenied;
    }
    RegionInfo before;
    was_committed = heap->QueryRegionInfo(base, &before) && (before.state & kPageCommitted) != 0;
    if (allocation != 0 && heap->AllocFixed(base, size, page_size, allocation, protect)) {
      address = base;
    }
  } else {
    heap = Sbx().LookupHeapByType(false, page_size);
    if (allocation != 0) {
      heap->Alloc(size, page_size, allocation, protect, (type & kMemTopDown) != 0, &address);
    }
  }
  if (address == 0) {
    return kNoMemory;
  }
  if ((type & kMemNoZero) == 0 && (type & kMemCommit) != 0) {
    // Zeroed through a writable mapping, then the asked-for protection.
    if ((protect & kProtectWrite) == 0) {
      heap->Protect(address, size, kProtectRead | kProtectWrite);
    }
    if (!was_committed) {
      Sbx().Zero(address, size);
    }
    if ((protect & kProtectWrite) == 0) {
      heap->Protect(address, size, protect);
    }
  }
  *At<u32_be>(base_out) = address;
  *At<u32_be>(size_out) = size;
  return kSuccess;
}

// NtFreeVirtualMemory: decommits [size_in_out] bytes at [base_in_out]
// (MEM_DECOMMIT), or releases the region starting there; both words get
// what was done.
uint32_t FreeVirtualMemory(uint32_t base_in_out, uint32_t size_in_out, uint32_t type) {
  if (base_in_out == 0 || size_in_out == 0) {
    return kInvalidParameter;
  }
  uint32_t base = *At<u32_be>(base_in_out);
  uint32_t size = *At<u32_be>(size_in_out);
  if (base == 0) {
    return kNotAllocated;
  }
  PageHeap* heap = Sbx().LookupHeap(base);
  if (heap == nullptr || heap->kind() != HeapKind::kVirtual) {
    return kInvalidParameter;
  }
  bool done;
  if (type == kMemDecommit) {
    // Every page holding a byte of the range.
    const uint32_t offset = base % heap->page_size();
    base -= offset;
    size = RoundUp(size + offset, heap->page_size());
    done = heap->Decommit(base, size);
  } else {
    done = heap->Release(base, &size);
  }
  if (!done) {
    return kUnsuccessful;
  }
  *At<u32_be>(base_in_out) = base;
  *At<u32_be>(size_in_out) = size;
  return kSuccess;
}

// NtQueryVirtualMemory: the region at `address` into `information`.
uint32_t QueryVirtualMemory(uint32_t address, uint32_t information, uint32_t region_type) {
  if (region_type > 2) {
    return kInvalidParameter;
  }
  PageHeap* heap = Sbx().LookupHeap(address);
  RegionInfo region;
  if (heap == nullptr || !heap->QueryRegionInfo(address, &region)) {
    return kInvalidParameter;
  }
  MemoryInformation* out = At<MemoryInformation>(information);
  out->base_address = region.base_address;
  out->allocation_base = region.allocation_base;
  out->allocation_protect = ToPageProtect(region.allocation_protect);
  out->region_size = region.region_size;
  if ((region.state & kPageCommitted) != 0) {
    out->state = kMemCommit;
  } else if ((region.state & kPageReserved) != 0) {
    out->state = kMemReserve;
  } else {
    out->state = kMemFree;
  }
  out->protect = ToPageProtect(region.protect);
  out->type = kMemPrivate;
  return kSuccess;
}

// MmAllocatePhysicalMemoryEx: physical pages between two physical addresses,
// from the top; the page size picks the view (MEM_LARGE_PAGES 64 KB at
// 0xA0000000, MEM_16MB_PAGES at 0xC0000000, else 4 KB at 0xE0000000). The
// pages aren't cleared. 0 when there's no room.
uint32_t AllocatePhysicalMemory(uint32_t size, uint32_t protect_bits, uint32_t lowest,
                                uint32_t highest, uint32_t alignment) {
  if ((protect_bits & (kPageReadOnly | kPageReadWrite)) == 0) {
    SBX_LOG_ERROR("memory: MmAllocatePhysicalMemoryEx with protection 0x{:X}", protect_bits);
    return 0;
  }
  uint32_t page_size = 0x1000;
  if ((protect_bits & kMemLargePages) != 0) {
    page_size = 0x10000;
  } else if ((protect_bits & kMemHugePages) != 0) {
    page_size = 0x1000000;
  }
  const uint32_t rounded_size = RoundUp(size, page_size);
  const uint32_t rounded_alignment = RoundUp(alignment, page_size);
  PageHeap* heap = Sbx().LookupHeapByType(true, page_size);
  // The bounds are physical: to the view's addresses (the 4 KB view starts
  // 4 KB into physical memory; a bound below the view's start is its start).
  const uint32_t heap_base = heap->heap_base();
  const uint32_t first_physical = heap->GetPhysicalAddress(heap_base);
  const uint32_t low = lowest > first_physical ? lowest - first_physical : 0;
  const uint32_t high = highest > first_physical ? highest - first_physical : 0;
  const uint32_t low_address = heap_base + std::min(low, heap->heap_size() - 1);
  const uint32_t high_address = heap_base + std::min(high, heap->heap_size() - 1);
  uint32_t address = 0;
  if (!heap->AllocRange(low_address, high_address, rounded_size, rounded_alignment,
                        kPageReserved | kPageCommitted, FromPageProtect(protect_bits), true,
                        &address)) {
    return 0;
  }
  return address;
}

// MmFreePhysicalMemory: the region starting at `address`.
void FreePhysicalMemory(uint32_t address) {
  PageHeap* heap = Sbx().LookupHeap(address);
  if (heap == nullptr || !heap->Release(address)) {
    SBX_LOG_WARN("memory: MmFreePhysicalMemory(0x{:08X}): no region starts there", address);
  }
}

// MmGetPhysicalAddress: a physical view's address in physical memory, 0 for
// others.
uint32_t PhysicalAddress(uint32_t address) {
  const uint32_t physical = Sbx().GetPhysicalAddress(address);
  return physical == 0xFFFFFFFFu ? 0 : physical;
}

// MmQueryAddressProtect: the page's protection as PAGE_*, 0 when none.
uint32_t AddressProtect(uint32_t address) {
  PageHeap* heap = Sbx().LookupHeap(address);
  uint32_t protect = 0;
  if (heap == nullptr || !heap->QueryProtect(address, &protect)) {
    protect = 0;
  }
  return protect == 0 ? 0 : ToPageProtect(protect);
}

// MmQueryAllocationSize: the region's size in bytes, 0 when none.
uint32_t AllocationSize(uint32_t address) {
  PageHeap* heap = Sbx().LookupHeap(address);
  uint32_t size = 0;
  if (heap == nullptr || !heap->QuerySize(address, &size)) {
    size = 0;
  }
  return size;
}

// RtlImageXexHeaderField: the field `key` of the image header at `header`:
// the value itself (a key whose low byte is 0), the address of its value
// word (low byte 1), or the address of its bytes; 0 when it isn't there.
uint32_t ImageHeaderField(uint32_t header, uint32_t key) {
  const title::ImageHeader* head = At<title::ImageHeader>(header);
  const uint32_t count = head->field_count;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t entry_address =
        header + uint32_t(sizeof(title::ImageHeader) + i * sizeof(title::ImageHeaderField));
    const title::ImageHeaderField* entry = At<title::ImageHeaderField>(entry_address);
    if (entry->key != key) {
      continue;
    }
    switch (key & 0xFF) {
      case 0x00:
        return entry->value;
      case 0x01:
        return AddressOf(&entry->value);
      default:
        return header + entry->value;
    }
  }
  return 0;
}

// --- The imports: arguments from the guest registers, answers in r3 ---

void AnswerAllocateVirtualMemory(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = AllocateVirtualMemory(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}
void AnswerFreeVirtualMemory(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = FreeVirtualMemory(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}
void AnswerQueryVirtualMemory(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = QueryVirtualMemory(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}
void AnswerAllocatePhysicalMemoryEx(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = AllocatePhysicalMemory(ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32);
}
void AnswerFreePhysicalMemory(PPCContext& ctx, uint8_t*) { FreePhysicalMemory(ctx.r4.u32); }
void AnswerGetPhysicalAddress(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = PhysicalAddress(ctx.r3.u32);
}
void AnswerQueryAddressProtect(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = AddressProtect(ctx.r3.u32);
}
void AnswerQueryAllocationSize(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = AllocationSize(ctx.r3.u32);
}
// The L2 cache lock: the host's caches need none.
void AnswerLockL2(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }
void AnswerUnlockL2(PPCContext&, uint8_t*) {}
void AnswerImageHeaderField(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = ImageHeaderField(ctx.r3.u32, ctx.r4.u32);
}

}  // namespace
}  // namespace guest::kernel

using guest::kernel::Group;

SBX_KERNEL_IMPORT(NtAllocateVirtualMemory, Group::kMemory,
                  guest::kernel::AnswerAllocateVirtualMemory)
SBX_KERNEL_IMPORT(NtFreeVirtualMemory, Group::kMemory, guest::kernel::AnswerFreeVirtualMemory)
SBX_KERNEL_IMPORT(NtQueryVirtualMemory, Group::kMemory, guest::kernel::AnswerQueryVirtualMemory)
SBX_KERNEL_IMPORT(MmAllocatePhysicalMemoryEx, Group::kMemory,
                  guest::kernel::AnswerAllocatePhysicalMemoryEx)
SBX_KERNEL_IMPORT(MmFreePhysicalMemory, Group::kMemory, guest::kernel::AnswerFreePhysicalMemory)
SBX_KERNEL_IMPORT(MmGetPhysicalAddress, Group::kMemory, guest::kernel::AnswerGetPhysicalAddress)
SBX_KERNEL_IMPORT(MmQueryAddressProtect, Group::kMemory, guest::kernel::AnswerQueryAddressProtect)
SBX_KERNEL_IMPORT(MmQueryAllocationSize, Group::kMemory, guest::kernel::AnswerQueryAllocationSize)
SBX_KERNEL_IMPORT(KeLockL2, Group::kMemory, guest::kernel::AnswerLockL2)
SBX_KERNEL_IMPORT(KeUnlockL2, Group::kMemory, guest::kernel::AnswerUnlockL2)
SBX_KERNEL_IMPORT(RtlImageXexHeaderField, Group::kMemory, guest::kernel::AnswerImageHeaderField)
