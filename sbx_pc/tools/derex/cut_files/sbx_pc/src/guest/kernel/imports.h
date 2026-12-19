// SBX's answers to the kernel's imports (docs/native-code.md "The kernel's
// imports").
//
// The game calls each import by its symbol (__imp__<Name>); SBX defines that
// symbol for every import the game uses:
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
//   content and enumeration calls the game can reach answered, the rest and
//   the file calls for devices SBX's file layer doesn't serve stopped with a
//   log line (handles.cpp, event_imports.cpp, system_imports.cpp);
// - the game's memory (guest/memory.h): the image from the image map, the
//   kernel's variables, records and blocks, every thread's stack and base, and
//   the memory calls (virtual and physical pages, their queries, the image
//   header's fields: memory_imports.cpp), made before the game starts
//   (title.cpp).

#pragma once

#include "guest.h"

#include <cstdint>

namespace guest::kernel {

// An import called on an object or from a thread SBX doesn't hold (none in
// play): logs it with its caller and stops the game.
[[noreturn]] void Unanswered(const char* import, const PPCContext& ctx);

}  // namespace guest::kernel

// Defines __imp__<name>: SBX's `answer` (a GUEST_FUNC-shaped adapter).
#define SBX_KERNEL_IMPORT(name, answer)                                        \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {   \
    answer(ctx, base);                                                         \
  }
