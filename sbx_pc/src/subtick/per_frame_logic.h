// Game logic the game runs from Draw (or during Update along with drawing),
// kept to once a tick with --subtick.

#pragma once

#include "guest.h"

namespace subtick {

// Main thread, before Race::DrawStep on every pass in a race, after pass 0
// is built for the frame.
void PerFrameLogic_RecordRaceOverlays(PPCContext& ctx, uint8_t* base);

// Main thread, on a render-only pass in the menus: redraws the last logic
// pass's UI movie updates from the state each had then.
void PerFrameLogic_RedrawMenuUiMovies(PPCContext& ctx, uint8_t* base);

}  // namespace subtick
