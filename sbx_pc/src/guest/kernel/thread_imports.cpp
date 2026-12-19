// The thread imports (--sbx_kernel_threads, threads.h) and the handle calls
// on every object in SBX's table (handles.h): arguments from the guest
// registers, answers in r3.
//
// Every call on one of SBX's objects (by handle, by object, or the current
// thread's pseudo handle on an SBX thread) is SBX's. With --sbx_kernel_handles
// SBX's table also holds the game's events and timers, and a handle no table
// holds gets ReXGlue's answer for a dead handle from SBX; the objects
// ReXGlue still holds (its own threads, and with the handles group off the
// events, timers and its XAM and file handles) go to ReXGlue as before.

#include "base/log.h"
#ifdef SBX_OWN_MAIN
#include "app/app.h"
#endif
#include "game/threads.h"
#include "guest/kernel/handle_link.h"
#include "guest/kernel/handles.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/objects.h"
#include "guest/kernel/sync.h"
#include "guest/kernel/threads.h"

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

// Whether the handle is SBX's to answer: in SBX's range (even when it's no
// longer live), the pseudo handle on one of SBX's threads, or with the
// handles group on any handle ReXGlue's table doesn't hold (its answer for a
// dead handle).
bool SbxHandle(uint32_t handle) {
  if (handles::IsSbxHandle(handle) ||
      (handle == handles::kCurrentThreadHandle && threads::Current() != nullptr)) {
    return true;
  }
  if (!Answers(Group::kHandles) || handle == handles::kCurrentThreadHandle) {
    return false;
  }
  return handle == handles::kCurrentProcessHandle || !handle_link::SdkHolds(handle);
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
    case handles::Kind::kEvent: return handle_link::EventObjectType();
    case handles::Kind::kTimer: return handle_link::TimerObjectType();
  }
  return 0;
}

// A ReXGlue answer on an object ReXGlue still holds, called from one of SBX's
// threads with the handles group on: said once per import.
void NoteSdkObject(const char* import, const PPCContext& ctx) {
  if (Answers(Group::kHandles) && threads::Current() != nullptr) {
    handle_link::NoteSdkAnswer(import, uint32_t(ctx.lr));
  }
}

void WriteWord(uint32_t address, uint32_t value) {
  if (address != 0) {
    *At<u32_be>(address) = value;
  }
}

// ExCreateThread (handle*, stack size, thread id*, start-up, start, context,
// flags).
void AnswerCreateThread(PPCContext& ctx, uint8_t* base) {
  threads::CreateParameters parameters;
  parameters.base = base;
  parameters.stack_size = ctx.r4.u32;
  parameters.startup = ctx.r6.u32;
  parameters.start = ctx.r7.u32;
  parameters.context = ctx.r8.u32;
  parameters.flags = ctx.r9.u32;
  const uint32_t handle_out = ctx.r3.u32;
  const uint32_t thread_id_out = ctx.r5.u32;
  const threads::Created created = threads::Create(parameters);
  if (created.status == kStatusSuccess) {
    WriteWord(handle_out, (parameters.flags & threads::kCreateReturnsObject) != 0 ? created.object
                                                                                : created.handle);
    WriteWord(thread_id_out, created.thread_id);
  }
  ctx.r3.u64 = created.status;
}

// ExTerminateThread (exit code): doesn't return.
void AnswerTerminateThread(PPCContext& ctx, uint8_t* base) {
  if (threads::Current() == nullptr) {
    static constinit SdkImport sdk{"ExTerminateThread"};
    sdk.Get()(ctx, base);
    return;
  }
  threads::ExitCurrent(ctx.r3.u32);
}

// NtResumeThread (handle, count*): the count before at count*.
void AnswerNtResumeThread(PPCContext& ctx, uint8_t* base) {
  threads::ThreadRef thread = SbxThreadByHandle(ctx.r3.u32);
  if (!thread) {
    static constinit SdkImport sdk{"NtResumeThread"};
    sdk.Get()(ctx, base);
    return;
  }
  uint32_t previous = 0;
  const uint32_t status = threads::Resume(*thread, &previous);
  WriteWord(ctx.r4.u32, previous);
  ctx.r3.u64 = status;
}

