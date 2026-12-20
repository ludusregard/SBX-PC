// Native DataFile::GetEntry and the decompressor's allocator callbacks.

#include "game/data_file.h"

#include "base/settings.h"
#include "game/memory.h"

using game::DataFile;

// r3 = the container, r4 = the index, r5's low byte = whether to skip an
// empty entry; r3 = the entry or 0.
extern "C" GUEST_FUNC(sub_82292170) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  DataFile* file = guest::At<DataFile>(ctx.r3.u32);
  ctx.r3.u64 = guest::AddressOf(file->Entry(ctx.r4.u32, (ctx.r5.u32 & 0xFF) != 0));
}

// The decompressor's allocator callbacks (the table at 0x82628240): an array
// of `count` blocks of `size` from malloc, 0 for none, for an overflow or
// for 0xFFFFFFFF bytes; and the free.
extern "C" GUEST_FUNC(sub_822921E0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  const uint32_t count = ctx.r3.u32;
  const uint32_t size = ctx.r4.u32;
  const uint32_t bytes = count * size;
  if (count == 0 || size == 0 || bytes < count || bytes < size || bytes == 0xFFFFFFFF) {
    ctx.r3.u64 = 0;
    return;
  }
  ctx.r3.u64 = game::memory::Malloc(g, bytes);  // malloc
}

extern "C" GUEST_FUNC(sub_82292228) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  if (ctx.r3.u32 != 0) {
    game::memory::Free(g, ctx.r3.u32);  // free
  }
}
