// Virtual and physical pages (--native_memory): VirtualAlloc, VirtualFree and
// the XPhysical calls, and the heap's pages.
//
// The rules are the console's (memory_page_ops.h), over the guest memory the
// game runs in: SBX's page tables with --sbx_memory (guest/memory.h), else
// ReXGlue's. Either way pages ours and the remaining direct kernel calls'
// (the graphics library's MmFreePhysicalMemory) are the same pages.
// Placement: virtual pages at 0x00000000 (4 KB) or 0x40000000 (64 KB);
// physical pages in the view their page size picks (0xE0000000 4 KB,
// 0xA0000000 64 KB, 0xC0000000 16 MB), all over the one 512 MB of physical
// memory the renderer reads by physical address (renderer/state.h,
// GpuPhysicalAddress).

#include "game/memory.h"

#include "base/settings.h"
#include "game/memory_page_ops.h"
#include "game/memory_sdk_space.h"

SBX_SETTING_BOOL(native_memory, true, "Overrides", "System",
                 "The game's heap, its allocation calls and its page calls on SBX's own "
                 "allocator. Read at start-up.");

namespace game::memory {

bool On() {
  static const bool on = SBX_GET(native_memory);
  return on;
}

namespace {

using guest::At;
using guest::Guest;
using guest::u32_be;
using page_ops::SdkSpace;

// XPhysicalAlloc's switch to 4 KB pages: when set, kLargePages is dropped.
constexpr uint32_t kSmallPhysicalPagesOnly = 0x82955D20;

// SetLastError's ERROR_NOT_ENOUGH_MEMORY.
constexpr uint32_t kErrorNotEnoughMemory = 8;

// SetLastError from a kernel status (BaseSetLastNTError).
void SetLastErrorFromStatus(Guest& g, uint32_t status) { g.Call(sub_822948B0, status); }

// Runs a page rule on the guest memory the game runs in.
template <typename Rule>
auto InGuestMemory(Rule&& rule) {
#ifdef SBX_KERNEL_IMPORTS
  if (guest::Memory* sbx = guest::SbxMemory()) {
    page_ops::SbxSpace space{*sbx};
    return rule(space);
  }
#endif
  SdkSpace space{*GuestMemory()};
  return rule(space);
}

}  // namespace

// --- Pages ---

PageRange AllocatePages(uint32_t address, uint32_t bytes, uint32_t type, uint32_t protect) {
  return InGuestMemory(
      [&](auto& space) { return page_ops::AllocatePages(space, address, bytes, type, protect); });
}

PageRange FreePages(uint32_t address, uint32_t bytes, uint32_t type) {
  return InGuestMemory(
      [&](auto& space) { return page_ops::FreePages(space, address, bytes, type); });
}

uint32_t AllocatePhysicalPages(uint32_t bytes, uint32_t protect, uint32_t lowest,
                               uint32_t highest, uint32_t alignment) {
  return InGuestMemory([&](auto& space) {
    return page_ops::AllocatePhysicalPages(space, bytes, protect, lowest, highest, alignment);
  });
}

void FreePhysicalPages(uint32_t address) {
  InGuestMemory([&](auto& space) { page_ops::FreePhysicalPages(space, address); });
}

uint32_t PhysicalRegionSize(uint32_t address) {
  return InGuestMemory([&](auto& space) { return page_ops::PhysicalRegionSize(space, address); });
}

uint32_t PageProtection(uint32_t address) {
  return InGuestMemory([&](auto& space) { return page_ops::PageProtection(space, address); });
}

uint32_t AllocateHeapPages(uint32_t bytes) {
  return InGuestMemory([&](auto& space) { return page_ops::AllocateHeapPages(space, bytes); });
}

void FreeHeapPages(uint32_t address) {
  InGuestMemory([&](auto& space) { page_ops::FreeHeapPages(space, address); });
}

// --- The game's calls ---

uint32_t AllocateVirtual(Guest& g, uint32_t address, uint32_t bytes, uint32_t type,
                         uint32_t protect) {
  const PageRange pages = AllocatePages(address, bytes, type, protect);
  if (pages.status != kStatusSuccess) {
    SetLastErrorFromStatus(g, pages.status);
    return 0;
  }
  return pages.address;
}

bool FreeVirtual(Guest& g, uint32_t address, uint32_t bytes, uint32_t type) {
  // A release frees the whole region: a size is a mistake.
  if ((type & kRelease) != 0 && bytes != 0) {
    SetLastErrorFromStatus(g, kStatusInvalidParameter);
    return false;
  }
  const PageRange pages = FreePages(address, bytes, type);
  if (pages.status != kStatusSuccess) {
    SetLastErrorFromStatus(g, pages.status);
    return false;
  }
  return true;
}

uint32_t AllocatePhysicalInRange(Guest& g, uint32_t bytes, uint32_t lowest, uint32_t highest,
                                 uint32_t alignment, uint32_t protect) {
  if (*At<u32_be>(kSmallPhysicalPagesOnly) != 0) {
    protect &= ~kLargePages;
  }
  const uint32_t block = AllocatePhysicalPages(bytes, protect, lowest, highest, alignment);
  if (block == 0) {
    g.Call(sub_822949F8, kErrorNotEnoughMemory);  // SetLastError
  }
  return block;
}

uint32_t AllocatePhysical(Guest& g, uint32_t bytes, uint32_t address, uint32_t alignment,
                          uint32_t protect) {
  if (address == 0xFFFFFFFFu) {
    return AllocatePhysicalInRange(g, bytes, 0, 0xFFFFFFFFu, alignment, protect);
  }
  // At a given physical address: exactly there, no alignment.
  return AllocatePhysicalInRange(g, bytes, address, address + bytes - 1, 0, protect);
}

void FreePhysical(uint32_t address) { FreePhysicalPages(address); }

}  // namespace game::memory

