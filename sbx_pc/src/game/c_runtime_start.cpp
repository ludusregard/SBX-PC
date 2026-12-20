// The C runtime's start-up and lock helpers: the C++
// library's locks (std::_Lockit) and the critical-section thunks the runtime
// calls them through.

#include "game/c_runtime.h"

#include "base/settings.h"
#include "game/threads.h"
#include "guest/kernel/sync.h"


namespace game::crt {

using guest::At;
using guest::u32_be;

namespace {

// The C++ library's four locks (_Locktable): 28-byte critical sections.
constexpr uint32_t kLibraryLocks = 0x82973470;
constexpr uint32_t kLibraryLockSize = 28;

uint32_t LibraryLock(uint32_t kind) { return kLibraryLocks + kind * kLibraryLockSize; }

}  // namespace

uint32_t LockLibrary(Guest& g, uint32_t lock, uint32_t kind) {
  kind &= 3;
  *At<u32_be>(lock) = kind;
  kernel::EnterCriticalSection(g, LibraryLock(kind));
  return lock;
}

void UnlockLibrary(Guest& g, uint32_t lock) {
  kernel::LeaveCriticalSection(g, LibraryLock(*At<u32_be>(lock)));
}

}  // namespace game::crt

// The overrides

#define SBX_CRT_START_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();             \
  guest::Guest g(ctx, base);

namespace crt = game::crt;

// std::_Lockit::_Lockit(kind): r3 the lock record, returned.
extern "C" GUEST_FUNC(sub_8258C440) {
  SBX_CRT_START_FALLBACK(sub_8258C440)
  ctx.r3.u64 = crt::LockLibrary(g, ctx.r3.u32, ctx.r4.u32);
}

// std::_Lockit::~_Lockit
extern "C" GUEST_FUNC(sub_8258C488) {
  SBX_CRT_START_FALLBACK(sub_8258C488)
  crt::UnlockLibrary(g, ctx.r3.u32);
}

// InitializeCriticalSection's thunk (Xbox kernel: RtlInitializeCriticalSection).
void game::crt::InitializeCriticalSection(Guest&, uint32_t section) {
  guest::kernel::InitializeCriticalSection(section);
}

extern "C" GUEST_FUNC(sub_8258C4A0) {
  SBX_CRT_START_FALLBACK(sub_8258C4A0)
  game::crt::InitializeCriticalSection(g, ctx.r3.u32);
}

// LeaveCriticalSection's thunk (Xbox kernel: RtlLeaveCriticalSection).
extern "C" GUEST_FUNC(sub_8258C4A8) {
  SBX_CRT_START_FALLBACK(sub_8258C4A8)
  game::kernel::LeaveCriticalSection(g, ctx.r3.u32);
}
