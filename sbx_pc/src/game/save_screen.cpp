// The save screen: the save, load and replay questions, notes and waits, and
// the controller pick, in the type 2, 4, 8 and 10 modes.

#include "game/front_end_screens.h"
#include "game/save_screen.h"

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/race_screens.h"
#include "game/replay_snapshots.h"
#include "game/save_data.h"
#include "game/save_interface.h"
#include "game/system_library.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/xapi.h"
#include "hooks/autosave.h"
#include "renderer/buffers.h"

#include <cstddef>
#include <initializer_list>
#include <iterator>

SBX_SETTING_BOOL(apply_saved_volumes, true, "Game", "Audio",
                 "Applies the save's music and effects volumes when it loads at the title.");


namespace {

using game::FrontEndScreen;
using game::ScreenMessage;
using game::Transition;
using guest::AddressOf;
using guest::At;
using guest::Guest;


// The handlers (guest addresses).
constexpr uint32_t kCreate = 0x821A0B28;      // SaveScreen::OnEnter
constexpr uint32_t kOpenMovie = 0x821A0230;   // SaveScreen::OpenMovie
constexpr uint32_t kWaitMovie = 0x821A0C10;   // SaveScreen::WaitMovie
constexpr uint32_t kShow = 0x821A4B50;        // SaveScreen::Show
constexpr uint32_t kDraw = 0x821A5038;        // SaveScreen::Draw
constexpr uint32_t kUpdate = 0x821A49E8;      // SaveScreen::Update
constexpr uint32_t kCancel = 0x821A0240;      // SaveScreen::Cancel
constexpr uint32_t kLeave = 0x821A3270;       // SaveScreen::Leave
constexpr uint32_t kOnLeft = 0x821A01C0;      // SaveScreen::OnLeft
constexpr uint32_t kOpenKind0 = 0x821A0C80;
constexpr uint32_t kOpenKind1 = 0x821A0CB0;
constexpr uint32_t kOpenKind6 = 0x821A0CE0;
constexpr uint32_t kOpenKind3 = 0x821A0D10;
constexpr uint32_t kOpenKind2 = 0x821A0D40;
constexpr uint32_t kOpenKind4 = 0x821A0D70;
constexpr uint32_t kOpenKind5 = 0x821A0DA0;
constexpr uint32_t kOpenKind7 = 0x821A0DD0;
constexpr uint32_t kDoNothing = Transition::kDoNothing;

constexpr uint32_t kStateOpenMovie = 1;
constexpr uint32_t kStateStart = 4;
constexpr uint32_t kStateShown = 5;
constexpr uint32_t kStateClosing = 7;
constexpr uint32_t kStateWait = 8;
constexpr uint32_t kStateHidden = 9;

// The states every mode's save screen shares, with the mode's cancel message.
#define SBX_SAVE_SCREEN_COMMON(cancel)                                \
  {0, ScreenMessage::kDraw, kCreate, 0},                              \
      {kStateOpenMovie, ScreenMessage::kDraw, kOpenMovie, 2},         \
      {2, ScreenMessage::kDraw, kWaitMovie, 0},                       \
      {kStateStart, ScreenMessage::kDraw, kShow, kStateShown},        \
      {kStateShown, ScreenMessage::kDraw, kDraw, 0},                  \
      {kStateShown, ScreenMessage::kTick, kUpdate, 0},                \
      {kStateShown, cancel, kCancel, 0},                              \
      {kStateWait, ScreenMessage::kWaitDone, kDoNothing, 0}

#define SBX_SAVE_SCREEN_LEAVE                                         \
  {kStateShown, ScreenMessage::kClose, kLeave, 0},                    \
      {kStateHidden, ScreenMessage::kClose, kLeave, 0},               \
      {kStateClosing, ScreenMessage::kClose, kOnLeft, 6}

// Type 2 (the garage): the save (43) and load (46) questions.
constexpr Transition kType2[] = {
    SBX_SAVE_SCREEN_COMMON(48),
    {kStateHidden, 43, kOpenKind0, 0},
    {kStateHidden, 46, kOpenKind1, 0},
    SBX_SAVE_SCREEN_LEAVE,
};

// Type 4 (the title): the load (13) and the controller pick (15).
constexpr Transition kType4[] = {
    SBX_SAVE_SCREEN_COMMON(17),
    {kStateHidden, 13, kOpenKind1, 0},
    {kStateHidden, 15, kOpenKind7, 0},
    SBX_SAVE_SCREEN_LEAVE,
};

// Type 10: the replays' kinds 3, 2, 5 and 4.
constexpr Transition kType10[] = {
    SBX_SAVE_SCREEN_COMMON(15),
    {kStateHidden, 8, kOpenKind3, 0},
    {kStateHidden, 7, kOpenKind2, 0},
    {kStateHidden, 9, kOpenKind5, 0},
    {kStateHidden, 10, kOpenKind4, 0},
    SBX_SAVE_SCREEN_LEAVE,
};

// Type 8: kind 6.
constexpr Transition kType8[] = {
    SBX_SAVE_SCREEN_COMMON(30),
    {kStateHidden, 29, kOpenKind6, 0},
    SBX_SAVE_SCREEN_LEAVE,
};

}  // namespace

void game::InitType2SaveScreen(Guest& g, FrontEndScreen* screen) {
  // 976-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{484, 516}, {324, 740}, {196, 612}, {452, 868}, {260, 676}, {388, 804}, {132, 548}, {164, 580}, {228, 644}, {292, 708}, {356, 772}, {420, 836}, {100, 900}};
  AddTransitionsOnFrame(g, screen, kType2, kSlots, 976);
}
void game::InitType4SaveScreen(Guest& g, FrontEndScreen* screen) {
  // 976-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{484, 516}, {324, 740}, {196, 612}, {452, 868}, {260, 676}, {388, 804}, {132, 548}, {164, 580}, {228, 644}, {292, 708}, {356, 772}, {420, 836}, {100, 900}};
  AddTransitionsOnFrame(g, screen, kType4, kSlots, 976);
}
void game::InitType10SaveScreen(Guest& g, FrontEndScreen* screen) {
  // 1104-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{548, 580}, {452, 932}, {196, 676}, {388, 868}, {260, 740}, {516, 996}, {324, 804}, {132, 612}, {164, 644}, {228, 708}, {292, 772}, {356, 836}, {420, 900}, {484, 964}, {100, 1028}};
  AddTransitionsOnFrame(g, screen, kType10, kSlots, 1104);
}
void game::InitType8SaveScreen(Guest& g, FrontEndScreen* screen) {
  // 912-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{452, 484}, {164, 548}, {420, 804}, {228, 612}, {356, 740}, {292, 676}, {132, 516}, {196, 580}, {260, 644}, {324, 708}, {388, 772}, {100, 836}};
  AddTransitionsOnFrame(g, screen, kType8, kSlots, 912);
}

#define SBX_SAVE_SCREEN_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();               \
  Guest g(ctx, base);

