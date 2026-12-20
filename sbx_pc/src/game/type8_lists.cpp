// The type 8 mode's list screens: the course list
// (Type8ListScreen over Type8ListBase, a NodeListScreen) and the color list
// (Type8ColorListScreen, a ColorListScreen), each with its part under the list.

#include "base/integer_ops.h"
#include "game/memory.h"
#include "game/menu_sounds.h"
#include "game/race_screens.h"
#include "game/save_data.h"
#include "game/screen_constructors.h"
#include "game/type8_mode.h"

#include "base/settings.h"
#include "game/car_makers.h"
#include "game/car_spec.h"
#include "game/front_end_movies.h"
#include "game/mode_tick.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/sound_layer.h"
#include "game/type67_screens.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/xact.h"
#include "renderer/buffers.h"

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;


constexpr uint32_t kSoundManager = 0x826B5960;

// Type8ListBase's page and step tables (built on first use in .data).
constexpr uint32_t kListPages = 0x8280EFF8;
constexpr uint32_t kListPagesGuard = 0x8280F048;
constexpr uint32_t kListSteps = 0x8280F04C;
constexpr uint32_t kListStepsGuard = 0x8280F07C;

// Its pages and steps.
constexpr int32_t kKindPage = 2;
constexpr int32_t kCoursePage = 3;
constexpr int32_t kOpenPartPage = 4;
constexpr int32_t kPartPage = 5;
constexpr int32_t kYesPage = 6;
constexpr int32_t kFadePage = 8;
constexpr int32_t kLeavePage = 9;
constexpr int32_t kKindStep = 1;
constexpr int32_t kCourseStep = 2;
constexpr int32_t kBackStep = 3;
constexpr int32_t kCourseMovedStep = 4;

// ListScreen::unknown_9792's words the list base reads: named animations and
// nodes.
constexpr int kDimNode = 7;        // Under the live scene.
constexpr int kDimSceneNode = 8;   // Under the main scene.
constexpr int kOpenAnimation = 10;
constexpr int kCourseOpen = 14;
constexpr int kBackAnimation = 15;
constexpr int kOpenLoopA = 16;
constexpr int kOpenLoopB = 17;
constexpr int kOpenOnce = 18;
constexpr int kShownLoops[] = {19, 21, 22};
constexpr int kCourseShownLoop = 20;
constexpr int kCourseLoop = 23;
constexpr int kOpenSecond = 24;
constexpr int kToggleAnimations = 25;  // Two: by the toggle's item.
constexpr int kMoveUp = 30;
constexpr int kMoveDown = 31;
constexpr int kCourseLoops = 36;  // By the course list's item.
constexpr int kKindLoops = 46;    // By the kind list's item (ten).
constexpr int kKindLoopCount = 10;
// unknown_9712's: the main scene.
constexpr int kMainScene = 4;

constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundCancel = 2;
constexpr uint32_t kSoundMove = 4;

// The screens' slots past ListScreenSlots.
constexpr uint32_t kShowMarksSlot = 26;
constexpr uint32_t kSetLabelsSlot = 27;
// The node table's (PairedNodeTable) slot 1: its reset.
constexpr uint32_t kNodeTableResetSlot = 1;
// ListPartBase's.
constexpr uint32_t kPartOpenSlot = 1;
constexpr uint32_t kPartPickSlot = 2;

int32_t Word(const ListScreen* screen, int index) { return screen->unknown_9792[index]; }
// A word picked by a menu's selection (no bounds check, as the original).
int32_t WordBy(const ListScreen* screen, int first, uint32_t selection) {
  return *Element<i32_be>(AddressOf(&screen->unknown_9792[first]), selection);
}

MenuList* KindMenu(Type8ListBase* s) { return At<MenuList>(AddressOf(s->base.unknown_10144)); }
MenuList* CourseMenu(Type8ListBase* s) { return At<MenuList>(AddressOf(s->base.unknown_10216)); }
MenuList* ToggleMenu(Type8ListBase* s) { return At<MenuList>(AddressOf(s->base.unknown_10288)); }
// The course list's first item shown (MenuList::unknown_4[0]).
u32_be& FirstCourse(Type8ListBase* s) { return CourseMenu(s)->unknown_4[0]; }

uint32_t Selection(Guest& g, MenuList* menu) {
  return game::MenuListSelection(menu);  // MenuList::Selection
}
uint32_t PreviousSelection(Guest& g, MenuList* menu) {
  return MenuListPreviousSelection(menu);  // MenuList::PreviousSelection
}
void UpdateMenu(Guest& g, MenuList* menu) { game::MenuListUpdate(g, menu); }
bool Accepted(Guest& g, MenuList* menu) { return game::MenuListAccepted(g, menu); }
bool Cancelled(Guest& g, MenuList* menu) { return game::MenuListCancelled(g, menu); }
void SelectItem(Guest& g, MenuList* menu, uint32_t item) {
  game::MenuListSetSelection(menu, item);  // MenuList::SetSelection
}

uint32_t RunAnimations(Guest& g, UiMovie* movie) {
  return UiMovieRun(g, movie, 0u);
}

// A named animation finished and played (looped too when asked), if any.
void Replay(Guest& g, UiMovie* movie, int32_t named) {
  if (named >= 0) {
    UiMovieFinishNamed(g, movie, named);
    PlayNamed(g, movie, named, 1);
  }
}
void ReplayLooped(Guest& g, UiMovie* movie, int32_t named) {
  if (named >= 0) {
    UiMovieFinishNamed(g, movie, named);
    PlayNamed(g, movie, named, 1);
    LoopNamed(movie, named);
  }
}
void FinishIf(Guest& g, UiMovie* movie, int32_t named) {
  if (named >= 0) {
    UiMovieFinishNamed(g, movie, named);
  }
}

void SetKindScrollText(Guest& g, Type8ListBase* screen) {
  const uint32_t kind = Selection(g, KindMenu(screen));
  ListScreenSetScrollText(g, &screen->base.screen,
                          *Element<i32_be>(AddressOf(&screen->base.unknown_10820), kind), 1);
}

// The course record: SetItemTexts from the first course shown, then the
// item's record loaded.
void LoadCourse(Guest& g, Type8ListBase* screen) {
  g.CallVirtual(screen, ListScreenSlots::kSetItemTexts, uint32_t(FirstCourse(screen)));
  const uint32_t first = FirstCourse(screen);
  NodeListScreenLoadItem(g, &screen->base, first + Selection(g, CourseMenu(screen)));
}

void DeleteIf(Guest& g, uint32_t self, uint32_t flags) {
  if ((flags & 1) != 0) {
    memory::OperatorDelete(g, self);  // operator delete
  }
}

// ---- PairedNodeTable::Clear: the pairs' items hidden and their animations
// finished (the course list left).

