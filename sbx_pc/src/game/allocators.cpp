// The game's own allocators over SBX's memory: the memory
// blocks the model files load into, and the word vector's storage.

#include "game/critical_section.h"
#include "game/memory.h"
#include "game/threads.h"

#include "game/app.h"
#include "game/race_camera.h"
#include "game/sound_cues.h"

namespace game::memory {

namespace {

using guest::At;
using guest::Guest;
using guest::u32_be;

// The block's pages: the size and a header page, in whole pages.
uint32_t BlockPages(uint32_t bytes) {
  return (bytes + kMemoryBlockHeaderBytes * 2 - 1) & ~(kMemoryBlockHeaderBytes - 1);
}

uint32_t StartBlock(uint32_t header_address, uint32_t kind) {
  MemoryBlockHeader* header = At<MemoryBlockHeader>(header_address);
  header->kind = kind;
  header->magic = MemoryBlockHeader::kMagic;
  header->countdown = 1;
  header->attributes = 0;
  return header_address + kMemoryBlockHeaderBytes;
}

}  // namespace

uint32_t AllocateBlock(Guest& g, uint32_t bytes) {
  MemoryBlocksLock lock(g);
  const uint32_t header =
      AllocateVirtual(g, 0, BlockPages(bytes), kCommit | kNoZero, kPageReadWrite);
  return header != 0 ? StartBlock(header, MemoryBlockHeader::kVirtual) : 0;
}

uint32_t AllocatePhysicalBlock(Guest& g, uint32_t bytes, uint32_t lowest, uint32_t highest,
                               uint32_t alignment, uint32_t protect) {
  MemoryBlocksLock lock(g);
  const uint32_t header =
      AllocatePhysicalInRange(g, BlockPages(bytes), lowest, highest, alignment, protect);
  return header != 0 ? StartBlock(header, MemoryBlockHeader::kPhysical) : 0;
}

}  // namespace game::memory

namespace {

using game::memory::On;
using guest::At;
using guest::Guest;

constexpr uint32_t kLargestWordCount = 0x3FFFFFFF;

}  // namespace

// The word vector's storage for `count` words; false for none (count 0).
bool game::memory::AllocateWords(Guest& g, game::WordVector* vector, uint32_t count) {
  vector->first = nullptr;
  vector->last = nullptr;
  vector->end = nullptr;
  if (count == 0) {
    return false;
  }
  if (count > kLargestWordCount) {
    game::ThrowLengthError(g);  // throws length_error
    return true;
  }
  const uint32_t first = game::app::AllocateMessageWords(g, count);  // the words' allocation (no hint)
  vector->first.address = first;
  vector->last.address = first;
  vector->end.address = first + count * 4;
  return true;
}

#define SBX_ALLOCATORS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();              \
  Guest g(ctx, base);

// Memory::Alloc
extern "C" GUEST_FUNC(sub_82573B80) {
  SBX_ALLOCATORS_FALLBACK(sub_82573B80)
  ctx.r3.u64 = game::memory::AllocateBlock(g, ctx.r3.u32);
}

// Memory::AllocPhysicalEx: r3 the size, r4 and r5 the physical range, r6 the
// alignment, r7 the protection
extern "C" GUEST_FUNC(sub_82573C28) {
  SBX_ALLOCATORS_FALLBACK(sub_82573C28)
  ctx.r3.u64 = game::memory::AllocatePhysicalBlock(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
                                                   ctx.r6.u32, ctx.r7.u32);
}

// WordVector::Allocate: r3 the vector, r4 the count
extern "C" GUEST_FUNC(sub_82119590) {
  SBX_ALLOCATORS_FALLBACK(sub_82119590)
  ctx.r3.u64 = game::memory::AllocateWords(g, At<game::WordVector>(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}
