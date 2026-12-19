// The system library's threads and sync (--native_threads): the last error,
// waits and sleeps, events, overlapped results, thread creation and control,
// the thread notify routines, the exception filter and RaiseException.
//
// Each is the library's own step over the kernel (threads_system.cpp): the
// handles, the kernel's objects and the records the kernel fills stay as the
// kernel makes them. Records the kernel reads or fills sit in the original's
// stack frame at the original's offsets.

#include "game/threads.h"

#include "base/settings.h"
#include "game/files.h"

SBX_SETTING_BOOL(native_threads, true, "Overrides", "System",
                 "The system library's threads, events, waits, last error and exception "
                 "filter.");

namespace game::threads {

namespace {

using files::FileOverlapped;
using files::SystemOverlapped;
using guest::At;
using guest::Guest;
using guest::StackFrame;
using guest::u32_be;
using i64_be = guest::be<int64_t>;

// The library's thread notify list and the critical section around it.
constexpr uint32_t kNotifyLock = 0x826286D0;
constexpr uint32_t kNotifyList = 0x826286EC;
// SetUnhandledExceptionFilter's word.
constexpr uint32_t kExceptionFilter = 0x829738EC;
// The monitor routine's "an exception wasn't handled" request.
constexpr uint32_t kMonitorUnhandledException = 10;

// The thread start-up the library hands the kernel (XapiThreadStartup).
constexpr uint32_t kThreadStartup = 0x8259FD58;
// RaiseException's own address: the exception's address.
constexpr uint32_t kRaiseExceptionAddress = 0x8259FC20;

// CreateThread's CREATE_SUSPENDED, and where the processor goes in the
// kernel's flags (its affinity mask in the top byte).
constexpr uint32_t kCreateSuspended = 4;
constexpr uint32_t kAnyProcessor = 0xFFFFFFFF;
constexpr uint32_t kProcessorCount = 6;

// SetThreadPriority's THREAD_PRIORITY_TIME_CRITICAL and _IDLE, and the
// kernel's increments for them.
constexpr int32_t kPriorityTimeCritical = 15;
constexpr int32_t kPriorityIdle = -15;
constexpr int32_t kIncrementTimeCritical = 16;
constexpr int32_t kIncrementIdle = -16;

// CreateEvent's named objects: in the named objects' folder, opened if they
// exist.
constexpr uint32_t kNamedObjectsRoot = 0xFFFFFFFC;
constexpr uint32_t kOpenIfExists = 0x80;

// The kernel's relative interval of `milliseconds` (100 ns steps, negative).
int64_t RelativeInterval(uint32_t milliseconds) {
  return int64_t(uint64_t(milliseconds) * uint64_t(-10000));
}

bool On() { return SBX_GET(native_threads); }

// A word of guest memory (address 0 included, as the original reads it).
u32_be& Word(uint32_t address) { return *reinterpret_cast<u32_be*>(guest::Host(address)); }

}  // namespace

// --- The last error ---

uint32_t LastError(Guest& g) {
  ProcessorBlock* processor = kernel::CurrentProcessor(g);
  if (processor->dpc_active != 0) {
    return 0;
  }
  return processor->current_thread->last_error;
}

void SetLastError(Guest& g, uint32_t error) {
  ProcessorBlock* processor = kernel::CurrentProcessor(g);
  if (processor->dpc_active == 0) {
    processor->current_thread->last_error = error;
  }
}

void SetLastErrorFromStatus(Guest& g, uint32_t status) {
  SetLastError(g, kernel::StatusToError(g, status));
}

// --- Waits ---

namespace {

// The wait's timeout for the kernel: written at `out`, or 0 for none.
uint32_t WaitTimeout(i64_be* out, uint32_t milliseconds) {
  if (milliseconds == kInfinite) {
    return 0;
  }
  *out = RelativeInterval(milliseconds);
  return guest::AddressOf(out);
}

}  // namespace

// WaitForSingleObjectEx. An alertable wait woken to run a queued call waits
// again.
uint32_t WaitForObject(Guest& g, uint32_t handle, uint32_t milliseconds, uint32_t alertable) {
  StackFrame frame(g.ctx, 128);
  const uint32_t timeout = WaitTimeout(At<i64_be>(frame.Local(80)), milliseconds);
  uint32_t status;
  do {
    status = kernel::WaitForObject(g, handle, kernel::kUserMode, alertable & 0xFF, timeout);
    if (kernel::Failed(status)) {
      SetLastErrorFromStatus(g, status);
      return kWaitFailed;
    }
  } while (alertable != 0 && status == kernel::kStatusAlerted);
  return status;
}

// SleepEx. kInfinite sleeps for good.
uint32_t Sleep(Guest& g, uint32_t milliseconds, uint32_t alertable) {
  StackFrame frame(g.ctx, 128);
  i64_be* interval = At<i64_be>(frame.Local(80));
  if (milliseconds == kInfinite) {
    *interval = INT64_MIN;
  } else {
    *interval = RelativeInterval(milliseconds);
  }
  uint32_t status;
  do {
    status = kernel::Delay(g, kernel::kUserMode, alertable, frame.Local(80));
  } while ((alertable & 0xFF) != 0 && status == kernel::kStatusAlerted);
  return status == kernel::kStatusUserApc ? kernel::kStatusUserApc : 0;
}

// --- Events ---

// InitNamedObjectAttributes: `name` in the named objects' folder; gives
// `attributes`.
ObjectAttributes* InitNamedObjectAttributes(Guest& g, ObjectAttributes* attributes,
                                            CountedString* name_string, uint32_t name) {
  kernel::InitString(g, guest::AddressOf(name_string), name);
  attributes->name = guest::AddressOf(name_string);
  attributes->root = kNamedObjectsRoot;
  attributes->attributes = kOpenIfExists;
  return attributes;
}

// CreateEvent: the event's handle (the last error 183 when a named event
// already existed), or 0 with the last error set.
uint32_t CreateEvent(Guest& g, uint32_t manual_reset, uint32_t initial_state, uint32_t name) {
  StackFrame frame(g.ctx, 144);
  uint32_t attributes = 0;
  if (name != 0) {
    attributes = guest::AddressOf(InitNamedObjectAttributes(
        g, At<ObjectAttributes>(frame.Local(96)), At<CountedString>(frame.Local(88)), name));
  }
  // Auto-reset events are the kernel's synchronization events.
  const uint32_t type = manual_reset == 0 ? 1 : 0;
  const uint32_t status =
      kernel::CreateEvent(g, frame.Local(80), attributes, type, initial_state & 0xFF);
  if (kernel::Failed(status)) {
    SetLastErrorFromStatus(g, status);
    return 0;
  }
  SetLastError(g, status == kernel::kStatusObjectNameExists ? kErrorAlreadyExists : kErrorNone);
  return *At<u32_be>(frame.Local(80));
}

uint32_t SetEvent(Guest& g, uint32_t handle) {
  const uint32_t status = kernel::SetEvent(g, handle, 0);
  if (kernel::Failed(status)) {
    SetLastErrorFromStatus(g, status);
    return 0;
  }
  return 1;
}

uint32_t ResetEvent(Guest& g, uint32_t handle) {
  const uint32_t status = kernel::ClearEvent(g, handle);
  if (kernel::Failed(status)) {
    SetLastErrorFromStatus(g, status);
    return 0;
  }
  return 1;
}

// DuplicateHandle (within the process): 1, or 0 with the last error set.
uint32_t DuplicateHandle(Guest& g, uint32_t handle, uint32_t handle_out, uint32_t options) {
  const uint32_t status = kernel::DuplicateHandle(g, handle, handle_out, options);
  if (kernel::Failed(status)) {
    SetLastErrorFromStatus(g, status);
    return 0;
  }
  return 1;
}

// --- Overlapped results ---

// GetOverlappedResult: 1 with the bytes moved; 0 with the last error set
// (996 while pending and not waiting).
uint32_t GetOverlappedResult(Guest& g, uint32_t file, FileOverlapped* overlapped, u32_be* bytes,
                             uint32_t wait) {
  if (overlapped->status == kernel::kStatusPending) {
    uint32_t waited = kWaitTimeout;
    if (wait != 0) {
      const uint32_t event = overlapped->event;
      waited = WaitForObject(g, event != 0 ? event : file, kInfinite, 0);
    }
    if (waited == kWaitTimeout) {
      SetLastError(g, kErrorIoIncomplete);
      return 0;
    }
    if (waited != 0) {
      return 0;
    }
  }
  *bytes = overlapped->bytes;
  const uint32_t status = overlapped->status;
  if (kernel::Failed(status)) {
    SetLastErrorFromStatus(g, status);
    return 0;
  }
  return 1;
}

// XGetOverlappedResult: the request's result (996 while pending and not
// waiting), with its length in `result`.
uint32_t GetSystemOverlappedResult(Guest& g, SystemOverlapped* overlapped, u32_be* result,
                                   uint32_t wait) {
  if (overlapped->result == kErrorIoPending) {
    uint32_t waited = kWaitTimeout;
    if (wait != 0 && overlapped->event != 0) {
      waited = WaitForObject(g, overlapped->event, kInfinite, 0);
    }
    if (waited == kWaitTimeout) {
      return kErrorIoIncomplete;
    }
    if (waited != 0) {
      return LastError(g);
    }
  }
  if (result != nullptr) {
    *result = overlapped->length;
  }
  return overlapped->result;
}

// XGetOverlappedExtendedError: the last error for no request.
uint32_t SystemOverlappedExtendedError(Guest& g, SystemOverlapped* overlapped) {
  if (overlapped == nullptr) {
    return LastError(g);
  }
  if (overlapped->result == kErrorIoPending) {
    return kErrorIoIncomplete;
  }
  return overlapped->extended_error;
}

// CancelIo: not supported (0, the last error from STATUS_NOT_IMPLEMENTED).
uint32_t CancelIo(Guest& g) {
  SetLastErrorFromStatus(g, kernel::kStatusNotImplemented);
  return 0;
}

// --- Threads ---

// CreateThread with a processor (kAnyProcessor for any): the thread's handle,
// or 0 with the last error set. `thread_id_out` may be 0.
uint32_t CreateThread(Guest& g, uint32_t stack_size, uint32_t start, uint32_t parameter,
                      uint32_t creation_flags, uint32_t processor, uint32_t thread_id_out) {
  uint32_t flags = (creation_flags & kCreateSuspended) != 0 ? 1 : 0;
  if (processor != kAnyProcessor) {
    // The affinity mask's low byte (processors past 7 give none).
    const uint32_t shift = processor & 63;
    const uint32_t mask = shift < 32 ? 1u << shift : 0;
    flags |= (mask & 0xFF) << 24;
  }
  StackFrame frame(g.ctx, 96);
  const uint32_t status = kernel::CreateThread(g, frame.Local(80), stack_size, thread_id_out,
                                               kThreadStartup, start, parameter, flags);
  if (kernel::Failed(status)) {
    SetLastErrorFromStatus(g, status);
    return 0;
  }
  return *At<u32_be>(frame.Local(80));
}

// The library's start of every thread it makes: the notify routines, the
// thread's routine, the notify routines again, then the thread ends with
// the routine's answer.
void RunThread(Guest& g, uint32_t start, uint32_t parameter) {
  CallThreadNotifyRoutines(g, 1);
  const uint32_t exit_code = g.CallAddress(start, parameter);
  CallThreadNotifyRoutines(g, 0);
  kernel::ExitThread(g, exit_code);
}

// ResumeThread and SuspendThread: the suspend count before, or -1 with the
// last error set.
uint32_t ResumeThread(Guest& g, uint32_t handle) {
  StackFrame frame(g.ctx, 96);
  const uint32_t status = kernel::ResumeThread(g, handle, frame.Local(80));
  if (kernel::Failed(status)) {
    SetLastErrorFromStatus(g, status);
    return 0xFFFFFFFF;
  }
  return *At<u32_be>(frame.Local(80));
}

uint32_t SuspendThread(Guest& g, uint32_t handle) {
  StackFrame frame(g.ctx, 96);
  const uint32_t status = kernel::SuspendThread(g, handle, frame.Local(80));
  if (kernel::Failed(status)) {
    SetLastErrorFromStatus(g, status);
    return 0xFFFFFFFF;
  }
  return *At<u32_be>(frame.Local(80));
}

// SetThreadPriority: 1, or 0 with the last error set.
uint32_t SetThreadPriority(Guest& g, uint32_t handle, int32_t priority) {
  StackFrame frame(g.ctx, 112);
  const uint32_t status = kernel::ReferenceThread(g, handle, frame.Local(80));
  if (kernel::Failed(status)) {
    SetLastErrorFromStatus(g, status);
    return 0;
  }
  int32_t increment = priority;
  if (priority == kPriorityTimeCritical) {
    increment = kIncrementTimeCritical;
  } else if (priority == kPriorityIdle) {
    increment = kIncrementIdle;
  }
  kernel::SetBasePriority(g, *At<u32_be>(frame.Local(80)), increment);
  kernel::Dereference(g, *At<u32_be>(frame.Local(80)));
  return 1;
}

// XSetThreadProcessor: the processor the thread had (the highest of its
// affinity), or -1 with the last error set.
uint32_t SetThreadProcessor(Guest& g, uint32_t handle, uint32_t processor) {
  StackFrame frame(g.ctx, 112);
  uint32_t status = kernel::kStatusInvalidParameter;
  if (processor < kProcessorCount) {
    status = kernel::ReferenceThread(g, handle, frame.Local(80));
    if (!kernel::Failed(status)) {
      const uint32_t thread = *At<u32_be>(frame.Local(80));
      status = kernel::SetAffinity(g, thread, 1u << processor, frame.Local(84));
      kernel::Dereference(g, *At<u32_be>(frame.Local(80)));
    }
  }
  if (kernel::Failed(status)) {
    SetLastErrorFromStatus(g, status);
    return 0xFFFFFFFF;
  }
  const uint32_t previous = *At<u32_be>(frame.Local(84));
  return previous != 0 ? 31 - uint32_t(__builtin_clz(previous)) : 0;
}

// GetCurrentThreadId.
uint32_t CurrentThreadId(Guest& g) {
  return kernel::CurrentProcessor(g)->current_thread->thread_id;
}

// GetCurrentProcessorNumber.
uint32_t CurrentProcessorNumber(Guest& g) {
  return kernel::CurrentProcessor(g)->processor_number;
}

// --- Thread notify routines ---

void CallThreadNotifyRoutines(Guest& g, uint32_t starting) {
  kernel::EnterCriticalSection(g, kNotifyLock);
  // The next record is read before each routine runs.
  uint32_t entry = At<ListLink>(kNotifyList)->next;
  while (entry != kNotifyList) {
    const ThreadNotifyRecord* record = At<ThreadNotifyRecord>(entry);
    entry = record->link.next;
    g.CallAddress(record->routine, starting);
  }
  kernel::LeaveCriticalSection(g, kNotifyLock);
}

// XRegisterThreadNotifyRoutine: adds the record at the list's end, or takes
// it off.
void RegisterThreadNotifyRoutine(Guest& g, ThreadNotifyRecord* record, uint32_t add) {
  kernel::EnterCriticalSection(g, kNotifyLock);
  if (add != 0) {
    ListLink* list = At<ListLink>(kNotifyList);
    const uint32_t last = list->previous;
    record->link.next = kNotifyList;
    record->link.previous = last;
    At<ListLink>(last)->next = guest::AddressOf(record);
    list->previous = guest::AddressOf(record);
  } else {
    const uint32_t next = record->link.next;
    const uint32_t previous = record->link.previous;
    At<ListLink>(previous)->next = next;
    At<ListLink>(next)->previous = previous;
  }
  kernel::LeaveCriticalSection(g, kNotifyLock);
}

// --- Exceptions ---

// SetUnhandledExceptionFilter: the filter before.
uint32_t SetUnhandledExceptionFilter(uint32_t filter) {
  u32_be* word = At<u32_be>(kExceptionFilter);
  const uint32_t previous = *word;
  *word = filter;
  return previous;
}

// A debug monitor sees the exception first; then the game's filter, if set.
int32_t FilterUnhandledException(Guest& g, uint32_t exception_pointers) {
  const uint32_t monitor = Word(Word(kernel::kDebugMonitorSlot));
  uint32_t handled = 0;
  if (monitor != 0) {
    const uint32_t routine = Word(monitor + kernel::kDebugMonitorRoutine);
    handled = g.CallAddress(routine, kMonitorUnhandledException, 0u);
  }
  if (handled == 0) {
    const uint32_t filter = *At<u32_be>(kExceptionFilter);
    if (filter != 0 && int32_t(g.CallAddress(filter, exception_pointers)) == -1) {
      return -1;
    }
  }
  return 0;
}

// RaiseException: up to 15 parameters go with it.
void RaiseException(Guest& g, uint32_t code, uint32_t flags, uint32_t parameter_count,
                    uint32_t parameters) {
  StackFrame frame(g.ctx, 176);
  ExceptionRecord* record = At<ExceptionRecord>(frame.Local(80));
  record->code = code;
  record->flags = flags & 1;
  record->address = kRaiseExceptionAddress;
  record->inner = 0;
  // Parameters past the count are left as the stack held them.
  if (parameters != 0) {
    const uint32_t count = parameter_count > ExceptionRecord::kMaxParameters
                               ? ExceptionRecord::kMaxParameters
                               : parameter_count;
    record->parameter_count = count;
    if (count != 0) {
      g.Call(sub_8258CFB0, record->parameters, parameters, count * 4);  // memcpy
    }
  } else {
    record->parameter_count = 0;
  }
  kernel::RaiseException(g, guest::AddressOf(record));
}

}  // namespace game::threads

