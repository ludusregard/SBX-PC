// Voice chat (Xbox-only), skipped at its worker thread (sub_825613F8), whose
// Voice::Poll (sub_82560D50) does nothing useful in play. The engine is still
// made by Voice::Init: the game uses it without null checks.

#include "guest.h"
#include "hooks/guest_call.h"

extern "C" REX_FUNC(sub_825613F8) {
  REX_FUNC_PROLOGUE();

  const uint32_t engine = ctx.r3.u32;

  // Signal the "started" event without running the voice worker.
  guest_call::InFrame(ctx, base, 112, 0x82561470, [&](uint32_t) {
    ctx.r3.u64 = guest::LoadU32(base, engine + 1304);
    sub_8259F898(ctx, base);  // SetEvent
  });

  ctx.r3.u64 = 0;
}
