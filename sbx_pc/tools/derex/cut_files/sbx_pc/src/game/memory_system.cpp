// The memory layer's blocks of the system heap: SBX's memory (guest/memory.h).

#include "game/memory.h"

#include "guest/memory.h"

namespace game::memory {

uint32_t AllocateSystemBlock(uint32_t bytes) { return guest::SbxMemory()->SystemHeapAlloc(bytes); }

void FreeSystemBlock(uint32_t address) { guest::SbxMemory()->SystemHeapFree(address); }

}  // namespace game::memory
