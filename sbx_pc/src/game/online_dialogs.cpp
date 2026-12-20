// The online mode's two message dialogs:
// Type12Dialog13, a message with yes / no (UI movie 16), and Type12Dialog12,
// a message with OK (UI movie 17). The screen that opens one sets its kind
// (the message shown); the answer goes back as messages 39 (yes or OK), 40
// (no) and 41 (cancelled), then 38 once the window has closed.

#include "game/online_mode.h"

#include "game/menu.h"
#include "game/online_screens.h"
#include "game/save_data.h"
#include "game/type2_screens.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"

namespace game {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using online_mode::Object;

namespace {

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

// Both dialogs' pages and cursor made, as their Creates do.
void MakePagesAndCursor(Guest& g, uint32_t pages_global, uint32_t cursor_global) {
  Global(pages_global) = AllocPages(g, sizeof(ScreenPages));
  Global(cursor_global) = AllocPages(g, sizeof(MenuCursor));
  ScreenPages* pages = Object<ScreenPages>(pages_global);
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = kNoPage;
  pages->pending = kNoPage;
  pages->unknown_24 = 0;
  online_mode::ResetCursor(Object<MenuCursor>(cursor_global), 0, 1);
}

void FreePagesAndCursor(Guest& g, uint32_t pages_global, uint32_t cursor_global) {
  FreePages(g, Global(pages_global));
  FreePages(g, Global(cursor_global));
  Global(pages_global) = 0;
  Global(cursor_global) = 0;
}

using game::online::WaitForMovie;

// Open (states 8 and 9, the opening message): the first page, starting.
void Open(FrontEndScreen* screen, uint32_t pages_global) {
  if (screen->movie_loaded == 0) {
    screen->machine.state = 1;
    return;
  }
  online_mode::ShowPage(Object<ScreenPages>(pages_global), 0);
  screen->machine.state = 4;
}

// Close (the closing message): the movie's animations ended.
void Close(Guest& g, uint32_t movie) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  FinishMovie(g, online_mode::Movie(movie));
}

// Leave (message 4): the movie deleted and every screen told.
void Leave(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher, uint32_t id) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  if (UiMovie* movie = online_mode::Movie(id)) {
    FinishMovie(g, movie);
  }
  DeleteMovie(g, id);
  screen->movie_loaded = 0;
  screen->machine.state = 7;
  QueueMessage(dispatcher, Type12DialogMessage::kLeave);
}

// The window's closing has ended: its closing animation (named) not running.
bool ClosingEnded(Guest& g, uint32_t movie, int32_t named) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  return UiMovieIsNamedActive(online_mode::Movie(movie), named) == 0;  // UiMovie::IsNamedActive
}

// The dialogs' Tick (state 5, message 0): the running transition (`steps`
// for 0 and up, the rest end at once), else the movie unless the closed
// page shows.
template <typename Step>
void Tick(Guest& g, uint32_t pages_global, uint32_t movie, Step step) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  UiMovie* shown = online_mode::Movie(movie);
  ScreenPages* pages = Object<ScreenPages>(pages_global);
  if (pages->pending == kNoPage) {
    if (pages->page != 1) {
      online_mode::RunUiMovie(g, shown);
    }
    return;
  }
  RunPagesStep(pages_global, step);
}

// ---- Type12Dialog13: yes / no

constexpr uint32_t kMovie13 = Type12DialogWords::kDialog13Movie;

ScreenPages* Pages13() { return Object<ScreenPages>(Type12DialogWords::kDialog13Pages); }
MenuCursor* Cursor13() { return Object<MenuCursor>(Type12DialogWords::kDialog13Cursor); }
uint32_t Kind13() { return Global(Type12DialogWords::kDialog13Kind); }

// Each kind's message (-1 none).
constexpr int32_t kTexts13[10] = {45, 41, 42, 10, 54, 41, 42, 55, -1, 46};

// Create (state 0): the pages and cursor; open at once, or wait dormant.
void Create13(Guest& g, Type12Dialog13Screen* screen) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  screen->base.movie_loaded = 0;
  MakePagesAndCursor(g, Type12DialogWords::kDialog13Pages, Type12DialogWords::kDialog13Cursor);
  screen->answered = 0;
  Global(Type12DialogWords::kDialog13Kind) = 0;
  screen->base.machine.state = screen->base.open_at_start != 0 ? 1 : 9;
}