void PairedNodeTableClear(Guest& g, PairedNodeTable* paired) {
  NodeTable* table = &paired->table;
  NodePair* pairs = paired->pairs;
  UiMovie* movie = NodeTableMovie(table);
  const int32_t third = int32_t(pairs[2].unknown_0);
  if (third >= 0) {
    // NodeTable's words from 29: the third pair's animations.
    const int32_t named = *Element<i32_be>(AddressOf(&table->words[29]), uint32_t(third));
    if (named >= 0) {
      UiMovieFinishNamed(g, movie, named);
    }
  }
  // NodeTable's words from 2: the items' animations.
  const int32_t first = int32_t(pairs[0].unknown_0);
  if (first >= 0) {
    const int32_t named = *Element<i32_be>(AddressOf(&table->words[2]), uint32_t(first));
    NodeTableShowNode(g, table, uint32_t(first), false, 0);
    if (named >= 0) {
      UiMovieFinishNamed(g, movie, named);
    }
  }
  const int32_t second = int32_t(pairs[1].unknown_0);
  if (second != int32_t(pairs[0].unknown_0) && second >= 0) {
    const int32_t named = *Element<i32_be>(AddressOf(&table->words[2]), uint32_t(second));
    NodeTableShowNode(g, table, uint32_t(second), false, 0);
    if (named >= 0) {
      UiMovieFinishNamed(g, movie, named);
    }
  }
}

// ---- Type8ListBase

void ConstructListBase(Guest& g, Type8ListBase* screen) {
  ConstructNodeListScreen(
      g, reinterpret_cast<NodeListScreen*>(screen));  // NodeListScreen::NodeListScreen
  screen->base.screen.vtable = Type8ListBase::kVtable;
  screen->base.unknown_10820 = 546;
  for (uint32_t i = 0; i < 3; i++) {
    screen->kind_strings[i] = 547 + i;
  }
  screen->course_string = 550;
  screen->prompt_string = -1;
}

void DestroyListBase(Guest& g, Type8ListBase* screen) {
  screen->base.screen.vtable = Type8ListBase::kVtable;
  game::NodeListScreenDestroy(g, guest::At<game::NodeListScreen>(guest::AddressOf(screen)));  // NodeListScreen::~NodeListScreen
}

// Page2: the kind list. A move steps to the new kind; accept opens the
// course list on its first item; cancel fades out; else the toggle.
void ListBaseKindPage(Guest& g, Type8ListBase* screen) {
  guest::StackFrame frame(g.ctx, 112);  // The original's: LoadItem's record sits where its does.
  ListScreen* list = &screen->base.screen;
  MenuList* kinds = KindMenu(screen);
  UpdateMenu(g, kinds);
  if (MenuListMoved(kinds)) {
    PlayMenuSound(g, kSoundMove);
    ListScreenShowSelection(g, list, kinds);
    StartTransition(&list->pages, kKindStep, kNoPage, kKindPage);
    SetKindScrollText(g, screen);
  } else if (Accepted(g, kinds)) {
    PlayMenuSound(g, kSoundAccept);
    StartTransition(&list->pages, kCourseStep, kNoPage, kCoursePage);
    FirstCourse(screen) = 0;
    SelectItem(g, CourseMenu(screen), 0);
    LoadCourse(g, screen);
  } else if (Cancelled(g, kinds)) {
    PlayMenuSound(g, kSoundCancel);
    ShowPage(&list->pages, kFadePage);
    ScreenFadesFadeOut(kType8FadeOutPasses, 0, 0, 0, 0);
  } else {
    MenuList* toggle = ToggleMenu(screen);
    UpdateMenu(g, toggle);
    if (toggle->unknown_24[0] != 0) {
      PlayMenuSound(g, kSoundMove);
      ListScreenOnToggleMoved(g, list, toggle);
    }
  }
}

// Page3: the course list. A move loads the course; accept opens the part;
// cancel clears the course and steps back to the kinds; else the toggle.
void ListBaseCoursePage(Guest& g, Type8ListBase* screen) {
  guest::StackFrame frame(g.ctx, 112);  // The original's: LoadItem's record sits where its does.
  ListScreen* list = &screen->base.screen;
  MenuList* courses = CourseMenu(screen);
  UpdateMenu(g, courses);
  if (MenuListMoved(courses)) {
    PlayMenuSound(g, kSoundMove);
    g.CallVirtual(screen, ListScreenSlots::kSetItemTexts, uint32_t(FirstCourse(screen)));
    PairedNodeTableSavePairs(&screen->base.nodes);
    const uint32_t first = FirstCourse(screen);
    NodeListScreenLoadItem(g, &screen->base, first + Selection(g, courses));
    StartTransition(&list->pages, kCourseMovedStep, kNoPage, kCoursePage);
  } else if (Accepted(g, courses)) {
    PlayMenuSound(g, kSoundAccept);
    ShowPage(&list->pages, kOpenPartPage);
  } else if (Cancelled(g, courses)) {
    PlayMenuSound(g, kSoundCancel);
    PairedNodeTableClear(g, &screen->base.nodes);
    StartTransition(&list->pages, kBackStep, kNoPage, kKindPage);
  } else {
    MenuList* toggle = ToggleMenu(screen);
    UpdateMenu(g, toggle);
    if (toggle->unknown_24[0] != 0) {
      PlayMenuSound(g, kSoundMove);
      ListScreenOnToggleMoved(g, list, toggle);
    }
  }
}

// DimList: the toggle's and the course's loops stop and the two nodes hide
// while the part's prompt is open (`dim`), and come back after.
void ListBaseDimList(Guest& g, Type8ListBase* screen, uint32_t dim) {
  ListScreen* list = &screen->base.screen;
  UiMovie* movie = ListScreenMovie(list);
  MenuList* toggle = ToggleMenu(screen);
  auto toggle_word = [&] { return Word(list, kToggleAnimations + (Selection(g, toggle) == 0 ? 0 : 1)); };
  if (toggle_word() >= 0) {
    if (dim != 0) {
      UiMovieFinishNamed(g, movie, toggle_word());
    } else {
      PlayNamed(g, movie, toggle_word(), 1);
      LoopNamed(movie, toggle_word());
    }
  }
  MenuList* courses = CourseMenu(screen);
  auto course_word = [&] { return WordBy(list, kCourseLoops, Selection(g, courses)); };
  if (course_word() >= 0) {
    if (dim != 0) {
      UiMovieFinishNamed(g, movie, course_word());
    } else {
      PlayNamed(g, movie, course_word(), 1);
      LoopNamed(movie, course_word());
    }
  }
  const int32_t node = Word(list, kDimNode);
  if (node >= 0) {
    dim != 0 ? UiMovieHideNode(movie, -1, node) : UiMovieShowNode(movie, -1, node);
  }
  const int32_t scene_node = Word(list, kDimSceneNode);
  if (scene_node >= 0) {
    const int32_t scene = int32_t(list->unknown_9712[kMainScene]);
    dim != 0 ? UiMovieHideNode(movie, scene, scene_node)
             : UiMovieShowNode(movie, scene, scene_node);
  }
}