// Type2SaveScreen::Init, Type4SaveScreen::Init, Type10SaveScreen::Init and
// Type8SaveScreen::Init
#define SBX_SAVE_SCREEN_INIT(address, function)     \
  extern "C" GUEST_FUNC(sub_##address) {            \
    SBX_SAVE_SCREEN_FALLBACK(sub_##address)         \
    game::function(g, At<FrontEndScreen>(ctx.r3.u32)); \
  }
SBX_SAVE_SCREEN_INIT(821A5360, InitType2SaveScreen)
SBX_SAVE_SCREEN_INIT(821A59B8, InitType4SaveScreen)
SBX_SAVE_SCREEN_INIT(821A6010, InitType10SaveScreen)
SBX_SAVE_SCREEN_INIT(821A6D38, InitType8SaveScreen)

namespace {

using game::MenuList;
using game::MessageDispatcher;
using game::SaveScreenData;
using game::ScreenPages;
using game::UiMovie;
using guest::Element;
using guest::u32_be;

constexpr uint32_t kMovieAsset = 22587;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
ScreenPages* Pages() { return At<ScreenPages>(Global(game::kSaveScreenPages)); }
MenuList* List() { return At<MenuList>(Global(game::kSaveScreenList)); }
SaveScreenData* Data() { return At<SaveScreenData>(Global(game::kSaveScreenData)); }

// SaveScreen::OnEnter (state 0): its three blocks.
void Create(Guest& g, FrontEndScreen* screen) {
  screen->movie_loaded = 0;
  Global(game::kSaveScreenPages) = game::AllocPages(g, sizeof(ScreenPages));
  ScreenPages* pages = Pages();
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = game::kNoPage;
  pages->pending = game::kNoPage;
  Global(game::kSaveScreenList) = game::AllocPages(g, sizeof(MenuList));
  if (MenuList* list = List()) {
    list->enabled = 0;
    list->unknown_60 = 0;
  }
  Global(game::kSaveScreenData) = game::AllocPages(g, sizeof(SaveScreenData));
  SaveScreenData* data = Data();
  data->unknown_0 = 0;
  data->settings_stored = 0;
  data->unknown_56 = 0;
  data->next_state = SaveScreenData::kNoState;
  screen->machine.state = screen->open_at_start != 0 ? kStateOpenMovie : kStateHidden;
}

// SaveScreen::WaitMovie (state 2)
void WaitMovie(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0 && game::MovieLoaded(game::kSaveScreenMovie)) {
    screen->movie_loaded = 1;
  }
  if (screen->movie_loaded != 0) {
    screen->machine.state = screen->open_at_start != 0 ? kStateHidden : kStateStart;
  }
}

// SaveScreen::OpenKind0 to 7 (state 9): the question asked, shown at once
// when the movie is loaded.
void OpenKind(FrontEndScreen* screen, uint32_t kind) {
  Data()->kind = kind;
  screen->machine.state = screen->movie_loaded != 0 ? kStateStart : kStateOpenMovie;
}

// ---- The kinds' set-ups, the pages (Draw's) and the dialog's steps
// (Update's).

constexpr uint32_t kGameMode = 0x825F3264;
constexpr uint32_t kSaveBuffers = 0x8280F1F8;  // -> SaveBuffers
// Two words set while the system's UI is up (input.h's kPadReadHolds).
constexpr uint32_t kSystemUiHolds = 0x826B7420;
// StoreSettings: 0 when there are no profile settings to store; the read's
// result (997, pending, while it runs); [this] + 4 the settings.
constexpr uint32_t kSettingsRequest = 0x826B7418;
constexpr uint32_t kSettingsResult = 0x826B5D58;
constexpr uint32_t kProfileSettings = 0x826B659C;
constexpr uint32_t kIoPending = 997;

// Update's steps.
enum SaveStep : int32_t {
  kStepMessage = 0,   // SaveScreen::ShowMessage
  kStepMove = 1,      // SaveScreen::MoveSelection
  kStepClose = 2,     // SaveScreen::CloseDialog
  kStepMessage3 = 3,  // SaveScreen::ShowMessage3
  kStepMessage4 = 4,  // SaveScreen::ShowMessage4
  kStepMessage5 = 5,  // SaveScreen::ShowMessage5
  kStepNotice = 6,    // SaveScreen::ShowNotice
};

// Draw's pages, by kind: 0 save, 1 load, 2 to 5 the replays, 6 two players'
// load, 7 the controller pick.
enum SavePage : int32_t {
  kSaveQuestion = 0,
  kSaveNote = 1,
  kSaveWait = 2,
  kSaveDeviceWait = 3,
  kSaveEnd = 4,
  kLoadQuestion = 5,
  kLoadNote = 6,
  kLoadWait = 7,
  kLoadDeviceWait = 8,
  kLoadEnd = 9,
  kLoadSignIn = 10,
  kLoadFind = 11,
  kReplayQuestion = 12,
  kReplayNote = 13,
  kReplayWait = 14,
  kReplayDeviceWait = 15,
  kReplayEnd = 16,
  kPlayerQuestion = 17,
  kPlayerNote = 18,
  kPlayerWait = 19,
  kPlayerDeviceWait = 20,
  kPlayersEnd = 21,
  kPlayerStart = 22,
  kPlayerFind = 23,
  kPickController = 24,
  kPickEnd = 25,
  kHide = 26,
};

constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundMove = 4;
constexpr uint32_t kSoundClose = 5;

// The movie's named animations: the rows' highlights from 2, the dialogs'
// close.
constexpr int32_t kAnimNote = 0;
constexpr int32_t kAnimRow = 2;
constexpr int32_t kAnimCloseQuestion = 14;
constexpr int32_t kAnimCloseNote = 15;

// Kind 7: the action that picks players 1 to 3's pads.
constexpr uint32_t kPickAction = 152;

game::SaveBuffers* Buffers() { return At<game::SaveBuffers>(Global(kSaveBuffers)); }
int32_t Selection() { return int32_t(List()->selection); }

// A page at once, no step.
void ShowPage(int32_t page) {
  ScreenPages* pages = Pages();
  const int32_t shown = pages->page;
  if (shown != page) {
    pages->unknown_8 = shown;
  }
  pages->page = page;
  pages->pending = game::kNoPage;
  pages->pending_after = game::kNoPage;
}

// The dialog closed, then `page`.
void Close(int32_t page) { game::StartTransition(Pages(), kStepClose, game::kNoPage, page); }

// The dialog closed, then the step `then` shows `message`; the dialog's
// state once it has closed is `after`.
void Ask(int32_t page, int32_t then, uint32_t message, uint32_t after) {
  game::StartTransition(Pages(), kStepClose, then, page);
  Data()->message = message;
  Data()->dialog_after = after;
}

// Kind 6's: as Ask with ShowMessage5, the dialog closed first only when one
// is up.
void AskPlayer(int32_t page, uint32_t message, uint32_t after) {
  if (Data()->dialog != SaveScreenData::kNoDialog) {
    game::StartTransition(Pages(), kStepClose, kStepMessage5, page);
  } else {
    game::StartTransition(Pages(), kStepMessage5, game::kNoPage, page);
  }
  Data()->message = message;
  Data()->dialog_after = after;
}

int32_t CountWait() {
  Data()->wait = Data()->wait + 1;
  return Data()->wait;
}

bool SystemUiShown() { return Global(kSystemUiHolds) != 0 || At<u32_be>(kSystemUiHolds)[1] != 0; }

// The save layer, for one player.
int32_t SlotState(Guest& g, uint32_t player) {
  return int32_t(hooks::SaveGameDeviceState(g, player));
}
int32_t SlotStatus(Guest& g, uint32_t player) {
  return int32_t(hooks::SaveGameFailure(g, player));  // SaveSlots::Status
}
// SaveSlots::Pump
void PumpSlot(Guest& g, uint32_t player) { hooks::SaveGameAcknowledgeFailure(g, player); }
void RequestDevice(Guest& g, uint32_t player) {
  hooks::SaveGameRequestDevice(g, player);
}
bool SlotPending(Guest& g, uint32_t player) {
  return game::SaveSlotsPending(g, player) != 0;  // SaveSlots::Pending
}
// SaveSlots::Device (sub_8228CE78)
bool HasDevice(Guest& g, uint32_t player) { return game::PlayerSaveDevice(g, player) != 0; }
// GameData::Find (sub_8228D138)
int32_t FindGameData(Guest& g, uint32_t player) { return int32_t(game::FindGameData(g, player)); }
uint32_t CheckGameData(Guest& g, uint32_t player) {
  return game::GameDataCheck(g, player);  // GameData::Check
}
void SaveGameData(Guest& g) { hooks::SaveGameWrite(g); }
void LoadGameData(Guest& g, uint32_t player) { hooks::SaveGameRead(g, player); }
void ShowSignIn(Guest& g, uint32_t panes) {
  game::system_library::ShowSignIn(panes, 1u);
}                                                                     // XShowSigninUI
uint32_t TwoPlayerBlock(Guest& g) { return game::TwoPlayerBlock(); }  // SaveData::TwoPlayerBlock
void Memcpy(Guest& g, uint32_t to, uint32_t from,
            uint32_t bytes) { renderer::Memcpy(g, to, from, bytes); }

// The end pages: the answer posted to the mode, the machine back to hidden.
void Post(MessageDispatcher* mode, uint32_t message) { game::QueueMessage(mode, message); }
void BackToHidden() { Data()->next_state = kStateHidden; }

// The pages with the menu list: its update; true when an answer was picked.
bool ListAccepted(Guest& g) {
  game::MenuListUpdate(g, List());
  return game::MenuListAccepted(g, List());
}
bool Accepted(Guest& g) { return game::MenuListAccepted(g, List()); }

// After a question page's answer: the cursor moved plays the move step on the
// same page.
void ListMoved(Guest& g, int32_t page) {
  game::MenuListCancelled(g, List());  // Its answer isn't used.
  if (List()->unknown_24[0] != 0) {
    game::PlayMenuSound(g, kSoundMove);
    game::StartTransition(Pages(), kStepMove, game::kNoPage, page);
  }
}

// ---- The kinds' set-ups (Show's)

void InitAnswers(Guest& g) { game::InitMenuList(g, List(), 1, 1, 0); }

// SaveScreen::ShowKind2: the replay saved note.
void ShowKind2(Guest& g) {
  SaveScreenData* data = Data();
  data->cancelled = 0;
  Data()->message = 2;
  Data()->dialog = 1;
  Data()->wait = 0;
  game::StartTransition(Pages(), kStepMessage4, game::kNoPage, kReplayNote);
  Data()->answer = 0;
  InitAnswers(g);
  Data()->unknown_8 = 1;
  Data()->unknown_56 = 1;
}

// SaveScreen::ShowKind3
void ShowKind3(Guest& g) {
  Data()->cancelled = 0;
  Data()->message = 1;
  Data()->dialog = 0;
  game::StartTransition(Pages(), kStepMessage4, game::kNoPage, kReplayQuestion);
  Data()->answer = 0;
  InitAnswers(g);
  Data()->unknown_8 = 0;
  Data()->unknown_56 = 1;
}

// SaveScreen::ShowKind4
void ShowKind4(Guest& g) {
  Data()->cancelled = 0;
  Data()->message = 10;
  Data()->dialog = 1;
  game::StartTransition(Pages(), kStepMessage4, game::kNoPage, kReplayNote);
  Data()->answer = 0;
  InitAnswers(g);
  Data()->unknown_56 = 1;
}

// SaveScreen::ShowKind5
void ShowKind5(Guest& g) {
  Data()->cancelled = 0;
  Data()->message = 12;
  Data()->dialog = 0;
  game::StartTransition(Pages(), kStepMessage4, game::kNoPage, kReplayQuestion);
  Data()->answer = 0;
  InitAnswers(g);
  Data()->unknown_56 = 1;
}

// SaveScreen::ShowKind6: no dialog yet; player 0 first.
void ShowKind6(Guest& g) {
  Data()->cancelled = 0;
  Data()->message = 0;
  Data()->dialog = SaveScreenData::kNoDialog;
  ShowPage(kPlayerStart);
  Data()->answer = 0;
  Data()->player = 0;
  InitAnswers(g);
  Data()->unknown_56 = 1;
}

// SaveScreen::ShowKind7: the controller pick's notice.
void ShowKind7(Guest& g) {
  Data()->cancelled = 0;
  Data()->message = 0;
  Data()->dialog = 0;
  game::StartTransition(Pages(), kStepNotice, game::kNoPage, kPickController);
  Data()->answer = 1;
  InitAnswers(g);
  Data()->unknown_56 = 1;
}

// ---- The dialog's texts and messages

using game::MovieGroup;
using game::MovieNode;

MovieGroup* AsGroup(MovieNode* node) { return reinterpret_cast<MovieGroup*>(node); }

// The dialog's answers' strings (rows 3 and 4) and the notice's button (row 3).
constexpr uint32_t kStringFirstAnswer = 2;
constexpr uint32_t kStringSecondAnswer = 3;
constexpr uint32_t kStringNoticeButton = 4;

// The dialog's movie groups: the question's (title and body) and the note's.
MovieGroup* QuestionGroup(UiMovie* movie) { return AsGroup(game::UiMovieFindNode(movie, 0, 1)); }
MovieNode* NoteTitle(UiMovie* movie) {
  return game::Child(AsGroup(game::UiMovieFindNode(movie, 0, 2)), 0);
}

// UiMovie::SetNodeTextV (sub_8211CDA0): `args` are the string's arguments.
void SetTextV(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string, uint32_t args) {
  UiMovieSetNodeTextV(g, movie, node, string, args);
}
// UiMovie::SetNodeText (sub_8211C9B0) of a string without arguments.
void SetPlainText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string) {
  UiMovieSetNodeText(g, movie, node, string);
}

