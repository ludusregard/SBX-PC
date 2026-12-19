// The options screen's page input (Options::Draw's pages 1 to 8): each
// page's cursor, its left and right changes, accept and back; the screen's
// start, the sound page's step and the button clash checks
// (--native_front_end, defined in title_screen.cpp). Update's steps are in
// options_page_steps.cpp.

#include "game/options_pages.h"

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/menu.h"
#include "game/options_load_save.h"
#include "game/race_screens.h"

#include <cstddef>

SBX_SETTING_DECLARE(bool, native_front_end);

namespace {

using game::kNoPage;
using game::MenuCursor;
using game::OptionsScreen;
using game::ScreenPages;
using game::StartTransition;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

bool On() { return SBX_GET(native_front_end); }

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
OptionsScreen* Options() { return At<OptionsScreen>(Global(game::kOptionsScreen)); }
OptionsScreen* ControllerSettings() { return At<OptionsScreen>(Global(game::kControllerSettings)); }
MenuCursor* Cursor() { return At<MenuCursor>(Global(game::kOptionsCursor)); }
ScreenPages* Pages() { return At<ScreenPages>(Global(game::kOptionsPages)); }
ScreenPages* ControllerPages() { return At<ScreenPages>(Global(game::kControllerPages)); }

// MenuSound::Play's sounds.
constexpr uint32_t kAcceptSound = 0;
constexpr uint32_t kBackSound = 2;
constexpr uint32_t kRefuseSound = 3;
constexpr uint32_t kMoveSound = 4;

void Sound(Guest& g, uint32_t sound) { game::PlayMenuSound(g, sound); }
bool Pressed(Guest& g, uint32_t action) { return game::MenuCursorPressed(g, Cursor(), action); }

using game::ShowPage;

// Accept on a row other than the bottom one moves the cursor to the
// bottom row (OK or Default, `column` picked) with the page's move step.
void MoveToBottomRow(int32_t bottom_row, uint32_t column) {
  MenuCursor* cursor = Cursor();
  cursor->previous_row = int32_t(cursor->row);
  cursor->row = bottom_row;
  Options()->bottom_column = column;
}

template <size_t N>
void CopyValues(i32_be (&to)[N], const i32_be* from) {
  for (size_t i = 0; i < N; i++) {
    to[i] = from[i];
  }
}
template <size_t N>
void CopyValues(i32_be* to, const i32_be (&from)[N]) {
  for (size_t i = 0; i < N; i++) {
    to[i] = from[i];
  }
}

using game::CopyBlock;

// The defaults' places in OptionsScreen::defaults (the edits' layout).
constexpr size_t kDefaultHud = 0;
constexpr size_t kDefaultVolumes = 4;
constexpr size_t kDefaultSliders = 6;
constexpr size_t kDefaultButtons = 12;
constexpr size_t kDefaultAnalog = 38;

// SoundOptions::SetEffectsVolume and SetMusicVolume (menu_sounds.cpp): the
// level as a signed byte.
void SetEffectsVolume(Guest& g, int32_t level) {
  g.Call(sub_821B80C8, int32_t(int8_t(level)));
}
void SetMusicVolume(Guest& g, int32_t level) {
  g.Call(sub_821B8198, int32_t(int8_t(level)));
}

// The audio manager's StopCue (slot 13), handed the bank and cue as words
// of the caller's frame.
constexpr uint32_t kAudioManager = 0x826B5960;
constexpr uint32_t kStopCueSlot = 13;

// The settings' list order of the buttons (the save's 7th and 10th
// swapped), as Options::HasButtonClash reads them.
constexpr uint8_t kButtonListOrder[13] = {0, 1, 2, 3, 4, 5, 6, 10, 8, 9, 7, 11, 12};

// Two rows of the button list hold the same button.
bool ButtonClash(const i32_be (&buttons)[13]) {
  int32_t list[13];
  for (size_t i = 0; i < 13; i++) {
    list[i] = buttons[kButtonListOrder[i]];
  }
  for (int32_t i = 1; i < 13; i++) {
    for (int32_t j = i; j < 13; j++) {
      if (list[i - 1] == list[j]) {
        return true;
      }
    }
  }
  return false;
}

}  // namespace

