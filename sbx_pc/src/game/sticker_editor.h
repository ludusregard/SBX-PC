// The sticker editor (sticker_editor.cpp): the calls other files make.

#pragma once

#include "game/guest_types.h"

namespace game {

struct TuningScreen;

// TuningScreen::AnimateStickerEditMenu and AnimateStickerAreas (sub_821F7088,
// sub_821F8820): the edit page's menu and the stand's areas, shown or hidden.
void AnimateStickerEditMenu(guest::Guest& g, TuningScreen* screen, bool show);
void AnimateStickerAreas(guest::Guest& g, TuningScreen* screen, bool show);
// TuningScreen::ShowSlotNode (sub_821F6390): slot `slot`'s node for its
// sticker; `current` the slot shown alone.
void ShowSlotNode(guest::Guest& g, TuningScreen* screen, int32_t sticker, int32_t slot,
                  int32_t current);
// TuningScreen::ShowSlotImage (sub_821F8720): the slot's texture for the
// sticker (-1 none).
void ShowSlotImage(guest::Guest& g, TuningScreen* screen, int32_t sticker, int32_t slot);
// TuningScreen::AnimateStickerSlots (sub_821F6D70)
void AnimateStickerSlots(guest::Guest& g, TuningScreen* screen, bool show);

}  // namespace game