// Destroy (state 7): to the title (14) after a quit.
void Destroy13(Guest& g, Type12Dialog13Screen* screen) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  if (screen->base.unknown_9624 == 1) {
    screen->base.machine.state = 14;
  }
  FreePagesAndCursor(g, Type12DialogWords::kDialog13Pages, Type12DialogWords::kDialog13Cursor);
}

// Cancelled from outside (message 37): no for the first kind, else
// cancelled.
void Cancel13(Type12Dialog13Screen* screen, MessageDispatcher* dispatcher) {
  QueueMessage(dispatcher, Kind13() == 0 ? Type12DialogMessage::kNo : Type12DialogMessage::kCancelled);
  screen->answered = 1;
}

// Page 0: accept answers by the row (yes on row 0); back answers no, or
// cancelled for kinds 3 and 9 (kinds past 9 answer nothing). Once answered,
// the window closes; a move shows the cursor.
void AnswerPage13(Guest& g, Type12Dialog13Screen* screen, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so callees' frames sit as they did.
  MenuCursorUpdate(g, Cursor13());
  if (MenuCursorPressed(g, Cursor13(), kMenuAccept)) {
    PlayMenuSound(g, 0);
    QueueMessage(dispatcher, Cursor13()->row == 0 ? Type12DialogMessage::kYes : Type12DialogMessage::kNo);
    screen->answered = 1;
  } else if (MenuCursorPressed(g, Cursor13(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    const uint32_t kind = Kind13();
    if (kind == 3 || kind == 9) {
      QueueMessage(dispatcher, Type12DialogMessage::kCancelled);
    } else if (kind < 9) {
      QueueMessage(dispatcher, Type12DialogMessage::kNo);
    }
    screen->answered = 1;
  }
  if (screen->answered == 1) {
    PlayMenuSound(g, 5);
    StartTransition(Pages13(), 2, kNoPage, 1);
  }
  if (Cursor13()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(Pages13(), 1, kNoPage, 0);
  }
}

// Page 1: closed: the opener told.
void ClosedPage(MessageDispatcher* dispatcher, uint32_t close) {
  QueueMessage(dispatcher, close);
  QueueMessage(dispatcher, Type12DialogMessage::kClosed);
}

// Transition 0: the kind's texts and the window's opening; kind 3 starts on
// no when the save's word 5 of the options is clear.
bool Open13(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = online_mode::Movie(kMovie13);
  if (*started == 0) {
    const uint32_t kind = Kind13();
    if (kind == 3) {
      online_mode::SetText(g, movie, 1, 3, 0);
      online_mode::SetText(g, movie, 1, 4, 1);
    } else if (kind <= 7 || kind == 9) {
      online_mode::SetText(g, movie, 1, 3, 2);
      online_mode::SetText(g, movie, 1, 4, 3);
    }
    if (Kind13() <= 9 && kTexts13[Kind13()] >= 0) {
      online_mode::SetText(g, movie, -1, 0, uint32_t(kTexts13[Kind13()]));
    }
    PlayNamed(g, movie, 5);
    if (Kind13() == 3 && SaveDataOf(0)->options.unknown_0[5] == 0) {
      MenuCursor* cursor = Cursor13();
      const int32_t row = cursor->row;
      cursor->row = 1;
      cursor->previous_row = row;
    }
    *started = 1;
  }
  return online_mode::RunUiMovie(g, movie) == 0;
}

// Transition 1: the row's highlight.
bool ShowCursor13(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = online_mode::Movie(kMovie13);
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 1);
    UiMovieFinishNamed(g, movie, 2);
    PlayNamed(g, movie, Cursor13()->row + 1);
    LoopNamed(movie, Cursor13()->row + 1);
    *started = 1;
  }
  online_mode::RunUiMovie(g, movie);
  return true;
}

// Transition 2: the window's closing.
bool Closing13(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = online_mode::Movie(kMovie13);
  if (*started == 0) {
    PlayNamed(g, movie, 6);
    *started = 1;
  }
  return online_mode::RunUiMovie(g, movie) == 0;
}

void PageInput13(Guest& g, Type12Dialog13Screen* screen, MessageDispatcher* dispatcher) {
  const uint32_t page = uint32_t(int32_t(Pages13()->page));
  if (page == 0) {
    AnswerPage13(g, screen, dispatcher);
  } else if (page == 1) {
    ClosedPage(dispatcher, Type12DialogMessage::kClose13);
  }
}

