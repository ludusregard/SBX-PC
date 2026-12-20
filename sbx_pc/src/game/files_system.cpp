// The file service's use of the system: the calling thread's handle and its
// queued calls are SBX's kernel's (every guest thread is SBX's), and the saves'
// folder is app.h's.

#include "game/files.h"

#include "guest/kernel/threads.h"

#include "app/app.h"

namespace game::files {

uint32_t CurrentThreadHandle() {
  if (guest::kernel::threads::Current() != nullptr) {
    return guest::kernel::threads::CurrentHandle();
  }
  return 0;  // not a guest thread
}

void QueueThreadCall(uint32_t routine, uint32_t context, uint32_t argument1, uint32_t argument2) {
  if (guest::kernel::threads::Thread* thread = guest::kernel::threads::Current()) {
    guest::kernel::threads::QueueUserCall(guest::kernel::threads::ProcessorOf(*thread), *thread,
                                          routine, context, argument1, argument2);
    return;
  }
  (void)routine;
  (void)context;
  (void)argument1;
  (void)argument2;
}

// The kernel made it absolute when it started.
std::filesystem::path SystemContentRoot() {
  return std::filesystem::absolute(app::UserDataRoot());
}

}  // namespace game::files
