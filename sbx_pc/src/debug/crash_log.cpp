// Crash logging (crash_log.h). Diagnostics only: the handlers log from the
// failing thread with the program already broken, so they keep to the log
// and the stack walk.

#include "debug/crash_log.h"

#include "base/log.h"
#ifdef SBX_KERNEL_IMPORTS
#include "guest/memory.h"
#endif

#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <format>
#include <mutex>
#include <string>
#include <typeinfo>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")
#else
#include <dlfcn.h>
#include <execinfo.h>
#endif

namespace debug::crash_log {

namespace {

constexpr int kMaxFrames = 48;

std::mutex g_mutex;  // one report at a time

#if defined(_WIN32)

// The symbol handler, once: names from the .pdb (the exe names the build
// folder's).
bool Symbols() {
  static const bool ready = [] {
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    return SymInitialize(GetCurrentProcess(), nullptr, TRUE) != FALSE;
  }();
  return ready;
}

void LogStack(void* const* frames, int count, const char* label = "crash:") {
  const bool symbols = Symbols();
  HANDLE process = GetCurrentProcess();
  alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 256];
  for (int i = 0; i < count; ++i) {
    const auto address = reinterpret_cast<DWORD64>(frames[i]);
    std::string where = "?";
    if (symbols) {
      auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
      symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
      symbol->MaxNameLen = 255;
      DWORD64 offset = 0;
      if (SymFromAddr(process, address, &offset, symbol)) {
        where = std::format("{}+0x{:X}", symbol->Name, offset);
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD column = 0;
        if (SymGetLineFromAddr64(process, address, &column, &line)) {
          where += std::format(" ({}:{})", line.FileName, line.LineNumber);
        }
      }
    }
    SBX_LOG_ERROR("{}   #{:<2} {:016X} {}", label, i, address, where);
  }
}

void LogHere(int skip) {
  void* frames[kMaxFrames];
  const int count = CaptureStackBackTrace(DWORD(skip + 1), kMaxFrames, frames, nullptr);
  LogStack(frames, count);
}

// A fault in guest memory: its guest address, SBX's page table entry and
// the host's page.
void LogGuestPage(uintptr_t host_address) {
#ifdef SBX_KERNEL_IMPORTS
  guest::Memory* memory = guest::SbxMemory();
  if (memory == nullptr) {
    return;
  }
  const auto* host = reinterpret_cast<const uint8_t*>(host_address);
  const uint32_t address = memory->HostToGuest(host);
  if (address == 0 && host != memory->base()) {
    return;  // not a guest address
  }
  guest::RegionInfo info;
  guest::PageHeap* heap = memory->LookupHeap(address);
  if (heap == nullptr || !heap->PeekRegionInfo(address, &info)) {
    SBX_LOG_ERROR("crash: guest 0x{:08X}: in no page table", address);
  } else if (info.state == 0) {
    SBX_LOG_ERROR("crash: guest 0x{:08X}: a free page", address);
  } else {
    const bool committed = (info.state & guest::kPageCommitted) != 0;
    SBX_LOG_ERROR(
        "crash: guest 0x{:08X}: {} page, protection {}; its region 0x{:08X}, 0x{:X} bytes, made "
        "with protection {}",
        address, committed ? "a committed" : "a reserved", info.protect, info.allocation_base,
        info.allocation_size, info.allocation_protect);
  }
  MEMORY_BASIC_INFORMATION host_info{};
  if (VirtualQuery(host, &host_info, sizeof(host_info)) != 0) {
    SBX_LOG_ERROR("crash: host page: state 0x{:X}, protection 0x{:X}, from {} for 0x{:X} bytes",
                  host_info.State, host_info.Protect, host_info.BaseAddress,
                  host_info.RegionSize);
  }
#else
  (void)host_address;
#endif
}

// A hardware exception nothing handled: the stack from its own context.
LONG WINAPI Unhandled(EXCEPTION_POINTERS* info) {
  std::lock_guard lock(g_mutex);
  const EXCEPTION_RECORD& record = *info->ExceptionRecord;
  std::string detail;
  if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2) {
    detail = std::format(" ({} 0x{:X})", record.ExceptionInformation[0] == 1 ? "writing" : "reading",
                         record.ExceptionInformation[1]);
  }
  SBX_LOG_ERROR("crash: exception 0x{:08X} at {}{}; the native stack:", record.ExceptionCode,
                record.ExceptionAddress, detail);
  CONTEXT context = *info->ContextRecord;
  STACKFRAME64 frame{};
  frame.AddrPC.Offset = context.Rip;
  frame.AddrPC.Mode = AddrModeFlat;
  frame.AddrFrame.Offset = context.Rbp;
  frame.AddrFrame.Mode = AddrModeFlat;
  frame.AddrStack.Offset = context.Rsp;
  frame.AddrStack.Mode = AddrModeFlat;
  void* frames[kMaxFrames];
  int count = 0;
  HANDLE process = GetCurrentProcess();
  HANDLE thread = GetCurrentThread();
  Symbols();  // before the walk needs it
  while (count < kMaxFrames &&
         StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, nullptr,
                     SymFunctionTableAccess64, SymGetModuleBase64, nullptr) &&
         frame.AddrPC.Offset != 0) {
    frames[count++] = reinterpret_cast<void*>(frame.AddrPC.Offset);
  }
  LogStack(frames, count);
  if (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record.NumberParameters >= 2) {
    LogGuestPage(uintptr_t(record.ExceptionInformation[1]));
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

#else

void LogHere(int skip) {
  void* frames[kMaxFrames];
  const int count = backtrace(frames, kMaxFrames);
  for (int i = skip + 1; i < count; ++i) {
    Dl_info info{};
    std::string where = "?";
    if (dladdr(frames[i], &info) && info.dli_sname != nullptr) {
      where = std::format("{}+0x{:X}", info.dli_sname,
                          reinterpret_cast<uintptr_t>(frames[i]) -
                              reinterpret_cast<uintptr_t>(info.dli_saddr));
    } else if (info.dli_fname != nullptr) {
      where = std::format("{}+0x{:X}", info.dli_fname,
                          reinterpret_cast<uintptr_t>(frames[i]) -
                              reinterpret_cast<uintptr_t>(info.dli_fbase));
    }
    SBX_LOG_ERROR("crash:   #{:<2} {} {}", i - skip - 1, frames[i], where);
  }
}

#endif

void OnAbort(int) {
  std::lock_guard lock(g_mutex);
  SBX_LOG_ERROR("crash: abort(); the native stack:");
  LogHere(1);
}

void OnTerminate() {
  {
    std::lock_guard lock(g_mutex);
    std::string reason = "std::terminate()";
    if (std::exception_ptr current = std::current_exception()) {
      try {
        std::rethrow_exception(current);
      } catch (const std::exception& e) {
        reason = std::format("an uncaught {}: {}", typeid(e).name(), e.what());
      } catch (...) {
        reason = "an uncaught exception that isn't a std::exception";
      }
    }
    SBX_LOG_ERROR("crash: {}; the native stack:", reason);
    LogHere(1);
  }
  std::signal(SIGABRT, SIG_DFL);  // logged already
  std::abort();
}

}  // namespace

void Install() {
  std::signal(SIGABRT, OnAbort);
  std::set_terminate(OnTerminate);
#if defined(_WIN32)
  SetUnhandledExceptionFilter(Unhandled);
#endif
}

}  // namespace debug::crash_log
