// The garage's race menu ("course in": the race kinds, events and variants;
// --native_race_screens).

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/menu.h"
#include "game/save_data.h"
#include "game/mode_tick.h"
#include "game/input.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/game_modes.h"
#include "game/sound_layer.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"

#include <array>
#include <cstring>

SBX_SETTING_DECLARE(bool, native_race_screens);

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;

bool On() { return SBX_GET(native_race_screens); }

// One of the event page's events.
struct RaceMenuEvent {
  i32_be kind;  // Picks the race (StartEvent).
  i32_be unknown_4;  // 0 to 2.
};
GUEST_SIZE(RaceMenuEvent, 8);

// An event's variants (-1 none).
struct RaceMenuVariants {
  i32_be first;
  i32_be second;
};
GUEST_SIZE(RaceMenuVariants, 8);

// The race menu: its machine and its pages' fields.
struct RaceMenu {
  static constexpr int kEvents = 15;

  StateTable machine;
  u32_be movie_loaded;
  u32_be waits_for_open;  // Loads, then waits in state 9.
  u32_be deletes_movies;  // On unload.
  uint8_t unknown_9620[20];
  i32_be page;
  i32_be previous_page;
  i32_be row;  // The page's selected row.
  u32_be unknown_9652;
  i32_be unknown_9656[15];  // A list (two entries from Create), by unknown_9720.
  i32_be unknown_9716;  // The event the list last settled on.
  u32_be unknown_9720;
  i32_be race_base;  // StartEvent's race numbers start here.
  u32_be unknown_9728;
  i32_be page_history[11];  // The pages Back returns to, by depth.
  uint8_t depth;
  uint8_t unknown_9777[3];
  u32_be refresh;  // Set when the page changed.
  u32_be input_enabled;  // The pages run (0 while the confirmation is up).
  u32_be answered;  // The confirmation dialog was answered.
  u32_be leave_kind;  // 1: back to the garage (mode 1 after a movie).
  u32_be backed_out;
  u32_be unknown_9800;
  u32_be unknown_9804;
  u32_be leave_message;  // Posted on leaving to the garage's hub.
  u32_be intro_played;  // The page's opening animations ran.
  i16_be unknown_9816;
  uint8_t unknown_9818[2];
  i32_be kind;  // The kind page's row (0 to 2).
  i32_be previous_kind;
  i32_be event;  // The selected entry of `events`.
  i32_be previous_event;
  u32_be event_scroll;  // The list scrolled: 1 up, 2 down.
  i32_be first_event;
  i32_be last_event;  // The event range (SetEventRange): the list's last event,
  i32_be unknown_9848;  // and the events below this one have variants.
  RaceMenuEvent events[kEvents];
  i32_be event_row;  // The event list's highlighted row (0 to 2).
  i32_be previous_event_row;
  RaceMenuVariants variants[kEvents];  // By event.
  i32_be variant;  // The variant page's row (0, or 1 for the second).
  i32_be previous_variant;
  u32_be declined;  // The confirmation's answer was no.
  uint8_t save_bytes_8[20];  // A copy of the save's bytes 8 to 27.
  u32_be unknown_10132;  // The save's unknown_6116.
  i32_be day;  // The save's day, at most 999 (day 2 leaves through a movie).
  i32_be weekday;  // The save's day modulo 7.
  u32_be save;  // The SaveData the race is set up in.
  u32_be event_flags;  // Which range of events (SetEventRange).
};
GUEST_OFFSET(RaceMenu, movie_loaded, 9608);
GUEST_OFFSET(RaceMenu, page, 9640);
GUEST_OFFSET(RaceMenu, unknown_9656, 9656);
GUEST_OFFSET(RaceMenu, race_base, 9724);
GUEST_OFFSET(RaceMenu, page_history, 9732);
GUEST_OFFSET(RaceMenu, depth, 9776);
GUEST_OFFSET(RaceMenu, refresh, 9780);
GUEST_OFFSET(RaceMenu, answered, 9788);
GUEST_OFFSET(RaceMenu, leave_message, 9808);
GUEST_OFFSET(RaceMenu, unknown_9816, 9816);
GUEST_OFFSET(RaceMenu, kind, 9820);
GUEST_OFFSET(RaceMenu, first_event, 9840);
GUEST_OFFSET(RaceMenu, events, 9852);
GUEST_OFFSET(RaceMenu, event_row, 9972);
GUEST_OFFSET(RaceMenu, variants, 9980);
GUEST_OFFSET(RaceMenu, variant, 10100);
GUEST_OFFSET(RaceMenu, declined, 10108);
GUEST_OFFSET(RaceMenu, save_bytes_8, 10112);
GUEST_OFFSET(RaceMenu, day, 10136);
GUEST_OFFSET(RaceMenu, save, 10144);
GUEST_OFFSET(RaceMenu, event_flags, 10148);

constexpr int32_t kRaceMenuMovie = 1;
constexpr uint32_t kRaceMenuAsset = 22545;

// The menu's two page objects.
constexpr uint32_t kListPages = 0x826C7EAC;
constexpr uint32_t kDialogPages = 0x826C7EB0;
constexpr uint32_t kRaceMenuCursor = 0x826C7EB4;  // A MenuCursor (the kind page's).
constexpr int32_t kRaceMenuMovie2 = 16;

// The boot mode's movie list (the movies, then the mode after them).
constexpr uint32_t kBootMovies = 0x826B588C;
constexpr uint32_t kFadeInPasses = 0x82001BE4;
constexpr uint32_t kFadeOutPasses = 0x82001BE8;

constexpr uint32_t kMemRelease = 0x8000;

constexpr uint32_t kStarting = 10;
constexpr uint32_t kDormant = 9;

// RaceMenu::OpenMovie (sub_82186848)
void OpenRaceMenuMovie(Guest& g, RaceMenu* menu) {
  g.Call(sub_8211E9C8, uint32_t(kRaceMenuMovie), kRaceMenuAsset);  // UiMovies::Open
  menu->movie_loaded = 0;
}

// RaceMenu::Back (sub_82186888): one page back; the dialog's pages closed.
void RaceMenuBack(RaceMenu* menu) {
  menu->depth = uint8_t(menu->depth - 1);
  const int32_t page = *guest::Element<i32_be>(AddressOf(menu->page_history), menu->depth);
  menu->page = page;
  ScreenPagesInit(At<ScreenPages>(*At<u32_be>(kListPages)), page);
  ScreenPagesInit(At<ScreenPages>(*At<u32_be>(kDialogPages)), -1);
  menu->refresh = 1;
}

// RaceMenu::OnYes and OnNo (sub_82187458, sub_821874B0): the answer, kept in
// the save's options too.
void AnswerRaceMenu(RaceMenu* menu, bool yes) {
  menu->answered = 1;
  SaveDataOf(0)->options.unknown_0[5] = yes ? 1 : 0;
  menu->declined = yes ? 0 : 1;
}

// RaceMenu::LeaveToHub (sub_82188DE8)
void LeaveRaceMenuToHub(RaceMenu* menu, MessageDispatcher* dispatcher) {
  QueueMessage(dispatcher, menu->leave_message);
  menu->machine.state = kDormant;
}

void RaceMenuStartEvent(Guest& g, RaceMenu* menu);

// RaceMenu::StartPage (sub_82189980): once the fades are done the event
// starts.
void RaceMenuStartPage(Guest& g, RaceMenu* menu) {
  if (!FadesDone()) {
    return;
  }
  RaceMenuStartEvent(g, menu);
  menu->machine.state = kStarting;
}


ScreenPages* ListPages() { return At<ScreenPages>(*At<u32_be>(kListPages)); }

// RaceMenu::OnBack (sub_821867A0): from the variant page (5) or the event
// page (4) the close animation (step 12), then back to it.
void RaceMenuOnBack(RaceMenu* menu) {
  menu->backed_out = 1;
  menu->declined = 0;
  const int32_t page = menu->previous_page;
  if (page == 5) {
    menu->page = page;
    menu->refresh = 1;
    menu->previous_variant = menu->variant;
    StartTransition(ListPages(), 12, page, page);
  } else if (page == 4) {
    menu->variant = 0;
    menu->previous_variant = 0;
    menu->page = page;
    menu->refresh = 1;
    StartTransition(ListPages(), 12, 3, page);
  }
}

// RaceMenu::WaitForMovie (sub_82186F40)
void WaitForRaceMenuMovie(RaceMenu* menu) {
  if (menu->movie_loaded == 0 && UiMoviesIsLoaded(kRaceMenuMovie)) {
    menu->movie_loaded = 1;
  }
  if (menu->movie_loaded != 0) {
    menu->refresh = 1;
    menu->machine.state = menu->waits_for_open != 0 ? kDormant : 4;
  }
}

// RaceMenu::SetEventRange (sub_82186FC0): the range by the event flags.
void SetEventRange(RaceMenu* menu) {
  const uint32_t flags = menu->event_flags;
  menu->first_event = 0;
  if ((flags & 0x20) != 0) {
    menu->last_event = 14;
    menu->unknown_9848 = 9;
  } else if ((flags & 0x0C) != 0) {
    menu->last_event = 12;
    menu->unknown_9848 = 8;
  } else if ((flags & 0x10) != 0) {
    menu->last_event = 7;
    menu->unknown_9848 = 5;
  } else {
    menu->last_event = 5;
    menu->unknown_9848 = 4;
  }
}

