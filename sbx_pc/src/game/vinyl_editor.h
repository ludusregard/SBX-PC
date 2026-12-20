// The vinyl editor's pages (vinyl_editor.cpp) for native callers.

#pragma once

#include "game/guest_types.h"

namespace game {

struct TuningScreen;

// TuningScreen::SwapLayerRecords (sub_821FB658): two of the page's saved
// layer records swapped.
void SwapLayerRecords(guest::Guest& g, TuningScreen* screen, int32_t a, int32_t b);

}  // namespace game
