// The race dialog (RaceDialog, UI movie 14; --native_race_screens): the yes /
// no question the pause and after-race menus ask, and the replay save's
// notices, questions and waits. Its pages answer 1 (yes) or 2 (no) once
// closed.

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/race_screens.h"
#include "game/save_interface.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"

#include <iterator>

SBX_SETTING_DECLARE(bool, native_race_screens);

namespace game {
namespace {

using guest::At;
using guest::Guest;

bool On() { return SBX_GET(native_race_screens); }

// [each] the object.
constexpr uint32_t kDialogList = 0x826C7F9C;
constexpr uint32_t kDialogPages = 0x826C7FA0;
constexpr uint32_t kRaceDialog = 0x826C7FA4;
constexpr uint32_t kSaveBuffers = 0x8280F1F8;  // Holds the SaveBuffers' address.

constexpr uint32_t kDialogMovie = 14;
constexpr uint32_t kOpenStrings = 1955;  // + Open's message.
constexpr uint32_t kReplayBlocksString = 78;  // Its argument: a replay's size in KB.
constexpr uint32_t kSavingString = 98;

enum Page : int32_t {
  kNoticePage = 0,
  kQuestionPage = 1,
  kWaitDevicePage = 2,
  kWaitSlotPage = 3,
  kCheckRoomPage = 4,
  kAnswerPage = 5,
};
enum Step : int32_t { kShowMessage = 0, kOpenAnimation = 1, kMoveRow = 2 };
enum Layout : int32_t { kNotice = 0, kQuestion = 1, kWait = 2 };

// The save device's states (SaveGame::DeviceState): 1 no storage device, 2 and 4
// busy, 3 idle.
constexpr uint32_t kNoDevice = 1;
constexpr uint32_t kDeviceBusy = 2;
constexpr uint32_t kDeviceIdle = 3;
constexpr uint32_t kDeviceBusy4 = 4;

// The race dialog's messages (RaceDialog::message), by what the pages do with
// them (ShowMessage's table gives each its string).
constexpr int32_t kListWait = 0;      // A wait: the replay list read.
constexpr int32_t kAskNewSlot = 1;    // Yes checks the room for a new replay.
constexpr int32_t kStartNotice = 2;   // StartSave's, with device state 0.
constexpr int32_t kStartWaitNotice = 3;  // StartSave's otherwise: closes itself.
constexpr int32_t kAskNoDevice = 4;   // Yes waits for a storage device.
constexpr int32_t kAskOverwrite = 5;  // Yes deletes the slot's replay and saves.
constexpr int32_t kAskQuit = 6;       // Yes leaves unsaved, no starts again.
constexpr int32_t kNoRoom = 7;        // A replay's size in KB.
constexpr int32_t kAskQuitNoDevice = 8;  // Yes leaves unsaved, no waits for a device.
constexpr int32_t kSaving = 9;        // A wait: the save.
constexpr int32_t kSaved = 10;
constexpr int32_t kSaveError = 11;
constexpr int32_t kSavingNotice = 12;  // ShowSaving's.
constexpr int32_t kYesNo = 13;         // Open's question.

constexpr int32_t kWaitTicks = 90;
constexpr int32_t kNoticeTicks = 45;

constexpr uint32_t kAcceptSound = 0;
constexpr uint32_t kMoveSound = 4;
constexpr uint32_t kOpenSound = 5;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
RaceDialog* Dialog() { return At<RaceDialog>(Global(kRaceDialog)); }
ScreenPages* Pages() { return At<ScreenPages>(Global(kDialogPages)); }
MenuList* List() { return At<MenuList>(Global(kDialogList)); }
uint32_t Movie() { return ScreenMovieById(kDialogMovie); }

MovieGroup* Group(MovieNode* node) { return reinterpret_cast<MovieGroup*>(node); }
int32_t Selection() { return int32_t(uint32_t(List()->selection)); }

void Go(int32_t page, int32_t step, int32_t after) { ScreenPagesGo(Pages(), page, step, after); }
void PlaySound(Guest& g, uint32_t sound) { g.Call(sub_82110318, sound); }  // MenuSound::Play

// The save calls the autosave watches (wrapped): r3 player 0.
uint32_t DeviceState(Guest& g) { return g.Call(sub_8228CDD0, 0u); }  // SaveGame::DeviceState
uint32_t SaveStatus(Guest& g) { return g.Call(sub_8228CE08, 0u); }   // SaveGame::Status
void PumpSave(Guest& g) { g.Call(sub_8228CE40, 0u); }                // SaveGame::Pump
void FinishSave(Guest& g) { g.Call(sub_8228CD98, 0u); }              // SaveGame::Finish
bool SlotPending(Guest& g) { return g.Call(sub_8228CEB0, 0u) != 0; }  // SaveSlots::Pending

// The next text: `step` on page `page`, the message and the layout after it.
void ShowNext(int32_t page, int32_t message, int32_t next_layout) {
  Go(page, kOpenAnimation, kShowMessage);
  Dialog()->message = message;
  Dialog()->next_layout = next_layout;
}

// A wait starts: its count from 0.
void StartWait(int32_t message) {
  Dialog()->ticks = 0;
  Go(kWaitDevicePage, kOpenAnimation, kShowMessage);
  Dialog()->message = message;
  Dialog()->next_layout = kWait;
}

// The list's rows (wrapping), its stack words in the caller's frame.
void InitList(Guest& g, uint32_t count, const guest::StackFrame& frame) {
  InitScreenListInFrame(g, List(), count, count, 1, frame);
}

// UiMovie::SetNodeTextV (sub_8211CDA0): the string's arguments at `args`.
void SetTextV(Guest& g, uint32_t movie, MovieNode* node, uint32_t string, uint32_t args) {
  g.Call(sub_8211CDA0, movie, node, string, args);
}

}  // namespace

// ---- Texts (`args` the string's arguments, where the variadic originals
// spill them: their caller's frame + 24)

// RaceDialog::SetText: the question's title and its two answers (strings 2 and 3).
void RaceDialogSetText(Guest& g, uint32_t string, uint32_t args) {
  const uint32_t movie = Movie();
  MovieGroup* question = Group(UiMovieFindNode(MovieAt(movie), 0, 1));
  MovieNode* title = Child(question, 0);
  MovieGroup* body = Group(Child(question, 1));
  MovieNode* first = Child(body, 3);
  MovieNode* second = Child(body, 4);
  SetTextV(g, movie, title, string, args);
  SetScreenNodeText(g, movie, first, 2);
  SetScreenNodeText(g, movie, second, 3);
}

// RaceDialog::SetNote: the notice's text.
void RaceDialogSetNote(Guest& g, uint32_t string, uint32_t args) {
  const uint32_t movie = Movie();
  MovieNode* note = Child(Group(UiMovieFindNode(MovieAt(movie), 0, 2)), 0);
  SetTextV(g, movie, note, string, args);
}

namespace {

// A string without arguments on both: the args point at the caller's frame as
// the game's do, nothing written there.
void SetTexts(Guest& g, const guest::StackFrame& frame, uint32_t string) {
  RaceDialogSetText(g, string, frame.Local(kSpilledArguments));
  RaceDialogSetNote(g, string, frame.Local(kSpilledArguments));
}

// ---- Steps (the step's started word; true once it has ended)

// The message's texts (once) and the layout's animation; at its end the
// question's row or the wait's animation looped.
bool ShowMessage(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 160);  // The original's: the setters' arguments.
  const uint32_t movie = Movie();
  if (*started == 0) {
    *started = 1;
    RaceDialog* dialog = Dialog();
    // Each message's string; the questions start on their second row.
    struct Text {
      uint32_t string;
      bool second_row;
    };
    constexpr Text kTexts[] = {{62, false}, {75, true},  {69, false}, {70, false},
                               {76, true},  {77, true},  {79, true},  {kReplayBlocksString, false},
                               {79, true},  {80, false}, {81, false}, {82, false}};
    const uint32_t message = uint32_t(int32_t(dialog->message));
    if (message == uint32_t(kNoRoom)) {
      // The size of a replay on the storage device in KB (in whole blocks; a
      // 64-bit answer whose high word is 0 for a replay).
      const uint32_t kilobytes = g.Call(sub_82293660, uint32_t(SaveBuffers::kReplayBytes), 0u) >> 10;
      const uint32_t args = SpillTextArguments(frame.Local(kSpilledArguments), {kilobytes});
      RaceDialogSetText(g, kReplayBlocksString, args);
      RaceDialogSetNote(g, kReplayBlocksString,
                        SpillTextArguments(frame.Local(kSpilledArguments), {kilobytes}));
    } else if (message < std::size(kTexts)) {
      SetTexts(g, frame, kTexts[message].string);
      if (kTexts[message].second_row) {
        Dialog()->question_row = 1;
      }
    }
    switch (Dialog()->layout) {
      case kNotice:
        g.Call(sub_8211DC88, movie, 13u, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
        UiMovieFindNode(MovieAt(movie), 0, 0)->visible = 0;
        break;
      case kQuestion:
        g.Call(sub_8211DC88, movie, 12u, 0u, 0u, 0u, 0u);
        InitList(g, 2, frame);
        g.Call(sub_822099C8, List(), uint32_t(Dialog()->question_row));  // MenuList::SetSelection
        break;
      case kWait:
        g.Call(sub_8211DC88, movie, 13u, 0u, 0u, 0u, 0u);
        UiMovieFindNode(MovieAt(movie), 0, 0)->visible = 1;
        Dialog()->ticks = 0;
        break;
    }
    PlaySound(g, kOpenSound);
  }
  const bool done = RunScreenMovie(g, movie) == 0;
  if (done) {
    int32_t named = -1;
    if (Dialog()->layout == kQuestion) {
      named = Selection() + 2;
    } else if (Dialog()->layout == kWait) {
      named = 0;
    }
    if (named != -1) {
      g.Call(sub_8211DC88, movie, named, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
      LoopNamed(MovieAt(movie), named);
    }
  }
  return done;
}

// The open (or change) animation by the layout shown: 15 for a notice or a
// wait (the wait's loop finished), 14 for a question (its row's loop
// finished); at its end the next layout.
bool OpenAnimation(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    *started = 1;
    const uint32_t layout = uint32_t(int32_t(Dialog()->layout));
    int32_t named = -1;
    if (layout == kNotice) {
      named = 15;
    } else if (layout == kQuestion) {
      UiMovieFinishNamed(g, MovieAt(movie), Selection() + 2);
      named = 14;
    } else if (layout == kWait) {
      UiMovieFinishNamed(g, MovieAt(movie), 0);
      named = 15;
    }
    if (named != -1) {
      g.Call(sub_8211DC88, movie, named, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
    }
    PlaySound(g, kOpenSound);
  }
  const bool done = RunScreenMovie(g, movie) == 0;
  if (done) {
    Dialog()->layout = Dialog()->next_layout;
  }
  return done;
}

// The previous row's loop finished, the new row's looped.
bool MoveRow(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    *started = 1;
    const int32_t row = Selection();
    const int32_t previous = int32_t(uint32_t(List()->previous_selection));
    UiMovieFinishNamed(g, MovieAt(movie), previous + 2);
    g.Call(sub_8211DC88, movie, row + 2, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
    LoopNamed(MovieAt(movie), row + 2);
  }
  RunScreenMovie(g, movie);
  return true;
}

using StepFunction = bool (*)(Guest& g, u32_be* started);
constexpr StepFunction kSteps[] = {ShowMessage, OpenAnimation, MoveRow};

// ---- Pages (0 while the dialog is up)

// A notice: accept closes it or moves on; a failed save's notice closes
// itself after 45 ticks.
uint32_t NoticePage(Guest& g) {
  RaceDialog* dialog = Dialog();
  dialog->ticks = dialog->ticks + 1;
  const bool timed_out = Dialog()->ticks >= kNoticeTicks && Dialog()->message == kStartWaitNotice;
  if (!timed_out) {
    if (!MenuListAccepted(g, List())) {
      return 0;
    }
    PlaySound(g, kAcceptSound);
    switch (Dialog()->message) {
      case kStartNotice:
      case kSaved:
      case kSavingNotice:
        Go(kAnswerPage, kOpenAnimation, -1);
        return 0;
      case kStartWaitNotice:
        break;
      case kNoRoom:
      case kSaveError:
        ShowNext(kQuestionPage, kAskQuit, kQuestion);
        return 0;
      default:
        return 0;
    }
  }
  Go(kWaitSlotPage, -1, -1);
  FinishSave(g);
  return 0;
}

// The question: a move animates the rows; accept answers by the message.
uint32_t QuestionPage(Guest& g) {
  MenuListUpdate(g, List());
  if (List()->unknown_24[0] != 0) {
    Go(kQuestionPage, kMoveRow, -1);
    PlaySound(g, kMoveSound);
  } else if (MenuListAccepted(g, List())) {
    const int32_t row = Selection();
    PlaySound(g, kAcceptSound);
    const bool yes = row == 0;
    switch (Dialog()->message) {
      case kAskNewSlot:
        if (yes) {
          Go(kCheckRoomPage, -1, -1);
        } else {
          ShowNext(kQuestionPage, kAskQuit, kQuestion);
        }
        break;
      case kAskNoDevice:
        if (yes) {
          Go(kWaitSlotPage, -1, -1);
          FinishSave(g);
        } else {
          ShowNext(kQuestionPage, kAskQuit, kQuestion);
        }
        break;
      case kAskOverwrite:
        if (yes) {
          StartWait(kSaving);
          Dialog()->saving = 0;
          g.Call(sub_8228D9A8, uint32_t(Dialog()->replay));  // Replays::Delete
        } else {
          ShowNext(kQuestionPage, kAskQuit, kQuestion);
        }
        break;
      case kAskQuit:
        if (yes) {
          Go(kAnswerPage, kOpenAnimation, -1);
        } else {
          StartWait(kListWait);
        }
        break;
      case kAskQuitNoDevice:
        if (yes) {
          Go(kAnswerPage, kOpenAnimation, -1);
        } else {
          Go(kWaitSlotPage, -1, -1);
          FinishSave(g);
        }
        break;
      case kYesNo:
        Dialog()->choice = yes ? 1 : 0;
        Go(kAnswerPage, kOpenAnimation, -1);
        break;
    }
  }
  MenuListCancelled(g, List());  // Its answer isn't used.
  return 0;
}

// The waits for the storage device: message 0 for the replay list to be read,
// 9 for the save; each checks after 90 ticks.
uint32_t WaitDevicePage(Guest& g) {
  const uint32_t state = DeviceState(g);
  RaceDialog* dialog = Dialog();
  const int32_t message = dialog->message;
  if (message != kListWait && message != kSaving) {
    return 0;
  }
  dialog->ticks = dialog->ticks + 1;
  if (Dialog()->ticks < kWaitTicks) {
    return 0;
  }
  if (state == kNoDevice) {
    ShowNext(kQuestionPage, kAskNoDevice, kQuestion);
    return 0;
  }
  if (message == kListWait) {
    if (state != kDeviceIdle || SlotPending(g)) {
      return 0;
    }
    const uint32_t listed = g.Call(sub_8228D760, 1u);  // Replays::BuildList
    if (listed == 3) {
      ShowNext(kNoticePage, kSaveError, kNotice);
      PumpSave(g);
    } else if (listed == 7) {
      Go(kAnswerPage, kOpenAnimation, -1);
      Dialog()->choice = 1;
    }
    return 0;
  }
  if (Dialog()->replay == 0) {
    // A new replay: Replays::SaveNew's write.
    if (state == kDeviceBusy) {
      const uint32_t status = SaveStatus(g);
      if (status == 2) {
        ShowNext(kNoticePage, kSaveError, kNotice);
      } else if (status == 3) {
        ShowNext(kNoticePage, kNoRoom, kNotice);
      }
      PumpSave(g);
    } else if (state == kDeviceIdle && !SlotPending(g)) {
      ShowNext(kNoticePage, kSaved, kNotice);
    }
    return 0;
  }
  // Over a replay: the old one deleted (QuestionPage), then saved as it.
  if (state == kDeviceBusy) {
    if (SaveStatus(g) == 5) {
      ShowNext(kNoticePage, kSaveError, kNotice);
    }
    PumpSave(g);
  } else if (state == kDeviceIdle && !SlotPending(g)) {
    if (Dialog()->saving == 0) {
      Dialog()->saving = 1;
      g.Call(sub_8228D988, uint32_t(Dialog()->replay));  // Replays::SaveAs
    } else if (Dialog()->saving == 1) {
      ShowNext(kNoticePage, kSaved, kNotice);
    }
  }
  return 0;
}

// The player's storage device: none asks again; else the list read.
uint32_t WaitSlotPage(Guest& g) {
  const uint32_t state = DeviceState(g);
  if (state == kDeviceBusy4) {
    return 0;
  }
  if (PlayerSaveDevice(g, 0) == 0) {
    ShowNext(kQuestionPage, kAskQuitNoDevice, kQuestion);
  } else if (state != kNoDevice) {
    StartWait(kListWait);
  }
  return 0;
}

// Room on the device for a new replay: the save starts, or a notice.
uint32_t CheckRoomPage(Guest& g) {
  if (DeviceState(g) == kNoDevice) {
    ShowNext(kQuestionPage, kAskNoDevice, kQuestion);
    return 0;
  }
  switch (g.Call(sub_8228D428, 0u)) {  // Replays::CheckRoom
    case 0:
      StartWait(kSaving);
      g.Call(sub_8228D918);  // Replays::SaveNew
      break;
    case 2:
      ShowNext(kNoticePage, kNoRoom, kNotice);
      break;
    case 3:
      ShowNext(kNoticePage, kSaveError, kNotice);
      PumpSave(g);
      break;
  }
  return 0;
}

// The answer, read once: 1 yes, 2 no.
uint32_t AnswerPage() {
  RaceDialog* dialog = Dialog();
  dialog->busy = 0;
  return Dialog()->choice == 1 ? 1 : 2;
}

// RaceDialog::StoreReplay: the record copied into the save buffers' and the
// replay into their replay.
void StoreReplay(Guest& g, uint32_t record, uint32_t replay) {
  SaveBuffers* buffers = At<SaveBuffers>(Global(kSaveBuffers));
  g.Call(sub_8258CB90, uint32_t(buffers->record), record, 36u);  // memcpy
  g.Call(sub_821A4BF0, uint32_t(At<SaveBuffers>(Global(kSaveBuffers))->replay), replay);  // Replay::CopyFrom
}

}  // namespace

// ---- The dialog

void RaceDialogCreate(Guest& g) {
  constexpr uint32_t kMemCommit = 0x1000, kPageReadWrite = 4;
  auto alloc = [&](uint32_t bytes) {
    return g.Call(sub_82292DD8, 0u, bytes, kMemCommit, kPageReadWrite);  // VirtualAlloc
  };
  Global(kDialogList) = alloc(sizeof(MenuList));
  if (MenuList* list = List()) {
    list->enabled = 0;
    list->unknown_60 = 0;
  }
  Global(kDialogPages) = alloc(sizeof(ScreenPages));
  ScreenPagesInit(Pages(), 0);
  Global(kRaceDialog) = alloc(sizeof(RaceDialog));
  RaceDialog* dialog = Dialog();
  dialog->ticks = 0;
  dialog->message = -1;
  dialog->layout = -1;
  dialog->next_layout = -1;
  dialog->busy = 0;
  dialog->closing = 0;
}

void RaceDialogDestroy(Guest& g) {
  constexpr uint32_t kMemRelease = 0x8000;
  g.Call(sub_82209958, Global(kDialogList));  // MenuList::Release
  for (const uint32_t global : {kDialogPages, kDialogList, kRaceDialog}) {
    g.Call(sub_82292D70, uint32_t(Global(global)), 0u, kMemRelease);  // VirtualFree
  }
  Global(kDialogPages) = 0;
  Global(kDialogList) = 0;
  Global(kRaceDialog) = 0;
}

// A yes / no question: Open's string for the message (0 to 5), the list read
// from player 0 or 1's buttons, starting on its second row.
void RaceDialogOpen(Guest& g, uint32_t message, uint32_t player) {
  guest::StackFrame frame(g.ctx, 128);  // The original's: SetText's arguments.
  if (player == 0) {
    List()->unknown_60 = 0;
  } else if (player == 1) {
    List()->unknown_60 = 1;
  }
  if (message <= 5) {
    RaceDialogSetText(g, kOpenStrings + message, frame.Local(kSpilledArguments));
  }
  Dialog()->message = kYesNo;
  Dialog()->layout = kQuestion;
  Dialog()->question_row = 1;
  Go(kQuestionPage, kShowMessage, -1);
  Dialog()->busy = 1;
  Dialog()->closing = 0;
}

uint32_t RaceDialogUpdate(Guest& g) {
  ScreenPages* pages = Pages();
  const int32_t page = pages->page;
  if ((page != -1 || pages->pending == -1) && Dialog()->closing == 1 && page != kAnswerPage) {
    Go(kAnswerPage, kOpenAnimation, -1);
    Dialog()->choice = 0;
  }
  switch (Pages()->page) {
    case kNoticePage:
      return NoticePage(g);
    case kQuestionPage:
      return QuestionPage(g);
    case kWaitDevicePage:
      return WaitDevicePage(g);
    case kWaitSlotPage:
      return WaitSlotPage(g);
    case kCheckRoomPage:
      return CheckRoomPage(g);
    case kAnswerPage:
      return AnswerPage();
  }
  return 0;  // -1, or past the table (the game calls a word of its frame).
}

// The running step, or the movie.
void RaceDialogDraw(Guest& g) {
  const uint32_t movie = Movie();
  ScreenPages* pages = Pages();
  const int32_t step = pages->pending;
  if (step == -1) {
    RunScreenMovie(g, movie);
  } else if (step < 0) {
    ScreenPagesFinish(pages, true);
  } else if (step < int32_t(std::size(kSteps))) {
    const bool done = kSteps[step](g, &pages->unknown_24);
    ScreenPagesFinish(Pages(), done);
  }
}

// The replay save's first notice: 69 with a storage device, else 70 (the
// failed save's, closing itself).
void RaceDialogStartSave(Guest& g) {
  guest::StackFrame frame(g.ctx, 128);  // The original's: SetNote's arguments.
  if (DeviceState(g) != 0) {
    RaceDialogSetNote(g, 70, frame.Local(kSpilledArguments));
    Dialog()->message = kStartWaitNotice;
    Dialog()->ticks = 0;
  } else {
    RaceDialogSetNote(g, 69, frame.Local(kSpilledArguments));
    Dialog()->message = kStartNotice;
  }
  Dialog()->layout = kNotice;
  Go(kNoticePage, kShowMessage, -1);
  InitList(g, 1, frame);
  Dialog()->choice = 0;
  Dialog()->busy = 1;
  Dialog()->closing = 0;
}

void RaceDialogShowSaving(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);  // The original's: SetNote's arguments.
  RaceDialogSetNote(g, kSavingString, frame.Local(kSpilledArguments));
  Dialog()->message = kSavingNotice;
  Dialog()->layout = kNotice;
  Go(kNoticePage, kShowMessage, -1);
  Dialog()->busy = 1;
  Dialog()->closing = 0;
}

// The replay save's first question: a new slot (0) or over slot `slot`.
void RaceDialogAskSlot(Guest& g, uint32_t slot, uint32_t record, uint32_t replay) {
  guest::StackFrame frame(g.ctx, 144);  // The original's: SetText's arguments.
  Dialog()->replay = slot;
  if (slot == 0) {
    RaceDialogSetText(g, 75, frame.Local(kSpilledArguments));
    Dialog()->message = kAskNewSlot;
  } else {
    RaceDialogSetText(g, 77, frame.Local(kSpilledArguments));
    Dialog()->message = kAskOverwrite;
  }
  Dialog()->layout = kQuestion;
  Go(kQuestionPage, kShowMessage, -1);
  InitList(g, 2, frame);
  Dialog()->choice = 0;
  Dialog()->busy = 1;
  Dialog()->closing = 0;
  StoreReplay(g, record, replay);
}

}  // namespace game

