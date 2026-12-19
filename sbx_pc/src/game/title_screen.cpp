// The title screen, its loading screen and the title mode, and the helpers
// the front end's screens share (--native_front_end).

#include "game/front_end_screens.h"

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/game_modes.h"
#include "game/input.h"
#include "game/mode_tick.h"
#include "game/options_load_save.h"
#include "game/car_spec.h"
#include "game/data_tables.h"
#include "game/race_setup.h"
#include "game/strings.h"
#include "hooks/native_calls.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>
#include <iterator>

SBX_SETTING_BOOL(native_front_end, true, "Overrides", "Menus",
                 "Front end: title, save, user info, achievements and options screens.");

namespace game {

using guest::At;
using guest::Guest;

// ---- Shared by the screens

uint64_t FloatArgument(float value) { return std::bit_cast<uint64_t>(double(value)); }

void FinishTransition(ScreenPages* pages) {
  const int32_t after = pages->pending_after;
  if (after == kNoPage) {
    pages->page = int32_t(pages->next);
    pages->pending = kNoPage;
  } else {
    pages->pending_after = kNoPage;
    pages->unknown_20 = 0;
    pages->pending = after;
  }
  pages->unknown_24 = 0;
}

void StartTransition(ScreenPages* pages, int32_t transition, int32_t after, int32_t next_page) {
  const int32_t page = pages->page;
  if (page != next_page) {
    pages->unknown_8 = page;
  }
  pages->next = next_page;
  pages->pending_after = after;
  pages->page = kNoPage;
  pages->pending = transition;
}

void ShowPage(ScreenPages* pages, int32_t page) {
  if (pages->page != page) {
    pages->unknown_8 = int32_t(pages->page);
  }
  pages->page = page;
  pages->pending = kNoPage;
  pages->pending_after = kNoPage;
}

void HidePage(ScreenPages* pages) { ShowPage(pages, kNoPage); }

void InitMenuList(Guest& g, MenuList* list, uint32_t count, uint32_t shown, uint32_t r6) {
  // Down, up, left, right, accept, cancel.
  guest::StackFrame frame(g.ctx, 96);
  *At<u32_be>(frame.Local(84)) = uint32_t(kMenuAccept);
  *At<u32_be>(frame.Local(92)) = uint32_t(kMenuCancel);
  g.Call(sub_82209868, list, count, shown, r6, uint32_t(kMenuDown), uint32_t(kMenuUp),
         uint32_t(kMenuLeft), uint32_t(kMenuRight));  // MenuList::Init
}

void PlayMenuSound(Guest& g, uint32_t sound) { g.Call(sub_82110318, sound); }

uint32_t AllocPages(Guest& g, uint32_t bytes) {
  constexpr uint32_t kMemCommit = 0x1000;
  constexpr uint32_t kPageReadWrite = 4;
  return g.Call(sub_82292DD8, 0u, bytes, kMemCommit, kPageReadWrite);  // VirtualAlloc
}

void FreePages(Guest& g, uint32_t address) {
  constexpr uint32_t kMemRelease = 0x8000;
  g.Call(sub_82292D70, address, 0u, kMemRelease);  // VirtualFree
}

}  // namespace game

namespace game {

void RunTransitions(Guest& g, ScreenPages* pages, UiMovie* movie, const TransitionStep* steps,
                    size_t count) {
  const int32_t transition = pages->pending;
  if (transition == kNoPage) {
    RunMovie(g, movie);
    return;
  }
  // The tables hold every transition a screen starts.
  if (transition < 0 ||
      (size_t(transition) < count && steps[transition](g, &pages->unknown_24))) {
    FinishTransition(pages);
  }
}

}  // namespace game

namespace {

using game::FrontEndScreen;
using game::MenuCursor;
using game::MenuList;
using game::MessageDispatcher;
using game::ScreenMessage;
using game::ScreenPages;
using game::TitleLoadData;
using game::TitleScreenData;
using game::UiMovie;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::u32_be;

bool On() { return SBX_GET(native_front_end); }

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

// Which player's pad is asked for its buttons, and that pad's ActionPressed.
bool CurrentPlayerPressed(Guest& g, uint32_t action) {
  constexpr uint32_t kActionPressedSlot = 10;
  const game::ActionMapperEntry* entry =
      Element<game::ActionMapperEntry>(game::kMapperEntries, Global(game::kPlayerEntryIndex));
  if (int32_t(entry->disabled) == 1) {
    return false;
  }
  return (g.CallVirtual(entry->mapper.get(), kActionPressedSlot, action) & 0xFF) != 0;
}

// The common states of the screens' machines.
constexpr uint32_t kStateOpenMovie = 1;
constexpr uint32_t kStateStart = 4;
constexpr uint32_t kStateClosing = 7;
constexpr uint32_t kStateHidden = 9;

// Create's and WaitForMovie's next state.
uint32_t FirstState(const FrontEndScreen* screen) {
  return screen->open_at_start != 0 ? kStateOpenMovie : kStateHidden;
}

void WaitForMovie(FrontEndScreen* screen, uint32_t movie) {
  if (screen->movie_loaded == 0 && game::MovieLoaded(movie)) {
    screen->movie_loaded = 1;
  }
  if (screen->movie_loaded != 0) {
    screen->machine.state = screen->open_at_start != 0 ? kStateHidden : kStateStart;
  }
}

// Unload (message 5 or 7): the movie finished, and deleted if the mode asked.
void UnloadMovie(Guest& g, FrontEndScreen* screen, uint32_t movie) {
  game::FinishMovie(g, game::FindMovie(movie));
  if (screen->deletes_movie != 0) {
    game::DeleteMovie(g, movie);
    screen->movie_loaded = 0;
  }
}

// Leave (message 4): the movie deleted, then Destroy.
void LeaveScreen(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher,
                 uint32_t movie_id) {
  screen->machine.state = kStateClosing;
  UiMovie* movie = game::FindMovie(movie_id);
  if (AddressOf(movie) != 0) {
    game::FinishMovie(g, movie);
    game::DeleteMovie(g, movie_id);
  }
  game::QueueMessage(dispatcher, ScreenMessage::kClose);
}

// ---- The title load (UI movie 46): the logo played while the boot data
// loads. Its transitions 0 to 11 and pages 0 to 3 are a debug sequence the
// game never starts.

constexpr uint32_t kTitleLoadAsset = 22591;
constexpr int32_t kTitleLoadLogo = 12;  // The transition Start runs.
constexpr int32_t kPageWaitArchive = 5;
constexpr int32_t kPagePostClose = 4;
constexpr uint32_t kMessageOpenTitle = 8;

TitleLoadData* LoadData() { return At<TitleLoadData>(Global(game::kTitleLoadData)); }

// A debug transition: waits `ticks`, then the page and transition after it.
struct DebugWait {
  int32_t ticks;
  int32_t page;
  int32_t transition;
};
constexpr DebugWait kDebugSteps[] = {
    {10, 0, 1},  {120, -1, 2}, {10, 1, 3},  {10, 1, 4},  {120, -1, 5},  {10, 2, 6},
    {10, 2, 7},  {180, -1, 8}, {10, 3, 9},  {10, 3, 10}, {240, -1, 11}, {10, 4, -1},
};
constexpr int32_t kLastDebugStep = 11;

// TitleLoad::DebugStep0 to 11
void DebugStep(int32_t index, u32_be* started) {
  const DebugWait& step = kDebugSteps[index];
  if (*started == 0) {
    LoadData()->ticks = 0;
    *started = 1;
  }
  LoadData()->ticks += 1;
  TitleLoadData* data = LoadData();
  if (int32_t(data->ticks) <= step.ticks) {
    return;
  }
  if (index == kLastDebugStep) {
    data->transition = step.transition;
    LoadData()->page = step.page;
    return;
  }
  data->page = step.page;
  LoadData()->transition = step.transition;
  *started = 0;
}

// TitleLoad::DebugPage0 to 3: accept starts the next debug transition.
void DebugPage(Guest& g, int32_t index) {
  static constexpr int32_t kNext[] = {2, 5, 8, 11};
  if (!CurrentPlayerPressed(g, game::kMenuAccept)) {
    return;
  }
  LoadData()->transition = kNext[index];
  LoadData()->page = game::kNoPage;
  LoadData()->started = 0;
}

// TitleLoad::WaitForArchive (page 5): once the archive's queue is empty.
void WaitForArchive(Guest& g) {
  if (g.Call(sub_8209D8D0) == 0) {  // Archive::QueueLength
    LoadData()->page = kPagePostClose;
  }
}

// TitleLoad::Create (state 0)
void CreateTitleLoad(Guest& g, FrontEndScreen* screen) {
  screen->movie_loaded = 0;
  Global(game::kTitleLoadData) = game::AllocPages(g, sizeof(TitleLoadData));
  LoadData()->unknown_0 = 0;
  screen->machine.state = FirstState(screen);
}

// TitleLoad::Start (state 4): the boot data's load, and the logo.
void StartTitleLoad(Guest& g) {
  constexpr uint32_t kBootData = 0x826B5840;
  g.Call(sub_821067A0, Global(kBootData));  // BootData::Load
  LoadData()->ticks = 0;
  LoadData()->page = game::kNoPage;
  LoadData()->transition = kTitleLoadLogo;
}

// TitleLoad::OpenTitle (state 8, message 3): opens the title screen.
void OpenTitle(FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  Global(game::kTitleOpened) = 1;
  game::QueueMessage(dispatcher, kMessageOpenTitle);
  screen->machine.state = kStateHidden;
}

// TitleLoad::Draw (state 5, every draw)
void DrawTitleLoad(Guest& g, MessageDispatcher* dispatcher) {
  const int32_t page = LoadData()->page;
  if (page == game::kNoPage) {
    return;
  }
  if (page <= 3) {
    DebugPage(g, page);
  } else if (page == kPagePostClose) {
    game::QueueMessage(dispatcher, ScreenMessage::kLeave);  // TitleLoad::PostClose
  } else if (page == kPageWaitArchive) {
    WaitForArchive(g);
  }
}

// TitleLoad::Update (state 5, every tick)
void UpdateTitleLoad(Guest& g) {
  TitleLoadData* data = LoadData();
  const int32_t transition = data->transition;
  if (transition == game::kNoPage) {
    return;
  }
  if (transition == kTitleLoadLogo) {
    g.Call(sub_8221EC18, &data->started);  // TitleLoad::PlayLogo, wrapped by intro_movie.cpp
  } else if (transition >= 0 && transition <= kLastDebugStep) {
    DebugStep(transition, &data->started);
  }
}

constexpr game::Transition kTitleLoadTransitions[] = {
    {0, ScreenMessage::kDraw, 0x8221E6F8, 0},               // Create
    {kStateOpenMovie, ScreenMessage::kDraw, 0x8221E000, 2},  // OpenMovie
    {2, ScreenMessage::kDraw, 0x8221E768, 0},               // WaitForMovie
    {kStateStart, ScreenMessage::kDraw, 0x8221E7D8, 5},      // Start
    {5, ScreenMessage::kDraw, 0x8221ECD0, 0},               // Draw
    {5, ScreenMessage::kTick, 0x8221ED60, 0},               // Update
    {5, ScreenMessage::kLeave, 0x8221EA48, 8},              // Unload
    {8, ScreenMessage::kWaitDone, 0x8221EAB0, 0},           // OpenTitle
    {kStateHidden, 6, 0x821BA140, 0},                        // ScreenMachine::Reenter
    {5, ScreenMessage::kClose, 0x8221EB18, 0},              // Leave
    {kStateHidden, ScreenMessage::kClose, 0x8221EB18, 0},
    {kStateClosing, ScreenMessage::kClose, 0x8221DFB8, 6},   // Destroy
};

}  // namespace

