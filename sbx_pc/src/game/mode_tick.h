// Mode tick helpers other native code calls.

#pragma once

#include "game/guest_types.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

// The two screen fade layers, layer 1 drawn over layer 0. A fade in takes
// the alpha from 255 down to 0 over its passes, a fade out up to 255
// (ScreenFades::Update, every pass of Modes::Tick).
struct ScreenFades {
  static constexpr int kLayers = 2;

  struct Color {
    i32_be red, green, blue;
  };

  i32_be out_duration[kLayers];
  i32_be in_duration[kLayers];
  Color colors[kLayers];
  i32_be alpha[kLayers];
  i32_be in_count[kLayers];  // Passes left.
  i32_be out_count[kLayers];
};
GUEST_OFFSET(ScreenFades, colors, 16);
GUEST_OFFSET(ScreenFades, alpha, 40);
GUEST_OFFSET(ScreenFades, out_count, 56);
GUEST_SIZE(ScreenFades, 64);
constexpr uint32_t kScreenFades = 0x82694D8C;

void ScreenFadesFadeIn(int32_t passes, int32_t red, int32_t green, int32_t blue, uint32_t layer);
void ScreenFadesFadeOut(int32_t passes, int32_t red, int32_t green, int32_t blue, uint32_t layer);

}  // namespace game
