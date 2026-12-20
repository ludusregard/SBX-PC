// The system library's threads, events, waits, last error and exception
// filter (threads.cpp), and the kernel calls under it and under the rest of
// the system library (threads_system.cpp, over SBX's kernel).
//
// The objects the game sees stay as the kernel makes them: handles, the
// thread's control blocks, the critical section and list of the thread
// notify routines, the exception filter word.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

using guest::ptr;
using guest::u16_be;
using guest::u32_be;

// A doubly linked list link (LIST_ENTRY).
struct ListLink {
  u32_be next;
  u32_be previous;
};
GUEST_SIZE(ListLink, 8);

// A wait block (KWAIT_BLOCK): one object a thread waits on.
struct WaitBlock {
  ListLink link;
  u32_be thread;
  u32_be object;
  u32_be next;
  u16_be result;
  u16_be type;
};
GUEST_SIZE(WaitBlock, 0x18);

// The kernel's thread object (KTHREAD), as the system library and the kernel
// read it (guest::kernel's threads fill it as ReXGlue's kernel does).
struct KernelThread {
  uint8_t type;  // 6: a thread (the waitable objects' header)
  uint8_t unknown_1[3];
  guest::i32_be signal_state;  // 1 once the thread has ended
  ListLink wait_list;
  ListLink timeout_list;  // Empty (points at itself).
  uint8_t unknown_18[0x28];
  WaitBlock timeout_block;  // The block a timed wait uses.
  u32_be unknown_58;  // The graphics library's waits time themselves by it.
  u32_be stack_base;   // The stack's top (its highest address).
  u32_be stack_limit;  // Its lowest address.
  u32_be kernel_stack;
  u32_be tls_slots;  // The thread's local slots (KeTlsGetValue's).
  uint8_t state;
  uint8_t unknown_6D[3];
  uint8_t priority;
  uint8_t unknown_71;
  uint8_t process_type_copy;
  uint8_t process_type;  // KeGetCurrentProcessType's answer.
  ListLink apc_lists[2];  // Queued calls: kernel mode, user mode.
  u32_be process;  // Its process (guest::kernel::KernelProcess).
  uint8_t unknown_88[3];
  uint8_t may_queue_apcs;
  u32_be apc_lock;  // A spin lock over the queued calls.
  uint8_t unknown_90[0xC];
  u32_be msr_mask;
  uint8_t unknown_A0[0x10];
  int32_t apc_disable_count;  // KeEnterCriticalRegion's count, in the host's byte order as ReXGlue keeps it.
  uint8_t unknown_B4[8];
  uint8_t suspend_count;
  uint8_t unknown_BD;
  uint8_t terminated;
  uint8_t current_processor;  // The hardware thread it runs on, 0-5.
  u32_be processor_control;  // Its processor block's control part (ProcessorBlock + 0x100).
  u32_be processor_control_copy;
  uint8_t unknown_C8[8];
  u32_be stack_allocation;
  uint8_t unknown_D4[0x3C];
  u32_be process_link_next;  // Its link in the process's thread list.
  u32_be process_link_previous;
  uint8_t unknown_118[0x18];
  guest::be<uint64_t> create_time;  // System time (100 ns steps since 1601).
  guest::be<uint64_t> exit_time;
  u32_be exit_status;
  ListLink timer_list;  // Empty (points at itself).
  u32_be thread_id;
  u32_be start_address;
  ListLink list_154;  // Empty (points at itself).
  uint8_t unknown_15C[4];
  u32_be last_error;
  u32_be fiber;
  uint8_t unknown_168[4];
  u32_be creation_flags;
  uint8_t unknown_170[0xC];
  u32_be unknown_17C;  // 1 as the kernel makes the thread.
  uint8_t unknown_180[0x930];
};
GUEST_SIZE(KernelThread, 0xAB0);
GUEST_OFFSET(KernelThread, signal_state, 0x04);
GUEST_OFFSET(KernelThread, timeout_block, 0x40);
GUEST_OFFSET(KernelThread, stack_base, 0x5C);
GUEST_OFFSET(KernelThread, tls_slots, 0x68);
GUEST_OFFSET(KernelThread, priority, 0x70);
GUEST_OFFSET(KernelThread, apc_lists, 0x74);
GUEST_OFFSET(KernelThread, process, 0x84);
GUEST_OFFSET(KernelThread, apc_lock, 0x8C);
GUEST_OFFSET(KernelThread, msr_mask, 0x9C);
GUEST_OFFSET(KernelThread, apc_disable_count, 0xB0);
GUEST_OFFSET(KernelThread, suspend_count, 0xBC);
GUEST_OFFSET(KernelThread, processor_control, 0xC0);
GUEST_OFFSET(KernelThread, stack_allocation, 0xD0);
GUEST_OFFSET(KernelThread, process_link_next, 0x110);
GUEST_OFFSET(KernelThread, create_time, 0x130);
GUEST_OFFSET(KernelThread, exit_status, 0x140);
GUEST_OFFSET(KernelThread, thread_id, 0x14C);
GUEST_OFFSET(KernelThread, last_error, 0x160);
GUEST_OFFSET(KernelThread, creation_flags, 0x16C);
GUEST_OFFSET(KernelThread, unknown_17C, 0x17C);

