// SBX's kernel sync (--sbx_kernel_sync, sync.h).

#include "guest/kernel/sync.h"

#include "base/log.h"
#include "guest/kernel/clock.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/objects.h"
#include "guest/kernel/threads.h"

#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <vector>

namespace guest::kernel {

namespace {

// The interrupt level spin locks raise to.
constexpr uint8_t kDispatchLevel = 2;

std::condition_variable& Signalled() {
  static std::condition_variable signalled;
  return signalled;
}

// Adds to a critical section's count atomically; gives the new value.
int32_t AtomicAdd(int32_t& count, int32_t delta) {
  return std::atomic_ref<int32_t>(count).fetch_add(delta) + delta;
}

// Replaces a critical section's count of `expected` with `desired`, atomically.
bool AtomicReplace(int32_t& count, int32_t expected, int32_t desired) {
  return std::atomic_ref<int32_t>(count).compare_exchange_strong(expected, desired);
}

bool IsSignalled(const DispatcherHeader& header) {
  switch (header.type) {
    case kNotificationEvent:
    case kSynchronizationEvent:
    case kThreadObject:
    case kNotificationTimer:
    case kSynchronizationTimer: return header.signal_state != 0;
    case kSemaphoreObject: return header.signal_state > 0;
    default: return false;
  }
}

// The calling thread, when it's one of SBX's and the wait is alertable.
threads::Thread* AlertableSelf(bool alertable) {
  return alertable ? threads::Current() : nullptr;
}

// Whether an alertable wait ends for queued calls: they run, outside the lock.
bool RunQueuedCalls(threads::Thread* self, std::unique_lock<std::mutex>& lock) {
  if (self == nullptr || !threads::HasUserCalls(*self)) {
    return false;
  }
  lock.unlock();
  threads::RunUserCalls(*self);
  return true;
}

// What a satisfied wait takes: an auto-reset event or timer resets, a
// semaphore's count goes down by one.
void Satisfy(DispatcherHeader& header) {
  if (header.type == kSynchronizationEvent || header.type == kSynchronizationTimer) {
    header.signal_state = 0;
  } else if (header.type == kSemaphoreObject) {
    header.signal_state -= 1;
  }
}

// A critical section's waiters: its header is an auto-reset event, whatever
// its type byte says.
void WaitForSectionEvent(DispatcherHeader& event) {
  std::unique_lock lock(DispatchLock());
  Signalled().wait(lock, [&] { return event.signal_state != 0; });
  event.signal_state = 0;
}

}  // namespace

std::mutex& DispatchLock() {
  static std::mutex lock;
  return lock;
}

void WakeWaiters() {
  // Taking the lock first: a waiter that looked before the change is asleep by now.
  { std::lock_guard lock(DispatchLock()); }
  Signalled().notify_all();
}

bool IsSyncObject(uint32_t object) {
  switch (At<DispatcherHeader>(object)->type) {
    case kNotificationEvent:
    case kSynchronizationEvent:
    case kSemaphoreObject: return true;
    case kThreadObject: return threads::On() && threads::FromObject(object) != nullptr;
    // Only SBX's timers have an object in guest memory (ReXGlue's are host
    // timers).
    case kNotificationTimer:
    case kSynchronizationTimer: return Answers(Group::kHandles);
    default: return false;
  }
}

uint32_t WaitForObjects(const uint32_t* objects, uint32_t count, bool wait_any,
                        const int64_t* timeout, bool alertable) {
  std::vector<DispatcherHeader*> headers(count);
  for (uint32_t i = 0; i < count; ++i) {
    headers[i] = At<DispatcherHeader>(objects[i]);
  }
  threads::HoldWhileSuspended();
  threads::Thread* self = AlertableSelf(alertable);
  const auto deadline = timeout ? clock::Deadline(*timeout) : std::chrono::steady_clock::time_point{};

  std::unique_lock lock(DispatchLock());
  for (;;) {
    if (RunQueuedCalls(self, lock)) {
      return kStatusUserApc;
    }
    if (wait_any) {
      for (uint32_t i = 0; i < count; ++i) {
        if (IsSignalled(*headers[i])) {
          Satisfy(*headers[i]);
          return kStatusSuccess + i;
        }
      }
    } else {
      bool all = true;
      for (DispatcherHeader* header : headers) {
        all = all && IsSignalled(*header);
      }
      if (all) {
        for (DispatcherHeader* header : headers) {
          Satisfy(*header);
        }
        return kStatusSuccess;
      }
    }
    if (timeout) {
      if (std::chrono::steady_clock::now() >= deadline) {
        // A timed-out wait gives the processor up, as ReXGlue's does.
        lock.unlock();
        std::this_thread::yield();
        return kStatusTimeout;
      }
      Signalled().wait_until(lock, deadline);
    } else {
      Signalled().wait(lock);
    }
  }
}

uint32_t SetEvent(uint32_t event) {
  {
    std::lock_guard lock(DispatchLock());
    At<DispatcherHeader>(event)->signal_state = 1;
  }
  Signalled().notify_all();
  return 1;
}

uint32_t ResetEvent(uint32_t event) {
  std::lock_guard lock(DispatchLock());
  At<DispatcherHeader>(event)->signal_state = 0;
  return 1;
}

void InitializeSemaphore(uint32_t semaphore, int32_t count, int32_t limit) {
  std::lock_guard lock(DispatchLock());
  KernelSemaphore* object = At<KernelSemaphore>(semaphore);
  object->header.type = kSemaphoreObject;
  object->header.signal_state = count;
  object->limit = limit;
}

uint32_t ReleaseSemaphore(uint32_t semaphore, int32_t adjustment, uint32_t caller) {
  KernelSemaphore* object = At<KernelSemaphore>(semaphore);
  int32_t previous;
  {
    std::unique_lock lock(DispatchLock());
    previous = object->header.signal_state;
    if (adjustment < 1 || uint32_t(adjustment) > uint32_t(object->limit) - uint32_t(previous)) {
      // Refused, as the console does. Logged once per semaphore: a release
      // past the limit (or of less than 1) is a game-side bug worth seeing.
      static std::unordered_set<uint32_t> logged;
      const int32_t limit = object->limit;
      const bool first = logged.insert(semaphore).second;
      lock.unlock();
      if (first) {
        SBX_LOG_WARN("kernel: semaphore {:08X} released by {} with count {} and limit {}: past "
                     "the limit, refused; caller {:08X} (logged once per semaphore)",
                     semaphore, adjustment, previous, limit, caller);
      }
      return 0;
    }
    object->header.signal_state = previous + adjustment;
  }
  Signalled().notify_all();
  return uint32_t(previous);
}

uint8_t RaiseInterruptLevel(const PPCContext& ctx, uint8_t level) {
  game::ProcessorBlock* processor = CurrentProcessor(ctx);
  const uint8_t previous = processor->interrupt_level;
  processor->interrupt_level = level;
  return previous;
}

void LowerInterruptLevel(const PPCContext& ctx, uint8_t level) {
  CurrentProcessor(ctx)->interrupt_level = level;
}

void AcquireSpinLock(const PPCContext& ctx, uint32_t lock) {
  std::atomic_ref<uint32_t> owner(At<u32_be>(lock)->raw);
  const uint32_t self = std::byteswap(ctx.r13.u32);
  uint32_t free = 0;
  while (!owner.compare_exchange_weak(free, self)) {
    free = 0;
    std::this_thread::yield();
  }
}

bool TryToAcquireSpinLock(const PPCContext& ctx, uint32_t lock) {
  std::atomic_ref<uint32_t> owner(At<u32_be>(lock)->raw);
  uint32_t free = 0;
  return owner.compare_exchange_strong(free, std::byteswap(ctx.r13.u32));
}

void ReleaseSpinLock(uint32_t lock) {
  std::atomic_ref<uint32_t>(At<u32_be>(lock)->raw).store(0, std::memory_order_release);
}

void InitializeCriticalSection(uint32_t section) {
  CriticalSection* object = At<CriticalSection>(section);
  object->event.type = kSynchronizationEvent;
  object->event.absolute = 0;
  object->event.signal_state = 0;
  object->lock_count = -1;
  object->recursion_count = 0;
  object->owner = 0;
}

void EnterCriticalSection(const PPCContext& ctx, uint32_t section) {
  CriticalSection* object = At<CriticalSection>(section);
  const uint32_t thread = CurrentThread(ctx);
  if (object->owner == thread) {
    AtomicAdd(object->lock_count, 1);
    object->recursion_count += 1;
    return;
  }
  for (uint32_t spins = object->event.absolute * 256u; spins > 0; --spins) {
    if (AtomicReplace(object->lock_count, -1, 0)) {
      object->owner = thread;
      object->recursion_count = 1;
      return;
    }
  }
  if (AtomicAdd(object->lock_count, 1) != 0) {
    WaitForSectionEvent(object->event);
  }
  object->owner = thread;
  object->recursion_count = 1;
}

bool TryToEnterCriticalSection(const PPCContext& ctx, uint32_t section) {
  CriticalSection* object = At<CriticalSection>(section);
  const uint32_t thread = CurrentThread(ctx);
  if (AtomicReplace(object->lock_count, -1, 0)) {
    object->owner = thread;
    object->recursion_count = 1;
    return true;
  }
  if (object->owner == thread) {
    AtomicAdd(object->lock_count, 1);
    object->recursion_count += 1;
    return true;
  }
  return false;
}

void LeaveCriticalSection(const PPCContext&, uint32_t section) {
  CriticalSection* object = At<CriticalSection>(section);
  object->recursion_count -= 1;
  if (object->recursion_count != 0) {
    AtomicAdd(object->lock_count, -1);
    return;
  }
  object->owner = 0;
  if (AtomicAdd(object->lock_count, -1) != -1) {
    // Others are waiting: wake one.
    SetEvent(section);
  }
}

// Alertable waits on SBX's objects from a thread ReXGlue made can't run
// ReXGlue's queued calls; nothing in SBX makes one, so the first is logged and
// the wait goes on unalertable. On SBX's own threads they're alertable.
bool AlertableWait(const char* import, uint32_t alertable) {
  if (alertable == 0) {
    return false;
  }
  if (threads::Current() != nullptr) {
    return true;
  }
  static std::atomic<bool> noted{false};
  if (!noted.exchange(true)) {
    SBX_LOG_WARN("kernel: alertable {} on an SBX object: waited without queued calls", import);
  }
  return false;
}

// ReXGlue's wait on its own object from one of SBX's threads: ReXGlue can't run
// this thread's queued calls (its alertable path wants its own thread), so the
// calls already queued run first and ReXGlue's wait isn't alertable. `alertable`
// is the import's alertable register; true when the calls ran (the answer is
// STATUS_USER_APC).
bool PrepareSdkWait(PPCRegister& alertable, const char* import) {
  threads::Thread* self = threads::Current();
  if (self == nullptr || alertable.u32 == 0) {
    return false;
  }
  if (threads::HasUserCalls(*self)) {
    threads::RunUserCalls(*self);
    return true;
  }
  static std::atomic<bool> noted{false};
  if (!noted.exchange(true)) {
    SBX_LOG_WARN("kernel: alertable {} on a ReXGlue object from an SBX thread: waited without "
                 "queued calls",
                 import);
  }
  alertable.u64 = 0;
  return false;
}

uint32_t Delay(int64_t interval, bool alertable) {
  threads::HoldWhileSuspended();
  threads::Thread* self = AlertableSelf(alertable);
  if (self != nullptr) {
    const auto deadline = clock::Deadline(interval);
    std::unique_lock lock(DispatchLock());
    for (;;) {
      if (RunQueuedCalls(self, lock)) {
        return kStatusUserApc;
      }
      if (std::chrono::steady_clock::now() >= deadline) {
        break;
      }
      Signalled().wait_until(lock, deadline);
    }
    lock.unlock();
    if (interval == 0) {
      std::this_thread::yield();
    }
    return kStatusSuccess;
  }
  if (interval == 0) {
    std::this_thread::yield();
  } else {
    std::this_thread::sleep_until(clock::Deadline(interval));
  }
  return kStatusSuccess;
}

namespace {

// --- The imports: arguments from the guest registers, answers in r3 ---

int64_t TimeoutAt(uint32_t address) { return int64_t(uint64_t(*At<be<uint64_t>>(address))); }

// KeWaitForSingleObject (object, reason, mode, alertable, timeout*).
void AnswerWaitForSingleObject(PPCContext& ctx, uint8_t* base) {
  const uint32_t object = ctx.r3.u32;
  if (!IsSyncObject(object)) {
    // One of ReXGlue's threads (or another object of its).
    if (PrepareSdkWait(ctx.r6, "KeWaitForSingleObject")) {
      ctx.r3.u64 = kStatusUserApc;
      return;
    }
    static constinit SdkImport sdk{"KeWaitForSingleObject"};
    sdk.Get()(ctx, base);
    return;
  }
  const bool alertable = AlertableWait("KeWaitForSingleObject", ctx.r6.u32);
  const uint32_t timeout_address = ctx.r7.u32;
  const int64_t timeout = timeout_address ? TimeoutAt(timeout_address) : 0;
  ctx.r3.u64 = WaitForObjects(&object, 1, true, timeout_address ? &timeout : nullptr, alertable);
}

// KeWaitForMultipleObjects (count, objects, wait type (1 any), reason, mode,
// alertable, timeout*, wait blocks).
void AnswerWaitForMultipleObjects(PPCContext& ctx, uint8_t* base) {
  const uint32_t count = ctx.r3.u32;
  std::vector<uint32_t> objects(count);
  uint32_t ours = 0;
  for (uint32_t i = 0; i < count; ++i) {
    objects[i] = *At<u32_be>(ctx.r4.u32 + 4 * i);
    ours += IsSyncObject(objects[i]) ? 1 : 0;
  }
  if (ours == 0) {
    if (PrepareSdkWait(ctx.r8, "KeWaitForMultipleObjects")) {
      ctx.r3.u64 = kStatusUserApc;
      return;
    }
    static constinit SdkImport sdk{"KeWaitForMultipleObjects"};
    sdk.Get()(ctx, base);
    return;
  }
  if (ours != count) {
    SBX_LOG_ERROR("kernel: KeWaitForMultipleObjects from 0x{:08X} mixes SBX's objects with "
                  "ReXGlue's threads; the game can't go on",
                  uint32_t(ctx.lr));
    std::abort();
  }
  const bool alertable = AlertableWait("KeWaitForMultipleObjects", ctx.r8.u32);
  const uint32_t timeout_address = ctx.r9.u32;
  const int64_t timeout = timeout_address ? TimeoutAt(timeout_address) : 0;
  ctx.r3.u64 = WaitForObjects(objects.data(), count, ctx.r5.u32 != 0,
                              timeout_address ? &timeout : nullptr, alertable);
}

// KeSetEvent (event, increment, wait), KeResetEvent (event).
void AnswerSetEvent(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = SetEvent(ctx.r3.u32); }
void AnswerResetEvent(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = ResetEvent(ctx.r3.u32); }

// KeInitializeSemaphore (semaphore, count, limit).
void AnswerInitializeSemaphore(PPCContext& ctx, uint8_t*) {
  InitializeSemaphore(ctx.r3.u32, int32_t(ctx.r4.u32), int32_t(ctx.r5.u32));
}

// KeReleaseSemaphore (semaphore, increment, adjustment, wait).
void AnswerReleaseSemaphore(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = ReleaseSemaphore(ctx.r3.u32, int32_t(ctx.r5.u32), uint32_t(ctx.lr));
}

// KeRaiseIrqlToDpcLevel (), KfLowerIrql (level).
void AnswerRaiseIrqlToDpcLevel(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = RaiseInterruptLevel(ctx, kDispatchLevel);
}
void AnswerLowerIrql(PPCContext& ctx, uint8_t*) { LowerInterruptLevel(ctx, uint8_t(ctx.r3.u32)); }

// KfAcquireSpinLock (lock): raises to the dispatch level; the previous level.
void AnswerKfAcquireSpinLock(PPCContext& ctx, uint8_t*) {
  const uint8_t previous = RaiseInterruptLevel(ctx, kDispatchLevel);
  AcquireSpinLock(ctx, ctx.r3.u32);
  ctx.r3.u64 = previous;
}

// KfReleaseSpinLock (lock, previous level).
void AnswerKfReleaseSpinLock(PPCContext& ctx, uint8_t*) {
  ReleaseSpinLock(ctx.r3.u32);
  const uint32_t previous = ctx.r4.u32;
  if (previous < kDispatchLevel) {
    LowerInterruptLevel(ctx, uint8_t(previous));
  }
}

// KeAcquireSpinLockAtRaisedIrql, KeTryToAcquireSpinLockAtRaisedIrql (1 when
// taken), KeReleaseSpinLockFromRaisedIrql (lock).
void AnswerAcquireSpinLockAtRaisedIrql(PPCContext& ctx, uint8_t*) {
  AcquireSpinLock(ctx, ctx.r3.u32);
}
void AnswerTryToAcquireSpinLockAtRaisedIrql(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = TryToAcquireSpinLock(ctx, ctx.r3.u32) ? 1 : 0;
}
void AnswerReleaseSpinLockFromRaisedIrql(PPCContext& ctx, uint8_t*) {
  ReleaseSpinLock(ctx.r3.u32);
}

// The critical section calls (section).
void AnswerInitializeCriticalSection(PPCContext& ctx, uint8_t*) {
  InitializeCriticalSection(ctx.r3.u32);
}
void AnswerEnterCriticalSection(PPCContext& ctx, uint8_t*) {
  EnterCriticalSection(ctx, ctx.r3.u32);
}
void AnswerTryEnterCriticalSection(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = TryToEnterCriticalSection(ctx, ctx.r3.u32) ? 1 : 0;
}
void AnswerLeaveCriticalSection(PPCContext& ctx, uint8_t*) {
  LeaveCriticalSection(ctx, ctx.r3.u32);
}

// KeDelayExecutionThread (mode, alertable, interval*). An alertable delay
// runs the thread's queued calls: SBX's on SBX's threads, else ReXGlue's.
void AnswerDelayExecutionThread(PPCContext& ctx, uint8_t* base) {
  const bool alertable = ctx.r4.u32 != 0;
  if (alertable && threads::Current() == nullptr) {
    static constinit SdkImport sdk{"KeDelayExecutionThread"};
    sdk.Get()(ctx, base);
    return;
  }
  ctx.r3.u64 = Delay(TimeoutAt(ctx.r5.u32), alertable);
}

}  // namespace
}  // namespace guest::kernel

