// The type 12 (online) mode: its Init, the delegate
// steps Modes::Tick runs each tick, its +32 member's Interrupt, ForceExit and
// Resume, the screens' common transitions (by screen id), and the helpers the
// mode's screens share.

#include "game/online_mode.h"
#include "game/archive.h"
#include "game/game_modes.h"
#include "game/menu_sounds.h"
#include "game/online_screens.h"

#include "base/settings.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/car_spec.h"
#include "game/sound_layer.h"
#include "game/strings.h"
#include "game/type12_mode.h"
#include "game/type12_screens.h"
#include "game/type2_screens.h"
#include "game/type67_modes.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"
#include "game/type12_mode.h"
#include "game/ui_movie_text.h"
#include "hooks/parking_area_wheels.h"
#include "renderer/buffers.h"

#include <iterator>


namespace game::online_mode {

using guest::At;
using guest::Guest;

UiMovie* Movie(uint32_t id) { return FindMovie(id); }

void ShowPageAfter(ScreenPages* pages, int32_t page, int32_t transition) {
  if (transition == kNoPage) {
    ShowPage(pages, page);
  } else {
    StartTransition(pages, transition, kNoPage, page);
  }
}

uint32_t RunUiMovie(Guest& g, UiMovie* movie) { return UiMovieRun(g, movie, 0u); }

void PlayLooping(Guest& g, UiMovie* movie, int32_t named) {
  PlayNamed(g, movie, named);
  LoopLastStarted(g, movie);
}

void SetText(Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t string) {
  SetSceneText(g, movie, scene, uint32_t(node), string);
}

void ShowNode(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieShowNode(movie, scene, node);  // UiMovie::ShowNode
}

void HideNode(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieHideNode(movie, scene, node);  // UiMovie::HideNode
}

void SetNodeTexture(Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t entry) {
  UiMovieSetNodeTexture(movie, scene, node, entry);  // UiMovie::SetNodeTexture
}

void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string, uint32_t a, uint32_t b,
                 uint32_t c) {
  UiMovieSetNodeText(g, movie, node, string, a, b, c);
}

void ScrollText(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieScrollText(g, movie, scene, node, 1u);
  UiMovieRestartTextScroll(g, movie, scene, node);
}

uint32_t StringOf(uint32_t table, uint32_t index) { return *guest::Element<u32_be>(table, index); }

void HideRows(Guest& g, UiMovie* movie, int32_t rows, int32_t labels, bool hide_labels_by_node) {
  constexpr int32_t kRows = 27;
  for (int32_t row = 1; row <= kRows; row++) {
    MovieGroup* group = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, rows, row));
    for (uint32_t child = 6; child <= 9; child++) {
      Child(group, child)->visible = 0;
    }
    HideNode(g, movie, rows, row);
    if (hide_labels_by_node) {
      HideNode(g, movie, labels, row + 5);
    } else {
      UiMovieFindNode(movie, labels, row + 5)->visible = 0;
    }
  }
}

bool FadeOutStep(Guest& g, u32_be* started, uint32_t movie, int32_t passes) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  UiMovie* shown = Movie(movie);
  if (*started == 0) {
    ScreenFadesFadeOut(passes, 0, 0, 0, 0);
    *started = 1;
  }
  online_mode::RunUiMovie(g, shown);
  return FadesDone();
}

void CloseScreen(Guest& g, FrontEndScreen* screen, uint32_t movie) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  FinishMovie(g, Movie(movie));
  if (screen->deletes_movie != 0) {
    DeleteMovie(g, movie);
    screen->movie_loaded = 0;
  }
}

void LeaveScreen(Guest& g, FrontEndScreen* screen, uint32_t movie, MessageDispatcher* dispatcher,
                 uint32_t message) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  screen->machine.state = 7;
  if (UiMovie* shown = Movie(movie)) {
    FinishMovie(g, shown);
  }
  DeleteMovie(g, movie);
  QueueMessage(dispatcher, message);
}

}  // namespace game::online_mode

