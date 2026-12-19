// SBX's call table: each guest function address SBX has native code for, and
// the C++ function that answers it. Generated at build time from the native
// code (tools/derex/call_table.py: every GUEST_FUNC(sub_X) and every macro that
// defines one), so a new function is in the table without a hand edit.
//
// It is the dispatch for every call by address: g.CallAddress and
// g.CallVirtual, GUEST_CALL_INDIRECT, thread starts, queued calls, the audio
// output's mixer and the tiling workers' function (guest::CallIndirect). An
// address with no entry logs "call to <address> (<name>) from <caller>: no
// native function" and stops.

#pragma once

#include "guest/context.h"

#include <cstddef>
#include <cstdint>

namespace sbx::call_table {

struct Entry {
  uint32_t address;
  PPCFunc* function;
  const char* name;  // docs/functions.md's name, "" when it has none
};

// Sorted by address (call_table_entries.cpp, generated).
extern const Entry kEntries[];
extern const size_t kEntryCount;

// The entry for `address`, or null.
const Entry* Find(uint32_t address);

}  // namespace sbx::call_table
