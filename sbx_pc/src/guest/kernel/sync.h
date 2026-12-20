// SBX's kernel sync: critical sections, events and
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
// SBX's thread objects are waitable here too (signalled when the thread
// ends), and alertable waits and delays on SBX's threads run their queued
// calls (threads.h). The events and timers the game makes by handle are SBX's
// (handles.h) and waited on here.

#pragma once

#include "guest.h"

#include <cstdint>
#include <mutex>

namespace game {
struct ProcessorBlock;
}  // namespace game

namespace guest::kernel {

// Every waitable object's signal state changes under this lock; waiters sleep
// on one condition and look again when woken.
std::mutex& DispatchLock();
// Wakes every waiter to look again: after a signal state changed under the
// lock, or a call was queued for a waiting thread.
void WakeWaiters();

// The answers for the guest objects at these addresses. `processor` is the
// calling thread's processor block (its r13).

// The interrupt level spin locks raise to.
constexpr uint8_t kDispatchLevel = 2;

// KeWaitForSingleObject / KeWaitForMultipleObjects on SBX's objects:
// STATUS_WAIT_0 + the index satisfied (0 for all), or STATUS_TIMEOUT.
// `timeout` null for no limit; else 100 ns steps, negative relative.
// Alertable on one of SBX's threads: STATUS_USER_APC once its queued calls
// have run (pending at the start or queued meanwhile).
uint32_t WaitForObjects(const uint32_t* objects, uint32_t count, bool wait_any,
                        const int64_t* timeout, bool alertable = false);
// Whether an import's alertable wait on SBX's objects is alertable: on SBX's
// threads; on any other the first is logged and the wait isn't (it has no
// queued calls).
bool AlertableWait(const char* import, uint32_t alertable);
// Whether the object is one SBX's waits serve (an event, a semaphore, one of
// SBX's threads, or a timer).
bool IsSyncObject(uint32_t object);

// The imports' waits: KeWaitForSingleObject on one object, and
// KeWaitForMultipleObjects on the `count` objects listed at `objects` (any
// or all); the timeout at `timeout_address` (0 for none). An object SBX
// doesn't serve stops the game; `caller` is the return address for that log.
uint32_t WaitForObject(uint32_t object, uint32_t alertable, uint32_t timeout_address,
                       uint32_t caller);
uint32_t WaitForObjectList(uint32_t count, uint32_t objects, bool wait_any, uint32_t alertable,
                           uint32_t timeout_address, uint32_t caller);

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
uint8_t RaiseInterruptLevel(game::ProcessorBlock* processor, uint8_t level);
void LowerInterruptLevel(game::ProcessorBlock* processor, uint8_t level);

// Spin locks: the word holds the owner's processor block address, 0 when free.
void AcquireSpinLock(game::ProcessorBlock* processor, uint32_t lock);
bool TryToAcquireSpinLock(game::ProcessorBlock* processor, uint32_t lock);
void ReleaseSpinLock(uint32_t lock);
// KfAcquireSpinLock: raises to the dispatch level and takes the lock; the
// previous level. KfReleaseSpinLock: frees it and goes back to that level.
uint8_t AcquireSpinLockAtDispatchLevel(game::ProcessorBlock* processor, uint32_t lock);
void ReleaseSpinLockToLevel(game::ProcessorBlock* processor, uint32_t lock,
                            uint32_t previous_level);

// RtlInitializeCriticalSection, RtlEnterCriticalSection,
// RtlTryEnterCriticalSection, RtlLeaveCriticalSection.
void InitializeCriticalSection(uint32_t section);
void EnterCriticalSection(game::ProcessorBlock* processor, uint32_t section);
bool TryToEnterCriticalSection(game::ProcessorBlock* processor, uint32_t section);
void LeaveCriticalSection(uint32_t section);

// KeDelayExecutionThread: STATUS_SUCCESS after the interval (100 ns steps,
// negative relative); 0 gives the processor up once. Alertable (only on one
// of SBX's threads): STATUS_USER_APC as soon as its queued calls have run.
uint32_t Delay(int64_t interval, bool alertable = false);
// The import: the interval at `interval_address`; an alertable delay from a
// thread SBX didn't make stops the game (`caller` for the log).
uint32_t DelayThread(uint32_t alertable, uint32_t interval_address, uint32_t caller);

}  // namespace guest::kernel
