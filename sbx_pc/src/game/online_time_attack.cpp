// The online time attack's course select (NetTaCourse):
// the course list (eight rows, six shown), the toggle picking the course
// ids' set, the shoulders' setting (0 to 2) and the question before the race
// (Type12Dialog13 kind 3). UI movie 37; page 0 the list, 2 waiting for the
// question, 3 leaving.

#include "game/online_mode.h"

#include "game/input.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/race_states.h"
#include "game/save_data.h"
#include "game/type2_screens.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"

namespace game {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::StackFrame;
using online_mode::Object;

namespace {

constexpr uint32_t kFadeInPasses = 0x82001BE4;   // Read-only.
constexpr uint32_t kFadeOutPasses = 0x82001BE8;  // Read-only.
constexpr uint32_t kMovie = TimeAttackWords::kMovie;
constexpr uint32_t kLoadedMovie = 33;  // The movie WaitForMovie waits for.
constexpr uint32_t kRows = 8;
constexpr uint32_t kRowsShown = 6;

struct TimeAttackMessage {
  static constexpr uint32_t kLeave = 4;
  static constexpr uint32_t kBackToModeSelect = 9;
  static constexpr uint32_t kAskQuestion = 19;  // Type12Dialog13's open.
  static constexpr uint32_t kClose = 25;
};

struct TimeAttackPage {
  static constexpr int32_t kList = 0;
  static constexpr int32_t kWaiting = 2;
  static constexpr int32_t kLeaving = 3;
};
struct TimeAttackTransition {
  static constexpr int32_t kIntro = 0;
  static constexpr int32_t kShowCursor = 1;
  static constexpr int32_t kMoveCursor = 2;
  static constexpr int32_t kFadeOut = 3;
  static constexpr int32_t kNone = 4;
  static constexpr int32_t kShowVariant = 5;
  static constexpr int32_t kShowSetting = 6;
};

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
ScreenPages* Pages() { return Object<ScreenPages>(TimeAttackWords::kPages); }
MenuCursor* Cursor() { return Object<MenuCursor>(TimeAttackWords::kCursor); }
TimeAttackState* State() { return Object<TimeAttackState>(TimeAttackWords::kState); }
UiMovie* Movie() { return online_mode::Movie(kMovie); }
MoviePicture* PictureAt(UiMovie* movie, int32_t scene, int32_t node) {
  return reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, scene, node));
}

// The course ids by row: with the toggle set, else clear.
constexpr uint32_t kCourseIds[2][kRows] = {{8, 9, 10, 11, 12, 13, 15, 14},
                                           {1, 2, 16, 3, 4, 5, 7, 6}};

// The dialog's answers (39 yes, 40 no): kept for the race and in the save's
// options; the dialog's close shows the leaving page.
void OnAnswer(uint32_t yes) {
  State()->dialog_yes = yes;
  State()->dialog_page = TimeAttackPage::kLeaving;
  State()->dialog_transition = TimeAttackTransition::kFadeOut;
  State()->answered = 1;
  SaveDataOf(0)->options.unknown_0[5] = uint32_t(State()->dialog_yes);
}

// Message 41 (cancelled): back to the list.
void OnCancelled() {
  State()->dialog_page = TimeAttackPage::kList;
  State()->dialog_transition = kNoPage;
}

// Message 38 (the dialog closed): its page shown.
void OnDialogClosed() {
  online_mode::ShowPageAfter(Pages(), State()->dialog_page, State()->dialog_transition);
  State()->dialog_page = kNoPage;
  State()->dialog_transition = kNoPage;
}

// The shoulders this tick: -1 the left (pressed), 1 the right, 0 none.
int32_t ShoulderStep(Guest& g, MenuCursor* cursor) {
  constexpr uint32_t kPressedSlot = 10;
  StackFrame frame(g.ctx, 112);
  const uint32_t index = *guest::Element<u32_be>(kPlayerControllers, cursor->player);
  ActionMapperEntry* entry = guest::Element<ActionMapperEntry>(kMapperEntries, index);
  if (entry->disabled != 1 &&
      (g.CallVirtual(entry->mapper.get(), kPressedSlot, uint32_t(kMenuLeftShoulder)) & 0xFF) != 0) {
    return -1;
  }
  if (entry->disabled != 1 &&
      (g.CallVirtual(entry->mapper.get(), kPressedSlot, uint32_t(kMenuRightShoulder)) & 0xFF) != 0) {
    return 1;
  }
  return 0;
}

