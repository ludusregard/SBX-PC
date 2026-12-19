// The user info screen: the player's record, opened from the type 2 mode's
// hub (--native_front_end, defined in title_screen.cpp). UI movie 10.

#include "game/front_end_screens.h"

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/units.h"

#include <algorithm>

SBX_SETTING_DECLARE(bool, native_front_end);

namespace {

using game::MenuCursor;
using game::ScreenMessage;
using game::ScreenPages;
using game::UiMovie;
using game::UserInfoData;
using game::FrontEndScreen;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

bool On() { return SBX_GET(native_front_end); }

constexpr uint32_t kMovieAsset = 22551;
constexpr uint32_t kBackSound = 2;
constexpr uint32_t kOpenButton = 164;  // The hub's button that opens the screen.
constexpr uint32_t kMaxHours = 9999;

// The machine's states.
constexpr uint32_t kStateOpenMovie = 1;
constexpr uint32_t kStateOpening = 4;
constexpr uint32_t kStateClosing = 7;
constexpr uint32_t kStateHidden = 9;

// The screen's transitions and pages.
constexpr int32_t kTransitionOpening = 0;
constexpr int32_t kTransitionClosing = 1;
constexpr int32_t kPageMenu = 0;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
ScreenPages* Pages() { return At<ScreenPages>(Global(game::kUserInfoPages)); }
MenuCursor* Menu() { return At<MenuCursor>(Global(game::kUserInfoMenu)); }
UserInfoData* Data() { return At<UserInfoData>(Global(game::kUserInfoData)); }
UiMovie* Movie() { return game::FindMovie(game::kUserInfoMovie); }

// UserInfo::SetPlayTimeText: the play time added up to now, shown.
void SetPlayTimeText(Guest& g) {
  UiMovie* movie = Movie();
  UserInfoData* data = Data();
  game::SaveData* save = game::SaveDataOf(0);
  // The sum made on the original's frame, then copied as it copies it.
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t sum = g.Call(sub_82110928, frame.Local(80), &save->stats);  // PlayTime::Add
  data->play_time = *At<game::PlayTime>(sum);
  const uint32_t hours = std::min<uint32_t>(data->play_time.hours, kMaxHours);
  game::SetMovieText(g, movie, 23, 530, hours, data->play_time.minutes, data->play_time.seconds);
}

// UserInfo::SetTexts: the labels and the record's numbers.
void SetTexts(Guest& g) {
  UiMovie* movie = Movie();
  static constexpr uint32_t kLabelNodes[] = {3, 4, 5, 6, 7, 13, 14, 15, 16, 17, 18};
  for (uint32_t i = 0; i < 11; i++) {
    game::SetMovieText(g, movie, kLabelNodes[i], 284 + i);
  }
  game::SetMovieText(g, movie, 25, 442);
  game::SetMovieText(g, movie, 26, 442);
  game::SetMovieText(g, movie, 27, 447);
  game::SetMovieText(g, movie, 28, 436);
  constexpr uint32_t kNumber = 8;  // The string of a plain number.
  game::SetMovieText(g, movie, 8, kNumber, Data()->counts[0]);
  game::SetMovieText(g, movie, 9, kNumber, Data()->counts[1]);
  game::SetMovieText(g, movie, 10, kNumber, Data()->counts[2]);
  game::SetMovieText(g, movie, 11, 454, game::FloatArgument(Data()->ratio));
  game::SetMovieText(g, movie, 12, kNumber, Data()->count_24);
  // Max and average battle speed, then the total mileage (km): mph and
  // miles with units = imperial.
  game::SetMovieText(g, movie, 19, 453, game::FloatArgument(float(units::ShownSpeed(double(Data()->distances[0])))));
  game::SetMovieText(g, movie, 20, 453, game::FloatArgument(float(units::ShownSpeed(double(Data()->distances[1])))));
  game::SetMovieText(g, movie, 21, kNumber, uint32_t(units::ShownDistance(double(int32_t(uint32_t(Data()->count_36))))));
  game::SetMovieNumber(g, movie, 22, Data()->number_40);
  const UserInfoData* data = Data();
  const uint32_t hours = std::min<uint32_t>(data->play_time.hours, kMaxHours);
  game::SetMovieText(g, movie, 23, 530, hours, data->play_time.minutes, data->play_time.seconds);
  game::SetMovieText(g, movie, 24, 445, Data()->pair[0], Data()->pair[1]);
}

// UserInfo::Opening (transition 0): the texts set and the opening played.
// True once it has ended.
bool Opening(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    SetTexts(g);
    game::PlayMovie(g, movie, 0);
    *started = 1;
  }
  return game::RunMovie(g, movie) == 0;
}

