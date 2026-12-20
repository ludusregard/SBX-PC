// The online mode's mode select (NetModeSelect): the
// battle (the session menus) or the time attack, with the sign-in and the
// multiplayer check first. UI movie 35; page 0 the menu, 2 leaving, 4 the
// battle's checks, 5 the time attack's, 6 and 7 the sign-in waits, 8 back to
// the title.

#include "game/network.h"
#include "game/online_mode.h"

#include "game/input.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/system_library.h"
#include "game/type2_screens.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "hooks/autosave.h"

namespace game {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using online_mode::Object;

namespace {

constexpr uint32_t kFadeInPasses = 0x82001BE4;   // Read-only.
constexpr uint32_t kFadeOutPasses = 0x82001BE8;  // Read-only.
constexpr uint32_t kUsersWithProfiles = 0x826B741C;  // A bit per player.
constexpr uint32_t kOnlineReturnFlag = 0x826AA830;
constexpr uint32_t kMultiplayerPrivilege = 254;  // Xbox Live: XPRIVILEGE_MULTIPLAYER_SESSIONS
constexpr uint32_t kMovie = ModeSelectWords::kMovie;

// The screen's messages.
struct ModeSelectMessage {
  static constexpr uint32_t kLeave = 4;
  static constexpr uint32_t kOpenBattle = 6;       // The online menu (the sessions).
  static constexpr uint32_t kOpenTimeAttack = 7;
  static constexpr uint32_t kOpenDialog12 = 18;   // The multiplayer refusal.
  static constexpr uint32_t kOpenDialog13 = 19;   // The sign-in question.
  static constexpr uint32_t kClose = 20;
};

// Its pages and transitions.
struct ModeSelectPage {
  static constexpr int32_t kMenu = 0;
  static constexpr int32_t kLeaving = 2;
  static constexpr int32_t kWaiting = 3;
  static constexpr int32_t kBattle = 4;
  static constexpr int32_t kTimeAttack = 5;
  static constexpr int32_t kSignIn = 6;
  static constexpr int32_t kSignInBattle = 7;
  static constexpr int32_t kBack = 8;
};
struct ModeSelectTransition {
  static constexpr int32_t kIntro = 0;
  static constexpr int32_t kShowCursor = 1;
  static constexpr int32_t kMoveCursor = 2;
  static constexpr int32_t kFadeOut = 3;
  static constexpr int32_t kFadeIn = 4;
};

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
ScreenPages* Pages() { return Object<ScreenPages>(ModeSelectWords::kPages); }
MenuCursor* Cursor() { return Object<MenuCursor>(ModeSelectWords::kCursor); }
ModeSelectState* State() { return Object<ModeSelectState>(ModeSelectWords::kState); }
UiMovie* Movie() { return online_mode::Movie(kMovie); }

// The menu player's profile is signed in, with a storage device.
bool SignedIn(Guest& g) {
  if (hooks::SaveGameDeviceState(g, 0u) == 0) {
    return false;
  }
  const uint32_t shift = Global(kPlayerEntryIndex) & 63;
  const uint32_t bit = shift < 32 ? 1u << shift : 0;
  return (bit & Global(kUsersWithProfiles)) != 0;
}

// Xbox Live: XUserCheckPrivilege (the game's wrapper, sub_8214DC90) of the
// menu player's multiplayer privilege.
uint32_t CheckMultiplayer(Guest& g) {
  return network::CheckPrivilege(g, Global(kPlayerEntryIndex), kMultiplayerPrivilege);
}

// Messages 39, 40 and 41 (the sign-in question's yes, no and cancel): the
// page the dialog's close shows.
void OnSignInYes() {
  State()->dialog_page = Cursor()->row == 0 ? ModeSelectPage::kSignInBattle : ModeSelectPage::kSignIn;
  State()->dialog_transition = kNoPage;
}
void OnSignInNo() {
  State()->dialog_page = ModeSelectPage::kMenu;
  State()->dialog_transition = kNoPage;
}

// Message 38 (a dialog closed): its page shown, the menu after the battle's
// refusal.
void OnDialogClosed() {
  if (State()->from_battle != 0 && Cursor()->row == 0) {
    State()->dialog_page = ModeSelectPage::kMenu;
    State()->dialog_transition = kNoPage;
  }
  online_mode::ShowPageAfter(Pages(), State()->dialog_page, State()->dialog_transition);
  State()->dialog_page = kNoPage;
  State()->dialog_transition = kNoPage;
  State()->from_battle = 0;
}

// Pages 6 and 7: the sign-in screen asked for, then 10 ticks after the
// player has signed in, the time attack's or battle's page (or the menu);
// 10 ticks without, back to the menu. Nothing counts while the pad reader is
// held.
void SignInWait(Guest& g, int32_t next_page) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  constexpr int32_t kTicks = 10;
  ModeSelectState* state = State();
  if (Global(kPadReadHolds) != 0 || Global(kPadReadHolds + 4) != 0) {
    state->sign_in_ticks = 0;
    return;
  }
  if (state->sign_in_shown == 0) {
    system_library::ShowSignIn(1u, 2u);  // Xbox Live: XShowSigninUI
    State()->sign_in_shown = 1;
    return;
  }
  const bool signed_in = SignedIn(g);
  const int32_t ticks = State()->sign_in_ticks;
  State()->sign_in_ticks = ticks + 1;
  if (ticks < kTicks) {
    return;
  }
  State()->sign_in_ticks = kTicks;
  if (signed_in) {
    online_mode::ShowPage(Pages(), State()->go_on_after_sign_in != 0 ? next_page : ModeSelectPage::kMenu);
    return;
  }
  if (State()->sign_in_shown == 0) {
    return;
  }
  State()->sign_in_shown = 0;
  online_mode::ShowPage(Pages(), ModeSelectPage::kMenu);
}

// Create (state 0): the pages, cursor and state made; open at once, or wait
// dormant.
void Create(Guest& g, FrontEndScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so callees' frames sit as they did.
  screen->movie_loaded = 0;
  ScreenPages* pages = At<ScreenPages>(AllocPages(g, sizeof(ScreenPages)));
  Global(ModeSelectWords::kPages) = AddressOf(pages);
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = kNoPage;
  pages->pending = kNoPage;
  pages->unknown_24 = 0;
  MenuCursor* cursor = At<MenuCursor>(AllocPages(g, sizeof(MenuCursor)));
  Global(ModeSelectWords::kCursor) = AddressOf(cursor);
  online_mode::ResetCursor(cursor, 1, 1);
  ModeSelectState* state = At<ModeSelectState>(AllocPages(g, sizeof(ModeSelectState)));
  Global(ModeSelectWords::kState) = AddressOf(state);
  state->intro_played = 0;
  state->back_to_title = 0;
  state->dialog_page = kNoPage;
  state->dialog_transition = kNoPage;
  state->closed_to_title = 0;
  state->sign_in_shown = 0;
  state->from_battle = 0;
  state->sign_in_ticks = 0;
  state->go_on_after_sign_in = 1;
  screen->unknown_9624 = 0;
  screen->unknown_9628 = 0;
  screen->unknown_9632 = 0;
  screen->machine.state = screen->open_at_start != 0 ? 1 : 9;
}

// Destroy (state 7): to the title (14) when asked, else by the interrupt's
// leave requests (14, 15); the three blocks freed.
void Destroy(Guest& g, FrontEndScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so callees' frames sit as they did.
  if (State()->back_to_title != 0) {
    screen->machine.state = 14;
  }
  if (screen->unknown_9624 == 1) {
    screen->machine.state = 14;
  } else if (screen->unknown_9632 == 1) {
    screen->machine.state = 15;
  }
  FreePages(g, Global(ModeSelectWords::kPages));
  FreePages(g, Global(ModeSelectWords::kCursor));
  FreePages(g, Global(ModeSelectWords::kState));
  Global(ModeSelectWords::kPages) = 0;
  Global(ModeSelectWords::kCursor) = 0;
  Global(ModeSelectWords::kState) = 0;
}

// WaitForMovie (state 2): once the movie is in, dormant (9) or starting (4).
void WaitForMovie(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0 && UiMoviesIsLoaded(kMovie)) {
    screen->movie_loaded = 1;
  }
  if (screen->movie_loaded != 0) {
    screen->machine.state = screen->open_at_start != 0 ? 9 : 4;
  }
}