// The processor's control block (KPCR): each thread's code reaches it through
// its own register, and through it the running thread. The part from +0x100
// is the processor's control part (KPRCB).
struct ProcessorBlock {
  u32_be tls_data;  // The thread's local data block (its slots follow the image's data).
  uint8_t unknown_4[8];
  uint8_t process_type_in_dpc;  // KeGetCurrentProcessType's answer while a deferred call runs.
  uint8_t unknown_D[0xB];
  uint8_t interrupt_level;  // The processor's IRQL (0 passive, 2 dispatch).
  uint8_t unknown_19[0x17];
  guest::be<uint64_t> self;  // This block's own address.
  uint8_t unknown_38[0x38];
  u32_be stack_base;   // The running thread's stack top.
  u32_be stack_limit;  // Its lowest address.
  uint8_t unknown_78[0x88];
  ptr<KernelThread> current_thread;
  uint8_t unknown_104[8];
  uint8_t processor_number;  // The hardware thread, 0-5.
  uint8_t unknown_10D[0x43];
  u32_be dpc_active;  // Nonzero while a deferred call runs: no thread's last error then.
  uint8_t unknown_154[0x154];
  u32_be processor_control;  // The control part's address (this block + 0x100).
  uint8_t unknown_2AC[0x2C];
};
GUEST_SIZE(ProcessorBlock, 0x2D8);
GUEST_OFFSET(ProcessorBlock, process_type_in_dpc, 0x0C);
GUEST_OFFSET(ProcessorBlock, interrupt_level, 0x18);
GUEST_OFFSET(ProcessorBlock, self, 0x30);
GUEST_OFFSET(ProcessorBlock, stack_base, 0x70);
GUEST_OFFSET(ProcessorBlock, current_thread, 0x100);
GUEST_OFFSET(ProcessorBlock, processor_number, 0x10C);
GUEST_OFFSET(ProcessorBlock, dpc_active, 0x150);
GUEST_OFFSET(ProcessorBlock, processor_control, 0x2A8);

// A thread notify routine's record (XTHREAD_NOTIFICATION), linked into the
// system library's list: the routine runs with 1 as each thread starts and
// with 0 as it ends.
struct ThreadNotifyRecord {
  ListLink link;
  u32_be routine;
};
GUEST_SIZE(ThreadNotifyRecord, 12);

// A counted string (ANSI_STRING, or UNICODE_STRING for printf's %Z).
struct CountedString {
  u16_be length;  // In bytes.
  u16_be capacity;
  u32_be text;
};
GUEST_SIZE(CountedString, 8);

// A named object's attributes (OBJECT_ATTRIBUTES).
struct ObjectAttributes {
  u32_be root;  // -4: the named objects' folder.
  u32_be name;  // A CountedString.
  u32_be attributes;
};
GUEST_SIZE(ObjectAttributes, 12);

// An exception (EXCEPTION_RECORD).
struct ExceptionRecord {
  static constexpr uint32_t kMaxParameters = 15;

  u32_be code;
  u32_be flags;  // 1: can't go on.
  u32_be inner;  // The record this one happened in, 0 for none.
  u32_be address;
  u32_be parameter_count;
  u32_be parameters[kMaxParameters];
};
GUEST_SIZE(ExceptionRecord, 80);

struct OverlappedRecord;
namespace files {
struct FileOverlapped;
}

