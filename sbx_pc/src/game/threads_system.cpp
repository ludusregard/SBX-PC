// The system library's use of the SDK's kernel: threads, sync objects and
// their handles, the clocks and the kernel's string and time helpers stay
// the SDK's until the cut (docs/native-code.md, "The SDK under the game").
// Every call takes and gives what the kernel import does.

#include "game/threads.h"

#include <rex/chrono/clock.h>

namespace game::kernel {

using guest::At;
using guest::Guest;
using guest::u32_be;

namespace {

// The loader fills the import slot of the kernel's thread object type.
constexpr uint32_t kThreadObjectTypeSlot = 0x820007EC;

}  // namespace

// Each thread's code holds its processor block in r13.
ProcessorBlock* CurrentProcessor(Guest& g) { return At<ProcessorBlock>(g.ctx.r13.u32); }

uint32_t GraphicsMonitorRoutine() {
  const uint32_t graphics = *At<u32_be>(*At<u32_be>(kGraphicsMonitorSlot));
  if (graphics != 0) {
    return *At<u32_be>(graphics);
  }
  const uint32_t debug = *At<u32_be>(*At<u32_be>(kDebugMonitorSlot));
  return debug != 0 ? uint32_t(*At<u32_be>(debug + kDebugMonitorRoutine)) : 0;
}

uint32_t StatusToError(Guest& g, uint32_t status) {
  return g.Call(__imp__RtlNtStatusToDosError, status);
}

uint32_t CreateEvent(Guest& g, uint32_t handle_out, uint32_t attributes, uint32_t type,
                     uint32_t initial) {
  return g.Call(__imp__NtCreateEvent, handle_out, attributes, type, initial);
}

uint32_t SetEvent(Guest& g, uint32_t handle, uint32_t previous_out) {
  return g.Call(__imp__NtSetEvent, handle, previous_out);
}

uint32_t ClearEvent(Guest& g, uint32_t handle) { return g.Call(__imp__NtClearEvent, handle); }

uint32_t WaitForObject(Guest& g, uint32_t handle, uint32_t mode, uint32_t alertable,
                       uint32_t timeout) {
  return g.Call(__imp__NtWaitForSingleObjectEx, handle, mode, alertable, timeout);
}

uint32_t Delay(Guest& g, uint32_t mode, uint32_t alertable, uint32_t interval) {
  return g.Call(__imp__KeDelayExecutionThread, mode, alertable, interval);
}

uint32_t CloseHandle(Guest& g, uint32_t handle) { return g.Call(__imp__NtClose, handle); }

uint32_t DuplicateHandle(Guest& g, uint32_t handle, uint32_t handle_out, uint32_t options) {
  return g.Call(__imp__NtDuplicateObject, handle, handle_out, options);
}

uint32_t CreateThread(Guest& g, uint32_t handle_out, uint32_t stack_size, uint32_t thread_id_out,
                      uint32_t startup, uint32_t start, uint32_t parameter, uint32_t flags) {
  return g.Call(__imp__ExCreateThread, handle_out, stack_size, thread_id_out, startup, start,
                parameter, flags);
}

void ExitThread(Guest& g, uint32_t exit_code) { g.Call(__imp__ExTerminateThread, exit_code); }

uint32_t SuspendThread(Guest& g, uint32_t handle, uint32_t count_out) {
  return g.Call(__imp__NtSuspendThread, handle, count_out);
}

uint32_t ResumeThread(Guest& g, uint32_t handle, uint32_t count_out) {
  return g.Call(__imp__NtResumeThread, handle, count_out);
}

uint32_t ReferenceThread(Guest& g, uint32_t handle, uint32_t object_out) {
  const uint32_t thread_type = *At<u32_be>(kThreadObjectTypeSlot);
  return g.Call(__imp__ObReferenceObjectByHandle, handle, thread_type, object_out);
}

void Dereference(Guest& g, uint32_t object) { g.Call(__imp__ObDereferenceObject, object); }

uint32_t SetBasePriority(Guest& g, uint32_t thread, int32_t increment) {
  return g.Call(__imp__KeSetBasePriorityThread, thread, increment);
}

uint32_t SetAffinity(Guest& g, uint32_t thread, uint32_t affinity, uint32_t previous_out) {
  return g.Call(__imp__KeSetAffinityThread, thread, affinity, previous_out);
}

void EnterCriticalSection(Guest& g, uint32_t section) {
  g.Call(__imp__RtlEnterCriticalSection, section);
}

void LeaveCriticalSection(Guest& g, uint32_t section) {
  g.Call(__imp__RtlLeaveCriticalSection, section);
}

void RaiseException(Guest& g, uint32_t record) { g.Call(__imp__RtlRaiseException, record); }

void BreakIntoDebugger(Guest& g) { g.Call(__imp__DbgBreakPoint); }

void InitString(Guest& g, uint32_t string, uint32_t text) {
  g.Call(__imp__RtlInitAnsiString, string, text);
}

void InitWideString(Guest& g, uint32_t string, uint32_t text) {
  g.Call(__imp__RtlInitUnicodeString, string, text);
}

uint32_t WideStringToString(Guest& g, uint32_t string, uint32_t wide, uint32_t allocate) {
  return g.Call(__imp__RtlUnicodeStringToAnsiString, string, wide, allocate);
}

void FreeString(Guest& g, uint32_t string) { g.Call(__imp__RtlFreeAnsiString, string); }

uint32_t MultiByteToWide(Guest& g, uint32_t wide, uint32_t wide_bytes, uint32_t written_out,
                         uint32_t text, uint32_t text_bytes) {
  return g.Call(__imp__RtlMultiByteToUnicodeN, wide, wide_bytes, written_out, text, text_bytes);
}

uint32_t WideToMultiByte(Guest& g, uint32_t text, uint32_t text_bytes, uint32_t written_out,
                         uint32_t wide, uint32_t wide_bytes) {
  return g.Call(__imp__RtlUnicodeToMultiByteN, text, text_bytes, written_out, wide, wide_bytes);
}

uint32_t FormatWide(Guest& g, uint32_t buffer, uint32_t format, uint32_t arguments) {
  return g.Call(__imp__vswprintf, buffer, format, arguments);
}

uint32_t QueryMemoryStatistics(Guest& g, uint32_t statistics) {
  return g.Call(__imp__MmQueryStatistics, statistics);
}

void QuerySystemTime(Guest& g, uint32_t time_out) { g.Call(__imp__KeQuerySystemTime, time_out); }

uint64_t PerformanceFrequency(Guest& g) {
  g.Call(__imp__KeQueryPerformanceFrequency);
  return g.ctx.r3.u64;
}

uint64_t TimeBase() { return rex::chrono::Clock::QueryGuestTickCount(); }

void TimeToFields(Guest& g, uint32_t time, uint32_t fields_out) {
  g.Call(__imp__RtlTimeToTimeFields, time, fields_out);
}

uint32_t FieldsToTime(Guest& g, uint32_t fields, uint32_t time_out) {
  return g.Call(__imp__RtlTimeFieldsToTime, fields, time_out);
}

uint32_t GetConfigSetting(Guest& g, uint32_t category, uint32_t setting, uint32_t buffer,
                          uint32_t buffer_size, uint32_t size_out) {
  return g.Call(__imp__ExGetXConfigSetting, category, setting, buffer, buffer_size, size_out);
}

}  // namespace game::kernel