using guest::kernel::Group;

SBX_KERNEL_IMPORT(KeWaitForSingleObject, Group::kSync,
                  guest::kernel::AnswerWaitForSingleObject)
SBX_KERNEL_IMPORT(KeWaitForMultipleObjects, Group::kSync,
                  guest::kernel::AnswerWaitForMultipleObjects)
SBX_KERNEL_IMPORT(KeSetEvent, Group::kSync, guest::kernel::AnswerSetEvent)
SBX_KERNEL_IMPORT(KeResetEvent, Group::kSync, guest::kernel::AnswerResetEvent)
SBX_KERNEL_IMPORT(KeInitializeSemaphore, Group::kSync, guest::kernel::AnswerInitializeSemaphore)
SBX_KERNEL_IMPORT(KeReleaseSemaphore, Group::kSync, guest::kernel::AnswerReleaseSemaphore)
SBX_KERNEL_IMPORT(KeRaiseIrqlToDpcLevel, Group::kSync, guest::kernel::AnswerRaiseIrqlToDpcLevel)
SBX_KERNEL_IMPORT(KfLowerIrql, Group::kSync, guest::kernel::AnswerLowerIrql)
SBX_KERNEL_IMPORT(KfAcquireSpinLock, Group::kSync, guest::kernel::AnswerKfAcquireSpinLock)
SBX_KERNEL_IMPORT(KfReleaseSpinLock, Group::kSync, guest::kernel::AnswerKfReleaseSpinLock)
SBX_KERNEL_IMPORT(KeAcquireSpinLockAtRaisedIrql, Group::kSync,
                  guest::kernel::AnswerAcquireSpinLockAtRaisedIrql)
SBX_KERNEL_IMPORT(KeTryToAcquireSpinLockAtRaisedIrql, Group::kSync,
                  guest::kernel::AnswerTryToAcquireSpinLockAtRaisedIrql)
SBX_KERNEL_IMPORT(KeReleaseSpinLockFromRaisedIrql, Group::kSync,
                  guest::kernel::AnswerReleaseSpinLockFromRaisedIrql)
SBX_KERNEL_IMPORT(RtlInitializeCriticalSection, Group::kSync,
                  guest::kernel::AnswerInitializeCriticalSection)
SBX_KERNEL_IMPORT(RtlEnterCriticalSection, Group::kSync,
                  guest::kernel::AnswerEnterCriticalSection)
SBX_KERNEL_IMPORT(RtlTryEnterCriticalSection, Group::kSync,
                  guest::kernel::AnswerTryEnterCriticalSection)
SBX_KERNEL_IMPORT(RtlLeaveCriticalSection, Group::kSync,
                  guest::kernel::AnswerLeaveCriticalSection)
SBX_KERNEL_IMPORT(KeDelayExecutionThread, Group::kSync,
                  guest::kernel::AnswerDelayExecutionThread)