// Create (state 0): the state, pages and cursor; open at once, or dormant.
void Create(Guest& g, FrontEndScreen* screen) {
  StackFrame frame(g.ctx, 128);
  screen->movie_loaded = 0;
  Global(TimeAttackWords::kState) = AllocPages(g, sizeof(TimeAttackState));
  TimeAttackState* state = State();
  state->shown = 0;
  state->leaving = 0;
  state->variant = 0;
  state->dialog_yes = 1;
  state->answered = 0;
  state->setting = 0;
  state->course = 0;
  state->first_row = 0;
  state->scroll = 0;
  state->dialog_page = kNoPage;
  state->dialog_transition = kNoPage;
  Global(TimeAttackWords::kPages) = AllocPages(g, sizeof(ScreenPages));
  ScreenPages* pages = Pages();
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = kNoPage;
  pages->pending = kNoPage;
  pages->unknown_24 = 0;
  Global(TimeAttackWords::kCursor) = AllocPages(g, sizeof(MenuCursor));
  online_mode::ResetCursor(Cursor(), kRows - 1, 1);
  screen->unknown_9624 = 0;
  screen->unknown_9628 = 0;
  screen->unknown_9632 = 0;
  screen->machine.state = screen->open_at_start != 0 ? 1 : 9;
}

// Destroy (state 7): to the title (14) when asked, else by the interrupt's
// leave requests (14, 15); the blocks freed.
void Destroy(Guest& g, FrontEndScreen* screen) {
  StackFrame frame(g.ctx, 128);
  if (State()->leaving != 0) {
    screen->machine.state = 14;
  }
  if (screen->unknown_9624 == 1) {
    screen->machine.state = 14;
  } else if (screen->unknown_9632 == 1) {
    screen->machine.state = 15;
  }
  FreePages(g, Global(TimeAttackWords::kPages));
  FreePages(g, Global(TimeAttackWords::kCursor));
  FreePages(g, Global(TimeAttackWords::kState));
  Global(TimeAttackWords::kPages) = 0;
  Global(TimeAttackWords::kCursor) = 0;
  Global(TimeAttackWords::kState) = 0;
}

// WaitForMovie (state 2): its ticks counted; dormant (9) or starting (4) once
// the movie is in.
void WaitForMovie(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0 && UiMoviesIsLoaded(kLoadedMovie)) {
    screen->movie_loaded = 1;
  }
  Global(TimeAttackWords::kWaitTicks) = Global(TimeAttackWords::kWaitTicks) + 1;
  if (screen->movie_loaded != 0) {
    screen->machine.state = screen->open_at_start != 0 ? 9 : 4;
  }
}

// Open (state 9, message 11): the intro, or once shown the fade in.
void Open(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0) {
    screen->machine.state = 1;
    return;
  }
  StartTransition(Pages(), State()->shown != 0 ? int32_t(TimeAttackTransition::kNone) : TimeAttackTransition::kIntro,
                  1, TimeAttackPage::kList);
  screen->machine.state = 4;
}

// Close (state 5, message 25): the movie's animations ended, deleted when
// the mode asks.
void Close(Guest& g, FrontEndScreen* screen) {
  online_mode::CloseScreen(g, screen, kMovie);
}

// Closed (state 8, message 3): after the question, the race's picks kept
// for the mode (11, the race); else back to the mode select.
void Closed(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 112);
  TimeAttackState* state = State();
  if (state->answered == 0) {
    Object<OnlineMatch>(OnlineModeWords::kMatch)->next_request = 1;
    QueueMessage(dispatcher, TimeAttackMessage::kBackToModeSelect);
    screen->machine.state = 9;
    return;
  }
  Global(OnlineModeWords::kTimeAttackSetting) = uint32_t(state->setting);
  Global(OnlineModeWords::kTimeAttackAnswer) = uint32_t(state->dialog_yes);
  Global(OnlineModeWords::kTimeAttackVariant) = uint32_t(state->variant);
  TimeAttackSetCourse(uint32_t(Cursor()->row), state->variant);
  const uint32_t row = uint32_t(Cursor()->row);
  if (row < kRows) {
    Global(OnlineModeWords::kTimeAttackCourse) = row;
  }
  State()->course = Cursor()->row;
  screen->machine.state = 11;
}