// SaveScreen::SetText (sub_821A37E0): the question's title (`string`, its
// arguments at `args`) and its two answers.
void SetQuestionText(Guest& g, uint32_t string, uint32_t args) {
  guest::StackFrame frame(g.ctx, 144);  // The original's: SetNodeText spills into it.
  UiMovie* movie = game::FindMovie(game::kSaveScreenMovie);
  MovieGroup* question = QuestionGroup(movie);
  MovieGroup* body = AsGroup(game::Child(question, 1));
  SetTextV(g, movie, game::Child(question, 0), string, args);
  SetPlainText(g, movie, game::Child(body, 3), kStringFirstAnswer);
  SetPlainText(g, movie, game::Child(body, 4), kStringSecondAnswer);
  game::Child(body, 8)->visible = 1;
}

// SaveScreen::SetNote (sub_821A38D8): the note's text.
void SetNoteText(Guest& g, uint32_t string, uint32_t args) {
  guest::StackFrame frame(g.ctx, 112);  // The original's.
  UiMovie* movie = game::FindMovie(game::kSaveScreenMovie);
  SetTextV(g, movie, NoteTitle(movie), string, args);
}

// SaveScreen::SetMessage (sub_821A3978): the question's group as a notice:
// the title, one button and the second answer cleared.
void SetNoticeText(Guest& g, uint32_t string, uint32_t args) {
  guest::StackFrame frame(g.ctx, 144);  // The original's.
  UiMovie* movie = game::FindMovie(game::kSaveScreenMovie);
  MovieGroup* question = QuestionGroup(movie);
  MovieGroup* body = AsGroup(game::Child(question, 1));
  SetTextV(g, movie, game::Child(question, 0), string, args);
  SetPlainText(g, movie, game::Child(body, 3), kStringNoticeButton);
  UiMovieClearNodeText(g, movie, game::Child(body, 4));
  game::Child(body, 8)->visible = 0;
}

// The setters' arguments in the caller's frame (the original's, reserved).
uint32_t SpilledArguments(const guest::StackFrame& frame, std::initializer_list<uint64_t> args) {
  return game::SpillTextArguments(frame.Local(game::kSpilledArguments), args);
}

// The question and the note get the same string (both are set; the dialog
// shows one).
void SetTexts(Guest& g, const guest::StackFrame& frame, uint32_t string,
              std::initializer_list<uint64_t> args = {}) {
  SetQuestionText(g, string, SpilledArguments(frame, args));
  SetNoteText(g, string, SpilledArguments(frame, args));
}
// The same, and the row the question's cursor starts on.
void SetTexts(Guest& g, const guest::StackFrame& frame, uint32_t string, uint32_t question_row) {
  SetTexts(g, frame, string);
  Data()->question_row = question_row;
}

// The game data's size on the storage device in KB (string 66's argument).
uint64_t SaveSizeKB(Guest& g) {
  // Its size in whole blocks (a 64-bit answer; the high word is 0 for a save).
  return uint32_t(game::xapi::ContentSize(game::SaveBuffers::kGameDataBytes, 0u)) >> 10;
}

// The dialogs' sound, as they open (and close).
constexpr uint32_t kSoundDialog = 5;

// The dialogs' named animations: the question's and the notes' openings.
constexpr int32_t kAnimOpenQuestion = 12;
constexpr int32_t kAnimOpenNote = 13;

// The messages' first pass after the texts: the dialog asked for
// (Data()->dialog) opened, its sound played.
void OpenDialog(Guest& g, UiMovie* movie) {
  switch (uint32_t(int32_t(Data()->dialog))) {
    case 0:
      game::PlayNamed(g, movie, kAnimOpenQuestion);
      game::InitMenuList(g, List(), 2, 2, 1);
      game::MenuListSetSelection(List(), uint32_t(Data()->question_row));  // MenuList::SetSelection
      Data()->unknown_56 = 1;
      break;
    case 1:
      game::PlayNamed(g, movie, kAnimOpenNote);
      game::UiMovieFindNode(movie, 0, 0)->visible = 0;
      Data()->unknown_56 = 1;
      break;
    case 2:
      game::PlayNamed(g, movie, kAnimOpenNote);
      game::UiMovieFindNode(movie, 0, 0)->visible = 1;
      Data()->wait = 0;
      Data()->unknown_56 = 0;
      break;
    default:
      break;
  }
  game::PlayMenuSound(g, kSoundDialog);
}

// The messages' every pass: the movie run; once it has ended, the question's
// highlight or the note's looping animation started. True once ended.
bool RunDialog(Guest& g, UiMovie* movie) {
  const bool ended = game::RunMovie(g, movie) == 0;
  if (ended) {
    if (Data()->dialog == 0) {
      const int32_t row = Selection() + kAnimRow;
      game::PlayNamed(g, movie, row);
      game::LoopNamed(movie, row);
    } else if (Data()->dialog == 2) {
      game::PlayNamed(g, movie, kAnimNote);
      game::LoopNamed(movie, kAnimNote);
    }
  }
  return ended;
}

// SaveScreen::ShowMessage (step 0): the save's and load's messages.
bool ShowMessage(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 176);  // The original's: the setters' arguments sit in it.
  UiMovie* movie = game::FindMovie(game::kSaveScreenMovie);
  if (*started == 0) {
    switch (uint32_t(Data()->message)) {
      case 0: SetTexts(g, frame, 62); break;
      case 1: SetTexts(g, frame, 61, 1); break;
      case 4: SetTexts(g, frame, 71, 0); break;
      case 5: SetTexts(g, frame, 72, 1); break;
      case 6: SetTexts(g, frame, 65, 1); break;
      case 7: SetTexts(g, frame, 66, {SaveSizeKB(g)}); break;
      case 8: SetTexts(g, frame, 63); break;
      case 9: SetTexts(g, frame, 64); break;
      case 10: SetTexts(g, frame, 67); break;
      case 11: SetTexts(g, frame, 65, 1); break;
      default: break;
    }
    OpenDialog(g, movie);
    *started = 1;
  }
  return RunDialog(g, movie);
}

// The players' flags (title_screen.cpp's kPlayerFlags, four words): message 0
// of ShowMessage3 clears the first two.
constexpr uint32_t kPlayerFlags = 0x826AA820;

// SaveScreen::ShowMessage3 (step 3): the load's messages.
bool ShowMessage3(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 176);  // The original's.
  UiMovie* movie = game::FindMovie(game::kSaveScreenMovie);
  if (*started == 0) {
    switch (uint32_t(Data()->message)) {
      case 0:
        SetTexts(g, frame, 70);
        At<u32_be>(kPlayerFlags)[0] = 0;
        At<u32_be>(kPlayerFlags)[1] = 0;
        break;
      case 1:
      case 2: SetTexts(g, frame, 59, 0); break;
      case 3: SetTexts(g, frame, 102, 0); break;
      case 4: SetTexts(g, frame, 87); break;
      case 5: SetTexts(g, frame, 60); break;
      case 6: SetTexts(g, frame, 88); break;
      case 7: SetTexts(g, frame, 103); break;
      case 8: SetTexts(g, frame, 61, 1); break;
      case 9: SetTexts(g, frame, 62); break;
      case 10: SetTexts(g, frame, 63); break;
      case 11: SetTexts(g, frame, 64); break;
      case 12:
      case 13:
      case 14: SetTexts(g, frame, 65, 1); break;
      case 15:
        SetTexts(g, frame, 66, {SaveSizeKB(g)});
        Data()->question_row = 0;
        break;
      case 16: SetTexts(g, frame, 67, 0); break;
      default: break;
    }
    OpenDialog(g, movie);
    *started = 1;
  }
  return RunDialog(g, movie);
}

// SaveScreen::ShowMessage4 (step 4): the replays' messages.
bool ShowMessage4(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 160);  // The original's.
  UiMovie* movie = game::FindMovie(game::kSaveScreenMovie);
  if (*started == 0) {
    switch (uint32_t(Data()->message)) {
      case 0: SetTexts(g, frame, 62); break;
      case 1: SetTexts(g, frame, 89, 1); break;
      case 2: SetTexts(g, frame, 70); break;
      case 3: SetTexts(g, frame, 90, 1); break;
      case 4: SetTexts(g, frame, 91); break;
      case 5:
      case 6: SetTexts(g, frame, 92, 1); break;
      case 7: SetTexts(g, frame, 93); break;
      case 8: SetTexts(g, frame, 94); break;
      case 9: SetTexts(g, frame, 95); break;
      case 10: SetTexts(g, frame, 98); break;
      case 11: SetTexts(g, frame, 103); break;
      case 12: SetTexts(g, frame, 92); break;
      default: break;
    }
    OpenDialog(g, movie);
    *started = 1;
  }
  return RunDialog(g, movie);
}