// UserInfo::Closing (transition 1): once the closing has played the screen
// hides (state 9 on the next tick).
bool Closing(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    game::PlayMovie(g, movie, 1);
    *started = 1;
  }
  const bool done = game::RunMovie(g, movie) == 0;
  if (done) {
    Data()->next_state = kStateHidden;
  }
  return done;
}

// UserInfo::MenuPage (page 0, every draw): back, or the hub's button again,
// closes it.
void MenuPage(Guest& g, game::MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 112);  // The original's.
  g.Call(sub_82184468, Menu());  // MenuCursor::Update
  SetPlayTimeText(g);
  if (g.Call(sub_821843C8, Menu(), uint32_t(game::kMenuCancel)) == 0 &&  // MenuCursor::Pressed
      g.Call(sub_821843C8, Menu(), kOpenButton) == 0) {
    return;
  }
  game::StartTransition(Pages(), kTransitionClosing, game::kNoPage, kPageMenu);
  game::QueueMessage(dispatcher, ScreenMessage::kBackToHub);
  game::PlayMenuSound(g, kBackSound);
}

// UserInfo::Create (state 0): its three blocks.
void Create(Guest& g, FrontEndScreen* screen) {
  screen->movie_loaded = 0;
  Global(game::kUserInfoPages) = game::AllocPages(g, sizeof(ScreenPages));
  ScreenPages* pages = Pages();
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = game::kNoPage;
  pages->pending = game::kNoPage;
  Global(game::kUserInfoMenu) = game::AllocPages(g, sizeof(MenuCursor));
  MenuCursor* menu = Menu();
  menu->first_row = 0;
  menu->wraps = 0;
  menu->row = 0;
  menu->previous_row = 0;
  menu->last_row = 7;
  menu->moved = 0;
  menu->wrapped = 0;
  menu->unknown_48 = 0;
  menu->unknown_52 = 0;
  menu->side = 0;
  menu->player = 0;
  menu->up_down_locked = 0;
  menu->left_right_step_rows = 0;
  menu->shoulders_step_rows = 0;
  Global(game::kUserInfoData) = game::AllocPages(g, sizeof(UserInfoData));
  UserInfoData* data = Data();
  data->loaded = 0;
  data->next_state = UserInfoData::kNoState;
  screen->machine.state = screen->open_at_start != 0 ? kStateOpenMovie : kStateHidden;
}

// UserInfo::WaitForLoad (state 2): hidden once the movie has loaded.
void WaitForLoad(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0) {
    if (game::MovieLoaded(game::kUserInfoMovie)) {
      screen->movie_loaded = 1;
    }
    return;
  }
  Data()->loaded = 1;
  screen->machine.state = kStateHidden;
}

// UserInfo::Reenter (state 9, message 27): shown again, or the movie opened
// first.
void Reenter(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0) {
    screen->machine.state = kStateOpenMovie;
    return;
  }
  ScreenPages* pages = Pages();
  const int32_t page = pages->page;
  if (page != 0) {
    pages->unknown_8 = page;
  }
  pages->pending = kTransitionOpening;
  pages->pending_after = game::kNoPage;
  pages->next = kPageMenu;
  pages->page = game::kNoPage;
  screen->machine.state = kStateOpening;
}

