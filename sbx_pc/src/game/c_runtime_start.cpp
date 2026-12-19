// The C runtime's start-up and lock helpers (--native_c_runtime): the C++
// library's locks (std::_Lockit) and the critical-section thunks the runtime
// calls them through.

#include "game/c_runtime.h"

#include "base/settings.h"
#include "game/threads.h"

SBX_SETTING_DECLARE(bool, native_c_runtime);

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
  REX_FUNC_PROLOGUE();               \
  if (!SBX_GET(native_c_runtime)) {  \
    __imp__##name(ctx, base);        \
    return;                          \
  }                                  \
  guest::Guest g(ctx, base);

namespace crt = game::crt;

// std::_Lockit::_Lockit(kind): r3 the lock record, returned.
extern "C" REX_FUNC(sub_8258C440) {
  SBX_CRT_START_FALLBACK(sub_8258C440)
  ctx.r3.u64 = crt::LockLibrary(g, ctx.r3.u32, ctx.r4.u32);
}

// std::_Lockit::~_Lockit
extern "C" REX_FUNC(sub_8258C488) {
  SBX_CRT_START_FALLBACK(sub_8258C488)
  crt::UnlockLibrary(g, ctx.r3.u32);
}

// InitializeCriticalSection's thunk (Xbox kernel: RtlInitializeCriticalSection).
extern "C" REX_FUNC(sub_8258C4A0) {
  SBX_CRT_START_FALLBACK(sub_8258C4A0)
  g.Call(__imp__RtlInitializeCriticalSection, ctx.r3.u32);
}

// LeaveCriticalSection's thunk (Xbox kernel: RtlLeaveCriticalSection).
extern "C" REX_FUNC(sub_8258C4A8) {
  SBX_CRT_START_FALLBACK(sub_8258C4A8)
  game::kernel::LeaveCriticalSection(g, ctx.r3.u32);
}