// RaceMenu::Unload (sub_82188D70): movie 1 finished; both movies deleted
// when the menu deletes them.
void UnloadRaceMenu(Guest& g, RaceMenu* menu) {
  UiMovieFinishAll(g, FindMovie(kRaceMenuMovie));
  if (menu->deletes_movies != 0) {
    UiMoviesDelete(g, kRaceMenuMovie);
    UiMoviesDelete(g, kRaceMenuMovie2);
    menu->movie_loaded = 0;
  }
}

// RaceMenu::OnDialogClosed (sub_82187508): after an answer the fade out and
// page 10.
void RaceMenuDialogClosed(Guest& g, RaceMenu* menu) {
  UiMovie* movie = FindMovie(kRaceMenuMovie);
  if (menu->answered != 0) {
    ScreenFadesFadeOut(int32_t(*At<i32_be>(kFadeOutPasses)), 0, 0, 0, 0);
    g.Call(sub_8211E378, movie, 0u);  // UiMovie::Run
    menu->page = 10;
    ScreenPages* pages = ListPages();
    if (pages->page != 10) {
      pages->unknown_8 = pages->page;
    }
    pages->page = 10;
    pages->pending = -1;
    pages->pending_after = -1;
  }
  menu->input_enabled = 1;
}

// RaceMenu::Transition12 (sub_82188CB0): scene 10's loop restarted, the step
// finished at once.
void RaceMenuTransition12(Guest& g) {
  UiMovie* movie = FindMovie(kRaceMenuMovie);
  g.Call(sub_8211DFF8, movie, 10, 0);                  // UiMovie::Finish
  g.Call(sub_8211DB38, movie, 10, 0, 0u, 0u, 0u, 0u);  // UiMovie::Play
  g.Call(sub_8211DF98, movie, 10, 0);                  // UiMovie::Loop
  FinishTransition(ListPages());
}

// RaceMenu::Destroy (sub_82186E48): the blocks freed; the next state by how
// it was left (a movie first: the boot mode, then the garage or mode 5).
void DestroyRaceMenu(Guest& g, RaceMenu* menu) {
  for (uint32_t block : {kListPages, kDialogPages, kRaceMenuCursor}) {
    g.Call(sub_82292D70, uint32_t(*At<u32_be>(block)), 0u, kMemRelease);  // VirtualFree
  }
  if (menu->day == 2) {
    i32_be* list = At<i32_be>(kBootMovies);
    for (int i = 0; i < 5; i++) {
      list[i] = 10;
    }
    list[5] = 13;
    list[7] = 0;
    list[6] = 1;
    list[0] = 1;
    list[5] = menu->leave_kind == 1 ? 1 : 5;
    menu->machine.state = 20;
  } else {
    menu->machine.state = menu->leave_kind == 1 ? 11 : 12;
  }
}


ScreenPages* DialogPages() { return At<ScreenPages>(*At<u32_be>(kDialogPages)); }
MenuCursor* Cursor() { return At<MenuCursor>(*At<u32_be>(kRaceMenuCursor)); }

// ---- Movie calls (recompiled)

void MovieFinish(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  g.Call(sub_8211DFF8, movie, scene, animation);  // UiMovie::Finish
}

// Finished, then played again.
void MovieRestart(Guest& g, UiMovie* movie, int32_t scene, int32_t animation,
                  uint32_t with_next) {
  MovieFinish(g, movie, scene, animation);
  PlayAnimation(g, movie, scene, animation, with_next);
}

void MovieLoop(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  g.Call(sub_8211DF98, movie, scene, animation);  // UiMovie::Loop
}

void MovieRestartLooping(Guest& g, UiMovie* movie, int32_t scene, int32_t animation,
                         uint32_t with_next) {
  MovieRestart(g, movie, scene, animation, with_next);
  MovieLoop(g, movie, scene, animation);
}

double AnimationTime(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  g.Call(sub_8211BBD0, movie, scene, animation);  // UiMovie::AnimationTime
  return g.ctx.f1.f64;
}

// ---- The player's buttons

bool Fired(Guest& g, ActionMapperEntry* entry, uint32_t action) {
  return MapperReads(g, entry, ActionMapperSlots::kFired, action);
}
bool Pressed(Guest& g, ActionMapperEntry* entry, uint32_t action) {
  return MapperReads(g, entry, ActionMapperSlots::kPressed, action);
}

void PlayMenuSound(Guest& g, uint32_t sound) {
  g.Call(sub_82110318, sound);  // MenuSound::Play
}

constexpr uint32_t kAcceptSound = 0;
constexpr uint32_t kCancelSound = 2;
constexpr uint32_t kMoveSound = 4;

// The pages.
constexpr int32_t kKindPage = 3;
constexpr int32_t kEventPage = 4;
constexpr int32_t kVariantPage = 5;
constexpr int32_t kConfirmPage = 8;
constexpr int32_t kLeavePage = 9;

// The steps (Update runs them).
constexpr int32_t kOpenEventsStep = 3;
constexpr int32_t kConfirmStep = 11;
constexpr int32_t kLastStep = 12;

// Sounds of the menu's sound bank (the manager's cues).
constexpr uint32_t kSoundManager = 0x826B5960;
constexpr uint32_t kMenuSoundBank = 1;
constexpr uint32_t kMenuMusicCue = 0;
constexpr uint32_t kLeaveCue = 2;

// Messages posted to the garage.
constexpr uint32_t kLeaveToHubMessage = 7;
constexpr uint32_t kHubLeaveMessage = 6;
constexpr uint32_t kConfirmMessage = 34;

// ---- Refresh

void MovieShowNode(Guest& g, UiMovie* movie, int32_t scene, int32_t index) {
  g.Call(sub_8211ADD0, movie, scene, index);  // UiMovie::ShowNode
}

void MovieHideNode(Guest& g, UiMovie* movie, int32_t scene, int32_t index) {
  g.Call(sub_8211AE18, movie, scene, index);  // UiMovie::HideNode
}

// A text with no format arguments.
void MovieSetText(Guest& g, UiMovie* movie, int32_t scene, int32_t index, int32_t text) {
  g.Call(sub_8211C3C8, movie, scene, index, text);  // UiMovie::SetText
}

void MovieSetNodeTexture(Guest& g, UiMovie* movie, int32_t scene, int32_t index, uint32_t entry) {
  g.Call(sub_8211A8D8, movie, scene, index, entry);  // UiMovie::SetNodeTexture
}

void SetMarkVisible(MovieNode* row, uint32_t child, bool visible) {
  Child(reinterpret_cast<MovieGroup*>(row), child)->visible = visible ? 1 : 0;
}

// The variant page: the event's row shows which variant is chosen (by the
// event's kind; `second` the second variant).
void ShowVariantMarks(MovieNode* row, int32_t kind, bool second) {
  switch (uint32_t(kind)) {
    case 0:
    case 2:
      SetMarkVisible(row, 8, !second);
      SetMarkVisible(row, 9, second);
      break;
    case 5:
      SetMarkVisible(row, 8, second);
      SetMarkVisible(row, 9, !second);
      break;
    case 1:
      SetMarkVisible(row, 6, !second);
      SetMarkVisible(row, 7, second);
      break;
    case 6:
      SetMarkVisible(row, 6, second);
      SetMarkVisible(row, 7, !second);
      break;
    case 3:
    case 7:
      SetMarkVisible(row, 9, true);
      break;
    case 4:
      SetMarkVisible(row, 8, true);
      break;
    case 8:
      SetMarkVisible(row, 7, true);
      break;
  }
}

// The kinds' marks (scene 11's nodes 20 to 23) by the event's unknown_4;
// node 20 only where `first` is set.
void ShowKindMarks(Guest& g, UiMovie* movie, int32_t marks, bool first) {
  for (int32_t index : {20, 21, 22, 23}) {
    MovieHideNode(g, movie, 11, index);
  }
  if (marks == 0) {
    if (first) {
      MovieShowNode(g, movie, 11, 20);
    }
    MovieShowNode(g, movie, 11, 21);
    MovieSetText(g, movie, 11, 20, 403);
    MovieSetText(g, movie, 11, 21, 402);
  } else if (marks == 1) {
    MovieShowNode(g, movie, 11, 22);
    MovieSetText(g, movie, 11, 22, 408);
  } else if (marks == 2) {
    MovieShowNode(g, movie, 11, 23);
    MovieSetText(g, movie, 11, 23, 409);
  }
}

// The page's title, scrolling.
void SetRaceMenuTitle(Guest& g, UiMovie* movie, int32_t text) {
  MovieSetText(g, movie, 1, 0, text);
  g.Call(sub_8211C740, movie, 1, 0, 1u);  // UiMovie::ScrollText
}

// The event list's texts (361 plus the event's kind, as SetUpEvents lists
// them by the flags), built in Refresh's frame as the game does: the words
// past the list keep what the stack held, and a row past it reads them.
class EventTexts {
 public:
  EventTexts(uint32_t list, uint32_t flags) : list_(list) {
    if ((flags & 0x20) != 0) {
      for (int32_t i = 0; i < RaceMenu::kEvents; i++) {
        Set(i, 361 + i);
      }
    } else if ((flags & 0x0C) != 0) {
      Fill({361, 362, 363, 364, 365, 366, 367, 368, 370, 371, 372, 373, 374});
    } else if ((flags & 0x10) != 0) {
      Fill({361, 362, 366, 367, 368, 370, 371, 374});
    } else {
      Fill({361, 362, 366, 367, 370, 371});
    }
  }
  int32_t operator[](int32_t i) const { return *At<i32_be>(list_ + uint32_t(i) * 4); }