void Tick13(Guest& g) {
  Tick(g, Type12DialogWords::kDialog13Pages, kMovie13, [&](int32_t step, u32_be* started) {
    switch (step) {
      case 0:
        return Open13(g, started);
      case 1:
        return ShowCursor13(g, started);
      case 2:
        return Closing13(g, started);
    }
    return true;
  });
}

// Start (state 4): the window opens; kinds 0 to 2, 5 and 6 start on no.
void Start13(Guest& g, Type12Dialog13Screen* screen) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  screen->answered = 0;
  PlayMenuSound(g, 5);
  StartTransition(Pages13(), 0, 1, 0);
  MenuCursor* cursor = Cursor13();
  online_mode::ResetCursor(cursor, 1, 1);
  const int32_t kind = int32_t(Kind13());
  if ((kind >= 0 && kind <= 2) || kind == 5 || kind == 6) {
    const int32_t row = cursor->row;
    cursor->row = 1;
    cursor->previous_row = row;
  }
}

constexpr uint32_t kInitFrame13 = 464;
constexpr Transition kTransitions13[] = {
    {5, Type12DialogMessage::kClose13, 0x8227B5C8, 8},  // Close
    {8, 3, 0x82274630, 0},                         // ScreenMachine::Wait
    {8, 19, 0x8227B578, 0},                        // Open
    {9, 19, 0x8227B578, 0},
    {5, 37, 0x8227B6C8, 0},                        // Cancel
};
constexpr FunctorSlots kSlots13[] = {{228, 260}, {196, 356}, {132, 292}, {164, 324}, {100, 388}};

// ---- Type12Dialog12: OK

constexpr uint32_t kMovie12 = Type12DialogWords::kDialog12Movie;

ScreenPages* Pages12() { return Object<ScreenPages>(Type12DialogWords::kDialog12Pages); }
MenuCursor* Cursor12() { return Object<MenuCursor>(Type12DialogWords::kDialog12Cursor); }
uint32_t Kind12() { return Global(Type12DialogWords::kDialog12Kind); }

constexpr uint32_t kTexts12[15] = {35, 38, 35, 40, 38, 43, 43, 44, 57, 47, 56, 95, 53, 53, 91};

void Create12(Guest& g, Type12Dialog12Screen* screen) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  screen->base.movie_loaded = 0;
  MakePagesAndCursor(g, Type12DialogWords::kDialog12Pages, Type12DialogWords::kDialog12Cursor);
  screen->answered = 0;
  screen->closing = 0;
  Global(Type12DialogWords::kDialog12Kind) = 0;
  screen->base.machine.state = screen->base.open_at_start != 0 ? 1 : 9;
}

void Destroy12(Guest& g, Type12Dialog12Screen* screen) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  if (screen->base.unknown_9624 == 1) {
    screen->base.machine.state = 14;
  }
  FreePagesAndCursor(g, Type12DialogWords::kDialog12Pages, Type12DialogWords::kDialog12Cursor);
}

// Once answered, the window closes (page 3's input, and page 0's).
void CloseIfAnswered(Guest& g, Type12Dialog12Screen* screen) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  if (screen->answered == 0) {
    return;
  }
  PlayMenuSound(g, 5);
  StartTransition(Pages12(), 1, kNoPage, 1);
}

// Page 0: accept or back answers OK.
void AnswerPage12(Guest& g, Type12Dialog12Screen* screen, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so callees' frames sit as they did.
  if (MenuCursorPressed(g, Cursor12(), kMenuAccept) || MenuCursorPressed(g, Cursor12(), kMenuCancel)) {
    PlayMenuSound(g, 0);
    QueueMessage(dispatcher, Type12DialogMessage::kYes);
    screen->answered = 1;
  }
  if (screen->answered == 1) {
    PlayMenuSound(g, 5);
    StartTransition(Pages12(), 1, kNoPage, 1);
  }
}

// Message 42: OK given from outside (unless already answered).
void AnswerFromOutside12(Type12Dialog12Screen* screen, MessageDispatcher* dispatcher) {
  if (screen->answered != 0) {
    return;
  }
  QueueMessage(dispatcher, Type12DialogMessage::kYes);
  StartTransition(Pages12(), 1, kNoPage, 1);
}

// Message 37: cancelled from outside.
void Cancel12(Type12Dialog12Screen* screen, MessageDispatcher* dispatcher) {
  QueueMessage(dispatcher, Type12DialogMessage::kCancelled);
  screen->answered = 1;
}