namespace game {

// Options::HasButtonClash (sub_821B8D50) and ControllerOptions's
// (sub_821B99E8).
bool HasButtonClash() { return ButtonClash(Options()->buttons); }
bool HasControllerButtonClash() { return ButtonClash(ControllerSettings()->buttons_2p); }

// Options::StepSound: left and right on the sound page: the volumes (0 to
// 15), OK or Default, the music track (0 to 16, wrapping). True when it
// changed.
bool StepSound() {
  const MenuCursor* cursor = Cursor();
  const int32_t side = cursor->side;
  const uint32_t row = uint32_t(int32_t(cursor->row));
  if (side != -1 && side != 1) {
    return false;
  }
  // A volume one step on: a step past 0 or 15 is put back and doesn't count.
  auto step_volume = [&](i32_be OptionsScreen::*volume) {
    OptionsScreen* options = Options();
    options->*volume = options->*volume + side;
    const int32_t level = Options()->*volume;
    if (side == -1 && level < 0) {
      Options()->*volume = 0;
      return false;
    }
    if (side == 1 && level > 15) {
      Options()->*volume = 15;
      return false;
    }
    return true;
  };
  switch (row) {
    case 0:
      return step_volume(&OptionsScreen::music_volume);
    case 1:
      return step_volume(&OptionsScreen::effects_volume);
    case 2: {
      const uint32_t from = side == -1 ? 1 : 0;
      if (Options()->bottom_column != from) {
        return false;
      }
      Options()->bottom_column = 1 - from;
      return true;
    }
    case 3: {
      OptionsScreen* options = Options();
      options->music_track = options->music_track + side;
      const int32_t track = Options()->music_track;
      if (side == -1 && track < 0) {
        Options()->music_track = 16;
      } else if (side == 1 && track > 16) {
        Options()->music_track = 0;
      }
      return true;
    }
    default:
      return false;
  }
}

// Options::Start (state 4): the settings read, the movie set up, the fade
// in step (then the categories), and the mode told the options are open.
void OptionsStart(Guest& g, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, for its callees.
  ReadSettings(g);
  Options()->category = 0;
  SetUpOptionsMovie(g);
  StartTransition(Pages(), 3, 4, kOptionsPageCategories);
  // The mode's "options open" message.
  uint32_t message;
  switch (Global(kGameMode)) {
    case ModeTypes::kGarage: message = 16; break;
    case ModeTypes::kTitle: message = 12; break;
    case ModeTypes::kType6: message = 27; break;
    case ModeTypes::kType7: message = 24; break;
    case ModeTypes::kType8: message = 23; break;
    default: return;
  }
  QueueMessage(dispatcher, message);
}

// Page 1, Options::HudPage: up and down (step 10), the values (step 11);
// accept on OK keeps the edits and closes (step 12 after a wait), on
// Default takes the defaults, elsewhere moves to OK; back drops the edits.
void OptionsHudPage(Guest& g) {
  constexpr int32_t kPage = 1;
  constexpr int32_t kBottomRow = 4;
  guest::StackFrame frame(g.ctx, 96);  // The original's, for its callees.
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    Sound(g, kMoveSound);
    StartTransition(Pages(), 10, kNoPage, kPage);
  } else if (StepHud()) {
    Sound(g, kMoveSound);
    StartTransition(Pages(), 11, kNoPage, kPage);
  } else if (Pressed(g, kMenuAccept)) {
    Sound(g, kAcceptSound);
    OptionsScreen* options = Options();
    const int32_t row = Cursor()->row;
    if (row == kBottomRow && options->bottom_column == 1) {
      CopyValues(options->current_hud, options->hud);
      ShowHudValues();
      StartTransition(Pages(), kOptionsStepWait, 12, kNoPage);
    } else if (row == kBottomRow && options->bottom_column == 0) {
      CopyValues(options->hud, &options->defaults[kDefaultHud]);
      ShowHudValues();
    } else {
      MoveToBottomRow(kBottomRow, 1);
      StartTransition(Pages(), 10, kNoPage, kPage);
    }
  } else if (Pressed(g, kMenuCancel)) {
    Sound(g, kBackSound);
    OptionsScreen* options = Options();
    CopyValues(options->hud, options->current_hud);
    ShowHudValues();
    StartTransition(Pages(), kOptionsStepWait, 12, kNoPage);
  }
}