// UserInfo::Close (message 4): the movie deleted.
void Close(Guest& g, FrontEndScreen* screen, game::MessageDispatcher* dispatcher) {
  screen->machine.state = kStateClosing;
  game::FinishMovie(g, Movie());
  game::DeleteMovie(g, game::kUserInfoMovie);
  game::QueueMessage(dispatcher, ScreenMessage::kClose);
}

// UserInfo::Destroy (state 7, message 4)
void Destroy(Guest& g) {
  game::FreePages(g, Global(game::kUserInfoPages));
  game::FreePages(g, Global(game::kUserInfoMenu));
  game::FreePages(g, Global(game::kUserInfoData));
  Global(game::kUserInfoPages) = 0;
  Global(game::kUserInfoMenu) = 0;
  Global(game::kUserInfoData) = 0;
}

// UserInfo::UpdatePage (state 5, every draw): the page shown.
void UpdatePage(Guest& g, game::MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, as SetPlayTimeText sums on its own.
  // Page 1 (while closing) does nothing.
  if (Pages()->page == kPageMenu) {
    MenuPage(g, dispatcher);
  }
}

// UserInfo::Update (state 5, every tick): the running transition, else the
// movie; then the state a transition asked for.
void Update(Guest& g, FrontEndScreen* screen) {
  UiMovie* movie = Movie();
  ScreenPages* pages = Pages();
  const int32_t transition = pages->pending;
  if (transition == game::kNoPage) {
    game::RunMovie(g, movie);
  } else if (transition < 0) {
    game::FinishTransition(pages);
  } else {
    const bool done = transition == kTransitionOpening ? Opening(g, &pages->unknown_24)
                                                       : Closing(g, &pages->unknown_24);
    if (done) {
      game::FinishTransition(Pages());
    }
  }
  UserInfoData* data = Data();
  if (data->next_state != UserInfoData::kNoState) {
    screen->machine.state = uint32_t(data->next_state);
    Data()->next_state = UserInfoData::kNoState;
  }
}

constexpr uint32_t kCreate = 0x82208840;
constexpr uint32_t kOpenMovie = 0x82208830;
constexpr uint32_t kWaitForLoad = 0x82208E18;
constexpr uint32_t kUpdatePage = 0x82209008;
constexpr uint32_t kUpdate = 0x82209068;
constexpr uint32_t kReenter = 0x82208950;
constexpr uint32_t kClose = 0x822089A8;
constexpr uint32_t kDestroy = 0x822087C8;
constexpr uint32_t kScreenWait = 0x82274630;  // ScreenMachine::Wait
constexpr uint32_t kDoNothing = game::Transition::kDoNothing;

constexpr game::Transition kTransitions[] = {
    {0, ScreenMessage::kDraw, kCreate, 0},
    {kStateOpenMovie, ScreenMessage::kDraw, kOpenMovie, 2},
    {2, ScreenMessage::kDraw, kWaitForLoad, 0},
    {kStateOpening, ScreenMessage::kDraw, kDoNothing, 5},
    {5, ScreenMessage::kDraw, kUpdatePage, 0},
    {5, ScreenMessage::kTick, kUpdate, 0},
    {5, ScreenMessage::kLeave, kDoNothing, 8},
    {8, ScreenMessage::kWaitDone, kScreenWait, 0},
    {kStateHidden, ScreenMessage::kOpenUserInfo, kReenter, 0},
    {5, ScreenMessage::kClose, kClose, 0},
    {kStateHidden, ScreenMessage::kClose, kClose, 0},
    {kStateClosing, ScreenMessage::kClose, kDestroy, 6},
};

}  // namespace