namespace game {

using guest::AddressOf;
using guest::At;
using guest::Guest;

// ---- The screens' common transitions (Type12Screen*::InitBase): the same
// ten for every screen of ids 6 to 13, each its own handlers.

namespace {

// The InitBase's functors as the game builds them on its 784-byte frame.
constexpr uint32_t kCommonFrame = 784;
constexpr FunctorSlots kCommonSlots[] = {{388, 420}, {164, 484}, {292, 612}, {228, 548}, {356, 676},
                                         {132, 452}, {196, 516}, {260, 580}, {324, 644}, {100, 708}};

// One screen's handlers: create, open movie, wait for the movie, start,
// tick, draw, leave and destroy.
struct CommonHandlers {
  uint32_t create, open_movie, wait_for_movie, start, tick, draw, leave, destroy;
};

void AddCommon(Guest& g, StateTable* machine, uint32_t owner, const CommonHandlers& h) {
  const Transition transitions[] = {
      {0, 1, h.create, 0},     {1, 1, h.open_movie, 2}, {2, 1, h.wait_for_movie, 0},
      {4, 1, h.start, 5},      {5, 1, h.tick, 0},       {5, 0, h.draw, 0},
      {5, 4, h.leave, 0},      {9, 4, h.leave, 0},      {10, 4, h.leave, 0},
      {7, 4, h.destroy, 6},
  };
  AddTransitionsOnFrame(g, machine, owner, transitions, kCommonSlots, kCommonFrame);
}

// By screen id.
constexpr CommonHandlers kOnlineMenu = {0x82263408, 0x82263280, 0x82263580, 0x82265650,
                                        0x82266038, 0x822653C8, 0x82263740, 0x822634F0};
constexpr CommonHandlers kSessionRoom = {0x82266620, 0x822661C0, 0x82266878, 0x8226A248,
                                         0x8226D778, 0x8226D9E0, 0x822670E0, 0x822667D0};
constexpr CommonHandlers kSessionList = {0x8225E990, 0x8225E320, 0x8225EB58, 0x8225F648,
                                         0x82260778, 0x82260888, 0x8225ECB8, 0x8225EAC8};
constexpr CommonHandlers kOnlineResults = {0x82260A08, 0x822609B0, 0x82260C10, 0x822624F0,
                                           0x82263138, 0x82262398, 0x82260D90, 0x82260B80};
constexpr CommonHandlers kDialog10 = {0x82285130, 0x82285028, 0x82285298, 0x82285858,
                                      0x82285710, 0x82285740, 0x82285380, 0x82285218};
constexpr CommonHandlers kDialog11 = {0x82274428, 0x82274408, 0x82274588, 0x82274F50,
                                      0x82274E20, 0x82274E48, 0x82274680, 0x82274508};
constexpr CommonHandlers kDialog12 = {0x8227C248, 0x8227C1D8, 0x8227C3B0, 0x8227CB08,
                                      0x8227C9D8, 0x8227CA08, 0x8227C528, 0x8227C330};
constexpr CommonHandlers kDialog13 = {0x8227B3C0, 0x8227B3B0, 0x8227B520, 0x8227BE60,
                                      0x8227BD20, 0x8227BD48, 0x8227B608, 0x8227B4A0};

// The InitBases' addresses' handlers, for their overrides.
void AddOnlineMenu(Guest& g, StateTable* m, uint32_t owner) { AddCommon(g, m, owner, kOnlineMenu); }
void AddSessionRoom(Guest& g, StateTable* m, uint32_t owner) { AddCommon(g, m, owner, kSessionRoom); }
void AddSessionList(Guest& g, StateTable* m, uint32_t owner) { AddCommon(g, m, owner, kSessionList); }
void AddOnlineResults(Guest& g, StateTable* m, uint32_t owner) { AddCommon(g, m, owner, kOnlineResults); }
void AddDialog10(Guest& g, StateTable* m, uint32_t owner) { AddCommon(g, m, owner, kDialog10); }
void AddDialog11(Guest& g, StateTable* m, uint32_t owner) { AddCommon(g, m, owner, kDialog11); }
void AddDialog12(Guest& g, StateTable* m, uint32_t owner) { AddCommon(g, m, owner, kDialog12); }
void AddDialog13(Guest& g, StateTable* m, uint32_t owner) { AddCommon(g, m, owner, kDialog13); }

}  // namespace

void AddType12CommonTransitions(Guest& g, StateTable* machine, uint32_t id, uint32_t owner) {
  switch (id) {
    case 6:
      AddOnlineMenu(g, machine, owner);
      break;
    case 7:
      AddSessionRoom(g, machine, owner);
      break;
    case 8:
      AddSessionList(g, machine, owner);
      break;
    case 9:
      AddOnlineResults(g, machine, owner);
      break;
    case 10:
      AddDialog10(g, machine, owner);
      break;
    case 11:
      AddDialog11(g, machine, owner);
      break;
    case 12:
      AddDialog12(g, machine, owner);
      break;
    case 13:
      AddDialog13(g, machine, owner);
      break;
  }
}

// ---- The mode

namespace {

using online_mode::Movie;

constexpr uint32_t kStrings = 59;
constexpr uint32_t kStandScene = 1;
constexpr uint32_t kFadeInPasses = 0x82001BE4;  // Read-only.
constexpr uint32_t kPreviousModeType = 0x825F3268;
// A word next to the players' flags, cleared when the mode opens anything but
// the mode select.
constexpr uint32_t kOnlineReturnFlag = 0x826AA830;
constexpr uint32_t kAudioManager = 0x826B5960;
constexpr uint32_t kMenuBank = 1;
constexpr uint32_t kMusicBank = 2;

// The mode's messages to its screens.
struct Type12Message {
  static constexpr uint32_t kTick = 0;
  static constexpr uint32_t kDraw = 1;
  static constexpr uint32_t kCloseShown = 3;
  static constexpr uint32_t kLeaveAll = 4;
  static constexpr uint32_t kOpenModeSelect = 5;
  static constexpr uint32_t kOpenScreen3 = 9;
  static constexpr uint32_t kOpenTimeAttack = 10;
  static constexpr uint32_t kOpenRoom = 13;
  static constexpr uint32_t kOpenResults = 15;
  static constexpr uint32_t kForceExit = 20;  // Plus the shown screen's index.
  static constexpr uint32_t kDialogCancel = 37;
  static constexpr uint32_t kRankingCancel = 43;
  static constexpr uint32_t kResume = 44;
};

// The screens' states the mode reads.
struct Type12State {
  static constexpr uint32_t kRunning = 5;
  static constexpr uint32_t kLeaveAsked = 8;
  static constexpr uint32_t kDormant = 9;
  static constexpr uint32_t kLeaveAll = 10;
  static constexpr uint32_t kToRace = 11;
  static constexpr uint32_t kToGarage = 13;
  static constexpr uint32_t kToTitle = 14;
  static constexpr uint32_t kToMode12 = 15;
  static constexpr uint32_t kToTitleAgain = 6;
};

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

ModeType12Block* Block(Mode852* mode) { return At<ModeType12Block>(mode->unknown_848); }
void Queue(Mode852* mode, uint32_t message) { QueueMessage(mode->mode.dispatcher(), message); }
OnlineMatch* Match() { return online_mode::Object<OnlineMatch>(OnlineModeWords::kMatch); }

// ModeType12::MachineOf (sub_82275308): the screen by index; address 0's
// words for an index with none, as the game writes them.
FrontEndScreen* MachineOf(Guest& g, ModeType12Block* block, int32_t index) {
  return reinterpret_cast<FrontEndScreen*>(
      guest::Host(guest::AddressOf(Type12MachineOf(block, uint32_t(index)))));
}
FrontEndScreen* Shown(Guest& g, ModeType12Block* block) { return MachineOf(g, block, block->shown); }
// ModeType12::AllLoaded (sub_822753D8) and FindShown (sub_822754E0).
uint32_t AllLoaded(Guest& g, ModeType12Block* block) { return Type12AllLoaded(block); }
void FindShown(Guest& g, ModeType12Block* block) { Type12FindShown(block); }

void ClearAnswer(NextMode* answer) {
  answer->mode = 0;
  answer->change = 0;
}

// The delegate the original builds on its frame (at `offset`) before setting it.
void SetStepOnFrame(guest::StackFrame& frame, Mode852* mode, uint32_t thunk, uint32_t offset = 80) {
  *At<u32_be>(frame.Local(offset)) = thunk;
  *At<u32_be>(frame.Local(offset + 4)) = 0;
  SetModeStep(&mode->mode, thunk);
}

// The answer built on the frame at +80: byte 0 set, bytes 1 to 3 as the
// stack holds them, then the mode; the word at +84 cleared after.
NextMode BuildAnswer(guest::StackFrame& frame, uint32_t next) {
  NextMode* built = At<NextMode>(frame.Local(80));
  built->mode = next;
  built->change = 1;
  const NextMode answer = *built;
  built->mode = 0;
  return answer;
}

// The audio manager's slots on numbers kept on the frame.
uint32_t AudioCall(Guest& g, uint32_t slot, uint32_t bank_word, uint32_t cue_word = 0) {
  void* manager = At<void>(Global(kAudioManager));
  return cue_word == 0 ? g.CallVirtual(manager, slot, bank_word)
                       : g.CallVirtual(manager, slot, bank_word, cue_word);
}
u32_be* Word(guest::StackFrame& frame, uint32_t offset) { return At<u32_be>(frame.Local(offset)); }
bool BankLoading(Guest& g, guest::StackFrame& frame, uint32_t at, uint32_t bank) {
  *Word(frame, at) = bank;
  return (AudioCall(g, AudioManagerSlots::kIsLoading, frame.Local(at)) & 0xFF) != 0;
}
// A cue stopped when playing: asked with the cue at `at` and the bank at
// `at` + 4, stopped with the next pair.
void StopIfPlaying(Guest& g, guest::StackFrame& frame, uint32_t at, uint32_t bank, uint32_t cue) {
  *Word(frame, at) = cue;
  *Word(frame, at + 4) = bank;
  if ((AudioCall(g, AudioManagerSlots::kIsCuePlaying, frame.Local(at + 4), frame.Local(at)) & 0xFF) == 0) {
    return;
  }
  *Word(frame, at + 8) = cue;
  *Word(frame, at + 12) = bank;
  AudioCall(g, AudioManagerSlots::kStopCue, frame.Local(at + 12), frame.Local(at + 8));
}
// Sound::Play (sub_82173710) of a cue, bank and cue handed by address.
void PlayCue(Guest& g, guest::StackFrame& frame, uint32_t bank_at, uint32_t cue_at, uint32_t bank,
             uint32_t cue) {
  *Word(frame, cue_at) = cue;
  *Word(frame, bank_at) = bank;
  PlaySoundCue(g, At<guest::u32_be>(frame.Local(bank_at)), At<guest::u32_be>(frame.Local(cue_at)));
}

// Session::Leave (sub_8225E218) and OnlineMatchFree, the
// online layer's.
void LeaveSession(Guest& g) { SystemLinkEndSession(g); }
void FreeSession(Guest& g) { OnlineMatchFree(g); }

// The screen the mode opens first: after a race the time attack (4) or
// screen 3 by the session's words, else the results (9) or the room (7); else
// the mode select.
int32_t FirstScreen() {
  const bool after_race = Global(kPreviousModeType) == ModeTypes::kRace;
  const bool match = Global(OnlineModeWords::kMatch) != 0;
  if (after_race && match && Match()->unknown_240 != 0) {
    return 4;
  }
  if (after_race && match && Match()->unknown_236 != 0) {
    return 3;
  }
  const uint32_t room = Global(kOnlineBackToRoom);
  if (after_race && room == 0) {
    return 9;
  }
  if (room == 1) {
    return 7;
  }
  return 0;
}

// ModeType12::Init (slot 0): the strings and the stand's scene, the block
// with its 14 screens added to the dispatcher in order, and the first screen.
void Init(Guest& g, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 224);  // The original's: the Inits' frames sit below it.
  ResetUiMovies(g);  // UiMovies::Reset
  StringsLoad(g, At<StringTable>(Global(kStringTable)), kStrings);
  ArchiveWaitIdle(g);                 // Archive::WaitIdle
  hooks::CreateStandScene(g, kStandScene);  // StandScene::Create (wrapped)
  mode->unknown_848 = AllocPages(g, sizeof(ModeType12Block));
  ScreenFadesFadeIn(int32_t(*At<i32_be>(kFadeInPasses)), 0, 0, 0, 0);
  ModeType12Block* block = Block(mode);
  ModeSelectInitStates(g, &block->mode_select);
  InitType12CarPick(g, &block->car_pick);        // Type12Screen1::InitStates
  Type12MenuInitStates(g, &block->screen3);         // Type12Screen3::InitStates
  InitRanking(g, &block->ranking);  // NetRanking::InitStates
  TimeAttackInitStates(g, &block->time_attack);
  LobbyInitStates(g, &block->online_menu);  // Type12Screen6::InitStates
  InitSessionRoom(g, reinterpret_cast<SessionRoomScreen*>(&block->session_room));  // Type12Screen7::InitStates
  InitType12Dialog10(g, &block->dialog10);
  Type12DialogInitStates(g, reinterpret_cast<Type12Dialog*>(&block->dialog11));
  SessionListInitStates(g, &block->session_list);      // Type12Screen8::InitStates
  OnlineResultsInitStates(g, &block->online_results);  // Type12Screen9::InitStates
  InitType12Dialog12(g, &block->dialog12);
  InitType12Dialog13(g, &block->dialog13);
  game::SpecSheet12InitStates(g, &block->power_graph);     // PowerGraph::InitStates (type 12's)