// Transition 0: the kind's text and the window's opening.
bool Open12(Guest& g, Type12Dialog12Screen* screen, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = online_mode::Movie(kMovie12);
  if (*started == 0) {
    const uint32_t kind = Kind12();
    if (kind <= 14) {
      online_mode::SetText(g, movie, -1, 0, kTexts12[kind]);
    }
    PlayNamed(g, movie, 2);
    screen->closing = 0;
    *started = 1;
  }
  return online_mode::RunUiMovie(g, movie) == 0;
}

// Transition 1: the window's closing.
bool Closing12(Guest& g, Type12Dialog12Screen* screen, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = online_mode::Movie(kMovie12);
  if (*started == 0) {
    PlayNamed(g, movie, 3);
    screen->closing = 1;
    *started = 1;
  }
  return online_mode::RunUiMovie(g, movie) == 0;
}

void PageInput12(Guest& g, Type12Dialog12Screen* screen, MessageDispatcher* dispatcher) {
  const uint32_t page = uint32_t(int32_t(Pages12()->page));
  if (page == 0) {
    AnswerPage12(g, screen, dispatcher);
  } else if (page == 1) {
    ClosedPage(dispatcher, Type12DialogMessage::kClose12);
  } else if (page == 3) {
    CloseIfAnswered(g, screen);
  }
}

void Tick12(Guest& g, Type12Dialog12Screen* screen) {
  Tick(g, Type12DialogWords::kDialog12Pages, kMovie12, [&](int32_t step, u32_be* started) {
    switch (step) {
      case 0:
        return Open12(g, screen, started);
      case 1:
        return Closing12(g, screen, started);
    }
    return true;
  });
}

// Start (state 4): the window opens; kinds 7, 9 and 13 wait on page 3 for
// the answer from outside.
void Start12(Guest& g, Type12Dialog12Screen* screen) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  screen->answered = 0;
  screen->closing = 0;
  PlayMenuSound(g, 5);
  const uint32_t kind = Kind12();
  const int32_t next = (kind == 7 || kind == 9 || kind == 13) ? 3 : 0;
  StartTransition(Pages12(), 0, kNoPage, next);
}

constexpr uint32_t kInitFrame12 = 528;
constexpr Transition kTransitions12[] = {
    {5, Type12DialogMessage::kClose12, 0x8227C458, 8},  // Close
    {5, 42, 0x8227C498, 0},                        // AnswerFromOutside
    {8, 3, 0x82274630, 0},                         // ScreenMachine::Wait
    {8, 18, 0x8227C408, 0},                        // Open
    {9, 18, 0x8227C408, 0},
    {5, 37, 0x8227C5E8, 0},                        // Cancel
};
constexpr FunctorSlots kSlots12[] = {{260, 292}, {164, 356}, {228, 420},
                                     {132, 324}, {196, 388}, {100, 452}};

// ---- Type12Dialog10: the online wait notice (UI movie 40), closed from
// outside (message 37): on page 0 once shown 30 ticks, on page 2 at once.

constexpr uint32_t kMovie10 = Type12DialogWords::kDialog10Movie;
constexpr uint32_t kMinShownTicks = 30;

struct NoticeMessage {
  static constexpr uint32_t kClosed = 30;  // To the opener, then 38.
};

ScreenPages* Pages10() { return Object<ScreenPages>(Type12DialogWords::kDialog10Pages); }
uint32_t Kind10() { return Global(Type12DialogWords::kDialog10Kind); }

// Each kind's message (kinds past 8 none).
constexpr uint32_t kTexts10[9] = {34, 37, 44, 34, 39, 37, 44, 44, 47};

// The window closes (transition 2, then the closed page).
void StartClosing10(Guest& g) {
  PlayMenuSound(g, 5);
  StartTransition(Pages10(), 2, kNoPage, 1);
}

// Create (state 0): the pages and a cursor; open at once, or wait dormant.
void Create10(Guest& g, Type12Dialog10Screen* screen) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  screen->base.movie_loaded = 0;
  MakePagesAndCursor(g, Type12DialogWords::kDialog10Pages, Type12DialogWords::kDialog10Cursor);
  screen->shown_ticks = 0;
  screen->close_asked = 0;
  Global(Type12DialogWords::kDialog10Kind) = 0;
  screen->base.machine.state = screen->base.open_at_start != 0 ? 1 : 9;
}

