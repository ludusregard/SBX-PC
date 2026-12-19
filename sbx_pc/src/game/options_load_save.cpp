// Native options load and save pages (--native_options_load_save): their
// sub-pages, dialogs and leave steps. Each page's sub-page is its own
// ScreenPages block; the options screen's pages are another.

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/menu.h"
#include "game/options_pages.h"
#include "game/options_load_save.h"
#include "game/race_screens.h"
#include "game/save_data.h"
#include "game/save_interface.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"

SBX_SETTING_BOOL(native_options_load_save, true, "Overrides", "Data and Saves",
                 "Options screen load and save pages.");

namespace {

using game::MenuCursor;
using game::OptionsScreen;
using game::ScreenPages;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

bool On() { return SBX_GET(native_options_load_save); }

// Pointers to the objects.
constexpr uint32_t kScreenPages = 0x826C7F18;
constexpr uint32_t kOptionsScreen = 0x826C7F20;
constexpr uint32_t kLoadSubPages = 0x826C7F24;
constexpr uint32_t kDialogMenu = 0x826C7F2C;  // MenuCursor
constexpr uint32_t kSaveSubPages = 0x826C7F30;
constexpr uint32_t kMovieTable = 0x826B59AC;   // UI movies by key.
constexpr uint32_t kOptionsMovie = 7;

constexpr uint32_t kPlayer = 0;

enum SubPage : int32_t {
  kCheckDevice = 0,
  kQuestion = 1,  // A dialog's sub-page is its dialog + 1.
  kNote = 2,
  kWait = 3,
  kClose = 4,
  kDeviceAnswer = 6,
};

// OptionsScreen::load_dialog and save_dialog.
enum Dialog : uint32_t {
  kQuestionDialog = 0,
  kNoteDialog = 1,
  kWaitDialog = 2,
};

// MenuSound::Play
constexpr uint32_t kAcceptSound = 0;
constexpr uint32_t kMoveSound = 4;

// SaveSlots::State
constexpr uint32_t kSlotNoDevice = 1;
constexpr uint32_t kSlotFailed = 2;
constexpr uint32_t kSlotReady = 3;
constexpr uint32_t kSlotSelectingDevice = 4;
constexpr uint32_t kSlotSaving = 7;

struct LoadSavePage {
  int32_t page;
  uint32_t sub_pages;  // Global holding the sub-pages.
  int32_t dialog_step, dialog_step_after;
  int32_t move_step;
  int32_t close_step;  // Runs LeavePage.
  int32_t no_device_kind;
  i32_be OptionsScreen::*dialog;
  i32_be OptionsScreen::*kind;
  i32_be OptionsScreen::*ticks;
  uint32_t first_movie_label, cursor_movie_labels;  // Finished on leaving.
  int32_t leave_animation;
};

constexpr LoadSavePage kLoadPage = {9,  kLoadSubPages, 44, 43, 45, 41, 7,
                                    &OptionsScreen::load_dialog, &OptionsScreen::load_kind,
                                    &OptionsScreen::load_ticks, 841, 843, 10};
constexpr LoadSavePage kSavePage = {10, kSaveSubPages, 47, 46, 48, 42, 11,
                                    &OptionsScreen::save_dialog, &OptionsScreen::save_kind,
                                    &OptionsScreen::save_ticks, 857, 859, 11};

ScreenPages* Pages(uint32_t global) { return At<ScreenPages>(*At<u32_be>(global)); }
OptionsScreen* Options() { return At<OptionsScreen>(*At<u32_be>(kOptionsScreen)); }
MenuCursor* DialogMenu() { return At<MenuCursor>(*At<u32_be>(kDialogMenu)); }

using game::StartTransition;

void SetSubPage(const LoadSavePage& page, int32_t sub_page) {
  ScreenPages* pages = Pages(page.sub_pages);
  if (pages->page != sub_page) {
    pages->unknown_8 = pages->page;
  }
  pages->page = sub_page;
  pages->pending = -1;
  pages->pending_after = -1;
}

// LoadPage::SetDialog and SavePage::SetDialog (sub_821B9D88, sub_821B9C38)
void SetDialog(const LoadSavePage& page, int32_t kind, uint32_t dialog) {
  if (dialog <= kWaitDialog) {
    StartTransition(Pages(kScreenPages), page.dialog_step, page.dialog_step_after, page.page);
    SetSubPage(page, int32_t(dialog) + 1);
    Options()->*page.dialog = int32_t(dialog);
  }
  Options()->*page.kind = kind;
}

void PlaySound(Guest& g, uint32_t sound) { g.Call(sub_82110318, sound); }  // MenuSound::Play
void RequestDevice(Guest& g) { g.Call(sub_8228CD98, kPlayer); }  // SaveSlots::RequestDevice

// MenuCursor::Update. True when the cursor moved.
bool StepMenu(Guest& g, const LoadSavePage& page) {
  game::MenuCursorUpdate(g, DialogMenu());
  if (DialogMenu()->moved != 0) {
    StartTransition(Pages(kScreenPages), page.move_step, -1, page.page);
    PlaySound(g, kMoveSound);
    return true;
  }
  return false;
}

bool Pressed(Guest& g, uint32_t action) {
  return game::MenuCursorPressed(g, DialogMenu(), action);
}

// LoadPage::CheckDevice and SavePage::CheckDevice (sub-page 0)
void CheckDevice(Guest& g, const LoadSavePage& page) {
  if (g.Call(sub_8228CDD0, kPlayer) == kSlotSelectingDevice) {  // SaveSlots::State
    return;
  }
  if (game::PlayerSaveDevice(g, kPlayer) != 0) {
    SetDialog(page, 0, kWaitDialog);
  } else {
    SetDialog(page, page.no_device_kind, kQuestionDialog);
  }
}

// LoadPage::Answer (sub-page 1): row 0 is yes.
void LoadAnswer(Guest& g) {
  const LoadSavePage& page = kLoadPage;
  if (StepMenu(g, page)) {
    return;
  }
  const bool yes = DialogMenu()->row == 0;
  if (!Pressed(g, game::kMenuAccept)) {
    Pressed(g, game::kMenuCancel);  // Its answer isn't used.
    return;
  }
  PlaySound(g, kAcceptSound);
  switch (int32_t(Options()->load_kind)) {
    case 0:
    case 1:
      if (yes) {
        g.Call(sub_8228CFA8, kPlayer);  // GameData::Load
        SetDialog(page, 8, kWaitDialog);
      } else {
        SetDialog(page, 6, kQuestionDialog);
      }
      break;
    case 4:
      if (yes) {
        RequestDevice(g);
        SetSubPage(page, kCheckDevice);
      } else {
        SetDialog(page, 6, kQuestionDialog);
      }
      break;
    case 5:
    case 6:
      if (yes) {
        SetSubPage(page, kClose);
      } else {
        SetDialog(page, 0, kWaitDialog);
      }
      break;
    case 7:
      if (yes) {
        SetSubPage(page, kClose);
      } else {
        RequestDevice(g);
        SetSubPage(page, kCheckDevice);
      }
      break;
  }
}

// SavePage::Answer (sub-page 1)
void SaveAnswer(Guest& g) {
  const LoadSavePage& page = kSavePage;
  if (StepMenu(g, page)) {
    return;
  }
  if (!Pressed(g, game::kMenuAccept)) {
    Pressed(g, game::kMenuCancel);  // Its answer isn't used.
    return;
  }
  const bool yes = DialogMenu()->row == 0;
  PlaySound(g, kAcceptSound);
  switch (uint32_t(Options()->save_kind)) {
    case 0:
    case 1:
    case 5:
      if (yes) {
        SetDialog(page, 8, kWaitDialog);
        g.Call(sub_8228CEE8);  // GameData::Save
      } else {
        SetDialog(page, 6, kQuestionDialog);
      }
      break;
    case 4:
      if (yes) {
        SetSubPage(page, kCheckDevice);
        RequestDevice(g);
      } else {
        SetDialog(page, 6, kQuestionDialog);
      }
      break;
    case 6:
      if (yes) {
        SetSubPage(page, kClose);
      } else {
        SetDialog(page, 0, kWaitDialog);
      }
      break;
    case 11:
      if (yes) {
        SetSubPage(page, kClose);
      } else {
        SetSubPage(page, kCheckDevice);
        RequestDevice(g);
      }
      break;
  }
}

// Note kind 3 (no device at the start) asks for a device by itself after
// 45 ticks.
bool NoteTimedOut(Guest& g, const LoadSavePage& page) {
  game::MenuCursorUpdate(g, DialogMenu());
  OptionsScreen* options = Options();
  options->*page.ticks += 1;
  if (options->*page.ticks >= 45 && options->*page.kind == 3) {
    RequestDevice(g);
    SetSubPage(page, kCheckDevice);
    return true;
  }
  return false;
}

// LoadPage::Note (sub-page 2)
void LoadNote(Guest& g) {
  const LoadSavePage& page = kLoadPage;
  if (NoteTimedOut(g, page) || !Pressed(g, game::kMenuAccept)) {
    return;
  }
  PlaySound(g, kAcceptSound);
  switch (uint32_t(Options()->load_kind)) {
    case 3:
      RequestDevice(g);
      SetSubPage(page, kCheckDevice);
      break;
    case 4:
    case 5:
    case 10:
      SetDialog(page, 6, kQuestionDialog);
      break;
    case 11:
      SetDialog(page, 10, kNoteDialog);
      break;
    case 0:
    case 1:
    case 2:
    case 6:
    case 7:
    case 8:
    case 9:
    case 12:
      SetSubPage(page, kClose);
      break;
  }
}

// SavePage::Note (sub-page 2)
void SaveNote(Guest& g) {
  const LoadSavePage& page = kSavePage;
  if (NoteTimedOut(g, page) || !Pressed(g, game::kMenuAccept)) {
    return;
  }
  PlaySound(g, kAcceptSound);
  switch (int32_t(Options()->save_kind)) {
    case 2:
    case 9:
      SetSubPage(page, kClose);
      break;
    case 3:
      RequestDevice(g);
      SetSubPage(page, kCheckDevice);
      break;
    case 7:
    case 10:
      SetDialog(page, 6, kQuestionDialog);
      break;
  }
}

// SavePage::Wait (sub-page 3): kind 0 is the check, kind 8 the save.
void SaveWait(Guest& g) {
  const LoadSavePage& page = kSavePage;
  const uint32_t state = g.Call(sub_8228CDD0, kPlayer);  // SaveSlots::State
  if (state == kSlotNoDevice) {
    SetDialog(page, 4, kQuestionDialog);
    return;
  }
  OptionsScreen* options = Options();
  options->save_ticks += 1;
  if (options->save_ticks < 90) {
    return;
  }
  const int32_t kind = options->save_kind;
  if (kind == 0) {
    switch (g.Call(sub_8228D038, kPlayer)) {  // GameData::Check
      case 0:
        SetDialog(page, 1, kQuestionDialog);
        break;
      case 1:
        SetDialog(page, 5, kQuestionDialog);
        break;
      case 2:
        SetDialog(page, 7, kNoteDialog);
        break;
    }
  } else if (kind == 8 && state != kSlotSaving) {
    if (state == kSlotFailed) {
      const int32_t failure = int32_t(g.Call(sub_8228CE08, kPlayer));  // SaveSlots::Failure
      if (failure == 2) {
        SetDialog(page, 10, kNoteDialog);
      } else if (failure == 3) {
        SetDialog(page, 7, kNoteDialog);
      }
      g.Call(sub_8228CE40, kPlayer);  // SaveSlots::AcknowledgeFailure
    } else if (state == kSlotReady) {
      SetDialog(page, 9, kNoteDialog);
    }
  }
}

// LoadPage::Wait (sub-page 3): kind 0 is the check; kinds 1 to 8 the load.
// A failed load asks about the device (sub-page 6) when the device was
// changed; a finished one takes the loaded save when it has cars and reads
// the settings again.
void LoadWait(Guest& g) {
  constexpr uint32_t kSlotState8 = 8;  // A SaveSlots state the wait leaves alone.
  constexpr int32_t kDeviceChanged = 4;  // SaveSlots::Failure
  constexpr uint32_t kSaveBuffers = 0x8280F1F8;  // SaveBuffers
  const LoadSavePage& page = kLoadPage;
  guest::StackFrame frame(g.ctx, 96);  // The original's, for its callees.
  const uint32_t state = g.Call(sub_8228CDD0, kPlayer);  // SaveSlots::State
  if (state == kSlotNoDevice) {
    SetDialog(page, 4, kQuestionDialog);
    return;
  }
  OptionsScreen* options = Options();
  options->load_ticks += 1;
  if (options->load_ticks < 90) {
    return;
  }
  const uint32_t kind = uint32_t(int32_t(options->load_kind));
  if (kind == 0) {
    switch (g.Call(sub_8228D038, kPlayer)) {  // GameData::Check
      case 0:
      case 2:
        SetDialog(page, 5, kNoteDialog);
        break;
      case 1:
        SetDialog(page, 1, kQuestionDialog);
        break;
    }
  } else if (kind < 9 && state != kSlotState8) {
    if (state == kSlotFailed) {
      const int32_t failure = int32_t(g.Call(sub_8228CE08, kPlayer));  // SaveSlots::Failure
      g.Call(sub_8228CE40, kPlayer);  // SaveSlots::AcknowledgeFailure
      if (failure == kDeviceChanged) {
        SetSubPage(page, kDeviceAnswer);
      }
    } else if (state == kSlotReady) {
      game::SaveData* save = game::SaveDataOf(kPlayer);
      const game::SaveBuffers* buffers = At<game::SaveBuffers>(*At<u32_be>(kSaveBuffers));
      const game::SaveData* loaded = At<game::SaveData>(buffers->game_data);
      if (loaded->garage.list.count != 0) {
        g.Call(sub_8258CB90, save, loaded, game::SaveBuffers::kGameDataBytes);  // memcpy
        SetDialog(page, 9, kNoteDialog);
        game::ReloadSettings(g);
      } else {
        SetDialog(page, 12, kNoteDialog);
      }
    }
  }
}

// LoadPage::DeviceAnswer (sub-page 6): GameData::Find gives 3 none,
// 7 good, 8 damaged.
void LoadDeviceAnswer(Guest& g) {
  const LoadSavePage& page = kLoadPage;
  const int32_t found = int32_t(game::FindGameData(g, kPlayer));
  if (found == 3 || found == 7) {
    g.Call(sub_8228CE40, kPlayer);  // SaveSlots::AcknowledgeFailure
    SetDialog(page, 10, kNoteDialog);
  } else if (found == 8) {
    SetDialog(page, 11, kNoteDialog);
  }
}

// LoadPage::Close and SavePage::Close (sub-page 4)
void ClosePage(const LoadSavePage& page) {
  StartTransition(Pages(kScreenPages), page.close_step, -1, -1);
  Options()->page_closing = 1;
}

// LoadPage::Leave and SavePage::Leave (steps 41 and 42). The movie key is
// passed by address from the original's 128-byte frame. Returns 0.
uint32_t LeavePage(Guest& g, const LoadSavePage& page, u32_be* started) {
  struct LeaveFrame {
    uint8_t linkage[80];
    u32_be movie_key;
  };
  guest::StackFrame frame(g.ctx, 128);
  u32_be* key = &At<LeaveFrame>(frame.Local(0))->movie_key;
  *key = kOptionsMovie;
  const uint32_t movie = *At<u32_be>(game::FindPair(At<game::MoviePairs>(kMovieTable), *key));  // UiMovies::Find
  if (*started == 0) {
    const int32_t row = DialogMenu()->row;
    game::UiMovieFinishNamed(g, At<game::UiMovie>(movie), int32_t(page.first_movie_label));  // UiMovie::Finish
    game::UiMovieFinishNamed(g, At<game::UiMovie>(movie), int32_t(page.cursor_movie_labels + uint32_t(row)));
    g.Call(sub_8211DB38, movie, -1, page.leave_animation, 0u, 0u, 0u, 0u);  // UiMovie::Play
    g.Call(sub_821C3180);  // Options::SetUpCategoryPage
    *started = 1;
  }
  if (g.Call(sub_8211E378, movie, 0u) == 0) {  // UiMovie::Run
    StartTransition(Pages(kScreenPages), 5, -1, 0);
    Pages(kScreenPages)->unknown_24 = 0;
    game::DestroySaveBuffers(g);
  }
  return 0;
}

}  // namespace

