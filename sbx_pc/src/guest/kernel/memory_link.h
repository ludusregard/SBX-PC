// The kernel's link to guest memory (memory_link.cpp): SBX's with
// --sbx_memory (guest/memory.h), else ReXGlue's; and, during the transition,
// what SBX's memory takes from ReXGlue's loaded image.

#pragma once

#include <cstdint>

#include <rex/ppc/func.h>

namespace guest::kernel::memory_link {

// A block of the kernel's own (objects, the strings RtlUnicodeStringToAnsiString
// makes), committed and zeroed, and its release.
uint32_t AllocateKernelBlock(uint32_t size);
void FreeKernelBlock(uint32_t address);

// The physical pages in use, over the 4 KB, 64 KB and 16 MB page views.
struct PhysicalPages {
  uint32_t used = 0;
  uint32_t reserved_bytes = 0;
};
PhysicalPages PhysicalPageUse();

// --- ReXGlue's side, for SBX's memory's set-up (title.cpp) until the cut ---

// The thread local slots the image asks for (its header's TLS field), as
// ReXGlue's loader read them from default.xex. False when it has none.
struct ImageTls {
  uint32_t slot_count = 0;
  uint32_t raw_data_address = 0;
  uint32_t data_size = 0;
  uint32_t raw_data_size = 0;
};
bool SdkImageTls(ImageTls* tls);

// What ReXGlue's function table has for a code address (the import thunks'
// answers among them), or null.
PPCFunc* SdkDispatch(uint32_t address);

}  // namespace guest::kernel::memory_link
