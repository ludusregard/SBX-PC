// The type 12 front-end mode: the mode's screen
// lookups and its notice dialog (screen 11, UI movie 41: a session's card
// with yes and no). The car pick is in type12_car_pick.cpp, the session
// room's helpers in online_room.cpp.

#include "game/type12_mode.h"

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/menu.h"
#include "game/system_library.h"
#include "game/type12_screens.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/online_mode.h"
#include "renderer/buffers.h"

#include <iterator>


namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;



// ---- The dialog

constexpr uint32_t kDialogMovie = 41;
constexpr uint32_t kDialogAsset = 22596;
// The session the card shows ([it]: an index into the session table).
constexpr uint32_t kShownSession = 0x8280F148;
// The profile card's first argument ([it]).
constexpr uint32_t kProfileCardPlayer = 0x82608AE4;

struct DialogState {
  static constexpr uint32_t kOpenMovie = 1;
  static constexpr uint32_t kShow = 4;
  static constexpr uint32_t kLeaving = 7;
  static constexpr uint32_t kWaiting = 9;
  static constexpr uint32_t kLeaveMode = 14;
};

// The card's button that opens the session owner's profile card.
constexpr uint32_t kProfileButton = 160;

ScreenPages* DialogPages() { return At<ScreenPages>(*At<u32_be>(kType12DialogPages)); }
MenuCursor* DialogCursor() { return At<MenuCursor>(*At<u32_be>(kType12DialogCursor)); }
UiMovie* DialogMovie() { return FindMovie(kDialogMovie); }

uint32_t Run(Guest& g, UiMovie* movie) {
  return UiMovieRun(g, movie, 0u);
}

void SetText(Guest& g, UiMovie* movie, int32_t scene, int32_t child, uint32_t string,
             uint64_t a = 0, uint64_t b = 0) {
  UiMovieSetText(g, movie, scene, child, string, a, b, 0u, 0u);
}

// Type12Dialog::Create (sub_82274428)
void CreateDialog(Guest& g, Type12Dialog* dialog) {
  dialog->screen.movie_loaded = 0;
  const uint32_t pages_address = AllocPages(g, sizeof(ScreenPages));
  *At<u32_be>(kType12DialogPages) = pages_address;
  const uint32_t cursor_address = AllocPages(g, sizeof(MenuCursor));
  *At<u32_be>(kType12DialogCursor) = cursor_address;
  ScreenPages* pages = At<ScreenPages>(pages_address);
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = -1;
  pages->pending = kNoPage;
  pages->unknown_24 = 0;
  ResetCursor(At<MenuCursor>(cursor_address), 1);
  dialog->screen.unknown_9624 = 0;
  dialog->screen.unknown_9628 = 0;
  dialog->closed = 0;
  dialog->screen.machine.state =
      dialog->screen.open_at_start != 0 ? DialogState::kOpenMovie : DialogState::kWaiting;
}

// Type12Dialog::Destroy (sub_82274508)
void DestroyDialog(Guest& g, Type12Dialog* dialog) {
  if (dialog->screen.unknown_9624 == 1) {
    dialog->screen.machine.state = DialogState::kLeaveMode;
  }
  FreePages(g, *At<u32_be>(kType12DialogPages));
  FreePages(g, *At<u32_be>(kType12DialogCursor));
  *At<u32_be>(kType12DialogPages) = 0;
  *At<u32_be>(kType12DialogCursor) = 0;
}

// Type12Dialog::WaitForMovie (sub_82274588)
void WaitForDialogMovie(Type12Dialog* dialog) {
  const bool loaded = MovieLoaded(kDialogMovie);
  dialog->screen.movie_loaded = loaded ? 1 : 0;
  if (loaded) {
    dialog->screen.machine.state =
        dialog->screen.open_at_start != 0 ? DialogState::kWaiting : DialogState::kShow;
  }
}

// Type12Dialog::Leave (sub_82274680): the movie finished and deleted.
void LeaveDialog(Guest& g, Type12Dialog* dialog, MessageDispatcher* dispatcher) {
  if (UiMovie* movie = DialogMovie()) {
    FinishMovie(g, movie);
  }
  DeleteMovie(g, kDialogMovie);
  dialog->screen.movie_loaded = 0;
  dialog->screen.machine.state = DialogState::kLeaving;
  QueueMessage(dispatcher, Type12DialogMessage::kLeave);
}

// Type12Dialog::Enter (sub_82274F50): the card opens with the cursor on yes.
void EnterDialog(Guest& g, Type12Dialog* dialog) {
  dialog->screen.unknown_9624 = 0;
  dialog->screen.unknown_9628 = 0;
  dialog->closed = 0;
  PlayMenuSound(g, 5);
  StartTransition(DialogPages(), 0, 1, 0);
  MenuCursor* cursor = DialogCursor();
  ResetCursor(cursor, 1);
  const int32_t row = cursor->row;
  cursor->row = 0;
  cursor->previous_row = row;
}

