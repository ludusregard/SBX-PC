// SBX's own memory: the game's heap, the C runtime's and
// XAPI's allocation calls over it, and the virtual and physical page calls,
// all in guest memory.
//
// Three layers:
// - Pages (memory_pages.cpp): virtual and physical pages over guest memory's
//   page tables (guest/memory.h), with the console's
//   placement (the page size picks the view, physical pages are where the GPU
//   reads them).
// - The process heap (heap.cpp): one thread-safe heap for every small-block
//   call (HeapAlloc, LocalAlloc, malloc, operator new, XMemAlloc), so a block
//   from any of them can be freed by any other, as the game does.
// - The game's own allocators over those (allocators.cpp).

#pragma once

#include "game/app.h"
#include "game/critical_section.h"
#include "game/guest_types.h"
#include "game/threads.h"

#include <cstdint>

namespace game::memory {

// The setting, read once: an allocator can't change at run time.
bool On();

// A block of the system's own memory (committed, zeroed, read-write; the
// audio layer's buffers and handles): SBX's system heap. 0 when there's none.
uint32_t AllocateSystemBlock(uint32_t bytes);
void FreeSystemBlock(uint32_t address);

// --- Kernel values the page calls take and give ---

// Allocation types (MEM_*).
constexpr uint32_t kCommit = 0x00001000;
constexpr uint32_t kReserve = 0x00002000;
constexpr uint32_t kDecommit = 0x00004000;
constexpr uint32_t kRelease = 0x00008000;
constexpr uint32_t kReset = 0x00080000;
constexpr uint32_t kTopDown = 0x00100000;
constexpr uint32_t kNoZero = 0x00800000;
constexpr uint32_t kLargePages = 0x20000000;  // 64 KB pages
constexpr uint32_t kHugePages = 0x80000000;   // 16 MB pages

// Protections (PAGE_*).
constexpr uint32_t kPageNoAccess = 0x001;
constexpr uint32_t kPageReadOnly = 0x002;
constexpr uint32_t kPageReadWrite = 0x004;
constexpr uint32_t kPageExecuteAny = 0x0F0;  // the four execute protections
constexpr uint32_t kPageNoCache = 0x200;
constexpr uint32_t kPageWriteCombine = 0x400;

// Status codes, as the kernel gives them (the last error is made from them).
constexpr uint32_t kStatusSuccess = 0;
constexpr uint32_t kStatusUnsuccessful = 0xC0000001;
constexpr uint32_t kStatusInvalidParameter = 0xC000000D;
constexpr uint32_t kStatusNoMemory = 0xC0000017;
constexpr uint32_t kStatusAccessDenied = 0xC0000022;
constexpr uint32_t kStatusNotAllocated = 0xC00000A0;

// The 4 KB header before each of the game's memory blocks (Memory::Alloc,
// AllocPhysicalEx, AllocPhysical). A block whose header carries the magic is
// freed some frames later (models.cpp's put-off frees).
struct MemoryBlockHeader {
  static constexpr uint32_t kMagic = 0x584C4D4D;  // "XLMM"
  static constexpr uint32_t kVirtual = 0;         // VirtualAlloc'd
  static constexpr uint32_t kPhysical = 1;        // XPhysicalAllocEx'd
  static constexpr uint32_t kAttributes = 2;      // XMemAlloc'd (models.cpp's AllocPhysical)

  guest::u32_be magic;
  guest::u32_be kind;
  guest::u32_be countdown;   // frames to wait before the free
  guest::u32_be attributes;  // XMemFree's, for a kAttributes block
};
GUEST_SIZE(MemoryBlockHeader, 16);
constexpr uint32_t kMemoryBlockHeaderBytes = 4096;

// The memory blocks' lock (a critical section the put-off frees take too), held while alive.
constexpr uint32_t kMemoryBlocksLock = 0x8296E198;
class MemoryBlocksLock {
 public:
  explicit MemoryBlocksLock(guest::Guest& g) : g_(g) { CriticalSectionEnter(g_, kMemoryBlocksLock); }
  ~MemoryBlocksLock() { kernel::LeaveCriticalSection(g_, kMemoryBlocksLock); }
  MemoryBlocksLock(const MemoryBlocksLock&) = delete;
  MemoryBlocksLock& operator=(const MemoryBlocksLock&) = delete;