// Page 2, Options::SoundPage: up and down (step 14), the values (step 15,
// the volumes heard at once); accept on OK keeps them and closes (page 13,
// the preview stopped), on Default takes the defaults, on the music row
// stops the menu music and plays the track picked (page 12) or stops the
// one playing (page 11); back drops the edits.
void SoundPage(Guest& g) {
  constexpr int32_t kPage = kOptionsPageSound;
  constexpr int32_t kBottomRow = 2;
  constexpr int32_t kMusicRow = 3;
  guest::StackFrame frame(g.ctx, 160);  // The cues' words sit in it.
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    StartTransition(Pages(), 14, kNoPage, kPage);
    Sound(g, kMoveSound);
    return;
  }
  if (StepSound()) {
    SetEffectsVolume(g, Options()->effects_volume);
    SetMusicVolume(g, Options()->music_volume);
    Sound(g, kMoveSound);
    StartTransition(Pages(), 15, kNoPage, kPage);
    return;
  }
  // Back to the applied volumes, the preview stopped and the page closed.
  auto close_with_current = [&] {
    ShowPage(Pages(), 13);
    SetEffectsVolume(g, Options()->current_effects_volume);
    SetMusicVolume(g, Options()->current_music_volume);
  };
  if (Pressed(g, kMenuAccept)) {
    Sound(g, kAcceptSound);
    const int32_t row = Cursor()->row;
    OptionsScreen* options = Options();
    if (row == kBottomRow && options->bottom_column == 0) {
      options->current_music_volume = options->music_volume;
      options->current_effects_volume = options->effects_volume;
      ShowVolumeBars();
      Options()->preview_state = 0;
      close_with_current();
    } else if (row == kBottomRow && options->bottom_column == 1) {
      options->music_volume = options->defaults[kDefaultVolumes];
      options->effects_volume = options->defaults[kDefaultVolumes + 1];
      ShowVolumeNumbers(g);
      SetEffectsVolume(g, Options()->effects_volume);
      SetMusicVolume(g, Options()->music_volume);
    } else if (row == kMusicRow) {
      // The menu music's cues 0 to 3 (bank 1) stopped.
      constexpr int32_t kMenuMusicBank = 1;
      // The cue and bank words, a pair per cue from the frame's +80.
      struct CueWords {
        i32_be cue;
        i32_be bank;
      };
      CueWords* words = At<CueWords>(frame.Local(80));
      for (uint32_t cue = 0; cue < 4; cue++) {
        words[cue].cue = int32_t(cue);
        words[cue].bank = kMenuMusicBank;
        g.CallVirtual(At<void>(Global(kAudioManager)), kStopCueSlot, &words[cue].bank,
                      &words[cue].cue);
      }
      OptionsScreen* now = Options();
      if (now->preview_track == now->music_track) {
        now->preview_track = -1;
        Options()->preview_state = 0;
        ShowPage(Pages(), 11);
      } else {
        now->preview_state = 0;
        Options()->preview_track = int32_t(Options()->music_track);
        ShowPage(Pages(), 12);
      }
    } else {
      MoveToBottomRow(kBottomRow, 0);
      StartTransition(Pages(), 14, kNoPage, kPage);
    }
  } else if (Pressed(g, kMenuCancel)) {
    OptionsScreen* options = Options();
    options->music_volume = options->current_music_volume;
    options->effects_volume = options->current_effects_volume;
    ShowVolumeNumbers(g);
    Options()->preview_state = 0;
    close_with_current();
    Sound(g, kBackSound);
  }
}