// Leave (message 4): the movie deleted and every screen told.
void Leave(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  online_mode::LeaveScreen(g, screen, kMovie, dispatcher, TimeAttackMessage::kLeave);
}

// Page 0: the list. Accept asks the question (Type12Dialog13 kind 3); back
// fades out to the mode select; a move, the toggle (left or right) and the
// shoulders' setting (wrapping 0 to 2) each start their transition.
void ListPage(Guest& g, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 144);
  MenuCursorUpdate(g, Cursor());
  if (MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    PlayMenuSound(g, 0);
    Global(Type12DialogWords::kDialog13Kind) = 3;
    online_mode::ShowPage(Pages(), TimeAttackPage::kWaiting);
    QueueMessage(dispatcher, TimeAttackMessage::kAskQuestion);
  } else if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(Pages(), TimeAttackTransition::kFadeOut, kNoPage, TimeAttackPage::kLeaving);
  }
  if (Cursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(Pages(), TimeAttackTransition::kMoveCursor, kNoPage, TimeAttackPage::kList);
  }
  if (Cursor()->side != 0) {
    PlayMenuSound(g, 4);
    State()->variant = State()->variant == 0 ? 1 : 0;
    StartTransition(Pages(), TimeAttackTransition::kShowVariant, kNoPage, TimeAttackPage::kList);
  }
  if (ShoulderStep(g, Cursor()) == 0) {
    return;
  }
  PlayMenuSound(g, 4);
  int32_t setting;
  if (State()->setting + ShoulderStep(g, Cursor()) < 0) {
    setting = 2;
  } else if (State()->setting + ShoulderStep(g, Cursor()) > 2) {
    setting = 0;
  } else {
    setting = State()->setting + ShoulderStep(g, Cursor());
  }
  State()->setting = setting;
  StartTransition(Pages(), TimeAttackTransition::kShowSetting, kNoPage, TimeAttackPage::kList);
}

// Page 3: leaving (message 25 closes the movie).
void LeavingPage(MessageDispatcher* dispatcher) { QueueMessage(dispatcher, TimeAttackMessage::kClose); }

}  // namespace

void TimeAttackSetCourse(uint32_t row, uint32_t variant) {
  if (row >= kRows) {
    return;
  }
  Object<OnlineMatch>(OnlineModeWords::kMatch)->board = kCourseIds[variant != 0 ? 1 : 0][row];
}

namespace {

// The toggle's two pictures and their highlight.
void ShowVariant(Guest& g) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  MoviePicture* set = PictureAt(movie, 7, 8);
  MoviePicture* clear = PictureAt(movie, 7, 9);
  if (State()->variant != 0) {
    UiMovieFinishNamed(g, movie, 9);
    PlayNamed(g, movie, 8);
    set->texture_entry = 0;
    clear->texture_entry = 1;
  } else {
    UiMovieFinishNamed(g, movie, 8);
    PlayNamed(g, movie, 9);
    set->texture_entry = 1;
    clear->texture_entry = 0;
  }
  LoopLastStarted(g, movie);
}

// The setting's pictures.
void ShowSetting(Guest& g) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  PictureAt(movie, 15, 3)->texture_entry = uint32_t(State()->setting);
  UiMovieFindNode(movie, 15, 4)->visible = 0;
  PictureAt(movie, -1, 19)->texture_entry = uint32_t(State()->setting);
}

// The course row's highlight, its entry (a group, one of its children 6 to
// 9) and label, and the second entry some rows have.
void ShowCourse(Guest& g) {
  constexpr int32_t kEntry[kRows] = {0, 0, 2, 2, 5, 6, 3, 4};
  constexpr int32_t kSecondEntry[kRows] = {-1, -1, -1, -1, 25, 26, -1, -1};
  constexpr uint32_t kChild[kRows] = {8, 9, 8, 9, 8, 6, 9, 8};
  StackFrame frame(g.ctx, 272);
  UiMovie* movie = Movie();
  UiMovieFinishNamed(g, movie, Cursor()->previous_row + 79);
  online_mode::PlayLooping(g, movie, Cursor()->row + 79);
  online_mode::HideRows(g, movie, 9, 10, false);
  const int32_t row = Cursor()->row;
  MovieGroup* group = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 9, kEntry[row] + 1));
  Child(group, kChild[Cursor()->row])->visible = 1;
  online_mode::ShowNode(g, movie, 9, kEntry[Cursor()->row] + 1);
  online_mode::ShowNode(g, movie, 10, kEntry[Cursor()->row] + 6);
  const int32_t second = kSecondEntry[Cursor()->row];
  if (second != -1) {
    online_mode::ShowNode(g, movie, 9, second + 1);
    online_mode::ShowNode(g, movie, 10, kSecondEntry[Cursor()->row] + 6);
  }
}

