// The kernel's objects in guest memory, as the game and ReXGlue's kernel lay
// them out: the waitable objects' header, semaphores, timers, critical
// sections, the object header ahead of the objects the kernel makes, and the
// process record (the thread object and processor block are
// game/threads.h's KernelThread and ProcessorBlock).

#pragma once

#include "game/guest_types.h"
#include "game/threads.h"

#include <cstdint>

namespace guest::kernel {

// Kernel statuses the sync and TLS calls give.
constexpr uint32_t kStatusSuccess = 0;
constexpr uint32_t kStatusObjectNameExists = 0x40000000;
constexpr uint32_t kStatusTimerResumeIgnored = 0x40000025;
constexpr uint32_t kStatusAbandoned = 0x80;
constexpr uint32_t kStatusUserApc = 0xC0;
constexpr uint32_t kStatusTimeout = 0x102;
constexpr uint32_t kStatusInvalidParameter = 0xC000000D;
constexpr uint32_t kStatusUnsuccessful = 0xC0000001;
constexpr uint32_t kStatusInvalidHandle = 0xC0000008;
constexpr uint32_t kStatusNoMemory = 0xC0000017;
constexpr uint32_t kStatusObjectTypeMismatch = 0xC0000024;
constexpr uint32_t kStatusThreadIsTerminating = 0xC000004B;
constexpr uint32_t kTlsOutOfIndexes = 0xFFFFFFFF;

// The kinds of waitable object (the header's type).
enum ObjectType : uint8_t {
  kNotificationEvent = 0,    // Stays signalled until reset.
  kSynchronizationEvent = 1,  // A satisfied wait resets it.
  kSemaphoreObject = 5,
  kThreadObject = 6,
  kNotificationTimer = 8,    // Stays signalled until set again.
  kSynchronizationTimer = 9,  // A satisfied wait resets it.
};

// The header every waitable kernel object starts with (DISPATCHER_HEADER).
struct DispatcherHeader {
  uint8_t type;      // ObjectType
  uint8_t absolute;  // A critical section's spin count / 256.
  uint8_t size;
  uint8_t inserted;
  i32_be signal_state;  // Events 0/1, semaphores the count.
  u32_be wait_list_next;
  u32_be wait_list_previous;
};
GUEST_SIZE(DispatcherHeader, 0x10);
GUEST_OFFSET(DispatcherHeader, signal_state, 4);

// KSEMAPHORE.
struct KernelSemaphore {
  DispatcherHeader header;
  i32_be limit;
};
GUEST_SIZE(KernelSemaphore, 0x14);

// KTIMER: the header (type 8 or 9), then the kernel's own words (its due
// time, its link in the timer list, its deferred call, its period), which only
// the console's kernel reads.
struct KernelTimer {
  DispatcherHeader header;
  uint8_t unknown_10[0x18];
};
GUEST_SIZE(KernelTimer, 0x28);

// The header ahead of every object the kernel makes (OBJECT_HEADER): its
// type's record at +0x10.
struct ObjectHeader {
  uint8_t unknown_0[0x10];
  u32_be type;
  uint8_t unknown_14[4];
};
GUEST_SIZE(ObjectHeader, 0x18);
GUEST_OFFSET(ObjectHeader, type, 0x10);

// Named objects' attributes and their names are game/threads.h's
// ObjectAttributes and CountedString.

// RTL_CRITICAL_SECTION: an auto-reset event its waiters sleep on, then the
// count of threads in or waiting (-1 when free), the owner's recursion and
// the owner (its thread object). The count is in the host's byte order, as
// ReXGlue's kernel has always kept it (the console's is big-endian; no game
// code reads it, and -1 and 0, the free and taken states, read the same).
struct CriticalSection {
  DispatcherHeader event;
  int32_t lock_count;
  i32_be recursion_count;
  u32_be owner;
};
GUEST_SIZE(CriticalSection, 0x1C);
GUEST_OFFSET(CriticalSection, lock_count, 0x10);
GUEST_OFFSET(CriticalSection, owner, 0x18);

// KPROCESS, the fields the thread local slots and the threads use.
struct KernelProcess {
  u32_be thread_list_lock;  // A spin lock over the thread list.
  u32_be thread_list_next;  // Each thread's KernelThread::process_link_next.
  u32_be thread_list_previous;
  i32_be quantum;         // The scheduler's time slice (60).
  u32_be clrdata_masked;  // 0.
  u32_be thread_count;  // Threads in the list.
  uint8_t unknown_18[4];
  u32_be kernel_stack_size;  // A new thread's stack when it asks for none (the image's).
  u32_be tls_data_address;   // The image's thread data, copied ahead of each thread's slots.
  u32_be tls_data_size;      // Bytes of the image's thread data ahead of the slots.
  u32_be tls_raw_data_size;  // Bytes of it the image holds (the rest is zeros).
  u16_be tls_slot_bytes;  // The slots' bytes (4 per slot, rounded up to 4 slots).
  uint8_t terminating;
  uint8_t process_type;  // Its threads' KeGetCurrentProcessType answer.
  u32_be tls_free_slots[8];  // A bit per slot from the top bit down, 1 when free.
  u32_be unknown_50;
  game::ListLink list_54;  // An empty list (its own address both ways).
  u32_be unknown_5C;
};
GUEST_SIZE(KernelProcess, 0x60);
GUEST_OFFSET(KernelProcess, thread_list_next, 0x04);
GUEST_OFFSET(KernelProcess, thread_count, 0x14);
GUEST_OFFSET(KernelProcess, kernel_stack_size, 0x1C);
GUEST_OFFSET(KernelProcess, tls_data_address, 0x20);
GUEST_OFFSET(KernelProcess, tls_data_size, 0x24);
GUEST_OFFSET(KernelProcess, tls_raw_data_size, 0x28);
GUEST_OFFSET(KernelProcess, process_type, 0x2F);
GUEST_OFFSET(KernelProcess, tls_slot_bytes, 0x2C);
GUEST_OFFSET(KernelProcess, tls_free_slots, 0x30);
GUEST_OFFSET(KernelProcess, quantum, 0x0C);
GUEST_OFFSET(KernelProcess, list_54, 0x54);

// The calling thread's processor block and thread object.
inline game::ProcessorBlock* CurrentProcessor(const PPCContext& ctx) {
  return At<game::ProcessorBlock>(ctx.r13.u32);
}
inline uint32_t CurrentThread(const PPCContext& ctx) {
  return CurrentProcessor(ctx)->current_thread.address;
}

}  // namespace guest::kernel