// Page4: the part opened, its input on, the prompt's scroll text.
void ListBaseOpenPartPage(Guest& g, Type8ListBase* screen) {
  ListScreen* list = &screen->base.screen;
  if (list->unknown_9676 != 0) {
    g.CallVirtual(At<u32_be>(list->unknown_9676), kPartOpenSlot);  // ListPartBase::Open
    list->part_input = 1;
  }
  ListScreenSetScrollText(g, list, screen->prompt_string, 1);
  ShowPage(&list->pages, kPartPage);
  ListBaseDimList(g, screen, 1);
}

// Page5: the part's answer: yes sets the race, back returns to the course
// list. Without a part, leaves.
void ListBasePartPage(Guest& g, Type8ListBase* screen) {
  ListScreen* list = &screen->base.screen;
  if (list->unknown_9676 == 0) {
    ShowPage(&list->pages, kLeavePage);
    return;
  }
  // r4 passed on (ListPartBase::Pick's argument).
  if (g.CallVirtual(At<u32_be>(list->unknown_9676), kPartPickSlot) == 0) {  // ListPartBase::Pick
    return;
  }
  const Type8PartHeader* part = At<Type8PartHeader>(list->unknown_9676);
  if (part->yes != 0) {
    ShowPage(&list->pages, kYesPage);
    list->part_input = 0;
    list->race_set = 1;
  } else if (part->back != 0) {
    ShowPage(&list->pages, kCoursePage);
    list->part_input = 0;
    ListScreenSetScrollText(g, list, int32_t(screen->course_string), 1);
    ListBaseDimList(g, screen, 0);
  }
}

// Page8: waits for the fade out.
void ListBaseFadePage(Type8ListBase* screen) {
  const ScreenFades& fades = TheScreenFades();
  if ((fades.out_count[0] | fades.in_count[0]) != 0) {
    return;
  }
  ShowPage(&screen->base.screen.pages, kLeavePage);
}

// Step0: the opening animations, the scroll text, the marks and the fade
// in; once done, the shown loops, the kind's loop and the toggle.
uint32_t ListBaseOpeningStep(Guest& g, Type8ListBase* screen) {
  ListScreen* list = &screen->base.screen;
  UiMovie* movie = ListScreenMovie(list);
  if (list->pages.unknown_24 == 0) {
    Replay(g, movie, Word(list, kOpenOnce));
    Replay(g, movie, Word(list, kOpenSecond));
    Replay(g, movie, Word(list, kOpenAnimation));
    ReplayLooped(g, movie, Word(list, kOpenLoopA));
    ReplayLooped(g, movie, Word(list, kOpenLoopB));
    for (int i = 0; i < kKindLoopCount; i++) {
      FinishIf(g, movie, Word(list, kKindLoops + i));
    }
    ListScreenClearScrollText(g, list);
    SetKindScrollText(g, screen);
    g.CallVirtual(screen, kShowMarksSlot, -1);
    ScreenFadesFadeIn(kType8FadeInPasses, 0, 0, 0, 0);
    list->pages.unknown_24 = 1;
  }
  bool done = RunAnimations(g, movie) == 0;
  if (Word(list, kOpenAnimation) < 0 && Word(list, kOpenOnce) < 0) {
    done = true;
  }
  if (done) {
    for (int index : kShownLoops) {
      ReplayLooped(g, movie, Word(list, index));
    }
    ListScreenLoopSecond(g, list, KindMenu(screen));
    ListScreenShowToggle(g, list, ToggleMenu(screen));
  }
  return done ? 1 : 0;
}

// Step1: the kind moved: the old kind's loop finished, the new one's looped,
// the direction's arrow played once for each item moved.
uint32_t ListBaseKindStep(Guest& g, Type8ListBase* screen) {
  ListScreen* list = &screen->base.screen;
  UiMovie* movie = ListScreenMovie(list);
  MenuList* kinds = KindMenu(screen);
  const int32_t selection = int32_t(Selection(g, kinds));
  const int32_t previous = int32_t(PreviousSelection(g, kinds));
  const int32_t moved = selection - previous;
  if (list->pages.unknown_24 == 0) {
    if (moved != 0) {
      if (previous >= 0) {
        FinishIf(g, movie, WordBy(list, kKindLoops, uint32_t(previous)));
      }
      if (selection >= 0) {
        ReplayLooped(g, movie, WordBy(list, kKindLoops, uint32_t(selection)));
      }
      const int32_t arrow = Word(list, moved > 0 ? kMoveDown : kMoveUp);
      FinishIf(g, movie, Word(list, moved > 0 ? kMoveUp : kMoveDown));
      if (arrow >= 0) {
        const uint32_t steps = moved < 0 ? 0u - uint32_t(moved) : uint32_t(moved);
        for (uint32_t i = 0; i < steps; i++) {
          UiMovieFinishNamed(g, movie, arrow);
          PlayNamed(g, movie, arrow);
        }
        if (steps > 1) {
          UiMovieFinishNamed(g, movie, arrow);
        }
      }
    }
    list->pages.unknown_24 = 1;
  }
  RunAnimations(g, movie);
  return 1;
}

// Step2: into the course list: its loops, the color cursor, the node table
// reset and refreshed, the scroll text; once done, the course's loop and
// marks.
uint32_t ListBaseCourseStep(Guest& g, Type8ListBase* screen) {
  ListScreen* list = &screen->base.screen;
  UiMovie* movie = ListScreenMovie(list);
  if (list->pages.unknown_24 == 0) {
    const int32_t loop = Word(list, kCourseLoop);
    if (loop >= 0) {
      PlayNamed(g, movie, loop, 1);
      LoopNamed(movie, Word(list, kCourseLoop));
    }
    if (Word(list, kCourseOpen) >= 0) {
      PlayNamed(g, movie, Word(list, kCourseOpen));
    }
    game::ColorListScreenPlaceColorCursor(guest::At<game::ColorListScreen>(guest::AddressOf(screen)),  // ColorListScreen::PlaceColorCursor
                                          int32_t(Selection(g, CourseMenu(screen))));
    g.CallVirtual(&screen->base.nodes, kNodeTableResetSlot);
    PairedNodeTableRefresh(g, &screen->base.nodes);
    ListScreenSetScrollText(g, list, int32_t(screen->course_string), 1);
    list->pages.unknown_24 = 1;
  }
  bool done = RunAnimations(g, movie) == 0;
  const int32_t open = Word(list, kCourseOpen);
  if (open < 0) {
    done = true;
  }
  if (done) {
    FinishIf(g, movie, open);
    ListScreenLoopItem(g, list, CourseMenu(screen));
    ReplayLooped(g, movie, Word(list, kCourseShownLoop));
    g.CallVirtual(screen, kShowMarksSlot, uint32_t(FirstCourse(screen)));
  }
  return done ? 1 : 0;
}