// Page 0 (sub_82274740): yes (39) or no (40); the profile button opens the
// session owner's profile card. A pick closes the card.
void CardPage(Guest& g, Type12Dialog* dialog, MessageDispatcher* dispatcher) {
  MenuCursor* cursor = DialogCursor();
  MenuCursorUpdate(g, cursor);
  if (MenuCursorPressed(g, DialogCursor(), kMenuAccept)) {
    PlayMenuSound(g, 0);
    QueueMessage(dispatcher, DialogCursor()->row == 0 ? Type12DialogMessage::kYes : Type12DialogMessage::kNo);
    dialog->closed = 1;
  } else if (MenuCursorPressed(g, DialogCursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    QueueMessage(dispatcher, Type12DialogMessage::kNo);
    dialog->closed = 1;
  } else if (MenuCursorPressed(g, DialogCursor(), kProfileButton)) {
    const uint64_t owner = LeaderboardRowValue64(*At<u32_be>(kShownSession));  // The session owner's id.
    // Xbox Live: XShowGamerCardUI
    system_library::ShowProfileCard(*At<u32_be>(kProfileCardPlayer), owner);
  }
  if (dialog->closed == 1) {
    PlayMenuSound(g, 5);
    StartTransition(DialogPages(), 2, kNoPage, 1);
  }
  if (DialogCursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(DialogPages(), 1, kNoPage, 0);
  }
}

// Page 1 (sub_82274908): closed.
void ClosedPage(MessageDispatcher* dispatcher) {
  QueueMessage(dispatcher, Type12DialogMessage::kClose11);
  QueueMessage(dispatcher, Type12DialogMessage::kClosed);
}

// Type12Dialog::Draw (sub_82274E20)
void DrawDialog(Guest& g, Type12Dialog* dialog, MessageDispatcher* dispatcher) {
  const int32_t page = DialogPages()->page;
  if (page == 0) {
    CardPage(g, dialog, dispatcher);
  } else if (page == 1) {
    ClosedPage(dispatcher);
  }
}

// Step 0 (sub_822749B0): the card filled from the session (its owner's
// name, picture, figures and kind), on the original's 224-byte frame: the
// name's record at +112 copied to +96 for SetCharText, the kinds' strings at
// +112 after.
bool OpenCardStep(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 224);
  UiMovie* movie = DialogMovie();
  if (*started == 0) {
    const uint32_t session = *At<u32_be>(kShownSession);
    SetText(g, movie, -1, 2, 36);
    SetText(g, movie, -1, 23, 2);
    SetText(g, movie, -1, 26, 3);
    SetText(g, movie, 8, 10, 317);
    SetText(g, movie, 8, 11, 318);
    SetText(g, movie, 8, 12, 319);
    LeaderboardRowIds(At<uint8_t>(frame.Local(112)), session);  // Leaderboard::RowIds
    const uint32_t name = frame.Local(112);
    renderer::Memcpy(g, frame.Local(96), name, 16u);              // memcpy
    UiMovieSetCharText(g, movie, 8, 3, frame.Local(96));
    const uint32_t picture = LeaderboardCarLogo(LeaderboardRowWord(session, 0x10000002u));
    UiMovieSetNodeTexture(movie, 7, 0, picture);  // UiMovie::SetNodeTexture
    const uint32_t total = LeaderboardRowLow(session, 0x20000008u);
    const uint32_t count = LeaderboardRowLow(session, 0x20000005u);
    constexpr uint32_t kMostShown = 9999999;
    const uint32_t shown_total = total > kMostShown ? kMostShown : total;
    const uint32_t average = count != 0 ? total / count : 0;
    const int32_t rank = int32_t(LeaderboardRowLow(session, 0x20000004u)) > 9999
                             ? 9999
                             : int32_t(LeaderboardRowLow(session, 0x20000004u));
    const uint32_t shown_count = count > 9999 ? 9999 : count;
    constexpr uint32_t kNumber = 8;
    SetText(g, movie, 8, 7, kNumber, shown_total);
    SetText(g, movie, 8, 8, kNumber, average);
    SetText(g, movie, 8, 9, 325, uint32_t(rank), shown_count);
    constexpr uint32_t kKindStrings[] = {396, 397, 398, 399, 402, 403, 421};
    u32_be* kinds = At<u32_be>(frame.Local(112));
    for (size_t i = 0; i < std::size(kKindStrings); i++) {
      kinds[i] = kKindStrings[i];
    }
    const uint32_t kind = LeaderboardRowColumn2(session);
    SetText(g, movie, -1, 30, *At<u32_be>(frame.Local(112) + kind * 4));
    const uint32_t level = LeaderboardKindOf(LeaderboardRowWord(session, 0x1000000Au));
    SetText(g, movie, -1, 31, kNumber, level + 1);
    const uint32_t flag = LeaderboardRowWord(session, 0x10000007u);
    SetText(g, movie, -1, 32, flag != 0 ? 1 : 0);
    PlayNamed(g, movie, 0);
    *started = 1;
  }
  return Run(g, movie) == 0;
}