namespace {

using game::memory::On;
using guest::Guest;

}  // namespace

#define SBX_MEMORY_FALLBACK(name) \
  REX_FUNC_PROLOGUE();            \
  if (!On()) {                    \
    __imp__##name(ctx, base);     \
    return;                       \
  }

// VirtualAlloc
extern "C" REX_FUNC(sub_82292DD8) {
  SBX_MEMORY_FALLBACK(sub_82292DD8)
  Guest g(ctx, base);
  ctx.r3.u64 = game::memory::AllocateVirtual(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// VirtualFree
extern "C" REX_FUNC(sub_82292D70) {
  SBX_MEMORY_FALLBACK(sub_82292D70)
  Guest g(ctx, base);
  ctx.r3.u64 = game::memory::FreeVirtual(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32) ? 1 : 0;
}

// XPhysicalAlloc
extern "C" REX_FUNC(sub_82293F10) {
  SBX_MEMORY_FALLBACK(sub_82293F10)
  Guest g(ctx, base);
  ctx.r3.u64 =
      game::memory::AllocatePhysical(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// XPhysicalAllocEx
extern "C" REX_FUNC(sub_82293F98) {
  SBX_MEMORY_FALLBACK(sub_82293F98)
  Guest g(ctx, base);
  ctx.r3.u64 = game::memory::AllocatePhysicalInRange(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
                                                     ctx.r6.u32, ctx.r7.u32);
}

// XPhysicalSize
extern "C" REX_FUNC(sub_82294008) {
  SBX_MEMORY_FALLBACK(sub_82294008)
  ctx.r3.u64 = game::memory::PhysicalRegionSize(ctx.r3.u32);
}

// XPhysicalFree
extern "C" REX_FUNC(sub_82294010) {
  SBX_MEMORY_FALLBACK(sub_82294010)
  game::memory::FreePhysical(ctx.r3.u32);
}

// XQueryMemoryProtect
extern "C" REX_FUNC(sub_82294020) {
  SBX_MEMORY_FALLBACK(sub_82294020)
  ctx.r3.u64 = game::memory::PageProtection(ctx.r3.u32);
}
