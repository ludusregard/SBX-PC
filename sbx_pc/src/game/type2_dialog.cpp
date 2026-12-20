// The type 2 and type 5 modes' dialogs: two yes/no
// questions and two notices over UI movies 16 to 19. Each dialog's blocks
// (its pages, its two-button menu and its data) are globals the dialog's
// OnEnter allocates. The type 2 dialog also keeps two words for the mode:
// the dialog showing and its status.

#include "game/type2_dialog.h"

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/menu.h"
#include "game/type2_screens.h"
#include "game/ui_movies.h"


namespace {

using namespace game;
using guest::AddressOf;
using guest::At;
using guest::Guest;


// The dialog's data block (68 bytes).
struct DialogData {
  static constexpr int32_t kNoState = 21;

  u32_be movies_loaded;
  i32_be next_state;  // The machine's state a close step asks for (kNoState none).
  u32_be movie;       // The movie shown, 16 to 19.
  u32_be interrupted;  // The type 5 dialog's: set by its interrupt (message 18).
  uint8_t unknown_16[52];
};
GUEST_SIZE(DialogData, 68);

// Where a dialog keeps its blocks' addresses.
struct DialogBlocks {
  uint32_t pages;
  uint32_t menu;
  uint32_t data;
};
constexpr DialogBlocks kType2Dialog = {0x826C7EA0, 0x826C7EA4, 0x826C7EA8};
constexpr DialogBlocks kType5Dialog = {0x8280DE4C, 0x8280DE50, 0x8280DE54};

// The type 2 dialog's words for the mode.
constexpr uint32_t kDialogShowing = 0x82626160;  // The dialog page showing (0 to 3).
constexpr uint32_t kDialogStatus = 0x82626164;
struct Type2DialogStatus {
  static constexpr int32_t kLoading = -1;
  static constexpr int32_t kShown = 0;
  static constexpr int32_t kTakingInput = 1;
  static constexpr int32_t kCancelled = 2;
  static constexpr int32_t kHidden = 3;
  static constexpr int32_t kAsked = 4;  // Shown and asked by TakesInput.
  static constexpr int32_t kOpening = 5;
};

// The dialogs' pages, movies, open steps and close steps.
struct DialogPage {
  int32_t page;
  uint32_t movie;
  int32_t open_step;
  int32_t close_step;
};
constexpr DialogPage kConfirm = {0, 16, 0, 1};
constexpr DialogPage kNotice = {1, 17, 2, 3};
constexpr DialogPage kConfirm2 = {2, 18, 4, 5};
constexpr DialogPage kNotice2 = {3, 19, 6, 7};
constexpr int32_t kMoveCursorStep = 8;
constexpr int32_t kMoveCursor2Step = 9;

// The confirm movies' named animations.
constexpr int32_t kOpenAnimation = 5;
constexpr int32_t kCloseAnimation = 6;
constexpr int32_t kNoticeOpenAnimation = 2;
constexpr int32_t kNoticeCloseAnimation = 3;
// The highlight of each button (yes, no), looped.
constexpr int32_t kButtonAnimations[] = {1, 2};

// MenuSound cues.
constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundBack = 2;
constexpr uint32_t kSoundMove = 4;
constexpr uint32_t kSoundAnimation = 5;

constexpr uint32_t kMovieWaitState = 9;  // The machine's state while hidden.
constexpr uint32_t kOpenState = 4;
constexpr uint32_t kLoadState = 1;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
ScreenPages* Pages(const DialogBlocks& d) { return At<ScreenPages>(Global(d.pages)); }
MenuCursor* Menu(const DialogBlocks& d) { return At<MenuCursor>(Global(d.menu)); }
DialogData* Data(const DialogBlocks& d) { return At<DialogData>(Global(d.data)); }
UiMovie* DialogMovie(const DialogBlocks& d) { return FindMovie(Data(d)->movie); }

void SetShowing(int32_t page) { Global(kDialogShowing) = uint32_t(page); }
void SetStatus(int32_t status) { Global(kDialogStatus) = uint32_t(status); }
int32_t Status() { return int32_t(Global(kDialogStatus)); }

// ---- Entering and leaving

// Type2Dialog::OnEnter and Type5Dialog::OnEnter: the three blocks made; the
// dialog loads its movies when the mode opens it at once, else waits hidden.
void EnterDialog(Guest& g, const DialogBlocks& d, FrontEndScreen* machine, bool type2) {
  machine->movie_loaded = 0;
  Global(d.pages) = AllocPages(g, sizeof(ScreenPages));
  ScreenPages* pages = Pages(d);
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = kNoPage;
  pages->pending = kNoPage;
  pages->unknown_24 = 0;
  Global(d.menu) = AllocPages(g, sizeof(MenuCursor));
  MenuCursor* menu = Menu(d);
  menu->first_row = 0;
  menu->last_row = 1;
  menu->wraps = 1;
  menu->row = 0;
  menu->previous_row = 0;
  menu->moved = 0;
  menu->wrapped = 0;
  menu->unknown_48 = 0;
  menu->unknown_52 = 0;
  menu->side = 0;
  menu->player = 0;
  menu->up_down_locked = 0;
  menu->left_right_step_rows = 0;
  menu->shoulders_step_rows = 0;
  Global(d.data) = AllocPages(g, sizeof(DialogData));
  DialogData* data = Data(d);
  data->movies_loaded = 0;
  data->movie = 0;
  if (!type2) {
    data->interrupted = 0;
  }
  data->next_state = DialogData::kNoState;
  if (type2) {
    SetShowing(0);
  }
  if (machine->open_at_start != 0) {
    machine->machine.state = kLoadState;
    if (type2) {
      SetStatus(Type2DialogStatus::kLoading);
    }
  } else {
    machine->machine.state = kMovieWaitState;
    if (type2) {
      SetStatus(Type2DialogStatus::kHidden);
    }
  }
}

// Type2Dialog::OnLeft and Type5Dialog::OnLeft (sub_822232F8): the blocks
// freed.
void LeaveDialog(Guest& g, const DialogBlocks& d) {
  for (uint32_t global : {d.pages, d.menu, d.data}) {
    FreePages(g, Global(global));
  }
  Global(d.pages) = 0;
  Global(d.menu) = 0;
  Global(d.data) = 0;
}

// Type2Dialog::WaitForMovies and Type5Dialog::WaitForMovies: the four movies
// loaded, then the dialog waits hidden.
void WaitForMovies(const DialogBlocks& d, FrontEndScreen* machine, bool type2) {
  if (machine->movie_loaded == 0) {
    for (uint32_t movie = kConfirm.movie; movie <= kNotice2.movie; movie++) {
      if (!MovieLoaded(movie)) {
        return;
      }
    }
    machine->movie_loaded = 1;
    return;
  }
  Data(d)->movies_loaded = 1;
  machine->machine.state = kMovieWaitState;
  if (type2) {
    SetStatus(Type2DialogStatus::kHidden);
  }
}

// ---- Opening

// The dialogs' open handlers: the page and its movie set; a confirm's
// buttons start on the cursor the caller left in the movie. With the
// movies loaded the open step runs at once, else they load first.
void OpenDialog(Guest& g, const DialogBlocks& d, FrontEndScreen* machine, const DialogPage& page,
                bool reset_pose, bool type2) {
  Data(d)->movie = page.movie;
  const bool confirm = page.page == kConfirm.page || page.page == kConfirm2.page;
  if (confirm) {
    UiMovie* movie = DialogMovie(d);
    if (reset_pose) {
      ResetPose(g, movie);
    }
    MenuCursor* menu = Menu(d);
    const int32_t row = menu->row;
    menu->row = int32_t(movie->cursor);
    menu->previous_row = row;
  }
  ScreenPages* pages = Pages(d);
  pages->unknown_24 = 0;
  pages->next = page.page;
  pages->page = page.page;
  pages->unknown_8 = page.page;
  pages->unknown_20 = kNoPage;
  pages->pending = kNoPage;
  if (type2) {
    SetShowing(page.page);
  }
  if (machine->movie_loaded != 0) {
    StartTransition(Pages(d), page.open_step, kNoPage, page.page);
    machine->machine.state = kOpenState;
  } else {
    machine->machine.state = kLoadState;
  }
  if (type2) {
    SetStatus(Type2DialogStatus::kOpening);
  }
}

// ---- Pages (Draw's)

// The type 2 dialog's replies, posted to the mode.
constexpr uint32_t kReplyYes = 38;
constexpr uint32_t kReplyNo = 39;
constexpr uint32_t kReplyOk = 40;
constexpr uint32_t kReplyBack = 41;
// The type 5 dialog's.
constexpr uint32_t kType5ReplyYes = 14;
constexpr uint32_t kType5ReplyNo = 15;
constexpr uint32_t kType5ReplyOk = 16;
constexpr uint32_t kType5ReplyBack = 17;
constexpr uint32_t kType5ReplyInterrupted = 20;

// The type 2 dialog's pages first take the status: a dialog just asked by
// TakesInput skips one tick.
bool Type2PageTakesInput(int32_t page) {
  SetShowing(page);
  const bool asked = Status() == Type2DialogStatus::kAsked;
  SetStatus(Type2DialogStatus::kTakingInput);
  return !asked;
}

// Type2Dialog::ConfirmPage: yes or no posted on accept, back on cancel; the
// cursor animated when it moved.
void Type2ConfirmPage(Guest& g, MessageDispatcher* dispatcher) {
  if (!Type2PageTakesInput(kConfirm.page)) {
    return;
  }
  MenuCursor* menu = Menu(kType2Dialog);
  MenuCursorUpdate(g, menu);
  if (MenuCursorPressed(g, Menu(kType2Dialog), kMenuAccept)) {
    PlayMenuSound(g, kSoundAccept);
    StartTransition(Pages(kType2Dialog), kConfirm.close_step, kNoPage, kConfirm.page);
    QueueMessage(dispatcher, Menu(kType2Dialog)->row != 0 ? kReplyNo : kReplyYes);
  }
  if (MenuCursorPressed(g, Menu(kType2Dialog), kMenuCancel)) {
    PlayMenuSound(g, kSoundBack);
    StartTransition(Pages(kType2Dialog), kConfirm.close_step, kNoPage, kConfirm.page);
    QueueMessage(dispatcher, kReplyBack);
  }
  if (Menu(kType2Dialog)->moved != 0) {
    PlayMenuSound(g, kSoundMove);
    StartTransition(Pages(kType2Dialog), kMoveCursorStep, kNoPage, kConfirm.page);
  }
}

// Type2Dialog::Confirm2Page: as ConfirmPage, a move taking the tick.
void Type2Confirm2Page(Guest& g, MessageDispatcher* dispatcher) {
  if (!Type2PageTakesInput(kConfirm2.page)) {
    return;
  }
  MenuCursorUpdate(g, Menu(kType2Dialog));
  if (Menu(kType2Dialog)->moved != 0) {
    PlayMenuSound(g, kSoundMove);
    StartTransition(Pages(kType2Dialog), kMoveCursor2Step, kNoPage, kConfirm2.page);
  } else if (MenuCursorPressed(g, Menu(kType2Dialog), kMenuAccept)) {
    PlayMenuSound(g, kSoundAccept);
    StartTransition(Pages(kType2Dialog), kConfirm2.close_step, kNoPage, kConfirm2.page);
    QueueMessage(dispatcher, Menu(kType2Dialog)->row != 0 ? kReplyNo : kReplyYes);
  } else if (MenuCursorPressed(g, Menu(kType2Dialog), kMenuCancel)) {
    PlayMenuSound(g, kSoundBack);
    StartTransition(Pages(kType2Dialog), kConfirm2.close_step, kNoPage, kConfirm2.page);
    QueueMessage(dispatcher, kReplyBack);
  }
}

// Type2Dialog::NoticePage and Notice2Page: either button closes it.
void Type2NoticePage(Guest& g, MessageDispatcher* dispatcher, const DialogPage& page) {
  if (!Type2PageTakesInput(page.page)) {
    return;
  }
  MenuCursorUpdate(g, Menu(kType2Dialog));
  if (MenuCursorPressed(g, Menu(kType2Dialog), kMenuAccept) ||
      MenuCursorPressed(g, Menu(kType2Dialog), kMenuCancel)) {
    PlayMenuSound(g, kSoundAccept);
    StartTransition(Pages(kType2Dialog), page.close_step, kNoPage, page.page);
    QueueMessage(dispatcher, kReplyOk);
  }
}

// Type5Dialog::ConfirmPage (its pages 0 and 2): as the type 2 dialog's; an
// interrupt closes it too.
void Type5ConfirmPage(Guest& g, MessageDispatcher* dispatcher) {
  MenuCursorUpdate(g, Menu(kType5Dialog));
  if (MenuCursorPressed(g, Menu(kType5Dialog), kMenuAccept)) {
    PlayMenuSound(g, kSoundAccept);
    StartTransition(Pages(kType5Dialog), kConfirm.close_step, kNoPage, kConfirm.page);
    QueueMessage(dispatcher, Menu(kType5Dialog)->row != 0 ? kType5ReplyNo : kType5ReplyYes);
  }
  if (MenuCursorPressed(g, Menu(kType5Dialog), kMenuCancel)) {
    PlayMenuSound(g, kSoundBack);
    StartTransition(Pages(kType5Dialog), kConfirm.close_step, kNoPage, kConfirm.page);
    QueueMessage(dispatcher, kType5ReplyBack);
  }
  if (Menu(kType5Dialog)->moved != 0) {
    PlayMenuSound(g, kSoundMove);
    StartTransition(Pages(kType5Dialog), kMoveCursorStep, kNoPage, kConfirm.page);
  }
  if (Data(kType5Dialog)->interrupted != 0) {
    StartTransition(Pages(kType5Dialog), kConfirm.close_step, kNoPage, kConfirm.page);
    QueueMessage(dispatcher, kType5ReplyInterrupted);
  }
}

// Type5Dialog::NoticePage and Notice2Page.
void Type5NoticePage(Guest& g, MessageDispatcher* dispatcher, const DialogPage& page) {
  MenuCursorUpdate(g, Menu(kType5Dialog));
  if (MenuCursorPressed(g, Menu(kType5Dialog), kMenuAccept) ||
      MenuCursorPressed(g, Menu(kType5Dialog), kMenuCancel)) {
    PlayMenuSound(g, kSoundAccept);
    StartTransition(Pages(kType5Dialog), page.close_step, kNoPage, page.page);
    QueueMessage(dispatcher, kType5ReplyOk);
  }
  if (Data(kType5Dialog)->interrupted != 0) {
    StartTransition(Pages(kType5Dialog), page.close_step, kNoPage, page.page);
    QueueMessage(dispatcher, kType5ReplyInterrupted);
  }
}

// Type2Dialog::Cancel (message 48): the page showing closed as by its back
// button; a page asked for but not showing gets only the reply.
void Type2Cancel(MessageDispatcher* dispatcher) {
  for (const DialogPage* page : {&kConfirm, &kNotice, &kConfirm2, &kNotice2}) {
    const uint32_t reply = page == &kNotice2 ? kReplyOk : kReplyBack;
    if (Pages(kType2Dialog)->page == page->page) {
      StartTransition(Pages(kType2Dialog), page->close_step, kNoPage, page->page);
      QueueMessage(dispatcher, reply);
    } else if (int32_t(Global(kDialogShowing)) == page->page) {
      QueueMessage(dispatcher, reply);
    }
  }
  SetStatus(Type2DialogStatus::kCancelled);
}

// ---- Steps (Update's)

// An open step: the open animation (with its sound) once; when it ends, a
// confirm's button highlight looped (the type 5 confirm resets its pose
// first).
bool OpenStep(Guest& g, const DialogBlocks& d, u32_be* started, uint32_t movie_id, int32_t animation,
              bool highlight, bool reset_pose) {
  UiMovie* movie = FindMovie(movie_id);
  if (*started == 0) {
    PlayMenuSound(g, kSoundAnimation);
    PlayNamed(g, movie, animation);
    *started = 1;
  }
  const bool done = RunUiMovie(g, movie) == 0;
  if (done && highlight) {
    if (reset_pose) {
      ResetPose(g, movie);
    }
    PlayNamed(g, movie, kButtonAnimations[Menu(d)->row]);
    LoopLastStarted(g, movie);
  }
  return done;
}

// A close step: the close animation once; when it ends the dialog goes back
// to waiting (a finished confirm's movie is reset to its end first, or after
// for the type 2 dialog's second confirm).
enum class Finish { kNone, kBefore, kAfter };
bool CloseStep(Guest& g, const DialogBlocks& d, u32_be* started, uint32_t movie_id, int32_t animation,
               Finish finish) {
  UiMovie* movie = FindMovie(movie_id);
  if (*started == 0) {
    PlayMenuSound(g, kSoundAnimation);
    PlayNamed(g, movie, animation);
    *started = 1;
  }
  const bool done = RunUiMovie(g, movie) == 0;
  if (done) {
    if (finish == Finish::kBefore) {
      FinishMovie(g, movie);
    }
    Data(d)->next_state = int32_t(kMovieWaitState);
    if (finish == Finish::kAfter) {
      FinishMovie(g, movie);
    }
  }
  return done;
}

// A cursor step: the old button's highlight ended and the new one's looped
// (the second confirm loops it by name). Done at once.
bool MoveCursorStep(Guest& g, const DialogBlocks& d, u32_be* started, uint32_t movie_id,
                    bool loop_by_name) {
  UiMovie* movie = FindMovie(movie_id);
  if (*started == 0) {
    FinishNamed(g, movie, kButtonAnimations[Menu(d)->previous_row]);
    PlayNamed(g, movie, kButtonAnimations[Menu(d)->row]);
    if (loop_by_name) {
      LoopNamed(movie, kButtonAnimations[Menu(d)->row]);
    } else {
      LoopLastStarted(g, movie);
    }
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Type2Dialog's steps.
bool Type2OpenConfirmStep(Guest& g, u32_be* s) {
  return OpenStep(g, kType2Dialog, s, kConfirm.movie, kOpenAnimation, true, false);
}
bool Type2CloseConfirmStep(Guest& g, u32_be* s) {
  return CloseStep(g, kType2Dialog, s, kConfirm.movie, kCloseAnimation, Finish::kBefore);
}
bool OpenNoticeStep(Guest& g, u32_be* s) {
  return OpenStep(g, kType2Dialog, s, kNotice.movie, kNoticeOpenAnimation, false, false);
}
bool Type2CloseNoticeStep(Guest& g, u32_be* s) {
  return CloseStep(g, kType2Dialog, s, kNotice.movie, kNoticeCloseAnimation, Finish::kNone);
}
bool Type2OpenConfirm2Step(Guest& g, u32_be* s) {
  return OpenStep(g, kType2Dialog, s, kConfirm2.movie, kOpenAnimation, true, false);
}
bool Type2CloseConfirm2Step(Guest& g, u32_be* s) {
  return CloseStep(g, kType2Dialog, s, kConfirm2.movie, kCloseAnimation, Finish::kAfter);
}
bool OpenNotice2Step(Guest& g, u32_be* s) {
  return OpenStep(g, kType2Dialog, s, kNotice2.movie, kNoticeOpenAnimation, false, false);
}
bool Type2CloseNotice2Step(Guest& g, u32_be* s) {
  return CloseStep(g, kType2Dialog, s, kNotice2.movie, kNoticeCloseAnimation, Finish::kNone);
}
bool Type2MoveCursorStep(Guest& g, u32_be* s) {
  return MoveCursorStep(g, kType2Dialog, s, kConfirm.movie, false);
}
bool Type2MoveCursor2Step(Guest& g, u32_be* s) {
  return MoveCursorStep(g, kType2Dialog, s, kConfirm2.movie, true);
}

// Type5Dialog's (its notices' opens are the type 2 dialog's; its second
// question opens and closes as a notice).
bool Type5OpenConfirmStep(Guest& g, u32_be* s) {
  return OpenStep(g, kType5Dialog, s, kConfirm.movie, kOpenAnimation, true, true);
}
bool Type5CloseConfirmStep(Guest& g, u32_be* s) {
  return CloseStep(g, kType5Dialog, s, kConfirm.movie, kCloseAnimation, Finish::kBefore);
}
bool Type5CloseNoticeStep(Guest& g, u32_be* s) {
  return CloseStep(g, kType5Dialog, s, kNotice.movie, kNoticeCloseAnimation, Finish::kNone);
}
bool Type5OpenConfirm2Step(Guest& g, u32_be* s) {
  return OpenStep(g, kType5Dialog, s, kConfirm2.movie, kOpenAnimation, false, false);
}
bool Type5CloseConfirm2Step(Guest& g, u32_be* s) {
  return CloseStep(g, kType5Dialog, s, kConfirm2.movie, kCloseAnimation, Finish::kNone);
}
bool Type5CloseNotice2Step(Guest& g, u32_be* s) {
  return CloseStep(g, kType5Dialog, s, kNotice2.movie, kNoticeCloseAnimation, Finish::kNone);
}
bool Type5MoveCursorStep(Guest& g, u32_be* s) {
  return MoveCursorStep(g, kType5Dialog, s, kConfirm.movie, false);
}
// Type5Dialog's step 9: the sound alone.
bool Type5Step9(Guest& g, u32_be*) {
  PlayMenuSound(g, kSoundAnimation);
  return true;
}

constexpr ScreenStep kType2Steps[] = {
    Type2OpenConfirmStep,   Type2CloseConfirmStep, OpenNoticeStep,        Type2CloseNoticeStep,
    Type2OpenConfirm2Step,  Type2CloseConfirm2Step, OpenNotice2Step,      Type2CloseNotice2Step,
    Type2MoveCursorStep,    Type2MoveCursor2Step};
constexpr ScreenStep kType5Steps[] = {
    Type5OpenConfirmStep,   Type5CloseConfirmStep, OpenNoticeStep,        Type5CloseNoticeStep,
    Type5OpenConfirm2Step,  Type5CloseConfirm2Step, OpenNotice2Step,      Type5CloseNotice2Step,
    Type5MoveCursorStep,    Type5Step9};

// ---- Draw and Update

// Type2Dialog::Draw: the page showing.
void Type2Draw(Guest& g, MessageDispatcher* dispatcher) {
  switch (Pages(kType2Dialog)->page) {
    case 0:
      Type2ConfirmPage(g, dispatcher);
      break;
    case 1:
      Type2NoticePage(g, dispatcher, kNotice);
      break;
    case 2:
      Type2Confirm2Page(g, dispatcher);
      break;
    case 3:
      Type2NoticePage(g, dispatcher, kNotice2);
      break;
  }
}

// Type5Dialog::Draw
void Type5Draw(Guest& g, MessageDispatcher* dispatcher) {
  switch (Pages(kType5Dialog)->page) {
    case 0:
    case 2:
      Type5ConfirmPage(g, dispatcher);
      break;
    case 1:
      Type5NoticePage(g, dispatcher, kNotice);
      break;
    case 3:
      Type5NoticePage(g, dispatcher, kNotice2);
      break;
  }
}

// The dialogs' Update: the step running, else the movie run; then the state
// a close step asked for (9: the dialog closed, posted to the mode).
template <size_t N>
void RunDialogSteps(Guest& g, const DialogBlocks& d, const ScreenStep (&steps)[N]) {
  UiMovie* movie = DialogMovie(d);
  const bool stepped = RunPagesStep(d.pages, [&](int32_t step, u32_be* started) {
    return steps[step](g, started);
  });
  if (!stepped) {
    RunUiMovie(g, movie);
  }
}

// Type2Dialog::Update: message 42 when the dialog has closed.
void Type2Update(Guest& g, FrontEndScreen* machine, MessageDispatcher* dispatcher) {
  constexpr uint32_t kClosed = 42;
  RunDialogSteps(g, kType2Dialog, kType2Steps);
  DialogData* data = Data(kType2Dialog);
  if (data->next_state == DialogData::kNoState) {
    return;
  }
  if (data->next_state == int32_t(kMovieWaitState)) {
    QueueMessage(dispatcher, kClosed);
  }
  machine->machine.state = uint32_t(int32_t(Data(kType2Dialog)->next_state));
  Data(kType2Dialog)->next_state = DialogData::kNoState;
  if (Status() != Type2DialogStatus::kOpening) {
    SetStatus(Type2DialogStatus::kHidden);
  }
}

// Type5Dialog::Update: message 18 when the dialog has closed.
void Type5Update(Guest& g, FrontEndScreen* machine, MessageDispatcher* dispatcher) {
  constexpr uint32_t kClosed = 18;
  RunDialogSteps(g, kType5Dialog, kType5Steps);
  if (Data(kType5Dialog)->next_state == DialogData::kNoState) {
    return;
  }
  machine->machine.state = uint32_t(int32_t(Data(kType5Dialog)->next_state));
  DialogData* data = Data(kType5Dialog);
  if (data->next_state == int32_t(kMovieWaitState)) {
    data->interrupted = 0;
    QueueMessage(dispatcher, kClosed);
    data = Data(kType5Dialog);
  }
  data->next_state = DialogData::kNoState;
}

// ---- The machines

// Type2Dialog::Init: the machine's transitions, on the original's frame.
constexpr Transition kType2DialogTransitions[] = {
    {0, 1, 0x821848B8, 0},                     // OnEnter
    {1, 1, 0x82184340, 2},                     // Dialog::OpenMovies
    {2, 1, 0x82185F38, 0},                     // WaitForMovies
    {4, 1, 0x82184390, 5},                     // Shown
    {5, 1, 0x82185CB8, 0},                     // Draw
    {5, 0, 0x82185D30, 0},                     // Update
    {5, 48, 0x82184D40, 0},                    // Cancel
    {5, 5, Transition::kDoNothing, 8},
    {8, 3, 0x821849D8, 0},                     // Wait
    {9, 34, 0x82184B30, 0},                    // OpenConfirm
    {9, 35, 0x821849F0, 0},                    // OpenNotice
    {9, 36, 0x82184C40, 0},                    // OpenConfirm2
    {9, 37, 0x82184A90, 0},                    // OpenNotice2
    {5, 4, 0x82238B00, 0},                     // Dialog::Leave
    {9, 4, 0x82238B00, 0},
    {7, 4, 0x821842D8, 6},                     // OnLeft
};
constexpr FunctorSlots kType2DialogSlots[] = {
    {580, 612}, {164, 676}, {484, 996}, {228, 740}, {420, 932}, {292, 804}, {548, 1060}, {356, 868},
    {132, 644}, {196, 708}, {260, 772}, {324, 836}, {388, 900}, {452, 964}, {516, 1028}, {100, 1092}};

// Type5Dialog::Init
constexpr Transition kType5DialogTransitions[] = {
    {0, 1, 0x82223378, 0},                     // OnEnter
    {1, 1, 0x82184340, 2},                     // Dialog::OpenMovies
    {2, 1, 0x82224470, 0},                     // WaitForMovies
    {4, 1, Transition::kDoNothing, 5},
    {5, 1, 0x822241F0, 0},                     // Draw
    {5, 0, 0x82224280, 0},                     // Update
    {5, 18, 0x82223360, 0},                    // OnInterrupt
    {8, 3, 0x82274630, 0},                     // ScreenMachine::Wait
    {9, 10, 0x82223590, 0},                    // OpenConfirm
    {9, 11, 0x82223480, 0},                    // OpenNotice
    {9, 12, 0x82223688, 0},                    // OpenConfirm2
    {9, 13, 0x82223508, 0},                    // OpenNotice2
    {5, 4, 0x82238B00, 0},                     // Dialog::Leave
    {9, 4, 0x82238B00, 0},
    {7, 4, 0x822232F8, 6},                     // OnLeft
};
constexpr FunctorSlots kType5DialogSlots[] = {
    {548, 580}, {452, 932}, {196, 676}, {388, 868}, {260, 740}, {516, 996}, {324, 804}, {132, 612},
    {164, 644}, {228, 708}, {292, 772}, {356, 836}, {420, 900}, {484, 964}, {100, 1028}};

bool TakesInput() {
  if (Status() == Type2DialogStatus::kShown) {
    SetStatus(Type2DialogStatus::kAsked);
  }
  return Status() == Type2DialogStatus::kTakingInput;
}

}  // namespace

bool game::Type2DialogTakesInput() { return ::TakesInput(); }

void game::Type2DialogInit(Guest& g, FrontEndScreen* machine) {
  AddTransitionsOnFrame(g, machine, kType2DialogTransitions, kType2DialogSlots, 1168);
}

void game::Type5DialogInit(Guest& g, FrontEndScreen* machine) {
  AddTransitionsOnFrame(g, machine, kType5DialogTransitions, kType5DialogSlots, 1104);
}

#define SBX_TYPE2_DIALOG_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                \
  Guest g(ctx, base);

// The machines' handlers: r3 the machine, r4 the mode's dispatcher.
#define SBX_DIALOG_HANDLER(name, body)                              \
  extern "C" GUEST_FUNC(name) {                                     \
    SBX_TYPE2_DIALOG_FALLBACK(name)                                 \
    [[maybe_unused]] FrontEndScreen* machine = At<FrontEndScreen>(ctx.r3.u32); \
    [[maybe_unused]] MessageDispatcher* dispatcher = At<MessageDispatcher>(ctx.r4.u32); \
    body;                                                           \
  }

// A page: r3 the dispatcher.
#define SBX_DIALOG_PAGE(name, body)                                       \
  extern "C" GUEST_FUNC(name) {                                           \
    SBX_TYPE2_DIALOG_FALLBACK(name)                                       \
    [[maybe_unused]] MessageDispatcher* dispatcher = At<MessageDispatcher>(ctx.r3.u32); \
    body;                                                                 \
  }

// A step: r3 the started word; answers done.
#define SBX_DIALOG_STEP(name, function)                         \
  extern "C" GUEST_FUNC(name) {                                 \
    SBX_TYPE2_DIALOG_FALLBACK(name)                             \
    ctx.r3.u64 = function(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;   \
  }

SBX_DIALOG_HANDLER(sub_821842D8, LeaveDialog(g, kType2Dialog))
SBX_DIALOG_HANDLER(sub_82184390, SetStatus(Type2DialogStatus::kShown))

// Type2Dialog::TakesInput: 1 while the dialog takes input; a dialog just
// shown is marked asked.
extern "C" GUEST_FUNC(sub_821843A0) {
  SBX_TYPE2_DIALOG_FALLBACK(sub_821843A0)
  ctx.r3.u64 = game::Type2DialogTakesInput() ? 1 : 0;
}

SBX_DIALOG_HANDLER(sub_821848B8, EnterDialog(g, kType2Dialog, machine, true))
SBX_DIALOG_HANDLER(sub_821849D8, machine->machine.state = kMovieWaitState;
                   SetStatus(Type2DialogStatus::kHidden))
SBX_DIALOG_HANDLER(sub_821849F0, OpenDialog(g, kType2Dialog, machine, kNotice, false, true))
SBX_DIALOG_HANDLER(sub_82184A90, OpenDialog(g, kType2Dialog, machine, kNotice2, false, true))
SBX_DIALOG_HANDLER(sub_82184B30, OpenDialog(g, kType2Dialog, machine, kConfirm, true, true))
SBX_DIALOG_HANDLER(sub_82184C40, OpenDialog(g, kType2Dialog, machine, kConfirm2, false, true))
SBX_DIALOG_HANDLER(sub_82184D40, Type2Cancel(dispatcher))
SBX_DIALOG_PAGE(sub_82185060, Type2ConfirmPage(g, dispatcher))
SBX_DIALOG_PAGE(sub_82185230, Type2Confirm2Page(g, dispatcher))
SBX_DIALOG_PAGE(sub_82185408, Type2NoticePage(g, dispatcher, kNotice))
SBX_DIALOG_PAGE(sub_82185518, Type2NoticePage(g, dispatcher, kNotice2))
SBX_DIALOG_STEP(sub_82185628, Type2OpenConfirmStep)
SBX_DIALOG_STEP(sub_821856F8, Type2CloseConfirmStep)
SBX_DIALOG_STEP(sub_821857B0, OpenNoticeStep)
SBX_DIALOG_STEP(sub_82185848, Type2CloseNoticeStep)
SBX_DIALOG_STEP(sub_821858F8, Type2OpenConfirm2Step)
SBX_DIALOG_STEP(sub_821859C8, Type2CloseConfirm2Step)
SBX_DIALOG_STEP(sub_82185A80, Type2CloseNotice2Step)
SBX_DIALOG_STEP(sub_82185B30, Type2MoveCursorStep)
SBX_DIALOG_STEP(sub_82185BE8, Type2MoveCursor2Step)
SBX_DIALOG_STEP(sub_82223FC8, OpenNotice2Step)
SBX_DIALOG_HANDLER(sub_82185CB8, Type2Draw(g, dispatcher))
SBX_DIALOG_HANDLER(sub_82185D30, Type2Update(g, machine, dispatcher))
SBX_DIALOG_HANDLER(sub_82185F38, WaitForMovies(kType2Dialog, machine, true))
SBX_DIALOG_HANDLER(sub_82185FE0, game::Type2DialogInit(g, machine))

// Type5Dialog::OnInterrupt (message 18): the page showing closes.
SBX_DIALOG_HANDLER(sub_82223360, Data(kType5Dialog)->interrupted = 1)
SBX_DIALOG_HANDLER(sub_822232F8, LeaveDialog(g, kType5Dialog))
SBX_DIALOG_HANDLER(sub_82223378, EnterDialog(g, kType5Dialog, machine, false))
SBX_DIALOG_HANDLER(sub_82223480, OpenDialog(g, kType5Dialog, machine, kNotice, false, false))
SBX_DIALOG_HANDLER(sub_82223508, OpenDialog(g, kType5Dialog, machine, kNotice2, false, false))
SBX_DIALOG_HANDLER(sub_82223590, OpenDialog(g, kType5Dialog, machine, kConfirm, true, false))
SBX_DIALOG_HANDLER(sub_82223688, OpenDialog(g, kType5Dialog, machine, kConfirm2, false, false))
SBX_DIALOG_PAGE(sub_82223770, Type5ConfirmPage(g, dispatcher))
SBX_DIALOG_PAGE(sub_82223990, Type5NoticePage(g, dispatcher, kNotice))
SBX_DIALOG_PAGE(sub_82223AE8, Type5NoticePage(g, dispatcher, kNotice2))
SBX_DIALOG_STEP(sub_82223C40, Type5OpenConfirmStep)
SBX_DIALOG_STEP(sub_82223D18, Type5CloseConfirmStep)
SBX_DIALOG_STEP(sub_82223DD0, Type5CloseNoticeStep)
SBX_DIALOG_STEP(sub_82223E80, Type5OpenConfirm2Step)
SBX_DIALOG_STEP(sub_82223F18, Type5CloseConfirm2Step)
SBX_DIALOG_STEP(sub_82224060, Type5CloseNotice2Step)
SBX_DIALOG_STEP(sub_82224110, Type5MoveCursorStep)
SBX_DIALOG_STEP(sub_822241C8, Type5Step9)
// Type5Dialog::Draw: r3 the machine, r4 the dispatcher.
SBX_DIALOG_HANDLER(sub_822241F0, Type5Draw(g, dispatcher))
SBX_DIALOG_HANDLER(sub_82224280, Type5Update(g, machine, dispatcher))
SBX_DIALOG_HANDLER(sub_82224470, WaitForMovies(kType5Dialog, machine, false))
SBX_DIALOG_HANDLER(sub_82224508, game::Type5DialogInit(g, machine))
