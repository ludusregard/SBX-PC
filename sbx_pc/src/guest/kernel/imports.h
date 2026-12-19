// SBX's answers to the kernel's imports while ReXGlue is still linked (the
// cut's step 3, docs/native-code.md "The kernel's imports").
//
// The recompiled code calls each import by its symbol (__imp__<Name>). SBX
// defines that symbol for the imports it answers, so every caller, recompiled
// or native, comes here first: a definition in the program wins over the one
// in ReXGlue's library. Each answer belongs to a group with its own setting
// (Overrides > System, read once at start):
// - --sbx_kernel_helpers: time, the Rtl string and time helpers, status to
//   error codes, the console settings, memory statistics, DbgPrint and the
//   sprintf family (helpers.cpp, format.cpp).
// - --sbx_kernel_sync: critical sections, events and semaphores in guest
//   memory, spin locks and the interrupt level, waits on those, delays
//   (sync.cpp).
// - --sbx_kernel_tls: the thread local slots (tls.cpp).
// - --sbx_kernel_threads: every thread the game makes, its handles, queued
//   calls, suspension, priority and processor, waits on threads, and the
//   handle calls on them (threads.cpp, thread_imports.cpp). Needs sync and
//   TLS on.
// - --sbx_kernel_handles: one handle table for every kernel object the game
//   makes (threads, events, timers), the handle calls on all of them, and the
//   system calls ReXGlue answers with a thread of its own: the content and
//   enumeration calls the game can reach answered, the rest and the file
//   calls for devices SBX's file layer doesn't serve stopped with a log line
//   on SBX's threads (handles.cpp, event_imports.cpp, system_imports.cpp).
//   Needs the threads group and --native_files on.
// - --sbx_memory: the game's memory is SBX's (guest/memory.h): the image from
//   the image map, the kernel's variables, records and blocks, every thread's
//   stack and base, and the memory calls (virtual and physical pages, their
//   queries, the image header's fields: memory_imports.cpp). Needs every
//   group above, --sbx_start_up and --sbx_image_map=on, and is made before the
//   game starts (title.cpp); with any missing it stays off.
// With a group's setting off its imports run ReXGlue's answer, found once by
// name in the loaded library.

#pragma once

#include "guest.h"

#include <atomic>
#include <cstdint>

#ifdef SBX_MEASURE
#include "debug/measure.h"
#endif

namespace guest::kernel {

enum class Group : uint8_t { kHelpers, kSync, kTls, kThreads, kHandles, kMemory };

// Whether SBX answers the group's imports (its setting, read once; the
// memory group once SBX's memory is made).
bool Answers(Group group);

// Whether the game's memory is to be SBX's: --sbx_memory with everything it
// needs (logs what's missing, once).
bool MemoryWanted();

using ImportFunction = void(PPCContext&, uint8_t*);

// ReXGlue's answer to an import, found by name in the loaded library; logs
// and stops when it isn't there.
ImportFunction* FindSdkImport(const char* name);

// One import's ReXGlue answer, found at its first use.
struct SdkImport {
  constexpr explicit SdkImport(const char* import_name) : name(import_name) {}

  ImportFunction* Get() {
    ImportFunction* found = function.load(std::memory_order_acquire);
    if (!found) {
      found = FindSdkImport(name);
      function.store(found, std::memory_order_release);
    }
    return found;
  }

  const char* name;
  std::atomic<ImportFunction*> function{nullptr};
};

}  // namespace guest::kernel

// Defines __imp__<name>: SBX's `answer` (a REX_FUNC-shaped adapter) with the
// group's setting on, ReXGlue's otherwise. The measure build counts the call
// first (debug/import_hooks.cpp's hooks give way to these).
#ifdef SBX_MEASURE
#define SBX_KERNEL_IMPORT(name, group, answer)                                       \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {         \
    static constinit ::measure::ImportEntry sbx_entry{#name};                        \
    ::guest::kernel::ImportFunction* sdk = ::measure::ImportCalled(sbx_entry, ctx);  \
    if (::guest::kernel::Answers(group)) {                                           \
      answer(ctx, base);                                                             \
      return;                                                                        \
    }                                                                                \
    sdk(ctx, base);                                                                  \
  }
#else
#define SBX_KERNEL_IMPORT(name, group, answer)                                 \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {   \
    static constinit ::guest::kernel::SdkImport sbx_sdk{#name};                \
    if (::guest::kernel::Answers(group)) {                                     \
      answer(ctx, base);                                                       \
      return;                                                                  \
    }                                                                          \
    sbx_sdk.Get()(ctx, base);                                                  \
  }
#endif
