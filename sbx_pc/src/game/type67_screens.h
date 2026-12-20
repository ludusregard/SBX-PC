// The type 6 and 7 modes' screens: the node tables, list, node and panel
// screens, the dialogs, the first screens, the controller pages and the
// modes themselves. Their layouts are in
// screen_constructors.h (the parts as the constructors make them) and
// stand_models.h (the garage stage).

#pragma once

#include <initializer_list>

#include "base/settings.h"
#include "game/car_screens.h"
#include "game/guest_types.h"
#include "game/menu.h"
#include "game/race_screens.h"
#include "game/screen_constructors.h"

#include <initializer_list>


// An override's flag check: with the flag off the recompiled function runs.
#define SBX_TYPE67_FALLBACK(name)                \
  GUEST_FUNC_PROLOGUE();                         \
  guest::Guest g(ctx, base);

namespace game {

struct UiMovie;
struct MessageDispatcher;

// The car a type 6 or 7 mode's screens show (type 6 at 0x82626748, type 7 at
// 0x82627128): a garage car and the car list's picks it came from.
struct Type67Car {
  uint8_t car[1964];  // A SavedCar's bytes (a Car's first 1,880).
  u32_be unknown_1964;
  i32_be tab;    // The car list's tab (2: the garage; -1 none picked).
  i32_be entry;  // Its entry in the tab.
  i32_be color;
};
GUEST_OFFSET(Type67Car, tab, 1968);
constexpr uint32_t kType6Car = 0x82626748;
constexpr uint32_t kType7Car = 0x82627128;

// The panel screens (the car pick): Type6PanelScreen and Type7PanelScreen.
struct PanelScreen {
  MachineScreen base;
  i32_be dialog;  // The quit dialog: 0 none, 1 asked, 2 yes (fade out, then leave).
  i32_be answer;  // Its answer: -1 none, 0 yes, 1 no, 2 back.
  PanelGroup group_a;
  uint8_t unknown_9700[8];
  PanelGroup group_b;
  uint8_t unknown_9744[8];
  SinglePanelSet cars;
  GroupPair groups;
};
GUEST_OFFSET(PanelScreen, dialog, 9656);
GUEST_OFFSET(PanelScreen, group_a, 9664);
GUEST_OFFSET(PanelScreen, group_b, 9708);
GUEST_OFFSET(PanelScreen, cars, 9752);
GUEST_OFFSET(PanelScreen, groups, 11728);
GUEST_SIZE(PanelScreen, 11744);

struct PanelScreenSlots {
  static constexpr uint32_t kSetUp = 0;
  static constexpr uint32_t kInitMachine = 1;
  static constexpr uint32_t kIsLoaded = 2;
  static constexpr uint32_t kPickCar = 3;
  static constexpr uint32_t kBack = 4;
  static constexpr uint32_t kOpenPowerGraph = 5;
  static constexpr uint32_t kCarTab = 6;
  static constexpr uint32_t kCarEntry = 7;
  static constexpr uint32_t kCarColor = 8;
  static constexpr uint32_t kAfterList = 10;  // Empty in both screens.
  static constexpr uint32_t kOpenMovies = 13;
  static constexpr uint32_t kDeleteMovies = 18;
};

// GroupPair (0x82010D34) and SingleGroup (0x82010D54).
struct GroupPairSlots {
  static constexpr uint32_t kRun = 1;
  static constexpr uint32_t kWaitForFade = 2;
  static constexpr uint32_t kSelectFirst = 3;
  static constexpr uint32_t kOnLeft = 4;
  static constexpr uint32_t kReset = 5;
  static constexpr uint32_t kFinishAll = 7;
};

// The type 6 and 7 modes (StandMode): a mode and its screen block.
struct StandMode {
  Mode base;
  u32_be screens;  // Type6Screens or Type7Screens (VirtualAlloc'd).
};
GUEST_SIZE(StandMode, 852);

// The stand modes' answer and phase, after their screen block's screens
// (Type6Screens +91256, Type7Screens +71276).
struct StandModeState {
  static constexpr uint32_t kLoading = 1;
  static constexpr uint32_t kRunning = 3;
  static constexpr uint32_t kLeaving = 4;
  static constexpr uint32_t kTearingDown = 5;
  static constexpr uint32_t kTornDown = 6;

