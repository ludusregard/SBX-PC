// SBX's answers to the kernel's imports (docs/native-code.md "The kernel's
// imports").
//
// The game's native code (the system library's wrappers, the graphics and
// audio libraries) calls these plain functions for every import it uses:
// - time, the Rtl string and time helpers, status to error codes, the console
//   settings, memory statistics, DbgPrint and the sprintf family (helpers.cpp,
//   format.cpp);
// - critical sections, events and semaphores in guest memory, spin locks and
//   the interrupt level, waits on those, delays (sync.cpp);
// - the thread local slots (tls.cpp);
// - every thread the game makes, its handles, queued calls, suspension,
//   priority and processor, waits on threads, and the handle calls on them
//   (threads.cpp, thread_imports.cpp);
// - one handle table for every kernel object the game makes (threads, events,
//   timers), the handle calls on all of them, and the system calls: the
//   content and enumeration calls the game can reach (handles.cpp,
//   event_imports.cpp, system_imports.cpp);
// - the game's memory (guest/memory.h): the image from the image map, the
//   kernel's variables, records and blocks, every thread's stack and base, and
//   the memory calls (virtual and physical pages, their queries, the image
//   header's fields: memory_imports.cpp), made before the game starts
//   (title.cpp).

#pragma once

#include "guest.h"

#include <cstdint>
#include <initializer_list>

namespace game {
struct ProcessorBlock;
}  // namespace game