 private:
  void Set(int32_t i, int32_t text) { *At<i32_be>(list_ + uint32_t(i) * 4) = text; }
  void Fill(std::initializer_list<int32_t> texts) {
    int32_t i = 0;
    for (int32_t text : texts) {
      Set(i++, text);
    }
  }
  uint32_t list_;
};

// The kind page: the kinds' pictures and names.
void RefreshKindPage(Guest& g, RaceMenu* menu, UiMovie* movie) {
  for (int32_t index : {4, 5, 3}) {
    MovieSetNodeTexture(g, movie, 15, index, uint32_t(menu->kind));
  }
  MovieSetText(g, movie, 19, 5, 128);
  MovieSetText(g, movie, 19, 6, 129);
  MovieSetText(g, movie, 19, 7, 130);
  SetRaceMenuTitle(g, movie, menu->kind + 546);
}

// The event page: the scroll arrows, the three shown rows (and the row
// sliding in after a scroll), the event's variants, the kinds' rows' marks.
void RefreshEventPage(Guest& g, RaceMenu* menu, UiMovie* movie, uint32_t text_list) {
  for (int32_t index : {4, 5, 3}) {
    MovieSetNodeTexture(g, movie, 15, index, uint32_t(menu->kind));
  }
  const int32_t top = menu->event - menu->event_row;
  if (menu->first_event == top) {
    MovieHideNode(g, movie, -1, 17);
    MovieShowNode(g, movie, -1, 18);
  } else if (menu->last_event == top + 2) {
    MovieShowNode(g, movie, -1, 17);
    MovieHideNode(g, movie, -1, 18);
  } else {
    MovieShowNode(g, movie, -1, 17);
    MovieShowNode(g, movie, -1, 18);
  }
  const EventTexts texts(text_list, menu->event_flags);
  for (int32_t row = 0; row < 3; row++) {
    MovieSetText(g, movie, 20, 5 + row, texts[top + row]);
  }
  if (menu->event_scroll == 1) {
    // Up: the row below (or, wrapped to the end, the first event).
    const bool wrapped =
        menu->last_event == menu->event && menu->first_event == menu->previous_event;
    MovieSetText(g, movie, 20, 8, wrapped ? texts[menu->first_event] : texts[top + 3]);
    menu->event_scroll = 0;
  } else if (menu->event_scroll == 2) {
    // Down: the row above (or, wrapped to the start, the last event).
    const bool wrapped =
        menu->first_event == menu->event && menu->last_event == menu->previous_event;
    MovieSetText(g, movie, 20, 15, wrapped ? texts[menu->last_event] : texts[top - 1]);
    menu->event_scroll = 0;
  }
  MovieShowNode(g, movie, 8, 5);
  MovieSetText(g, movie, 8, 5, menu->variants[menu->event].first + 396);
  if (menu->variants[menu->event].second != -1) {
    MovieShowNode(g, movie, 8, 6);
    MovieSetText(g, movie, 8, 6, menu->variants[menu->event].second + 396);
  } else {
    MovieHideNode(g, movie, 8, 6);
  }
  MovieShowNode(g, movie, 10, menu->events[menu->event].kind + 1);
  // Each kind's row: its marks hidden.
  constexpr int8_t kHidden[RaceMenu::kEvents][2] = {
      {2, -1}, {3, -1}, {2, -1}, {2, 8}, {2, 9}, {2, -1}, {3, -1}, {2, 8},
      {3, 6},  {3, 7},  {3, 6},  {2, 8}, {3, 7}, {3, 7},  {2, 8}};
  for (int32_t kind = 0; kind < RaceMenu::kEvents; kind++) {
    MovieNode* row = UiMovieFindNode(movie, 10, kind + 1);
    for (int8_t child : kHidden[kind]) {
      if (child != -1) {
        SetMarkVisible(row, uint32_t(child), false);
      }
    }
  }
  MovieHideNode(g, movie, 8, 0);
  ShowKindMarks(g, movie, menu->events[menu->event].unknown_4,
                (menu->event_flags & 0x20) != 0);
  SetRaceMenuTitle(g, movie, 549);
}

// The variant page: the event's row and its variant marks.
void RefreshVariantPage(Guest& g, RaceMenu* menu, UiMovie* movie) {
  MovieShowNode(g, movie, 10, menu->events[menu->event].kind + 1);
  MovieNode* row = UiMovieFindNode(movie, 10, menu->events[menu->event].kind + 1);
  ShowVariantMarks(row, menu->events[menu->event].kind, menu->race_base != 0);
  ShowKindMarks(g, movie, menu->events[menu->event].unknown_4, true);
  SetRaceMenuTitle(g, movie, 550);
}

// RaceMenu::Refresh (sub_82189A80): the header (the save's name, its count,
// day and weekday), the rows hidden, then the shown page's texts and marks.
// False on a page it has nothing for (Update tries again next tick).
bool RefreshRaceMenu(Guest& g, RaceMenu* menu) {
  // The game's frame: the movie's key, and the event page's text list at +96.
  guest::StackFrame frame(g.ctx, 224);
  *At<i32_be>(frame.Local(80)) = kRaceMenuMovie;
  UiMovie* movie = FindMovie(kRaceMenuMovie);
  g.Call(sub_8211DAF0, movie, 0, 6, menu->save_bytes_8);  // UiMovie::SetChildNameText
  g.Call(sub_8211C908, movie, 0, 9, uint32_t(menu->unknown_10132));  // UiMovie::SetNumberText
  g.Call(sub_8211C3C8, movie, 0, 13, 8, uint32_t(menu->day));  // UiMovie::SetText, the day
  MovieSetNodeTexture(g, movie, 0, 11, uint32_t(menu->weekday));
  MovieHideNode(g, movie, 2, 2);
  MovieHideNode(g, movie, 2, 10);
  MovieSetNodeTexture(g, movie, 2, 6, 1);
  MovieSetNodeTexture(g, movie, 2, 7, 1);
  for (int32_t kind = 0; kind < RaceMenu::kEvents; kind++) {
    MovieHideNode(g, movie, 10, kind + 1);
  }
  switch (menu->page) {
    case kKindPage:
      RefreshKindPage(g, menu, movie);
      return true;
    case kEventPage:
      RefreshEventPage(g, menu, movie, frame.Local(96));
      return true;
    case kVariantPage:
      RefreshVariantPage(g, menu, movie);
      return true;
    case 6:
      return true;
  }
  return false;
}

// ---- The debug pages (they only print, and the print does nothing)

// RaceMenu::DebugVariantPage (sub_82186A68): with the cursor moved, step 10
// then the variant page.
void RaceMenuDebugVariantPage() {
  if (Cursor()->moved != 0) {
    StartTransition(ListPages(), 10, -1, kVariantPage);
  }
}

// ---- Steps

// RaceMenu::Transition0 (sub_821875A8): the kind page's opening (once), and
// its row's highlight.
void RaceMenuTransition0(Guest& g, RaceMenu* menu) {
  UiMovie* movie = FindMovie(kRaceMenuMovie);
  if (menu->intro_played == 0) {
    MovieRestart(g, movie, -1, 0, 1);
    MovieRestartLooping(g, movie, 0, 0, 1);
    MovieRestartLooping(g, movie, -1, 5, 1);
    MovieRestartLooping(g, movie, 9, 1, 0);
    menu->intro_played = 1;
  }
  MovieRestartLooping(g, movie, 19, menu->kind + 2, 0);
}

// RaceMenu::Transition3 (sub_82187A90): the event page's opening (once: the
// nodes placed, the kinds' events by the flags), its loops, and each event
// row's marks; after a back, the step done at once.
void RaceMenuTransition3(Guest& g, RaceMenu* menu) {
  UiMovie* movie = FindMovie(kRaceMenuMovie);
  if (menu->intro_played == 0) {
    UiMovieFindNode(movie, 20, 0)->y = 0.0f;
    for (int32_t index : {2, 3, 4}) {
      MovieNode* node = UiMovieFindNode(movie, 11, index);
      node->x = 24.0f;
      node->y = 48.0f;
    }
    MovieNode* node = UiMovieFindNode(movie, 11, 0);
    node->x = 8.0f;
    node->y = 0.0f;
    node = UiMovieFindNode(movie, 11, 1);
    node->x = 8.0f;
    node->visible = 1;
    node->y = 0.0f;
    node = UiMovieFindNode(movie, 10, 0);
    node->x = 0.0f;
    node->y = 0.0f;
    const uint32_t flags = menu->event_flags;
    int32_t opening = 2;
    if ((flags & 0x20) != 0) {
      opening = 5;
    } else if ((flags & 0x0C) != 0) {
      opening = 4;
    } else if ((flags & 0x10) != 0) {
      opening = 3;
    }
    MovieRestart(g, movie, 11, opening, 0);
    MovieRestart(g, movie, -1, 1, 1);
    MovieRestartLooping(g, movie, -1, 5, 1);
    menu->intro_played = 1;
  }
  MovieRestartLooping(g, movie, 10, 0, 0);
  MovieRestartLooping(g, movie, 20, menu->event_row + 2, 0);
  // Each row's children shown (by row: 8 and 9, 6 and 7, or one of them).
  constexpr int8_t kShown[9][2] = {{8, 9}, {6, 7}, {8, 9}, {9, -1}, {8, -1},
                                   {8, 9}, {6, 7}, {9, -1}, {7, -1}};
  for (int32_t row = 0; row < 9; row++) {
    MovieNode* node = UiMovieFindNode(movie, 10, row + 1);
    for (int8_t child : kShown[row]) {
      if (child != -1) {
        Child(reinterpret_cast<MovieGroup*>(node), uint32_t(child))->visible = 1;
      }
    }
  }
  if (menu->backed_out != 0) {
    FinishTransition(ListPages());
    menu->backed_out = 0;
  }
}

