// SBX's kernel sync (--sbx_kernel_sync): critical sections, events and
// semaphores in guest memory, spin locks, the interrupt level, waits on those
// and delays.
//
// The guest words are the state, as on the console: an event's or
// semaphore's signal state is its header's, a critical section's count and
// owner are its own words, a spin lock's word holds its owner's processor
// block. The host side only puts waiters to sleep: one lock and one
// condition for every waitable object, so a wait on several is decided at
// once.
//
// What stays ReXGlue's in this group: every wait or call by handle on
// anything but SBX's threads (NtWaitForSingleObjectEx and the Nt*Event calls:
// ReXGlue's XAM and file calls complete requests by setting events through
// its handle table), waits on ReXGlue's own thread objects, and alertable
// waits and delays on threads ReXGlue made (queued calls are its per-thread
// queue there). With --sbx_kernel_threads on, SBX's thread objects are
// waitable here too (signalled when the thread ends), and alertable waits and
// delays on SBX's threads run their queued calls (threads.h). With
// --sbx_kernel_handles on, the events and timers the game makes by handle
// are SBX's (handles.h) and waited on here.

#pragma once

#include "guest.h"

#include <cstdint>
#include <mutex>

namespace guest::kernel {

// Every waitable object's signal state changes under this lock; waiters sleep
// on one condition and look again when woken.
std::mutex& DispatchLock();
// Wakes every waiter to look again: after a signal state changed under the
// lock, or a call was queued for a waiting thread.
void WakeWaiters();

// The answers for the guest objects at these addresses. `ctx` is the calling
// thread's (its processor block is in r13).

// KeWaitForSingleObject / KeWaitForMultipleObjects on SBX's objects:
// STATUS_WAIT_0 + the index satisfied (0 for all), or STATUS_TIMEOUT.
// `timeout` null for no limit; else 100 ns steps, negative relative.
// Alertable on one of SBX's threads: STATUS_USER_APC once its queued calls
// have run (pending at the start or queued meanwhile).
uint32_t WaitForObjects(const uint32_t* objects, uint32_t count, bool wait_any,
                        const int64_t* timeout, bool alertable = false);
// Whether an import's alertable wait on SBX's objects is alertable: on SBX's
// threads; on ReXGlue's the first is logged and the wait isn't (ReXGlue's
// queued calls are its own).
bool AlertableWait(const char* import, uint32_t alertable);
// Before ReXGlue's wait on one of its own objects (`alertable` the import's
// register): on SBX's threads ReXGlue can't run the queued calls, so those
// already queued run now (true: the answer is STATUS_USER_APC) or the wait
// goes to ReXGlue unalertable (the first is logged).
bool PrepareSdkWait(PPCRegister& alertable, const char* import);
// Whether the object is one SBX's waits serve (an event, a semaphore, one of
// SBX's threads, or with --sbx_kernel_handles a timer).
bool IsSyncObject(uint32_t object);

// KeSetEvent, KeResetEvent: 1, as ReXGlue's kernel gives (the console gives
// the previous state; no caller reads it).
uint32_t SetEvent(uint32_t event);
uint32_t ResetEvent(uint32_t event);

// KeInitializeSemaphore, KeReleaseSemaphore (the previous count; 0 and no
// change past the limit, logged once per semaphore with `caller`, the return
// address).
void InitializeSemaphore(uint32_t semaphore, int32_t count, int32_t limit);
uint32_t ReleaseSemaphore(uint32_t semaphore, int32_t adjustment, uint32_t caller = 0);

// KeRaiseIrqlToDpcLevel / KfLowerIrql: the previous level.
uint8_t RaiseInterruptLevel(const PPCContext& ctx, uint8_t level);
void LowerInterruptLevel(const PPCContext& ctx, uint8_t level);

// Spin locks: the word holds the owner's processor block address, 0 when free.
void AcquireSpinLock(const PPCContext& ctx, uint32_t lock);
bool TryToAcquireSpinLock(const PPCContext& ctx, uint32_t lock);
void ReleaseSpinLock(uint32_t lock);

// RtlInitializeCriticalSection, RtlEnterCriticalSection,
// RtlTryEnterCriticalSection, RtlLeaveCriticalSection.
void InitializeCriticalSection(uint32_t section);
void EnterCriticalSection(const PPCContext& ctx, uint32_t section);
bool TryToEnterCriticalSection(const PPCContext& ctx, uint32_t section);
void LeaveCriticalSection(const PPCContext& ctx, uint32_t section);

// KeDelayExecutionThread: STATUS_SUCCESS after the interval (100 ns steps,
// negative relative); 0 gives the processor up once. Alertable (only on one
// of SBX's threads): STATUS_USER_APC as soon as its queued calls have run.
uint32_t Delay(int64_t interval, bool alertable = false);

}  // namespace guest::kernel