namespace guest::kernel {

namespace format {
class Arguments;
}  // namespace format

// An import called on an object or from a thread SBX doesn't hold (none in
// play): logs it with its caller (the call's return address) and stops the
// game.
[[noreturn]] void Unanswered(const char* import, uint32_t caller);

// --- The answers ---
//
// They take and give what the import does: guest addresses for records and
// out words (0 for none), a status or the import's value. `processor` is the calling thread's
// processor block; `caller` is the return address an import that can stop
// the game logs (an SBX caller passes its own guest caller's). The waits,
// events, spin locks and critical sections by address are in sync.h.

// Threads (thread_imports.cpp). ExCreateThread: the handle (or with flag 0x80
// the object) and the id at their out words.
uint32_t CreateThread(uint8_t* base, uint32_t handle_out, uint32_t stack_size,
                      uint32_t thread_id_out, uint32_t startup, uint32_t start, uint32_t context,
                      uint32_t flags);
// ExTerminateThread: on one of SBX's threads; doesn't return.
[[noreturn]] void ExitThread(uint32_t exit_code, uint32_t caller);
// NtResumeThread, NtSuspendThread (by handle: the count before at count_out;
// a thread that has ended isn't suspended), KeResumeThread (by object).
uint32_t ResumeThreadByHandle(uint32_t handle, uint32_t count_out, uint32_t caller);
uint32_t SuspendThreadByHandle(uint32_t handle, uint32_t count_out, uint32_t caller);
uint32_t ResumeThreadObject(uint32_t object, uint32_t caller);
// KeSetBasePriorityThread: the priority before. KeSetAffinityThread: a
// status, the processor's bit before at previous_out.
uint32_t SetThreadBasePriority(uint32_t object, int32_t increment, uint32_t caller);
uint32_t SetThreadAffinity(uint32_t object, uint32_t affinity, uint32_t previous_out,
                           uint32_t caller);
// KeGetCurrentProcessType: the running thread's process type, or the
// processor's while a deferred call runs.
uint32_t CurrentProcessType(const game::ProcessorBlock* processor);
// KeEnterCriticalRegion / KeLeaveCriticalRegion: the running thread's count
// of disabled queued calls, down and up (wrapping).
void EnterCriticalRegion(game::ProcessorBlock* processor);
void LeaveCriticalRegion(game::ProcessorBlock* processor);
// ExRegisterTitleTerminateNotification: the record (routine, priority) added
// or removed.
void RegisterTitleTerminateNotification(uint32_t registration, bool add);
// KiApcNormalRoutineNop: nothing; 0.
uint32_t NoOperation();
// XamLoaderTerminateTitle: ends the program; on one of SBX's threads that
// thread ends too (doesn't return), on any other it returns.
void TerminateTitle(uint32_t caller);

// Handles on every object in SBX's table (thread_imports.cpp). A handle the
// table doesn't hold gets the answer for a dead handle; the current thread's
// pseudo handle on a thread SBX didn't make stops the game.
// NtClose; ObReferenceObjectByHandle (type 0 for any; the object at
// object_out, one more reference); ObDereferenceObject (0); NtDuplicateObject
// (the new handle at new_handle_out, -1 for none; options 1 closes the
// source).
uint32_t CloseHandle(uint32_t handle, uint32_t caller);
uint32_t ReferenceObjectByHandle(uint32_t handle, uint32_t type, uint32_t object_out,
                                 uint32_t caller);
uint32_t DereferenceObject(uint32_t object, uint32_t caller);
uint32_t DuplicateHandle(uint32_t handle, uint32_t new_handle_out, uint32_t options,
                         uint32_t caller);
// NtWaitForSingleObjectEx: the timeout at timeout_address (0 for none).
uint32_t WaitForHandle(uint32_t handle, uint32_t alertable, uint32_t timeout_address,
                       uint32_t caller);

// Events and timers by handle (event_imports.cpp). NtCreateEvent (type 0
// notification, else synchronization), NtSetEvent (1 at previous_out),
// NtClearEvent, NtCreateTimer (type 0 notification, 1 synchronization),
// NtSetTimerEx (the due time at due_time_address), NtCancelTimer (0 at
// state_out).
uint32_t CreateEventHandle(uint32_t handle_out, uint32_t attributes, uint32_t type,
                           uint32_t initial);
uint32_t SetEventByHandle(uint32_t handle, uint32_t previous_out);
uint32_t ClearEventByHandle(uint32_t handle);
uint32_t CreateTimerHandle(uint32_t handle_out, uint32_t attributes, uint32_t type,
                           uint32_t caller);
uint32_t SetTimerByHandle(uint32_t handle, uint32_t due_time_address, uint32_t routine,
                          uint32_t argument, uint32_t resume, uint32_t period_ms,
                          uint32_t caller);
uint32_t CancelTimerByHandle(uint32_t handle, uint32_t state_out);

// Thread local slots (tls.cpp). KeTlsAlloc: the lowest free slot, cleared in
// the calling thread, or TLS_OUT_OF_INDEXES. KeTlsFree: cleared in every
// thread and freed; 1, or 0 for TLS_OUT_OF_INDEXES. KeTlsGetValue: the
// calling thread's slot, 0 past the end. KeTlsSetValue: 1, or 0 past the end.
uint32_t AllocateThreadSlot(game::ProcessorBlock* processor);
uint32_t FreeThreadSlot(game::ProcessorBlock* processor, uint32_t slot);
uint32_t ThreadSlotValue(game::ProcessorBlock* processor, uint32_t slot);
uint32_t SetThreadSlotValue(game::ProcessorBlock* processor, uint32_t slot, uint32_t value);

// Time, strings, status codes, settings, statistics, printf (helpers.cpp).
// KeQuerySystemTime: the time at time_out when given. RtlTimeToTimeFields,
// RtlTimeFieldsToTime (1, or 0 when the fields make no date).
void QuerySystemTime(uint32_t time_out);
void TimeToFields(uint32_t time, uint32_t fields_out);
uint32_t FieldsToTime(uint32_t fields, uint32_t time_out);
// RtlInitAnsiString, RtlInitUnicodeString, RtlUnicodeStringToAnsiString (in a
// new kernel block with `allocate`), RtlFreeAnsiString.
void InitString(uint32_t string, uint32_t text);
void InitWideString(uint32_t string, uint32_t text);
uint32_t WideStringToString(uint32_t string, uint32_t wide, uint32_t allocate);
void FreeString(uint32_t string);
// RtlMultiByteToUnicodeN, RtlUnicodeToMultiByteN: the bytes written at
// written_out when given; 0.
uint32_t MultiByteToWide(uint32_t wide, uint32_t wide_bytes, uint32_t written_out, uint32_t text,
                         uint32_t text_bytes);
uint32_t WideToMultiByte(uint32_t text, uint32_t text_bytes, uint32_t written_out, uint32_t wide,
                         uint32_t wide_bytes);
// RtlNtStatusToDosError.
uint32_t StatusToError(uint32_t status);
// ExGetXConfigSetting: the setting into `buffer`, its size at size_out when
// given.
uint32_t GetConfigSetting(uint16_t category, uint16_t setting, uint32_t buffer,
                          uint16_t buffer_size, uint32_t size_out);
// MmQueryStatistics.
uint32_t QueryMemoryStatistics(uint32_t statistics);
// sprintf, _vsnprintf, vswprintf (16-bit text): the characters, or -1.
int32_t PrintToBuffer(uint32_t buffer, uint32_t format_text, format::Arguments& arguments);
int32_t PrintToBufferLimited(uint32_t buffer, int32_t size, uint32_t format_text,
                             format::Arguments& arguments);
int32_t PrintWideToBuffer(uint32_t buffer, uint32_t format_text, format::Arguments& arguments);
// DbgPrint: the text to SBX's log. The second takes the values from native
// code.
void DebugPrint(uint32_t format_text, format::Arguments& arguments);
void DebugPrint(uint32_t format_text, std::initializer_list<uint64_t> values = {});

// More helpers (helper_imports.cpp). RtlCompareMemoryUlong: how many whole
// words are `pattern` (0 when unaligned). RtlFillMemoryUlong: `pattern` into
// each whole word.
uint32_t CompareMemoryWords(uint32_t source, uint32_t length, uint32_t pattern);
void FillMemoryWords(uint32_t destination, uint32_t length, uint32_t pattern);
// RtlRaiseException: a thread's name is logged and the call returns; any
// other exception has no handler here and stops the game.
void RaiseException(uint32_t record, uint32_t caller);
// DbgBreakPoint, KeBugCheckEx / KeBugCheck: logged; the game stops.
[[noreturn]] void BreakIntoDebugger(uint32_t caller);
[[noreturn]] void BugCheck(uint32_t code, uint32_t parameter1, uint32_t parameter2,
                           uint32_t parameter3, uint32_t parameter4, uint32_t caller);
// HalReturnToFirmware: the process ends.
[[noreturn]] void ReturnToFirmware(uint32_t routine, uint32_t caller);
// XGetLanguage: the console language of SBX's language setting.
uint32_t ConsoleLanguage();

// Memory (memory_imports.cpp). NtAllocateVirtualMemory, NtFreeVirtualMemory
// (base and size in and out at their words), NtQueryVirtualMemory,
// MmAllocatePhysicalMemoryEx (the address, 0 when there's no room),
// MmFreePhysicalMemory, MmGetPhysicalAddress, MmQueryAddressProtect,
// MmQueryAllocationSize, RtlImageXexHeaderField (0 when the field isn't
// there), KeLockL2 (0) and KeUnlockL2 (nothing: the host's caches need no
// lock).
uint32_t AllocateVirtualMemory(uint32_t base_out, uint32_t size_out, uint32_t type,
                               uint32_t protect_bits);
uint32_t FreeVirtualMemory(uint32_t base_in_out, uint32_t size_in_out, uint32_t type);
uint32_t QueryVirtualMemory(uint32_t address, uint32_t information, uint32_t region_type);
uint32_t AllocatePhysicalMemory(uint32_t size, uint32_t protect_bits, uint32_t lowest,
                                uint32_t highest, uint32_t alignment);
void FreePhysicalMemory(uint32_t address);
uint32_t PhysicalAddress(uint32_t address);
uint32_t AddressProtect(uint32_t address);
uint32_t AllocationSize(uint32_t address);
uint32_t ImageHeaderField(uint32_t header, uint32_t key);
uint32_t LockCache();
void UnlockCache();

// System calls (system_imports.cpp). XamEnumerate: no enumerator is open
// (ERROR_INVALID_HANDLE). XamContentClose: no package is open
// (ERROR_FILE_NOT_FOUND, completed at once on the request when given).
// XMsgCancelIORequest: waits on the request's event when asked; 0.
uint32_t EnumerateItems(uint32_t handle, uint32_t flags, uint32_t buffer, uint32_t buffer_size,
                        uint32_t items_out, uint32_t request);
uint32_t CloseContent(uint32_t root_name, uint32_t request, uint32_t caller);
uint32_t CancelRequest(uint32_t request, uint32_t wait);

}  // namespace guest::kernel