// Step3: back to the kind list: the course's loop finished, the back
// animation, the marks and the kind's scroll text.
uint32_t ListBaseBackStep(Guest& g, Type8ListBase* screen) {
  ListScreen* list = &screen->base.screen;
  UiMovie* movie = ListScreenMovie(list);
  if (list->pages.unknown_24 == 0) {
    MenuList* courses = CourseMenu(screen);
    if (WordBy(list, kCourseLoops, Selection(g, courses)) >= 0) {
      UiMovieFinishNamed(g, movie, WordBy(list, kCourseLoops, Selection(g, courses)));
    }
    if (Word(list, kBackAnimation) >= 0) {
      PlayNamed(g, movie, Word(list, kBackAnimation));
    }
    g.CallVirtual(screen, kShowMarksSlot, -1);
    SetKindScrollText(g, screen);
    list->pages.unknown_24 = 1;
  }
  bool done = RunAnimations(g, movie) == 0;
  const int32_t back = Word(list, kBackAnimation);
  if (back < 0) {
    done = true;
  }
  if (done) {
    FinishIf(g, movie, back);
    FinishIf(g, movie, Word(list, kCourseLoop));
  }
  return done ? 1 : 0;
}

// Draw: the page from its table (r4 passed on).
void ListBaseDraw(Guest& g, Type8ListBase* screen) {
  guest::StackFrame frame(g.ctx, 224);  // The original's (its pages' records sit below it).
  constexpr uint32_t kEmpty = Transition::kDoNothing;
  const uint32_t table =
      MemberTable(kListPages, kListPagesGuard,
                  {kEmpty, kEmpty, 0x82254FD0, 0x822551B0, 0x822563B8, 0x82256448, 0x82255320, kEmpty,
                   0x82255348, 0x82253190});
  const int32_t page = screen->base.screen.pages.page;
  if (page != kNoPage) {
    CallMember(g, table, page, screen);
  }
}

// Update: the step from its table (steps 4 and 5 the titled list's item
// move and the color list's leaving). Answers the step's.
uint32_t ListBaseUpdate(Guest& g, Type8ListBase* screen) {
  guest::StackFrame frame(g.ctx, 160);  // The original's.
  const int32_t step = screen->base.screen.pages.pending;
  const uint32_t table = MemberTable(kListSteps, kListStepsGuard,
                                     {0x82255B28, 0x82255F48, 0x82256558, 0x82255E08, 0x822560C8, 0x822534D0});
  return CallMember(g, table, step, screen);
}

// ---- Type8ListScreen

namespace {

constexpr uint32_t kListAsset = 22583;
// The course list's item records (16 bytes, eight of them) and its items'
// strings (read-only).
constexpr uint32_t kCourseRecords = 0x82010A48;
constexpr uint32_t kCourseStrings = 0x82010A28;
constexpr uint32_t kCourseCount = 8;
constexpr uint32_t kItemsShown = 6;
// The scene the course texts are in (unknown_9712[8]).
constexpr int kTextScene = 8;
constexpr uint32_t kLabelScene = 19;
constexpr uint32_t kLabelStrings[] = {128, 129, 130};
// The menu music: cue 2 stopped if playing, cue 0 played if not.
constexpr uint32_t kMenuBank = 1;
constexpr uint32_t kStoppedCue = 2;
constexpr uint32_t kMusicCue = 0;

constexpr uint32_t kUpDown[4] = {kMenuDown, kMenuUp, kMenuLeft, kMenuRight};
constexpr uint32_t kLeftRight[4] = {kMenuRight, kMenuLeft, kMenuDown, kMenuUp};

u32_be* SoundManager() { return At<u32_be>(*At<u32_be>(kSoundManager)); }

// The menu music on the original's frame: {cue, bank} pairs at `at`.
bool CuePlaying(Guest& g, const guest::StackFrame& frame, uint32_t at, uint32_t cue) {
  u32_be* words = At<u32_be>(frame.Local(at));
  words[0] = cue;
  words[1] = kMenuBank;
  return (g.CallVirtual(SoundManager(), AudioManagerSlots::kIsCuePlaying, &words[1], &words[0]) & 0xFF) != 0;
}

// The menu music: cue 2 stopped if it's playing, cue 0 played if it isn't
// (their {cue, bank} words on the original's frame, +96 on).
void PlayMenuMusic(Guest& g, const guest::StackFrame& frame) {
  if (CuePlaying(g, frame, 96, kStoppedCue)) {
    u32_be* words = At<u32_be>(frame.Local(104));
    words[0] = kStoppedCue;
    words[1] = kMenuBank;
    g.CallVirtual(SoundManager(), AudioManagerSlots::kStopCue, &words[1], &words[0]);
  }
  if (!CuePlaying(g, frame, 112, kMusicCue)) {
    u32_be* words = At<u32_be>(frame.Local(120));
    words[0] = kMusicCue;
    words[1] = kMenuBank;
    PlaySoundCue(g, &words[1], &words[0]);  // MenuMusic::Play
  }
}

}  // namespace

void ConstructListScreen(Guest& g, Type8ListScreen* screen) {
  ListScreen* list = &screen->list.base.screen;
  auto table = [&] { return At<NodeTable>(list->table); };
  ConstructListBase(g, &screen->list);
  list->vtable = Type8ListScreen::kVtable;
  ConstructListPart(g, &screen->part);
  list->unknown_9676 = AddressOf(&screen->part);
  constexpr int32_t kNodes9712[][2] = {{0, 0},  {1, 10}, {2, 11}, {3, 15}, {4, 6}, {5, 2}, {6, 20},
                                       {7, 1},  {8, 20}, {9, 0},  {10, 8}, {11, 9}, {14, 3}};
  constexpr int32_t kWords9792[][2] = {
      {2, 0},    {3, 1},    {4, 0},    {5, 4},    {6, 0},    {7, 7},    {8, 1},    {9, 0},
      {10, 143}, {14, 144}, {15, 145}, {16, 146}, {17, 0},   {19, 60},  {20, 148}, {21, 5},
      {22, -1},  {24, 4},   {25, 6},   {26, 7},   {27, 65},  {28, 117}, {29, 118}, {30, 78},
      {31, 79},  {34, 130}, {35, 129}, {46, 68},  {47, 69},  {48, 70}};
  for (const auto& [index, value] : kNodes9712) {
    list->unknown_9712[index] = value;
  }
  for (const auto& [index, value] : kWords9792) {
    list->unknown_9792[index] = value;
  }
  for (int i = 0; i < 6; i++) {
    list->unknown_9792[kCourseLoops + i] = 107 + i;
  }
  list->unknown_9772[1] = 0x82626F7C;  // The node arrays (in .data).
  list->unknown_9708 = 1;
  list->unknown_9784 = 2;
  list->unknown_9788 = 1;
  screen->list.prompt_string = 10;
  // The node table: its sets, the items' animations and nodes, eight more
  // animations, the mark children and the second set's first nodes.
  table()->words[0] = 10;
  table()->words[1] = 9;
  for (int i = 0; i < 4; i++) {
    table()->words[72 + i] = 6 + i;
  }
  for (int i = 0; i < 27; i++) {
    table()->words[37 + i] = 1 + i;
    table()->words[2 + i] = 8 + i;
  }
  for (int i = 0; i < 8; i++) {
    table()->words[29 + i] = 39 + i;
  }
  table()->unknown_420[0] = 6;
  table()->unknown_420[1] = 55;
}

