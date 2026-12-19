// The handle table's link to ReXGlue (handle_link.cpp): what SBX's handle
// calls still ask of it until the cut. ReXGlue's kernel keeps its own object
// table (its threads, and the objects of its answers that still run); SBX
// asks whether a handle is one of those, and finds the kernel's object type
// records in the guest globals ReXGlue's kernel set up.

#pragma once

#include <cstdint>

namespace guest::kernel::handle_link {

// Whether ReXGlue's table holds a live object at `handle` (never for the
// pseudo handles); for an enumerator, one of that kind.
bool SdkHolds(uint32_t handle);
bool SdkHoldsEnumerator(uint32_t handle);

// The kernel's event and timer object types (the guest globals' records):
// what ObReferenceObjectByHandle compares a caller's type with.
uint32_t EventObjectType();
uint32_t TimerObjectType();

// A ReXGlue answer that ran on one of SBX's threads with the handles group on
// (an object ReXGlue still holds): logged once per import, with its caller.
void NoteSdkAnswer(const char* import, uint32_t caller);

}  // namespace guest::kernel::handle_link