namespace threads {

// CreateThread's processor for any.
constexpr uint32_t kAnyProcessor = 0xFFFFFFFF;

// Win32 answers.
constexpr uint32_t kErrorNone = 0;
constexpr uint32_t kErrorAlreadyExists = 183;
constexpr uint32_t kErrorIoIncomplete = 996;
constexpr uint32_t kErrorIoPending = 997;
constexpr uint32_t kWaitTimeout = 258;
constexpr uint32_t kWaitFailed = 0xFFFFFFFF;
constexpr uint32_t kInfinite = 0xFFFFFFFF;

// The calling thread's last error (0 while a deferred call runs).
uint32_t LastError(guest::Guest& g);
void SetLastError(guest::Guest& g, uint32_t error);
// The last error made from a kernel status.
void SetLastErrorFromStatus(guest::Guest& g, uint32_t status);

// WaitForSingleObjectEx: WAIT_OBJECT_0, WAIT_TIMEOUT, WAIT_IO_COMPLETION, or
// WAIT_FAILED with the last error set. `milliseconds` kInfinite for no limit.
uint32_t WaitForObject(guest::Guest& g, uint32_t handle, uint32_t milliseconds,
                       uint32_t alertable);
// SleepEx: 0, or WAIT_IO_COMPLETION when a queued call ran.
uint32_t Sleep(guest::Guest& g, uint32_t milliseconds, uint32_t alertable);

// SetEvent and ResetEvent: 1, or 0 with the last error set.
uint32_t SetEvent(guest::Guest& g, uint32_t handle);
uint32_t ResetEvent(guest::Guest& g, uint32_t handle);
// CreateEvent: the handle, or 0 with the last error set.
uint32_t CreateEvent(guest::Guest& g, uint32_t manual_reset, uint32_t initial_state, uint32_t name);

// GetOverlappedResult (a file's) and XGetOverlappedResult (the system's),
// and XGetOverlappedExtendedError.
uint32_t GetOverlappedResult(guest::Guest& g, uint32_t file, files::FileOverlapped* overlapped,
                             u32_be* bytes, uint32_t wait);
uint32_t GetSystemOverlappedResult(guest::Guest& g, OverlappedRecord* overlapped, u32_be* result,
                                   uint32_t wait);
uint32_t SystemOverlappedExtendedError(guest::Guest& g, OverlappedRecord* overlapped);

// CreateThread (`processor` kAnyProcessor for any), ResumeThread,
// SetThreadPriority, XSetThreadProcessor, GetCurrentThreadId.
uint32_t CreateThread(guest::Guest& g, uint32_t stack_size, uint32_t start, uint32_t parameter,
                      uint32_t creation_flags, uint32_t processor, uint32_t thread_id_out);
uint32_t ResumeThread(guest::Guest& g, uint32_t handle);
uint32_t SetThreadPriority(guest::Guest& g, uint32_t handle, int32_t priority);
uint32_t SetThreadProcessor(guest::Guest& g, uint32_t handle, uint32_t processor);
uint32_t CurrentThreadId(guest::Guest& g);

// XRegisterThreadNotifyRoutine (`add` 0 to remove) and
// SetUnhandledExceptionFilter (the previous filter back).
void RegisterThreadNotifyRoutine(guest::Guest& g, ThreadNotifyRecord* record, uint32_t add);
uint32_t SetUnhandledExceptionFilter(uint32_t filter);

// The thread notify routines, with 1 as a thread starts and 0 as it ends.
void CallThreadNotifyRoutines(guest::Guest& g, uint32_t starting);

// UnhandledExceptionFilter: -1 to run the handler, 0 to go on searching.
int32_t FilterUnhandledException(guest::Guest& g, uint32_t exception_pointers);

}  // namespace threads