// Pages 3 and 4, Options::SlidersPage and SlidersPage2P: up and down (steps
// 18, 22), the values (19, 23); accept on OK keeps them and closes (20, 24
// after a wait; the two players' page closes the controller options' too),
// on Default takes the defaults, elsewhere moves to OK; back drops the edits.
void SlidersPage(Guest& g, bool two_players) {
  const int32_t page = two_players ? 4 : 3;
  const int32_t move_step = two_players ? 22 : 18;
  const int32_t close_step = two_players ? 24 : 20;
  constexpr int32_t kBottomRow = 3;
  guest::StackFrame frame(g.ctx, 96);  // The original's, for its callees.
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    if (two_players) {
      Sound(g, kMoveSound);
      StartTransition(Pages(), move_step, kNoPage, page);
    } else {
      StartTransition(Pages(), move_step, kNoPage, page);
      Sound(g, kMoveSound);
    }
    return;
  }
  if (StepSliders()) {
    if (two_players) {
      Sound(g, kMoveSound);
      StartTransition(Pages(), move_step + 1, kNoPage, page);
    } else {
      StartTransition(Pages(), move_step + 1, kNoPage, page);
      Sound(g, kMoveSound);
    }
    return;
  }
  // Both players' pages close the controller options' page too.
  auto close = [&] {
    if (two_players) {
      ShowControllerSliderMarks();
      StartTransition(ControllerPages(), 3, kNoPage, kNoPage);
    }
    StartTransition(Pages(), kOptionsStepWait, close_step, kNoPage);
  };
  if (Pressed(g, kMenuAccept)) {
    Sound(g, kAcceptSound);
    const int32_t row = Cursor()->row;
    OptionsScreen* options = Options();
    if (row == kBottomRow && options->bottom_column == 0) {
      CopyValues(options->current_sliders, options->sliders);
      if (two_players) {
        OptionsScreen* now = Options();
        CopyValues(now->current_sliders_2p, now->sliders_2p);
        ShowSliderMarks2P();
      } else {
        ShowSliderMarks();
      }
      close();
    } else if (row == kBottomRow && options->bottom_column == 1) {
      CopyValues(options->sliders, &options->defaults[kDefaultSliders]);
      if (two_players) {
        ShowSliderNumbers2P(g);
      } else {
        ShowSliderNumbers(g);
      }
    } else {
      MoveToBottomRow(kBottomRow, 0);
      StartTransition(Pages(), move_step, kNoPage, page);
    }
  } else if (Pressed(g, kMenuCancel)) {
    Sound(g, kBackSound);
    OptionsScreen* options = Options();
    CopyValues(options->sliders, options->current_sliders);
    if (two_players) {
      OptionsScreen* now = Options();
      CopyValues(now->sliders_2p, now->current_sliders_2p);
      ShowSliderNumbers2P(g);
    } else {
      ShowSliderNumbers(g);
    }
    close();
  }
}