using guest::At;
using guest::Guest;

#define SBX_RACE_DIALOG_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                 \
  if (!game::On()) {                   \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

// The steps: r3 the step's started word; r3 = 1 once ended.
extern "C" REX_FUNC(sub_82216908) {
  SBX_RACE_DIALOG_FALLBACK(sub_82216908)
  ctx.r3.u64 = game::ShowMessage(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_822163A0) {
  SBX_RACE_DIALOG_FALLBACK(sub_822163A0)
  ctx.r3.u64 = game::OpenAnimation(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82216480) {
  SBX_RACE_DIALOG_FALLBACK(sub_82216480)
  ctx.r3.u64 = game::MoveRow(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// The pages: r3 the answer (0 while up).
extern "C" REX_FUNC(sub_82215B18) {
  SBX_RACE_DIALOG_FALLBACK(sub_82215B18)
  ctx.r3.u64 = game::NoticePage(g);
}

extern "C" REX_FUNC(sub_82215C38) {
  SBX_RACE_DIALOG_FALLBACK(sub_82215C38)
  ctx.r3.u64 = game::QuestionPage(g);
}

extern "C" REX_FUNC(sub_82215E60) {
  SBX_RACE_DIALOG_FALLBACK(sub_82215E60)
  ctx.r3.u64 = game::WaitDevicePage(g);
}

extern "C" REX_FUNC(sub_822160A0) {
  SBX_RACE_DIALOG_FALLBACK(sub_822160A0)
  ctx.r3.u64 = game::WaitSlotPage(g);
}

extern "C" REX_FUNC(sub_82216170) {
  SBX_RACE_DIALOG_FALLBACK(sub_82216170)
  ctx.r3.u64 = game::CheckRoomPage(g);
}

extern "C" REX_FUNC(sub_82215A38) {
  SBX_RACE_DIALOG_FALLBACK(sub_82215A38)
  ctx.r3.u64 = game::AnswerPage();
}

// Create, Destroy, Update (r3 the answer), Draw.
extern "C" REX_FUNC(sub_82215A68) {
  SBX_RACE_DIALOG_FALLBACK(sub_82215A68)
  game::RaceDialogCreate(g);
}

extern "C" REX_FUNC(sub_822159C8) {
  SBX_RACE_DIALOG_FALLBACK(sub_822159C8)
  game::RaceDialogDestroy(g);
}

extern "C" REX_FUNC(sub_822162A8) {
  SBX_RACE_DIALOG_FALLBACK(sub_822162A8)
  ctx.r3.u64 = game::RaceDialogUpdate(g);
}

extern "C" REX_FUNC(sub_82216C00) {
  SBX_RACE_DIALOG_FALLBACK(sub_82216C00)
  game::RaceDialogDraw(g);
}

// Open: r3 the message, r4 the player.
extern "C" REX_FUNC(sub_82216828) {
  SBX_RACE_DIALOG_FALLBACK(sub_82216828)
  game::RaceDialogOpen(g, ctx.r3.u32, ctx.r4.u32);
}

extern "C" REX_FUNC(sub_822166B0) {
  SBX_RACE_DIALOG_FALLBACK(sub_822166B0)
  game::RaceDialogStartSave(g);
}

extern "C" REX_FUNC(sub_822167A8) {
  SBX_RACE_DIALOG_FALLBACK(sub_822167A8)
  game::RaceDialogShowSaving(g);
}

// AskSlot: r3 the slot, r4 the record, r5 the replay. StoreReplay: r3 the
// record, r4 the replay.
extern "C" REX_FUNC(sub_82216D28) {
  SBX_RACE_DIALOG_FALLBACK(sub_82216D28)
  game::RaceDialogAskSlot(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

extern "C" REX_FUNC(sub_82216CC8) {
  SBX_RACE_DIALOG_FALLBACK(sub_82216CC8)
  game::StoreReplay(g, ctx.r3.u32, ctx.r4.u32);
}

// SetText and SetNote: r3 the string, r4 to r10 its arguments, spilled into
// the caller's frame as the game's variadic setters do.
extern "C" REX_FUNC(sub_82216530) {
  SBX_RACE_DIALOG_FALLBACK(sub_82216530)
  const uint32_t args = game::SpillTextArguments(
      ctx.r1.u32 + game::kSpilledArguments,
      {ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64});
  game::RaceDialogSetText(g, ctx.r3.u32, args);
}

extern "C" REX_FUNC(sub_82216610) {
  SBX_RACE_DIALOG_FALLBACK(sub_82216610)
  const uint32_t args = game::SpillTextArguments(
      ctx.r1.u32 + game::kSpilledArguments,
      {ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64});
  game::RaceDialogSetNote(g, ctx.r3.u32, args);
}
