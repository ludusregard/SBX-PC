// SBX's XACT runtime (xact_runtime.cpp): the calls native code makes by name.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

// XACTCreateEngine (sub_825A4B68): SBX's engine, made once, into `out`.
// Returns the HRESULT.
int32_t CreateXactEngine(guest::Guest& g, uint32_t flags, guest::u32_be* out);

}  // namespace game
