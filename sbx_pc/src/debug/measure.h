// The cut's measures: what still runs through ReXGlue in a play run.
//
// - --log_recompiled: the first call of each recompiled function (the
//   generated code's own, not an override of ours), with its caller.
// - --log_originals: each original (the recompiled function at an address we
//   override) that a port or wrapper still runs, with its inputs the first
//   time; every call counted.
// - --log_imports: each kernel and XAM import's first call and its callers;
//   every call counted.
// Counts go to the log every minute (when they changed) and at exit.
//
// The hooks are only built with the CMake option SBX_MEASURE (entry_hook.h
// around every generated function, import_hooks.cpp over every import), so a
// normal build pays nothing; the settings exist in every build and say so
// when the hooks aren't there.

#pragma once

#include <atomic>
#include <cstdint>

struct PPCContext;

namespace measure {

using Function = void(PPCContext&, uint8_t*);

// One generated function, a static in its entry (entry_hook.h).
struct FunctionEntry {
  enum Kind : uint8_t { kUnknown, kRecompiled, kOriginal };

  constexpr explicit FunctionEntry(const char* function_name) : name(function_name) {}

  const char* name;  // "sub_82090000", or a register save or restore helper's name
  std::atomic<uint8_t> kind{kUnknown};
  std::atomic<uint64_t> calls{0};  // counted for originals
  FunctionEntry* next = nullptr;   // the entries seen, newest first
};

// The first call: finds whether `self` (the generated function) is still the
// one at its address, logs, and lists the entry.
void FirstEntry(FunctionEntry& entry, const PPCContext& ctx, const void* self);

inline void Entered(FunctionEntry& entry, const PPCContext& ctx, const void* self) {
  if (entry.kind.load(std::memory_order_acquire) == FunctionEntry::kUnknown) {
    FirstEntry(entry, ctx, self);
  }
  if (entry.kind.load(std::memory_order_relaxed) == FunctionEntry::kOriginal) {
    entry.calls.fetch_add(1, std::memory_order_relaxed);
  }
}

// One import, a static in its hook (import_hooks.cpp).
struct ImportEntry {
  static constexpr int kCallers = 8;

  constexpr explicit ImportEntry(const char* import_name) : name(import_name) {}

  const char* name;  // "KeTlsGetValue"
  std::atomic<Function*> sdk{nullptr};  // ReXGlue's answer
  std::atomic<uint64_t> calls{0};
  std::atomic<uint32_t> callers[kCallers] = {};  // the first distinct return addresses
  std::atomic<uint32_t> more_callers{0};
  ImportEntry* next = nullptr;
};

// The first call: finds ReXGlue's answer by name (or logs and stops) and
// lists the entry.
Function* FirstImportCall(ImportEntry& entry, const PPCContext& ctx);

// Records the caller (lr) the first time it's seen; logs it with --log_imports.
void NoteImportCaller(ImportEntry& entry, const PPCContext& ctx);

inline Function* ImportCalled(ImportEntry& entry, const PPCContext& ctx) {
  Function* sdk = entry.sdk.load(std::memory_order_acquire);
  if (!sdk) {
    sdk = FirstImportCall(entry, ctx);
  }
  entry.calls.fetch_add(1, std::memory_order_relaxed);
  NoteImportCaller(entry, ctx);
  return sdk;
}

// Start-up, once settings are read: says whether this build has the hooks,
// and starts the minute's summaries when it does.
void Start();

}  // namespace measure