// The player's profile name (16 bytes) on the original's frame, for strings
// 99 and 100.
uint64_t ProfileNameArgument(Guest& g, const guest::StackFrame& frame) {
  const uint32_t name = frame.Local(112);
  *At<guest::be<uint64_t>>(name) = 0;
  *At<guest::be<uint64_t>>(name + 8) = 0;
  game::PlayerProfileName(g, uint32_t(Data()->player), name);  // The player's profile name
  return name;
}

// SaveScreen::ShowMessage5 (step 5): the two players' load's messages.
bool ShowMessage5(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 176);  // The original's: the name sits in it.
  UiMovie* movie = game::FindMovie(game::kSaveScreenMovie);
  if (*started == 0) {
    *started = 1;
    switch (uint32_t(Data()->message)) {
      case 0: SetTexts(g, frame, 101); break;
      case 1: SetTexts(g, frame, 99, {ProfileNameArgument(g, frame)}); break;
      case 2: SetTexts(g, frame, 86, 1); break;
      case 3: SetTexts(g, frame, 62); break;
      case 4: SetTexts(g, frame, 83, 1); break;
      case 5: SetTexts(g, frame, 84, 0); break;
      case 6: SetTexts(g, frame, 84, 1); break;
      case 7: SetTexts(g, frame, 85); break;
      case 8:
      case 9: SetTexts(g, frame, 86, 1); break;
      case 10: SetTexts(g, frame, 100, {ProfileNameArgument(g, frame)}); break;
      case 11: SetTexts(g, frame, 88); break;
      case 12: SetTexts(g, frame, 60); break;
      case 13: SetTexts(g, frame, 103); break;
      default: break;
    }
    OpenDialog(g, movie);
  }
  return RunDialog(g, movie);
}

// SaveScreen::ShowNotice (step 6): the controller pick's notice (message 0).
bool ShowNotice(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 144);  // The original's.
  constexpr uint32_t kStringPickController = 107;
  UiMovie* movie = game::FindMovie(game::kSaveScreenMovie);
  if (*started == 0) {
    *started = 1;
    if (Data()->message == 0) {
      SetNoticeText(g, kStringPickController, SpilledArguments(frame, {}));
    }
    if (Data()->dialog == 0) {
      game::PlayNamed(g, movie, kAnimOpenQuestion);
    }
    game::PlayMenuSound(g, kSoundDialog);
  }
  const bool ended = game::RunMovie(g, movie) == 0;
  if (ended && Data()->dialog == 0) {
    game::PlayNamed(g, movie, kAnimRow);
    game::LoopNamed(movie, kAnimRow);
  }
  return ended;
}

// SaveScreen::StartCheck (kind 0's Show): the save's first note, whether
// player 0 has a storage device or not.
void StartCheck(Guest& g) {
  guest::StackFrame frame(g.ctx, 128);  // The original's: the note's arguments sit in it.
  SaveScreenData* data = Data();
  data->answer = 0;
  data->unknown_0 = 1;
  Data()->cancelled = 0;
  InitAnswers(g);
  if (SlotState(g, 0) != 0) {
    SetNoteText(g, 70, SpilledArguments(frame, {}));
    Data()->message = 3;
    Data()->wait = 0;
  } else {
    SetNoteText(g, 69, SpilledArguments(frame, {}));
    Data()->message = 2;
  }
  Data()->dialog = 1;
  game::StartTransition(Pages(), kStepMessage, game::kNoPage, kSaveNote);
  Data()->unknown_56 = 1;
}

// SaveScreen::Start (kind 1's Show): the load's first note, or its question
// when player 0 has no storage device.
void Start(Guest& g) {
  guest::StackFrame frame(g.ctx, 144);  // The original's: the texts' arguments sit in it.
  Data()->unknown_0 = 1;
  const int32_t state = SlotState(g, 0);
  InitAnswers(g);
  Data()->cancelled = 0;
  Data()->unknown_56 = 1;
  if (state != 0) {
    SetNoteText(g, 70, SpilledArguments(frame, {}));
    Data()->message = 0;
    Data()->dialog = 1;
    game::StartTransition(Pages(), kStepMessage3, game::kNoPage, kLoadNote);
    Data()->wait = 0;
  } else {
    SetQuestionText(g, 102, SpilledArguments(frame, {}));
    Data()->message = 3;
    Data()->dialog = 0;
    game::StartTransition(Pages(), kStepMessage3, game::kNoPage, kLoadQuestion);
  }
}

// ---- The dialog's steps: each gets its started word; true once it has
// ended.

// SaveScreen::MoveSelection (step 1): the highlight moved to the row picked.
bool MoveSelection(Guest& g, u32_be* started) {
  UiMovie* movie = game::FindMovie(game::kSaveScreenMovie);
  if (*started == 0) {
    const int32_t row = Selection();
    game::FinishNamed(g, movie, int32_t(List()->previous_selection) + kAnimRow);
    game::PlayNamed(g, movie, row + kAnimRow);
    game::LoopNamed(movie, row + kAnimRow);
    *started = 1;
  }
  game::RunMovie(g, movie);
  return true;
}

// SaveScreen::CloseDialog (step 2): the dialog shown closed; then its state
// is the one asked for.
bool CloseDialog(Guest& g, u32_be* started) {
  UiMovie* movie = game::FindMovie(game::kSaveScreenMovie);
  if (*started == 0) {
    switch (uint32_t(Data()->dialog)) {
      case 0:
        game::FinishNamed(g, movie, Selection() + kAnimRow);
        game::PlayNamed(g, movie, kAnimCloseQuestion);
        break;
      case 1:
        game::PlayNamed(g, movie, kAnimCloseNote);
        break;
      case 2:
        game::FinishNamed(g, movie, kAnimNote);
        game::PlayNamed(g, movie, kAnimCloseNote);
        break;
      default:
        break;
    }
    game::PlayMenuSound(g, kSoundClose);
    *started = 1;
  }
  const bool done = game::RunMovie(g, movie) == 0;
  if (done) {
    Data()->dialog = int32_t(Data()->dialog_after);
  }
  return done;
}

// ---- Kind 0: the save

// Page 0: the save's questions.
void SaveQuestion(Guest& g) {
  if (ListAccepted(g)) {
    game::PlayMenuSound(g, kSoundAccept);
    const bool yes = Selection() == 0;
    switch (int32_t(Data()->message)) {
      case 1:
      case 5:
        if (yes) {
          Ask(kSaveWait, kStepMessage, 8, 2);
          SaveGameData(g);
        } else {
          Ask(kSaveQuestion, kStepMessage, 6, 0);
        }
        break;
      case 4:
        if (yes) {
          ShowPage(kSaveDeviceWait);
          RequestDevice(g, 0);
        } else {
          Ask(kSaveQuestion, kStepMessage, 6, 0);
        }
        break;
      case 6:
        if (yes) {
          Close(kSaveEnd);
        } else {
          Ask(kSaveWait, kStepMessage, 0, 2);
        }
        break;
      case 11:
        if (yes) {
          Close(kSaveEnd);
        } else {
          ShowPage(kSaveDeviceWait);
          RequestDevice(g, 0);
        }
        break;
      default:
        break;
    }
  }
  ListMoved(g, kSaveQuestion);
}

// Page 1: the save's notes; message 3 asks for the device after 1.5 s.
void SaveNote(Guest& g) {
  if (CountWait() >= 45 && Data()->message == 3) {
    ShowPage(kSaveDeviceWait);
    RequestDevice(g, 0);
    return;
  }
  if (!Accepted(g)) {
    return;
  }
  game::PlayMenuSound(g, kSoundAccept);
  switch (int32_t(Data()->message)) {
    case 2:
      Close(kSaveEnd);
      break;
    case 3:
      ShowPage(kSaveDeviceWait);
      RequestDevice(g, 0);
      break;
    case 7:
    case 10:
      Ask(kSaveQuestion, kStepMessage, 6, 0);
      break;
    case 9:
      Close(kSaveEnd);
      Data()->answer = 1;
      break;
    default:
      break;
  }
}

// Page 2: the save's wait (the slot read again after 3 s).
void SaveWait(Guest& g) {
  const int32_t state = SlotState(g, 0);
  if (state == 1) {
    Ask(kSaveQuestion, kStepMessage, 4, 0);
    return;
  }
  if (CountWait() < 90) {
    return;
  }
  const int32_t message = int32_t(Data()->message);
  if (message == 0) {
    switch (CheckGameData(g, 0)) {
      case 0:
        Ask(kSaveQuestion, kStepMessage, 1, 0);
        break;
      case 1:
        Ask(kSaveQuestion, kStepMessage, 5, 0);
        break;
      case 2:
        Ask(kSaveNote, kStepMessage, 7, 1);
        break;
      default:
        break;
    }
  } else if (message == 8 && state != 7) {
    if (state == 2) {
      const int32_t status = SlotStatus(g, 0);
      if (status == 2) {
        Ask(kSaveNote, kStepMessage, 10, 1);
      } else if (status == 3) {
        Ask(kSaveNote, kStepMessage, 7, 1);
      }
      PumpSlot(g, 0);
    } else if (state == 3) {
      Ask(kSaveNote, kStepMessage, 9, 1);
    }
  }
}

// Page 3: the device picked (state 4 while the selector is up).
void SaveDeviceWait(Guest& g) {
  if (SlotState(g, 0) == 4) {
    return;
  }
  if (HasDevice(g, 0)) {
    Ask(kSaveWait, kStepMessage, 0, 2);
  } else {
    Ask(kSaveQuestion, kStepMessage, 11, 0);
  }
}

