// The paint swatches (paint_swatches.cpp): Swatch::SetColor, wrapped, by name;
// it sets the registers its native reads, as a call would.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace hooks {

// Swatch::SetColor: the row and its record (sub_8217F160)
void PaintSwatches_SetColor(guest::Guest& g, uint32_t row, uint32_t record_address);

}  // namespace hooks