void game::InitTitleLoad(Guest& g, FrontEndScreen* screen) {
  // 912-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{452, 484}, {164, 548}, {420, 804}, {228, 612}, {356, 740}, {292, 676}, {132, 516}, {196, 580}, {260, 644}, {324, 708}, {388, 772}, {100, 836}};
  AddTransitionsOnFrame(g, screen, kTitleLoadTransitions, kSlots, 912);
}

#define SBX_FRONT_END_FALLBACK(name) \
  REX_FUNC_PROLOGUE();               \
  if (!On()) {                       \
    __imp__##name(ctx, base);        \
    return;                          \
  }                                  \
  Guest g(ctx, base);

// TitleLoad::Destroy
extern "C" REX_FUNC(sub_8221DFB8) {
  SBX_FRONT_END_FALLBACK(sub_8221DFB8)
  game::FreePages(g, Global(game::kTitleLoadData));
  Global(game::kTitleLoadData) = 0;
}

// TitleLoad::OpenMovie
extern "C" REX_FUNC(sub_8221E000) {
  SBX_FRONT_END_FALLBACK(sub_8221E000)
  ctx.r3.u64 = g.Call(sub_8211E9C8, game::kTitleLoadMovie, kTitleLoadAsset);  // UiMovies::Open
}

// TitleLoad::WaitForArchive
extern "C" REX_FUNC(sub_8221E010) {
  SBX_FRONT_END_FALLBACK(sub_8221E010)
  WaitForArchive(g);
}