// Page 4: the save's end, posted to the garage (type 2) or type 6.
void SaveEnd(MessageDispatcher* mode) {
  const int32_t type = int32_t(Global(kGameMode));
  const bool yes = int32_t(Data()->answer) == 1;
  if (type == 2) {
    Post(mode, yes ? 44 : 45);
  } else if (type == 6) {
    Post(mode, yes ? 30 : 31);
  }
  BackToHidden();
}

// ---- Kind 1: the load

// SaveScreen::StoreSettings: once, the player's profile settings copied into
// player 0's options; false while the profile's read is pending.
bool StoreSettings(Guest& g) {
  guest::StackFrame frame(g.ctx, 224);
  if (Data()->settings_stored != 0) {
    return true;
  }
  if (Global(kSettingsRequest) == 0) {
    Data()->settings_stored = 1;
    return true;
  }
  if (Global(kSettingsResult) == kIoPending) {
    return false;
  }
  game::SaveOptions& options = game::SaveDataOf(0)->options;
  const game::ProfileSettings* profile =
      At<game::ProfileSettings>(At<u32_be>(Global(kProfileSettings))[1]);
  options.unknown_0[5] = profile->unknown_632 == 0 ? 1 : 0;
  switch (uint32_t(profile->unknown_672)) {
    case 0:
      options.camera_view = 2;
      break;
    case 1:
      options.camera_view = 0;
      break;
    case 2:
      options.camera_view = 1;
      break;
    default:
      // Never seen (the profile's values are 0 to 2): the original's unset local.
      options.camera_view = uint32_t(*At<u32_be>(frame.Local(80)));
      break;
  }
  // Map 0 edited through a copy on the frame, as the original.
  const uint32_t map = AddressOf(&options.maps[0]);
  const uint32_t copy = frame.Local(96);
  auto set_pair = [&](uint32_t first, uint32_t a, uint32_t second, uint32_t b) {
    Memcpy(g, copy, map, sizeof(game::ControlMap));
    At<game::ControlMap>(copy)->buttons[first] = a;
    At<game::ControlMap>(copy)->buttons[second] = b;
    Memcpy(g, map, copy, sizeof(game::ControlMap));
  };
  if (profile->unknown_712 == 0) {
    set_pair(2, 13, 3, 9);
  } else {
    set_pair(2, 9, 3, 13);
  }
  if (profile->unknown_752 == 0) {
    set_pair(1, 14, 9, 7);
  } else {
    set_pair(1, 7, 9, 14);
  }
  Data()->settings_stored = 1;
  return true;
}

// Page 5: the load's questions.
void LoadQuestion(Guest& g) {
  if (ListAccepted(g)) {
    const bool yes = Selection() == 0;
    game::PlayMenuSound(g, kSoundAccept);
    switch (int32_t(Data()->message)) {
      case 1:
        yes ? Ask(kLoadNote, kStepMessage3, 0, 1) : Close(kLoadEnd);
        break;
      case 2:
        yes ? Ask(kLoadNote, kStepMessage3, 0, 1) : Ask(kLoadQuestion, kStepMessage3, 12, 0);
        break;
      case 3:
        if (yes) {
          ShowSignIn(g, 1);
          ShowPage(kLoadSignIn);
        } else {
          Close(kLoadEnd);
        }
        break;
      case 8:
        yes ? Ask(kLoadWait, kStepMessage3, 9, 2) : Close(kLoadEnd);
        break;
      case 12:
        yes ? Close(kLoadEnd) : Ask(kLoadQuestion, kStepMessage3, 2, 0);
        break;
      case 13:
        yes ? Close(kLoadEnd) : Ask(kLoadQuestion, kStepMessage3, 15, 0);
        break;
      case 14:
        yes ? Close(kLoadEnd) : Ask(kLoadQuestion, kStepMessage3, 16, 0);
        break;
      case 15:
        yes ? Ask(kLoadNote, kStepMessage3, 0, 1) : Ask(kLoadQuestion, kStepMessage3, 13, 0);
        break;
      case 16:
        yes ? Ask(kLoadNote, kStepMessage3, 0, 1) : Ask(kLoadQuestion, kStepMessage3, 14, 0);
        break;
      default:
        break;
    }
  }
  ListMoved(g, kLoadQuestion);
}

// The profile settings stored, then the device asked for.
bool StoreAndRequest(Guest& g) {
  if (!StoreSettings(g)) {
    return false;
  }
  ShowPage(kLoadDeviceWait);
  RequestDevice(g, 0);
  return true;
}

// Page 6: the load's note; message 0 goes on by itself after 1.5 s.
void LoadNote(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);  // The original's: StoreSettings reads its own frame.
  if (CountWait() >= 45 && Data()->message == 0 && StoreAndRequest(g)) {
    return;
  }
  if (!Accepted(g)) {
    return;
  }
  game::PlayMenuSound(g, kSoundAccept);
  switch (int32_t(Data()->message)) {
    case 0:
      StoreAndRequest(g);
      break;
    case 5:
    case 6:
    case 11:
      Close(kLoadEnd);
      break;
    case 7:
      Ask(kLoadNote, kStepMessage3, 5, 1);
      break;
    default:
      break;
  }
}

// The loaded save's music and effects volumes, applied as Settings::Read does.
// The game only applies them from the options and pause menus, so after a
// boot the music played at full volume until Options was opened.
void ApplySavedVolumes(Guest& g) {
  const game::SaveOptions& options = game::SaveDataOf(0)->options;
  g.Call(sub_821B80C8, int32_t(int8_t(options.effects_volume)));  // SoundOptions::SetEffectsVolume
  g.Call(sub_821B8198, int32_t(int8_t(options.music_volume)));    // SoundOptions::SetMusicVolume
}

// Page 7: the load's and save's wait.
void LoadWait(Guest& g) {
  const int32_t state = SlotState(g, 0);
  if (CountWait() < 90) {
    return;
  }
  switch (int32_t(Data()->message)) {
    case 10:
      if (state == 1) {
        Ask(kLoadQuestion, kStepMessage3, 1, 0);
      } else if (state == 2) {
        const int32_t status = SlotStatus(g, 0);
        if (status == 2) {
          Ask(kLoadQuestion, kStepMessage3, 16, 0);
        } else if (status == 3) {
          Ask(kLoadQuestion, kStepMessage3, 15, 0);
        }
        PumpSlot(g, 0);
      } else if (state == 3) {
        Ask(kLoadNote, kStepMessage3, 11, 1);
      }
      break;
    case 9:
      if (state == 1) {
        Ask(kLoadQuestion, kStepMessage3, 2, 0);
        break;
      }
      switch (int32_t(CheckGameData(g, 0))) {
        case 0:
          SaveGameData(g);
          Ask(kLoadWait, kStepMessage3, 10, 2);
          break;
        case 2:
          Ask(kLoadQuestion, kStepMessage3, 15, 0);
          break;
        default:
          break;
      }
      break;
    case 4:
      if (state == 1) {
        Ask(kLoadQuestion, kStepMessage3, 1, 0);
      } else if (state == 2) {
        if (SlotStatus(g, 0) == 4) {
          ShowPage(kLoadFind);
        }
        PumpSlot(g, 0);
      } else if (state == 3 && !SlotPending(g, 0)) {
        Memcpy(g, AddressOf(game::SaveDataOf(0)), Buffers()->game_data,
               game::SaveBuffers::kGameDataBytes);
        if (SBX_GET(apply_saved_volumes)) {
          ApplySavedVolumes(g);
        }
        Ask(kLoadNote, kStepMessage3, 6, 1);
      }
      break;
    default:
      break;
  }
}

// Page 8: the device picked: the game data checked and read.
void LoadDeviceWait(Guest& g) {
  if (SlotState(g, 0) == 4) {
    return;
  }
  if (!HasDevice(g, 0)) {
    Close(kLoadEnd);
    return;
  }
  switch (CheckGameData(g, 0)) {
    case 0:
    case 2:
      Ask(kLoadQuestion, kStepMessage3, 8, 0);
      break;
    case 1:
      Ask(kLoadWait, kStepMessage3, 4, 2);
      LoadGameData(g, 0);
      break;
    default:
      break;
  }
}

// Page 9: the load's end, posted to the garage (type 2) or the title (4).
void LoadEnd(MessageDispatcher* mode) {
  const int32_t type = int32_t(Global(kGameMode));
  if (type == 2) {
    Post(mode, 47);
  } else if (type == 4) {
    Post(mode, 14);
  }
  BackToHidden();
}

// Page 10: after the sign-in panes, once the system's UI is down.
void LoadSignIn(Guest& g) {
  if (SystemUiShown()) {
    return;
  }
  if (SlotState(g, 0) == 0) {
    Ask(kLoadQuestion, kStepMessage3, 3, 0);
  } else {
    Ask(kLoadNote, kStepMessage3, 0, 1);
  }
}

// Page 11: the game data looked for.
void LoadFind(Guest& g) {
  switch (FindGameData(g, 0)) {
    case 3:
    case 7:
      PumpSlot(g, 0);
      Ask(kLoadNote, kStepMessage3, 5, 1);
      break;
    case 8:
      Ask(kLoadNote, kStepMessage3, 7, 1);
      break;
    default:
      break;
  }
}

// ---- Kinds 2 to 5: the replays