// RaceMenu::Transition5 (sub_82188658): the variant page's opening (once),
// its loop; after a back, the step done at once.
void RaceMenuTransition5(Guest& g, RaceMenu* menu) {
  UiMovie* movie = FindMovie(kRaceMenuMovie);
  if (menu->intro_played == 0) {
    MovieRestart(g, movie, 20, menu->event_row + 14, 1);
    MovieRestart(g, movie, -1, 2, 0);
    menu->intro_played = 1;
  }
  MovieRestartLooping(g, movie, 11, 12, 1);
  if (menu->backed_out != 0) {
    FinishTransition(ListPages());
    menu->backed_out = 0;
  }
}

// RaceMenu::AskConfirm (sub_82188B50): the dialog's texts, its button by the
// last answer, the confirmation page; tells the garage.
void RaceMenuAskConfirm(Guest& g, RaceMenu* menu, MessageDispatcher* dispatcher) {
  menu->input_enabled = 0;
  UiMovie* dialog = FindMovie(kRaceMenuMovie2);
  g.Call(sub_8211C3C8, dialog, -1, 0, 10);  // UiMovie::SetText
  g.Call(sub_8211C3C8, dialog, 1, 3, 0);
  g.Call(sub_8211C3C8, dialog, 1, 4, 1);
  dialog->cursor = SaveDataOf(0)->options.unknown_0[5] != 0 ? 0 : 1;
  ShowPage(ListPages(), kConfirmPage);
  QueueMessage(dispatcher, kConfirmMessage);
  FinishTransition(ListPages());
}

// ---- Pages

// RaceMenu::AnimateKindPage (sub_82187728): the kind list's moves; at the
// ends it jumps around (no slide).
void AnimateKindPage(Guest& g, RaceMenu* menu) {
  ActionMapperEntry* player = PlayerMapper();
  UiMovie* movie = FindMovie(kRaceMenuMovie);
  auto jump = [&] {
    g.Call(sub_8211C7C8, movie, 1, 0);  // UiMovie::RestartTextScroll
    MovieFinish(g, movie, 19, 12);
    MovieFinish(g, movie, 19, 13);
    UiMovieFindNode(movie, 19, 0)->y = float(double(int64_t(menu->kind * 40)));
  };
  auto slide = [&](int32_t animation) {
    g.Call(sub_8211C7C8, movie, 1, 0);  // UiMovie::RestartTextScroll
    MovieRestart(g, movie, 19, animation, 1);
  };
  bool moved = true;
  if (Fired(g, player, kMenuUp) || Fired(g, player, kMenuUpAlternate)) {
    if (menu->kind == 2 && menu->previous_kind == 0) {
      jump();
    } else {
      slide(12);
    }
  } else if (Fired(g, player, kMenuDown) || Fired(g, player, kMenuDownAlternate)) {
    if (menu->kind == 0 && menu->previous_kind == 2) {
      jump();
    } else {
      slide(13);
    }
  } else {
    moved = false;
    if (Pressed(g, player, kMenuAccept)) {
      g.Call(sub_8211C7C8, movie, 1, 0);  // UiMovie::RestartTextScroll
      MovieFinish(g, movie, 19, menu->kind + 2);
      MovieFinish(g, movie, -1, 0);
    } else {
      Pressed(g, player, kMenuCancel);  // Read, not used.
    }
  }
  if (moved) {
    MovieRestart(g, movie, 15, 1, 1);
    MovieFinish(g, movie, 19, menu->previous_kind + 2);
    PlayAnimation(g, movie, 19, menu->kind + 2, 1);
    MovieLoop(g, movie, 19, menu->kind + 2);
  }
}

// RaceMenu::KindPage (sub_82188E40): up and down pick the kind (wrapping),
// accept opens its events, back leaves the menu.
void RaceMenuKindPage(Guest& g, RaceMenu* menu) {
  ActionMapperEntry* player = PlayerMapper();
  g.Call(sub_82184468, Cursor());  // MenuCursor::Update
  auto move = [&](int32_t by) {
    PlayMenuSound(g, kMoveSound);
    menu->refresh = 1;
    const int32_t kind = menu->kind;
    menu->previous_kind = kind;
    int32_t next = kind + by;
    menu->kind = next;
    if (by < 0 && next < 0) {
      next = 2;
      menu->kind = next;
    } else if (by > 0 && next > 2) {
      next = 0;
      menu->kind = next;
    }
    menu->row = next;
  };
  if (Fired(g, player, kMenuUp) || Fired(g, player, kMenuUpAlternate)) {
    move(-1);
  } else if (Fired(g, player, kMenuDown) || Fired(g, player, kMenuDownAlternate)) {
    move(1);
  } else if (Pressed(g, player, kMenuAccept)) {
    PlayMenuSound(g, kAcceptSound);
    menu->event_row = 0;
    menu->previous_event_row = 0;
    menu->previous_event = 0;
    menu->event = 0;
    menu->intro_played = 0;
    menu->unknown_9816 = 0;
    menu->unknown_9716 = 0;
    menu->refresh = 1;
    menu->previous_page = menu->page;
    menu->page = kEventPage;
    menu->previous_kind = menu->kind;
    menu->row = menu->kind;
    *guest::Element<i32_be>(AddressOf(menu->page_history), menu->depth) = kKindPage;
    menu->depth = uint8_t(menu->depth + 1);
    StartTransition(ListPages(), kOpenEventsStep, -1, menu->page);
  } else if (Pressed(g, player, kMenuCancel)) {
    PlayMenuSound(g, kCancelSound);
    menu->previous_kind = menu->kind;
    menu->page = kLeavePage;
    menu->row = menu->kind;
    ScreenPagesInit(ListPages(), kLeavePage);
    ShowPage(ListPages(), menu->page);
    ScreenFadesFadeOut(int32_t(*At<i32_be>(kFadeOutPasses)), 0, 0, 0, 0);
  }
  AnimateKindPage(g, menu);
}

// RaceMenu::LeavePage (sub_82189858): once the fades are done the menu's
// music stops, the leaving cue plays and the garage is told.
void RaceMenuLeavePage(Guest& g, RaceMenu* menu, MessageDispatcher* dispatcher) {
  if (!FadesDone()) {
    return;
  }
  struct CueFrame {
    uint8_t linkage[80];
    u32_be music_cue;
    u32_be music_bank;
    u32_be stop_cue;
    u32_be stop_bank;
    u32_be leave_cue;
    u32_be leave_bank;
    u32_be play_cue;
    u32_be play_bank;
  };
  guest::StackFrame frame(g.ctx, 176);
  CueFrame* locals = At<CueFrame>(frame.Local(0));
  auto manager = [] { return At<u32_be>(*At<u32_be>(kSoundManager)); };
  locals->music_cue = kMenuMusicCue;
  locals->music_bank = kMenuSoundBank;
  if ((g.CallVirtual(manager(), AudioManagerSlots::kIsCuePlaying, &locals->music_bank,
                     &locals->music_cue) & 0xFF) != 0) {
    locals->stop_cue = kMenuMusicCue;
    locals->stop_bank = kMenuSoundBank;
    g.CallVirtual(manager(), AudioManagerSlots::kStopCue, &locals->stop_bank, &locals->stop_cue);
  }
  locals->leave_bank = kMenuSoundBank;
  locals->leave_cue = kLeaveCue;
  if ((g.CallVirtual(manager(), AudioManagerSlots::kIsCuePlaying, &locals->leave_bank,
                     &locals->leave_cue) & 0xFF) == 0) {
    locals->play_cue = kLeaveCue;
    locals->play_bank = kMenuSoundBank;
    g.Call(sub_82173710, &locals->play_bank, &locals->play_cue);  // Sound::Play
  }
  QueueMessage(dispatcher, kLeaveToHubMessage);
  menu->leave_message = kHubLeaveMessage;
}