// Destroy (state 7): to the title (14) after a quit.
void Destroy10(Guest& g, Type12Dialog10Screen* screen) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  if (screen->base.unknown_9624 == 1) {
    screen->base.machine.state = 14;
  }
  FreePagesAndCursor(g, Type12DialogWords::kDialog10Pages, Type12DialogWords::kDialog10Cursor);
}

// Page 0: closes once asked and shown 30 ticks.
void WaitPage10(Guest& g, Type12Dialog10Screen* screen) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  if (screen->close_asked == 1 && screen->shown_ticks >= kMinShownTicks) {
    StartClosing10(g);
  }
  if (screen->shown_ticks < kMinShownTicks) {
    screen->shown_ticks = screen->shown_ticks + 1;
  }
}

// Page 2: closes once asked.
void ClosePage10(Guest& g, Type12Dialog10Screen* screen) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  if (screen->close_asked != 0) {
    StartClosing10(g);
  }
}

// Page 1: closed: the opener told.
void ClosedPage10(MessageDispatcher* dispatcher) {
  QueueMessage(dispatcher, NoticeMessage::kClosed);
  QueueMessage(dispatcher, Type12DialogMessage::kClosed);
}

void PageInput10(Guest& g, Type12Dialog10Screen* screen, MessageDispatcher* dispatcher) {
  switch (uint32_t(int32_t(Pages10()->page))) {
    case 0:
      WaitPage10(g, screen);
      break;
    case 1:
      ClosedPage10(dispatcher);
      break;
    case 2:
      ClosePage10(g, screen);
      break;
    default:
      break;
  }
}

// Transition 0: the kind's text and the window's opening.
bool Open10(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = online_mode::Movie(kMovie10);
  if (*started == 0) {
    const uint32_t kind = Kind10();
    if (kind <= 8) {
      online_mode::SetText(g, movie, -1, 0, kTexts10[kind]);
    }
    PlayNamed(g, movie, 5);
    *started = 1;
  }
  return online_mode::RunUiMovie(g, movie) == 0;
}

// Transition 1: the waiting animation, looping.
bool Wait10(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = online_mode::Movie(kMovie10);
  if (*started == 0) {
    PlayNamed(g, movie, 0);
    LoopNamed(movie, 0);
    *started = 1;
  }
  online_mode::RunUiMovie(g, movie);
  return true;
}

// Transition 2: the window's closing.
bool Closing10(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so callees' frames sit as they did.
  UiMovie* movie = online_mode::Movie(kMovie10);
  if (*started == 0) {
    PlayNamed(g, movie, 6);
    *started = 1;
  }
  return online_mode::RunUiMovie(g, movie) == 0;
}

void Tick10(Guest& g) {
  Tick(g, Type12DialogWords::kDialog10Pages, kMovie10, [&](int32_t step, u32_be* started) {
    switch (step) {
      case 0:
        return Open10(g, started);
      case 1:
        return Wait10(g, started);
      case 2:
        return Closing10(g, started);
    }
    return true;
  });
}

// Start (state 4): the window opens, then waits (transition 1) on page 0,
// or on page 2 for kinds 7 and 8.
void Start10(Guest& g, Type12Dialog10Screen* screen) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  screen->shown_ticks = 0;
  screen->close_asked = 0;
  PlayMenuSound(g, 5);
  const uint32_t kind = Kind10();
  StartTransition(Pages10(), 0, 1, (kind == 7 || kind == 8) ? 2 : 0);
}

constexpr uint32_t kInitFrame10 = 464;
constexpr Transition kTransitions10[] = {
    {5, NoticeMessage::kClosed, 0x82285340, 8},  // Close
    {8, 3, 0x82274630, 0},                        // ScreenMachine::Wait
    {8, 16, 0x822852F0, 0},                       // Open
    {9, 16, 0x822852F0, 0},
    {5, 37, 0x82274418, 0},                       // AskClose (type12_mode.cpp)
};
constexpr FunctorSlots kSlots10[] = {{228, 260}, {196, 356}, {132, 292}, {164, 324}, {100, 388}};

}  // namespace

// Type12Dialog10::InitStates (sub_822858F8): the common transitions (id 10),
// then its own, on the original's frame.
void InitType12Dialog10(Guest& g, Type12Dialog10Screen* screen) {
  guest::StackFrame frame(g.ctx, kInitFrame10);
  AddType12CommonTransitions(g, &screen->base.machine, 10, AddressOf(screen));
  AddTransitionsOnFrame(g, &screen->base.machine, AddressOf(screen), kTransitions10, kSlots10,
                        kCallerFrame);
}