// Page 5, Options::ButtonsPage: up and down (step 26), the button (27);
// accept on OK keeps the buttons unless two rows share one and closes (step
// 1, then 28), on Default takes the defaults, elsewhere moves to OK; back
// closes (step 1 puts the buttons back).
void ButtonsPage(Guest& g) {
  constexpr int32_t kPage = 5;
  constexpr int32_t kBottomRow = 13;
  guest::StackFrame frame(g.ctx, 112);  // The original's, for its callees.
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    Sound(g, kMoveSound);
    StartTransition(Pages(), 26, kNoPage, kPage);
    return;
  }
  if (StepButtons()) {
    Sound(g, kMoveSound);
    StartTransition(Pages(), 27, kNoPage, kPage);
    return;
  }
  if (Pressed(g, kMenuAccept)) {
    const int32_t row = Cursor()->row;
    OptionsScreen* options = Options();
    if (row == kBottomRow && options->bottom_column == 0) {
      if (HasButtonClash()) {
        Sound(g, kRefuseSound);
        return;
      }
      Sound(g, kAcceptSound);
      OptionsScreen* now = Options();
      CopyBlock(g, now->current_buttons, now->buttons, sizeof(OptionsScreen::buttons));
      StartTransition(Pages(), 1, 28, kNoPage);
    } else if (row == kBottomRow && options->bottom_column == 1) {
      CopyBlock(g, options->buttons, &options->defaults[kDefaultButtons],
                sizeof(OptionsScreen::buttons));
      ShowButtonList(g);
      ShowButtonClashes(g);
      Sound(g, kAcceptSound);
    } else {
      Sound(g, kAcceptSound);
      MoveToBottomRow(kBottomRow, 0);
      StartTransition(Pages(), 26, kNoPage, kPage);
    }
  } else if (Pressed(g, kMenuCancel)) {
    Sound(g, kBackSound);
    StartTransition(Pages(), 1, 28, kNoPage);
  }
}

// Page 6, Options::ButtonsPage2P: as page 5 with player 1's buttons beside
// (steps 30, 31, 32; the controller options' page closes with step 7); back
// puts both players' buttons back here.
void ButtonsPage2P(Guest& g) {
  constexpr int32_t kPage = 6;
  constexpr int32_t kBottomRow = 13;
  guest::StackFrame frame(g.ctx, 96);  // The original's, for its callees.
  auto close = [&] {
    StartTransition(Pages(), kOptionsStepWait, 32, kNoPage);
    StartTransition(ControllerPages(), 7, kNoPage, kNoPage);
  };
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    Sound(g, kMoveSound);
    StartTransition(Pages(), 30, kNoPage, kPage);
    return;
  }
  if (StepButtons()) {
    Sound(g, kMoveSound);
    StartTransition(Pages(), 31, kNoPage, kPage);
    return;
  }
  if (Pressed(g, kMenuAccept)) {
    const int32_t row = Cursor()->row;
    OptionsScreen* options = Options();
    if (row == kBottomRow && options->bottom_column == 0) {
      if (HasButtonClash() || HasControllerButtonClash()) {
        Sound(g, kRefuseSound);
        return;
      }
      Sound(g, kAcceptSound);
      OptionsScreen* now = Options();
      CopyBlock(g, now->current_buttons, now->buttons, sizeof(OptionsScreen::buttons));
      now = Options();
      CopyBlock(g, now->current_buttons_2p, now->buttons_2p, sizeof(OptionsScreen::buttons_2p));
      close();
    } else if (row == kBottomRow && options->bottom_column == 1) {
      CopyBlock(g, options->buttons, &options->defaults[kDefaultButtons],
                sizeof(OptionsScreen::buttons));
      ShowButtonList2P(g);
      ShowButtonClashes2P(g);
      Sound(g, kAcceptSound);
    } else {
      MoveToBottomRow(kBottomRow, 0);
      StartTransition(Pages(), 30, kNoPage, kPage);
      Sound(g, kAcceptSound);
    }
  } else if (Pressed(g, kMenuCancel)) {
    OptionsScreen* options = Options();
    CopyBlock(g, options->buttons, options->current_buttons, sizeof(OptionsScreen::buttons));
    options = Options();
    CopyBlock(g, options->buttons_2p, options->current_buttons_2p,
              sizeof(OptionsScreen::buttons_2p));
    ShowButtonList2P(g);
    ShowButtonClashes2P(g);
    ShowControllerButtonList(g);
    ShowControllerButtonClashes(g);
    close();
    Sound(g, kBackSound);
  }
}