// RaceMenu::StartEvent (sub_82186B50): the selected event's race set up in
// the save.
void RaceMenuStartEvent(Guest& g, RaceMenu* menu) {
  // The game's frame: kinds past 14 take its word at +80, which it never
  // writes (SetUpEvents writes only kinds 0 to 14, and -1).
  guest::StackFrame frame(g.ctx, 112);
  const int32_t base = menu->race_base;
  int32_t race = 0;
  switch (uint32_t(menu->events[menu->event].kind)) {
    case 0: race = base; break;
    case 1: race = base + 2; break;
    case 2: race = base + 4; break;
    case 3: race = 6; break;
    case 4: race = 7; break;
    case 5: race = base + 8; break;
    case 6: race = base + 10; break;
    case 7: race = 12; break;
    case 8: race = 13; break;
    case 9: race = 14; break;
    case 10: race = 15; break;
    case 11: race = 16; break;
    case 12: race = 17; break;
    case 13: race = 18; break;
    case 14: race = 19; break;
    default: race = *At<i32_be>(frame.Local(80)); break;
  }
  g.Call(sub_821143B8, uint32_t(menu->save), int32_t(menu->kind), race);
  if (uint32_t(race - 14) <= 5) {
    menu->leave_kind = 0;
  } else {
    menu->leave_kind = 1;
    race_setup::SetUp(g, At<SaveData>(menu->save), -1);
  }
}

// RaceMenu::Create (sub_82186C88): the fields reset, the pages and cursor
// allocated; the kind page first.
void CreateRaceMenu(Guest& g, RaceMenu* menu) {
  menu->page = 0;
  *At<u32_be>(kListPages) = 0;
  *At<u32_be>(kRaceMenuCursor) = 0;
  menu->movie_loaded = 0;
  menu->row = 0;
  menu->unknown_9652 = 1;
  menu->unknown_9716 = 0;
  menu->race_base = 0;
  menu->unknown_9728 = 0;
  menu->depth = 0;
  menu->refresh = 1;
  menu->input_enabled = 1;
  menu->answered = 0;
  menu->leave_kind = 0;
  menu->unknown_9800 = 0;
  menu->unknown_9804 = 0;
  for (i32_be& page : menu->page_history) {
    page = 0;
  }
  for (i32_be& entry : menu->unknown_9656) {
    entry = 15;
  }
  menu->unknown_9656[0] = 7;
  menu->unknown_9656[1] = 8;
  menu->unknown_9720 = 2;
  auto allocate = [&](uint32_t size) {
    return g.Call(sub_82292DD8, 0u, size, 0x1000u, 4u);  // VirtualAlloc
  };
  *At<u32_be>(kListPages) = allocate(sizeof(ScreenPages));
  *At<u32_be>(kDialogPages) = allocate(sizeof(ScreenPages));
  *At<u32_be>(kRaceMenuCursor) = allocate(sizeof(MenuCursor));
  ScreenPages* list = ListPages();
  list->unknown_24 = 0;
  list->unknown_20 = -1;
  list->next = kKindPage;
  list->page = kKindPage;
  list->unknown_8 = kKindPage;
  list->pending = -1;
  ScreenPages* dialog = DialogPages();
  dialog->next = -1;
  dialog->page = -1;
  dialog->unknown_8 = -1;
  dialog->unknown_20 = -1;
  dialog->pending = -1;
  dialog->unknown_24 = 0;
  MenuCursor* cursor = Cursor();
  cursor->first_row = 0;
  cursor->last_row = 0;
  cursor->wraps = 0;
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
  menu->machine.state = menu->waits_for_open != 0 ? 1 : kDormant;
}

// RaceMenu::SetUpEvents (sub_82187030): the event list and its variants by
// the event flags (the same ranges as SetEventRange).
void SetUpEvents(RaceMenu* menu) {
  struct Pair {
    int32_t a, b;
  };
  using Table = std::array<Pair, RaceMenu::kEvents>;
  constexpr Pair kNone = {-1, -1};
  // Flag 0x20.
  constexpr Table kAllEvents = {{{0, 1}, {1, 1}, {2, 2}, {3, 2}, {4, 2}, {5, 1}, {6, 1}, {7, 0},
                                 {8, 0}, {9, 1}, {10, 1}, {11, 2}, {12, 2}, {13, 0}, {14, 0}}};
  constexpr Table kAllVariants = {{{0, 1}, {0, 1}, {2, 3}, {2, -1}, {3, -1}, {0, 1}, {0, 1},
                                   {4, -1}, {5, -1}, {0, -1}, {1, -1}, {2, -1}, {3, -1},
                                   {10, -1}, {11, -1}}};
  // Flag 0x04 or 0x08.
  constexpr Table kLateEvents = {{{0, 1}, {1, 1}, {2, 2}, {3, 2}, {4, 2}, {5, 1}, {6, 1}, {7, 0},
                                  {9, 1}, {10, 1}, {11, 2}, {12, 2}, {13, 0}, kNone, kNone}};
  constexpr Table kLateVariants = {{{0, 1}, {0, 1}, {2, 3}, {2, -1}, {3, -1}, {0, 1}, {0, 1},
                                    {4, -1}, {0, -1}, {1, -1}, {2, -1}, {3, -1}, {10, -1},
                                    kNone, kNone}};
  // Flag 0x10.
  constexpr Table kMiddleEvents = {{{0, 1}, {1, 1}, {5, 1}, {6, 1}, {7, 0}, {9, 1}, {10, 1},
                                    {13, 0}, kNone, kNone, kNone, kNone, kNone, kNone, kNone}};
  constexpr Table kMiddleVariants = {{{0, 1}, {0, 1}, {0, 1}, {0, 1}, {4, -1}, {0, -1}, {1, -1},
                                      {10, -1}, kNone, kNone, kNone, kNone, kNone, kNone, kNone}};
  // None of them.
  constexpr Table kFirstEvents = {{{0, 1}, {1, 1}, {5, 1}, {6, 1}, {9, 1}, {10, 1}, kNone, kNone,
                                   kNone, kNone, kNone, kNone, kNone, kNone, kNone}};
  constexpr Table kFirstVariants = {{{0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, -1}, {1, -1}, kNone,
                                     kNone, kNone, kNone, kNone, kNone, kNone, kNone, kNone}};
  const uint32_t flags = menu->event_flags;
  const Table* events = &kFirstEvents;
  const Table* variants = &kFirstVariants;
  if ((flags & 0x20) != 0) {
    events = &kAllEvents;
    variants = &kAllVariants;
  } else if ((flags & 0x0C) != 0) {
    events = &kLateEvents;
    variants = &kLateVariants;
  } else if ((flags & 0x10) != 0) {
    events = &kMiddleEvents;
    variants = &kMiddleVariants;
  }
  for (int i = 0; i < RaceMenu::kEvents; i++) {
    menu->variants[i].first = (*variants)[i].a;
    menu->variants[i].second = (*variants)[i].b;
  }
  for (int i = 0; i < RaceMenu::kEvents; i++) {
    menu->events[i].kind = (*events)[i].a;
    menu->events[i].unknown_4 = (*events)[i].b;
  }
}

// The event page's highlight moved up or down: scene 10's loop restarted,
// the highlight from the old row to the new, the list's slide (twice when it
// wrapped, once when the row changed), and the kinds' marks changed from the
// old event's to the new one's.
void MoveEventHighlight(Guest& g, RaceMenu* menu, UiMovie* movie, bool down) {
  MovieFinish(g, movie, 10, 0);
  PlayAnimation(g, movie, 10, 0, 0);
  MovieLoop(g, movie, 10, 0);
  // Past the list (never: it holds 15 events) the highlight goes to the
  // other end.
  if (down ? menu->event > 14 : menu->event < 0) {
    const int32_t to = down ? 2 : 4;
    MovieFinish(g, movie, 20, down ? 4 : 2);
    PlayAnimation(g, movie, 20, to, 1);
    MovieLoop(g, movie, 20, to);
  } else {
    MovieFinish(g, movie, 20, menu->previous_event_row + 2);
    PlayAnimation(g, movie, 20, menu->event_row + 2, 1);
    MovieLoop(g, movie, 20, menu->event_row + 2);
  }
  const int32_t slide = down ? 12 : 13;  // When it wrapped; the other way otherwise.
  const int32_t wrapped_to = down ? menu->first_event : menu->last_event;
  const int32_t wrapped_from = down ? menu->last_event : menu->first_event;
  if (wrapped_to == menu->event && wrapped_from == menu->previous_event) {
    MovieRestart(g, movie, 20, slide, 1);
    MovieRestart(g, movie, 20, slide, 1);
  } else if (menu->event_row != menu->previous_event_row) {
    MovieRestart(g, movie, 20, down ? 13 : 12, 1);
  }
  if (menu->previous_event == menu->event) {
    return;
  }
  // Scene 11's and scene 10's animations from one kind mark to another.
  struct MarkChange {
    int32_t from, to, scene11, scene10;
  };
  constexpr MarkChange kChanges[] = {{0, 1, 10, 5}, {0, 2, 11, 6}, {1, 0, 6, 1},
                                     {1, 2, 9, 4},  {2, 0, 8, 3},  {2, 1, 7, 2}};
  const int32_t from = menu->events[menu->previous_event].unknown_4;
  const int32_t to = menu->events[menu->event].unknown_4;
  for (const MarkChange& change : kChanges) {
    if (change.from == from && change.to == to) {
      MovieRestart(g, movie, 11, change.scene11, 1);
      MovieRestart(g, movie, 10, change.scene10, 1);
      break;
    }
  }
}