// Replay::CopyFrom: a replay's parts copied one by one; returns `to`.
game::Replay* CopyReplay(Guest& g, game::Replay* to, const game::Replay* from) {
  const uint32_t t = AddressOf(to);
  const uint32_t f = AddressOf(from);
  Memcpy(g, t, f, offsetof(game::Replay, race_head));
  Memcpy(g, t + offsetof(game::Replay, race_head), f + offsetof(game::Replay, race_head),
         sizeof(to->race_head));
  Memcpy(g, t + offsetof(game::Replay, racers_counts), f + offsetof(game::Replay, racers_counts),
         offsetof(game::Replay, stage) - offsetof(game::Replay, racers_counts));
  Memcpy(g, t + offsetof(game::Replay, stage), f + offsetof(game::Replay, stage),
         sizeof(to->stage));
  for (size_t i = 0; i < std::size(to->entry_words); i++) {
    to->entry_words[i] = uint32_t(from->entry_words[i]);
  }
  to->unknown_215348 = uint32_t(from->unknown_215348);
  for (size_t i = 0; i < std::size(to->race_tail); i++) {
    to->race_tail[i] = uint32_t(from->race_tail[i]);
  }
  to->unknown_215372 = uint32_t(from->unknown_215372);
  game::RaceSnapshotCopy(g, &to->snapshot, &from->snapshot);  // RaceSnapshot::Copy
  Memcpy(g, t + offsetof(game::Replay, inputs), f + offsetof(game::Replay, inputs),
         offsetof(game::Replay, unknown_1334868) - offsetof(game::Replay, inputs));
  return to;
}

// Page 12: the replays' questions.
void ReplayQuestion(Guest& g) {
  if (ListAccepted(g)) {
    game::PlayMenuSound(g, kSoundAccept);
    const bool yes = Selection() == 0;
    switch (int32_t(Data()->message)) {
      case 12:
        Data()->answer = yes ? 1 : 0;
        Close(kReplayEnd);
        break;
      case 6:
        if (yes) {
          Close(kReplayEnd);
        } else {
          ShowPage(kReplayDeviceWait);
          RequestDevice(g, 0);
        }
        break;
      case 5:
        yes ? Close(kReplayEnd) : Ask(kReplayWait, kStepMessage4, 0, 2);
        break;
      case 3:
        if (yes) {
          ShowPage(kReplayDeviceWait);
          RequestDevice(g, 0);
        } else {
          Ask(kReplayQuestion, kStepMessage4, 5, 0);
        }
        break;
      case 1:
        if (yes) {
          Ask(kReplayWait, kStepMessage4, 7, 2);
          game::ReplaysLoad(g, uint32_t(Data()->replay));  // Replays::Load
        } else {
          Data()->answer = 3;
          Close(kReplayEnd);
        }
        break;
      default:
        break;
    }
  }
  ListMoved(g, kReplayQuestion);
}

// Page 13: the replays' notes; message 2 asks for the device after 1.5 s.
void ReplayNote(Guest& g) {
  if (CountWait() >= 45 && Data()->message == 2) {
    ShowPage(kReplayDeviceWait);
    RequestDevice(g, 0);
    return;
  }
  if (!Accepted(g)) {
    return;
  }
  game::PlayMenuSound(g, kSoundAccept);
  switch (int32_t(Data()->message)) {
    case 2:
      ShowPage(kReplayDeviceWait);
      RequestDevice(g, 0);
      break;
    case 4:
      Ask(kReplayQuestion, kStepMessage4, 6, 0);
      break;
    case 8:
    case 10:
      Close(kReplayEnd);
      break;
    case 9:
      Ask(kReplayQuestion, kStepMessage4, 5, 0);
      break;
    case 11:
      Ask(kReplayNote, kStepMessage4, 9, 1);
      break;
    default:
      break;
  }
}

// Page 14: the replays' wait: message 0 the list built, 7 a replay's load.
void ReplayWait(Guest& g) {
  const int32_t state = SlotState(g, 0);
  const int32_t message = int32_t(Data()->message);
  if (message == 0) {
    if (CountWait() < 90) {
      return;
    }
    if (state == 1) {
      Ask(kReplayQuestion, kStepMessage4, 3, 0);
      return;
    }
    if (state != 3 || SlotPending(g, 0)) {
      return;
    }
    const int32_t built = int32_t(game::ReplaysBuildList(g, 0u));  // Replays::BuildList
    if (built == 3) {
      Ask(kReplayNote, kStepMessage4, 9, 1);
      PumpSlot(g, 0);
    } else if (built == 7) {
      if (Buffers()->count == 0) {
        Ask(kReplayNote, kStepMessage4, 4, 1);
      } else {
        Data()->answer = Data()->unknown_8 != 0 ? 1 : 2;
        Close(kReplayEnd);
      }
    }
  } else if (message == 7) {
    if (CountWait() < 90) {
      return;
    }
    if (state == 1) {
      Ask(kReplayQuestion, kStepMessage4, 3, 0);
    } else if (state == 2) {
      if (SlotStatus(g, 0) == 4) {
        const bool flagged =
            game::ReplaysSaveFlag(g, uint32_t(Data()->replay)) != 0;  // Replays::SaveFlag
        Ask(kReplayNote, kStepMessage4, flagged ? 11 : 9, 1);
      }
      PumpSlot(g, 0);
    } else if (state == 3 && !SlotPending(g, 0)) {
      CopyReplay(g, At<game::Replay>(Global(game::kReplay)), At<game::Replay>(Buffers()->replay));
      Ask(kReplayNote, kStepMessage4, 8, 1);
      Data()->answer = 1;
    }
  }
}

// Page 15: the device picked.
void ReplayDeviceWait(Guest& g) {
  if (SlotState(g, 0) == 4) {
    return;
  }
  if (HasDevice(g, 0)) {
    Data()->wait = 0;
    Ask(kReplayWait, kStepMessage4, 0, 2);
  } else {
    Ask(kReplayQuestion, kStepMessage4, 6, 0);
  }
}

// Page 16: the replays' end, posted to type 10 by the answer.
void ReplayEnd(MessageDispatcher* mode) {
  switch (int32_t(Data()->answer)) {
    case 1:
      Post(mode, 11);
      break;
    case 2:
      Post(mode, 13);
      break;
    case 3:
      Post(mode, 14);
      break;
    default:
      Post(mode, 12);
      break;
  }
  BackToHidden();
}

// ---- Kind 6: two players' load, player 0 then 1

uint32_t Player() { return Data()->player; }

// SaveScreen::NextPlayer: player 1 asked next, or the end.
void NextPlayer(Guest& g) {
  const uint32_t player = Player();
  if (player == 1) {
    Close(kPlayersEnd);
    return;
  }
  if (player != 0) {
    return;
  }
  Data()->player = 1;
  if (SlotState(g, 1) == 0) {
    Close(kPlayersEnd);
  } else {
    AskPlayer(kPlayerNote, 1, 1);
    Data()->wait = 0;
  }
  List()->unknown_60 = 1;
}

// Page 17: the players' questions.
void PlayerQuestion(Guest& g) {
  if (ListAccepted(g)) {
    game::PlayMenuSound(g, kSoundAccept);
    const bool yes = Selection() == 0;
    switch (int32_t(Data()->message)) {
      case 9:
        if (yes) {
          NextPlayer(g);
        } else {
          AskPlayer(kPlayerNote, 1, 1);
          Data()->wait = 0;
        }
        break;
      case 8:
        if (yes) {
          NextPlayer(g);
        } else {
          AskPlayer(kPlayerWait, 3, 2);
          Data()->wait = 0;
        }
        break;
      case 6:
        yes ? NextPlayer(g) : AskPlayer(kPlayerQuestion, 8, 0);
        break;
      case 5:
        if (yes) {
          AskPlayer(kPlayerNote, 1, 1);
          Data()->wait = 0;
        } else {
          AskPlayer(kPlayerQuestion, 9, 0);
        }
        break;
      case 4:
        if (yes) {
          LoadGameData(g, Player());
          AskPlayer(kPlayerWait, 10, 2);
          Data()->wait = 0;
        } else {
          AskPlayer(kPlayerQuestion, 8, 0);
        }
        break;
      case 2:
        if (yes) {
          NextPlayer(g);
        } else {
          RequestDevice(g, Player());
          ShowPage(kPlayerDeviceWait);
        }
        break;
      default:
        break;
    }
  }
  ListMoved(g, kPlayerQuestion);
}

// Page 18: the players' notes; message 1 asks for the device after 1.5 s.
void PlayerNote(Guest& g) {
  if (CountWait() >= 45 && Data()->message == 1) {
    RequestDevice(g, Player());
    ShowPage(kPlayerDeviceWait);
    return;
  }
  if (!Accepted(g)) {
    return;
  }
  game::PlayMenuSound(g, kSoundAccept);
  switch (uint32_t(Data()->message)) {
    case 0:
      ShowSignIn(g, 2);
      ShowPage(kPlayerStart);
      break;
    case 1:
      RequestDevice(g, Player());
      ShowPage(kPlayerDeviceWait);
      break;
    case 7:
      AskPlayer(kPlayerQuestion, 9, 0);
      break;
    case 11:
      NextPlayer(g);
      break;
    case 12:
      AskPlayer(kPlayerQuestion, 8, 0);
      break;
    case 13:
      AskPlayer(kPlayerNote, 12, 1);
      break;
    default:
      break;
  }
}

// Page 19: the players' wait: message 3 the game data checked, 10 its read
// (copied into the player's half of the two-player block).
void PlayerWait(Guest& g) {
  const int32_t state = SlotState(g, Player());
  const int32_t message = int32_t(Data()->message);
  if (message == 3) {
    if (CountWait() < 90) {
      return;
    }
    if (state == 1) {
      AskPlayer(kPlayerQuestion, 5, 0);
      return;
    }
    switch (CheckGameData(g, Player())) {
      case 0:
      case 2:
        AskPlayer(kPlayerNote, 7, 1);
        break;
      case 1:
        AskPlayer(kPlayerQuestion, 4, 0);
        LoadGameData(g, Player());
        break;
      default:
        break;
    }
  } else if (message == 10) {
    if (CountWait() < 90) {
      return;
    }
    if (state == 1) {
      AskPlayer(kPlayerQuestion, 5, 0);
    } else if (state == 2) {
      if (SlotStatus(g, Player()) == 4) {
        ShowPage(kPlayerFind);
      }
      PumpSlot(g, Player());
    } else if (state == 3 && !SlotPending(g, Player())) {
      constexpr uint32_t kHalf = game::TwoPlayerSave::kPlayerBytes;
      const uint32_t block = TwoPlayerBlock(g);
      Memcpy(g, block + Player() * kHalf, Buffers()->game_data, kHalf);
      AskPlayer(kPlayerNote, 11, 1);
      Data()->answer = 1;
    }
  }
}

