// The kernel's link to guest memory (memory_link.cpp): its own blocks and the
// physical page counts, from SBX's memory (guest/memory.h), and the image's
// thread local slots as title.cpp reads them from the image map.

#pragma once

#include <cstdint>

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

// The thread local slots the image asks for (its header's TLS field).
struct ImageTls {
  uint32_t slot_count = 0;
  uint32_t raw_data_address = 0;
  uint32_t data_size = 0;
  uint32_t raw_data_size = 0;
};

}  // namespace guest::kernel::memory_link