// KeResumeThread (thread object).
void AnswerKeResumeThread(PPCContext& ctx, uint8_t* base) {
  threads::ThreadRef thread = threads::FromObject(ctx.r3.u32);
  if (!thread) {
    static constinit SdkImport sdk{"KeResumeThread"};
    sdk.Get()(ctx, base);
    return;
  }
  uint32_t previous = 0;
  ctx.r3.u64 = threads::Resume(*thread, &previous);
}

// NtSuspendThread (handle, count*): the count before at count*; a thread
// that has ended can't be suspended (nothing written).
void AnswerNtSuspendThread(PPCContext& ctx, uint8_t* base) {
  threads::ThreadRef thread = SbxThreadByHandle(ctx.r3.u32);
  if (!thread) {
    static constinit SdkImport sdk{"NtSuspendThread"};
    sdk.Get()(ctx, base);
    return;
  }
  if (At<KernelThread>(threads::ObjectOf(*thread))->terminated != 0) {
    ctx.r3.u64 = kStatusThreadIsTerminating;
    return;
  }
  const uint32_t count_out = ctx.r4.u32;
  uint32_t previous = 0;
  const uint32_t status = threads::Suspend(*thread, &previous);
  WriteWord(count_out, previous);
  ctx.r3.u64 = status;
}

// KeSetBasePriorityThread (thread object, increment): the priority before.
void AnswerSetBasePriorityThread(PPCContext& ctx, uint8_t* base) {
  // The tiling workers' set-up passes ExCreateThread's handle here.
  threads::ThreadRef thread = threads::FromObject(ctx.r3.u32);
  if (!thread) {
    thread = threads::FromHandle(ctx.r3.u32);
  }
  if (!thread) {
    static constinit SdkImport sdk{"KeSetBasePriorityThread"};
    sdk.Get()(ctx, base);
    return;
  }
  ctx.r3.u64 = uint32_t(threads::SetBasePriority(*thread, int32_t(ctx.r4.u32)));
}

// KeSetAffinityThread (thread object, affinity, previous*): a status, the
// processor's bit before at previous*.
void AnswerSetAffinityThread(PPCContext& ctx, uint8_t* base) {
  threads::ThreadRef thread = threads::FromObject(ctx.r3.u32);
  if (!thread) {
    thread = threads::FromHandle(ctx.r3.u32);
  }
  if (!thread) {
    static constinit SdkImport sdk{"KeSetAffinityThread"};
    sdk.Get()(ctx, base);
    return;
  }
  const uint32_t affinity = ctx.r4.u32;
  if (affinity == 0) {
    ctx.r3.u64 = kStatusInvalidParameter;
    return;
  }
  const uint32_t previous_out = ctx.r5.u32;
  WriteWord(previous_out, threads::SetAffinity(*thread, affinity));
  ctx.r3.u64 = kStatusSuccess;
}

// KeGetCurrentProcessType (): the running thread's process type, or the
// processor's while a deferred call runs. Any thread's (its processor block
// in r13).
void AnswerGetCurrentProcessType(PPCContext& ctx, uint8_t*) {
  const ProcessorBlock* processor = CurrentProcessor(ctx);
  if (processor->dpc_active != 0) {
    ctx.r3.u64 = processor->process_type_in_dpc;
    return;
  }
  ctx.r3.u64 = processor->current_thread->process_type;
}

// KeEnterCriticalRegion / KeLeaveCriticalRegion (): the running thread's
// count of disabled queued calls, down and up (wrapping).
void AnswerEnterCriticalRegion(PPCContext& ctx, uint8_t*) {
  int32_t& count = CurrentProcessor(ctx)->current_thread->apc_disable_count;
  count = int32_t(uint32_t(count) - 1);
}
void AnswerLeaveCriticalRegion(PPCContext& ctx, uint8_t*) {
  int32_t& count = CurrentProcessor(ctx)->current_thread->apc_disable_count;
  count = int32_t(uint32_t(count) + 1);
}

