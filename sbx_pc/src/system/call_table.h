// SBX's call table: each guest function address SBX has native code for, and
// the C++ function that answers it. Generated at build time from the native
// code (tools/derex/call_table.py: every REX_FUNC(sub_X) and every macro that
// defines one), so a new override is in the table without a hand edit.
//
// While ReXGlue is linked the SDK's function table still dispatches; this table
// is checked against it at start-up with --check_call_table. After the cut it
// is the dispatch: what an address called by value turns into.
//
// After the cut (design, C0 4.3):
// - g.CallAddress(a) and g.CallVirtual(object, slot) look the address up here
//   (a flat array over the code range, built at start from kEntries); an
//   address with no entry logs "call to <a> (<name>) from <caller>: no native
//   function" and stops.
// - Thread starts (ExCreateThread's start routine), APC routines, the audio
//   output's callback and the tiling workers' function go through the same
//   lookup.
// - Import thunks: their addresses (the image map's import list) map to SBX's
//   import answers, added beside kEntries when the kernel is SBX's.
// - g.Call(sub_X, ...) into native code doesn't need the table; it becomes a
//   direct C++ call file by file.

#pragma once

#include <rex/ppc/func.h>

#include <cstddef>
#include <cstdint>
#include <functional>

namespace sbx::call_table {

struct Entry {
  uint32_t address;
  PPCFunc* function;
  const char* name;  // docs/functions.md's name, "" when it has none
};

// Sorted by address (call_table_entries.cpp, generated).
extern const Entry kEntries[];
extern const size_t kEntryCount;

// Every recompiled function and its original (call_table_originals.cpp,
// generated): only for the check, it tells an override from the original. Goes
// at the cut.
struct Original {
  uint32_t address;
  PPCFunc* function;
};
extern const Original kOriginals[];
extern const size_t kOriginalCount;

// The generated code's functions with names of their own rather than sub_X
// (call_table_originals.cpp, generated from generated/default/sbx_init.cpp):
// xstart, the register save and restore helpers and the import thunks, each
// as ReXGlue's function table registers it. With kOriginals and kEntries they
// make the function table whole without ReXGlue's (guest/kernel/title.cpp).
// Goes at the cut.
extern const Entry kGeneratedNamed[];
extern const size_t kGeneratedNamedCount;

// The entry for `address`, or null.
const Entry* Find(uint32_t address);

// With --check_call_table: compares the table with the SDK's function table and
// logs every difference. Call once the image is loaded (the SDK's table is full).
void CheckAgainstSdk();

// The check on any dispatcher: `dispatch` gives the function an indirect call
// to an address reaches, `trap` what it gives for an address it has nothing
// for. Logs the first differences of each kind.
struct CheckResult {
  size_t same = 0;        // entries dispatched to their own function
  size_t unsorted = 0;    // entries out of order or twice
  size_t other = 0;       // entries dispatched to another function
  size_t missing = 0;     // entries the dispatcher has nothing for
  size_t not_listed = 0;  // overridden addresses with no entry
  size_t not_linked = 0;  // entries whose address still runs the original
  bool aliases_unknown = false;  // overrides couldn't be told from originals
  bool clean() const { return unsorted + other + missing + not_listed + not_linked == 0; }
};
CheckResult Check(const std::function<PPCFunc*(uint32_t)>& dispatch, PPCFunc* trap);

}  // namespace sbx::call_table