// TitleLoad::DebugStep0 to 11
#define SBX_TITLE_DEBUG_STEP(address, index)                \
  extern "C" REX_FUNC(sub_##address) {                      \
    SBX_FRONT_END_FALLBACK(sub_##address)                   \
    DebugStep(index, At<u32_be>(ctx.r3.u32));                \
  }
SBX_TITLE_DEBUG_STEP(8221E048, 0)
SBX_TITLE_DEBUG_STEP(8221E0D0, 1)
SBX_TITLE_DEBUG_STEP(8221E160, 2)
SBX_TITLE_DEBUG_STEP(8221E1E8, 3)
SBX_TITLE_DEBUG_STEP(8221E270, 4)
SBX_TITLE_DEBUG_STEP(8221E300, 5)
SBX_TITLE_DEBUG_STEP(8221E390, 6)
SBX_TITLE_DEBUG_STEP(8221E420, 7)
SBX_TITLE_DEBUG_STEP(8221E4B0, 8)
SBX_TITLE_DEBUG_STEP(8221E540, 9)
SBX_TITLE_DEBUG_STEP(8221E5D0, 10)
SBX_TITLE_DEBUG_STEP(8221E660, 11)

// TitleLoad::Create
extern "C" REX_FUNC(sub_8221E6F8) {
  SBX_FRONT_END_FALLBACK(sub_8221E6F8)
  CreateTitleLoad(g, At<FrontEndScreen>(ctx.r3.u32));
}

// TitleLoad::WaitForMovie
extern "C" REX_FUNC(sub_8221E768) {
  SBX_FRONT_END_FALLBACK(sub_8221E768)
  WaitForMovie(At<FrontEndScreen>(ctx.r3.u32), game::kTitleLoadMovie);
}

// TitleLoad::Start
extern "C" REX_FUNC(sub_8221E7D8) {
  SBX_FRONT_END_FALLBACK(sub_8221E7D8)
  StartTitleLoad(g);
}

// TitleLoad::DebugPage0 to 3
#define SBX_TITLE_DEBUG_PAGE(address, index) \
  extern "C" REX_FUNC(sub_##address) {       \
    SBX_FRONT_END_FALLBACK(sub_##address)    \
    DebugPage(g, index);                     \
  }
SBX_TITLE_DEBUG_PAGE(8221E828, 0)
SBX_TITLE_DEBUG_PAGE(8221E8B0, 1)
SBX_TITLE_DEBUG_PAGE(8221E938, 2)
SBX_TITLE_DEBUG_PAGE(8221E9C0, 3)

// TitleLoad::Unload
extern "C" REX_FUNC(sub_8221EA48) {
  SBX_FRONT_END_FALLBACK(sub_8221EA48)
  UnloadMovie(g, At<FrontEndScreen>(ctx.r3.u32), game::kTitleLoadMovie);
}

// TitleLoad::OpenTitle
extern "C" REX_FUNC(sub_8221EAB0) {
  SBX_FRONT_END_FALLBACK(sub_8221EAB0)
  OpenTitle(At<FrontEndScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// TitleLoad::Leave
extern "C" REX_FUNC(sub_8221EB18) {
  SBX_FRONT_END_FALLBACK(sub_8221EB18)
  LeaveScreen(g, At<FrontEndScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32),
              game::kTitleLoadMovie);
}

// TitleLoad::PostClose
extern "C" REX_FUNC(sub_8221EBC8) {
  SBX_FRONT_END_FALLBACK(sub_8221EBC8)
  game::QueueMessage(At<MessageDispatcher>(ctx.r3.u32), ScreenMessage::kLeave);
}

// TitleLoad::Draw
extern "C" REX_FUNC(sub_8221ECD0) {
  SBX_FRONT_END_FALLBACK(sub_8221ECD0)
  DrawTitleLoad(g, At<MessageDispatcher>(ctx.r4.u32));
}

// TitleLoad::Update
extern "C" REX_FUNC(sub_8221ED60) {
  SBX_FRONT_END_FALLBACK(sub_8221ED60)
  UpdateTitleLoad(g);
}

// TitleLoad::Init
extern "C" REX_FUNC(sub_8221EE58) {
  SBX_FRONT_END_FALLBACK(sub_8221EE58)
  game::InitTitleLoad(g, At<FrontEndScreen>(ctx.r3.u32));
}

// ---- The title screen (UI movie 0): press start, the main menu, the career
// menu and the fourth menu (two players' pads).

namespace {

constexpr uint32_t kTitleAsset = 22557;

// Pages (Draw's).
constexpr int32_t kPagePressStart = 0;  // TitleScreen::Update, wrapped by hooks/title_screen.cpp.
constexpr int32_t kPageLoadGameData = 1;
constexpr int32_t kPageMainMenu = 2;
constexpr int32_t kPageCareerMenu = 3;
constexpr int32_t kPageMenu4 = 4;
constexpr int32_t kPageLeave = 5;

// Transitions (Update's).
enum TitleTransition : int32_t {
  kIntro = 0,
  kPressStartLoop = 1,
  kAfterPressStart = 2,
  kLeavePressStart = 3,
  kShowMainMenu = 4,
  kShowMainMenuAtOnce = 5,
  kHighlightMain = 6,
  kMoveMainCursor = 7,
  kLeaveFade = 8,  // sub_82220B28 (shared with the type 2 hub): the music faded out.
  kMoveToSaveRow = 9,
  kMoveToPadRow = 10,
  kShowCareerMenu = 11,
  kHighlightCareer = 12,
  kMoveCareerCursor = 13,
  kBackFromCareer = 14,
  kShowMenu4 = 15,
  kBackFromMenu4 = 16,
  kMoveMenu4Cursor = 17,
};

// The movie's named animations.
constexpr int32_t kAnimMainRow = 2;     // + the row: its highlight.
constexpr int32_t kAnimRow5Off = 7;     // Row 5 grayed.
constexpr int32_t kAnimRow4Off = 6;     // Row 4 grayed.
constexpr int32_t kAnimMainUp = 12;
constexpr int32_t kAnimMainDown = 13;
constexpr int32_t kAnimRefuse = 26;     // A grayed row picked: the flash.
constexpr int32_t kAnimRefuseEnd = 27;
constexpr int32_t kAnimSubRow = 40;     // + the row: the career or fourth menu's highlight.
constexpr int32_t kAnimSubUp = 50;
constexpr int32_t kAnimSubDown = 51;
constexpr int32_t kAnimCareerRefuse = 64;
constexpr int32_t kAnimCareerRefuseEnd = 65;
constexpr int32_t kAnimPressStartLoop = 79;
constexpr int32_t kAnimIntro = 80;
constexpr int32_t kAnimLeavePressStart = 81;
constexpr int32_t kAnimShowMainMenu = 82;
constexpr int32_t kAnimAfterPressStart = 83;
constexpr int32_t kAnimShowSubMenu = 84;
constexpr int32_t kAnimBackFromSubMenu = 85;

// The menus' scenes in the movie, and their cursor node (child 0).
constexpr int32_t kMainScene = 4;
constexpr int32_t kSubScene = 5;
constexpr float kRowHeight = 40.0f;  // 0x82001F88

// Main menu rows.
constexpr uint32_t kRowCareer = 0;
constexpr uint32_t kRowPad = 4;
constexpr uint32_t kRowSave = 5;
constexpr uint32_t kRowLast = 6;

// Menu sounds.
constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundBack = 2;
constexpr uint32_t kSoundRefused = 3;
constexpr uint32_t kSoundMove = 4;

// Messages the screen queues.
constexpr uint32_t kMessageLeaveTitle = 7;
constexpr uint32_t kMessageNextMode = 10;
constexpr uint32_t kMessageLoadGameData = 13;
constexpr uint32_t kMessagePickController = 15;

ScreenPages* Pages() { return At<ScreenPages>(Global(game::kTitlePages)); }
MenuList* List() { return At<MenuList>(Global(game::kTitleMenuList)); }
TitleScreenData* Data() { return At<TitleScreenData>(Global(game::kTitleData)); }
MenuCursor* Cursor() { return At<MenuCursor>(Global(game::kTitleCursor)); }
UiMovie* Movie() { return game::FindMovie(game::kTitleMovie); }

// MenuList::Selection, PreviousSelection and SetSelection.
int32_t Selection(Guest&) { return int32_t(List()->selection); }
int32_t PreviousSelection(Guest&) { return int32_t(List()->previous_selection); }
void SetSelection(MenuList* list, uint32_t row) {
  const uint32_t old = list->selection;
  list->selection = row;
  list->previous_selection = old;
}

float RowY(int32_t row) { return float(int32_t(row * 40)); }

// sub_8228CDD0: the player's storage check.
bool SaveDeviceReady(Guest& g) { return g.Call(sub_8228CDD0, 0u) != 0; }

// Pad::IsConnected (sub_8209F478) for the second player's pad.
bool SecondPadConnected(Guest& g) {
  const uint32_t entry = At<u32_be>(game::kPlayerEntryIndex)[1];
  return g.Call(sub_8209F478, Element<game::ActionMapperEntry>(game::kMapperEntries, entry)) != 0;
}

// A grayed row picked: the flash played to its end at once.
void PlayRefused(Guest& g, UiMovie* movie, int32_t grayed, int32_t flash, int32_t flash_end) {
  if (grayed >= 0) {
    game::FinishNamed(g, movie, grayed);
  }
  game::PlayNamed(g, movie, flash);
  game::FinishNamed(g, movie, flash);
  game::PlayNamed(g, movie, flash_end, 1, 1);
  game::FinishNamed(g, movie, flash_end);
}

void HighlightRow(Guest& g, UiMovie* movie, int32_t animation) {
  game::PlayNamed(g, movie, animation);
  game::LoopNamed(movie, animation);
}

// Row 5's color by the storage check; row 5 grayed is kept in the state.
void ColorSaveRow(Guest& g, UiMovie* movie, bool ready) {
  Data()->save_row_off = ready ? 0 : 1;
  game::SetNodeColor(g, movie, kMainScene, 10, ready ? 0 : 2);
}

// TitleScreen::SetUpMainMenu: the list on the row picked last, the career's
// state from player 0's save.
void SetUpMainMenu(Guest& g) {
  UiMovie* movie = Movie();
  game::InitMenuList(g, List(), 7, 7, 1);
  SetSelection(List(), Data()->choice);
  game::SetNodeY(movie, kMainScene, 0, RowY(Selection(g)));
  const game::SaveData* save = game::SaveDataOf(0);
  Data()->career_cleared = (uint32_t(save->bits_6092) >> 5) & 1;
  const int32_t day = std::min<int32_t>(save->day, 999);
  Data()->career_saved = day != 0 && uint16_t(save->garage.list.count) != 0 ? 1 : 0;
  if (Data()->interrupted == 0) {
    constexpr uint32_t kPlayerFlags = 0x826AA820;
    for (uint32_t i = 0; i < 4; i++) {
      *Element<u32_be>(kPlayerFlags, i) = 0;
    }
  }
}

// TitleScreen::SetUpCareerMenu: a third row once the career has been cleared.
void SetUpCareerMenu(Guest& g) {
  UiMovie* movie = Movie();
  const uint32_t rows = 2 + (Data()->career_cleared != 0 ? 1 : 0);
  game::InitMenuList(g, List(), rows, rows, 1);
  SetSelection(List(), Data()->career_row);
  game::SetNodeY(movie, kSubScene, 0, RowY(Selection(g)));
  for (uint32_t i = 0; i < rows; i++) {
    game::SetSceneText(g, movie, kSubScene, 5 + i, 254 + i);
  }
}

// TitleScreen::SetUpMenu4
void SetUpMenu4(Guest& g) {
  UiMovie* movie = Movie();
  MenuCursor* cursor = Cursor();
  cursor->first_row = 0;
  cursor->last_row = 1;
  cursor->wraps = 1;
  cursor->row = 0;
  cursor->previous_row = 0;
  cursor->moved = 0;
  cursor->wrapped = 0;
  cursor->unknown_48 = 0;
  cursor->unknown_52 = 0;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
  cursor->shoulders_step_rows = 0;
  game::SetNodeY(movie, kSubScene, 0, RowY(Cursor()->row));
  game::SetSceneText(g, movie, kSubScene, 5, 936);
  game::SetSceneText(g, movie, kSubScene, 6, 937);
}

// TitleScreen::SetUp (from Start): the main menu's texts, then the intro and
// press start, or the main menu at once.
void SetUp(Guest& g) {
  UiMovie* movie = Movie();
  static constexpr uint32_t kRowTexts[] = {248, 249, 250, 257, 251, 252, 253};
  game::ResetPose(g, movie);
  for (uint32_t i = 0; i < 7; i++) {
    game::SetSceneText(g, movie, kMainScene, 5 + i, kRowTexts[i]);
  }
  if (Data()->play_intro != 0) {
    game::StartTransition(Pages(), kIntro, kPressStartLoop, kPagePressStart);
  } else {
    // The intro and press start skipped to their ends, then the main menu.
    game::StartTransition(Pages(), kShowMainMenuAtOnce, kHighlightMain, kPageMainMenu);
  }
}

// ---- Transitions: each gets its started word; true once it has ended.

bool Intro(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    g.Call(sub_8221F7A8);  // TitleScreen::ResetPlayer
    game::PlayNamed(g, movie, kAnimIntro);
    *started = 1;
  }
  return game::RunMovie(g, movie) == 0;
}

bool PressStartLoop(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    HighlightRow(g, movie, kAnimPressStartLoop);
    *started = 1;
  }
  game::RunMovie(g, movie);
  return true;
}

bool AfterPressStart(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    game::FinishNamed(g, movie, Selection(g) + kAnimMainRow);
    g.Call(sub_8221F7A8);  // TitleScreen::ResetPlayer
    game::PlayNamed(g, movie, kAnimAfterPressStart);
    *started = 1;
  }
  return game::RunMovie(g, movie) == 0;
}

bool LeavePressStart(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    game::PlayNamed(g, movie, kAnimLeavePressStart);
    *started = 1;
  }
  return game::RunMovie(g, movie) == 0;
}

// The main menu shown: row 5 colored once it has.
bool MainMenuShown(Guest& g, UiMovie* movie) {
  const bool done = game::RunMovie(g, movie) == 0;
  if (done) {
    ColorSaveRow(g, movie, SaveDeviceReady(g));
  }
  return done;
}

bool ShowMainMenu(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    SetUpMainMenu(g);
    game::PlayNamed(g, movie, kAnimShowMainMenu);
    *started = 1;
  }
  return MainMenuShown(g, movie);
}

// The intro and press start skipped to their ends.
bool ShowMainMenuAtOnce(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    game::PlayNamed(g, movie, kAnimIntro);
    game::FinishNamed(g, movie, kAnimIntro);
    game::PlayNamed(g, movie, kAnimLeavePressStart);
    game::FinishNamed(g, movie, kAnimLeavePressStart);
    HighlightRow(g, movie, kAnimPressStartLoop);
    SetUpMainMenu(g);
    game::PlayNamed(g, movie, kAnimShowMainMenu);
    *started = 1;
  }
  return MainMenuShown(g, movie);
}

bool HighlightMain(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t choice = Data()->choice;
    if (choice != kRowSave || Data()->save_row_off != 0) {
      game::PlayNamed(g, movie, int32_t(choice) + kAnimMainRow);
      game::LoopLastStarted(g, movie);
    }
    *started = 1;
  }
  game::RunMovie(g, movie);
  return true;
}

// The cursor jumps between the first and last rows; elsewhere the arrow plays.
void MoveMainArrow(Guest& g, UiMovie* movie, int32_t row, int32_t previous) {
  game::FinishNamed(g, movie, kAnimMainUp);
  game::FinishNamed(g, movie, kAnimMainDown);
  if ((row == 0 && previous == int32_t(kRowLast)) || (previous == 0 && row == int32_t(kRowLast))) {
    game::SetNodeY(movie, kMainScene, 0, RowY(row));
  } else {
    game::PlayNamed(g, movie, int32_t(List()->unknown_24[0]) == -1 ? kAnimMainUp : kAnimMainDown,
                    1);
  }
}