namespace {

using game::files::FileOverlapped;
using game::files::SystemOverlapped;
using guest::At;
using guest::Guest;
using guest::u32_be;
namespace threads = game::threads;

}  // namespace

#define SBX_THREADS_FALLBACK(name)      \
  REX_FUNC_PROLOGUE();                  \
  if (!game::threads::On()) {           \
    __imp__##name(ctx, base);           \
    return;                             \
  }                                     \
  [[maybe_unused]] Guest g(ctx, base);

// GetLastError
extern "C" REX_FUNC(sub_822948E8) {
  SBX_THREADS_FALLBACK(sub_822948E8)
  ctx.r3.u64 = threads::LastError(g);
}

// GetLastError (the second entry)
extern "C" REX_FUNC(sub_82293960) {
  SBX_THREADS_FALLBACK(sub_82293960)
  ctx.r3.u64 = threads::LastError(g);
}

// SetLastError
extern "C" REX_FUNC(sub_82294898) {
  SBX_THREADS_FALLBACK(sub_82294898)
  threads::SetLastError(g, ctx.r3.u32);
}

// SetLastError (the second entry)
extern "C" REX_FUNC(sub_822949F8) {
  SBX_THREADS_FALLBACK(sub_822949F8)
  threads::SetLastError(g, ctx.r3.u32);
}