// UserInfo::InitStates
void game::InitUserInfoScreen(Guest& g, FrontEndScreen* screen) {
  // 912-byte frame; where each functor is built and copied.
  static constexpr FunctorSlots kSlots[] = {{452, 484}, {164, 548}, {420, 804}, {228, 612}, {356, 740}, {292, 676}, {132, 516}, {196, 580}, {260, 644}, {324, 708}, {388, 772}, {100, 836}};
  AddTransitionsOnFrame(g, screen, kTransitions, kSlots, 912);
}

#define SBX_USER_INFO_FALLBACK(name) \
  REX_FUNC_PROLOGUE();               \
  if (!On()) {                       \
    __imp__##name(ctx, base);        \
    return;                          \
  }                                  \
  Guest g(ctx, base);

// UserInfo::Destroy
extern "C" REX_FUNC(sub_822087C8) {
  SBX_USER_INFO_FALLBACK(sub_822087C8)
  Destroy(g);
}

// UserInfo::OpenMovie
extern "C" REX_FUNC(sub_82208830) {
  SBX_USER_INFO_FALLBACK(sub_82208830)
  ctx.r3.u64 = g.Call(sub_8211E9C8, game::kUserInfoMovie, kMovieAsset);  // UiMovies::Open
}

// UserInfo::Create
extern "C" REX_FUNC(sub_82208840) {
  SBX_USER_INFO_FALLBACK(sub_82208840)
  Create(g, At<FrontEndScreen>(ctx.r3.u32));
}

// UserInfo::Reenter
extern "C" REX_FUNC(sub_82208950) {
  SBX_USER_INFO_FALLBACK(sub_82208950)
  Reenter(At<FrontEndScreen>(ctx.r3.u32));
}

// UserInfo::Close
extern "C" REX_FUNC(sub_822089A8) {
  SBX_USER_INFO_FALLBACK(sub_822089A8)
  Close(g, At<FrontEndScreen>(ctx.r3.u32), At<game::MessageDispatcher>(ctx.r4.u32));
}

// UserInfo::Closing
extern "C" REX_FUNC(sub_82208A50) {
  SBX_USER_INFO_FALLBACK(sub_82208A50)
  ctx.r3.u64 = Closing(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// UserInfo::SetTexts
extern "C" REX_FUNC(sub_82208AF8) {
  SBX_USER_INFO_FALLBACK(sub_82208AF8)
  SetTexts(g);
}

// UserInfo::SetPlayTimeText
extern "C" REX_FUNC(sub_82208D68) {
  SBX_USER_INFO_FALLBACK(sub_82208D68)
  SetPlayTimeText(g);
}

// UserInfo::WaitForLoad
extern "C" REX_FUNC(sub_82208E18) {
  SBX_USER_INFO_FALLBACK(sub_82208E18)
  WaitForLoad(At<FrontEndScreen>(ctx.r3.u32));
}

// UserInfo::MenuPage
extern "C" REX_FUNC(sub_82208E80) {
  SBX_USER_INFO_FALLBACK(sub_82208E80)
  MenuPage(g, At<game::MessageDispatcher>(ctx.r3.u32));
}

// UserInfo::Opening
extern "C" REX_FUNC(sub_82208F70) {
  SBX_USER_INFO_FALLBACK(sub_82208F70)
  ctx.r3.u64 = Opening(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// UserInfo::UpdatePage
extern "C" REX_FUNC(sub_82209008) {
  SBX_USER_INFO_FALLBACK(sub_82209008)
  UpdatePage(g, At<game::MessageDispatcher>(ctx.r4.u32));
}

// UserInfo::Update
extern "C" REX_FUNC(sub_82209068) {
  SBX_USER_INFO_FALLBACK(sub_82209068)
  Update(g, At<FrontEndScreen>(ctx.r3.u32));
}

// UserInfo::InitStates
extern "C" REX_FUNC(sub_822091B0) {
  SBX_USER_INFO_FALLBACK(sub_822091B0)
  game::InitUserInfoScreen(g, At<FrontEndScreen>(ctx.r3.u32));
}