bool MoveMainCursor(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection(g);
    const int32_t previous = PreviousSelection(g);
    game::FinishNamed(g, movie, previous + kAnimMainRow);
    if (row == int32_t(kRowSave) && Data()->save_row_off != 0) {
      PlayRefused(g, movie, kAnimRow5Off, kAnimRefuse, kAnimRefuseEnd);
    } else {
      HighlightRow(g, movie, row + kAnimMainRow);
    }
    MoveMainArrow(g, movie, row, previous);
    *started = 1;
  }
  game::RunMovie(g, movie);
  return true;
}

// Transition 9: row 5's color checked again as the cursor moves.
bool MoveToSaveRow(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection(g);
    const int32_t previous = PreviousSelection(g);
    const bool ready = SaveDeviceReady(g);
    game::FinishNamed(g, movie, previous + kAnimMainRow);
    if (row == int32_t(kRowSave) && !ready) {
      PlayRefused(g, movie, kAnimRow5Off, kAnimRefuse, kAnimRefuseEnd);
    } else {
      HighlightRow(g, movie, row + kAnimMainRow);
    }
    ColorSaveRow(g, movie, ready);
    *started = 1;
  }
  game::RunMovie(g, movie);
  return true;
}

// Transition 10: row 4's color by the second player's pad.
bool MoveToPadRow(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection(g);
    const int32_t previous = PreviousSelection(g);
    const bool connected = SecondPadConnected(g);
    game::FinishNamed(g, movie, previous + kAnimMainRow);
    if (row == int32_t(kRowPad) && !connected) {
      PlayRefused(g, movie, kAnimRow4Off, kAnimRefuse, kAnimRefuseEnd);
    } else {
      HighlightRow(g, movie, row + kAnimMainRow);
    }
    Data()->second_pad = connected ? 1 : 0;
    game::SetNodeColor(g, movie, kMainScene, 9, connected ? 0 : 2);
    *started = 1;
  }
  game::RunMovie(g, movie);
  return true;
}

bool ShowCareerMenu(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    game::FinishNamed(g, movie, Selection(g) + kAnimMainRow);
    game::PlayNamed(g, movie, kAnimShowSubMenu);
    Data()->career_row = Data()->career_saved != 0 ? 1 : 0;
    SetUpCareerMenu(g);
    *started = 1;
  }
  const bool done = game::RunMovie(g, movie) == 0;
  if (done && Data()->career_saved == 0) {
    game::SetNodeColor(g, movie, kSubScene, 6, 2);  // Continue grayed.
  }
  return done;
}

// The career menu's row 1 (continue) is grayed without a career saved.
void HighlightCareerRow(Guest& g, UiMovie* movie, int32_t row) {
  if (Data()->career_saved == 0 && row == 1) {
    PlayRefused(g, movie, -1, kAnimCareerRefuse, kAnimCareerRefuseEnd);
  } else {
    HighlightRow(g, movie, row + kAnimSubRow);
  }
}

bool HighlightCareer(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    HighlightCareerRow(g, movie, Selection(g));
    *started = 1;
  }
  game::RunMovie(g, movie);
  return true;
}

bool MoveCareerCursor(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection(g);
    game::FinishNamed(g, movie, PreviousSelection(g) + kAnimSubRow);
    HighlightCareerRow(g, movie, row);
    game::FinishNamed(g, movie, kAnimSubUp);
    game::FinishNamed(g, movie, kAnimSubDown);
    const MenuList* list = List();
    if (list->unknown_32 != 0) {
      game::SetNodeY(movie, kSubScene, 0, RowY(row));
    } else {
      game::PlayNamed(g, movie, int32_t(list->unknown_24[0]) == -1 ? kAnimSubUp : kAnimSubDown, 1);
    }
    *started = 1;
  }
  game::RunMovie(g, movie);
  return true;
}

// Back to the main menu, then its highlight (transition 6) from the start.
bool BackToMainMenu(Guest& g, u32_be* started, int32_t row) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    game::FinishNamed(g, movie, row + kAnimSubRow);
    game::PlayNamed(g, movie, kAnimBackFromSubMenu);
    SetUpMainMenu(g);
    *started = 1;
  }
  if (game::RunMovie(g, movie) == 0) {
    game::StartTransition(Pages(), kHighlightMain, game::kNoPage, kPageMainMenu);
    Pages()->unknown_24 = 0;
  }
  return false;
}

bool BackFromCareer(Guest& g, u32_be* started) {
  return BackToMainMenu(g, started, *started == 0 ? Selection(g) : 0);
}

bool BackFromMenu4(Guest& g, u32_be* started) {
  return BackToMainMenu(g, started, *started == 0 ? int32_t(Cursor()->previous_row) : 0);
}

bool ShowMenu4(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    game::FinishNamed(g, movie, Selection(g) + kAnimMainRow);
    game::PlayNamed(g, movie, kAnimShowSubMenu);
    Data()->menu4_row = 0;
    SetUpMenu4(g);
    *started = 1;
  }
  return game::RunMovie(g, movie) == 0;
}

bool MoveMenu4Cursor(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    const int32_t previous = Cursor()->previous_row;
    Data()->menu4_row = row;
    game::FinishNamed(g, movie, previous + kAnimSubRow);
    game::FinishNamed(g, movie, kAnimSubUp);
    game::FinishNamed(g, movie, kAnimSubDown);
    const int32_t moved = Cursor()->moved;
    if (moved == -1) {
      if (previous == 0 && row == 1) {
        game::SetNodeY(movie, kSubScene, 0, kRowHeight);
      } else {
        game::PlayNamed(g, movie, kAnimSubUp, 1);
      }
    } else if (moved == 1) {
      if (previous == 1 && row == 0) {
        game::SetNodeY(movie, kSubScene, 0, 0.0f);  // 0x82000A24
      } else {
        game::PlayNamed(g, movie, kAnimSubDown, 1);
      }
    }
    *started = 1;
  }
  game::RunMovie(g, movie);
  return true;
}

bool LeaveFade(Guest& g, u32_be* started) { return g.Call(sub_82220B28, started) != 0; }

constexpr game::TransitionStep kTitleSteps[] = {
    Intro,           PressStartLoop,   AfterPressStart,  LeavePressStart, ShowMainMenu,
    ShowMainMenuAtOnce, HighlightMain, MoveMainCursor,   LeaveFade,   MoveToSaveRow,
    MoveToPadRow,    ShowCareerMenu,   HighlightCareer,  MoveCareerCursor, BackFromCareer,
    ShowMenu4,       BackFromMenu4,    MoveMenu4Cursor,
};

// ---- Pages: each gets the mode's dispatcher.

// TitleScreen::LoadGameData (page 1)
void LoadGameDataPage(MessageDispatcher* dispatcher) {
  game::QueueMessage(dispatcher, kMessageLoadGameData);
  game::HidePage(Pages());
}

// TitleScreen::MainMenu (page 2). The row picked is kept as the mode to leave for.
void MainMenuPage(Guest& g, MessageDispatcher* dispatcher) {
  game::MenuListUpdate(g, List());
  ScreenPages* pages = Pages();
  uint32_t sound;
  if (int32_t(List()->unknown_24[0]) != 0) {
    game::StartTransition(pages, kMoveMainCursor, game::kNoPage, kPageMainMenu);
    sound = kSoundMove;
  } else if (game::MenuListAccepted(g, List())) {
    const uint32_t row = uint32_t(Selection(g));
    if (row >= 7) {
      return;
    }
    if (row == kRowSave && !SaveDeviceReady(g)) {
      game::PlayMenuSound(g, kSoundRefused);
      return;
    }
    if (row == kRowCareer) {
      game::StartTransition(pages, kShowCareerMenu, kHighlightCareer, kPageCareerMenu);
      Data()->choice = uint32_t(Selection(g));
    } else if (row == kRowPad) {
      Data()->choice = uint32_t(Selection(g));
      game::HidePage(Pages());
      game::QueueMessage(dispatcher, kMessagePickController);
    } else if (row == 1 || row == 2 || row == kRowSave) {
      Data()->choice = uint32_t(Selection(g));
      game::StartTransition(Pages(), kLeaveFade, game::kNoPage, kPageLeave);
    } else {
      game::StartTransition(pages, kLeaveFade, game::kNoPage, kPageLeave);
      Data()->choice = uint32_t(Selection(g));
    }
    sound = kSoundAccept;
  } else if (game::MenuListCancelled(g, List())) {
    game::StartTransition(pages, kAfterPressStart, game::kNoPage, kPagePressStart);
    sound = kSoundBack;
  } else {
    return;
  }
  game::PlayMenuSound(g, sound);
}

// TitleScreen::CareerMenu (page 3): a new game, continue, or (once cleared)
// the third row. Rows 1 and 2 need a career saved.
void CareerMenuPage(Guest& g) {
  game::MenuListUpdate(g, List());
  if (int32_t(List()->unknown_24[0]) != 0) {
    game::StartTransition(Pages(), kMoveCareerCursor, game::kNoPage, kPageCareerMenu);
    game::PlayMenuSound(g, kSoundMove);
    return;
  }
  if (game::MenuListAccepted(g, List())) {
    const uint32_t row = uint32_t(Selection(g));
    if (row >= 3) {
      return;
    }
    if (row != 0 && Data()->career_saved == 0) {
      game::PlayMenuSound(g, kSoundRefused);
      return;
    }
    game::SaveData* save = game::SaveDataOf(0);
    if (row == 0) {
      g.Call(sub_82113D28, save);  // SaveData::ClearProgress
      g.Call(sub_82113FB0, save);  // SaveData::NewGame, wrapped by unlock_cut_cars.cpp
    } else if (row == 1) {
      g.Call(sub_82111598, save);  // PlayTime::Mark
    } else {
      g.Call(sub_82114278, save);  // wrapped by unlock_cut_cars.cpp
      g.Call(sub_82115E40, save);
      g.Call(sub_82116C58, save);
    }
    game::StartTransition(Pages(), kLeaveFade, game::kNoPage, kPageLeave);
    game::PlayMenuSound(g, kSoundAccept);
    if (row == 2) {
      g.Call(sub_8217EBD8);
    }
    return;
  }
  if (game::MenuListCancelled(g, List())) {
    game::StartTransition(Pages(), kBackFromCareer, game::kNoPage, kPageMainMenu);
    game::PlayMenuSound(g, kSoundBack);
  }
}