  FrontEndScreen* const screens[] = {
      &block->mode_select,  &block->car_pick,      &block->screen3,        &block->ranking,
      &block->time_attack,  &block->online_menu,  &block->session_room,   &block->dialog10.base,
      &block->dialog11,     &block->session_list, &block->online_results, &block->dialog12.base,
      &block->dialog13.base, &block->power_graph};
  for (FrontEndScreen* screen : screens) {
    AddMessageHandler(mode->mode.dispatcher(), &screen->machine);
  }
  const int32_t first = FirstScreen();
  block->first_shown = first;
  block->shown = first;
  for (FrontEndScreen* screen : screens) {
    screen->open_at_start = 1;
    screen->deletes_movie = 0;
  }
  game::LoadingScreenShow(g, 1u, 0u, -1);  // LoadingScreen::Show
  ScreenFadesFadeIn(int32_t(*At<i32_be>(kFadeInPasses)), 0, 0, 0, 0);
  SetStepOnFrame(frame, mode, ModeSlotThunks::kSlot8, 112);
  block->quitting = 0;
}

// ModeType12::Interrupt (+32 slot 0): with the movies in, a running rankings'
// screen cancels (43); the dialogs are asked (37) whether they can be left,
// dialog 10 never. Allowed (1): the session left from the room or the
// results, and the shown screen told to leave, for the title on reasons 0, 1
// and 4. Refused: the shown screen holds its input.
uint32_t Interrupt(Guest& g, Mode852* mode, uint32_t reason) {
  ModeType12Block* block = Block(mode);
  uint32_t allowed = 0;
  if (AllLoaded(g, block) != 0) {
    FindShown(g, block);
    online_mode::Object<ModeSelectState>(ModeSelectWords::kState)->go_on_after_sign_in = 0;
    if (block->ranking.machine.state == Type12State::kRunning &&
        online_mode::Object<RankingState>(RankingWords::kState)->closing == 0) {
      Queue(mode, Type12Message::kRankingCancel);
      return 0;
    }
    if (block->dialog10.base.machine.state == Type12State::kRunning) {
      allowed = 0;
    } else if (block->dialog13.base.machine.state == Type12State::kRunning) {
      Queue(mode, Type12Message::kDialogCancel);
      allowed = Type12Dialog13Interruptible(g, &block->dialog13) ? 1 : 0;
    } else if (block->dialog11.machine.state == Type12State::kRunning) {
      Queue(mode, Type12Message::kDialogCancel);
      allowed = Type12DialogClosed(
          g, reinterpret_cast<Type12Dialog*>(&block->dialog11));  // Type12Dialog11::Interruptible
    } else if (block->dialog12.base.machine.state != Type12State::kDormant) {
      Queue(mode, Type12Message::kDialogCancel);
      allowed = Type12Dialog12Interruptible(g, &block->dialog12) ? 1 : 0;
    } else {
      allowed = 1;
    }
  }
  if (allowed != 1) {
    Shown(g, block)->unknown_9636 = 1;
    return allowed;
  }
  if (block->shown == 7 || block->shown == 9) {
    LeaveSession(g);
  }
  if (reason == 0 || reason == 1 || reason == 4) {
    Shown(g, block)->unknown_9624 = 1;
    block->quitting = 1;
  } else {
    Shown(g, block)->unknown_9632 = 1;
  }
  Shown(g, block)->unknown_9636 = 0;
  return allowed;
}

// ModeType12::ForceExit (+32 slot 1): the menu cues and (on the results) the
// music stopped and its bank let go, the session freed, and the shown screen
// told (20 + its index) and put in the leave-all state.
void ForceExit(Guest& g, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 240);
  ModeType12Block* block = Block(mode);
  const int32_t shown = block->shown;
  if (!BankLoading(g, frame, 80, kMenuBank)) {
    StopIfPlaying(g, frame, 84, kMenuBank, 0);
    StopIfPlaying(g, frame, 100, kMenuBank, 1);
    StopIfPlaying(g, frame, 116, kMenuBank, 2);
    StopIfPlaying(g, frame, 132, kMenuBank, 3);
  }
  if (block->online_results.machine.state == Type12State::kRunning) {
    if (!BankLoading(g, frame, 148, kMusicBank)) {
      StopIfPlaying(g, frame, 152, kMusicBank, 0);
    }
    *Word(frame, 168) = kMusicBank;
    AudioCall(g, AudioManagerSlots::kReleaseBank, frame.Local(168));
  }
  FreeSession(g);
  block->power_graph.machine.state = Type12State::kDormant;
  Queue(mode, Type12Message::kForceExit + uint32_t(shown));
  MachineOf(g, block, shown)->machine.state = Type12State::kLeaveAll;
}