// BaseSetLastNTError
extern "C" REX_FUNC(sub_822948B0) {
  SBX_THREADS_FALLBACK(sub_822948B0)
  threads::SetLastErrorFromStatus(g, ctx.r3.u32);
}

// BaseSetLastNTError (the second entry)
extern "C" REX_FUNC(sub_82294890) {
  SBX_THREADS_FALLBACK(sub_82294890)
  threads::SetLastErrorFromStatus(g, ctx.r3.u32);
}

// GetCurrentThreadId
extern "C" REX_FUNC(sub_8259F4D0) {
  SBX_THREADS_FALLBACK(sub_8259F4D0)
  ctx.r3.u64 = threads::CurrentThreadId(g);
}

// GetCurrentProcessorNumber
extern "C" REX_FUNC(sub_82295358) {
  SBX_THREADS_FALLBACK(sub_82295358)
  ctx.r3.u64 = threads::CurrentProcessorNumber(g);
}

// Sleep
extern "C" REX_FUNC(sub_82292F40) {
  SBX_THREADS_FALLBACK(sub_82292F40)
  ctx.r3.u64 = threads::Sleep(g, ctx.r3.u32, 0);
}

// SleepEx
extern "C" REX_FUNC(sub_82294970) {
  SBX_THREADS_FALLBACK(sub_82294970)
  ctx.r3.u64 = threads::Sleep(g, ctx.r3.u32, ctx.r4.u32);
}