// ExRegisterTitleTerminateNotification (registration, add).
void AnswerRegisterTitleTerminateNotification(PPCContext& ctx, uint8_t*) {
  const uint32_t registration = ctx.r3.u32;
  threads::RegisterTerminateNotification(*At<u32_be>(registration),
                                         *At<u32_be>(registration + 4), ctx.r4.u32 != 0);
}

// KiApcNormalRoutineNop: nothing; 0.
void AnswerApcNormalRoutineNop(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = 0; }

// NtClose (handle).
void AnswerClose(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (!SbxHandle(handle)) {
    NoteSdkObject("NtClose", ctx);
    static constinit SdkImport sdk{"NtClose"};
    sdk.Get()(ctx, base);
    return;
  }
  ctx.r3.u64 = handles::Release(threads::Translate(handle));
}

// ObReferenceObjectByHandle (handle, object type, object*): the object at
// object*, one more reference.
void AnswerReferenceObjectByHandle(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (!SbxHandle(handle)) {
    NoteSdkObject("ObReferenceObjectByHandle", ctx);
    static constinit SdkImport sdk{"ObReferenceObjectByHandle"};
    sdk.Get()(ctx, base);
    return;
  }
  handles::ObjectRef object = SbxObjectByHandle(handle);
  if (!object) {
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  const uint32_t type = ctx.r4.u32;
  if (type != 0 && type != ObjectTypeOf(*object)) {
    ctx.r3.u64 = kStatusObjectTypeMismatch;
    return;
  }
  handles::Retain(*object);
  WriteWord(ctx.r5.u32, object->object);
  ctx.r3.u64 = kStatusSuccess;
}

// ObDereferenceObject (object): 0.
void AnswerDereferenceObject(PPCContext& ctx, uint8_t* base) {
  handles::ObjectRef object = handles::FromGuestObject(ctx.r3.u32);
  if (!object) {
    NoteSdkObject("ObDereferenceObject", ctx);
    static constinit SdkImport sdk{"ObDereferenceObject"};
    sdk.Get()(ctx, base);
    return;
  }
  handles::Unretain(*object);
  ctx.r3.u64 = 0;
}

// NtDuplicateObject (handle, new handle*, options): a new handle to the same
// object (-1 when none); DUPLICATE_CLOSE_SOURCE removes the source whatever
// its count, as ReXGlue's table does.
void AnswerDuplicateObject(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (!SbxHandle(handle)) {
    NoteSdkObject("NtDuplicateObject", ctx);
    static constinit SdkImport sdk{"NtDuplicateObject"};
    sdk.Get()(ctx, base);
    return;
  }
  const uint32_t new_handle_out = ctx.r4.u32;
  const uint32_t options = ctx.r5.u32;
  const uint32_t source = threads::Translate(handle);
  uint32_t new_handle = kNoHandle;
  const uint32_t status = handles::Duplicate(source, &new_handle);
  WriteWord(new_handle_out, new_handle);
  if (options == kCloseSource) {
    handles::Remove(source);
  }
  ctx.r3.u64 = status;
}

// NtWaitForSingleObjectEx (handle, mode, alertable, timeout*).
void AnswerWaitForSingleObjectEx(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (!SbxHandle(handle)) {
    NoteSdkObject("NtWaitForSingleObjectEx", ctx);
    if (PrepareSdkWait(ctx.r5, "NtWaitForSingleObjectEx")) {
      ctx.r3.u64 = kStatusUserApc;
      return;
    }
    static constinit SdkImport sdk{"NtWaitForSingleObjectEx"};
    sdk.Get()(ctx, base);
    return;
  }
  handles::ObjectRef target = SbxObjectByHandle(handle);
  if (!target) {
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  // The object stays while it's waited on, even if its last handle goes.
  const handles::Use use(target);
  const uint32_t object = target->object;
  if (object == 0) {  // its last handle went just now
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  const bool alertable = AlertableWait("NtWaitForSingleObjectEx", ctx.r5.u32);
  const uint32_t timeout_address = ctx.r6.u32;
  const int64_t timeout = timeout_address != 0 ? int64_t(*At<i64_be>(timeout_address)) : 0;
  ctx.r3.u64 = WaitForObjects(&object, 1, true, timeout_address != 0 ? &timeout : nullptr,
                              alertable);
}

// XamLoaderTerminateTitle (): doesn't return. ReXGlue ends its own threads;
// called on one of SBX's, that thread ends too (ReXGlue's answer would
// return there). With SBX's own main() the title's end ends the program, as
// ReXGlue's app quit when its main thread ended.
void AnswerLoaderTerminateTitle(PPCContext& ctx, uint8_t* base) {
#ifdef SBX_OWN_MAIN
  (void)base;
  SBX_LOG_INFO("kernel: the title ends (XamLoaderTerminateTitle from 0x{:08X})",
               uint32_t(ctx.lr));
  app::Quit();
#else
  static constinit SdkImport sdk{"XamLoaderTerminateTitle"};
  sdk.Get()(ctx, base);
#endif
  if (threads::Current() != nullptr) {
    SBX_LOG_INFO("kernel: the title ends (XamLoaderTerminateTitle from 0x{:08X})",
                 uint32_t(ctx.lr));
    threads::ExitCurrent(0);
  }
}

}  // namespace
}  // namespace guest::kernel

using guest::kernel::Group;

SBX_KERNEL_IMPORT(ExCreateThread, Group::kThreads, guest::kernel::AnswerCreateThread)
SBX_KERNEL_IMPORT(ExTerminateThread, Group::kThreads, guest::kernel::AnswerTerminateThread)
SBX_KERNEL_IMPORT(NtResumeThread, Group::kThreads, guest::kernel::AnswerNtResumeThread)
SBX_KERNEL_IMPORT(KeResumeThread, Group::kThreads, guest::kernel::AnswerKeResumeThread)
SBX_KERNEL_IMPORT(NtSuspendThread, Group::kThreads, guest::kernel::AnswerNtSuspendThread)
SBX_KERNEL_IMPORT(KeSetBasePriorityThread, Group::kThreads,
                  guest::kernel::AnswerSetBasePriorityThread)
SBX_KERNEL_IMPORT(KeSetAffinityThread, Group::kThreads, guest::kernel::AnswerSetAffinityThread)
SBX_KERNEL_IMPORT(KeGetCurrentProcessType, Group::kThreads,
                  guest::kernel::AnswerGetCurrentProcessType)
SBX_KERNEL_IMPORT(KeEnterCriticalRegion, Group::kThreads, guest::kernel::AnswerEnterCriticalRegion)
SBX_KERNEL_IMPORT(KeLeaveCriticalRegion, Group::kThreads, guest::kernel::AnswerLeaveCriticalRegion)
SBX_KERNEL_IMPORT(ExRegisterTitleTerminateNotification, Group::kThreads,
                  guest::kernel::AnswerRegisterTitleTerminateNotification)
SBX_KERNEL_IMPORT(KiApcNormalRoutineNop, Group::kThreads, guest::kernel::AnswerApcNormalRoutineNop)
SBX_KERNEL_IMPORT(NtClose, Group::kThreads, guest::kernel::AnswerClose)
SBX_KERNEL_IMPORT(ObReferenceObjectByHandle, Group::kThreads,
                  guest::kernel::AnswerReferenceObjectByHandle)
SBX_KERNEL_IMPORT(ObDereferenceObject, Group::kThreads, guest::kernel::AnswerDereferenceObject)
SBX_KERNEL_IMPORT(NtDuplicateObject, Group::kThreads, guest::kernel::AnswerDuplicateObject)
SBX_KERNEL_IMPORT(NtWaitForSingleObjectEx, Group::kThreads,
                  guest::kernel::AnswerWaitForSingleObjectEx)
SBX_KERNEL_IMPORT(XamLoaderTerminateTitle, Group::kThreads,
                  guest::kernel::AnswerLoaderTerminateTitle)