// ModeType12::Resume (+32 slot 2): the shown screen's leave request dropped
// and message 44.
void Resume(Guest& g, Mode852* mode) {
  ModeType12Block* block = Block(mode);
  Shown(g, block)->unknown_9632 = 0;
  Queue(mode, Type12Message::kResume);
}

// ModeType12::WaitForLoads (slot 8): the loading screen until the movies are
// in and the menu sounds' bank is loaded; then the first screen opened with
// its sound, the fade out and NextMode.
void WaitForLoads(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 176);
  ClearAnswer(answer);
  LoadingScreenRun(g, -1);
  ModeType12Block* block = Block(mode);
  if (AllLoaded(g, block) == 1 && !BankLoading(g, frame, 80, kMenuBank)) {
    LoadingScreenFinish(g, -1);
    switch (block->shown) {
      case 0:
        Queue(mode, Type12Message::kOpenModeSelect);
        PlayCue(g, frame, 112, 108, kMenuBank, 1);
        break;
      case 3:
        Queue(mode, Type12Message::kOpenScreen3);
        PlayCue(g, frame, 104, 100, kMenuBank, 1);
        Global(kOnlineReturnFlag) = 0;
        break;
      case 4:
        Queue(mode, Type12Message::kOpenTimeAttack);
        PlayCue(g, frame, 96, 92, kMenuBank, 1);
        Global(kOnlineReturnFlag) = 0;
        break;
      case 7:
        Queue(mode, Type12Message::kOpenRoom);
        PlayCue(g, frame, 88, 84, kMenuBank, 3);
        Global(kOnlineReturnFlag) = 0;
        break;
      case 9:
        Queue(mode, Type12Message::kOpenResults);
        Global(kOnlineReturnFlag) = 0;
        break;
    }
    ScreenFadesFadeOut(1, 0, 0, 0, 0);
    SetStepOnFrame(frame, mode, ModeSlotThunks::kNextMode, 112);
  }
  Queue(mode, Type12Message::kDraw);
  DispatchMode(g, &mode->mode);
}