void DestroyListScreen(Guest& g, Type8ListScreen* screen) {
  DestroyListPart(g, &screen->part);
  DestroyListBase(g, &screen->list);
}

// SetUpMenus: the course list (8, 6 shown), the toggle (on its second item)
// and the kinds (3), the texts and labels, the first course, the toggle's
// arrows, then the menu music.
void ListScreenSetUpMenus(Guest& g, Type8ListScreen* screen) {
  guest::StackFrame frame(g.ctx, 176);
  Type8ListBase* base = &screen->list;
  InitMenu(g, frame, CourseMenu(base), kCourseCount, kItemsShown, kUpDown);
  MenuList* toggle = ToggleMenu(base);
  InitMenu(g, frame, toggle, 2, 2, kLeftRight);
  SelectItem(g, toggle, 1);
  InitMenu(g, frame, KindMenu(base), 3, 3, kUpDown);
  g.CallVirtual(screen, ListScreenSlots::kSetItemTexts, 0u);
  g.CallVirtual(screen, kSetLabelsSlot);
  NodeListScreenLoadItem(g, &base->base, 0);
  ListScreenOnToggleMoved(g, &base->base.screen, toggle);
  PlayMenuMusic(g, frame);
}

// ItemInfo: course `item`'s record (items 0 to 7).
void ListScreenItemInfo(uint32_t item, u32_be* record) {
  if (item >= kCourseCount) {
    return;
  }
  const u32_be* from = Element<u32_be>(kCourseRecords, item * 4);
  for (int i = 0; i < 4; i++) {
    record[i] = from[i];
  }
}

// SetItemTexts: six courses' names from `first` on.
void ListScreenSetItemTexts(Guest& g, Type8ListScreen* screen, uint32_t first) {
  ListScreen* list = &screen->list.base.screen;
  UiMovie* movie = ListScreenMovie(list);
  for (uint32_t i = 0; i < kItemsShown; i++) {
    SetSceneText(g, movie, list->unknown_9712[kTextScene], 5 + i, *Element<u32_be>(kCourseStrings, first + i));
  }
}

void ListScreenSetLabels(Guest& g, Type8ListScreen* screen) {
  UiMovie* movie = ListScreenMovie(&screen->list.base.screen);
  for (uint32_t i = 0; i < 3; i++) {
    SetSceneText(g, movie, kLabelScene, 5 + i, kLabelStrings[i]);
  }
}

// ShowMarks: node 7 shown unless `marks` is negative, then node 17 unless
// it's 0 and node 18 unless it's 2.
void ListScreenShowMarks(Type8ListScreen* screen, int32_t marks) {
  UiMovie* movie = ListScreenMovie(&screen->list.base.screen);
  MovieNode* node = UiMovieFindNode(movie, -1, 7);
  if (marks < 0) {
    node->visible = 0;
    return;
  }
  node->visible = 1;
  UiMovieFindNode(movie, -1, 17)->visible = marks != 0 ? 1 : 0;
  UiMovieFindNode(movie, -1, 18)->visible = marks != 2 ? 1 : 0;
}

// ---- The races both list screens set up: both players' garage cars on the
// route picked, racing (play mode 4, race mode 5).

namespace {

constexpr uint32_t kRaceZero = 0x82000A24;  // A float (0): the racers' distance.
constexpr uint32_t kPlayMode = 4;
constexpr uint32_t kRaceMode = 5;
constexpr uint32_t kRaceRouteKind = 48;
constexpr uint32_t kRaceMessage = 4;  // The screen leaves for the race.

RaceData* Race() { return At<RaceData>(*At<u32_be>(kRaceDataPointer)); }

void BeginRace(Guest& g) {
  game::race_setup::ResetRaceData(g);  // RaceData::ResetGlobal
  race_setup::ClearStages(g, &Race()->stages);
  Race()->play_mode = kPlayMode;
  Race()->race_mode = kRaceMode;
}

void SetRaceVariant(Guest& g, uint32_t variant) {
  game::RaceDataSetCourseVariant(int32_t(variant));  // RaceData::SetCourseVariant
}

// The toggle's first item races with 3 (RaceData::SetWord59618), the second 0.
void SetRaceToggle(Guest& g, MenuList* toggle) {
  game::RaceDataSetWord59618(Selection(g, toggle) == 0 ? 3u : 0u);
}

// A player's garage car made a racer on `car` (the original's frame), with
// `flag` in its +3892 and `word` its stage word.
void AddPlayerRacer(Guest& g, Car* car, uint32_t player, uint32_t flag, uint32_t word) {
  // A garage car starts with the car's record (Car's first bytes).
  const Car* garage = reinterpret_cast<const Car*>(Element<GarageCar>(kGarageCars, player)->car);
  game::race_setup::InitRecord(g, reinterpret_cast<game::RacerRecord*>(car));  // RacerRecord::Init (the car is its first)
  race_setup::SetModel(g, car, garage->car_id);
  car->unknown_3892 = flag;
  renderer::Memcpy(g, AddressOf(car), AddressOf(garage), GarageCar::kCarBytes);  // memcpy
  RefreshCar(g, *car);
  game::race_setup::RaceAddRacer(g, car, 0u, float(double(guest::LoadFloat(g.base, kRaceZero))), 0u);  // Race::AddRacer
  race_setup::StagesAddRacer(&Race()->stages, int32_t(player), word, -1);
}

void FinishRace(Guest& g, uint32_t type) {
  Race()->stages.SetType(int32_t(type), -1);  // Stages::SetType
  game::race_setup::PlaceRacers(g);  // Race::PlaceRacers
}

}  // namespace

// Type8ListScreen::SetUpRace: the course picked (the kind its variant), each
// player's car with its setting.
void ListScreenSetUpRace(Guest& g, Type8ListScreen* screen, MessageDispatcher* messages) {
  guest::StackFrame frame(g.ctx, 4096);
  Type8ListBase* base = &screen->list;
  BeginRace(g);
  SetRaceVariant(g, Selection(g, KindMenu(base)));
  // The original's jump table maps courses 0 to 7 to routes 0 to 7 (there
  // are eight).
  const uint32_t selection = Selection(g, CourseMenu(base));
  const uint32_t route = FirstCourse(base) + selection;
  game::race_setup::StagesSetRoute(g, &Race()->stages, route, kRaceRouteKind, -1);  // Stages::SetRoute
  game::race_setup::RaceSetRoute(g, route, kRaceRouteKind);                        // Race::SetRoute
  SetRaceToggle(g, ToggleMenu(base));
  Car* car = At<Car>(frame.Local(80));
  for (uint32_t player = 0; player < 2; player++) {
    const uint32_t setting = Selection(g, &screen->part.inner.players[player].setting);
    AddPlayerRacer(g, car, player, setting == 0 ? 1 : 0, 2);
  }
  FinishRace(g, 1);
  QueueMessage(messages, kRaceMessage);
}

// ---- Type8ColorListScreen