// Type12Dialog13::InitStates (sub_8227BF40): the common transitions (id 13),
// then its own, on the original's frame.
void InitType12Dialog13(Guest& g, Type12Dialog13Screen* screen) {
  guest::StackFrame frame(g.ctx, kInitFrame13);
  AddType12CommonTransitions(g, &screen->base.machine, 13, AddressOf(screen));
  AddTransitionsOnFrame(g, &screen->base.machine, AddressOf(screen), kTransitions13, kSlots13,
                        kCallerFrame);
}

void InitType12Dialog12(Guest& g, Type12Dialog12Screen* screen) {
  guest::StackFrame frame(g.ctx, kInitFrame12);
  AddType12CommonTransitions(g, &screen->base.machine, 12, AddressOf(screen));
  AddTransitionsOnFrame(g, &screen->base.machine, AddressOf(screen), kTransitions12, kSlots12,
                        kCallerFrame);
}

bool Type12Dialog13Interruptible(Guest& g, Type12Dialog13Screen* screen) {
  return screen->answered != 0 && ClosingEnded(g, kMovie13, 6);
}

bool Type12Dialog12Interruptible(Guest& g, Type12Dialog12Screen* screen) {
  return screen->closing != 0 && ClosingEnded(g, kMovie12, 3);
}

}  // namespace game

using game::FrontEndScreen;
using game::MessageDispatcher;
using game::Type12Dialog10Screen;
using game::Type12Dialog12Screen;
using game::Type12Dialog13Screen;
using guest::At;
using guest::u32_be;

namespace {
Type12Dialog13Screen* Screen13(uint32_t address) { return At<Type12Dialog13Screen>(address); }
Type12Dialog12Screen* Screen12(uint32_t address) { return At<Type12Dialog12Screen>(address); }
Type12Dialog10Screen* Screen10(uint32_t address) { return At<Type12Dialog10Screen>(address); }
MessageDispatcher* DispatcherAt(uint32_t address) { return At<MessageDispatcher>(address); }
}  // namespace

// Type12Dialog13's handlers: r3 the screen, r4 the dispatcher.
extern "C" GUEST_FUNC(sub_8227B3B0) {  // OpenMovie
  SBX_ONLINE_MODE_FALLBACK(sub_8227B3B0)
  ctx.r3.u64 = game::UiMoviesOpen(g, game::Type12DialogWords::kDialog13Movie,
                      game::Type12DialogWords::kDialog13Asset);  // UiMovies::Open
}