#define SBX_OPTIONS_LOAD_SAVE_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                       \
  if (!On()) {                               \
    __imp__##name(ctx, base);                \
    return;                                  \
  }                                          \
  Guest g(ctx, base);

// LoadPage::SetDialog and SavePage::SetDialog
extern "C" REX_FUNC(sub_821B9D88) {
  SBX_OPTIONS_LOAD_SAVE_FALLBACK(sub_821B9D88)
  SetDialog(kLoadPage, int32_t(ctx.r3.u32), ctx.r4.u32);
}

extern "C" REX_FUNC(sub_821B9C38) {
  SBX_OPTIONS_LOAD_SAVE_FALLBACK(sub_821B9C38)
  SetDialog(kSavePage, int32_t(ctx.r3.u32), ctx.r4.u32);
}

// Sub-page table entries; r3 isn't read.
#define SBX_SUB_PAGE(address, call)                \
  extern "C" REX_FUNC(sub_##address) {             \
    SBX_OPTIONS_LOAD_SAVE_FALLBACK(sub_##address)  \
    call;                                          \
  }

SBX_SUB_PAGE(821BA160, CheckDevice(g, kLoadPage))  // LoadPage::CheckDevice
SBX_SUB_PAGE(821BACF8, LoadAnswer(g))              // LoadPage::Answer
SBX_SUB_PAGE(821BAE88, LoadNote(g))                // LoadPage::Note
SBX_SUB_PAGE(821B8458, ClosePage(kLoadPage))       // LoadPage::Close
SBX_SUB_PAGE(821BA1B8, LoadDeviceAnswer(g))        // LoadPage::DeviceAnswer
SBX_SUB_PAGE(821BA210, CheckDevice(g, kSavePage))  // SavePage::CheckDevice
SBX_SUB_PAGE(821BAFB8, SaveAnswer(g))              // SavePage::Answer
SBX_SUB_PAGE(821BB168, SaveNote(g))                // SavePage::Note
SBX_SUB_PAGE(821BA268, SaveWait(g))                // SavePage::Wait
SBX_SUB_PAGE(821B8998, ClosePage(kSavePage))       // SavePage::Close

#undef SBX_SUB_PAGE

// LoadPage::Wait (sub-page 3); r3 isn't read.
extern "C" REX_FUNC(sub_821C0B80) {
  SBX_OPTIONS_LOAD_SAVE_FALLBACK(sub_821C0B80)
  LoadWait(g);
}

// OptionsSavePages::Cancel (sub-page 5 of both pages)
extern "C" REX_FUNC(sub_821B89E0) {
  SBX_OPTIONS_LOAD_SAVE_FALLBACK(sub_821B89E0)
  Options()->page_closing = 1;
}

// LoadPage::Leave and SavePage::Leave
extern "C" REX_FUNC(sub_821C4A10) {
  SBX_OPTIONS_LOAD_SAVE_FALLBACK(sub_821C4A10)
  ctx.r3.u64 = LeavePage(g, kLoadPage, At<u32_be>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821C4AF8) {
  SBX_OPTIONS_LOAD_SAVE_FALLBACK(sub_821C4AF8)
  ctx.r3.u64 = LeavePage(g, kSavePage, At<u32_be>(ctx.r3.u32));
}
