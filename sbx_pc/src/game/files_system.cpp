// The file service's use of the system: the calling thread's handle and its
// queued calls are SBX's kernel's on SBX's threads (--sbx_kernel_threads) and
// the SDK's on its own (docs/native-code.md, "The SDK under the game"), and the
// saves stay in the folder its content manager used. With SBX's own main()
// (SBX_OWN_MAIN) every guest thread is SBX's and the folder is app.h's.

#include "game/files.h"

#ifdef SBX_KERNEL_IMPORTS
#include "guest/kernel/threads.h"
#endif

#ifdef SBX_OWN_MAIN
#include "app/app.h"
#else
#include <rex/runtime.h>
#include <rex/system/xthread.h>
#endif

namespace game::files {

uint32_t CurrentThreadHandle() {
#ifdef SBX_KERNEL_IMPORTS
  if (guest::kernel::threads::Current() != nullptr) {
    return guest::kernel::threads::CurrentHandle();
  }
#endif
#ifdef SBX_OWN_MAIN
  return 0;  // not a guest thread
#else
  return rex::system::XThread::GetCurrentThreadHandle();
#endif
}

void QueueThreadCall(uint32_t routine, uint32_t context, uint32_t argument1, uint32_t argument2) {
#ifdef SBX_KERNEL_IMPORTS
  if (guest::kernel::threads::Thread* thread = guest::kernel::threads::Current()) {
    guest::kernel::threads::QueueUserCall(guest::kernel::threads::ContextOf(*thread), *thread,
                                          routine, context, argument1, argument2);
    return;
  }
#endif
#ifndef SBX_OWN_MAIN
  if (auto* thread = rex::system::XThread::GetCurrentThread()) {
    thread->EnqueueApc(routine, context, argument1, argument2);
  }
#else
  (void)routine;
  (void)context;
  (void)argument1;
  (void)argument2;
#endif
}

// The kernel made it absolute when it started.
std::filesystem::path SystemContentRoot() {
#ifdef SBX_OWN_MAIN
  return std::filesystem::absolute(app::UserDataRoot());
#else
  const rex::Runtime* runtime = rex::Runtime::instance();
  if (runtime == nullptr || runtime->user_data_root().empty()) {
    return {};
  }
  return std::filesystem::absolute(runtime->user_data_root());
#endif
}

}  // namespace game::files