// RaceMenu::AnimateEventPage (sub_82187E50): the event list's moves (the
// highlight, its slide at the list's ends, the kinds' marks changing with
// the event), accept's and back's closing animations, then the scroll's.
void AnimateEventPage(Guest& g, RaceMenu* menu) {
  ActionMapperEntry* player = PlayerMapper();
  UiMovie* movie = FindMovie(kRaceMenuMovie);
  if (Fired(g, player, kMenuUp) || Fired(g, player, kMenuUpAlternate)) {
    MoveEventHighlight(g, menu, movie, false);
  } else if (Fired(g, player, kMenuDown) || Fired(g, player, kMenuDownAlternate)) {
    MoveEventHighlight(g, menu, movie, true);
  } else if (Pressed(g, player, kMenuAccept)) {
    const bool to_variants = menu->unknown_9848 > menu->unknown_9716;
    g.Call(sub_8211C7C8, movie, 1, 0);  // UiMovie::RestartTextScroll
    MovieFinish(g, movie, 20, menu->event_row + 2);
    if (to_variants) {
      MovieFinish(g, movie, -1, 1);
      MovieFinish(g, movie, 11, 12);
      MovieFinish(g, movie, -1, 6);
    } else {
      MovieFinish(g, movie, 10, 0);
      MovieFinish(g, movie, -1, 1);
      MovieFinish(g, movie, 11, 12);
    }
  } else if (Pressed(g, player, kMenuCancel)) {
    g.Call(sub_8211C7C8, movie, 1, 0);  // UiMovie::RestartTextScroll
    MovieFinish(g, movie, 20, menu->event_row + 2);
    MovieFinish(g, movie, 10, 0);
    MovieFinish(g, movie, -1, 1);
    MovieFinish(g, movie, 11, 12);
    MovieFinish(g, movie, -1, 6);
    MovieFinish(g, movie, -1, 3);
    PlayAnimation(g, movie, -1, 3, 0);
  }
  const uint32_t scroll = menu->event_scroll;
  if (scroll == 1 || scroll == 2) {
    const int32_t named = scroll == 1 ? 148 : 149;
    UiMovieFinishNamed(g, movie, named);
    g.Call(sub_8211DC88, movie, named, 1, 0u, 0u, 0u);  // UiMovie::PlayNamed
  }
}

// RaceMenu::EventPage (sub_82189130): up and down move through the events
// (the list scrolls at its ends and wraps), accept opens the variants or the
// confirmation, back returns to the kinds.
void RaceMenuEventPage(Guest& g, RaceMenu* menu, MessageDispatcher* dispatcher) {
  ActionMapperEntry* player = PlayerMapper();
  g.Call(sub_82184468, Cursor());  // MenuCursor::Update
  if (Fired(g, player, kMenuUp) || Fired(g, player, kMenuUpAlternate)) {
    PlayMenuSound(g, kMoveSound);
    const int32_t row = menu->event_row;
    menu->previous_event_row = row;
    menu->event_row = row - 1;
    if (row - 1 < 0) {
      menu->event_scroll = 1;
      menu->event_row = 0;
    }
    const int32_t event = menu->event;
    menu->refresh = 1;
    menu->previous_event = event;
    menu->event = event - 1;
    if (event - 1 < menu->first_event) {
      menu->event_row = 2;
      menu->event = menu->last_event;
    }
    menu->unknown_9716 = menu->event;
  } else if (Fired(g, player, kMenuDown) || Fired(g, player, kMenuDownAlternate)) {
    PlayMenuSound(g, kMoveSound);
    const int32_t row = menu->event_row;
    menu->previous_event_row = row;
    menu->event_row = row + 1;
    if (row + 1 > 2) {
      menu->event_scroll = 2;
      menu->event_row = 2;
    }
    const int32_t event = menu->event;
    menu->previous_event = event;
    menu->event = event + 1;
    menu->refresh = 1;
    if (event + 1 > menu->last_event) {
      menu->event_row = 0;
      menu->event = menu->first_event;
    }
    menu->unknown_9716 = menu->event;
  } else if (Pressed(g, player, kMenuAccept)) {
    PlayMenuSound(g, kAcceptSound);
    const int32_t last = menu->unknown_9716;
    menu->event_scroll = 0;
    menu->previous_page = menu->page;
    menu->unknown_9716 = menu->event;
    if (menu->unknown_9848 > last) {
      menu->page = kVariantPage;
      StartTransition(ListPages(), 5, -1, kVariantPage);
      menu->unknown_9816 = 0;
      menu->race_base = 0;
      menu->intro_played = 0;
      menu->refresh = 1;
    } else {
      menu->page = 6;
      ShowPage(ListPages(), 6);
      menu->unknown_9816 = 0;
      menu->unknown_9728 = 0;
      menu->refresh = 1;
      menu->input_enabled = 0;
      UiMovie* dialog = FindMovie(kRaceMenuMovie2);
      g.Call(sub_8211C3C8, dialog, -1, 0, 10);  // UiMovie::SetText
      g.Call(sub_8211C3C8, dialog, 1, 3, 0);
      g.Call(sub_8211C3C8, dialog, 1, 4, 1);
      dialog->cursor = SaveDataOf(0)->options.unknown_0[5] != 0 ? 0 : 1;
      ShowPage(ListPages(), kConfirmPage);
      QueueMessage(dispatcher, kConfirmMessage);
    }
    *guest::Element<i32_be>(AddressOf(menu->page_history), menu->depth) = kEventPage;
    menu->depth = uint8_t(menu->depth + 1);
  } else if (Pressed(g, player, kMenuCancel)) {
    PlayMenuSound(g, kCancelSound);
    menu->unknown_9716 = menu->event;
    menu->refresh = 1;
    menu->event_scroll = 0;
    menu->previous_page = menu->page;
    menu->page = kKindPage;
    StartTransition(ListPages(), 0, -1, kKindPage);
    menu->unknown_9816 = 0;
    StartTransition(ListPages(), 0, -1, kKindPage);
  }
  AnimateEventPage(g, menu);
}

// RaceMenu::AnimateVariantPage (sub_82188790): the variant rows' moves; on
// accept the page's animations end, on back it closes.
void AnimateVariantPage(Guest& g, RaceMenu* menu) {
  UiMovie* movie = FindMovie(kRaceMenuMovie);
  ActionMapperEntry* player = PlayerMapper();
  // The highlight moved from `from` (its scene 8 animation) to the variant.
  auto move = [&](int32_t from, int32_t slide) {
    MovieFinish(g, movie, 8, from);
    PlayAnimation(g, movie, 8, menu->variant + 2, 1);
    MovieLoop(g, movie, 8, menu->variant + 2);
    MovieRestart(g, movie, 8, slide, 1);
  };
  if (Fired(g, player, kMenuUp) || Fired(g, player, kMenuUpAlternate)) {
    if (menu->previous_variant == 1) {
      move(3, 12);
    }
  } else if (Fired(g, player, kMenuDown) || Fired(g, player, kMenuDownAlternate)) {
    if (menu->variants[menu->event].second != -1 && menu->previous_variant == 0) {
      move(2, 13);
    }
  } else if (Pressed(g, player, kMenuAccept)) {
    MovieFinish(g, movie, 8, 2);
    MovieFinish(g, movie, 8, 3);
    MovieFinish(g, movie, -1, 2);
    MovieFinish(g, movie, 11, 12);
    MovieFinish(g, movie, 10, 0);
  } else if (Pressed(g, player, kMenuCancel)) {
    g.Call(sub_8211C7C8, movie, 1, 0);  // UiMovie::RestartTextScroll
    MovieFinish(g, movie, 8, 2);
    MovieFinish(g, movie, 8, 3);
    MovieFinish(g, movie, 10, 0);
    MovieFinish(g, movie, -1, 2);
    MovieFinish(g, movie, 11, 12);
    MovieFinish(g, movie, -1, 6);
    MovieRestart(g, movie, -1, 4, 1);
    if (menu->variant == 1) {
      MovieRestart(g, movie, 8, 12, 1);
      menu->variant = 0;
      menu->previous_variant = 0;
    }
    MovieRestart(g, movie, 20, menu->event_row + 28, 1);
  }
}

// RaceMenu::VariantPage (sub_821895B8): up and down pick the variant (the
// second only where the event has one), accept asks to confirm, back returns
// to the events.
void RaceMenuVariantPage(Guest& g, RaceMenu* menu) {
  ActionMapperEntry* player = PlayerMapper();
  g.Call(sub_82184468, Cursor());  // MenuCursor::Update
  if (Fired(g, player, kMenuUp) || Fired(g, player, kMenuUpAlternate)) {
    menu->refresh = 1;
    const int32_t variant = menu->variant;
    menu->previous_variant = variant;
    if (variant != 0) {
      PlayMenuSound(g, kMoveSound);
    }
    menu->variant = 0;
    menu->race_base = 0;
  } else if (Fired(g, player, kMenuDown) || Fired(g, player, kMenuDownAlternate)) {
    const int32_t second = menu->variants[menu->event].second;
    const int32_t variant = menu->variant;
    menu->refresh = 1;
    menu->previous_variant = variant;
    if (second != -1) {
      if (variant != 1) {
        PlayMenuSound(g, kMoveSound);
      }
      menu->variant = 1;
    }
    menu->race_base = menu->variant;
  } else if (Pressed(g, player, kMenuAccept)) {
    PlayMenuSound(g, kAcceptSound);
    menu->unknown_9728 = 0;
    menu->unknown_9816 = 0;
    menu->race_base = menu->variant;
    menu->refresh = 1;
    menu->unknown_9800 = 1;
    menu->previous_page = menu->page;
    menu->page = 6;
    StartTransition(ListPages(), kConfirmStep, -1, -1);
  } else if (Pressed(g, player, kMenuCancel)) {
    PlayMenuSound(g, kCancelSound);
    menu->race_base = menu->variant;
    menu->refresh = 1;
    menu->unknown_9816 = 0;
    menu->previous_page = menu->page;
    menu->page = kEventPage;
    StartTransition(ListPages(), kOpenEventsStep, -1, kEventPage);
  }
  AnimateVariantPage(g, menu);
}