// The list's y (scene 8's root).
void SetListY(Guest& g, uint32_t y) {
  StackFrame frame(g.ctx, 112);
  const float value = float(double(y));
  UiMovieFindNode(Movie(), 8, 0)->y = value;
}

// The help line's text, scrolling from its start.
void SetHelp(Guest& g, uint32_t string) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  online_mode::SetText(g, movie, 2, 0, string);
  UiMovieRestartTextScroll(g, movie, 2, 0);
  UiMovieScrollText(g, movie, 2, 0, 1u);
}

// The list's arrows: up hidden at the top (0), down at the bottom (2).
void ShowArrows(Guest& g, int32_t first_row) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (first_row == 0) {
    online_mode::HideNode(g, movie, -1, 17);
    online_mode::ShowNode(g, movie, -1, 18);
  } else if (first_row == 2) {
    online_mode::ShowNode(g, movie, -1, 17);
    online_mode::HideNode(g, movie, -1, 18);
  } else {
    online_mode::ShowNode(g, movie, -1, 17);
    online_mode::ShowNode(g, movie, -1, 18);
  }
}

// The rows' names from the first row shown.
void SetRowTexts(Guest& g, UiMovie* movie) {
  for (uint32_t i = 0; i < kRowsShown; i++) {
    online_mode::SetText(g, movie, 8, int32_t(5 + i),
                         online_mode::StringOf(TimeAttackWords::kRowStrings, uint32_t(State()->first_row) + i));
  }
}

// SetUp: the state, pages and cursor reset, the texts, the rows hidden and
// the toggle's pictures.
void SetUp(Guest& g) {
  StackFrame frame(g.ctx, 176);
  UiMovie* movie = Movie();
  ResetPose(g, movie);
  FinishMovie(g, movie);
  TimeAttackState* state = State();
  state->shown = 0;
  state->leaving = 0;
  state->course = 0;
  state->first_row = 0;
  state->scroll = 0;
  state->dialog_page = kNoPage;
  state->variant = 0;
  state->dialog_transition = kNoPage;
  state->dialog_yes = 1;
  state->answered = 0;
  state->setting = 0;
  ScreenPages* pages = Pages();
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = kNoPage;
  pages->pending = kNoPage;
  pages->unknown_24 = 0;
  online_mode::ResetCursor(Cursor(), kRows - 1, 1);
  for (uint32_t i = 0; i < kRowsShown; i++) {
    online_mode::SetText(g, movie, 8, int32_t(5 + i), online_mode::StringOf(TimeAttackWords::kRowStrings, i));
  }
  online_mode::SetText(g, movie, 10, 55, 403);
  online_mode::SetText(g, movie, 10, 56, 402);
  online_mode::SetText(g, movie, 10, 57, 408);
  online_mode::SetText(g, movie, 10, 58, 409);
  online_mode::HideRows(g, movie, 9, 10, true);
  online_mode::SetNodeTexture(g, movie, 1, 5, 0);
  online_mode::SetNodeTexture(g, movie, 1, 8, 0);
  online_mode::SetNodeTexture(g, movie, 1, 7, 1);
  online_mode::SetNodeTexture(g, movie, 1, 6, 1);
  online_mode::HideNode(g, movie, 1, 2);
  online_mode::HideNode(g, movie, 1, 3);
  MovieNode* left = UiMovieFindNode(movie, 7, 10);
  MovieNode* right = UiMovieFindNode(movie, 7, 11);
  MovieNode* title = UiMovieFindNode(movie, 7, 0);
  online_mode::SetNodeText(g, movie, left, 0);
  online_mode::SetNodeText(g, movie, right, 1);
  online_mode::SetNodeText(g, movie, title, 322);
  MoviePicture* set = PictureAt(movie, 7, 8);
  MoviePicture* clear = PictureAt(movie, 7, 9);
  set->texture_entry = 1;
  clear->texture_entry = 1;
  SetHelp(g, 550);
  State()->shown = 1;
  State()->leaving = 0;
}