// Step 1 (sub_82274C78): the cursor moved.
bool CursorStep(Guest& g, u32_be* started) {
  UiMovie* movie = DialogMovie();
  if (*started == 0) {
    FinishNamed(g, movie, 2);
    FinishNamed(g, movie, 3);
    PlayNamed(g, movie, DialogCursor()->row + 2);
    LoopNamed(movie, DialogCursor()->row + 2);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 2 (sub_82274D28): the card closes.
bool CloseCardStep(Guest& g, u32_be* started) {
  UiMovie* movie = DialogMovie();
  if (*started == 0) {
    PlayNamed(g, movie, 1);
    *started = 1;
  }
  return Run(g, movie) == 0;
}

// Type12Dialog::Update (sub_82274E48)
void UpdateDialog(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, for its callees' frames.
  UiMovie* movie = DialogMovie();
  ScreenPages* pages = DialogPages();
  const int32_t step = pages->pending;
  if (step == kNoPage) {
    Run(g, movie);
    return;
  }
  bool done = true;  // Others end at once.
  switch (uint32_t(step)) {
    case 0:
      done = OpenCardStep(g, &pages->unknown_24);
      break;
    case 1:
      done = CursorStep(g, &pages->unknown_24);
      break;
    case 2:
      done = CloseCardStep(g, &pages->unknown_24);
      break;
    default:
      break;
  }
  if (done) {
    FinishTransition(DialogPages());
  }
}

// sub_82274DB8: the card closed and its closing animation (named 1) over.
bool DialogClosed(Type12Dialog* dialog, Guest& g) {
  UiMovie* movie = DialogMovie();
  if (dialog->closed == 0) {
    return false;
  }
  return UiMovieIsNamedActive(movie, 1) == 0;  // UiMovie::IsNamedActive
}

}  // namespace

// ---- The mode

FrontEndScreen* Type12MachineOf(ModeType12Block* block, uint32_t index) {
  switch (index) {
    case 0:
      return &block->mode_select;
    case 1:
      return &block->car_pick;
    case 3:
      return &block->screen3;
    case 4:
      return &block->ranking;
    case 5:
      return &block->time_attack;
    case 6:
      return &block->online_menu;
    case 7:
      return &block->session_room;
    case 8:
      return &block->session_list;
    case 9:
      return &block->online_results;
    case 10:
      return &block->dialog10.base;
    case 11:
      return &block->dialog11;
    case 12:
      return &block->dialog12.base;
    case 13:
      return &block->dialog13.base;
    case 14:
      return &block->power_graph;
    default:  // 2 and past the end.
      return nullptr;
  }
}

namespace {

// ModeType12::AllLoaded (sub_822753D8): every screen's movie loaded.
bool AllLoaded(ModeType12Block* block) {
  for (uint32_t i = 0; i < ModeType12Block::kScreens; i++) {
    const FrontEndScreen* screen = Type12MachineOf(block, i);
    if (screen != nullptr && screen->movie_loaded == 0) {
      return false;
    }
  }
  return true;
}

// ModeType12::FindShown (sub_822754E0): the last screen starting or running
// (states 4 and 5).
void FindShown(ModeType12Block* block) {
  for (uint32_t i = 0; i < ModeType12Block::kScreens; i++) {
    const FrontEndScreen* screen = Type12MachineOf(block, i);
    if (screen == nullptr) {
      continue;
    }
    const uint32_t state = screen->machine.state;
    if (state == 5 || state == 4) {
      block->shown = i;
    }
  }
}

void InitDialog(Guest& g, Type12Dialog* dialog) {
  // The original's frame: the base set-up (sub_822788D0, the screens'
  // shared transitions for screen 11) runs below it, then the dialog's own.
  guest::StackFrame frame(g.ctx, 464);
  AddType12CommonTransitions(g, &dialog->screen.machine, 11u, AddressOf(dialog));
  constexpr Transition kTransitions[] = {
      {5, 31, 0x82274640, 8},  // Movie 41's finish
      {8, 3, 0x82274630, 0},   // ScreenMachine::Wait
      {8, 17, 0x822745E0, 0},  // Reopen
      {9, 17, 0x822745E0, 0},
      {5, 37, 0x82274418, 0},  // Close
  };
  constexpr FunctorSlots kSlots[] = {{228, 260}, {196, 356}, {132, 292}, {164, 324}, {100, 388}};
  AddTransitionsOnFrame(g, &dialog->screen.machine, AddressOf(dialog), kTransitions, kSlots,
                        kCallerFrame);
}

}  // namespace
}  // namespace game