// Open (state 9, message 5): the intro the first time, else the fade in,
// then the menu.
void Open(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0) {
    screen->machine.state = 1;
    return;
  }
  const int32_t transition =
      State()->intro_played != 0 ? ModeSelectTransition::kFadeIn : ModeSelectTransition::kIntro;
  StartTransition(Pages(), transition, 1, ModeSelectPage::kMenu);
  screen->machine.state = 4;
}

// Page 0: the menu. Accept: the battle (0) or the time attack (1, its
// session made); back: the fade out and the title.
void MenuPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  MenuCursorUpdate(g, Cursor());
  if (MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    PlayMenuSound(g, 0);
    if (Cursor()->row == 0) {
      Object<OnlineGarageStage>(OnlineModeWords::kGarageStage)->unknown_8 = 1;
      online_mode::ShowPage(Pages(), ModeSelectPage::kBattle);
    } else if (Cursor()->row == 1) {
      Object<OnlineGarageStage>(OnlineModeWords::kGarageStage)->unknown_8 = 1;
      OnlineMatchMake(g);
      online_mode::ShowPage(Pages(), ModeSelectPage::kTimeAttack);
    }
  } else if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(Pages(), ModeSelectTransition::kFadeOut, kNoPage, ModeSelectPage::kBack);
  }
  if (Cursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(Pages(), ModeSelectTransition::kMoveCursor, kNoPage, ModeSelectPage::kMenu);
  }
}