// ModeType12::WaitForShown (slot 9): until the shown screen's movie is in.
void WaitForShown(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 112);
  ClearAnswer(answer);
  ModeType12Block* block = Block(mode);
  FindShown(g, block);
  if (Shown(g, block)->movie_loaded == 1) {
    SetStepOnFrame(frame, mode, ModeSlotThunks::kNextMode);
  }
  Queue(mode, Type12Message::kDraw);
  DispatchMode(g, &mode->mode);
}

// ModeType12::LeaveScreen (slot 10): the shown screen's leave, then
// WaitForShown.
void LeaveScreen(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 128);
  ClearAnswer(answer);
  FindShown(g, Block(mode));
  Queue(mode, Type12Message::kCloseShown);
  DispatchMode(g, &mode->mode);
  SetStepOnFrame(frame, mode, ModeSlotThunks::kSlot10);
}

// The time attack's race set up from the course select's picks: the online
// race kind, the course's route, the player's car and its one stage.
void SetUpTimeAttackRace(Guest& g, guest::StackFrame& frame) {
  constexpr uint32_t kPlayOnline = 6;
  constexpr uint32_t kRaceModeTimeAttack = 7;
  constexpr uint32_t kRouteByCourse = 48;
  constexpr uint32_t kCarBytes = 1880;
  constexpr uint32_t kStartSpeed = 0x82000A24;  // Read-only float.
  game::race_setup::ResetRaceData(g);  // RaceData::ResetGlobal
  RaceData* race = At<RaceData>(Global(kRaceDataPointer));
  race->play_mode = kPlayOnline;
  race->race_mode = kRaceModeTimeAttack;
  const uint32_t course = Global(OnlineModeWords::kTimeAttackCourse);
  game::race_setup::RaceSetRoute(g, course, kRouteByCourse);  // Race::SetRoute
  race = At<RaceData>(Global(kRaceDataPointer));
  game::race_setup::StagesSetRoute(g, &race->stages, Global(OnlineModeWords::kTimeAttackCourse), kRouteByCourse,
         -1);  // Stages::SetRoute
  // With the toggle set, the setting (0 to 2) picks the race's word (3, 2, 1).
  if (Global(OnlineModeWords::kTimeAttackVariant) != 0) {
    const uint32_t setting = Global(OnlineModeWords::kTimeAttackSetting);
    const uint32_t word = setting == 1 ? 2 : setting == 2 ? 1 : 3;
    game::RaceDataSetWord59618(word);  // RaceData::SetWord59618
  }
  Car* car = At<Car>(frame.Local(96));
  race_setup::InitCar(g, car);
  renderer::Memcpy(g, guest::AddressOf(car), OnlineModeWords::kTimeAttackCar, kCarBytes);  // memcpy
  car->unknown_3892 = uint32_t(Global(OnlineModeWords::kTimeAttackAnswer));
  RefreshCar(g, *car);
  game::race_setup::RaceAddRacer(g, car, 0u, float(*At<guest::f32_be>(kStartSpeed)), 0u);  // Race::AddRacer
  race = At<RaceData>(Global(kRaceDataPointer));
  race_setup::StagesAddRacer(&race->stages, 0, 2, -1);
  game::race_setup::AddStage(1u);                                           // Race::AddStage
  game::RaceDataSetCourseVariant(int32_t(Global(OnlineModeWords::kTimeAttackSetting)));  // RaceData::SetWord32
  game::race_setup::PlaceRacers(g);                                               // Race::PlaceRacers
}

