// SBX's kernel sync (sync.h).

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
    case kThreadObject: return threads::FromObject(object) != nullptr;
    case kNotificationTimer:
    case kSynchronizationTimer: return true;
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

uint8_t RaiseInterruptLevel(game::ProcessorBlock* processor, uint8_t level) {
  const uint8_t previous = processor->interrupt_level;
  processor->interrupt_level = level;
  return previous;
}

void LowerInterruptLevel(game::ProcessorBlock* processor, uint8_t level) {
  processor->interrupt_level = level;
}

void AcquireSpinLock(game::ProcessorBlock* processor, uint32_t lock) {
  std::atomic_ref<uint32_t> owner(At<u32_be>(lock)->raw);
  const uint32_t self = std::byteswap(AddressOf(processor));
  uint32_t free = 0;
  while (!owner.compare_exchange_weak(free, self)) {
    free = 0;
    std::this_thread::yield();
  }
}

bool TryToAcquireSpinLock(game::ProcessorBlock* processor, uint32_t lock) {
  std::atomic_ref<uint32_t> owner(At<u32_be>(lock)->raw);
  uint32_t free = 0;
  return owner.compare_exchange_strong(free, std::byteswap(AddressOf(processor)));
}

void ReleaseSpinLock(uint32_t lock) {
  std::atomic_ref<uint32_t>(At<u32_be>(lock)->raw).store(0, std::memory_order_release);
}

uint8_t AcquireSpinLockAtDispatchLevel(game::ProcessorBlock* processor, uint32_t lock) {
  const uint8_t previous = RaiseInterruptLevel(processor, kDispatchLevel);
  AcquireSpinLock(processor, lock);
  return previous;
}

void ReleaseSpinLockToLevel(game::ProcessorBlock* processor, uint32_t lock,
                            uint32_t previous_level) {
  ReleaseSpinLock(lock);
  if (previous_level < kDispatchLevel) {
    LowerInterruptLevel(processor, uint8_t(previous_level));
  }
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

void EnterCriticalSection(game::ProcessorBlock* processor, uint32_t section) {
  CriticalSection* object = At<CriticalSection>(section);
  const uint32_t thread = processor->current_thread.address;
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

bool TryToEnterCriticalSection(game::ProcessorBlock* processor, uint32_t section) {
  CriticalSection* object = At<CriticalSection>(section);
  const uint32_t thread = processor->current_thread.address;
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

void LeaveCriticalSection(uint32_t section) {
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

// An alertable wait from a thread SBX didn't make (nothing in SBX makes one)
// has no queued calls to run: the first is logged and the wait goes on
// unalertable. On SBX's own threads they're alertable.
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

int64_t TimeoutAt(uint32_t address) { return int64_t(uint64_t(*At<be<uint64_t>>(address))); }

}  // namespace

uint32_t DelayThread(uint32_t alertable, uint32_t interval_address, uint32_t caller) {
  if (alertable != 0 && threads::Current() == nullptr) {
    Unanswered("KeDelayExecutionThread", caller);
  }
  return Delay(TimeoutAt(interval_address), alertable != 0);
}

uint32_t WaitForObject(uint32_t object, uint32_t alertable, uint32_t timeout_address,
                       uint32_t caller) {
  if (!IsSyncObject(object)) {
    Unanswered("KeWaitForSingleObject", caller);
  }
  const bool alertable_wait = AlertableWait("KeWaitForSingleObject", alertable);
  const int64_t timeout = timeout_address ? TimeoutAt(timeout_address) : 0;
  return WaitForObjects(&object, 1, true, timeout_address ? &timeout : nullptr, alertable_wait);
}

uint32_t WaitForObjectList(uint32_t count, uint32_t objects, bool wait_any, uint32_t alertable,
                           uint32_t timeout_address, uint32_t caller) {
  std::vector<uint32_t> list(count);
  uint32_t ours = 0;
  for (uint32_t i = 0; i < count; ++i) {
    list[i] = *At<u32_be>(objects + 4 * i);
    ours += IsSyncObject(list[i]) ? 1 : 0;
  }
  if (ours != count) {
    Unanswered("KeWaitForMultipleObjects", caller);
  }
  const bool alertable_wait = AlertableWait("KeWaitForMultipleObjects", alertable);
  const int64_t timeout = timeout_address ? TimeoutAt(timeout_address) : 0;
  return WaitForObjects(list.data(), count, wait_any, timeout_address ? &timeout : nullptr,
                        alertable_wait);
}

}  // namespace guest::kernel
