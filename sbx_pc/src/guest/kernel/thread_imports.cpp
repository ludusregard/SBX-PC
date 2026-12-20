// The thread imports (threads.h) and the handle calls on every object in
// SBX's table (handles.h).
//
// SBX's table holds every object the game makes (threads, events, timers); a
// handle it doesn't hold gets the kernel's answer for a dead handle. A call on
// an object SBX doesn't hold (by object, or the current thread's pseudo handle
// on a thread SBX didn't make) stops the game (Unanswered).

#include "base/log.h"
#include "app/app.h"
#include "game/threads.h"
#include "guest/kernel/handles.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/objects.h"
#include "guest/kernel/sync.h"
#include "guest/kernel/threads.h"
#include "guest/kernel/title.h"

#include <cstdint>

namespace guest::kernel {

namespace {

using game::KernelThread;
using game::ProcessorBlock;

// NtDuplicateObject's DUPLICATE_CLOSE_SOURCE.
constexpr uint32_t kCloseSource = 1;
// What NtDuplicateObject writes when it makes no handle.
constexpr uint32_t kNoHandle = 0xFFFFFFFF;
// The import slot the loader points at the kernel's thread object type.
constexpr uint32_t kThreadObjectTypeSlot = 0x820007EC;
// NtWaitForSingleObjectEx's timeout: 100 ns steps, negative relative.
using i64_be = guest::be<int64_t>;

// One of SBX's threads by handle: its own range, or the pseudo handle on one
// of SBX's threads.
threads::ThreadRef SbxThreadByHandle(uint32_t handle) {
  if (handle == handles::kCurrentThreadHandle) {
    return threads::Current() != nullptr ? threads::FromHandle(handle) : nullptr;
  }
  return handles::IsSbxHandle(handle) ? threads::FromHandle(handle) : nullptr;
}

// Whether the handle is SBX's to answer: every handle (one SBX's table
// doesn't hold gets the answer for a dead handle) but the current thread's
// pseudo handle on a thread SBX didn't make.
bool SbxHandle(uint32_t handle) {
  if (handles::IsSbxHandle(handle)) {
    return true;
  }
  return handle != handles::kCurrentThreadHandle || threads::Current() != nullptr;
}

// An object of SBX's table by handle (the pseudo handle translated).
handles::ObjectRef SbxObjectByHandle(uint32_t handle) {
  return handles::Find(threads::Translate(handle));
}

// The kernel's object type record for an object of SBX's (what
// ObReferenceObjectByHandle compares a caller's type with).
uint32_t ObjectTypeOf(const handles::Object& object) {
  switch (object.kind) {
    case handles::Kind::kThread: return *At<u32_be>(kThreadObjectTypeSlot);
    case handles::Kind::kEvent: return title::EventObjectType();
    case handles::Kind::kTimer: return title::TimerObjectType();
  }
  return 0;
}

void WriteWord(uint32_t address, uint32_t value) {
  if (address != 0) {
    *At<u32_be>(address) = value;
  }
}

}  // namespace

uint32_t CreateThread(uint8_t* base, uint32_t handle_out, uint32_t stack_size,
                      uint32_t thread_id_out, uint32_t startup, uint32_t start, uint32_t context,
                      uint32_t flags) {
  threads::CreateParameters parameters;
  parameters.base = base;
  parameters.stack_size = stack_size;
  parameters.startup = startup;
  parameters.start = start;
  parameters.context = context;
  parameters.flags = flags;
  const threads::Created created = threads::Create(parameters);
  if (created.status == kStatusSuccess) {
    WriteWord(handle_out, (parameters.flags & threads::kCreateReturnsObject) != 0 ? created.object
                                                                                : created.handle);
    WriteWord(thread_id_out, created.thread_id);
  }
  return created.status;
}

void ExitThread(uint32_t exit_code, uint32_t caller) {
  if (threads::Current() == nullptr) {
    Unanswered("ExTerminateThread", caller);
  }
  threads::ExitCurrent(exit_code);
}

uint32_t ResumeThreadByHandle(uint32_t handle, uint32_t count_out, uint32_t caller) {
  threads::ThreadRef thread = SbxThreadByHandle(handle);
  if (!thread) {
    Unanswered("NtResumeThread", caller);
  }
  uint32_t previous = 0;
  const uint32_t status = threads::Resume(*thread, &previous);
  WriteWord(count_out, previous);
  return status;
}

uint32_t ResumeThreadObject(uint32_t object, uint32_t caller) {
  threads::ThreadRef thread = threads::FromObject(object);
  if (!thread) {
    Unanswered("KeResumeThread", caller);
  }
  uint32_t previous = 0;
  return threads::Resume(*thread, &previous);
}

uint32_t SuspendThreadByHandle(uint32_t handle, uint32_t count_out, uint32_t caller) {
  threads::ThreadRef thread = SbxThreadByHandle(handle);
  if (!thread) {
    Unanswered("NtSuspendThread", caller);
  }
  if (At<KernelThread>(threads::ObjectOf(*thread))->terminated != 0) {
    return kStatusThreadIsTerminating;
  }
  uint32_t previous = 0;
  const uint32_t status = threads::Suspend(*thread, &previous);
  WriteWord(count_out, previous);
  return status;
}

uint32_t SetThreadBasePriority(uint32_t object, int32_t increment, uint32_t caller) {
  // The tiling workers' set-up passes ExCreateThread's handle here.
  threads::ThreadRef thread = threads::FromObject(object);
  if (!thread) {
    thread = threads::FromHandle(object);
  }
  if (!thread) {
    Unanswered("KeSetBasePriorityThread", caller);
  }
  return uint32_t(threads::SetBasePriority(*thread, increment));
}

uint32_t SetThreadAffinity(uint32_t object, uint32_t affinity, uint32_t previous_out,
                           uint32_t caller) {
  threads::ThreadRef thread = threads::FromObject(object);
  if (!thread) {
    thread = threads::FromHandle(object);
  }
  if (!thread) {
    Unanswered("KeSetAffinityThread", caller);
  }
  if (affinity == 0) {
    return kStatusInvalidParameter;
  }
  WriteWord(previous_out, threads::SetAffinity(*thread, affinity));
  return kStatusSuccess;
}

uint32_t CurrentProcessType(const ProcessorBlock* processor) {
  if (processor->dpc_active != 0) {
    return processor->process_type_in_dpc;
  }
  return processor->current_thread->process_type;
}

void EnterCriticalRegion(ProcessorBlock* processor) {
  int32_t& count = processor->current_thread->apc_disable_count;
  count = int32_t(uint32_t(count) - 1);
}

void LeaveCriticalRegion(ProcessorBlock* processor) {
  int32_t& count = processor->current_thread->apc_disable_count;
  count = int32_t(uint32_t(count) + 1);
}

void RegisterTitleTerminateNotification(uint32_t registration, bool add) {
  threads::RegisterTerminateNotification(*At<u32_be>(registration),
                                         *At<u32_be>(registration + 4), add);
}

uint32_t NoOperation() { return 0; }

uint32_t CloseHandle(uint32_t handle, uint32_t caller) {
  if (!SbxHandle(handle)) {
    Unanswered("NtClose", caller);
  }
  return handles::Release(threads::Translate(handle));
}

uint32_t ReferenceObjectByHandle(uint32_t handle, uint32_t type, uint32_t object_out,
                                 uint32_t caller) {
  if (!SbxHandle(handle)) {
    Unanswered("ObReferenceObjectByHandle", caller);
  }
  handles::ObjectRef object = SbxObjectByHandle(handle);
  if (!object) {
    return kStatusInvalidHandle;
  }
  if (type != 0 && type != ObjectTypeOf(*object)) {
    return kStatusObjectTypeMismatch;
  }
  handles::Retain(*object);
  WriteWord(object_out, object->object);
  return kStatusSuccess;
}

uint32_t DereferenceObject(uint32_t object_address, uint32_t caller) {
  handles::ObjectRef object = handles::FromGuestObject(object_address);
  if (!object) {
    Unanswered("ObDereferenceObject", caller);
  }
  handles::Unretain(*object);
  return 0;
}

uint32_t DuplicateHandle(uint32_t handle, uint32_t new_handle_out, uint32_t options,
                         uint32_t caller) {
  if (!SbxHandle(handle)) {
    Unanswered("NtDuplicateObject", caller);
  }
  const uint32_t source = threads::Translate(handle);
  uint32_t new_handle = kNoHandle;
  const uint32_t status = handles::Duplicate(source, &new_handle);
  WriteWord(new_handle_out, new_handle);
  if (options == kCloseSource) {
    handles::Remove(source);
  }
  return status;
}

uint32_t WaitForHandle(uint32_t handle, uint32_t alertable, uint32_t timeout_address,
                       uint32_t caller) {
  if (!SbxHandle(handle)) {
    Unanswered("NtWaitForSingleObjectEx", caller);
  }
  handles::ObjectRef target = SbxObjectByHandle(handle);
  if (!target) {
    return kStatusInvalidHandle;
  }
  // The object stays while it's waited on, even if its last handle goes.
  const handles::Use use(target);
  const uint32_t object = target->object;
  if (object == 0) {  // its last handle went just now
    return kStatusInvalidHandle;
  }
  const bool alertable_wait = AlertableWait("NtWaitForSingleObjectEx", alertable);
  const int64_t timeout = timeout_address != 0 ? int64_t(*At<i64_be>(timeout_address)) : 0;
  return WaitForObjects(&object, 1, true, timeout_address != 0 ? &timeout : nullptr,
                        alertable_wait);
}

void TerminateTitle(uint32_t caller) {
  SBX_LOG_INFO("kernel: the title ends (XamLoaderTerminateTitle from 0x{:08X})", caller);
  app::Quit();
  if (threads::Current() != nullptr) {
    threads::ExitCurrent(0);
  }
}

}  // namespace guest::kernel