// Transition 0: the intro's animations, the setting and arrows and the fade
// in; then the list's loops, the course and the toggle.
bool Intro(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayNamed(g, movie, 109);
    for (int32_t named : {0, 101, 102, 103}) {
      online_mode::PlayLooping(g, movie, named);
    }
    ShowSetting(g);
    ShowArrows(g, State()->first_row);
    ScreenFadesFadeIn(int32_t(*At<i32_be>(kFadeInPasses)), 0, 0, 0, 0);
    *started = 1;
  }
  const bool faded = online_mode::FadesDone();
  if (online_mode::RunUiMovie(g, movie) != 0 || !faded) {
    return false;
  }
  for (int32_t named : {100, 107, 108, 79, 75, 7}) {
    online_mode::PlayLooping(g, movie, named);
  }
  online_mode::ShowNode(g, movie, 9, 1);
  ShowCourse(g);
  ShowVariant(g);
  return true;
}

// Transition 3: the fade out.
bool FadeOut(Guest& g, u32_be* started) {
  return online_mode::FadeOutStep(g, started, kMovie, *At<i32_be>(kFadeOutPasses));
}

// Transition 1: the row's highlight.
bool ShowCursor(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    online_mode::PlayLooping(g, movie, Cursor()->row + 12);
    *started = 1;
  }
  online_mode::RunUiMovie(g, movie);
  return true;
}

// Transitions 5 and 6: the toggle's and the setting's pictures.
bool VariantStep(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    ShowVariant(g);
    *started = 1;
  }
  online_mode::RunUiMovie(g, movie);
  return true;
}
bool SettingStep(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    ShowSetting(g);
    *started = 1;
  }
  online_mode::RunUiMovie(g, movie);
  return true;
}

// Transition 2: the cursor moved: the list scrolls a row when the cursor
// passes the shown rows' ends, or jumps to the other end at a wrap.
bool MoveCursor(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  TimeAttackState* state = State();
  UiMovie* movie = Movie();
  if (*started != 0) {
    online_mode::RunUiMovie(g, movie);
    return true;
  }
  for (int32_t named : {34, 23, 35, 22}) {
    UiMovieFinishNamed(g, movie, named);
  }
  state->last_scroll = int32_t(state->scroll);
  MenuCursor* cursor = Cursor();
  const int32_t previous = cursor->previous_row;
  const int32_t row = cursor->row;
  if (previous == 0 && row == 7) {
    state->first_row = 2;
    state->scroll = 5;
    state->last_scroll = 0;
    SetListY(g, 200);
  } else if (previous == 7 && row == 0) {
    state->first_row = 0;
    state->scroll = 0;
    state->last_scroll = 5;
    SetListY(g, 0);
  } else if (cursor->moved == -1) {
    int32_t named;
    if (state->first_row == 2 && previous == 2 && row == 1) {
      named = 34;
      state->first_row = 1;
    } else if (state->first_row == 1 && previous == 1 && row == 0) {
      named = 34;
      state->first_row = 0;
    } else {
      state->scroll = state->scroll - 1;
      named = 22;
    }
    PlayNamed(g, movie, named);
  } else if (cursor->moved == 1) {
    int32_t named;
    if (state->first_row == 0 && row == 6 && previous == 5) {
      named = 35;
      state->first_row = 1;
    } else if (state->first_row == 1 && row == 7 && previous == 6) {
      named = 35;
      state->first_row = 2;
    } else {
      state->scroll = state->scroll + 1;
      named = 23;
    }
    PlayNamed(g, movie, named);
  }
  ShowCourse(g);
  SetRowTexts(g, movie);
  UiMovieFinishNamed(g, movie, state->last_scroll + 12);
  online_mode::PlayLooping(g, movie, state->scroll + 12);
  ShowArrows(g, state->first_row);
  *started = 1;
  online_mode::RunUiMovie(g, movie);
  return true;
}

