// The options screen's load and save pages (pages 9 and 10).

#pragma once

#include "game/guest_types.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

// The options screen ([0x826C7F20]), as far as the load and save pages use
// it. Dialog: 0 question, 1 note, 2 wait; kind picks which question or note.
struct OptionsScreen {
  uint8_t unknown_0[672];
  i32_be load_dialog;
  i32_be load_kind;
  i32_be load_ticks;
  uint8_t unknown_684[8];
  i32_be save_dialog;
  i32_be save_kind;
  i32_be save_ticks;
  uint8_t unknown_704[56];
  u32_be page_closing;
};
GUEST_OFFSET(OptionsScreen, load_dialog, 672);
GUEST_OFFSET(OptionsScreen, save_dialog, 692);
GUEST_OFFSET(OptionsScreen, page_closing, 760);

}  // namespace game