extern "C" GUEST_FUNC(sub_8227B3C0) {  // Create
  SBX_ONLINE_MODE_FALLBACK(sub_8227B3C0)
  game::Create13(g, Screen13(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227B4A0) {  // Destroy
  SBX_ONLINE_MODE_FALLBACK(sub_8227B4A0)
  game::Destroy13(g, Screen13(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227B520) {  // WaitForMovie
  SBX_ONLINE_MODE_FALLBACK(sub_8227B520)
  game::WaitForMovie(&Screen13(ctx.r3.u32)->base, game::Type12DialogWords::kDialog13Movie);
}

extern "C" GUEST_FUNC(sub_8227B578) {  // Open
  SBX_ONLINE_MODE_FALLBACK(sub_8227B578)
  game::Open(&Screen13(ctx.r3.u32)->base, game::Type12DialogWords::kDialog13Pages);
}

extern "C" GUEST_FUNC(sub_8227B5C8) {  // Close
  SBX_ONLINE_MODE_FALLBACK(sub_8227B5C8)
  game::Close(g, game::Type12DialogWords::kDialog13Movie);
}

extern "C" GUEST_FUNC(sub_8227B608) {  // Leave
  SBX_ONLINE_MODE_FALLBACK(sub_8227B608)
  game::Leave(g, &Screen13(ctx.r3.u32)->base, DispatcherAt(ctx.r4.u32),
              game::Type12DialogWords::kDialog13Movie);
}

extern "C" GUEST_FUNC(sub_8227B6C8) {  // Cancel
  SBX_ONLINE_MODE_FALLBACK(sub_8227B6C8)
  game::Cancel13(Screen13(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227B738) {  // AnswerPage
  SBX_ONLINE_MODE_FALLBACK(sub_8227B738)
  game::AnswerPage13(g, Screen13(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227B938) {  // ClosedPage
  SBX_ONLINE_MODE_FALLBACK(sub_8227B938)
  game::ClosedPage(DispatcherAt(ctx.r4.u32), 33);
}

// The transitions: r3 the screen, r4 the pages' started word; r3 returned.
extern "C" GUEST_FUNC(sub_8227B9E0) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227B9E0)
  ctx.r3.u64 = game::Open13(g, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8227BB78) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227BB78)
  ctx.r3.u64 = game::ShowCursor13(g, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8227BC28) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227BC28)
  ctx.r3.u64 = game::Closing13(g, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8227BCB8) {  // Interruptible
  SBX_ONLINE_MODE_FALLBACK(sub_8227BCB8)
  ctx.r3.u64 = game::Type12Dialog13Interruptible(g, Screen13(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8227BD20) {  // PageInput
  SBX_ONLINE_MODE_FALLBACK(sub_8227BD20)
  game::PageInput13(g, Screen13(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227BD48) {  // Tick
  SBX_ONLINE_MODE_FALLBACK(sub_8227BD48)
  game::Tick13(g);
}

extern "C" GUEST_FUNC(sub_8227BE60) {  // Start
  SBX_ONLINE_MODE_FALLBACK(sub_8227BE60)
  game::Start13(g, Screen13(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227BF40) {  // InitStates
  SBX_ONLINE_MODE_FALLBACK(sub_8227BF40)
  game::InitType12Dialog13(g, Screen13(ctx.r3.u32));
}

// Type12Dialog12's handlers.
extern "C" GUEST_FUNC(sub_8227C1D8) {  // OpenMovie
  SBX_ONLINE_MODE_FALLBACK(sub_8227C1D8)
  ctx.r3.u64 = game::UiMoviesOpen(g, game::Type12DialogWords::kDialog12Movie, 22559u);
}

extern "C" GUEST_FUNC(sub_8227C1E8) {  // CloseIfAnswered (page 3)
  SBX_ONLINE_MODE_FALLBACK(sub_8227C1E8)
  game::CloseIfAnswered(g, Screen12(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227C248) {  // Create
  SBX_ONLINE_MODE_FALLBACK(sub_8227C248)
  game::Create12(g, Screen12(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227C330) {  // Destroy
  SBX_ONLINE_MODE_FALLBACK(sub_8227C330)
  game::Destroy12(g, Screen12(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227C3B0) {  // WaitForMovie
  SBX_ONLINE_MODE_FALLBACK(sub_8227C3B0)
  game::WaitForMovie(&Screen12(ctx.r3.u32)->base, game::Type12DialogWords::kDialog12Movie);
}

extern "C" GUEST_FUNC(sub_8227C408) {  // Open
  SBX_ONLINE_MODE_FALLBACK(sub_8227C408)
  game::Open(&Screen12(ctx.r3.u32)->base, game::Type12DialogWords::kDialog12Pages);
}

extern "C" GUEST_FUNC(sub_8227C458) {  // Close
  SBX_ONLINE_MODE_FALLBACK(sub_8227C458)
  game::Close(g, game::Type12DialogWords::kDialog12Movie);
}

extern "C" GUEST_FUNC(sub_8227C498) {  // AnswerFromOutside
  SBX_ONLINE_MODE_FALLBACK(sub_8227C498)
  game::AnswerFromOutside12(Screen12(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227C528) {  // Leave
  SBX_ONLINE_MODE_FALLBACK(sub_8227C528)
  game::Leave(g, &Screen12(ctx.r3.u32)->base, DispatcherAt(ctx.r4.u32),
              game::Type12DialogWords::kDialog12Movie);
}

extern "C" GUEST_FUNC(sub_8227C5E8) {  // Cancel
  SBX_ONLINE_MODE_FALLBACK(sub_8227C5E8)
  game::Cancel12(Screen12(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227C640) {  // AnswerPage
  SBX_ONLINE_MODE_FALLBACK(sub_8227C640)
  game::AnswerPage12(g, Screen12(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227C728) {  // ClosedPage
  SBX_ONLINE_MODE_FALLBACK(sub_8227C728)
  game::ClosedPage(DispatcherAt(ctx.r4.u32), 32);
}

extern "C" GUEST_FUNC(sub_8227C7D0) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227C7D0)
  ctx.r3.u64 = game::Open12(g, Screen12(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8227C8F0) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227C8F0)
  ctx.r3.u64 = game::Closing12(g, Screen12(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8227C970) {  // Interruptible
  SBX_ONLINE_MODE_FALLBACK(sub_8227C970)
  ctx.r3.u64 = game::Type12Dialog12Interruptible(g, Screen12(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8227C9D8) {  // PageInput
  SBX_ONLINE_MODE_FALLBACK(sub_8227C9D8)
  game::PageInput12(g, Screen12(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227CA08) {  // Tick
  SBX_ONLINE_MODE_FALLBACK(sub_8227CA08)
  game::Tick12(g, Screen12(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227CB08) {  // Start
  SBX_ONLINE_MODE_FALLBACK(sub_8227CB08)
  game::Start12(g, Screen12(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227CBB8) {  // InitStates
  SBX_ONLINE_MODE_FALLBACK(sub_8227CBB8)
  game::InitType12Dialog12(g, Screen12(ctx.r3.u32));
}

// Type12Dialog10's handlers: r3 the screen, r4 the dispatcher.
extern "C" GUEST_FUNC(sub_82285028) {  // OpenMovie
  SBX_ONLINE_MODE_FALLBACK(sub_82285028)
  ctx.r3.u64 = game::UiMoviesOpen(g, game::Type12DialogWords::kDialog10Movie,
                      game::Type12DialogWords::kDialog10Asset);  // UiMovies::Open
}

extern "C" GUEST_FUNC(sub_82285038) {  // WaitPage (page 0)
  SBX_ONLINE_MODE_FALLBACK(sub_82285038)
  game::WaitPage10(g, Screen10(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822850C8) {  // ClosePage (page 2)
  SBX_ONLINE_MODE_FALLBACK(sub_822850C8)
  game::ClosePage10(g, Screen10(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82285130) {  // Create
  SBX_ONLINE_MODE_FALLBACK(sub_82285130)
  game::Create10(g, Screen10(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82285218) {  // Destroy
  SBX_ONLINE_MODE_FALLBACK(sub_82285218)
  game::Destroy10(g, Screen10(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82285298) {  // WaitForMovie
  SBX_ONLINE_MODE_FALLBACK(sub_82285298)
  game::WaitForMovie(&Screen10(ctx.r3.u32)->base, game::Type12DialogWords::kDialog10Movie);
}

extern "C" GUEST_FUNC(sub_822852F0) {  // Open
  SBX_ONLINE_MODE_FALLBACK(sub_822852F0)
  game::Open(&Screen10(ctx.r3.u32)->base, game::Type12DialogWords::kDialog10Pages);
}

extern "C" GUEST_FUNC(sub_82285340) {  // Close
  SBX_ONLINE_MODE_FALLBACK(sub_82285340)
  game::Close(g, game::Type12DialogWords::kDialog10Movie);
}

extern "C" GUEST_FUNC(sub_82285380) {  // Leave
  SBX_ONLINE_MODE_FALLBACK(sub_82285380)
  game::Leave(g, &Screen10(ctx.r3.u32)->base, DispatcherAt(ctx.r4.u32),
              game::Type12DialogWords::kDialog10Movie);
}

extern "C" GUEST_FUNC(sub_82285440) {  // ClosedPage (page 1)
  SBX_ONLINE_MODE_FALLBACK(sub_82285440)
  game::ClosedPage10(DispatcherAt(ctx.r4.u32));
}

// The transitions: r4 the started word; return r3.
extern "C" GUEST_FUNC(sub_822854E8) {  // Open
  SBX_ONLINE_MODE_FALLBACK(sub_822854E8)
  ctx.r3.u64 = game::Open10(g, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_822855E8) {  // Wait
  SBX_ONLINE_MODE_FALLBACK(sub_822855E8)
  ctx.r3.u64 = game::Wait10(g, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82285680) {  // Closing
  SBX_ONLINE_MODE_FALLBACK(sub_82285680)
  ctx.r3.u64 = game::Closing10(g, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82285710) {  // PageInput
  SBX_ONLINE_MODE_FALLBACK(sub_82285710)
  game::PageInput10(g, Screen10(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82285740) {  // Tick
  SBX_ONLINE_MODE_FALLBACK(sub_82285740)
  game::Tick10(g);
}

extern "C" GUEST_FUNC(sub_82285858) {  // Start
  SBX_ONLINE_MODE_FALLBACK(sub_82285858)
  game::Start10(g, Screen10(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822858F8) {  // InitStates
  SBX_ONLINE_MODE_FALLBACK(sub_822858F8)
  game::InitType12Dialog10(g, Screen10(ctx.r3.u32));
}
