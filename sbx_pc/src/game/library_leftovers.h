// The last library functions as native code (library_leftovers.cpp,
// --native_library_leftovers).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game::library {

// The setting.
bool On();

// memcpy (sub_8258CB90): forward, in the library's words and order, so an
// overlapping copy gives the original's bytes.
void CopyMemory(uint32_t to, uint32_t from, uint32_t count);

// The graphics library's matrix multiply (sub_822B36E0): out = a x b, each
// 16 floats at any alignment; the vector unit's flush to zero left on, as the
// library leaves it. Keeps `out` in the caller's word at +20 of the stack, as
// the library does. Returns `out` (read back from that word).
uint32_t MatrixMultiply(guest::Guest& g, uint32_t out, uint32_t a, uint32_t b);
// The graphics library's transpose (sub_822B38C0): out = m transposed, the
// same way.
uint32_t MatrixTranspose(guest::Guest& g, uint32_t out, uint32_t m);

}  // namespace game::library