// TitleScreen::Menu4 (page 4)
void Menu4Page(Guest& g) {
  g.Call(sub_82184468, Cursor());  // MenuCursor::Update
  if (g.Call(sub_821843C8, Cursor(), uint32_t(game::kMenuAccept)) != 0) {  // MenuCursor::Pressed
    game::StartTransition(Pages(), kLeaveFade, game::kNoPage, kPageLeave);
  } else if (g.Call(sub_821843C8, Cursor(), uint32_t(game::kMenuCancel)) != 0) {
    game::StartTransition(Pages(), kBackFromMenu4, game::kNoPage, kPageMainMenu);
  } else if (int32_t(Cursor()->moved) != 0) {
    game::StartTransition(Pages(), kMoveMenu4Cursor, game::kNoPage, kPageMenu4);
  }
}

// TitleScreen::LeavePage (page 5): the main menu's choice leaves the title:
// state 10 (Leave on message 4), or for row 6 message 7 (Unload, then
// OpenNext).
void LeavePage(FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  const uint32_t choice = Data()->choice;
  if (choice < 6 || choice == 8) {
    screen->machine.state = 10;
  } else if (choice == 6) {
    game::QueueMessage(dispatcher, kMessageLeaveTitle);
  }
}

// TitleScreen::Draw (state 5, every draw)
void DrawTitle(Guest& g, MessageDispatcher* dispatcher, FrontEndScreen* screen) {
  switch (Pages()->page) {
    case kPagePressStart:
      g.Call(sub_8221FC48, dispatcher, screen);  // TitleScreen::Update, wrapped
      break;
    case kPageLoadGameData:
      LoadGameDataPage(dispatcher);
      break;
    case kPageMainMenu:
      MainMenuPage(g, dispatcher);
      break;
    case kPageCareerMenu:
      CareerMenuPage(g);
      break;
    case kPageMenu4:
      Menu4Page(g);
      break;
    case kPageLeave:
      LeavePage(screen, dispatcher);
      break;
    default:
      break;
  }
}

// TitleScreen::Create (state 0): its four blocks.
void CreateTitle(Guest& g, FrontEndScreen* screen) {
  screen->movie_loaded = 0;
  Global(game::kTitlePages) = game::AllocPages(g, sizeof(ScreenPages));
  ScreenPages* pages = Pages();
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = game::kNoPage;
  pages->pending = game::kNoPage;
  Global(game::kTitleMenuList) = game::AllocPages(g, sizeof(MenuList));
  if (MenuList* list = List()) {
    list->enabled = 0;
    list->unknown_60 = 0;
  }
  Global(game::kTitleCursor) = game::AllocPages(g, sizeof(MenuCursor));
  MenuCursor* cursor = Cursor();
  cursor->first_row = 0;
  cursor->last_row = 1;
  cursor->wraps = 1;
  cursor->row = 0;
  cursor->previous_row = 0;
  cursor->moved = 0;
  cursor->wrapped = 0;
  cursor->unknown_48 = 0;
  cursor->unknown_52 = 0;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
  cursor->shoulders_step_rows = 0;
  Global(game::kTitleData) = game::AllocPages(g, sizeof(TitleScreenData));
  Data()->unknown_0 = 0;
  Data()->interrupted = 0;
  screen->machine.state = FirstState(screen);
}

// TitleScreen::Destroy (state 7, message 4): the state the mode reads to pick
// the next mode, then the blocks freed. The cursor's global is left.
void DestroyTitle(Guest& g, FrontEndScreen* screen) {
  static constexpr uint32_t kStateByChoice[] = {13, 16, 17, 15, 18, 19, 0, 0, 11};
  const uint32_t choice = Data()->choice;
  if (choice == 0) {
    screen->machine.state = Selection(g) == 2 ? 20 : 13;
  } else if (choice < 6 || choice == 8) {
    screen->machine.state = kStateByChoice[choice];
  }
  g.Call(sub_82209958, List());  // MenuList::Release
  game::FreePages(g, Global(game::kTitlePages));
  game::FreePages(g, Global(game::kTitleMenuList));
  game::FreePages(g, Global(game::kTitleCursor));
  game::FreePages(g, Global(game::kTitleData));
  Global(game::kTitlePages) = 0;
  Global(game::kTitleMenuList) = 0;
  Global(game::kTitleData) = 0;
}

// TitleScreen::Start (state 4): the intro when the title load opened the
// title (the boot), the set-up, the title's sound and the fade in.
void StartTitle(Guest& g) {
  const uint32_t opened = Global(game::kTitleOpened);
  if (opened == 0) {
    Data()->play_intro = 0;
  } else if (opened == 1) {
    Data()->play_intro = 1;
  }
  SetUp(g);
  guest::StackFrame frame(g.ctx, 112);
  u32_be* cue = At<u32_be>(frame.Local(80));
  u32_be* bank = At<u32_be>(frame.Local(84));
  *cue = 1;
  *bank = 1;
  g.Call(sub_82173710, bank, cue);  // Sound::Play
  constexpr int32_t kFadePasses = 5;  // 0x82001BE4
  game::ScreenFadesFadeIn(kFadePasses, 0, 0, 0, 0);
}

// TitleScreen::OnGameDataLoaded (message 14)
void OnGameDataLoaded() {
  game::StartTransition(Pages(), kShowMainMenu, kHighlightMain, kPageMainMenu);
}

// TitleScreen::OnControllerPicked (message 16): with the pad's player picked,
// the title leaves; without one, back to the main menu.
void OnControllerPicked(Guest& g) {
  const uint32_t player = At<game::SaveScreenData>(Global(game::kSaveScreenData))->picked_player;
  if (player < 1) {
    ScreenPages* pages = Pages();
    if (int32_t(pages->page) != kPageMainMenu) {
      pages->unknown_8 = pages->page;
    }
    pages->pending = game::kNoPage;
    pages->page = kPageMainMenu;
    pages->pending_after = game::kNoPage;
    return;
  }
  if (player >= 4) {
    return;
  }
  game::StartTransition(Pages(), kLeaveFade, game::kNoPage, kPageLeave);
  game::AssignController(1, At<u32_be>(game::kPlayerEntryIndex)[player]);
}

// TitleScreen::Update (state 5, every tick)
void UpdateTitle(Guest& g) {
  game::RunTransitions(g, Pages(), Movie(), kTitleSteps, std::size(kTitleSteps));
}

constexpr game::Transition kTitleTransitions[] = {
    {0, ScreenMessage::kDraw, 0x8221F840, 0},               // Create
    {kStateOpenMovie, ScreenMessage::kDraw, 0x8221F438, 2},  // OpenMovie
    {2, ScreenMessage::kDraw, 0x8221FA70, 0},               // WaitForMovie
    {kStateStart, ScreenMessage::kDraw, 0x82221640, 5},      // Start
    {5, ScreenMessage::kDraw, 0x822215A0, 0},               // Draw
    {5, ScreenMessage::kTick, 0x82221C08, 0},               // Update
    {5, 14, 0x8221F448, 0},                                 // OnGameDataLoaded
    {5, 16, 0x8221F488, 0},                                 // OnControllerPicked
    {5, 17, 0x8221F520, 0},                                 // OnInterrupt
    {5, 18, 0x8221F538, 0},                                 // OnResume
    {5, kMessageLeaveTitle, 0x8221FF78, 8},                 // Unload
    {8, ScreenMessage::kWaitDone, 0x8221FFE0, 0},           // OpenNext
    {kStateHidden, 8, 0x821BA140, 0},                        // ScreenMachine::Reenter
    {5, ScreenMessage::kClose, 0x82220080, 0},              // Leave
    {kStateHidden, ScreenMessage::kClose, 0x82220080, 0},
    {10, ScreenMessage::kClose, 0x82220080, 0},
    {kStateClosing, ScreenMessage::kClose, 0x8221F968, 6},   // Destroy
};

}  // namespace

// Players::AssignController: `player` gets `controller`; the player that had
// it gets the controller `player` had.
void game::AssignController(uint32_t player, uint32_t controller) {
  constexpr uint32_t kControllersChanged = 0x826B73F8;
  u32_be* controllers = At<u32_be>(kPlayerEntryIndex);
  uint32_t holder = 4;
  for (uint32_t i = 0; i < 4; i++) {
    if (controllers[i] == controller) {
      holder = i;
      break;
    }
  }
  Global(kControllersChanged) = 1;
  controllers[holder] = uint32_t(controllers[player]);
  controllers[player] = controller;
}

void game::InitTitleScreen(Guest& g, FrontEndScreen* screen) {
  screen->machine.state = 0;
  // 1232-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{612, 644}, {388, 932}, {196, 740}, {516, 1060}, {260, 804}, {452, 996}, {324, 868}, {580, 1124}, {132, 676}, {164, 708}, {228, 772}, {292, 836}, {356, 900}, {420, 964}, {484, 1028}, {548, 1092}, {100, 1156}};
  AddTransitionsOnFrame(g, screen, kTitleTransitions, kSlots, 1232);
}

// Players::AssignController
extern "C" REX_FUNC(sub_8209F7B0) {
  SBX_FRONT_END_FALLBACK(sub_8209F7B0)
  game::AssignController(ctx.r3.u32, ctx.r4.u32);
}