// Page 2: leaving for the screen picked (message 20 closes the movie).
void LeavePage(MessageDispatcher* dispatcher) {
  online_mode::ShowPage(Pages(), ModeSelectPage::kWaiting);
  QueueMessage(dispatcher, ModeSelectMessage::kClose);
}

// Page 4: the battle needs a signed-in profile (else the sign-in question)
// and the multiplayer privilege (else the refusal); with both, the fade out
// and leaving.
void BattlePage(Guest& g, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  uint32_t message;
  if (SignedIn(g)) {
    if (CheckMultiplayer(g) != 0) {
      StartTransition(Pages(), ModeSelectTransition::kFadeOut, kNoPage, ModeSelectPage::kLeaving);
      return;
    }
    State()->from_battle = 1;
    Global(Type12DialogWords::kDialog12Kind) = 10;
    message = ModeSelectMessage::kOpenDialog12;
  } else {
    Global(Type12DialogWords::kDialog13Kind) = 7;
    message = ModeSelectMessage::kOpenDialog13;
  }
  QueueMessage(dispatcher, message);
  online_mode::ShowPage(Pages(), ModeSelectPage::kWaiting);
}

// Page 5: the time attack needs a signed-in profile (else the sign-in
// question); the privilege is kept for it.
void TimeAttackPage(Guest& g, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  if (!SignedIn(g)) {
    Global(Type12DialogWords::kDialog13Kind) = 7;
    QueueMessage(dispatcher, ModeSelectMessage::kOpenDialog13);
    online_mode::ShowPage(Pages(), ModeSelectPage::kWaiting);
    return;
  }
  const uint32_t privilege = CheckMultiplayer(g);
  Object<OnlineMatch>(OnlineModeWords::kMatch)->privilege = privilege != 0 ? 1 : 0;
  StartTransition(Pages(), ModeSelectTransition::kFadeOut, kNoPage, ModeSelectPage::kLeaving);
}

// Page 8: back to the title.
void BackPage(MessageDispatcher* dispatcher) {
  State()->closed_to_title = 1;
  State()->back_to_title = 1;
  QueueMessage(dispatcher, ModeSelectMessage::kLeave);
}

// Close (state 5, message 20): the movie's animations ended, deleted when
// the mode asks.
void Close(Guest& g, FrontEndScreen* screen) {
  online_mode::CloseScreen(g, screen, kMovie);
}

