// The kernel import groups' settings and ReXGlue's answers (imports.h).

#include "guest/kernel/imports.h"

#include "base/log.h"
#include "base/settings.h"
#include "guest/memory.h"

#include <cstdlib>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <dlfcn.h>
#endif

SBX_SETTING_BOOL(sbx_kernel_helpers, false, "Overrides", "System",
                 "SBX answers the kernel's helpers: time, the Rtl string and time helpers, "
                 "status codes, console settings, memory statistics, DbgPrint and sprintf.",
                 sbx::kRestart);
SBX_SETTING_BOOL(sbx_kernel_sync, false, "Overrides", "System",
                 "SBX answers the kernel's sync calls: critical sections, events and "
                 "semaphores in game memory, spin locks, interrupt levels, waits on those "
                 "and delays.",
                 sbx::kRestart);
SBX_SETTING_BOOL(sbx_kernel_tls, false, "Overrides", "System",
                 "SBX answers the kernel's thread local slots (KeTlsAlloc, KeTlsFree, "
                 "KeTlsGetValue, KeTlsSetValue).",
                 sbx::kRestart);
SBX_SETTING_BOOL(sbx_kernel_threads, false, "Overrides", "System",
                 "SBX makes every thread the game makes and answers the thread calls (create, "
                 "end, suspend, resume, priority, processor, queued calls, waits and handles on "
                 "threads). Needs sbx_kernel_sync and sbx_kernel_tls on.",
                 sbx::kRestart);
SBX_SETTING_BOOL(sbx_kernel_handles, false, "Overrides", "System",
                 "SBX keeps one handle table for every kernel object the game makes (threads, "
                 "events, timers) and answers the handle calls and the system calls that would "
                 "need a ReXGlue thread. Needs sbx_kernel_threads (with sync and TLS) and "
                 "native_files on.",
                 sbx::kRestart);
SBX_SETTING_BOOL(sbx_memory, false, "Overrides", "System",
                 "The game's memory is SBX's own: its 4 GB mapping and page tables, the image "
                 "from the image map, the kernel's records and the memory calls. Needs every "
                 "sbx_kernel_* setting, sbx_start_up and sbx_image_map=on.",
                 sbx::kRestart);
SBX_SETTING_DECLARE(bool, native_files);              // game/files.cpp
SBX_SETTING_DECLARE(bool, sbx_start_up);              // game/start_up.cpp
SBX_SETTING_DECLARE(std::string, sbx_image_map);      // system/image_map.cpp
SBX_SETTING_DECLARE(bool, sbx_audio_output);          // audio/output_driver.cpp

namespace guest::kernel {

namespace {

// The threads group runs on SBX's sync and TLS: SBX's threads are waited on by
// SBX's waits and keep their slots where SBX's TLS answers look. Without both
// it stays off, and says so once.
bool ThreadsAnswered() {
  static const bool answered = [] {
    if (!SBX_GET(sbx_kernel_threads)) {
      return false;
    }
    if (!SBX_GET(sbx_kernel_sync) || !SBX_GET(sbx_kernel_tls)) {
      SBX_LOG_ERROR("kernel: sbx_kernel_threads needs sbx_kernel_sync and sbx_kernel_tls on; "
                    "the threads stay ReXGlue's");
      return false;
    }
    SBX_LOG_INFO("kernel: SBX makes the game's threads");
    return true;
  }();
  return answered;
}

// The handle table holds the threads' handles too, and the game's file calls
// must be SBX's file layer's: ReXGlue's would be handed SBX's events.
bool HandlesAnswered() {
  static const bool answered = [] {
    if (!SBX_GET(sbx_kernel_handles)) {
      return false;
    }
    if (!ThreadsAnswered() || !SBX_GET(native_files)) {
      SBX_LOG_ERROR("kernel: sbx_kernel_handles needs sbx_kernel_threads (with sync and TLS) and "
                    "native_files on; the events and timers stay ReXGlue's");
      return false;
    }
    SBX_LOG_INFO("kernel: SBX keeps the game's handles");
    return true;
  }();
  return answered;
}

}  // namespace

bool MemoryWanted() {
  static const bool wanted = [] {
    if (!SBX_GET(sbx_memory)) {
      return false;
    }
    const bool groups = SBX_GET(sbx_kernel_helpers) && SBX_GET(sbx_kernel_sync) &&
                        SBX_GET(sbx_kernel_tls) && SBX_GET(sbx_kernel_threads) &&
                        SBX_GET(sbx_kernel_handles);
    // The mixer callback must run on an SBX guest thread with SBX's base: sbx_audio_output.
    if (!groups || !HandlesAnswered() || !SBX_GET(sbx_start_up) ||
        SBX_GET(sbx_image_map) != "on" || !SBX_GET(sbx_audio_output)) {
      SBX_LOG_ERROR("kernel: sbx_memory needs every sbx_kernel_* setting (and what they need), "
                    "sbx_start_up, sbx_audio_output and sbx_image_map=on; the game's memory stays "
                    "ReXGlue's");
      return false;
    }
    return true;
  }();
  return wanted;
}

bool Answers(Group group) {
  switch (group) {
    case Group::kHelpers: return SBX_GET(sbx_kernel_helpers);
    case Group::kSync: return SBX_GET(sbx_kernel_sync);
    case Group::kTls: return SBX_GET(sbx_kernel_tls);
    case Group::kThreads: return ThreadsAnswered();
    case Group::kHandles: return HandlesAnswered();
    case Group::kMemory: return guest::SbxMemory() != nullptr;
  }
  return false;
}

#ifdef SBX_OWN_MAIN

// No ReXGlue runtime in this build: an import SBX would hand to ReXGlue (a
// group's setting off, or an object SBX doesn't hold) stops the game.
ImportFunction* FindSdkImport(const char* name) {
  SBX_LOG_ERROR("kernel: {} would go to ReXGlue's answer, and ReXGlue's kernel isn't made in "
                "this build; the game can't go on",
                name);
  std::abort();
}

#else  // !SBX_OWN_MAIN

ImportFunction* FindSdkImport(const char* name) {
  const std::string symbol = std::string("__imp__") + name;
  void* found = nullptr;
#ifdef _WIN32
  if (HMODULE runtime = GetModuleHandleA("rexruntime.dll")) {
    found = reinterpret_cast<void*>(GetProcAddress(runtime, symbol.c_str()));
  }
  if (!found) {
    // Under another name: the first loaded library but the program that has it.
    HMODULE modules[512];
    DWORD bytes = 0;
    if (K32EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &bytes)) {
      const HMODULE program = GetModuleHandleA(nullptr);
      for (DWORD i = 0; i < bytes / sizeof(HMODULE) && !found; ++i) {
        if (modules[i] != program) {
          found = reinterpret_cast<void*>(GetProcAddress(modules[i], symbol.c_str()));
        }
      }
    }
  }
#else
  // The next definition after the program's own: the library's.
  found = dlsym(RTLD_NEXT, symbol.c_str());
#endif
  if (!found) {
    SBX_LOG_ERROR("kernel: ReXGlue's {} wasn't found; the game can't go on", symbol);
    std::abort();
  }
  return reinterpret_cast<ImportFunction*>(found);
}

#endif  // SBX_OWN_MAIN

}  // namespace guest::kernel
