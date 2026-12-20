// Shift-JIS to Unicode (text_encoding.cpp).

#pragma once

#include <cstdint>

namespace game {

// The mbtowc table's lookup (sub_82581DD0): `code` the two bytes (lead in
// bits 8 to 15, 0 for one byte); the character.
uint16_t ShiftJisCodeToUnicode(uint32_t code);

}  // namespace game