// WaitForSingleObject
extern "C" REX_FUNC(sub_82294AC0) {
  SBX_THREADS_FALLBACK(sub_82294AC0)
  ctx.r3.u64 = threads::WaitForObject(g, ctx.r3.u32, ctx.r4.u32, 0);
}

// WaitForSingleObjectEx
extern "C" REX_FUNC(sub_82295778) {
  SBX_THREADS_FALLBACK(sub_82295778)
  ctx.r3.u64 = threads::WaitForObject(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// The wait's timeout (r3 where to write it, r4 the milliseconds)
extern "C" REX_FUNC(sub_82295758) {
  SBX_THREADS_FALLBACK(sub_82295758)
  ctx.r3.u64 = threads::WaitTimeout(At<guest::be<int64_t>>(ctx.r3.u32), ctx.r4.u32);
}

// InitNamedObjectAttributes (r3 the attributes, r4 the name's string, r5 the name)
extern "C" REX_FUNC(sub_82294AC8) {
  SBX_THREADS_FALLBACK(sub_82294AC8)
  ctx.r3.u64 = guest::AddressOf(threads::InitNamedObjectAttributes(
      g, At<game::ObjectAttributes>(ctx.r3.u32), At<game::CountedString>(ctx.r4.u32),
      ctx.r5.u32));
}

// CreateEvent (r3 the security attributes, unused)
extern "C" REX_FUNC(sub_822938C0) {
  SBX_THREADS_FALLBACK(sub_822938C0)
  ctx.r3.u64 = threads::CreateEvent(g, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// SetEvent
extern "C" REX_FUNC(sub_8259F898) {
  SBX_THREADS_FALLBACK(sub_8259F898)
  ctx.r3.u64 = threads::SetEvent(g, ctx.r3.u32);
}

// ResetEvent
extern "C" REX_FUNC(sub_8259F820) {
  SBX_THREADS_FALLBACK(sub_8259F820)
  ctx.r3.u64 = threads::ResetEvent(g, ctx.r3.u32);
}

// DuplicateHandle (r4 the handle, r6 where the copy goes, r9 the options;
// the processes, access and inheritance unused)
extern "C" REX_FUNC(sub_8259F9F0) {
  SBX_THREADS_FALLBACK(sub_8259F9F0)
  ctx.r3.u64 = threads::DuplicateHandle(g, ctx.r4.u32, ctx.r6.u32, ctx.r9.u32);
}

// GetOverlappedResult
extern "C" REX_FUNC(sub_82293968) {
  SBX_THREADS_FALLBACK(sub_82293968)
  ctx.r3.u64 = threads::GetOverlappedResult(g, ctx.r3.u32, At<FileOverlapped>(ctx.r4.u32),
                                            At<u32_be>(ctx.r5.u32), ctx.r6.u32);
}

// XGetOverlappedResult
extern "C" REX_FUNC(sub_822936E0) {
  SBX_THREADS_FALLBACK(sub_822936E0)
  ctx.r3.u64 = threads::GetSystemOverlappedResult(g, At<SystemOverlapped>(ctx.r3.u32),
                                                  At<u32_be>(ctx.r4.u32), ctx.r5.u32);
}

// XGetOverlappedExtendedError
extern "C" REX_FUNC(sub_82293140) {
  SBX_THREADS_FALLBACK(sub_82293140)
  ctx.r3.u64 = threads::SystemOverlappedExtendedError(g, At<SystemOverlapped>(ctx.r3.u32));
}

// CancelIo
extern "C" REX_FUNC(sub_8259F7A0) {
  SBX_THREADS_FALLBACK(sub_8259F7A0)
  ctx.r3.u64 = threads::CancelIo(g);
}

// CreateThread (r3 the security attributes, unused)
extern "C" REX_FUNC(sub_8259F810) {
  SBX_THREADS_FALLBACK(sub_8259F810)
  ctx.r3.u64 = threads::CreateThread(g, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                                     threads::kAnyProcessor, ctx.r8.u32);
}

// CreateThread with a processor (r3 the security attributes, unused; r8 the
// processor, r9 where the thread's ID goes)
extern "C" REX_FUNC(sub_8259FA38) {
  SBX_THREADS_FALLBACK(sub_8259FA38)
  ctx.r3.u64 = threads::CreateThread(g, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                                     ctx.r8.u32, ctx.r9.u32);
}

// XapiThreadStartup: run by the kernel, r3 the thread's routine, r4 its parameter
extern "C" REX_FUNC(sub_8259FD58) {
  SBX_THREADS_FALLBACK(sub_8259FD58)
  threads::RunThread(g, ctx.r3.u32, ctx.r4.u32);
}

// ResumeThread
extern "C" REX_FUNC(sub_8259F7D0) {
  SBX_THREADS_FALLBACK(sub_8259F7D0)
  ctx.r3.u64 = threads::ResumeThread(g, ctx.r3.u32);
}

// SuspendThread
extern "C" REX_FUNC(sub_82295250) {
  SBX_THREADS_FALLBACK(sub_82295250)
  ctx.r3.u64 = threads::SuspendThread(g, ctx.r3.u32);
}

// SetThreadPriority
extern "C" REX_FUNC(sub_822951D0) {
  SBX_THREADS_FALLBACK(sub_822951D0)
  ctx.r3.u64 = threads::SetThreadPriority(g, ctx.r3.u32, ctx.r4.s32);
}

// XSetThreadProcessor
extern "C" REX_FUNC(sub_822952A8) {
  SBX_THREADS_FALLBACK(sub_822952A8)
  ctx.r3.u64 = threads::SetThreadProcessor(g, ctx.r3.u32, ctx.r4.u32);
}

// XapiCallThreadNotifyRoutines
extern "C" REX_FUNC(sub_82295558) {
  SBX_THREADS_FALLBACK(sub_82295558)
  threads::CallThreadNotifyRoutines(g, ctx.r3.u32);
}

// XRegisterThreadNotifyRoutine
extern "C" REX_FUNC(sub_822955B8) {
  SBX_THREADS_FALLBACK(sub_822955B8)
  threads::RegisterThreadNotifyRoutine(g, At<game::ThreadNotifyRecord>(ctx.r3.u32), ctx.r4.u32);
}

// SetUnhandledExceptionFilter
extern "C" REX_FUNC(sub_82295290) {
  SBX_THREADS_FALLBACK(sub_82295290)
  ctx.r3.u64 = threads::SetUnhandledExceptionFilter(ctx.r3.u32);
}

// UnhandledExceptionFilter
extern "C" REX_FUNC(sub_82295360) {
  SBX_THREADS_FALLBACK(sub_82295360)
  ctx.r3.s64 = threads::FilterUnhandledException(g, ctx.r3.u32);
}

// The start-up's exception filter: UnhandledExceptionFilter
extern "C" REX_FUNC(sub_82294868) {
  SBX_THREADS_FALLBACK(sub_82294868)
  ctx.r3.s64 = threads::FilterUnhandledException(g, ctx.r3.u32);
}

// XapiThreadStartup's exception filter: UnhandledExceptionFilter
extern "C" REX_FUNC(sub_8259FDB8) {
  SBX_THREADS_FALLBACK(sub_8259FDB8)
  ctx.r3.s64 = threads::FilterUnhandledException(g, ctx.r3.u32);
}

// RaiseException
extern "C" REX_FUNC(sub_8259FC20) {
  SBX_THREADS_FALLBACK(sub_8259FC20)
  threads::RaiseException(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// DebugBreak
extern "C" REX_FUNC(sub_8259F6F8) {
  SBX_THREADS_FALLBACK(sub_8259F6F8)
  game::kernel::BreakIntoDebugger(g);
}

// An empty routine (the library's default notify, unreferenced)
extern "C" REX_FUNC(sub_822951C8) {
  SBX_THREADS_FALLBACK(sub_822951C8)
}
