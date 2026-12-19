// The cut's measures (measure.h).

#include "debug/measure.h"

#include "base/log.h"
#include "base/settings.h"
#include "guest.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef SBX_MEASURE
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

SBX_SETTING_BOOL(log_recompiled, false, "Logging", "Measures",
                 "The first call of each recompiled function, with its caller (needs a build "
                 "with SBX_MEASURE).");
SBX_SETTING_BOOL(log_originals, false, "Logging", "Measures",
                 "Each original a port or wrapper still runs: its first call with its inputs, "
                 "and its calls counted (needs a build with SBX_MEASURE).");
SBX_SETTING_BOOL(log_imports, false, "Logging", "Measures",
                 "Each kernel and XAM import's first call and callers, its calls counted (needs "
                 "a build with SBX_MEASURE).");

namespace measure {

namespace {

#ifdef SBX_MEASURE
constexpr bool kBuilt = true;
#else
constexpr bool kBuilt = false;
#endif

constexpr auto kSummaryPeriod = std::chrono::seconds(60);

std::mutex& ListMutex() {
  static std::mutex mutex;
  return mutex;
}

// Newest first; written under ListMutex.
std::atomic<FunctionEntry*> g_functions{nullptr};
std::atomic<ImportEntry*> g_imports{nullptr};
std::atomic<uint32_t> g_recompiled_seen{0};

uint32_t ThreadNumber() {
  static std::atomic<uint32_t> next{1};
  thread_local uint32_t number = next.fetch_add(1, std::memory_order_relaxed);
  return number;
}

uint32_t Caller(const PPCContext& ctx) {
  return uint32_t(ctx.lr);
}

// The address in a "sub_XXXXXXXX" name; 0 for the register save and restore
// helpers.
uint32_t AddressOf(std::string_view name) {
  if (!name.starts_with("sub_") || name.size() != 12) {
    return 0;
  }
  uint32_t address = 0;
  for (char c : name.substr(4)) {
    address <<= 4;
    if (c >= '0' && c <= '9') {
      address |= uint32_t(c - '0');
    } else if (c >= 'A' && c <= 'F') {
      address |= uint32_t(c - 'A' + 10);
    } else if (c >= 'a' && c <= 'f') {
      address |= uint32_t(c - 'a' + 10);
    } else {
      return 0;
    }
  }
  return address;
}

// The function each address resolves to in the program: an override of ours
// or the generated function itself. Built once, under ListMutex.
const std::unordered_map<uint32_t, const void*>& Resolved() {
  static std::unordered_map<uint32_t, const void*>* resolved = [] {
    auto* map = new std::unordered_map<uint32_t, const void*>;
    for (const PPCFuncMapping* m = PPCFuncMappings; m->guest != 0; ++m) {
      (*map)[uint32_t(m->guest)] = reinterpret_cast<const void*>(m->host);
    }
    return map;
  }();
  return *resolved;
}

void LogInputs(const FunctionEntry& entry, const PPCContext& ctx) {
  SBX_LOG_INFO(
      "measure: original {} runs from 0x{:08X} (t{}): r3 0x{:08X} r4 0x{:08X} r5 0x{:08X} "
      "r6 0x{:08X} r7 0x{:08X} r8 0x{:08X} r9 0x{:08X} r10 0x{:08X} f1 {} f2 {} f3 {} f4 {} "
      "r1 0x{:08X}",
      entry.name, Caller(ctx), ThreadNumber(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
      ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32, ctx.f1.f64, ctx.f2.f64, ctx.f3.f64,
      ctx.f4.f64, ctx.r1.u32);
}

// Each counted entry whose count changed since the last summary.
void Summarize(const char* when) {
  struct Line {
    std::string text;
    uint64_t calls;
  };
  std::vector<Line> lines;
  static std::unordered_map<const void*, uint64_t>* last = new std::unordered_map<const void*, uint64_t>;
  std::lock_guard lock(ListMutex());
  if (SBX_GET(log_originals)) {
    for (FunctionEntry* e = g_functions.load(); e; e = e->next) {
      const uint64_t calls = e->calls.load(std::memory_order_relaxed);
      if (e->kind.load() != FunctionEntry::kOriginal || (*last)[e] == calls) {
        continue;
      }
      (*last)[e] = calls;
      lines.push_back({std::format("original {}: {} calls", e->name, calls), calls});
    }
  }
  if (SBX_GET(log_imports)) {
    for (ImportEntry* e = g_imports.load(); e; e = e->next) {
      const uint64_t calls = e->calls.load(std::memory_order_relaxed);
      if ((*last)[e] == calls) {
        continue;
      }
      (*last)[e] = calls;
      std::string callers;
      for (const auto& caller : e->callers) {
        if (const uint32_t at = caller.load(std::memory_order_relaxed)) {
          callers += std::format(" 0x{:08X}", at);
        }
      }
      if (const uint32_t more = e->more_callers.load(std::memory_order_relaxed)) {
        callers += std::format(" (+{} calls from others)", more);
      }
      lines.push_back({std::format("import {}: {} calls; callers{}", e->name, calls, callers),
                       calls});
    }
  }
  std::sort(lines.begin(), lines.end(),
            [](const Line& a, const Line& b) { return a.calls > b.calls; });
  if (SBX_GET(log_recompiled)) {
    SBX_LOG_INFO("measure ({}): {} recompiled functions called so far", when,
                 g_recompiled_seen.load());
  }
  for (const Line& line : lines) {
    SBX_LOG_INFO("measure ({}): {}", when, line.text);
  }
}

bool AnyOn() {
  return SBX_GET(log_recompiled) || SBX_GET(log_originals) || SBX_GET(log_imports);
}

}  // namespace

void FirstEntry(FunctionEntry& entry, const PPCContext& ctx, const void* self) {
  std::lock_guard lock(ListMutex());
  if (entry.kind.load(std::memory_order_relaxed) != FunctionEntry::kUnknown) {
    return;  // another thread's first call
  }
  FunctionEntry::Kind kind = FunctionEntry::kRecompiled;
  if (const uint32_t address = AddressOf(entry.name)) {
    auto it = Resolved().find(address);
    if (it != Resolved().end() && it->second != self) {
      kind = FunctionEntry::kOriginal;
    }
  }
  entry.next = g_functions.load(std::memory_order_relaxed);
  g_functions.store(&entry, std::memory_order_release);
  if (kind == FunctionEntry::kOriginal) {
    if (SBX_GET(log_originals)) {
      LogInputs(entry, ctx);
    }
  } else {
    const uint32_t seen = g_recompiled_seen.fetch_add(1, std::memory_order_relaxed) + 1;
    if (SBX_GET(log_recompiled)) {
      SBX_LOG_INFO("measure: recompiled {} first called from 0x{:08X} (t{}, {} so far)",
                   entry.name, Caller(ctx), ThreadNumber(), seen);
    }
  }
  entry.kind.store(kind, std::memory_order_release);
}

Function* FirstImportCall(ImportEntry& entry, const PPCContext& ctx) {
  std::lock_guard lock(ListMutex());
  if (Function* sdk = entry.sdk.load(std::memory_order_acquire)) {
    return sdk;  // another thread's first call
  }
  const std::string symbol = std::string("__imp__") + entry.name;
  void* found = nullptr;
#ifdef SBX_MEASURE
#ifdef _WIN32
  if (HMODULE runtime = GetModuleHandleA("rexruntime.dll")) {
    found = reinterpret_cast<void*>(GetProcAddress(runtime, symbol.c_str()));
  }
#else
  found = dlsym(RTLD_NEXT, symbol.c_str());
#endif
#endif
  if (!found) {
    SBX_LOG_ERROR("measure: ReXGlue's {} wasn't found; the game can't go on", symbol);
    std::abort();
  }
  entry.next = g_imports.load(std::memory_order_relaxed);
  g_imports.store(&entry, std::memory_order_release);
  Function* sdk = reinterpret_cast<Function*>(found);
  entry.sdk.store(sdk, std::memory_order_release);
  return sdk;
}

void NoteImportCaller(ImportEntry& entry, const PPCContext& ctx) {
  const uint32_t caller = Caller(ctx);
  for (auto& slot : entry.callers) {
    uint32_t held = slot.load(std::memory_order_relaxed);
    if (held == caller) {
      return;
    }
    if (held == 0 && slot.compare_exchange_strong(held, caller, std::memory_order_relaxed)) {
      if (SBX_GET(log_imports)) {
        SBX_LOG_INFO("measure: import {} {} from 0x{:08X} (t{})", entry.name,
                     &slot == &entry.callers[0] ? "first called" : "also called", caller,
                     ThreadNumber());
      }
      return;
    }
    if (held == caller) {
      return;  // another thread wrote the same caller first
    }
  }
  entry.more_callers.fetch_add(1, std::memory_order_relaxed);
}

void Start() {
  if (!kBuilt) {
    if (AnyOn()) {
      SBX_LOG_WARN("measure: --log_recompiled, --log_originals and --log_imports need a build "
                   "with the CMake option SBX_MEASURE=ON; this one has no hooks");
    }
    return;
  }
  SBX_LOG_INFO("measure: this build has the entry and import hooks (SBX_MEASURE)");
  static bool started = false;
  if (started) {
    return;
  }
  started = true;
  std::atexit([] {
    if (AnyOn()) {
      Summarize("exit");
    }
  });
  std::thread([] {
    for (;;) {
      std::this_thread::sleep_for(kSummaryPeriod);
      if (AnyOn()) {
        Summarize("minute");
      }
    }
  }).detach();
}

}  // namespace measure
