// The system library's use of the kernel: threads, sync objects and their
// handles, the clocks and the kernel's string and time helpers, as plain calls
// to SBX's answers (guest/kernel/imports.h, sync.h). Every call takes and
// gives what the kernel import does.

#include "game/threads.h"

#include "guest/kernel/clock.h"
#include "guest/kernel/format.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/sync.h"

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

uint32_t Caller(Guest& g) { return uint32_t(g.ctx.lr); }

uint32_t StatusToError(Guest&, uint32_t status) { return guest::kernel::StatusToError(status); }

uint32_t CreateEvent(Guest&, uint32_t handle_out, uint32_t attributes, uint32_t type,
                     uint32_t initial) {
  return guest::kernel::CreateEventHandle(handle_out, attributes, type, initial);
}

uint32_t SetEvent(Guest&, uint32_t handle, uint32_t previous_out) {
  return guest::kernel::SetEventByHandle(handle, previous_out);
}

uint32_t ClearEvent(Guest&, uint32_t handle) { return guest::kernel::ClearEventByHandle(handle); }

uint32_t WaitForObject(Guest& g, uint32_t handle, uint32_t mode, uint32_t alertable,
                       uint32_t timeout) {
  return guest::kernel::WaitForHandle(handle, alertable, timeout, Caller(g));
}

uint32_t Delay(Guest& g, uint32_t mode, uint32_t alertable, uint32_t interval) {
  return guest::kernel::DelayThread(alertable, interval, Caller(g));
}

uint32_t CloseHandle(Guest& g, uint32_t handle) {
  return guest::kernel::CloseHandle(handle, Caller(g));
}

uint32_t DuplicateHandle(Guest& g, uint32_t handle, uint32_t handle_out, uint32_t options) {
  return guest::kernel::DuplicateHandle(handle, handle_out, options, Caller(g));
}

uint32_t CreateThread(Guest& g, uint32_t handle_out, uint32_t stack_size, uint32_t thread_id_out,
                      uint32_t startup, uint32_t start, uint32_t parameter, uint32_t flags) {
  return guest::kernel::CreateThread(g.base, handle_out, stack_size, thread_id_out, startup, start,
                                     parameter, flags);
}

void ExitThread(Guest& g, uint32_t exit_code) { guest::kernel::ExitThread(exit_code, Caller(g)); }

uint32_t SuspendThread(Guest& g, uint32_t handle, uint32_t count_out) {
  return guest::kernel::SuspendThreadByHandle(handle, count_out, Caller(g));
}

uint32_t ResumeThread(Guest& g, uint32_t handle, uint32_t count_out) {
  return guest::kernel::ResumeThreadByHandle(handle, count_out, Caller(g));
}

uint32_t ReferenceThread(Guest& g, uint32_t handle, uint32_t object_out) {
  const uint32_t thread_type = *At<u32_be>(kThreadObjectTypeSlot);
  return guest::kernel::ReferenceObjectByHandle(handle, thread_type, object_out, Caller(g));
}

void Dereference(Guest& g, uint32_t object) { guest::kernel::DereferenceObject(object, Caller(g)); }

uint32_t SetBasePriority(Guest& g, uint32_t thread, int32_t increment) {
  return guest::kernel::SetThreadBasePriority(thread, increment, Caller(g));
}

uint32_t SetAffinity(Guest& g, uint32_t thread, uint32_t affinity, uint32_t previous_out) {
  return guest::kernel::SetThreadAffinity(thread, affinity, previous_out, Caller(g));
}

void EnterCriticalSection(Guest& g, uint32_t section) {
  guest::kernel::EnterCriticalSection(CurrentProcessor(g), section);
}

void LeaveCriticalSection(Guest&, uint32_t section) {
  guest::kernel::LeaveCriticalSection(section);
}

void RaiseException(Guest& g, uint32_t record) {
  guest::kernel::RaiseException(record, Caller(g));
}

void BreakIntoDebugger(Guest& g) { guest::kernel::BreakIntoDebugger(Caller(g)); }

void InitString(Guest&, uint32_t string, uint32_t text) {
  guest::kernel::InitString(string, text);
}

void InitWideString(Guest&, uint32_t string, uint32_t text) {
  guest::kernel::InitWideString(string, text);
}

uint32_t WideStringToString(Guest&, uint32_t string, uint32_t wide, uint32_t allocate) {
  return guest::kernel::WideStringToString(string, wide, allocate);
}

void FreeString(Guest&, uint32_t string) { guest::kernel::FreeString(string); }

uint32_t MultiByteToWide(Guest&, uint32_t wide, uint32_t wide_bytes, uint32_t written_out,
                         uint32_t text, uint32_t text_bytes) {
  return guest::kernel::MultiByteToWide(wide, wide_bytes, written_out, text, text_bytes);
}

uint32_t WideToMultiByte(Guest&, uint32_t text, uint32_t text_bytes, uint32_t written_out,
                         uint32_t wide, uint32_t wide_bytes) {
  return guest::kernel::WideToMultiByte(text, text_bytes, written_out, wide, wide_bytes);
}

uint32_t FormatWide(Guest&, uint32_t buffer, uint32_t format, uint32_t arguments) {
  guest::kernel::format::Arguments list = guest::kernel::format::Arguments::List(arguments);
  return uint32_t(guest::kernel::PrintWideToBuffer(buffer, format, list));
}

uint32_t QueryMemoryStatistics(Guest&, uint32_t statistics) {
  return guest::kernel::QueryMemoryStatistics(statistics);
}

void QuerySystemTime(Guest&, uint32_t time_out) { guest::kernel::QuerySystemTime(time_out); }

uint64_t PerformanceFrequency(Guest&) { return guest::kernel::clock::kTimeBaseFrequency; }

uint64_t TimeBase() { return guest::kernel::clock::TimeBase(); }

void TimeToFields(Guest&, uint32_t time, uint32_t fields_out) {
  guest::kernel::TimeToFields(time, fields_out);
}

uint32_t FieldsToTime(Guest&, uint32_t fields, uint32_t time_out) {
  return guest::kernel::FieldsToTime(fields, time_out);
}

uint32_t GetConfigSetting(Guest&, uint32_t category, uint32_t setting, uint32_t buffer,
                          uint32_t buffer_size, uint32_t size_out) {
  return guest::kernel::GetConfigSetting(uint16_t(category), uint16_t(setting), buffer,
                                         uint16_t(buffer_size), size_out);
}

}  // namespace game::kernel
