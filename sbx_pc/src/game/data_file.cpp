// Native DataFile::GetEntry and the decompressor's allocator callbacks
// (--native_data_files).

#include "game/data_file.h"

#include "base/settings.h"

SBX_SETTING_BOOL(native_data_files, true, "Overrides", "Data and Saves", "Container file entries.");

using game::DataFile;

// r3 = the container, r4 = the index, r5's low byte = whether to skip an
// empty entry; r3 = the entry or 0.
extern "C" REX_FUNC(sub_82292170) {
  REX_FUNC_PROLOGUE();
  if (!SBX_GET(native_data_files)) {
    __imp__sub_82292170(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  DataFile* file = guest::At<DataFile>(ctx.r3.u32);
  ctx.r3.u64 = guest::AddressOf(file->Entry(ctx.r4.u32, (ctx.r5.u32 & 0xFF) != 0));
}

// The decompressor's allocator callbacks (the table at 0x82628240): an array
// of `count` blocks of `size` from malloc, 0 for none, for an overflow or
// for 0xFFFFFFFF bytes; and the free.
extern "C" REX_FUNC(sub_822921E0) {
  REX_FUNC_PROLOGUE();
  if (!SBX_GET(native_data_files)) {
    __imp__sub_822921E0(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  const uint32_t count = ctx.r3.u32;
  const uint32_t size = ctx.r4.u32;
  const uint32_t bytes = count * size;
  if (count == 0 || size == 0 || bytes < count || bytes < size || bytes == 0xFFFFFFFF) {
    ctx.r3.u64 = 0;
    return;
  }
  ctx.r3.u64 = g.Call(sub_8258F430, bytes);  // malloc
}

extern "C" REX_FUNC(sub_82292228) {
  REX_FUNC_PROLOGUE();
  if (!SBX_GET(native_data_files)) {
    __imp__sub_82292228(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  if (ctx.r3.u32 != 0) {
    g.Call(sub_8258F4F8, ctx.r3.u32);  // free
  }
}