// Closed (state 8, message 3): the title, or the battle's (6) or time
// attack's (7) screen opened; for other rows the word the original reads
// below its stack (`leftover`) is posted.
void Closed(FrontEndScreen* screen, MessageDispatcher* dispatcher, uint32_t leftover) {
  if (State()->closed_to_title != 0) {
    screen->machine.state = 14;
    return;
  }
  const uint32_t row = uint32_t(int32_t(Cursor()->row));
  uint32_t message = leftover;
  if (row <= 1) {
    message = row == 0 ? ModeSelectMessage::kOpenBattle : ModeSelectMessage::kOpenTimeAttack;
    Global(kOnlineReturnFlag) = 0;
    screen->machine.state = 9;
  }
  QueueMessage(dispatcher, message);
}

// Leave (message 4): the movie deleted and every screen told.
void Leave(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  online_mode::LeaveScreen(g, screen, kMovie, dispatcher, ModeSelectMessage::kLeave);
}

// SetUp: the movie's pose, the cursor, the texts and pictures.
void SetUp(Guest& g) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = Movie();
  ResetPose(g, movie);
  online_mode::ResetCursor(Cursor(), 1, 1);
  online_mode::SetText(g, movie, 4, 5, 298);
  online_mode::SetText(g, movie, 4, 6, 299);
  online_mode::SetText(g, movie, 1, 0, 936);
  online_mode::ScrollText(g, movie, 1, 0);
  online_mode::SetNodeTexture(g, movie, 0, 4, 0);
  online_mode::SetNodeTexture(g, movie, 0, 5, 0);
  online_mode::SetNodeTexture(g, movie, 0, 6, 1);
  online_mode::SetNodeTexture(g, movie, 0, 7, 1);
  online_mode::HideNode(g, movie, 0, 2);
  online_mode::HideNode(g, movie, 0, 10);
  State()->intro_played = 1;
  State()->back_to_title = 0;
  State()->go_on_after_sign_in = 1;
}

// Start (state 4): set up, then the intro and the menu.
void Start(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  SetUp(g);
  State()->sign_in_ticks = 0;
  ScreenPages* pages = Pages();
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = kNoPage;
  pages->pending = kNoPage;
  pages->unknown_24 = 0;
  StartTransition(Pages(), ModeSelectTransition::kIntro, 1, ModeSelectPage::kMenu);
}

// SetCursorY: the cursor's y (scene 4's root).
void ModeSelectSetCursorY(uint32_t y) {
  const float value = float(double(y));
  UiMovieFindNode(Movie(), 4, 0)->y = value;
}

// Transition 0: the intro's animations and the fade in; then the cursor's
// loop.
bool Intro(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayNamed(g, movie, 48);
    PlayNamed(g, movie, 46);
    LoopLastStarted(g, movie);
    ScreenFadesFadeIn(int32_t(*At<i32_be>(kFadeInPasses)), 0, 0, 0, 0);
    *started = 1;
  }
  const bool idle = online_mode::RunUiMovie(g, movie) == 0;
  if (!online_mode::FadesDone() || !idle) {
    return false;
  }
  online_mode::PlayLooping(g, movie, 43);
  online_mode::ResetCursor(Cursor(), 1, 1);
  return true;
}

// Transition 4: the fade in.
bool FadeIn(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = Movie();
  if (*started == 0) {
    ScreenFadesFadeIn(int32_t(*At<i32_be>(kFadeInPasses)), 0, 0, 0, 0);
    *started = 1;
  }
  const bool done = online_mode::FadesDone();
  online_mode::RunUiMovie(g, movie);
  if (done) {
    online_mode::ResetCursor(Cursor(), 1, 1);
  }
  return done;
}

// Transition 3: the fade out.
bool FadeOut(Guest& g, u32_be* started) {
  return online_mode::FadeOutStep(g, started, kMovie, *At<i32_be>(kFadeOutPasses));
}

// Transition 1: the cursor's row highlight.
bool ShowCursor(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = Movie();
  if (*started == 0) {
    online_mode::PlayLooping(g, movie, Cursor()->row + 5);
    *started = 1;
  }
  online_mode::RunUiMovie(g, movie);
  return true;
}