  NextMode answer;  // What TearDown answers (4 the title, 1 a race, 12).
  u32_be phase;     // 0 made, then the k* phases.
  u32_be hold;      // Set by Interrupt: TearDown doesn't answer until Resume.
};
GUEST_SIZE(StandModeState, 16);

// ListPartBase's slot 8: CanLeave.
struct ListPartBaseSlots {
  static constexpr uint32_t kCanLeave = 8;
};

// ---- The first screens (Type6Screen0, Type7Screen0: the mode's menu on UI
// movie 22; type67_first_screens.cpp)

// The first screen's state (VirtualAlloc'd by OnEnter).
struct FirstScreenState {
  u32_be loading_shown;  // The stage's loading sign is up (Update).
  uint8_t unknown_4[64];
  u32_be unknown_68;
  i32_be answer;  // The quit dialog's: -1 none, 0 no, 1 yes, 2 back.
};
GUEST_OFFSET(FirstScreenState, answer, 72);
GUEST_SIZE(FirstScreenState, 76);

// The part both first screens share (type 7's after its vtable).
struct FirstScreen {
  StateTable machine;
  u32_be movie_loaded;
  u32_be opens_at_start;  // Opens its movie at the mode's start.
  u32_be deletes_movie;  // Suspend deletes the movie when set.
  uint8_t unknown_9620[20];
  u32_be state;   // FirstScreenState (these three VirtualAlloc'd, freed by OnLeft).
  u32_be pages;   // ScreenPages
  u32_be cursor;  // MenuCursor
  i32_be row;     // The menu row to come back to.
};
GUEST_OFFSET(FirstScreen, movie_loaded, 9608);
GUEST_OFFSET(FirstScreen, state, 9640);
GUEST_OFFSET(FirstScreen, row, 9652);
GUEST_SIZE(FirstScreen, 9656);

struct Type6Screen0 {
  FirstScreen screen;
  u32_be unknown_9656;  // Cleared when a quit confirm opens.
  uint8_t unknown_9660[4];
  i32_be confirm;  // The quit confirm open: 4 the question, 5 asked again, -1 none.
};
GUEST_OFFSET(Type6Screen0, confirm, 9664);

struct Type7Screen0 {
  u32_be vtable;
  FirstScreen screen;
};

// ---- The dialogs (the confirm and notice dialogs on UI movies 16 to 19)

// A dialog's status (read by the modes and the first screens).
struct DialogStatus {
  static constexpr uint32_t kOpened = 0;   // Just opened (Shown).
  static constexpr uint32_t kTaking = 1;   // Taking input.
  static constexpr uint32_t kHidden = 3;   // Waiting for an open.
  static constexpr uint32_t kAsked = 4;    // IsTakingInput asked while just opened.
  static constexpr uint32_t kReopen = 5;   // An open queued while closing.
};

// The dialogs' shared part: a yes/no confirm (movie 16) or a notice (19).
struct Dialog {
  StateTable machine;
  u32_be movies_loaded;
  u32_be opens_at_start;  // Set by the mode's Init: loads the movies at once.
  u32_be deletes_movies;  // Set by the mode's Init (0).
  uint8_t unknown_9620[20];
  ScreenPages pages;     // Draw runs the page, Update the step.
  MenuCursor cursor;     // The confirm's yes (row 0) and no.
  u32_be movies_ready;
  u32_be queued_state;   // The machine's next state once a step ends (21 none).
  u32_be movie;          // The movie shown.
  u32_be reopen;         // An open queued while closing.
  u32_be which;          // 0 the confirm, 1 the notice.
};
GUEST_OFFSET(Dialog, movies_loaded, 9608);
GUEST_OFFSET(Dialog, pages, 9640);
GUEST_OFFSET(Dialog, cursor, 9668);
GUEST_OFFSET(Dialog, movies_ready, 9736);
GUEST_OFFSET(Dialog, reopen, 9748);
GUEST_SIZE(Dialog, 9756);

struct Type6Dialog {
  Dialog base;
  u32_be status;
};
GUEST_SIZE(Type6Dialog, 9760);

struct Type7Dialog {
  Dialog base;
  uint8_t unknown_9756[4];
  u32_be status;
};
GUEST_SIZE(Type7Dialog, 9764);

// ---- List screens (type67_lists.cpp)

struct ListScreenSlots {
  static constexpr uint32_t kIsLoaded = 1;
  static constexpr uint32_t kSetItemTexts = 2;
  static constexpr uint32_t kClearItemText = 3;
  static constexpr uint32_t kSetUp = 4;
  static constexpr uint32_t kInitMachine = 5;
  static constexpr uint32_t kBack = 6;
  static constexpr uint32_t kSetUpRace = 7;
  static constexpr uint32_t kOnEnter = 8;
  static constexpr uint32_t kOnLeft = 9;
  static constexpr uint32_t kAfterDraw = 10;
  static constexpr uint32_t kOpenMovie = 12;
  static constexpr uint32_t kOnLoaded = 13;
  static constexpr uint32_t kSetUpMenus = 14;
  static constexpr uint32_t kOnShow = 15;
  static constexpr uint32_t kOnSuspend = 16;
  static constexpr uint32_t kOnResume = 17;
  static constexpr uint32_t kRelease = 18;
  static constexpr uint32_t kReset = 22;
  static constexpr uint32_t kDrawPage = 23;
  static constexpr uint32_t kRunStep = 24;
  static constexpr uint32_t kItemInfo = 25;
};

// The type 6 list screen: a titled list with its list part.
struct Type6ListScreen {
  NodeListScreen base;
  ListPart part;
};
GUEST_OFFSET(Type6ListScreen, part, 10824);
GUEST_SIZE(Type6ListScreen, 10964);

// The color list screens (Type7ListScreen): four menus over a color node
// table, with a list part.
struct ColorListScreen {
  ListScreen base;
  MenuList items;   // The first list (9 items).
  MenuList list;    // The item's list.
  MenuList toggle;  // Two items.
  MenuList colors;  // Three.
  ColorNodeTable nodes;
  i32_be texts[6];  // Scroll text strings.
  ListPart part;
};
GUEST_OFFSET(ColorListScreen, items, 10144);
GUEST_OFFSET(ColorListScreen, colors, 10360);
GUEST_OFFSET(ColorListScreen, nodes, 10432);
GUEST_OFFSET(ColorListScreen, part, 11040);
GUEST_SIZE(ColorListScreen, 11180);

// ColorListScreen's own slots (type 7's): 26 SetDetails, 27 ShowMarks.
struct ColorListScreenSlots {
  static constexpr uint32_t kSetDetails = 26;
  static constexpr uint32_t kShowMarks = 27;
};

// The node tables' slot 1: SetUpTexts (paired), Reset (color).
struct NodeTableSlots {
  static constexpr uint32_t kReset = 1;
};

UiMovie* ListScreenMovie(ListScreen* screen);
void ListScreenShowSelection(guest::Guest& g, ListScreen* screen, MenuList* menu);
void ListScreenLoopItem(guest::Guest& g, ListScreen* screen, MenuList* menu);
void ListScreenLoopSecond(guest::Guest& g, ListScreen* screen, MenuList* menu);
void ListScreenLoopThird(guest::Guest& g, ListScreen* screen, MenuList* menu);
void ListScreenSetIcons(guest::Guest& g, ListScreen* screen);
void ListScreenSetScrollText(guest::Guest& g, ListScreen* screen, int32_t string, uint32_t scrolling);
void ListScreenClearScrollText(guest::Guest& g, ListScreen* screen);
void ListScreenSetArrow(ListScreen* screen, int32_t which, bool shown);
void ListScreenSetUpMovie(guest::Guest& g, ListScreen* screen);
void ListScreenOnToggleMoved(guest::Guest& g, ListScreen* screen, MenuList* menu);
void ListScreenShowToggle(guest::Guest& g, ListScreen* screen, MenuList* menu);
void ListScreenShow(guest::Guest& g, ListScreen* screen, uint32_t messages);
// ColorListScreen::LoadItem: the item's record set; `color` its color child (-1 none).
void ColorListScreenLoadItem(guest::Guest& g, ColorListScreen* screen, uint32_t item, int32_t color);
// ColorListScreen::~ColorListScreen (sub_82252B10) and PlaceColorCursor (sub_82253CA0).
void ColorListScreenDestroy(guest::Guest& g, ColorListScreen* screen);
void ColorListScreenPlaceColorCursor(ColorListScreen* screen, int32_t row);
// NodeListScreen::~NodeListScreen (sub_82254A48).
void NodeListScreenDestroy(guest::Guest& g, NodeListScreen* screen);
// Type7ListScreen::SetTitle (sub_82240F18): its three title strings.
void Type7ListScreenSetTitle(guest::Guest& g, ListScreen* screen);
// ListPartBase::~ListPartBase and ListPartInnerBase::~ListPartInnerBase
// (sub_8224FD98, sub_8224FF78): the base vtables back.
void ListPartBaseDestroy(ListPart* part);
void ListPartInnerBaseDestroy(ListPartInner* inner);

// The type 6 and 7 list screens' destructors (without delete).
void DestroyType6ListScreen(guest::Guest& g, Type6ListScreen* screen);
void DestroyType7ListScreen(guest::Guest& g, ColorListScreen* screen);

// ---- The course records screen (NodeScreen, type 6's Type6NodeScreen;
// type67_lists.cpp)

struct NodeScreenSlots {
  static constexpr uint32_t kSetUpTexts = 1;
  static constexpr uint32_t kSetItemTexts = 2;
  static constexpr uint32_t kIsLoaded = 3;
  static constexpr uint32_t kItemInfo = 4;
  static constexpr uint32_t kBack = 6;
  static constexpr uint32_t kSetUp = 7;
  static constexpr uint32_t kInitMachine = 8;
  static constexpr uint32_t kOnEnter = 9;
  static constexpr uint32_t kOnLeft = 10;
  static constexpr uint32_t kOpenMovie = 13;
  static constexpr uint32_t kOnLoaded = 14;
  static constexpr uint32_t kSetUpMenus = 15;
  static constexpr uint32_t kRelease = 19;
  static constexpr uint32_t kSetIcons = 20;
  static constexpr uint32_t kSetScrollText = 21;
  static constexpr uint32_t kShowMarks = 22;
};

// Type6NodeScreen's destructor (without delete).
void DestroyType6NodeScreen(guest::Guest& g, NodeScreen* screen);

// ---- Panel screens and groups (type67_panels.cpp)
// The type 6 and 7 panel screens' destructors (without delete).
void DestroyType6PanelScreen(guest::Guest& g, PanelScreen* screen);
void DestroyType7PanelScreen(guest::Guest& g, PanelScreen* screen);

UiMovie* PanelGroupMovie(PanelGroup* group);
uint32_t PanelGroupRun(guest::Guest& g, PanelGroup* group);
// PanelFade::In: the panels' fade in started (waited for by WaitForFade).
void PanelFadeIn(int32_t passes);
void PanelFadeWait();
void PanelScreenDrawList(guest::Guest& g, PanelScreen* screen, MessageDispatcher* messages);
// PanelScreen::Show (sub_82246898): the car list told the car's tab, entry and
// color (unless it keeps its own), opened and built; the groups reset.
void PanelScreenShow(guest::Guest& g, PanelScreen* screen);
// GroupPair::~GroupPair (sub_822477D8), SingleGroup::SingleGroup (sub_82247868:
// `group` its group) and MachineScreen::~MachineScreen (sub_8224A568).
void GroupPairDestroy(GroupPair* holder);
void SingleGroupConstruct(GroupPair* holder, uint32_t group);
void MachineScreenDestroy(MachineScreen* screen);

// ---- The screens' Inits (called by the modes' Inits)
void InitListScreen(guest::Guest& g, ListScreen* screen);       // type67_lists.cpp
void InitNodeScreen(guest::Guest& g, NodeScreen* screen);       // type67_lists.cpp
void InitPanelScreen(guest::Guest& g, PanelScreen* screen);     // type67_panels.cpp
void InitType6Screen0(guest::Guest& g, Type6Screen0* screen);  // type67_first_screens.cpp
void InitType7Screen0(guest::Guest& g, Type7Screen0* screen);

// The adjusted-kind transitions (functors on members of `owner`), built and
// copied on the original's frame of `frame_bytes` (type67_first_screens.cpp).
void AddMemberTransitions(guest::Guest& g, StateTable* machine, uint32_t owner, const Transition* transitions,
                          const FunctorSlots* slots, size_t count, uint32_t frame_bytes);

// ---- Member function tables (type67_lists.cpp): built in .data on first use
// (bit 0 of `guard`), entries {function, this adjustment}.
uint32_t MemberTable(uint32_t table, uint32_t guard, std::initializer_list<uint32_t> functions);
uint32_t CallMember(guest::Guest& g, uint32_t table, int32_t index, void* object);

// ---- Node tables (type67_lists.cpp)

// A node table's movie (UiMovies::Find on its key).
UiMovie* NodeTableMovie(NodeTable* table);

// NodeTable::ShowNode: an item's node shown with its four marks from `marks`
// (bit i the mark child i), or hidden.
void NodeTableShowNode(guest::Guest& g, NodeTable* table, uint32_t item, bool show, uint32_t marks);
// NodeTable::Show: the same without the marks.
void NodeTableShow(guest::Guest& g, NodeTable* table, uint32_t item, bool show);
void NodeTableSetMarks(NodeTable* table, uint32_t item, uint32_t marks);
// NodeScreen::SetUpTexts: every item hidden, the four header texts set.
void NodeTableSetUpTexts(guest::Guest& g, NodeTable* table);
void PairedNodeTableSetPairs(PairedNodeTable* table, const u32_be* values);
void PairedNodeTableSavePairs(PairedNodeTable* table);
void PairedNodeTableRefresh(guest::Guest& g, PairedNodeTable* table);
void ColorNodeTableClear(ColorNodeTable* table);
void ColorNodeTableSet(ColorNodeTable* table, const u32_be* values);
void ColorNodeTableSavePairs(ColorNodeTable* table);
void ColorNodeTableSetColors(ColorNodeTable* table, uint32_t item, int32_t selected);
void ColorNodeTableClearColors(ColorNodeTable* table, uint32_t item);
void ColorNodeTableRefresh(guest::Guest& g, ColorNodeTable* table, bool finish);
void ColorNodeTableReset(guest::Guest& g, ColorNodeTable* table);
void ColorNodeTableMarkSelected(ColorNodeTable* table, int32_t which);
// NodeListScreen::LoadItem (sub_82254AA8)
void NodeListScreenLoadItem(guest::Guest& g, NodeListScreen* screen, uint32_t item);

// A screen's page or step table built in .data on first use (a guard word's
// bit 0; entries {function, this adjustment}), and a call of one of its
// entries.
uint32_t MemberTable(uint32_t table, uint32_t guard, std::initializer_list<uint32_t> functions);
uint32_t CallMember(guest::Guest& g, uint32_t table, int32_t index, void* object);

}  // namespace game