// Page 7, Options::AnalogPage: as the buttons page for the analog inputs
// (steps 34, 35; closing is step 2, then 36).
void AnalogPage(Guest& g) {
  constexpr int32_t kPage = 7;
  constexpr int32_t kBottomRow = 7;
  guest::StackFrame frame(g.ctx, 96);  // The original's, for its callees.
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    StartTransition(Pages(), 34, kNoPage, kPage);
    Sound(g, kMoveSound);
    return;
  }
  if (StepAnalog()) {
    StartTransition(Pages(), 35, kNoPage, kPage);
    Sound(g, kMoveSound);
    return;
  }
  if (Pressed(g, kMenuAccept)) {
    const int32_t row = Cursor()->row;
    OptionsScreen* options = Options();
    if (row == kBottomRow && options->bottom_column == 0) {
      if (HasAnalogClash()) {
        Sound(g, kRefuseSound);
        return;
      }
      CopyBlock(g, options->current_analog, options->analog, sizeof(OptionsScreen::analog));
      StartTransition(Pages(), 2, 36, kNoPage);
      Sound(g, kAcceptSound);
    } else if (row == kBottomRow && options->bottom_column == 1) {
      CopyBlock(g, options->analog, &options->defaults[kDefaultAnalog],
                sizeof(OptionsScreen::analog));
      ShowAnalogList(g);
      ShowAnalogClashes(g);
      Sound(g, kAcceptSound);
    } else {
      MoveToBottomRow(kBottomRow, 0);
      StartTransition(Pages(), 34, kNoPage, kPage);
      Sound(g, kAcceptSound);
    }
  } else if (Pressed(g, kMenuCancel)) {
    StartTransition(Pages(), 2, 36, kNoPage);
    Sound(g, kBackSound);
  }
}

// Page 8, Options::AnalogPage2P: as page 7 with player 1's inputs beside
// (steps 38, 39, 40; the controller options' page closes with step 11);
// back puts both players' inputs back here.
void AnalogPage2P(Guest& g) {
  constexpr int32_t kPage = 8;
  constexpr int32_t kBottomRow = 7;
  guest::StackFrame frame(g.ctx, 96);  // The original's, for its callees.
  auto close = [&] {
    StartTransition(Pages(), kOptionsStepWait, 40, kNoPage);
    StartTransition(ControllerPages(), 11, kNoPage, kNoPage);
  };
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    StartTransition(Pages(), 38, kNoPage, kPage);
    Sound(g, kMoveSound);
    return;
  }
  if (StepAnalog()) {
    StartTransition(Pages(), 39, kNoPage, kPage);
    Sound(g, kMoveSound);
    return;
  }
  if (Pressed(g, kMenuAccept)) {
    const int32_t row = Cursor()->row;
    OptionsScreen* options = Options();
    if (row == kBottomRow && options->bottom_column == 0) {
      if (HasAnalogClash() || HasControllerAnalogClash()) {
        Sound(g, kRefuseSound);
        return;
      }
      CopyBlock(g, options->current_analog, options->analog, sizeof(OptionsScreen::analog));
      OptionsScreen* now = Options();
      CopyBlock(g, now->current_analog_2p, now->analog_2p, sizeof(OptionsScreen::analog_2p));
      close();
      Sound(g, kAcceptSound);
    } else if (row == kBottomRow && options->bottom_column == 1) {
      CopyBlock(g, options->analog, &options->defaults[kDefaultAnalog],
                sizeof(OptionsScreen::analog));
      ShowAnalogList2P(g);
      ShowAnalogClashes2P(g);
      Sound(g, kAcceptSound);
    } else {
      MoveToBottomRow(kBottomRow, 0);
      StartTransition(Pages(), 38, kNoPage, kPage);
      Sound(g, kAcceptSound);
    }
  } else if (Pressed(g, kMenuCancel)) {
    OptionsScreen* options = Options();
    CopyBlock(g, options->analog, options->current_analog, sizeof(OptionsScreen::analog));
    options = Options();
    CopyBlock(g, options->analog_2p, options->current_analog_2p, sizeof(OptionsScreen::analog_2p));
    ShowAnalogList2P(g);
    ShowAnalogClashes2P(g);
    ShowControllerAnalogList(g);
    ShowControllerAnalogClashes(g);
    close();
    Sound(g, kBackSound);
  }
}