// ModeType12::NextMode (slot 6): each tick the screens drawn and updated; the
// shown screen's 8 its leave, 10 every screen's; then the answer the mode
// leaves with: the race (the room's, the rankings' or the time attack's 11,
// the time attack's after its race is set up), the garage (13), the title
// (14 or 6, 14 freeing the session) or mode 12 again (15).
void NextModeTick(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 4112);
  ClearAnswer(answer);
  ModeType12Block* block = Block(mode);
  FindShown(g, block);
  if (Shown(g, block)->machine.state == Type12State::kLeaveAsked) {
    SetStepOnFrame(frame, mode, ModeSlotThunks::kSlot11);
  }
  if (Shown(g, block)->machine.state == Type12State::kLeaveAll) {
    Queue(mode, Type12Message::kLeaveAll);
  }
  Queue(mode, Type12Message::kDraw);
  Queue(mode, Type12Message::kTick);
  DispatchMode(g, &mode->mode);

  block = Block(mode);
  auto leave_for = [&](uint32_t next) {
    block->next_mode = BuildAnswer(frame, next);
    SetStepOnFrame(frame, mode, ModeSlotThunks::kSlot12);
  };
  if (block->session_room.machine.state == Type12State::kToRace ||
      block->ranking.machine.state == Type12State::kToRace) {
    leave_for(ModeTypes::kRace);
  } else if (block->time_attack.machine.state == Type12State::kToRace) {
    SetUpTimeAttackRace(g, frame);
    const NextMode next = BuildAnswer(frame, ModeTypes::kRace);
    Match()->unknown_236 = 0;
    Match()->car_id = uint32_t(At<Car>(OnlineModeWords::kTimeAttackCar)->car_id);
    block->next_mode = next;
    SetStepOnFrame(frame, mode, ModeSlotThunks::kSlot12);
  } else if (Shown(g, block)->machine.state == Type12State::kToGarage) {
    leave_for(ModeTypes::kGarage);
  } else if (Shown(g, block)->machine.state == Type12State::kToTitle) {
    block->next_mode = BuildAnswer(frame, ModeTypes::kTitle);
    *At<u32_be>(frame.Local(80)) = ModeSlotThunks::kSlot12;
    Global(kTitleOpened) = block->quitting != 0 ? 1 : 0;
    SetModeStep(&mode->mode, ModeSlotThunks::kSlot12);
    FreeSession(g);
  }
  if (Shown(g, block)->machine.state == Type12State::kToMode12) {
    leave_for(ModeTypes::kType12);
  } else if (Shown(g, block)->machine.state == Type12State::kToTitleAgain) {
    leave_for(ModeTypes::kTitle);
  }
}

