// The handle table's link to ReXGlue (handle_link.h): with thread_link.cpp,
// the only files of SBX's kernel that name ReXGlue's runtime. In the build
// with SBX's own main() (SBX_OWN_MAIN) ReXGlue's runtime isn't made: it holds
// no handles and the object types are SBX's.

#include "guest/kernel/handle_link.h"

#include "base/log.h"
#include "guest/kernel/handles.h"
#include "guest/kernel/title.h"
#include "guest/memory.h"

#ifndef SBX_OWN_MAIN
#include <rex/system/kernel_state.h>
#include <rex/system/xenumerator.h>
#include <rex/system/xobject.h>
#endif

#include <cstddef>
#include <mutex>
#include <set>
#include <string>

namespace guest::kernel::handle_link {

#ifdef SBX_OWN_MAIN

bool SdkHolds(uint32_t) { return false; }
bool SdkHoldsEnumerator(uint32_t) { return false; }
uint32_t EventObjectType() { return title::EventObjectType(); }
uint32_t TimerObjectType() { return title::TimerObjectType(); }

#else  // !SBX_OWN_MAIN

namespace {

rex::system::KernelState* Kernel() { return rex::system::kernel_state(); }

// ReXGlue's table translates the pseudo handles with its own current thread,
// which SBX's threads haven't: they're never looked up there.
bool Pseudo(uint32_t handle) {
  return handle == handles::kCurrentThreadHandle || handle == handles::kCurrentProcessHandle;
}

}  // namespace

bool SdkHolds(uint32_t handle) {
  if (Pseudo(handle) || handle == 0) {
    return false;
  }
  return Kernel()->object_table()->LookupObject<rex::system::XObject>(handle) != nullptr;
}

bool SdkHoldsEnumerator(uint32_t handle) {
  if (Pseudo(handle) || handle == 0) {
    return false;
  }
  return Kernel()->object_table()->LookupObject<rex::system::XEnumerator>(handle) != nullptr;
}

uint32_t EventObjectType() {
  if (SbxMemory() != nullptr) {
    return title::EventObjectType();
  }
  return Kernel()->GetKernelGuestGlobals() +
         uint32_t(offsetof(rex::system::KernelGuestGlobals, ExEventObjectType));
}

uint32_t TimerObjectType() {
  if (SbxMemory() != nullptr) {
    return title::TimerObjectType();
  }
  return Kernel()->GetKernelGuestGlobals() +
         uint32_t(offsetof(rex::system::KernelGuestGlobals, ExTimerObjectType));
}

#endif  // SBX_OWN_MAIN

void NoteSdkAnswer(const char* import, uint32_t caller) {
  static std::mutex lock;
  static std::set<std::string> noted;
  std::lock_guard hold(lock);
  if (noted.insert(import).second) {
    SBX_LOG_WARN("kernel: ReXGlue's {} answered on an SBX thread (an object of ReXGlue's, from "
                 "0x{:08X})",
                 import, caller);
  }
}

}  // namespace guest::kernel::handle_link