// ScreenMachine::Reenter: back to the start state, or to opening the movie
// when it isn't loaded.
void ScreenReenter(FrontEndScreen* screen) {
  screen->machine.state = screen->movie_loaded != 0 ? 4 : 1;
}

}  // namespace game

// ---- Adapters

#define SBX_OPTIONS_INPUT_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                   \
  if (!On()) {                           \
    __imp__##name(ctx, base);            \
    return;                              \
  }                                      \
  Guest g(ctx, base);                    \
  (void)g;

// Draw's pages: r3 the dispatcher, unread.
#define SBX_OPTIONS_PAGE(name, call) \
  extern "C" REX_FUNC(name) {  \
    SBX_OPTIONS_INPUT_FALLBACK(name) \
    call;                               \
  }
SBX_OPTIONS_PAGE(sub_821BF7C0, game::OptionsHudPage(g))        // Options::HudPage (page 1)
SBX_OPTIONS_PAGE(sub_821BF9E8, game::SoundPage(g))        // Options::SoundPage (page 2)
SBX_OPTIONS_PAGE(sub_821BFDD8, game::SlidersPage(g, false))  // Options::SlidersPage (page 3)
SBX_OPTIONS_PAGE(sub_821BFFF0, game::SlidersPage(g, true))   // Options::SlidersPage2P (page 4)
SBX_OPTIONS_PAGE(sub_821C0258, game::ButtonsPage(g))      // Options::ButtonsPage (page 5)
SBX_OPTIONS_PAGE(sub_821C0428, game::ButtonsPage2P(g))    // Options::ButtonsPage2P (page 6)
SBX_OPTIONS_PAGE(sub_821C06F8, game::AnalogPage(g))       // Options::AnalogPage (page 7)
SBX_OPTIONS_PAGE(sub_821C08E8, game::AnalogPage2P(g))     // Options::AnalogPage2P (page 8)
#undef SBX_OPTIONS_PAGE

// Options::Start: r3 the machine (unread), r4 the dispatcher.
extern "C" REX_FUNC(sub_821BF6A8) {
  SBX_OPTIONS_INPUT_FALLBACK(sub_821BF6A8)
  game::OptionsStart(g, At<game::MessageDispatcher>(ctx.r4.u32));
}

// ScreenMachine::Reenter: r3 the machine.
extern "C" REX_FUNC(sub_821BA140) {
  SBX_OPTIONS_INPUT_FALLBACK(sub_821BA140)
  game::ScreenReenter(At<game::FrontEndScreen>(ctx.r3.u32));
}

// Options::StepSound, HasButtonClash and ControllerOptions::HasButtonClash:
// answers in r3.
extern "C" REX_FUNC(sub_821BCB00) {
  SBX_OPTIONS_INPUT_FALLBACK(sub_821BCB00)
  ctx.r3.u64 = game::StepSound() ? 1 : 0;
}
extern "C" REX_FUNC(sub_821B8D50) {
  SBX_OPTIONS_INPUT_FALLBACK(sub_821B8D50)
  ctx.r3.u64 = game::HasButtonClash() ? 1 : 0;
}
extern "C" REX_FUNC(sub_821B99E8) {
  SBX_OPTIONS_INPUT_FALLBACK(sub_821B99E8)
  ctx.r3.u64 = game::HasControllerButtonClash() ? 1 : 0;
}