// Tick (state 5, message 0): the running transition, else the movie unless
// leaving.
void Tick(Guest& g) {
  StackFrame frame(g.ctx, 176);
  UiMovie* movie = Movie();
  if (Pages()->pending == kNoPage) {
    if (Pages()->page != TimeAttackPage::kLeaving) {
      online_mode::RunUiMovie(g, movie);
    }
    return;
  }
  RunPagesStep(TimeAttackWords::kPages, [&](int32_t step, u32_be* started) {
    switch (step) {
      case TimeAttackTransition::kIntro:
        return Intro(g, started);
      case TimeAttackTransition::kShowCursor:
        return ShowCursor(g, started);
      case TimeAttackTransition::kMoveCursor:
        return MoveCursor(g, started);
      case TimeAttackTransition::kFadeOut:
        return FadeOut(g, started);
      case TimeAttackTransition::kShowVariant:
        return VariantStep(g, started);
      case TimeAttackTransition::kShowSetting:
        return SettingStep(g, started);
    }
    return true;
  });
}

// PageInput (state 5, message 1): the page's input, then the system's
// pending request answered.
void PageInput(Guest& g, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 112);
  const int32_t page = Pages()->page;
  if (page == TimeAttackPage::kList) {
    ListPage(g, dispatcher);
  } else if (page == TimeAttackPage::kLeaving) {
    LeavingPage(dispatcher);
  }
  game::AnswerSystemRequest(g);  // SystemRequest::Answer
}

// Start (state 4): set up, then the intro and the list.
void Start(Guest& g) {
  StackFrame frame(g.ctx, 96);
  SetUp(g);
  StartTransition(Pages(), TimeAttackTransition::kIntro, 1, TimeAttackPage::kList);
}

constexpr uint32_t kInitFrame = 1232;
constexpr Transition kTransitions[] = {
    {0, 1, 0x8227D230, 0},   // Create
    {1, 1, 0x8227D160, 2},   // OpenMovie
    {2, 1, 0x8227D400, 0},   // WaitForMovie
    {4, 1, 0x8227ECF0, 5},   // Start
    {5, 1, 0x8227E158, 0},   // PageInput
    {5, 0, 0x8227EB38, 0},   // Tick
    {5, 39, 0x8227CFF8, 0},  // OnYes
    {5, 40, 0x8227D068, 0},  // OnNo
    {5, 41, 0x8227D0D8, 0},  // OnCancelled
    {5, 38, 0x8227D0F8, 0},  // OnDialogClosed
    {5, 25, 0x8227D548, 8},  // Close
    {8, 3, 0x8227D5B0, 0},   // Closed
    {9, 11, 0x8227D4B8, 0},  // Open
    {5, 4, 0x8227D708, 0},   // Leave
    {9, 4, 0x8227D708, 0},
    {10, 4, 0x8227D708, 0},
    {7, 4, 0x8227D360, 6},   // Destroy
};
constexpr FunctorSlots kSlots[] = {{612, 644},  {388, 932},  {196, 740},  {516, 1060}, {260, 804},
                                   {452, 996},  {324, 868},  {580, 1124}, {132, 676},  {164, 708},
                                   {228, 772},  {292, 836},  {356, 900},  {420, 964},  {484, 1028},
                                   {548, 1092}, {100, 1156}};

}  // namespace

// NetTaCourse::InitStates (sub_8227ED48)
void TimeAttackInitStates(Guest& g, FrontEndScreen* screen) {
  AddTransitionsOnFrame(g, screen, kTransitions, kSlots, kInitFrame);
}

}  // namespace game

using game::FrontEndScreen;
using game::MenuCursor;
using game::MessageDispatcher;
using guest::At;
using guest::u32_be;

namespace {
FrontEndScreen* ScreenAt(uint32_t address) { return At<FrontEndScreen>(address); }
MessageDispatcher* DispatcherAt(uint32_t address) { return At<MessageDispatcher>(address); }
}  // namespace

// TimeAttack::SetCourse: r3 the row, r4 the toggle.
extern "C" GUEST_FUNC(sub_8227CEC8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227CEC8)
  game::TimeAttackSetCourse(ctx.r3.u32, ctx.r4.u32);
}

// Its row 0 (its jump table's split-off entry): r4 the toggle.
extern "C" GUEST_FUNC(sub_8227CEF8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227CEF8)
  game::TimeAttackSetCourse(0, ctx.r4.u32);
}

// The handlers: r3 the screen, r4 the dispatcher.
extern "C" GUEST_FUNC(sub_8227CFF8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227CFF8)
  guest::StackFrame frame(ctx, 96);
  game::OnAnswer(1);
}

extern "C" GUEST_FUNC(sub_8227D068) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D068)
  guest::StackFrame frame(ctx, 96);
  game::OnAnswer(0);
}