namespace {

constexpr uint32_t kColorAsset = 22584;
// The color list's 28-byte item records (nine) and its strings (read-only).
constexpr uint32_t kColorItems = 0x82010898;
constexpr uint32_t kColorItemStrings = 0x82010848;
constexpr uint32_t kColorDetailStrings = 0x8201086C;
constexpr uint32_t kColorLabelStrings = 0x8201088C;
// The routes by the first list's item (the original's jump table).
constexpr uint32_t kColorRoutes[] = {0, 2, 4, 6, 7, 8, 10, 12, 13};
constexpr uint32_t kColorItemCount = 9;
constexpr uint32_t kDetailScene = 9;
constexpr uint32_t kColorLabelScene = 20;
// Type8ColorListPart's slots 11 and 12: a player's side is the first, and
// their number.
constexpr uint32_t kPartSideIsFirstSlot = 11;
constexpr uint32_t kPartNumberSlot = 12;
constexpr uint32_t kColorSetLabelsSlot = 28;
constexpr uint32_t kRacePickedState = 10;

struct ColorItem {
  u32_be unknown_0[2];
  i32_be detail_count;  // The item's list's entries.
  u32_be details[2];    // Detail strings' indexes.
  u32_be marks[2];      // The node table's mark bit numbers (one per detail).
};
GUEST_SIZE(ColorItem, 28);

const ColorItem* ColorItemAt(uint32_t item) { return Element<ColorItem>(kColorItems, item); }

}  // namespace

void ConstructColorListScreen(Guest& g, Type8ColorListScreen* screen) {
  ListScreen* list = &screen->base;
  ConstructColorListScreen(g, screen);  // ColorListScreen::ColorListScreen
  list->vtable = Type8ColorListScreen::kVtable;
  ConstructColorListPart(g, &screen->part);
  list->unknown_9676 = AddressOf(&screen->part);
  constexpr int32_t kNodes9712[][2] = {{0, 0}, {1, 10}, {2, 11}, {3, 16}, {4, 6},  {5, 2}, {6, 9},
                                       {7, 1}, {8, 21}, {9, 0},  {10, 8}, {11, 9}, {14, 3}};
  constexpr int32_t kWords9792[][2] = {
      {2, 0},    {3, 1},    {4, 0},    {5, 4},    {6, 0},    {7, 7},    {8, 1},    {9, 0},
      {10, 165}, {12, 166}, {13, 168}, {14, 167}, {15, 169}, {16, 170}, {17, 0},   {18, -1},
      {19, 47},  {20, 171}, {21, 5},   {24, -1},  {25, 6},   {26, 7},   {27, 87},  {28, 139},
      {29, 140}, {30, 100}, {31, 101}, {32, 20},  {33, 21},  {34, 152}, {35, 151}, {66, 141},
      {67, 142}, {68, 143}, {76, 155}, {77, 156}, {78, 157}};
  for (const auto& [index, value] : kNodes9712) {
    list->unknown_9712[index] = value;
  }
  for (const auto& [index, value] : kWords9792) {
    list->unknown_9792[index] = value;
  }
  for (int i = 0; i < 3; i++) {
    list->unknown_9792[36 + i] = 129 + i;  // The colors' loops.
    list->unknown_9792[46 + i] = 90 + i;
    list->unknown_9792[56 + i] = 10 + i;
  }
  list->unknown_9680[1] = 0;
  list->unknown_9708 = 1;
  list->unknown_9772[1] = 0x82626F68;  // The node arrays (in .data).
  list->unknown_9784 = 2;
  list->unknown_9788 = 1;
  screen->texts[5] = 13;
  // The color node table: its sets and grids, the items' animations, nodes
  // and marks (by their records' marks), the mark children through the
  // screen's table pointer.
  NodeTable* nodes = &screen->nodes.paired.table;
  nodes->words[0] = 12;
  nodes->words[1] = 11;
  nodes->unknown_420[0] = 5;
  nodes->unknown_420[1] = 20;
  constexpr int32_t kGrid[][2] = {{2, 79}, {3, 76}, {4, 77}, {6, 78}, {7, 80}, {8, 81},
                                  {11, 67}, {12, 64}, {13, 65}, {15, 66}, {16, 68}, {17, 69}};
  for (const auto& [index, value] : kGrid) {
    screen->nodes.unknown_476[index] = value;
  }
  for (int i = 0; i < 4; i++) {
    At<NodeTable>(list->table)->words[72 + i] = 6 + i;
  }
  for (uint32_t i = 0; i < 15; i++) {
    nodes->words[2 + i] = 48 + int32_t(i);
    nodes->words[37 + i] = 1 + int32_t(i);
    // Past the nine records the table reads the next .rdata words, as the original.
    const ColorItem* item = ColorItemAt(i);
    uint32_t marks = 0;
    if (item->detail_count >= 2) {
      marks = base::Bit(item->marks[1]) | base::Bit(item->marks[0]);
    } else if (item->detail_count > 0) {
      marks = base::Bit(item->marks[0]);
    }
    nodes->unknown_312[i] = marks;
  }
}

void DestroyColorListScreen(Guest& g, Type8ColorListScreen* screen) {
  DestroyColorListPart(g, &screen->part);
  game::ColorListScreenDestroy(g, guest::At<game::ColorListScreen>(guest::AddressOf(screen)));  // ColorListScreen::~ColorListScreen
}

// SetUpMenus: the first list (9, 3 shown), the toggle (on its second item),
// the colors (3), the item's list (2), the labels, the first item loaded,
// the toggle's arrows, then the menu music.
void ColorListScreenSetUpMenus(Guest& g, Type8ColorListScreen* screen) {
  guest::StackFrame frame(g.ctx, 176);
  InitMenu(g, frame, &screen->items, kColorItemCount, 3, kUpDown);
  InitMenu(g, frame, &screen->toggle, 2, 2, kLeftRight);
  SelectItem(g, &screen->toggle, 1);
  InitMenu(g, frame, &screen->colors, 3, 3, kUpDown);
  InitMenu(g, frame, &screen->list, 2, 2, kUpDown);
  g.CallVirtual(screen, kColorSetLabelsSlot);
  game::ColorListScreenLoadItem(g, guest::At<game::ColorListScreen>(guest::AddressOf(screen)), 0u,
                                -1);  // ColorListScreen::LoadItem
  ListScreenOnToggleMoved(g, &screen->base, &screen->toggle);
  PlayMenuMusic(g, frame);
}

// ItemInfo: item (0 to 8)'s record copied out; answers the record.
uint32_t ColorListScreenItemInfo(Guest& g, uint32_t item, uint32_t record) {
  if (item >= kColorItemCount) {
    return record;
  }
  return renderer::Memcpy(g, record, AddressOf(ColorItemAt(item)), uint32_t(sizeof(ColorItem)));  // memcpy
}

// SetItemText: three rows' strings from `first` on.
void ColorListScreenSetItemText(Guest& g, Type8ColorListScreen* screen, uint32_t first) {
  UiMovie* movie = ListScreenMovie(&screen->base);
  for (uint32_t i = 0; i < 3; i++) {
    SetSceneText(g, movie, screen->base.unknown_9712[kTextScene], 5 + i,
                 *Element<u32_be>(kColorItemStrings, first + i));
  }
}