// TitleScreen::OpenMovie
extern "C" REX_FUNC(sub_8221F438) {
  SBX_FRONT_END_FALLBACK(sub_8221F438)
  ctx.r3.u64 = g.Call(sub_8211E9C8, game::kTitleMovie, kTitleAsset);  // UiMovies::Open
}

// TitleScreen::OnGameDataLoaded
extern "C" REX_FUNC(sub_8221F448) {
  SBX_FRONT_END_FALLBACK(sub_8221F448)
  OnGameDataLoaded();
}

// TitleScreen::OnControllerPicked
extern "C" REX_FUNC(sub_8221F488) {
  SBX_FRONT_END_FALLBACK(sub_8221F488)
  OnControllerPicked(g);
}

// TitleScreen::OnInterrupt and OnResume
extern "C" REX_FUNC(sub_8221F520) {
  SBX_FRONT_END_FALLBACK(sub_8221F520)
  Data()->interrupted = 1;
}

extern "C" REX_FUNC(sub_8221F538) {
  SBX_FRONT_END_FALLBACK(sub_8221F538)
  Data()->interrupted = 0;
  constexpr uint32_t kPlayerFlags = 0x826AA820;
  for (uint32_t i = 0; i < 4; i++) {
    *Element<u32_be>(kPlayerFlags, i) = 0;
  }
}

// TitleScreen::CareerMenu
extern "C" REX_FUNC(sub_8221F568) {
  SBX_FRONT_END_FALLBACK(sub_8221F568)
  CareerMenuPage(g);
}

// TitleScreen::Create
extern "C" REX_FUNC(sub_8221F840) {
  SBX_FRONT_END_FALLBACK(sub_8221F840)
  CreateTitle(g, At<FrontEndScreen>(ctx.r3.u32));
}

// TitleScreen::Destroy
extern "C" REX_FUNC(sub_8221F968) {
  SBX_FRONT_END_FALLBACK(sub_8221F968)
  DestroyTitle(g, At<FrontEndScreen>(ctx.r3.u32));
}

// TitleScreen::WaitForMovie
extern "C" REX_FUNC(sub_8221FA70) {
  SBX_FRONT_END_FALLBACK(sub_8221FA70)
  WaitForMovie(At<FrontEndScreen>(ctx.r3.u32), game::kTitleMovie);
}

// TitleScreen::Menu4
extern "C" REX_FUNC(sub_8221FE20) {
  SBX_FRONT_END_FALLBACK(sub_8221FE20)
  Menu4Page(g);
}

// TitleScreen::Unload
extern "C" REX_FUNC(sub_8221FF78) {
  SBX_FRONT_END_FALLBACK(sub_8221FF78)
  UnloadMovie(g, At<FrontEndScreen>(ctx.r3.u32), game::kTitleMovie);
}

// TitleScreen::OpenNext (state 8, message 3): the sixth row's mode asks for
// its own message first.
extern "C" REX_FUNC(sub_8221FFE0) {
  SBX_FRONT_END_FALLBACK(sub_8221FFE0)
  FrontEndScreen* screen = At<FrontEndScreen>(ctx.r3.u32);
  MessageDispatcher* dispatcher = At<MessageDispatcher>(ctx.r4.u32);
  if (Selection(g) == 6) {
    game::QueueMessage(dispatcher, kMessageNextMode);
  }
  screen->machine.state = kStateHidden;
}

// TitleScreen::Leave
extern "C" REX_FUNC(sub_82220080) {
  SBX_FRONT_END_FALLBACK(sub_82220080)
  LeaveScreen(g, At<FrontEndScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32),
              game::kTitleMovie);
}

// TitleScreen::LoadGameData
extern "C" REX_FUNC(sub_82220130) {
  SBX_FRONT_END_FALLBACK(sub_82220130)
  LoadGameDataPage(At<MessageDispatcher>(ctx.r3.u32));
}

// TitleScreen::MainMenu
extern "C" REX_FUNC(sub_822201A8) {
  SBX_FRONT_END_FALLBACK(sub_822201A8)
  MainMenuPage(g, At<MessageDispatcher>(ctx.r3.u32));
}

// TitleScreen::LeavePage
extern "C" REX_FUNC(sub_822204A8) {
  SBX_FRONT_END_FALLBACK(sub_822204A8)
  LeavePage(At<FrontEndScreen>(ctx.r4.u32), At<MessageDispatcher>(ctx.r3.u32));
}

// TitleScreen::SetUp
extern "C" REX_FUNC(sub_82220528) {
  SBX_FRONT_END_FALLBACK(sub_82220528)
  SetUp(g);
}