extern "C" GUEST_FUNC(sub_8227D0D8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D0D8)
  game::OnCancelled();
}

extern "C" GUEST_FUNC(sub_8227D0F8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D0F8)
  game::OnDialogClosed();
}

// OpenMovie (state 1): UiMovies::Open; its r3 returned.
extern "C" GUEST_FUNC(sub_8227D160) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D160)
  ctx.r3.u64 = game::UiMoviesOpen(g, game::TimeAttackWords::kMovie, game::TimeAttackWords::kAsset);
}

// ShoulderStep: r3 the cursor; r3 returned.
extern "C" GUEST_FUNC(sub_8227D170) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D170)
  ctx.r3.u64 = uint64_t(int64_t(game::ShoulderStep(g, At<MenuCursor>(ctx.r3.u32))));
}

extern "C" GUEST_FUNC(sub_8227D230) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D230)
  game::Create(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227D360) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D360)
  game::Destroy(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227D400) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D400)
  guest::StackFrame frame(ctx, 112);
  game::WaitForMovie(ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227D4B8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D4B8)
  game::Open(ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227D548) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D548)
  game::Close(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227D5B0) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D5B0)
  game::Closed(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227D708) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D708)
  game::Leave(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

// The pages: r3 the dispatcher.
extern "C" GUEST_FUNC(sub_8227D7B8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227D7B8)
  game::ListPage(g, DispatcherAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227DA08) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227DA08)
  game::LeavingPage(DispatcherAt(ctx.r3.u32));
}

// The transitions: r3 the pages' started word; r3 returned, 1 once done.
#define SBX_TIME_ATTACK_STEP(name, step)                        \
  extern "C" GUEST_FUNC(name) {                                 \
    SBX_ONLINE_MODE_FALLBACK(name)                              \
    ctx.r3.u64 = game::step(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0; \
  }

SBX_TIME_ATTACK_STEP(sub_8227DA58, FadeOut)
SBX_TIME_ATTACK_STEP(sub_8227DB08, ShowCursor)
SBX_TIME_ATTACK_STEP(sub_8227E558, Intro)
SBX_TIME_ATTACK_STEP(sub_8227E7D0, VariantStep)
SBX_TIME_ATTACK_STEP(sub_8227E848, SettingStep)
SBX_TIME_ATTACK_STEP(sub_8227E8C0, MoveCursor)

extern "C" GUEST_FUNC(sub_8227DBA8) {  // ShowVariant
  SBX_ONLINE_MODE_FALLBACK(sub_8227DBA8)
  game::ShowVariant(g);
}

extern "C" GUEST_FUNC(sub_8227DC88) {  // ShowSetting
  SBX_ONLINE_MODE_FALLBACK(sub_8227DC88)
  game::ShowSetting(g);
}

extern "C" GUEST_FUNC(sub_8227DD30) {  // ShowCourse
  SBX_ONLINE_MODE_FALLBACK(sub_8227DD30)
  game::ShowCourse(g);
}

extern "C" GUEST_FUNC(sub_8227DFC8) {  // SetListY: r3 the y
  SBX_ONLINE_MODE_FALLBACK(sub_8227DFC8)
  game::SetListY(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8227E038) {  // SetHelp: r3 the string
  SBX_ONLINE_MODE_FALLBACK(sub_8227E038)
  game::SetHelp(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8227E0B8) {  // ShowArrows: r3 the first row shown
  SBX_ONLINE_MODE_FALLBACK(sub_8227E0B8)
  game::ShowArrows(g, ctx.r3.s32);
}

// PageInput: r3 the screen, r4 the dispatcher.
extern "C" GUEST_FUNC(sub_8227E158) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227E158)
  game::PageInput(g, DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227E1E0) {  // SetUp
  SBX_ONLINE_MODE_FALLBACK(sub_8227E1E0)
  game::SetUp(g);
}

extern "C" GUEST_FUNC(sub_8227EB38) {  // Tick
  SBX_ONLINE_MODE_FALLBACK(sub_8227EB38)
  game::Tick(g);
}

extern "C" GUEST_FUNC(sub_8227ECF0) {  // Start
  SBX_ONLINE_MODE_FALLBACK(sub_8227ECF0)
  game::Start(g);
}

extern "C" GUEST_FUNC(sub_8227ED48) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227ED48)
  game::TimeAttackInitStates(g, ScreenAt(ctx.r3.u32));
}