// Transition 2: the cursor moved: the highlights, the cursor's slide (or its
// jump at a wrap) and the row's help text.
bool MoveCursor(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 144);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t previous = Cursor()->previous_row;
    const int32_t row = Cursor()->row;
    UiMovieFinishNamed(g, movie, previous + 5);
    UiMovieFinishNamed(g, movie, row + 5);
    online_mode::PlayLooping(g, movie, row + 5);
    UiMovieFinishNamed(g, movie, 15);
    UiMovieFinishNamed(g, movie, 16);
    const int32_t moved = Cursor()->moved;
    if (moved == -1) {
      if (previous == 0 && row == 1) {
        ModeSelectSetCursorY(20);
      } else {
        PlayNamed(g, movie, 15);
      }
    } else if (moved == 1) {
      if (previous == 1 && row == 0) {
        ModeSelectSetCursorY(0);
      } else {
        PlayNamed(g, movie, 16);
      }
    }
    online_mode::SetText(g, movie, 1, 0, uint32_t(row + 936));
    online_mode::ScrollText(g, movie, 1, 0);
    *started = 1;
  }
  online_mode::RunUiMovie(g, movie);
  return true;
}

// Tick (state 5, message 0): the running transition, else the movie.
void Tick(Guest& g) {
  guest::StackFrame frame(g.ctx, 160);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = Movie();
  const bool stepped = RunPagesStep(ModeSelectWords::kPages, [&](int32_t step, u32_be* started) {
    switch (step) {
      case ModeSelectTransition::kIntro:
        return Intro(g, started);
      case ModeSelectTransition::kShowCursor:
        return ShowCursor(g, started);
      case ModeSelectTransition::kMoveCursor:
        return MoveCursor(g, started);
      case ModeSelectTransition::kFadeOut:
        return FadeOut(g, started);
      default:
        return FadeIn(g, started);
    }
  });
  if (!stepped) {
    online_mode::RunUiMovie(g, movie);
  }
}

// PageInput (state 5, message 1): the page's input.
void PageInput(Guest& g, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 160);  // The original's, so callees' frames sit as they did.
  switch (Pages()->page) {
    case ModeSelectPage::kMenu:
      MenuPage(g);
      break;
    case ModeSelectPage::kLeaving:
      LeavePage(dispatcher);
      break;
    case ModeSelectPage::kBattle:
      BattlePage(g, dispatcher);
      break;
    case ModeSelectPage::kTimeAttack:
      TimeAttackPage(g, dispatcher);
      break;
    case ModeSelectPage::kSignIn:
      SignInWait(g, ModeSelectPage::kTimeAttack);
      break;
    case ModeSelectPage::kSignInBattle:
      SignInWait(g, ModeSelectPage::kBattle);
      break;
    case ModeSelectPage::kBack:
      BackPage(dispatcher);
      break;
  }
}

constexpr uint32_t kInitFrame = 1232;
constexpr Transition kTransitions[] = {
    {0, 1, 0x82279888, 0},   // Create
    {1, 1, 0x82279568, 2},   // OpenMovie
    {2, 1, 0x82279A48, 0},   // WaitForMovie
    {4, 1, 0x8227A7F0, 5},   // Start
    {5, 1, 0x8227A738, 0},   // PageInput
    {5, 0, 0x8227A9D8, 0},   // Tick
    {5, 39, 0x82279470, 0},  // OnSignInYes
    {5, 40, 0x822794A8, 0},  // OnSignInNo
    {5, 41, 0x822794A8, 0},
    {5, 38, 0x822794C8, 0},  // OnDialogClosed
    {5, 20, 0x82279C98, 8},  // Close
    {8, 3, 0x82279D00, 0},   // Closed
    {9, 5, 0x82279AB8, 0},   // Open
    {5, 4, 0x82279DB0, 0},   // Leave
    {9, 4, 0x82279DB0, 0},
    {10, 4, 0x82279DB0, 0},
    {7, 4, 0x822799A8, 6},   // Destroy
};
constexpr FunctorSlots kSlots[] = {{612, 644},  {388, 932},  {196, 740},  {516, 1060}, {260, 804},
                                   {452, 996},  {324, 868},  {580, 1124}, {132, 676},  {164, 708},
                                   {228, 772},  {292, 836},  {356, 900},  {420, 964},  {484, 1028},
                                   {548, 1092}, {100, 1156}};

}  // namespace