// ClearItemText: rows 0 to 2 cleared but `kept`.
void ColorListScreenClearItemText(Guest& g, Type8ColorListScreen* screen, int32_t kept) {
  UiMovie* movie = ListScreenMovie(&screen->base);
  for (int32_t i = 0; i < 3; i++) {
    if (i != kept) {
      UiMovieClearText(g, movie, screen->base.unknown_9712[kTextScene], 5 + i);
    }
  }
}

// SetDetails: the item's list (its count from the record) and its two
// detail texts (cleared past the count).
void ColorListScreenSetDetails(Guest& g, Type8ColorListScreen* screen, uint32_t item) {
  guest::StackFrame frame(g.ctx, 160);
  UiMovie* movie = ListScreenMovie(&screen->base);
  const ColorItem* record = ColorItemAt(item);
  InitMenu(g, frame, &screen->list, uint32_t(record->detail_count), 2, kUpDown);
  for (int32_t i = 0; i < 2; i++) {
    if (i < record->detail_count) {
      SetSceneText(g, movie, int32_t(kDetailScene), uint32_t(5 + i),
                   *Element<u32_be>(kColorDetailStrings, record->details[i]));
    } else {
      UiMovieClearText(g, movie, kDetailScene, 5 + i);
    }
  }
}

void ColorListScreenSetLabels(Guest& g, Type8ColorListScreen* screen) {
  UiMovie* movie = ListScreenMovie(&screen->base);
  for (uint32_t i = 0; i < 3; i++) {
    SetSceneText(g, movie, int32_t(kColorLabelScene), 5 + i, *Element<u32_be>(kColorLabelStrings, i));
  }
}

// SetUpRace: the route by the item and its list's entry, the color the
// variant, each player's car with their side and number.
void ColorListScreenSetUpRace(Guest& g, Type8ColorListScreen* screen, MessageDispatcher* messages) {
  guest::StackFrame frame(g.ctx, 4112);
  BeginRace(g);
  SetRaceVariant(g, Selection(g, &screen->colors));
  const uint32_t first = screen->items.unknown_4[0];
  const uint32_t item = first + Selection(g, &screen->items);
  // Items past 8 (never: the list has nine) jump past the original's table.
  const uint32_t route = Selection(g, &screen->list) + kColorRoutes[item < kColorItemCount ? item : 0];
  game::race_setup::RaceSetRoute(g, 0u, route);                                   // Race::SetRoute
  game::race_setup::StagesSetRoute(g, &Race()->stages, 0u, route, -1);              // Stages::SetRoute
  SetRaceToggle(g, &screen->toggle);
  Car* car = At<Car>(frame.Local(80));
  for (uint32_t player = 0; player < 2; player++) {
    const uint32_t first_side = g.CallVirtual(&screen->part, kPartSideIsFirstSlot, player);
    const uint32_t number = g.CallVirtual(&screen->part, kPartNumberSlot, player);
    AddPlayerRacer(g, car, player, first_side, number);
  }
  FinishRace(g, 0);
  screen->base.machine.state = kRacePickedState;
  QueueMessage(messages, kRaceMessage);
}

// InitMachine: ListScreen's handlers.
void ColorListScreenInitMachine(Guest& g, Type8ColorListScreen* screen) {
  constexpr Transition kTransitions[] = {
      {0, 1, 0x8224EF90, 0},   // ListScreen::OnEnter
      {1, 1, 0x8224EE80, 2},   // OpenMovie
      {2, 1, 0x8224EFF0, 0},   // WaitForMovie
      {4, 1, 0x8224F910, 5},   // Show
      {5, 1, 0x8224EE98, 0},   // Draw
      {5, 0, 0x8224F130, 0},   // Update
      {5, 17, 0x8224EEF8, 8},  // Suspend
      {8, 3, 0x8224EF08, 0},   // Resume
      {9, 16, 0x8224F118, 0},  // Open
      {5, 4, 0x8224F0D8, 0},   // Leave
      {9, 4, 0x8224F0D8, 0},
      {10, 4, 0x8224F0D8, 0},
      {7, 4, 0x8224F088, 0},   // OnLeft
  };
  constexpr FunctorSlots kSlots[] = {{484, 516}, {324, 740}, {196, 612}, {452, 868}, {260, 676},
                                     {388, 804}, {132, 548}, {164, 580}, {228, 644}, {292, 708},
                                     {356, 772}, {420, 836}, {100, 900}};
  static_assert(std::size(kTransitions) == std::size(kSlots));
  AddAdjustedTransitionsOnFrame(g, &screen->base.machine, AddressOf(screen), kTransitions, kSlots,
                                std::size(kTransitions), 992);
}

}  // namespace

}  // namespace game

using namespace game;

#define SBX_TYPE8_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();         \
  Guest g(ctx, base);

namespace {
Type8ListBase* ListBaseAt(uint32_t address) { return At<Type8ListBase>(address); }
Type8ListScreen* ListScreenAt(uint32_t address) { return At<Type8ListScreen>(address); }
Type8ColorListScreen* ColorScreenAt(uint32_t address) { return At<Type8ColorListScreen>(address); }
}  // namespace

// PairedNodeTable::Clear
extern "C" GUEST_FUNC(sub_822465D8) {
  SBX_TYPE8_FALLBACK(sub_822465D8)
  PairedNodeTableClear(g, At<PairedNodeTable>(ctx.r3.u32));
}

// ---- Type8ListBase: r3 the screen.

extern "C" GUEST_FUNC(sub_82254F18) {
  SBX_TYPE8_FALLBACK(sub_82254F18)
  const uint32_t self = ctx.r3.u32;
  ConstructListBase(g, ListBaseAt(self));
  ctx.r3.u64 = self;
}

void game::Type8ListBaseDestroy(Guest& g, Type8ListBase* screen) { DestroyListBase(g, screen); }