// Page 20: the device picked.
void PlayerDeviceWait(Guest& g) {
  if (SlotState(g, Player()) == 4) {
    return;
  }
  if (HasDevice(g, Player())) {
    Data()->wait = 0;
    AskPlayer(kPlayerWait, 3, 2);
  } else {
    AskPlayer(kPlayerQuestion, 2, 0);
  }
}

// Page 21: the end; when only one player's slot answers, that player's half
// of the two-player block is copied over the other's.
void PlayersEnd(Guest& g, MessageDispatcher* mode) {
  const bool first = SlotState(g, 0) != 0;
  const bool second = SlotState(g, 1) != 0;
  if (first != second) {
    constexpr uint32_t kHalf = game::TwoPlayerSave::kPlayerBytes;
    const uint32_t block = TwoPlayerBlock(g);
    const uint32_t again = TwoPlayerBlock(g);
    if (first) {
      Memcpy(g, again + kHalf, block, kHalf);
    } else {
      Memcpy(g, block, again + kHalf, kHalf);
    }
  }
  Post(mode, 31);
  BackToHidden();
}

// Page 22: the player's start, once the system's UI is down: a player with
// no slot is skipped.
void PlayerStart(Guest& g) {
  if (SystemUiShown()) {
    return;
  }
  if (SlotState(g, Player()) == 0) {
    const uint32_t player = Player();
    if (player == 0) {
      Data()->player = 1;
    } else if (player == 1) {
      ShowPage(kPlayersEnd);
    }
    return;
  }
  const uint32_t player = Player();
  if (player == 0) {
    List()->unknown_60 = 0;
  } else if (player == 1) {
    List()->unknown_60 = 1;
  }
  Data()->message = 1;
  Data()->dialog = 1;
  game::StartTransition(Pages(), kStepMessage5, game::kNoPage, kPlayerNote);
  Data()->wait = 0;
}

// Page 23: the game data looked for.
void PlayerFind(Guest& g) {
  switch (FindGameData(g, Player())) {
    case 3:
    case 7:
      PumpSlot(g, Player());
      AskPlayer(kPlayerNote, 12, 1);
      break;
    case 8:
      AskPlayer(kPlayerNote, 13, 1);
      break;
    default:
      break;
  }
}

// ---- Kind 7: the controller pick

// A player's pad's ActionPressed, unless the player's entry is blocked.
bool PlayerPressed(Guest& g, uint32_t player, uint32_t action) {
  constexpr uint32_t kActionPressedSlot = 10;
  const game::ActionMapperEntry* entry =
      Element<game::ActionMapperEntry>(game::kMapperEntries, At<u32_be>(game::kPlayerEntryIndex)[player]);
  if (int32_t(entry->disabled) == 1) {
    return false;
  }
  return (g.CallVirtual(entry->mapper.get(), kActionPressedSlot, action) & 0xFF) != 0;
}

// Page 24: player 0's accept or cancel, or another player's pick action.
void PickController(Guest& g) {
  uint32_t picked;
  if (PlayerPressed(g, 0, game::kMenuAccept) || PlayerPressed(g, 0, game::kMenuCancel)) {
    picked = 0;
  } else if (PlayerPressed(g, 1, kPickAction)) {
    picked = 1;
  } else if (PlayerPressed(g, 2, kPickAction)) {
    picked = 2;
  } else if (PlayerPressed(g, 3, kPickAction)) {
    picked = 3;
  } else {
    return;
  }
  Data()->picked_player = picked;
  Close(kPickEnd);
}

// Page 25: the pick's end, posted to the title.
void PickEnd(MessageDispatcher* mode) {
  Post(mode, 16);
  BackToHidden();
}

// ---- Show, Update and Draw

// SaveScreen::Show (state 4): the kind's first page; the save buffers made
// first for kinds 0, 1 and 6.
void Show(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, under which the kinds' frames sit.
  const uint32_t kind = Data()->kind;
  if (kind == 0 || kind == 1 || kind == 6) {
    game::SaveBuffersCreate(g);  // SaveBuffers::Create
  }
  switch (kind) {
    case 0:
      StartCheck(g);
      break;
    case 1:
      Start(g);
      break;
    case 2:
      ShowKind2(g);
      break;
    case 3:
      ShowKind3(g);
      break;
    case 4:
      ShowKind4(g);
      break;
    case 5:
      ShowKind5(g);
      break;
    case 6:
      ShowKind6(g);
      break;
    case 7:
      ShowKind7(g);
      break;
    default:
      break;
  }
}

// SaveScreen::Update (state 5, every tick): the running step, else the movie
// unless no dialog is up.
void Update(Guest& g) {
  guest::StackFrame frame(g.ctx, 144);  // The original's, under which the steps' frames sit.
  static constexpr game::TransitionStep kSteps[] = {
      ShowMessage, MoveSelection, CloseDialog, ShowMessage3, ShowMessage4, ShowMessage5, ShowNotice,
  };
  UiMovie* movie = game::FindMovie(game::kSaveScreenMovie);
  ScreenPages* pages = Pages();
  const int32_t step = pages->pending;
  if (step == game::kNoPage) {
    if (Data()->dialog != SaveScreenData::kNoDialog) {
      game::RunMovie(g, movie);
    }
    return;
  }
  bool done = true;
  if (step >= 0) {
    done = uint32_t(step) < std::size(kSteps) && kSteps[step](g, &pages->unknown_24);
  }
  if (done) {
    game::FinishTransition(Pages());
  }
}

// Draw's cancel: the kind's end page, unless a step runs or it's there.
void CancelToEnd() {
  ScreenPages* pages = Pages();
  const int32_t page = pages->page;
  if (page == game::kNoPage && pages->pending != game::kNoPage) {
    return;
  }
  if (Data()->cancelled == 0) {
    return;
  }
  for (int32_t end : {kHide, kSaveEnd, kLoadEnd, kReplayEnd, kPlayersEnd, kPickEnd}) {
    if (page == end) {
      return;
    }
  }
  switch (uint32_t(Data()->kind)) {
    case 0:
      Close(kSaveEnd);
      break;
    case 1:
      Close(kLoadEnd);
      break;
    case 2:
    case 3:
    case 4:
    case 5:
      Data()->answer = 0;
      Close(kReplayEnd);
      break;
    case 6:
      if (Data()->dialog == SaveScreenData::kNoDialog) {
        ShowPage(kPlayersEnd);
      } else {
        Close(kPlayersEnd);
      }
      break;
    case 7:
      Close(kPickEnd);
      break;
    default:
      break;
  }
}

void RunPage(Guest& g, int32_t page, MessageDispatcher* mode) {
  switch (page) {
    case kSaveQuestion: SaveQuestion(g); break;
    case kSaveNote: SaveNote(g); break;
    case kSaveWait: SaveWait(g); break;
    case kSaveDeviceWait: SaveDeviceWait(g); break;
    case kSaveEnd: SaveEnd(mode); break;
    case kLoadQuestion: LoadQuestion(g); break;
    case kLoadNote: LoadNote(g); break;
    case kLoadWait: LoadWait(g); break;
    case kLoadDeviceWait: LoadDeviceWait(g); break;
    case kLoadEnd: LoadEnd(mode); break;
    case kLoadSignIn: LoadSignIn(g); break;
    case kLoadFind: LoadFind(g); break;
    case kReplayQuestion: ReplayQuestion(g); break;
    case kReplayNote: ReplayNote(g); break;
    case kReplayWait: ReplayWait(g); break;
    case kReplayDeviceWait: ReplayDeviceWait(g); break;
    case kReplayEnd: ReplayEnd(mode); break;
    case kPlayerQuestion: PlayerQuestion(g); break;
    case kPlayerNote: PlayerNote(g); break;
    case kPlayerWait: PlayerWait(g); break;
    case kPlayerDeviceWait: PlayerDeviceWait(g); break;
    case kPlayersEnd: PlayersEnd(g, mode); break;
    case kPlayerStart: PlayerStart(g); break;
    case kPlayerFind: PlayerFind(g); break;
    case kPickController: PickController(g); break;
    case kPickEnd: PickEnd(mode); break;
    case kHide: BackToHidden(); break;  // SaveScreen::Page26
    default: break;  // -1: none.
  }
}

// SaveScreen::Draw (state 5, every draw): the cancel, the page, then the
// machine's next state (the save buffers freed for kinds 0 and 1).
void Draw(Guest& g, FrontEndScreen* screen, MessageDispatcher* mode) {
  guest::StackFrame frame(g.ctx, 368);  // The original's, under which the pages' frames sit.
  CancelToEnd();
  RunPage(g, Pages()->page, mode);
  const uint32_t next = Data()->next_state;
  if (next != SaveScreenData::kNoState) {
    screen->machine.state = next;
    Data()->next_state = SaveScreenData::kNoState;
    if (Data()->kind < 2) {
      game::DestroySaveBuffers(g);  // SaveBuffers::Destroy (sub_8228CCE0)
    }
  }
}

// SaveScreen::Leave (message 4): the movie deleted; the garage-side modes
// (2, 4, 6, 8, 10) close the machine too.
void Leave(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  screen->machine.state = kStateClosing;
  game::FinishMovie(g, game::FindMovie(game::kSaveScreenMovie));
  game::DeleteMovie(g, game::kSaveScreenMovie);
  const int32_t mode = int32_t(Global(kGameMode));
  if (mode == 2 || mode == 4 || mode == 6 || mode == 8 || mode == 10) {
    game::QueueMessage(dispatcher, ScreenMessage::kClose);
  }
}