// The transitions: r3 their started word, r3 out 1 once ended.
#define SBX_TITLE_TRANSITION(address, function)               \
  extern "C" REX_FUNC(sub_##address) {                         \
    SBX_FRONT_END_FALLBACK(sub_##address)                      \
    ctx.r3.u64 = function(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;  \
  }
SBX_TITLE_TRANSITION(82220638, Intro)
SBX_TITLE_TRANSITION(822206D0, PressStartLoop)
SBX_TITLE_TRANSITION(82220768, AfterPressStart)
SBX_TITLE_TRANSITION(82220818, LeavePressStart)
SBX_TITLE_TRANSITION(822208A8, HighlightMain)
SBX_TITLE_TRANSITION(82220960, MoveMainCursor)
SBX_TITLE_TRANSITION(82220BD8, MoveToSaveRow)
SBX_TITLE_TRANSITION(82220D38, MoveToPadRow)
SBX_TITLE_TRANSITION(82220EB0, HighlightCareer)
SBX_TITLE_TRANSITION(82220FB0, MoveCareerCursor)
SBX_TITLE_TRANSITION(82221158, MoveMenu4Cursor)
SBX_TITLE_TRANSITION(822216D0, ShowMainMenu)
SBX_TITLE_TRANSITION(82221790, ShowMainMenuAtOnce)
SBX_TITLE_TRANSITION(822218C8, ShowCareerMenu)
SBX_TITLE_TRANSITION(822219B0, BackFromCareer)
SBX_TITLE_TRANSITION(82221A88, ShowMenu4)
SBX_TITLE_TRANSITION(82221B30, BackFromMenu4)

// TitleScreen::SetUpMainMenu, SetUpCareerMenu and SetUpMenu4
extern "C" REX_FUNC(sub_82221288) {
  SBX_FRONT_END_FALLBACK(sub_82221288)
  SetUpMainMenu(g);
}

extern "C" REX_FUNC(sub_822213C8) {
  SBX_FRONT_END_FALLBACK(sub_822213C8)
  SetUpCareerMenu(g);
}

extern "C" REX_FUNC(sub_822214C8) {
  SBX_FRONT_END_FALLBACK(sub_822214C8)
  SetUpMenu4(g);
}

// TitleScreen::Draw
extern "C" REX_FUNC(sub_822215A0) {
  SBX_FRONT_END_FALLBACK(sub_822215A0)
  DrawTitle(g, At<MessageDispatcher>(ctx.r4.u32), At<FrontEndScreen>(ctx.r3.u32));
}

// TitleScreen::Start
extern "C" REX_FUNC(sub_82221640) {
  SBX_FRONT_END_FALLBACK(sub_82221640)
  StartTitle(g);
}

// TitleScreen::Update
extern "C" REX_FUNC(sub_82221C08) {
  SBX_FRONT_END_FALLBACK(sub_82221C08)
  UpdateTitle(g);
}

// TitleScreen::Init
extern "C" REX_FUNC(sub_82221DC8) {
  SBX_FRONT_END_FALLBACK(sub_82221DC8)
  game::InitTitleScreen(g, At<FrontEndScreen>(ctx.r3.u32));
}

// ---- The title mode (type 4): its screens' machines.

namespace {

using game::ModeType4Block;

using game::Mode852OfMember;

ModeType4Block* BlockOf(game::Mode852* mode) { return At<ModeType4Block>(mode->unknown_848); }

// ModeType4::MachineOf: the screens in the order FindShown asks them.
FrontEndScreen* MachineOf(ModeType4Block* block, uint32_t index) {
  switch (index) {
    case 0:
      return &block->title_load;
    case 1:
      return &block->title;
    case 2:
      return &block->options;
    case 3:
      return &block->controller_options;
    case 4:
      return &block->save_screen;
    default:
      return nullptr;
  }
}

// ModeType4::AllLoaded: the four screens with movies have them.
bool AllLoaded(const ModeType4Block* block) {
  return block->title.movie_loaded != 0 && block->title_load.movie_loaded != 0 &&
         block->options.movie_loaded != 0 && block->save_screen.movie_loaded != 0;
}

// ModeType4::FindShown: the last screen starting or running (states 4, 5).
void FindShown(ModeType4Block* block) {
  for (uint32_t i = 0; i < ModeType4Block::kScreens; i++) {
    FrontEndScreen* screen = MachineOf(block, i);
    if (screen == nullptr) {
      continue;
    }
    const uint32_t state = screen->machine.state;
    if (state == 5 || state == kStateStart) {
      block->shown = i;
    }
  }
}

// ModeType4::Interrupt: refused (1) while the options screen closes a page
// outside the save screen's run; else the title's interrupt message.
bool Interrupt(game::Mode852* mode) {
  ModeType4Block* block = BlockOf(mode);
  if (!AllLoaded(block)) {
    return false;
  }
  constexpr uint32_t kOptionsScreen = 0x826C7F20;
  constexpr uint32_t kMessageInterrupt = 17;
  if (block->save_screen.machine.state != 5 &&
      At<game::OptionsScreen>(Global(kOptionsScreen))->page_closing != 0) {
    return true;
  }
  game::QueueMessage(mode->mode.dispatcher(), kMessageInterrupt);
  return false;
}

}  // namespace

// ModeType4::MachineOf
extern "C" REX_FUNC(sub_82222698) {
  SBX_FRONT_END_FALLBACK(sub_82222698)
  ctx.r3.u64 = AddressOf(MachineOf(At<ModeType4Block>(ctx.r3.u32), ctx.r4.u32));
}

// ModeType4::NextModeAnswer: the answer the title left.
extern "C" REX_FUNC(sub_822226F0) {
  SBX_FRONT_END_FALLBACK(sub_822226F0)
  *At<game::NextMode>(ctx.r3.u32) = BlockOf(At<game::Mode852>(ctx.r4.u32))->next_mode;
}

// ModeType4::AllLoaded
extern "C" REX_FUNC(sub_82222718) {
  SBX_FRONT_END_FALLBACK(sub_82222718)
  ctx.r3.u64 = AllLoaded(At<ModeType4Block>(ctx.r3.u32)) ? 1 : 0;
}

// ModeType4::FindShown
extern "C" REX_FUNC(sub_82222760) {
  SBX_FRONT_END_FALLBACK(sub_82222760)
  FindShown(At<ModeType4Block>(ctx.r3.u32));
}

// ModeType4::Interrupt
extern "C" REX_FUNC(sub_82222970) {
  SBX_FRONT_END_FALLBACK(sub_82222970)
  ctx.r3.u64 = Interrupt(Mode852OfMember(ctx.r3.u32)) ? 1 : 0;
}

namespace {

// ModeType4::ForceExit: reasons 0 and 1 leave for mode 4, 2 and 3 for mode
// 12 (others nothing): the screens closed (message 4), the mode's delegate
// set to the exit thunk and the next mode answered. The original builds the
// answer over the thunk's address on its stack, so the answer's padding is
// the address's bytes 1 to 3.
void ForceExit(game::Mode852* mode, uint32_t reason) {
  constexpr uint32_t kExitThunk = 0x8222D728;
  if (reason >= 4) {
    return;
  }
  game::QueueMessage(mode->mode.dispatcher(), ScreenMessage::kClose);
  game::Mode& base = mode->mode;
  base.member_vtable = game::ModeDelegate::kVtable;
  base.delegate_object = AddressOf(mode);
  base.delegate_function = kExitThunk;
  base.delegate_adjustment = 0;
  base.member = AddressOf(&base.member_vtable);
  game::NextMode& answer = BlockOf(mode)->next_mode;
  answer.change = 1;
  answer.unknown_1[0] = uint8_t(kExitThunk >> 16);
  answer.unknown_1[1] = uint8_t(kExitThunk >> 8);
  answer.unknown_1[2] = uint8_t(kExitThunk);
  answer.mode = reason >= 2 ? 12 : 4;
}

}  // namespace

// ModeType4::ForceExit: r3 the mode's +32 member, r4 the reason.
extern "C" REX_FUNC(sub_82222A20) {
  SBX_FRONT_END_FALLBACK(sub_82222A20)
  ForceExit(Mode852OfMember(ctx.r3.u32), ctx.r4.u32);
}

// ModeType4::Resume
extern "C" REX_FUNC(sub_82222B98) {
  SBX_FRONT_END_FALLBACK(sub_82222B98)
  constexpr uint32_t kMessageResume = 18;
  game::QueueMessage(Mode852OfMember(ctx.r3.u32)->mode.dispatcher(), kMessageResume);
}

namespace {

// ---- The title mode's steps: r3 the answer (a NextMode), r4 the mode.

// Its next-mode delegate's steps (thunks to the mode's slots).
constexpr uint32_t kNextModeStep = 0x8214F480;  // Mode::NextModeThunk
constexpr uint32_t kLeaveScreenStep = 0x8222D708;
constexpr uint32_t kWaitForShownStep = 0x8223B7D0;
constexpr uint32_t kLeavingStep = 0x8222D728;

// The title mode's messages beyond the screens' own.
constexpr uint32_t kOpenTitleMessage = 6;
constexpr uint32_t kOpenTitleLoadMessage = 8;

void ClearNext(game::NextMode* next) {
  next->mode = 0;
  next->change = 0;
}

// The mode's next-mode delegate set to one of its steps.
void SetModeStep(game::Mode852* mode, uint32_t function) {
  game::Mode& base = mode->mode;
  base.member_vtable = game::ModeDelegate::kVtable;
  base.delegate_object = AddressOf(mode);
  base.delegate_function = function;
  base.delegate_adjustment = 0;
  base.member = AddressOf(&base.member_vtable);
}

void Dispatch(Guest& g, game::Mode852* mode) {
  g.Call(sub_82106478, mode->mode.dispatcher());  // GameMessages::Dispatch
}

// The shown screen's machine; past the five, the words at guest 0 as the
// original reads them.
FrontEndScreen* ShownMachine(ModeType4Block* block) {
  FrontEndScreen* screen = MachineOf(block, block->shown);
  return screen != nullptr ? screen : reinterpret_cast<FrontEndScreen*>(guest::Host(0));
}

// ModeType4::WaitForLoads (sub_82222BE8): once the screens' movies are in,
// the title opens (8, or 6 once the title has been opened twice) and the
// mode moves on to its tick.
void TitleWaitForLoads(Guest& g, game::NextMode* next, game::Mode852* mode) {
  ClearNext(next);
  if (AllLoaded(BlockOf(mode))) {
    SetModeStep(mode, kNextModeStep);
    const uint32_t opened = Global(game::kTitleOpened);
    if (opened < 2) {
      game::QueueMessage(mode->mode.dispatcher(), kOpenTitleLoadMessage);
    } else if (opened == 2) {
      game::QueueMessage(mode->mode.dispatcher(), kOpenTitleMessage);
    }
  }
  game::QueueMessage(mode->mode.dispatcher(), ScreenMessage::kDraw);
  Dispatch(g, mode);
}

// ModeType4::WaitForShown (sub_82222D20): until the shown screen's movie is
// loaded again.
void TitleWaitForShown(Guest& g, game::NextMode* next, game::Mode852* mode) {
  ClearNext(next);
  ModeType4Block* block = BlockOf(mode);
  FindShown(block);
  if (ShownMachine(block)->movie_loaded == 1) {
    SetModeStep(mode, kNextModeStep);
  }
  game::QueueMessage(mode->mode.dispatcher(), ScreenMessage::kDraw);
  Dispatch(g, mode);
}

// ModeType4::LeaveScreen (sub_82222E18): the shown screen closed.
void TitleLeaveScreen(Guest& g, game::NextMode* next, game::Mode852* mode) {
  ClearNext(next);
  FindShown(BlockOf(mode));
  game::QueueMessage(mode->mode.dispatcher(), ScreenMessage::kWaitDone);
  Dispatch(g, mode);
  SetModeStep(mode, kWaitForShownStep);
}

// ModeType4::NextMode (sub_82222EE0): each tick the screens drawn (not while
// the pads are held) and updated; the shown screen's state picks what comes
// next (8 its close, 10 leaving, 11 to 20 another mode, answered once the
// mode leaves). The answer is built on the original's frame over the step's
// address, so its padding holds that address's bytes (or the stack's).
void TitleNextMode(Guest& g, game::NextMode* next, game::Mode852* mode) {
  guest::StackFrame frame(g.ctx, 144);
  u32_be* words = At<u32_be>(frame.Local(80));
  ClearNext(next);
  FindShown(BlockOf(mode));
  if (ShownMachine(BlockOf(mode))->machine.state == 8) {
    words[0] = kLeaveScreenStep;
    words[1] = 0;
    SetModeStep(mode, kLeaveScreenStep);
  }
  game::MessageDispatcher* dispatcher = mode->mode.dispatcher();
  if (ShownMachine(BlockOf(mode))->machine.state == 10) {
    game::QueueMessage(dispatcher, ScreenMessage::kClose);
  }
  const u32_be* pad_holds = At<u32_be>(game::kPadReadHolds);
  if (pad_holds[0] == 0 && pad_holds[1] == 0) {
    game::QueueMessage(dispatcher, ScreenMessage::kDraw);
  }
  game::QueueMessage(dispatcher, ScreenMessage::kTick);
  Dispatch(g, mode);

  ModeType4Block* block = BlockOf(mode);
  uint32_t next_mode = 0;
  switch (uint32_t(ShownMachine(block)->machine.state)) {
    case 11: next_mode = game::ModeTypes::kRace; break;
    case 13: next_mode = game::ModeTypes::kGarage; break;
    case 15: next_mode = game::ModeTypes::kType12; break;
    case 16: next_mode = game::ModeTypes::kType6; break;
    case 17: next_mode = game::ModeTypes::kType7; break;
    case 18: next_mode = game::ModeTypes::kType8; break;
    case 19: next_mode = game::ModeTypes::kType10; break;
    case 20: next_mode = game::ModeTypes::kBoot; break;
    default: return;
  }
  words[1] = next_mode;
  At<uint8_t>(frame.Local(80))[0] = 1;  // change
  std::memcpy(&block->next_mode, At<uint8_t>(frame.Local(80)), sizeof(game::NextMode));
  words[0] = kLeavingStep;
  words[1] = 0;
  SetModeStep(mode, kLeavingStep);
}

// ModeType4::Leaving (sub_822231E8): the screens told to leave; once each
// has gone (states 6, 11, 12, 14 or 20) the mode's last step.
void TitleLeaving(Guest& g, game::NextMode* next, game::Mode852* mode) {
  ClearNext(next);
  game::QueueMessage(mode->mode.dispatcher(), ScreenMessage::kClose);
  Dispatch(g, mode);
  ModeType4Block* block = BlockOf(mode);
  for (uint32_t i = 0; i < 47; i++) {
    const FrontEndScreen* screen = MachineOf(block, i);
    if (screen == nullptr) {
      continue;
    }
    switch (uint32_t(screen->machine.state)) {
      case 6:
      case 11:
      case 12:
      case 14:
      case 20:
        break;
      default:
        return;
    }
  }
  SetModeStep(mode, kLeavingStep);
}

}  // namespace

// The title mode's steps: r3 the answer, r4 the mode; r3 returned.
#define SBX_TITLE_MODE_STEP(name, step)                                        \
  extern "C" REX_FUNC(name) {                                                  \
    SBX_FRONT_END_FALLBACK(name)                                               \
    const uint32_t answer = ctx.r3.u32;                                        \
    step(g, At<game::NextMode>(answer), At<game::Mode852>(ctx.r4.u32));        \
    ctx.r3.u64 = answer;                                                       \
  }
SBX_TITLE_MODE_STEP(sub_82222BE8, TitleWaitForLoads)   // ModeType4::WaitForLoads
SBX_TITLE_MODE_STEP(sub_82222D20, TitleWaitForShown)   // ModeType4::WaitForShown
SBX_TITLE_MODE_STEP(sub_82222E18, TitleLeaveScreen)    // ModeType4::LeaveScreen
SBX_TITLE_MODE_STEP(sub_82222EE0, TitleNextMode)       // ModeType4::NextMode
SBX_TITLE_MODE_STEP(sub_822231E8, TitleLeaving)        // ModeType4::Leaving
#undef SBX_TITLE_MODE_STEP

namespace {

// ModeType4::Init (slot 0): the block with its five screens, added to the
// mode's dispatcher; the title load, title, options and save screen open at
// once, the controller options delete their movie when unloaded.
void InitTitleMode(Guest& g, game::Mode852* mode) {
  constexpr uint32_t kNextModeThunk = 0x8222D718;
  guest::StackFrame frame(g.ctx, 112);  // The original's: the Inits' frames sit below it.
  g.Call(sub_8211AED0);                                // UiMovies::Reset
  game::StringsLoad(g, At<game::StringTable>(Global(game::kStringTable)), 3u);  // The string table's page 3
  mode->unknown_848 = game::AllocPages(g, sizeof(ModeType4Block));
  ModeType4Block* block = BlockOf(mode);
  game::InitType4Options(g, &block->options);
  game::InitType4ControllerOptions(g, &block->controller_options);
  game::InitTitleLoad(g, &block->title_load);
  game::InitTitleScreen(g, &block->title);
  game::InitType4SaveScreen(g, &block->save_screen);
  game::MessageDispatcher* dispatcher = mode->mode.dispatcher();
  for (FrontEndScreen* screen : {&block->options, &block->controller_options, &block->title_load,
                                 &block->title, &block->save_screen}) {
    game::AddMessageHandler(dispatcher, &screen->machine);
  }
  for (FrontEndScreen* screen : {&block->title_load, &block->title, &block->options}) {
    screen->open_at_start = 1;
    screen->deletes_movie = 0;
  }
  block->controller_options.open_at_start = 0;
  block->controller_options.deletes_movie = 1;
  block->save_screen.open_at_start = 1;
  block->save_screen.deletes_movie = 0;
  game::Mode& base = mode->mode;
  base.delegate_object = AddressOf(mode);
  base.delegate_function = kNextModeThunk;
  base.delegate_adjustment = 0;
  base.member_vtable = game::ModeDelegate::kVtable;
  base.member = AddressOf(&base.member_vtable);
}

}  // namespace

// ModeType4::Init
extern "C" REX_FUNC(sub_822227C0) {
  SBX_FRONT_END_FALLBACK(sub_822227C0)
  InitTitleMode(g, At<game::Mode852>(ctx.r3.u32));
}

// ---- The attract race

namespace {

// TitleScreen::SetUpAttractRace: a race of one of six demo cars (picked at
// random), each with its course variant and route, alone on the road. The
// table and the car are built on the original's frame (the table indexed in
// guest memory, the car at +176; the car isn't destroyed, as in the
// original).
void SetUpAttractRace(Guest& g) {
  guest::StackFrame frame(g.ctx, 4128);
  struct DemoRace {
    int32_t item;     // The car's data-table item.
    int32_t variant;  // RaceData::SetCourseVariant's.
    int32_t route;    // Race::SetRoute's.
  };
  static constexpr DemoRace kDemoRaces[6] = {
      {0, 0, 0}, {27, 1, 1}, {289, 2, 2}, {92, 0, 3}, {366, 1, 4}, {304, 2, 5}};
  const uint32_t table = frame.Local(96);
  for (uint32_t i = 0; i < 6; i++) {
    guest::i32_be* entry = At<guest::i32_be>(table + 12 * i);
    entry[0] = kDemoRaces[i].item;
    entry[1] = kDemoRaces[i].variant;
    entry[2] = kDemoRaces[i].route;
  }
  const int32_t pick = int32_t(g.Call(sub_82290FA8)) % 6;  // rand
  const guest::i32_be* demo = At<guest::i32_be>(table + uint32_t(12 * pick));
  g.Call(sub_82102330);  // RaceData::ResetGlobal
  const auto race = [] { return At<game::RaceData>(*At<u32_be>(game::kRaceDataPointer)); };
  game::race_setup::ClearStages(g, &race()->stages);
  race()->play_mode = 0;
  race()->race_mode = 6;
  g.Call(sub_82101EC0, uint32_t(int32_t(demo[2])), 48);  // Race::SetRoute
  *At<u32_be>(frame.Local(80)) = 0;
  g.Call(sub_821129F0, frame.Local(80));  // Bits24::SetAll
  race()->course_flags = *At<u32_be>(frame.Local(80));
  g.Call(sub_820FFA68, 3u);
  const game::ItemRecord* item = game::DataItem(demo[0]);
  game::Car* car = At<game::Car>(frame.Local(176));
  game::race_setup::InitCar(g, car);
  game::race_setup::FromBuild(g, car, &item->build);
  game::RefreshCar(g, *car);
  constexpr float kDistance = 0.0f;  // .rdata 0x82000A24
  g.ctx.f1.f64 = double(kDistance);
  g.Call(sub_82101910, car, 0u, 0u, 0u);  // Race::AddRacer (r4 unread; f1 the distance)
  g.Call(sub_82101978, 4u);  // Race::AddStage: a free run
  g.Call(sub_820FFAB8, uint32_t(int32_t(demo[1])));  // RaceData::SetCourseVariant
  g.Call(sub_821021D0);  // Race::PlaceRacers
}

}  // namespace

// TitleScreen::SetUpAttractRace
extern "C" REX_FUNC(sub_8221FAE0) {
  SBX_FRONT_END_FALLBACK(sub_8221FAE0)
  SetUpAttractRace(g);
}

// ---- The splash and the press start page (wrapped by src/hooks)

namespace {

// Splash::Run (sub_8221EC18, the title load's logo transition): plays the
// logo movie's first animation once, and when it ends has Draw wait for the
// archive.
void RunSplash(Guest& g, u32_be* started) {
  // The original's frame, so PlayNamed's records sit where they did.
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = game::FindMovie(game::kTitleLoadMovie);
  if (*started == 0) {
    game::PlayNamed(g, movie, 0);
    *started = 1;
  }
  if (game::RunMovie(g, movie) == 0) {
    LoadData()->transition = game::kNoPage;
    LoadData()->page = kPageWaitArchive;
    *started = 0;
  }
}

// TitleScreen::Update (sub_8221FC48, the press start page): the first of the
// four players' pads with start pressed becomes the first player's and the
// main menu comes up; after 600 idle ticks the title leaves for an attract
// race. The original's empty call (sub_821611F0) at the start is left out.
void UpdatePressStart(Guest& g) {
  constexpr uint32_t kPressedSlot = 10;  // The mapper's pressed this tick.
  constexpr uint32_t kMenuStart = 152;
  constexpr uint32_t kChoiceAttract = 8;
  constexpr int32_t kAttractTicks = 600;
  constexpr uint32_t kSoundStart = 1;
  // The original's frame, so SetUpAttractRace's sits where it did.
  guest::StackFrame frame(g.ctx, 144);
  const u32_be* controllers = At<u32_be>(game::kPlayerEntryIndex);
  game::ActionMapperEntry* entries[game::kPlayers];
  uint32_t taken[game::kPlayers];
  for (int i = 0; i < game::kPlayers; i++) {
    taken[i] = controllers[i];
    entries[i] = Element<game::ActionMapperEntry>(game::kMapperEntries, taken[i]);
  }
  for (int i = 0; i < game::kPlayers; i++) {
    game::ActionMapperEntry* entry = entries[i];
    if (entry->disabled == 1 ||
        (g.CallVirtual(entry->mapper.get(), kPressedSlot, kMenuStart) & 0xFF) == 0) {
      continue;
    }
    game::AssignController(0, controllers[i]);
    game::PlayMenuSound(g, kSoundStart);
    game::StartTransition(Pages(), kLeavePressStart, game::kNoPage, kPageLoadGameData);
    break;
  }
  Data()->unknown_36 = Data()->unknown_36 + 1;
  if (int32_t(uint32_t(Data()->unknown_36)) < kAttractTicks) {
    return;
  }
  Data()->choice = kChoiceAttract;
  game::StartTransition(Pages(), kLeaveFade, game::kNoPage, kPageLeave);
  SetUpAttractRace(g);
}

}  // namespace

// Splash::Run: r3 the transition's started word. Called from
// src/hooks/intro_movie.cpp's wrapper.
void hooks::NativeFrontEnd_SplashRun(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_8221EC18(ctx, base);
    return;
  }
  Guest g(ctx, base);
  RunSplash(g, At<u32_be>(ctx.r3.u32));
}

// TitleScreen::Update: r3 the dispatcher, r4 the screen (neither read).
// Called from src/hooks/title_screen.cpp's wrapper.
void hooks::NativeFrontEnd_TitleScreenUpdate(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_8221FC48(ctx, base);
    return;
  }
  Guest g(ctx, base);
  UpdatePressStart(g);
}
