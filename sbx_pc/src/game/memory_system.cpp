// The memory layer's use of the SDK: guest memory itself (the 4 GB mapping,
// its views and page tables) is the SDK's until --sbx_memory (guest/memory.h)
// and the cut (docs/native-code.md, "The SDK under the game").

#include "game/memory.h"

#ifdef SBX_KERNEL_IMPORTS
#include "guest/memory.h"
#endif

#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

namespace game::memory {

rex::memory::Memory* GuestMemory() { return rex::system::kernel_memory(); }

uint32_t AllocateSystemBlock(uint32_t bytes) {
#ifdef SBX_KERNEL_IMPORTS
  if (guest::Memory* sbx = guest::SbxMemory()) {
    return sbx->SystemHeapAlloc(bytes);
  }
#endif
  return GuestMemory()->SystemHeapAlloc(bytes);
}

void FreeSystemBlock(uint32_t address) {
#ifdef SBX_KERNEL_IMPORTS
  if (guest::Memory* sbx = guest::SbxMemory()) {
    sbx->SystemHeapFree(address);
    return;
  }
#endif
  GuestMemory()->SystemHeapFree(address);
}

}  // namespace game::memory
