// Native DataFile::GetEntry (--native_data_files).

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
