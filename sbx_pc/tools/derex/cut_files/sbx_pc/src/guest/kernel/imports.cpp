// What every kernel import answer shares (imports.h).

#include "guest/kernel/imports.h"

#include "base/log.h"

#include <cstdlib>

namespace guest::kernel {

void Unanswered(const char* import, const PPCContext& ctx) {
  SBX_LOG_ERROR("kernel: {} from 0x{:08X} on an object or a thread SBX doesn't hold; the game "
                "can't go on",
                import, uint32_t(ctx.lr));
  std::abort();
}

}  // namespace guest::kernel
