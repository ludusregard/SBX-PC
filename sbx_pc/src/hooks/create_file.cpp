// CreateFile (sub_82292F48), the only caller of NtCreateFile.
// Failing the boot logo movie's open to skip it shows the dirty disc error;
// --skip_cutscenes skips movies in src/movies/movie.cpp instead.

#include "hooks/create_file.h"

#include "base/settings.h"
#include "game/files.h"
#include "guest.h"
#include "base/log.h"


#include <string>

SBX_SETTING_BOOL(log_file_opens, false, "Logging", "Game", "");

// Returns the handle, or -1. The log names the caller by lr.
uint32_t hooks::CreateGuestFile(guest::Guest& g, uint32_t path_address, uint32_t access, uint32_t share,
                                uint32_t security, uint32_t disposition, uint32_t flags,
                                uint32_t template_file) {
  PPCContext& ctx = g.ctx;
  uint8_t* base = g.base;
  if (SBX_GET(log_file_opens)) {
    std::string path;
    for (uint32_t p = path_address; p && path.size() < 260; p++) {
      char c = char(guest::LoadU8(base, p));
      if (!c) {
        break;
      }
      path += c;
    }
    SBX_LOG_INFO("file open: {} (from {:08X})", path, uint32_t(ctx.lr));
  }
  return game::files::CreateGameFile(g, path_address, access, disposition, flags);
}

extern "C" GUEST_FUNC(sub_82292F48) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = hooks::CreateGuestFile(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                      ctx.r7.u32, ctx.r8.u32, ctx.r9.u32);
}
