// The options screen's load and save pages (pages 9 and 10).

#pragma once

#include "game/guest_types.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

// The options screen ([0x826C7F20]), as far as the load and save pages use
// it. Dialog: 0 question, 1 note, 2 wait; kind picks which question or note.
struct OptionsScreen {
  u32_be unknown_0;
  u32_be context;      // By the mode: 1 the garage (type 2), 0 the title (4), 4 type 8.
  u32_be track_shown;  // 1: the sound page's music track row is shown.
  // The career panel's figures (from player 0's save).
  uint8_t player_name[20];  // SaveData +8's 20 bytes.
  u32_be money;             // SaveData::unknown_6116.
  i32_be weekday;           // The day's picture: the day % 7.
  i32_be day_shown;         // The day, at most 999.
  // The current settings (the edits' layout).
  i32_be current_hud[4];
  i32_be current_music_volume;
  i32_be current_effects_volume;
  i32_be current_sliders[3];
  i32_be current_sliders_2p[3];
  i32_be current_buttons[13];
  i32_be current_buttons_2p[13];
  i32_be current_analog[7];
  i32_be current_analog_2p[7];
  // The settings being edited (a 208-byte block: the current settings are
  // at +44, the defaults at +460).
  i32_be hud[4];          // The HUD page's on (1) and off (0) values.
  i32_be music_volume;    // 0 to 15.
  i32_be effects_volume;
  i32_be sliders[3];      // -10 to 10.
  i32_be sliders_2p[3];   // Player 1's (the controller options).
  i32_be buttons[13];     // Button codes (Controls::ButtonIndex).
  i32_be buttons_2p[13];
  i32_be analog[7];     // The analog page's slots, player 0.
  i32_be analog_2p[7];  // Player 1's (the controller options).
  i32_be defaults[52];  // The defaults, in the edits' layout (Settings::Read).
  i32_be load_dialog_shown;  // The load page's dialog shown (load_dialog the next).
  i32_be load_dialog;
  i32_be load_kind;
  i32_be load_ticks;
  u32_be unknown_684;
  i32_be save_dialog_shown;
  i32_be save_dialog;
  i32_be save_kind;
  i32_be save_ticks;
  u32_be unknown_704;
  u32_be bottom_column;  // A page's last row: which of OK and Default is picked.
  u32_be category;  // The category list's row last opened.
  i32_be buttons_step;  // The buttons page's last left (-1) or right (1).
  u32_be unknown_720;
  i32_be analog_step;  // The analog page's.
  u32_be unknown_728;
  i32_be wait_ticks;      // Options::Wait's passes.
  i32_be music_track;     // The sound page's track row.
  i32_be preview_track;   // The track to preview (-1 none).
  i32_be preview_loaded;  // The track the preview loaded (-1 none).
  i32_be preview_state;   // The preview's steps (options_pages.cpp's PreviewState).
  u32_be menu_music;      // The menu music's cue, played again after a preview.
  u32_be dialog_cancelled;  // Options::OnDialogCancel's: the load or save page closes.
  u32_be page_closing;
};
GUEST_OFFSET(OptionsScreen, load_dialog, 672);
GUEST_OFFSET(OptionsScreen, save_dialog, 692);
GUEST_OFFSET(OptionsScreen, page_closing, 760);
GUEST_OFFSET(OptionsScreen, player_name, 12);
GUEST_OFFSET(OptionsScreen, money, 32);
GUEST_OFFSET(OptionsScreen, day_shown, 40);
GUEST_OFFSET(OptionsScreen, current_hud, 44);
GUEST_OFFSET(OptionsScreen, defaults, 460);
GUEST_OFFSET(OptionsScreen, current_buttons, 92);
GUEST_OFFSET(OptionsScreen, current_analog, 196);
GUEST_OFFSET(OptionsScreen, current_analog_2p, 224);
GUEST_OFFSET(OptionsScreen, hud, 252);
GUEST_OFFSET(OptionsScreen, load_dialog_shown, 668);
GUEST_OFFSET(OptionsScreen, save_dialog_shown, 688);
GUEST_OFFSET(OptionsScreen, category, 712);
GUEST_OFFSET(OptionsScreen, wait_ticks, 732);
GUEST_OFFSET(OptionsScreen, dialog_cancelled, 756);
GUEST_OFFSET(OptionsScreen, music_volume, 268);
GUEST_OFFSET(OptionsScreen, sliders, 276);
GUEST_OFFSET(OptionsScreen, sliders_2p, 288);
GUEST_OFFSET(OptionsScreen, buttons, 300);
GUEST_OFFSET(OptionsScreen, buttons_2p, 352);
GUEST_OFFSET(OptionsScreen, analog, 404);
GUEST_OFFSET(OptionsScreen, analog_2p, 432);
GUEST_OFFSET(OptionsScreen, bottom_column, 708);
GUEST_OFFSET(OptionsScreen, buttons_step, 716);
GUEST_OFFSET(OptionsScreen, analog_step, 724);

}  // namespace game