 private:
  guest::Guest& g_;
};

// --- Pages (memory_pages.cpp) ---

struct PageRange {
  uint32_t address = 0;
  uint32_t bytes = 0;
  uint32_t status = kStatusSuccess;
};

// Reserves and/or commits virtual pages (NtAllocateVirtualMemory). `address` 0
// picks a place; committed pages are zeroed unless kNoZero.
PageRange AllocatePages(uint32_t address, uint32_t bytes, uint32_t type, uint32_t protect);
// Decommits a range (kDecommit) or releases a whole region (NtFreeVirtualMemory).
PageRange FreePages(uint32_t address, uint32_t bytes, uint32_t type);

// Physical pages between two physical addresses (MmAllocatePhysicalMemoryEx):
// 4 KB pages at 0xE0000000, 64 KB (kLargePages) at 0xA0000000, 16 MB
// (kHugePages) at 0xC0000000, from the top of the range. 0 when out of memory.
uint32_t AllocatePhysicalPages(uint32_t bytes, uint32_t protect, uint32_t lowest,
                               uint32_t highest, uint32_t alignment);
void FreePhysicalPages(uint32_t address);
// The region's size in bytes (MmQueryAllocationSize), 0 if none.
uint32_t PhysicalRegionSize(uint32_t address);
// The page's protection as PAGE_* values (MmQueryAddressProtect), 0 if none.
uint32_t PageProtection(uint32_t address);

// Committed, zeroed 4 KB pages for the heap, and their release.
uint32_t AllocateHeapPages(uint32_t bytes);
void FreeHeapPages(uint32_t address);

// VirtualAlloc and VirtualFree: as the pages calls, failures to the last error.
uint32_t AllocateVirtual(guest::Guest& g, uint32_t address, uint32_t bytes, uint32_t type,
                         uint32_t protect);
bool FreeVirtual(guest::Guest& g, uint32_t address, uint32_t bytes, uint32_t type);

// XPhysicalAlloc: `address` -1 places it anywhere, else at that physical address.
uint32_t AllocatePhysical(guest::Guest& g, uint32_t bytes, uint32_t address, uint32_t alignment,
                          uint32_t protect);
// XPhysicalAllocEx: between two physical addresses.
uint32_t AllocatePhysicalInRange(guest::Guest& g, uint32_t bytes, uint32_t lowest,
                                 uint32_t highest, uint32_t alignment, uint32_t protect);
void FreePhysical(uint32_t address);  // XPhysicalFree

// --- The process heap (heap.cpp) ---

// HeapAlloc's flags.
constexpr uint32_t kHeapZeroMemory = 0x08;
constexpr uint32_t kHeapReallocInPlaceOnly = 0x10;

// Blocks are 16-byte aligned; 0 when out of memory.
uint32_t HeapAllocate(uint32_t bytes, uint32_t flags);
// False for an address that isn't a busy block of the heap.
bool HeapRelease(uint32_t block);
// 0 when it can't (the block stays as it was).
uint32_t HeapReallocate(uint32_t block, uint32_t bytes, uint32_t flags);
// The size asked for, or 0xFFFFFFFF for an address that isn't a busy block.
uint32_t HeapBlockSize(uint32_t block);

// GetProcessHeap: the process heap's handle (0 before its set-up).
uint32_t ProcessHeapHandle();
// The process heap's set-up (XAPI's, from xstart): 1 when there is a heap
// or the image asks for none.
uint32_t SetUpProcessHeap(guest::Guest& g);

// The C runtime over the heap. A failure runs the recompiled function's own
// error path (the new handler, errno, bad_alloc).
uint32_t Malloc(guest::Guest& g, uint32_t bytes);
void Free(guest::Guest& g, uint32_t block);
uint32_t Realloc(guest::Guest& g, uint32_t block, uint32_t bytes);
uint32_t Calloc(guest::Guest& g, uint32_t count, uint32_t size);
uint32_t OperatorNew(guest::Guest& g, uint32_t bytes);
void OperatorDelete(guest::Guest& g, uint32_t block);
// The end of a deleting destructor: `object` freed when its flags' bit 0 is
// set. Returns `object`.
uint32_t DeleteIfFlagged(guest::Guest& g, uint32_t object, uint32_t flags);
// operator new[] and delete[]: the same heap calls.
inline uint32_t OperatorNewArray(guest::Guest& g, uint32_t bytes) { return OperatorNew(g, bytes); }
inline void OperatorDeleteArray(guest::Guest& g, uint32_t block) { OperatorDelete(g, block); }
// The same for a block by pointer.
inline void OperatorDelete(guest::Guest& g, const void* block) {
  OperatorDelete(g, guest::AddressOf(block));
}
inline void OperatorDeleteArray(guest::Guest& g, const void* block) {
  OperatorDelete(g, guest::AddressOf(block));
}
// _msize: the block's size; -1 with EINVAL for a null block.
uint32_t Msize(guest::Guest& g, uint32_t block);

// XMemAlloc and XMemFree: bit 31 of the attributes picks physical memory
// (bits 24-27 the alignment's power of two, bits 28-29 the protection),
// bit 30 zeroes; otherwise the heap.
uint32_t AllocateByAttributes(guest::Guest& g, uint32_t bytes, uint32_t attributes);
void FreeByAttributes(guest::Guest& g, uint32_t block, uint32_t attributes);

// --- The game's allocators (allocators.cpp) ---

// WordVector::Allocate: the vector's storage for `count` words; false for
// none (count 0).
bool AllocateWords(guest::Guest& g, app::Vector<guest::u32_be>* vector, uint32_t count);

// Memory::Alloc: page-aligned virtual memory with a block header, not zeroed.
uint32_t AllocateBlock(guest::Guest& g, uint32_t bytes);
// Memory::AllocPhysicalEx: physical memory between two addresses, with a block header.
uint32_t AllocatePhysicalBlock(guest::Guest& g, uint32_t bytes, uint32_t lowest, uint32_t highest,
                               uint32_t alignment, uint32_t protect);

}  // namespace game::memory
