// The kernel's link to guest memory (memory_link.h): SBX's with --sbx_memory,
// ReXGlue's otherwise; and what SBX's memory still takes from ReXGlue's loaded
// image during the transition. With thread_link.cpp and handle_link.cpp, the
// only files of SBX's kernel that name ReXGlue's runtime. In the build with
// SBX's own main() (SBX_OWN_MAIN) only SBX's memory exists and nothing is
// taken from ReXGlue's.

#include "guest/kernel/memory_link.h"

#include "guest/memory.h"

#ifdef SBX_OWN_MAIN

namespace guest::kernel::memory_link {

uint32_t AllocateKernelBlock(uint32_t size) { return SbxMemory()->SystemHeapAlloc(size); }

void FreeKernelBlock(uint32_t address) { SbxMemory()->SystemHeapFree(address); }

PhysicalPages PhysicalPageUse() {
  const Memory::PhysicalPages use = SbxMemory()->PhysicalPageUse();
  return {use.used, use.reserved_bytes};
}

bool SdkImageTls(ImageTls*) { return false; }

PPCFunc* SdkDispatch(uint32_t) { return nullptr; }

}  // namespace guest::kernel::memory_link

#else  // !SBX_OWN_MAIN

#include "game/memory.h"

#include <rex/image_info.h>
#include <rex/memory.h>
#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/user_module.h>
#include <rex/system/util/xex2_info.h>
#include <rex/system/xex_module.h>
#include <rex/system/xmemory.h>

#include <iterator>

extern const rex::PPCImageInfo PPCImageConfig;

namespace guest::kernel::memory_link {

uint32_t AllocateKernelBlock(uint32_t size) {
  if (guest::Memory* sbx = guest::SbxMemory()) {
    return sbx->SystemHeapAlloc(size);
  }
  return game::memory::GuestMemory()->SystemHeapAlloc(size);
}

void FreeKernelBlock(uint32_t address) {
  if (guest::Memory* sbx = guest::SbxMemory()) {
    sbx->SystemHeapFree(address);
    return;
  }
  game::memory::GuestMemory()->SystemHeapFree(address);
}

PhysicalPages PhysicalPageUse() {
  if (guest::Memory* sbx = guest::SbxMemory()) {
    const guest::Memory::PhysicalPages use = sbx->PhysicalPageUse();
    return {use.used, use.reserved_bytes};
  }
  rex::memory::Memory* memory = game::memory::GuestMemory();
  const rex::memory::BaseHeap* heaps[] = {memory->LookupHeapByType(true, 0x1000),
                                          memory->LookupHeapByType(true, 0x10000),
                                          memory->LookupHeapByType(true, 0x1000000)};
  uint32_t unreserved = 0;
  uint32_t reserved = 0;
  PhysicalPages use;
  memory->GetHeapsPageStatsSummary(heaps, std::size(heaps), unreserved, reserved, use.used,
                                   use.reserved_bytes);
  return use;
}

bool SdkImageTls(ImageTls* tls) {
  auto module = rex::system::kernel_state()->GetExecutableModule();
  if (!module || module->xex_module() == nullptr) {
    return false;
  }
  rex::xex2_opt_tls_info* info = nullptr;
  if (!module->xex_module()->GetOptHeader(rex::XEX_HEADER_TLS_INFO, &info) || info == nullptr) {
    return false;
  }
  tls->slot_count = info->slot_count;
  tls->raw_data_address = info->raw_data_address;
  tls->data_size = info->data_size;
  tls->raw_data_size = info->raw_data_size;
  return true;
}

PPCFunc* SdkDispatch(uint32_t address) {
  const rex::PPCImageInfo& image = PPCImageConfig;
  if (address - uint32_t(image.code_base) >= uint32_t(image.code_size) + 0x10000u) {
    return nullptr;
  }
  const uint8_t* membase = game::memory::GuestMemory()->virtual_membase();
  const uint64_t slot =
      image.image_base + image.image_size + uint64_t(address - image.code_base) * 2;
  return *reinterpret_cast<PPCFunc* const*>(membase + slot);
}

}  // namespace guest::kernel::memory_link

#endif  // SBX_OWN_MAIN