// SaveScreen::OnLeft (state 7, message 4): the blocks freed.
void OnLeft(Guest& g) {
  game::ReleaseMenuList(g, List());  // MenuList::Release
  game::FreePages(g, Global(game::kSaveScreenPages));
  game::FreePages(g, Global(game::kSaveScreenList));
  game::FreePages(g, Global(game::kSaveScreenData));
  Global(game::kSaveScreenPages) = 0;
  Global(game::kSaveScreenList) = 0;
  Global(game::kSaveScreenData) = 0;
}

}  // namespace

// SaveScreen::OnLeft
extern "C" GUEST_FUNC(sub_821A01C0) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A01C0)
  OnLeft(g);
}

// SaveScreen::OpenMovie
extern "C" GUEST_FUNC(sub_821A0230) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A0230)
  ctx.r3.u64 = game::UiMoviesOpen(g, game::kSaveScreenMovie, kMovieAsset);
}

// SaveScreen::Cancel
extern "C" GUEST_FUNC(sub_821A0240) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A0240)
  Data()->cancelled = 1;
}

// SaveScreen::Page26: hidden on the next tick.
extern "C" GUEST_FUNC(sub_821A0858) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A0858)
  Data()->next_state = kStateHidden;
}

// SaveScreen::OnEnter
extern "C" GUEST_FUNC(sub_821A0B28) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A0B28)
  Create(g, At<FrontEndScreen>(ctx.r3.u32));
}

// SaveScreen::WaitMovie
extern "C" GUEST_FUNC(sub_821A0C10) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A0C10)
  WaitMovie(At<FrontEndScreen>(ctx.r3.u32));
}

// SaveScreen::OpenKind0 to 7
#define SBX_SAVE_OPEN_KIND(address, kind)               \
  extern "C" GUEST_FUNC(sub_##address) {                \
    SBX_SAVE_SCREEN_FALLBACK(sub_##address)             \
    OpenKind(At<FrontEndScreen>(ctx.r3.u32), kind);     \
  }
SBX_SAVE_OPEN_KIND(821A0C80, 0)
SBX_SAVE_OPEN_KIND(821A0CB0, 1)
SBX_SAVE_OPEN_KIND(821A0CE0, 6)
SBX_SAVE_OPEN_KIND(821A0D10, 3)
SBX_SAVE_OPEN_KIND(821A0D40, 2)
SBX_SAVE_OPEN_KIND(821A0D70, 4)
SBX_SAVE_OPEN_KIND(821A0DA0, 5)
SBX_SAVE_OPEN_KIND(821A0DD0, 7)

// SaveScreen::Leave
extern "C" GUEST_FUNC(sub_821A3270) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A3270)
  Leave(g, At<FrontEndScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// SaveScreen::Update
extern "C" GUEST_FUNC(sub_821A49E8) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A49E8)
  Update(g);
}

// SaveScreen::Show
extern "C" GUEST_FUNC(sub_821A4B50) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A4B50)
  Show(g);
}

// SaveScreen::ShowKind2 to 7
#define SBX_SAVE_SHOW_KIND(address, function)   \
  extern "C" GUEST_FUNC(sub_##address) {        \
    SBX_SAVE_SCREEN_FALLBACK(sub_##address)     \
    function(g);                                \
  }
SBX_SAVE_SHOW_KIND(821A0258, ShowKind2)
SBX_SAVE_SHOW_KIND(821A0338, ShowKind3)
SBX_SAVE_SHOW_KIND(821A03F8, ShowKind4)
SBX_SAVE_SHOW_KIND(821A04C8, ShowKind5)
SBX_SAVE_SHOW_KIND(821A0590, ShowKind6)
SBX_SAVE_SHOW_KIND(821A0658, ShowKind7)

// SaveScreen::NextPlayer
extern "C" GUEST_FUNC(sub_821A0870) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A0870)
  NextPlayer(g);
}

// SaveScreen::StoreSettings
extern "C" GUEST_FUNC(sub_821A09D0) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A09D0)
  ctx.r3.u64 = StoreSettings(g) ? 1 : 0;
}

// SaveScreen::Draw's pages (r3 the mode)
#define SBX_SAVE_PAGE(address, function)    \
  extern "C" GUEST_FUNC(sub_##address) {    \
    SBX_SAVE_SCREEN_FALLBACK(sub_##address) \
    function(g);                            \
  }
#define SBX_SAVE_END_PAGE(address, function)            \
  extern "C" GUEST_FUNC(sub_##address) {                \
    SBX_SAVE_SCREEN_FALLBACK(sub_##address)             \
    function(At<MessageDispatcher>(ctx.r3.u32));        \
  }
SBX_SAVE_PAGE(821A0E00, SaveQuestion)       // Page0
SBX_SAVE_PAGE(821A1018, SaveNote)           // Page1
SBX_SAVE_PAGE(821A11B8, SaveWait)           // Page2
SBX_SAVE_PAGE(821A1408, SaveDeviceWait)     // Page3
SBX_SAVE_END_PAGE(821A3348, SaveEnd)        // Page4
SBX_SAVE_PAGE(821A14D0, LoadQuestion)       // Page5
SBX_SAVE_PAGE(821A17E0, LoadNote)           // Page6
SBX_SAVE_PAGE(821A1958, LoadWait)           // Page7
SBX_SAVE_PAGE(821A1C98, LoadDeviceWait)     // Page8
SBX_SAVE_END_PAGE(821A33F8, LoadEnd)        // Page9
SBX_SAVE_PAGE(821A1DD8, LoadSignIn)         // Page10
SBX_SAVE_PAGE(821A1EC0, LoadFind)           // Page11
SBX_SAVE_PAGE(821A1F78, ReplayQuestion)     // Page12
SBX_SAVE_PAGE(821A21D0, ReplayNote)         // Page13
SBX_SAVE_PAGE(821A4D30, ReplayWait)         // Page14
SBX_SAVE_PAGE(821A2380, ReplayDeviceWait)   // Page15
SBX_SAVE_END_PAGE(821A3478, ReplayEnd)      // Page16
SBX_SAVE_PAGE(821A2470, PlayerQuestion)     // Page17
SBX_SAVE_PAGE(821A27C0, PlayerNote)         // Page18
SBX_SAVE_PAGE(821A2A70, PlayerWait)         // Page19
SBX_SAVE_PAGE(821A2E30, PlayerDeviceWait)   // Page20
SBX_SAVE_PAGE(821A0728, PlayerStart)        // Page22
SBX_SAVE_PAGE(821A2F90, PlayerFind)         // Page23
SBX_SAVE_PAGE(821A30D8, PickController)     // Page24
SBX_SAVE_END_PAGE(821A35F0, PickEnd)        // Page25

// SaveScreen::Page21
extern "C" GUEST_FUNC(sub_821A3510) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A3510)
  PlayersEnd(g, At<MessageDispatcher>(ctx.r3.u32));
}

// SaveScreen::CloseDialog
extern "C" GUEST_FUNC(sub_821A3650) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A3650)
  ctx.r3.u64 = CloseDialog(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// SaveScreen::MoveSelection
extern "C" GUEST_FUNC(sub_821A3730) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A3730)
  ctx.r3.u64 = MoveSelection(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// Replay::CopyFrom
void game::ReplayCopyFrom(Guest& g, Replay* to, const Replay* from) { CopyReplay(g, to, from); }

// Returns r3.
extern "C" GUEST_FUNC(sub_821A4BF0) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A4BF0)
  const uint32_t to = ctx.r3.u32;
  game::ReplayCopyFrom(g, At<game::Replay>(to), At<game::Replay>(ctx.r4.u32));
  ctx.r3.u64 = to;
}

// SaveScreen::Draw
extern "C" GUEST_FUNC(sub_821A5038) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A5038)
  Draw(g, At<FrontEndScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// SaveScreen::SetText, SetNote and SetMessage: r3 the string, r4 to r10 its
// arguments, spilled into the caller's frame as the game's variadic setters
// do.
#define SBX_SAVE_SCREEN_TEXT(address, function)                                           \
  extern "C" GUEST_FUNC(sub_##address) {                                                  \
    SBX_SAVE_SCREEN_FALLBACK(sub_##address)                                               \
    const uint32_t args = game::SpillTextArguments(                                       \
        ctx.r1.u32 + game::kSpilledArguments,                                             \
        {ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64}); \
    function(g, ctx.r3.u32, args);                                                        \
  }
SBX_SAVE_SCREEN_TEXT(821A37E0, SetQuestionText)
SBX_SAVE_SCREEN_TEXT(821A38D8, SetNoteText)
SBX_SAVE_SCREEN_TEXT(821A3978, SetNoticeText)

// SaveScreen::StartCheck and Start
extern "C" GUEST_FUNC(sub_821A3A68) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A3A68)
  StartCheck(g);
}
extern "C" GUEST_FUNC(sub_821A3B58) {
  SBX_SAVE_SCREEN_FALLBACK(sub_821A3B58)
  Start(g);
}

// SaveScreen::ShowMessage, ShowMessage3, 4 and 5 and ShowNotice: r3 the
// step's started word; 1 once the step has ended.
#define SBX_SAVE_SCREEN_STEP(address, function)                          \
  extern "C" GUEST_FUNC(sub_##address) {                                 \
    SBX_SAVE_SCREEN_FALLBACK(sub_##address)                              \
    ctx.r3.u64 = function(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;            \
  }
SBX_SAVE_SCREEN_STEP(821A3C80, ShowMessage)
SBX_SAVE_SCREEN_STEP(821A3F70, ShowMessage3)
SBX_SAVE_SCREEN_STEP(821A42C8, ShowMessage4)
SBX_SAVE_SCREEN_STEP(821A45B8, ShowMessage5)
SBX_SAVE_SCREEN_STEP(821A48F8, ShowNotice)