// ModeType12::TearDown (slot 12): the menu's cue stopped (the room's 3, else
// 1), a last tick and draw; once the stand's scene is torn down, the answer
// the mode picked, freeing a quit's session.
void TearDown(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 144);
  ClearAnswer(answer);
  ModeType12Block* block = Block(mode);
  if (block->shown == 7) {
    *Word(frame, 84) = kMenuBank;
    *Word(frame, 80) = 3;
    AudioCall(g, AudioManagerSlots::kStopCue, frame.Local(84), frame.Local(80));
  } else {
    *Word(frame, 88) = 1;
    *Word(frame, 92) = kMenuBank;
    AudioCall(g, AudioManagerSlots::kStopCue, frame.Local(92), frame.Local(88));
  }
  Queue(mode, Type12Message::kDraw);
  Queue(mode, Type12Message::kTick);
  DispatchMode(g, &mode->mode);
  if (StandScenePollTeardown(g) == 0) {  // StandScene::PollTeardown
    return;
  }
  block = Block(mode);
  *answer = block->next_mode;
  if (Global(OnlineModeWords::kMatch) != 0 && block->quitting != 0) {
    FreeSession(g);
  }
}

}  // namespace

}  // namespace game

using game::Mode852;
using game::ModeType12Block;
using game::NextMode;
using game::StateTable;
using guest::At;

