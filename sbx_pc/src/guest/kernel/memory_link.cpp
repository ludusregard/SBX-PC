// The kernel's link to guest memory (memory_link.h): SBX's memory, made before
// the game starts (title.cpp).

#include "guest/kernel/memory_link.h"

#include "guest/memory.h"

namespace guest::kernel::memory_link {

uint32_t AllocateKernelBlock(uint32_t size) { return SbxMemory()->SystemHeapAlloc(size); }

void FreeKernelBlock(uint32_t address) { SbxMemory()->SystemHeapFree(address); }

PhysicalPages PhysicalPageUse() {
  const Memory::PhysicalPages use = SbxMemory()->PhysicalPageUse();
  return {use.used, use.reserved_bytes};
}

}  // namespace guest::kernel::memory_link
