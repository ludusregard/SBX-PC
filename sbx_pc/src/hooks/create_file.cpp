// CreateFile (sub_82292F48), the only caller of NtCreateFile.
// Failing the boot logo movie's open to skip it shows the dirty disc error;
// --skip_cutscenes skips movies in src/movies/movie.cpp instead.

#include "base/settings.h"
#include "guest.h"
#include "hooks/native_calls.h"
#include "base/log.h"


#include <string>

SBX_SETTING_BOOL(log_file_opens, false, "Logging", "Game", "");

// r3 = path; returns the handle, or -1.
extern "C" REX_FUNC(sub_82292F48) {
  REX_FUNC_PROLOGUE();
  if (SBX_GET(log_file_opens)) {
    std::string path;
    for (uint32_t p = ctx.r3.u32; p && path.size() < 260; p++) {
      char c = char(guest::LoadU8(base, p));
      if (!c) {
        break;
      }
      path += c;
    }
    SBX_LOG_INFO("file open: {} (from {:08X})", path, uint32_t(ctx.lr));
  }
  hooks::NativeFiles_CreateFile(ctx, base);
}