// ModeType12::Init: r3 the mode.
extern "C" GUEST_FUNC(sub_82275548) {
  SBX_ONLINE_MODE_FALLBACK(sub_82275548)
  game::Init(g, At<Mode852>(ctx.r3.u32));
}

// ModeType12::Interrupt: r3 the mode's +32 member, r4 the reason.
extern "C" GUEST_FUNC(sub_82275AD0) {
  SBX_ONLINE_MODE_FALLBACK(sub_82275AD0)
  ctx.r3.u64 = game::Interrupt(g, game::Mode852OfMember(ctx.r3.u32), ctx.r4.u32);
}

// ModeType12::ForceExit: r3 the mode's +32 member.
extern "C" GUEST_FUNC(sub_82275DC8) {
  SBX_ONLINE_MODE_FALLBACK(sub_82275DC8)
  game::ForceExit(g, game::Mode852OfMember(ctx.r3.u32));
}

// ModeType12::Resume: r3 the mode's +32 member.
extern "C" GUEST_FUNC(sub_82276088) {
  SBX_ONLINE_MODE_FALLBACK(sub_82276088)
  game::Resume(g, game::Mode852OfMember(ctx.r3.u32));
}

// The InitBases: r3 the machine, r4 the handlers' owner.
#define SBX_TYPE12_COMMON(name, id)                                                  \
  extern "C" GUEST_FUNC(name) {                                                      \
    SBX_ONLINE_MODE_FALLBACK(name)                                                   \
    game::AddType12CommonTransitions(g, At<StateTable>(ctx.r3.u32), id, ctx.r4.u32); \
  }

SBX_TYPE12_COMMON(sub_82276110, 6)   // Type12Screen6::InitBase
SBX_TYPE12_COMMON(sub_8227890C, 6)   // (its jump table's split-off entry)
SBX_TYPE12_COMMON(sub_82276608, 7)   // Type12Screen7::InitBase
SBX_TYPE12_COMMON(sub_822774F0, 8)   // Type12Screen8::InitBase
SBX_TYPE12_COMMON(sub_822779E8, 9)   // Type12Screen9::InitBase
SBX_TYPE12_COMMON(sub_82276B00, 10)  // Type12Dialog10::InitBase
SBX_TYPE12_COMMON(sub_82276FF8, 11)  // Type12Dialog11::InitBase
SBX_TYPE12_COMMON(sub_82277EE0, 12)  // Type12Dialog12::InitBase
SBX_TYPE12_COMMON(sub_822783D8, 13)  // Type12Dialog13::InitBase

// OnlineScreens::AddCommonTransitions: r3 the machine, r4 the screen id, r5
// the owner.
extern "C" GUEST_FUNC(sub_822788D0) {
  SBX_ONLINE_MODE_FALLBACK(sub_822788D0)
  game::AddType12CommonTransitions(g, At<StateTable>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// The mode's steps: r3 the answer, r4 the mode; r3 returned.
#define SBX_TYPE12_STEP(name, step)                               \
  extern "C" GUEST_FUNC(name) {                                   \
    SBX_ONLINE_MODE_FALLBACK(name)                                \
    const uint32_t answer = ctx.r3.u32;                           \
    game::step(g, At<NextMode>(answer), At<Mode852>(ctx.r4.u32)); \
    ctx.r3.u64 = answer;                                          \
  }

SBX_TYPE12_STEP(sub_82278930, WaitForLoads)
SBX_TYPE12_STEP(sub_82278C60, WaitForShown)
SBX_TYPE12_STEP(sub_82278D58, LeaveScreen)
SBX_TYPE12_STEP(sub_82278E20, NextModeTick)
SBX_TYPE12_STEP(sub_82279300, TearDown)