extern "C" GUEST_FUNC(sub_82254F90) {
  SBX_TYPE8_FALLBACK(sub_82254F90)
  game::Type8ListBaseDestroy(g, ListBaseAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82255568) {
  SBX_TYPE8_FALLBACK(sub_82255568)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyListBase(g, ListBaseAt(self));
  DeleteIf(g, self, flags);
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_82254FD0) {
  SBX_TYPE8_FALLBACK(sub_82254FD0)
  ListBaseKindPage(g, ListBaseAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822551B0) {
  SBX_TYPE8_FALLBACK(sub_822551B0)
  ListBaseCoursePage(g, ListBaseAt(ctx.r3.u32));
}

// Page6: leaves.
extern "C" GUEST_FUNC(sub_82255320) {
  SBX_TYPE8_FALLBACK(sub_82255320)
  ShowPage(&ListBaseAt(ctx.r3.u32)->base.screen.pages, kLeavePage);
}

extern "C" GUEST_FUNC(sub_82255348) {
  SBX_TYPE8_FALLBACK(sub_82255348)
  ListBaseFadePage(ListBaseAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82255B28) {
  SBX_TYPE8_FALLBACK(sub_82255B28)
  ctx.r3.u64 = ListBaseOpeningStep(g, ListBaseAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82255E08) {
  SBX_TYPE8_FALLBACK(sub_82255E08)
  ctx.r3.u64 = ListBaseBackStep(g, ListBaseAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82255F48) {
  SBX_TYPE8_FALLBACK(sub_82255F48)
  ctx.r3.u64 = ListBaseKindStep(g, ListBaseAt(ctx.r3.u32));
}

// Type8ListBase::DimList: r4 1 dims, 0 restores.
extern "C" GUEST_FUNC(sub_82256140) {
  SBX_TYPE8_FALLBACK(sub_82256140)
  ListBaseDimList(g, ListBaseAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_822563B8) {
  SBX_TYPE8_FALLBACK(sub_822563B8)
  ListBaseOpenPartPage(g, ListBaseAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82256448) {
  SBX_TYPE8_FALLBACK(sub_82256448)
  ListBasePartPage(g, ListBaseAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82256558) {
  SBX_TYPE8_FALLBACK(sub_82256558)
  ctx.r3.u64 = ListBaseCourseStep(g, ListBaseAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822566D8) {
  SBX_TYPE8_FALLBACK(sub_822566D8)
  ListBaseDraw(g, ListBaseAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82256828) {
  SBX_TYPE8_FALLBACK(sub_82256828)
  ctx.r3.u64 = ListBaseUpdate(g, ListBaseAt(ctx.r3.u32));
}

// ---- Type8ListScreen: r3 the screen.

game::Type8ListScreen* game::Type8ListScreenConstruct(Guest& g, Type8ListScreen* screen) {
  ConstructListScreen(g, screen);
  return screen;
}

extern "C" GUEST_FUNC(sub_8223D480) {
  SBX_TYPE8_FALLBACK(sub_8223D480)
  ctx.r3.u64 = AddressOf(game::Type8ListScreenConstruct(g, ListScreenAt(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_8223D6C8) {
  SBX_TYPE8_FALLBACK(sub_8223D6C8)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyListScreen(g, ListScreenAt(self));
  DeleteIf(g, self, flags);
  ctx.r3.u64 = self;
}

// Type8ListScreen::OpenMovie and IsLoaded: UiMovies::Open's and IsLoaded's
// answers.
extern "C" GUEST_FUNC(sub_8223D720) {
  SBX_TYPE8_FALLBACK(sub_8223D720)
  ctx.r3.u64 =
      UiMoviesOpen(g, ListScreenAt(ctx.r3.u32)->list.base.screen.unknown_9680[0], kListAsset);
}

extern "C" GUEST_FUNC(sub_8223D8C8) {
  SBX_TYPE8_FALLBACK(sub_8223D8C8)
  ctx.r3.u64 = UiMoviesIsLoaded(ListScreenAt(ctx.r3.u32)->list.base.screen.unknown_9680[0]);
}

extern "C" GUEST_FUNC(sub_8223D730) {
  SBX_TYPE8_FALLBACK(sub_8223D730)
  ListScreenSetUpMenus(g, ListScreenAt(ctx.r3.u32));
}

// Type8ListScreen::ItemInfo: r4 the item, r5 the record (r3 kept).
extern "C" GUEST_FUNC(sub_8223D8D0) {
  SBX_TYPE8_FALLBACK(sub_8223D8D0)
  ListScreenItemInfo(ctx.r4.u32, At<u32_be>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_8223D910) {
  SBX_TYPE8_FALLBACK(sub_8223D910)
  ListScreenSetItemTexts(g, ListScreenAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8223D980) {
  SBX_TYPE8_FALLBACK(sub_8223D980)
  ListScreenSetLabels(g, ListScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8223DA00) {
  SBX_TYPE8_FALLBACK(sub_8223DA00)
  ListScreenShowMarks(ListScreenAt(ctx.r3.u32), ctx.r4.s32);
}

// Type8ListScreen::SetUpRace: r4 the dispatcher.
extern "C" GUEST_FUNC(sub_8223DAB0) {
  SBX_TYPE8_FALLBACK(sub_8223DAB0)
  ListScreenSetUpRace(g, ListScreenAt(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// ---- Type8ColorListScreen: r3 the screen.

game::Type8ColorListScreen* game::Type8ColorListScreenConstruct(Guest& g, Type8ColorListScreen* screen) {
  ConstructColorListScreen(g, screen);
  return screen;
}

extern "C" GUEST_FUNC(sub_8223C2F8) {
  SBX_TYPE8_FALLBACK(sub_8223C2F8)
  ctx.r3.u64 = AddressOf(game::Type8ColorListScreenConstruct(g, ColorScreenAt(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_8223C5F0) {
  SBX_TYPE8_FALLBACK(sub_8223C5F0)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyColorListScreen(g, ColorScreenAt(self));
  DeleteIf(g, self, flags);
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_8223C648) {
  SBX_TYPE8_FALLBACK(sub_8223C648)
  ctx.r3.u64 = UiMoviesOpen(g, ColorScreenAt(ctx.r3.u32)->base.unknown_9680[0], kColorAsset);
}

extern "C" GUEST_FUNC(sub_8223C658) {
  SBX_TYPE8_FALLBACK(sub_8223C658)
  ColorListScreenSetUpMenus(g, ColorScreenAt(ctx.r3.u32));
}

// Type8ColorListScreen::ItemInfo: r4 the item, r5 the record.
extern "C" GUEST_FUNC(sub_8223C810) {
  SBX_TYPE8_FALLBACK(sub_8223C810)
  ctx.r3.u64 = ColorListScreenItemInfo(g, ctx.r4.u32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_8223C838) {
  SBX_TYPE8_FALLBACK(sub_8223C838)
  ColorListScreenSetItemText(g, ColorScreenAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8223C8A8) {
  SBX_TYPE8_FALLBACK(sub_8223C8A8)
  ColorListScreenClearItemText(g, ColorScreenAt(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_8223C908) {
  SBX_TYPE8_FALLBACK(sub_8223C908)
  ColorListScreenSetDetails(g, ColorScreenAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8223C9D8) {
  SBX_TYPE8_FALLBACK(sub_8223C9D8)
  ColorListScreenSetLabels(g, ColorScreenAt(ctx.r3.u32));
}

// Type8ColorListScreen::SetUpRace: r4 the dispatcher.
extern "C" GUEST_FUNC(sub_8223CAA0) {
  SBX_TYPE8_FALLBACK(sub_8223CAA0)
  ColorListScreenSetUpRace(g, ColorScreenAt(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8223CD18) {
  SBX_TYPE8_FALLBACK(sub_8223CD18)
  ColorListScreenInitMachine(g, ColorScreenAt(ctx.r3.u32));
}

// Empty functions (a lone return; nothing in the image refers to them).
extern "C" GUEST_FUNC(sub_8223C834) {
  SBX_TYPE8_FALLBACK(sub_8223C834)
  (void)g;
}