// RaceMenu::Init (sub_8218AC78): the machine's transitions (the garage's
// messages 38, 39, 41 and 42: the dialog's yes, no, back and closing).
constexpr Transition kRaceMenuTransitions[] = {
    {0, 1, 0x82186C88, 0},   // Create
    {1, 1, 0x82186848, 2},   // OpenMovie
    {2, 1, 0x82186F40, 0},   // WaitForMovie
    {4, 1, 0x8218A830, 5},   // Start
    {5, 1, 0x8218A3E0, 0},   // Draw
    {5, 0, 0x8218A4E0, 0},   // Update
    {5, 38, 0x82187458, 0},  // OnYes
    {5, 39, 0x821874B0, 0},  // OnNo
    {5, 41, 0x821867A0, 0},  // OnBack
    {5, 42, 0x82187508, 0},  // OnDialogClosed
    {5, 7, 0x82188D70, 8},   // Unload
    {8, 3, 0x82188DE8, 0},   // LeaveToHub
    {9, 8, 0x821BA140, 0},   // ScreenMachine::Reenter
    {5, 4, 0x821D4EB8, 0},   // Leave (posts 7, to state 7)
    {9, 4, 0x821D4EB8, 0},   // Leave
    {10, 4, 0x821D4EB8, 0},  // Leave
    {7, 4, 0x82186E48, 6},   // Destroy
};

// Init's functors in its 1232-byte frame.
constexpr FunctorSlots kRaceMenuSlots[] = {
    {612, 644}, {388, 932}, {196, 740}, {516, 1060}, {260, 804}, {452, 996},
    {324, 868}, {580, 1124}, {132, 676}, {164, 708}, {228, 772}, {292, 836},
    {356, 900}, {420, 964}, {484, 1028}, {548, 1092}, {100, 1156}};

// RaceMenu::Start (sub_8218A830): the pages reset to the kind page, the
// save's day and event flags read, the events set up, the movie's nodes
// placed and the events shown by the flags; the music, and the fade in.
void StartRaceMenu(Guest& g, RaceMenu* menu) {
  menu->answered = 0;
  menu->previous_page = kKindPage;
  menu->refresh = 1;
  menu->backed_out = 0;
  menu->intro_played = 0;
  menu->input_enabled = 1;
  menu->unknown_9816 = 0;
  menu->kind = 0;
  menu->previous_kind = 0;
  menu->event = 0;
  menu->previous_event = 0;
  menu->event_scroll = 0;
  menu->event_row = 0;
  menu->previous_event_row = 0;
  menu->variant = 0;
  menu->previous_variant = 0;
  menu->declined = 0;
  menu->row = 0;
  menu->page = kKindPage;
  SaveData* save = SaveDataOf(0);
  menu->save = AddressOf(save);
  menu->event_flags = save->unknown_104728;
  std::memcpy(menu->save_bytes_8, &save->unknown_8, sizeof(menu->save_bytes_8));
  const int32_t day = int32_t(save->day);
  menu->unknown_10132 = save->unknown_6116;
  menu->day = day > 999 ? 999 : day;
  menu->weekday = day % 7;
  SetUpEvents(menu);
  SetEventRange(menu);

  UiMovie* movie = FindMovie(kRaceMenuMovie);
  g.Call(sub_8211AD78, movie);    // UiMovie::ResetPose
  RefreshRaceMenu(g, menu);
  UiMovieFindNode(movie, 19, 0)->y = 0.0f;
  UiMovieFindNode(movie, 20, 0)->y = 0.0f;
  UiMovieFindNode(movie, 8, 0)->y = 0.0f;
  for (int32_t index : {2, 3, 4}) {
    MovieNode* node = UiMovieFindNode(movie, 11, index);
    node->x = 24.0f;
    node->y = 48.0f;
  }
  MovieNode* node = UiMovieFindNode(movie, 11, 0);
  node->y = 0.0f;
  node->x = 8.0f;
  node = UiMovieFindNode(movie, 11, 1);
  node->x = 8.0f;
  node->y = 0.0f;
  // The kinds' events: 20 to 23, those the flags open shown.
  for (int32_t index : {20, 21, 22, 23}) {
    g.Call(sub_8211AE18, movie, 11, index);  // UiMovie::HideNode
  }
  const uint32_t flags = menu->event_flags;
  int32_t first_shown = 22;
  int32_t last_shown = 22;
  if ((flags & 0x20) != 0) {
    first_shown = 20;
    last_shown = 23;
  } else if ((flags & 0x0C) != 0) {
    first_shown = 21;
    last_shown = 23;
  } else if ((flags & 0x10) != 0) {
    first_shown = 21;
  }
  for (int32_t index = first_shown; index <= last_shown; index++) {
    g.Call(sub_8211ADD0, movie, 11, index);  // UiMovie::ShowNode
  }
  node = UiMovieFindNode(movie, 10, 0);
  node->x = 0.0f;
  node->y = 0.0f;

  ScreenPagesInit(ListPages(), menu->page);
  MenuCursor* cursor = Cursor();
  cursor->first_row = 0;
  cursor->last_row = 0;
  cursor->wraps = 0;
  cursor->moved = 0;
  cursor->unknown_44 = 0;
  cursor->unknown_56 = 0;
  cursor->unknown_60 = 8;
  cursor->row = menu->row;
  cursor->previous_row = menu->row;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
  StartTransition(ListPages(), 0, -1, menu->page);

  struct CueFrame {
    uint8_t linkage[80];
    u32_be play_cue;
    u32_be leave_cue;
    u32_be leave_bank;
    u32_be stop_cue;
    u32_be stop_bank;
    u32_be music_cue;
    u32_be music_bank;
    u32_be play_bank;
  };
  guest::StackFrame frame(g.ctx, 176);
  CueFrame* locals = At<CueFrame>(frame.Local(0));
  auto manager = [] { return At<u32_be>(*At<u32_be>(kSoundManager)); };
  locals->leave_bank = kMenuSoundBank;
  locals->leave_cue = kLeaveCue;
  if ((g.CallVirtual(manager(), AudioManagerSlots::kIsCuePlaying, &locals->leave_bank,
                     &locals->leave_cue) & 0xFF) != 0) {
    locals->stop_cue = kLeaveCue;
    locals->stop_bank = kMenuSoundBank;
    g.CallVirtual(manager(), AudioManagerSlots::kStopCue, &locals->stop_bank, &locals->stop_cue);
  }
  locals->music_cue = kMenuMusicCue;
  locals->music_bank = kMenuSoundBank;
  if ((g.CallVirtual(manager(), AudioManagerSlots::kIsCuePlaying, &locals->music_bank,
                     &locals->music_cue) & 0xFF) == 0) {
    locals->play_cue = kMenuMusicCue;
    locals->play_bank = kMenuSoundBank;
    g.Call(sub_82173710, &locals->play_bank, &locals->play_cue);  // Sound::Play
  }
  ScreenFadesFadeIn(int32_t(*At<i32_be>(kFadeInPasses)), 0, 0, 0, 0);
}

// RaceMenu::Draw (sub_8218A3E0): the shown page's input; the dialog's back.
void DrawRaceMenu(Guest& g, RaceMenu* menu, MessageDispatcher* dispatcher) {
  if (menu->input_enabled == 0) {
    return;
  }
  switch (ListPages()->page) {
    case kKindPage:
      RaceMenuKindPage(g, menu);
      break;
    case kEventPage:
      RaceMenuEventPage(g, menu, dispatcher);
      break;
    case kVariantPage:
      RaceMenuVariantPage(g, menu);
      break;
    case 7:
      RaceMenuBack(menu);
      break;
    case kLeavePage:
      RaceMenuLeavePage(g, menu, dispatcher);
      break;
    case 10:
      RaceMenuStartPage(g, menu);
      break;
  }
  if (DialogPages()->page == 7) {
    RaceMenuBack(menu);
  }
}