// NetModeSelect::InitStates (sub_8227AB70)
void ModeSelectInitStates(Guest& g, FrontEndScreen* screen) {
  AddTransitionsOnFrame(g, screen, kTransitions, kSlots, kInitFrame);
}

}  // namespace game

using game::FrontEndScreen;
using game::MessageDispatcher;
using guest::At;
using guest::u32_be;

namespace {
FrontEndScreen* ScreenAt(uint32_t address) { return At<FrontEndScreen>(address); }
MessageDispatcher* DispatcherAt(uint32_t address) { return At<MessageDispatcher>(address); }
}  // namespace

// The handlers: r3 the screen, r4 the dispatcher.
extern "C" GUEST_FUNC(sub_82279470) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279470)
  game::OnSignInYes();
}

extern "C" GUEST_FUNC(sub_822794A8) {
  SBX_ONLINE_MODE_FALLBACK(sub_822794A8)
  game::OnSignInNo();
}

extern "C" GUEST_FUNC(sub_822794C8) {
  SBX_ONLINE_MODE_FALLBACK(sub_822794C8)
  game::OnDialogClosed();
}

// OpenMovie (state 1): UiMovies::Open of the screen's movie; its r3 returned.
extern "C" GUEST_FUNC(sub_82279568) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279568)
  ctx.r3.u64 = game::UiMoviesOpen(g, game::ModeSelectWords::kMovie, game::ModeSelectWords::kAsset);
}

// The pages' inputs: r3 the dispatcher, r4 the screen.
extern "C" GUEST_FUNC(sub_82279578) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279578)
  game::SignInWait(g, 5);
}

extern "C" GUEST_FUNC(sub_82279700) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279700)
  game::SignInWait(g, 4);
}

extern "C" GUEST_FUNC(sub_82279888) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279888)
  game::Create(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822799A8) {
  SBX_ONLINE_MODE_FALLBACK(sub_822799A8)
  game::Destroy(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82279A48) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279A48)
  game::WaitForMovie(ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82279AB8) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279AB8)
  game::Open(ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82279B48) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279B48)
  game::MenuPage(g);
}

extern "C" GUEST_FUNC(sub_82279C98) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279C98)
  game::Close(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82279D00) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279D00)
  const uint32_t leftover = *At<u32_be>(ctx.r1.u32 - 16);
  game::Closed(ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32), leftover);
}

extern "C" GUEST_FUNC(sub_82279DB0) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279DB0)
  game::Leave(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82279E60) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279E60)
  game::LeavePage(DispatcherAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82279EE0) {
  SBX_ONLINE_MODE_FALLBACK(sub_82279EE0)
  game::BattlePage(g, DispatcherAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227A028) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227A028)
  game::TimeAttackPage(g, DispatcherAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227A168) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227A168)
  game::BackPage(DispatcherAt(ctx.r3.u32));
}

// SetUp (from Start).
extern "C" GUEST_FUNC(sub_8227A1D0) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227A1D0)
  game::SetUp(g);
}

// The transitions: r3 the pages' started word; r3 returned, 1 once done.
#define SBX_MODE_SELECT_STEP(name, step)                              \
  extern "C" GUEST_FUNC(name) {                                       \
    SBX_ONLINE_MODE_FALLBACK(name)                                    \
    ctx.r3.u64 = game::step(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;       \
  }

SBX_MODE_SELECT_STEP(sub_8227A340, Intro)
SBX_MODE_SELECT_STEP(sub_8227A498, FadeIn)
SBX_MODE_SELECT_STEP(sub_8227A578, FadeOut)
SBX_MODE_SELECT_STEP(sub_8227A628, ShowCursor)
SBX_MODE_SELECT_STEP(sub_8227A870, MoveCursor)

// SetCursorY: r3 the y.
extern "C" GUEST_FUNC(sub_8227A6C8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227A6C8)
  game::ModeSelectSetCursorY(ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8227A738) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227A738)
  game::PageInput(g, DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227A7F0) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227A7F0)
  game::Start(g);
}

extern "C" GUEST_FUNC(sub_8227A9D8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227A9D8)
  game::Tick(g);
}

extern "C" GUEST_FUNC(sub_8227AB70) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227AB70)
  game::ModeSelectInitStates(g, ScreenAt(ctx.r3.u32));
}