// The kernel calls under the system library (threads_system.cpp). Each
// takes and gives what the kernel does: guest addresses for its records,
// a status (negative on failure).
namespace kernel {

constexpr bool Failed(uint32_t status) { return int32_t(status) < 0; }

constexpr uint32_t kStatusPending = 0x103;
constexpr uint32_t kStatusAlerted = 0x101;
constexpr uint32_t kStatusUserApc = 0xC0;
constexpr uint32_t kStatusObjectNameExists = 0x40000000;
constexpr uint32_t kStatusNotImplemented = 0xC0000002;
constexpr uint32_t kStatusInvalidParameter = 0xC000000D;

// Waits and delays are made by the caller's thread in user mode.
constexpr uint32_t kUserMode = 1;

// The import slot of the kernel's debug monitor data: its first word points
// at the monitor's record (0 with no monitor), whose +24 is its routine.
constexpr uint32_t kDebugMonitorSlot = 0x820007E0;
constexpr uint32_t kDebugMonitorRoutine = 24;
// The same of the graphics monitor, whose first word's first word is its routine.
constexpr uint32_t kGraphicsMonitorSlot = 0x820007A4;
// The routine the graphics notifications go to: the graphics monitor's, or
// else the debug monitor's; 0 for none.
uint32_t GraphicsMonitorRoutine();

// The calling thread's processor block.
ProcessorBlock* CurrentProcessor(guest::Guest& g);
// The return address the kernel's answers log for a call from SBX's code:
// the guest caller's (lr).
uint32_t Caller(guest::Guest& g);

// Xbox kernel: RtlNtStatusToDosError.
uint32_t StatusToError(guest::Guest& g, uint32_t status);

// Xbox kernel: NtCreateEvent (type 0 notification, 1 synchronization).
uint32_t CreateEvent(guest::Guest& g, uint32_t handle_out, uint32_t attributes, uint32_t type,
                     uint32_t initial);
// Xbox kernel: NtSetEvent, NtClearEvent.
uint32_t SetEvent(guest::Guest& g, uint32_t handle, uint32_t previous_out);
uint32_t ClearEvent(guest::Guest& g, uint32_t handle);
// Xbox kernel: NtWaitForSingleObjectEx (timeout a 64-bit count of 100 ns
// steps, negative for relative; 0 for none).
uint32_t WaitForObject(guest::Guest& g, uint32_t handle, uint32_t mode, uint32_t alertable,
                       uint32_t timeout);
// Xbox kernel: KeDelayExecutionThread.
uint32_t Delay(guest::Guest& g, uint32_t mode, uint32_t alertable, uint32_t interval);
// Xbox kernel: NtClose.
uint32_t CloseHandle(guest::Guest& g, uint32_t handle);
// Xbox kernel: NtDuplicateObject.
uint32_t DuplicateHandle(guest::Guest& g, uint32_t handle, uint32_t handle_out,
                         uint32_t options);

// Xbox kernel: ExCreateThread.
uint32_t CreateThread(guest::Guest& g, uint32_t handle_out, uint32_t stack_size,
                      uint32_t thread_id_out, uint32_t startup, uint32_t start,
                      uint32_t parameter, uint32_t flags);
// Xbox kernel: ExTerminateThread (doesn't return).
void ExitThread(guest::Guest& g, uint32_t exit_code);
// Xbox kernel: NtSuspendThread, NtResumeThread.
uint32_t SuspendThread(guest::Guest& g, uint32_t handle, uint32_t count_out);
uint32_t ResumeThread(guest::Guest& g, uint32_t handle, uint32_t count_out);
// Xbox kernel: ObReferenceObjectByHandle with the thread object type, and
// ObDereferenceObject.
uint32_t ReferenceThread(guest::Guest& g, uint32_t handle, uint32_t object_out);
void Dereference(guest::Guest& g, uint32_t object);
// Xbox kernel: KeSetBasePriorityThread, KeSetAffinityThread.
uint32_t SetBasePriority(guest::Guest& g, uint32_t thread, int32_t increment);
uint32_t SetAffinity(guest::Guest& g, uint32_t thread, uint32_t affinity,
                     uint32_t previous_out);

// Xbox kernel: RtlEnterCriticalSection, RtlLeaveCriticalSection.
void EnterCriticalSection(guest::Guest& g, uint32_t section);
void LeaveCriticalSection(guest::Guest& g, uint32_t section);

// Xbox kernel: RtlRaiseException.
void RaiseException(guest::Guest& g, uint32_t record);
// Xbox kernel: DbgBreakPoint.
void BreakIntoDebugger(guest::Guest& g);

// Xbox kernel: RtlInitAnsiString, RtlInitUnicodeString,
// RtlUnicodeStringToAnsiString (allocating), RtlFreeAnsiString.
void InitString(guest::Guest& g, uint32_t string, uint32_t text);
void InitWideString(guest::Guest& g, uint32_t string, uint32_t text);
uint32_t WideStringToString(guest::Guest& g, uint32_t string, uint32_t wide, uint32_t allocate);
void FreeString(guest::Guest& g, uint32_t string);
// Xbox kernel: RtlMultiByteToUnicodeN, RtlUnicodeToMultiByteN.
uint32_t MultiByteToWide(guest::Guest& g, uint32_t wide, uint32_t wide_bytes,
                         uint32_t written_out, uint32_t text, uint32_t text_bytes);
uint32_t WideToMultiByte(guest::Guest& g, uint32_t text, uint32_t text_bytes,
                         uint32_t written_out, uint32_t wide, uint32_t wide_bytes);
// Xbox kernel: _vswprintf.
uint32_t FormatWide(guest::Guest& g, uint32_t buffer, uint32_t format, uint32_t arguments);

// Xbox kernel: MmQueryStatistics.
uint32_t QueryMemoryStatistics(guest::Guest& g, uint32_t statistics);
// Xbox kernel: KeQuerySystemTime, KeQueryPerformanceFrequency.
void QuerySystemTime(guest::Guest& g, uint32_t time_out);
uint64_t PerformanceFrequency(guest::Guest& g);
// The processor's time base (what the console's mftb reads).
uint64_t TimeBase();
// Xbox kernel: RtlTimeToTimeFields, RtlTimeFieldsToTime (0 when the fields
// make no time).
void TimeToFields(guest::Guest& g, uint32_t time, uint32_t fields_out);
uint32_t FieldsToTime(guest::Guest& g, uint32_t fields, uint32_t time_out);
// Xbox kernel: ExGetXConfigSetting.
uint32_t GetConfigSetting(guest::Guest& g, uint32_t category, uint32_t setting, uint32_t buffer,
                          uint32_t buffer_size, uint32_t size_out);

}  // namespace kernel
}  // namespace game