// RaceMenu::Update (sub_8218A4E0): the background loops, the refresh, then
// the pending step (started once) while the movie runs.
void UpdateRaceMenu(Guest& g, RaceMenu* menu, MessageDispatcher* dispatcher) {
  UiMovie* movie = FindMovie(kRaceMenuMovie);
  if (AnimationTime(g, movie, -1, 1) == 40.0 || AnimationTime(g, movie, -1, 4) == 10.0) {
    MovieRestartLooping(g, movie, -1, 6, 0);
  }
  if (AnimationTime(g, movie, -1, 2) == 10.0 || (menu->backed_out == 1 && menu->page == kVariantPage)) {
    g.Call(sub_8211ADD0, movie, 8, 0);  // UiMovie::ShowNode
    MovieRestartLooping(g, movie, 8, menu->variant + 2, 0);
  }
  if (menu->refresh == 1) {
    menu->refresh = RefreshRaceMenu(g, menu) ? 0 : 1;
  }
  switch (menu->page) {
    case kKindPage:
      break;  // DebugKindPage: prints only.
    case kEventPage:
      break;  // DebugEventPage: prints only.
    case kVariantPage:
      RaceMenuDebugVariantPage();
      break;
  }
  const int32_t step = ListPages()->pending;
  movie = FindMovie(kRaceMenuMovie);
  if (step == -1) {
    g.Call(sub_8211E378, movie, 0u);  // UiMovie::Run
    return;
  }
  if (step > kLastStep || step < 0) {
    g.Call(sub_8211E378, movie, 0u);  // UiMovie::Run
    FinishTransition(ListPages());
    return;
  }
  ScreenPages* pages = ListPages();
  if (pages->unknown_24 == 0) {
    pages->unknown_24 = 1;
    switch (step) {
      case 0:
        RaceMenuTransition0(g, menu);
        break;
      case 1:
        FinishTransition(ListPages());
        break;
      case 3:
        RaceMenuTransition3(g, menu);
        break;
      case 5:
        RaceMenuTransition5(g, menu);
        break;
      case 6:
        AnimateVariantPage(g, menu);
        break;
      case kConfirmStep:
        RaceMenuAskConfirm(g, menu, dispatcher);
        break;
      case kLastStep:
        RaceMenuTransition12(g);
        break;
    }
  }
  if (g.Call(sub_8211E378, movie, 0u) == 0) {  // UiMovie::Run
    FinishTransition(ListPages());
  }
}

}  // namespace
}  // namespace game

using namespace game;

#define SBX_RACE_MENU_FALLBACK(name) \
  REX_FUNC_PROLOGUE();               \
  if (!On()) {                       \
    __imp__##name(ctx, base);        \
    return;                          \
  }                                  \
  Guest g(ctx, base);

// RaceMenu::OpenMovie: r3 the menu.
extern "C" REX_FUNC(sub_82186848) {
  SBX_RACE_MENU_FALLBACK(sub_82186848)
  OpenRaceMenuMovie(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::Back
extern "C" REX_FUNC(sub_82186888) {
  SBX_RACE_MENU_FALLBACK(sub_82186888)
  RaceMenuBack(At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::OnYes
extern "C" REX_FUNC(sub_82187458) {
  SBX_RACE_MENU_FALLBACK(sub_82187458)
  AnswerRaceMenu(At<RaceMenu>(ctx.r3.u32), true);
}

// RaceMenu::OnNo
extern "C" REX_FUNC(sub_821874B0) {
  SBX_RACE_MENU_FALLBACK(sub_821874B0)
  AnswerRaceMenu(At<RaceMenu>(ctx.r3.u32), false);
}

// RaceMenu::LeaveToHub: r4 the dispatcher.
extern "C" REX_FUNC(sub_82188DE8) {
  SBX_RACE_MENU_FALLBACK(sub_82188DE8)
  LeaveRaceMenuToHub(At<RaceMenu>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// RaceMenu::StartPage
extern "C" REX_FUNC(sub_82189980) {
  SBX_RACE_MENU_FALLBACK(sub_82189980)
  RaceMenuStartPage(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::OnBack
extern "C" REX_FUNC(sub_821867A0) {
  SBX_RACE_MENU_FALLBACK(sub_821867A0)
  RaceMenuOnBack(At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::WaitForMovie
extern "C" REX_FUNC(sub_82186F40) {
  SBX_RACE_MENU_FALLBACK(sub_82186F40)
  WaitForRaceMenuMovie(At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::SetEventRange
extern "C" REX_FUNC(sub_82186FC0) {
  SBX_RACE_MENU_FALLBACK(sub_82186FC0)
  SetEventRange(At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::Unload
extern "C" REX_FUNC(sub_82188D70) {
  SBX_RACE_MENU_FALLBACK(sub_82188D70)
  UnloadRaceMenu(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::OnDialogClosed
extern "C" REX_FUNC(sub_82187508) {
  SBX_RACE_MENU_FALLBACK(sub_82187508)
  RaceMenuDialogClosed(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::Transition12
extern "C" REX_FUNC(sub_82188CB0) {
  SBX_RACE_MENU_FALLBACK(sub_82188CB0)
  RaceMenuTransition12(g);
}

// RaceMenu::Destroy
extern "C" REX_FUNC(sub_82186E48) {
  SBX_RACE_MENU_FALLBACK(sub_82186E48)
  DestroyRaceMenu(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::DebugEventPage and DebugKindPage: they only print (the print does
// nothing).
extern "C" REX_FUNC(sub_82186900) {
  SBX_RACE_MENU_FALLBACK(sub_82186900)
  (void)g;
}

extern "C" REX_FUNC(sub_821899D0) {
  SBX_RACE_MENU_FALLBACK(sub_821899D0)
  (void)g;
}

// RaceMenu::DebugVariantPage
extern "C" REX_FUNC(sub_82186A68) {
  SBX_RACE_MENU_FALLBACK(sub_82186A68)
  RaceMenuDebugVariantPage();
}

// RaceMenu::Transition0
extern "C" REX_FUNC(sub_821875A8) {
  SBX_RACE_MENU_FALLBACK(sub_821875A8)
  RaceMenuTransition0(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::Transition5
extern "C" REX_FUNC(sub_82188658) {
  SBX_RACE_MENU_FALLBACK(sub_82188658)
  RaceMenuTransition5(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::AskConfirm: r4 the garage's dispatcher.
extern "C" REX_FUNC(sub_82188B50) {
  SBX_RACE_MENU_FALLBACK(sub_82188B50)
  RaceMenuAskConfirm(g, At<RaceMenu>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// RaceMenu::AnimateKindPage
extern "C" REX_FUNC(sub_82187728) {
  SBX_RACE_MENU_FALLBACK(sub_82187728)
  AnimateKindPage(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::KindPage
extern "C" REX_FUNC(sub_82188E40) {
  SBX_RACE_MENU_FALLBACK(sub_82188E40)
  RaceMenuKindPage(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::LeavePage: r4 the garage's dispatcher.
extern "C" REX_FUNC(sub_82189858) {
  SBX_RACE_MENU_FALLBACK(sub_82189858)
  RaceMenuLeavePage(g, At<RaceMenu>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// RaceMenu::StartEvent
extern "C" REX_FUNC(sub_82186B50) {
  SBX_RACE_MENU_FALLBACK(sub_82186B50)
  RaceMenuStartEvent(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::Create
extern "C" REX_FUNC(sub_82186C88) {
  SBX_RACE_MENU_FALLBACK(sub_82186C88)
  CreateRaceMenu(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::Draw: r4 the garage's dispatcher.
extern "C" REX_FUNC(sub_8218A3E0) {
  SBX_RACE_MENU_FALLBACK(sub_8218A3E0)
  DrawRaceMenu(g, At<RaceMenu>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// RaceMenu::Update: r4 the garage's dispatcher.
extern "C" REX_FUNC(sub_8218A4E0) {
  SBX_RACE_MENU_FALLBACK(sub_8218A4E0)
  UpdateRaceMenu(g, At<RaceMenu>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// RaceMenu::SetUpEvents
extern "C" REX_FUNC(sub_82187030) {
  SBX_RACE_MENU_FALLBACK(sub_82187030)
  SetUpEvents(At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::EventPage: r4 the garage's dispatcher.
extern "C" REX_FUNC(sub_82189130) {
  SBX_RACE_MENU_FALLBACK(sub_82189130)
  RaceMenuEventPage(g, At<RaceMenu>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// RaceMenu::VariantPage
extern "C" REX_FUNC(sub_821895B8) {
  SBX_RACE_MENU_FALLBACK(sub_821895B8)
  RaceMenuVariantPage(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::Init: r3 the menu.
extern "C" REX_FUNC(sub_8218AC78) {
  SBX_RACE_MENU_FALLBACK(sub_8218AC78)
  RaceMenu* menu = At<RaceMenu>(ctx.r3.u32);
  static_assert(std::size(kRaceMenuTransitions) == std::size(kRaceMenuSlots));
  AddTransitionsOnFrame(g, &menu->machine, AddressOf(menu), kRaceMenuTransitions, kRaceMenuSlots,
                        std::size(kRaceMenuSlots), 1232);
}

// RaceMenu::Start
extern "C" REX_FUNC(sub_8218A830) {
  SBX_RACE_MENU_FALLBACK(sub_8218A830)
  StartRaceMenu(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::AnimateVariantPage
extern "C" REX_FUNC(sub_82188790) {
  SBX_RACE_MENU_FALLBACK(sub_82188790)
  AnimateVariantPage(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::Transition3
extern "C" REX_FUNC(sub_82187A90) {
  SBX_RACE_MENU_FALLBACK(sub_82187A90)
  RaceMenuTransition3(g, At<RaceMenu>(ctx.r3.u32));
}

// RaceMenu::Refresh: r3 1 when the page was refreshed.
extern "C" REX_FUNC(sub_82189A80) {
  SBX_RACE_MENU_FALLBACK(sub_82189A80)
  ctx.r3.u64 = RefreshRaceMenu(g, At<RaceMenu>(ctx.r3.u32)) ? 1 : 0;
}

// RaceMenu::AnimateEventPage
extern "C" REX_FUNC(sub_82187E50) {
  SBX_RACE_MENU_FALLBACK(sub_82187E50)
  AnimateEventPage(g, At<RaceMenu>(ctx.r3.u32));
}