using namespace game;

#define SBX_TYPE12_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();          \
  Guest g(ctx, base);             \
  (void)g;

namespace {
Type12Dialog* DialogAt(uint32_t address) { return At<Type12Dialog>(address); }
MessageDispatcher* DispatcherAt(uint32_t address) { return At<MessageDispatcher>(address); }
}  // namespace

// ---- ModeType12: r3 the block.

extern "C" GUEST_FUNC(sub_82275308) {  // MachineOf: r4 the index.
  SBX_TYPE12_FALLBACK(sub_82275308)
  ctx.r3.u64 = AddressOf(Type12MachineOf(At<ModeType12Block>(ctx.r3.u32), ctx.r4.u32));
}

bool game::Type12AllLoaded(ModeType12Block* block) { return AllLoaded(block); }

extern "C" GUEST_FUNC(sub_822753D8) {  // AllLoaded
  SBX_TYPE12_FALLBACK(sub_822753D8)
  ctx.r3.u64 = Type12AllLoaded(At<ModeType12Block>(ctx.r3.u32)) ? 1 : 0;
}

void game::Type12FindShown(ModeType12Block* block) { FindShown(block); }

extern "C" GUEST_FUNC(sub_822754E0) {  // FindShown
  SBX_TYPE12_FALLBACK(sub_822754E0)
  Type12FindShown(At<ModeType12Block>(ctx.r3.u32));
}

// ---- The dialog: r3 the dialog, r4 the dispatcher.

extern "C" GUEST_FUNC(sub_82274408) {  // OpenMovie
  SBX_TYPE12_FALLBACK(sub_82274408)
  UiMovieLoad(g, kDialogMovie, kDialogAsset);
}

extern "C" GUEST_FUNC(sub_82274418) {  // Close (message 37)
  SBX_TYPE12_FALLBACK(sub_82274418)
  DialogAt(ctx.r3.u32)->closed = 1;
}

extern "C" GUEST_FUNC(sub_82274428) {
  SBX_TYPE12_FALLBACK(sub_82274428)
  CreateDialog(g, DialogAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82274508) {
  SBX_TYPE12_FALLBACK(sub_82274508)
  DestroyDialog(g, DialogAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82274588) {
  SBX_TYPE12_FALLBACK(sub_82274588)
  WaitForDialogMovie(DialogAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82274680) {
  SBX_TYPE12_FALLBACK(sub_82274680)
  LeaveDialog(g, DialogAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82274F50) {
  SBX_TYPE12_FALLBACK(sub_82274F50)
  EnterDialog(g, DialogAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82274E20) {  // Draw
  SBX_TYPE12_FALLBACK(sub_82274E20)
  DrawDialog(g, DialogAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82274740) {
  SBX_TYPE12_FALLBACK(sub_82274740)
  CardPage(g, DialogAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82274908) {
  SBX_TYPE12_FALLBACK(sub_82274908)
  ClosedPage(DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82274E48) {  // Update
  SBX_TYPE12_FALLBACK(sub_82274E48)
  UpdateDialog(g);
}

// The steps: r3 the dialog, r4 the started word.
extern "C" GUEST_FUNC(sub_822749B0) {
  SBX_TYPE12_FALLBACK(sub_822749B0)
  ctx.r3.u64 = OpenCardStep(g, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82274C78) {
  SBX_TYPE12_FALLBACK(sub_82274C78)
  ctx.r3.u64 = CursorStep(g, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82274D28) {
  SBX_TYPE12_FALLBACK(sub_82274D28)
  ctx.r3.u64 = CloseCardStep(g, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

bool game::Type12DialogClosed(Guest& g, Type12Dialog* dialog) { return DialogClosed(dialog, g); }

extern "C" GUEST_FUNC(sub_82274DB8) {  // r3 the dialog.
  SBX_TYPE12_FALLBACK(sub_82274DB8)
  ctx.r3.u64 = Type12DialogClosed(g, DialogAt(ctx.r3.u32)) ? 1 : 0;
}

void game::Type12DialogInitStates(Guest& g, Type12Dialog* dialog) { InitDialog(g, dialog); }

extern "C" GUEST_FUNC(sub_82275010) {  // InitStates
  SBX_TYPE12_FALLBACK(sub_82275010)
  Type12DialogInitStates(g, DialogAt(ctx.r3.u32));
}
