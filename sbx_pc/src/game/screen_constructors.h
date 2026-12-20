// The type 6 and 7 menus' screen parts, as far as their constructors show
// them. Most are node number tables (-1 for none) kept as word arrays.

#pragma once

#include "game/game_modes.h"
#include "game/guest_types.h"
#include "game/race_screens.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

struct NodeBase {
  u32_be vtable;
  u32_be unknown_4;
};
GUEST_SIZE(NodeBase, 8);

// A panel group (PanelGroupBase and the groups made from it).
struct PanelGroup {
  u32_be vtable;
  u32_be unknown_4;
  i32_be words[7];
};
GUEST_SIZE(PanelGroup, 36);

struct PanelC {
  u32_be vtable;
  u32_be unknown_4;
  i32_be words[67];  // From +8.
  u32_be unknown_276[11];
};
GUEST_SIZE(PanelC, 320);
GUEST_OFFSET(PanelC, unknown_276, 276);

struct PanelD {
  u32_be vtable;
  u32_be unknown_4;
  i32_be words[19];  // From +8.
  uint8_t unknown_84[4];
  u32_be unknown_88;
};
GUEST_OFFSET(PanelD, unknown_88, 88);

struct PanelE {
  u32_be unknown_0;
  u32_be unknown_4;
  i32_be words[36];  // From +8.
  u32_be unknown_152[2];
};
GUEST_SIZE(PanelE, 160);

struct PanelF {
  u32_be vtable;
  u32_be unknown_4;
  i32_be tab;          // The car list's tabs: the tab the cursor is on.
  u32_be enabled[3];   // Each tab's: 1 when it can be picked.
  i32_be words[29];  // From +24.
  u32_be unknown_140;
};
GUEST_OFFSET(PanelF, words, 24);
GUEST_OFFSET(PanelF, unknown_140, 140);

// One of the car list's three lists: 8,448-byte entries (a car's spec, +8432
// its id, +8436 a color).
struct CarEntryList {
  u32_be entries[128];
  u32_be count;
};
GUEST_SIZE(CarEntryList, 516);

// The colors the car list's color panel shows: up to 13 color records (each
// a color's red, green and blue words) and their count.
struct SwatchList {
  u32_be colors[13];
  u32_be count;
};
GUEST_SIZE(SwatchList, 56);

// The car list's panel set (PanelSetBase; the one- and two-player sets hold it
// after their vtable): its lists, a page machine and the panels the screens
// build.
struct PanelSet {
  u32_be vtable;
  u32_be unknown_4;
  u32_be accepted;     // The answer: a car picked (with `answered`).
  u32_be answered;
  u32_be power_graph;  // The power graph asked for (with `accepted`).
  u32_be unknown_20;
  u32_be unknown_24;
  u32_be unknown_28;
  i32_be page;          // The page drawn (-1 while a step runs).
  i32_be next_page;     // The page after the step.
  i32_be previous_page;
  i32_be step;          // Run each frame until it answers nonzero (-1 none).
  i32_be queued_step;   // Run after it (-1 none).
  i32_be unknown_52;
  u32_be first_pass;    // 0 on a step's first call.
  MenuList menu;        // The tabs', actions' or colors' cursor.
  MenuList rows_menu;   // The car rows' cursor.
  u32_be unknown_204[6];
  i32_be unknown_228;
  i32_be unknown_232;
  i32_be row;           // The rows' cursor and first row shown.
  i32_be first_row;
  u32_be unknown_244;
  u32_be unknown_248;
  i32_be unknown_252[5];  // Build sets 20, 6000, 1, 20, 10.
  CarEntryList lists[3];  // Two of cars on sale, the garage's.
  u32_be current_list;    // The list shown (one of `lists`).
  SwatchList colors;
  i32_be previous_tab;    // Set by the screens before opening.
  i32_be previous_entry;
  i32_be previous_color;
  u32_be unknown_1892;    // An object: its +4 set from its +8 or +12.
  u32_be tabs;            // PanelF
  u32_be rows;            // PanelE
  u32_be colors_panel;    // PanelD
  u32_be car_panel;       // PanelC
  u32_be confirm;         // ConfirmPanel (two players), or 0
  u32_be rows_shown;      // Car rows shown at most.
  u32_be unknown_1920;
  i32_be colors_shown;    // Color rows shown at once.
  i32_be open_kind;       // 1 opens on the tabs.
  i32_be unknown_1932;
  i32_be unknown_1936;
  i32_be unknown_1940;
  i32_be backed_out;      // The panel screens ask their quit dialog on the next Draw.
  i32_be fades;           // Nonzero: the screen fades with the tabs.
  i32_be player;
  i32_be unknown_1956[4];
};
GUEST_OFFSET(PanelSet, page, 32);
GUEST_OFFSET(PanelSet, menu, 60);
GUEST_OFFSET(PanelSet, rows_menu, 132);
GUEST_OFFSET(PanelSet, unknown_228, 228);
GUEST_OFFSET(PanelSet, lists, 272);
GUEST_OFFSET(PanelSet, current_list, 1820);
GUEST_OFFSET(PanelSet, colors, 1824);
GUEST_OFFSET(PanelSet, previous_tab, 1880);
GUEST_OFFSET(PanelSet, tabs, 1896);
GUEST_OFFSET(PanelSet, open_kind, 1928);
GUEST_OFFSET(PanelSet, fades, 1948);
GUEST_SIZE(PanelSet, 1972);

// Two panel groups (UI movies 4 and 28), one of them current.
struct GroupPair {
  u32_be vtable;
  u32_be current;
  u32_be first;
  u32_be second;
};
GUEST_OFFSET(GroupPair, first, 8);

// The panel screens' base. unknown_9652: set, the show skips the car list's
// set-up and the movie's load goes to state 3.
struct MachineScreen {
  u32_be vtable;
  StateTable machine;
  u32_be movie_loaded;
  u32_be opens_at_start;  // Opens its movie at the mode's start, else waits for the open message.
  u32_be deletes_movie;  // The unload step (messages 5 and 7) deletes the movie; set by the mode's Init.
  uint8_t unknown_9624[20];
  u32_be car_list;  // The screen's car list (its SinglePanelSet).
  u32_be groups;    // The screen's GroupPair.
  u32_be unknown_9652;
};
GUEST_OFFSET(MachineScreen, movie_loaded, 9612);
GUEST_OFFSET(MachineScreen, car_list, 9644);
GUEST_OFFSET(MachineScreen, unknown_9652, 9652);

struct NodeTable {
  u32_be vtable;
  u32_be movie;  // Its UI movie's id (25 a node list screen's, 15 a node screen's).
  i32_be words[76];  // From +8.
  u32_be unknown_312[27];
  i32_be unknown_420[2];
};
GUEST_SIZE(NodeTable, 428);
GUEST_OFFSET(NodeTable, unknown_420, 420);

// An item index now (unknown_0) and as last shown (unknown_4, -1 none).
struct NodePair {
  u32_be unknown_0;
  i32_be unknown_4;
};

struct PairedNodeTable {
  NodeTable table;
  NodePair pairs[4];
};
GUEST_SIZE(PairedNodeTable, 460);

struct ColorNodeTable {
  PairedNodeTable paired;
  NodePair marks[2];  // Two color marks' bit numbers (MarkSelected), now and before.
  i32_be unknown_476[19];
  u32_be colors[8];  // One byte value a word.
};
GUEST_OFFSET(ColorNodeTable, marks, 460);
GUEST_OFFSET(ColorNodeTable, unknown_476, 476);
GUEST_OFFSET(ColorNodeTable, colors, 552);
GUEST_SIZE(ColorNodeTable, 584);

// unknown_9676: the list part; unknown_9680[0] the UI movie's id;
// unknown_9712 and unknown_9792 node, scene and named animation numbers (-1
// none; type67_lists.cpp names them); unknown_9772 two node arrays and
// unknown_9784 their count; unknown_9788 the title node shown; unknown_10136
// and unknown_10140 the scroll text shown (-1 none).
struct ListScreen {
  u32_be vtable;
  StateTable machine;
  u32_be movie_loaded;
  u32_be opens_at_start;  // Opens its movie at the mode's start, else waits for the open message.
  u32_be deletes_movie;  // The unload step (messages 5 and 7) deletes the movie; set by the mode's Init.
  uint8_t unknown_9624[20];
  ScreenPages pages;  // Draw runs the page, Update the step.
  u32_be table;  // A node list screen's node table.
  u32_be unknown_9676;
  u32_be unknown_9680[2];
  u32_be race_set;   // 1: the screen ends in state 11 (the mode answers the race).
  u32_be was_loaded;
  u32_be part_input;  // The list part's input runs in Update.
  u32_be item_info[2];
  u32_be unknown_9708;
  i32_be unknown_9712[15];
  u32_be unknown_9772[2];
  uint8_t unknown_9780[4];
  u32_be unknown_9784;
  u32_be unknown_9788;
  i32_be unknown_9792[86];
  u32_be unknown_10136;
  i32_be unknown_10140;
};
GUEST_OFFSET(ListScreen, pages, 9644);
GUEST_OFFSET(ListScreen, table, 9672);
GUEST_OFFSET(ListScreen, race_set, 9688);
GUEST_OFFSET(ListScreen, unknown_9712, 9712);
GUEST_OFFSET(ListScreen, unknown_9792, 9792);
GUEST_OFFSET(ListScreen, unknown_10140, 10140);
GUEST_SIZE(ListScreen, 10144);

struct NodeListScreen {
  ListScreen screen;
  uint8_t unknown_10144[60];
  u32_be unknown_10204;
  uint8_t unknown_10208[4];
  u32_be unknown_10212;
  uint8_t unknown_10216[60];
  u32_be unknown_10276;
  uint8_t unknown_10280[4];
  u32_be unknown_10284;
  uint8_t unknown_10288[60];
  u32_be unknown_10348;
  uint8_t unknown_10352[4];
  u32_be unknown_10356;
  PairedNodeTable nodes;
  u32_be unknown_10820;
};
GUEST_OFFSET(NodeListScreen, unknown_10204, 10204);
GUEST_OFFSET(NodeListScreen, unknown_10356, 10356);
GUEST_OFFSET(NodeListScreen, nodes, 10360);
GUEST_OFFSET(NodeListScreen, unknown_10820, 10820);

// A two-item prompt (yes, back) on the part's movie. unknown_32: the answer
// (yes, back), unknown_40 to +111 a MenuList, unknown_112 its state (0
// opening, 1 shown, 2 closing, 3 done, 4 asked to leave), unknown_116 leaving
// asked.
struct ListPartInner {
  u32_be vtable;
  ScreenPages pages;
  u32_be unknown_32[2];
  uint8_t unknown_40[60];
  u32_be unknown_100;
  uint8_t unknown_104[4];
  u32_be unknown_108;
  u32_be unknown_112;
  u32_be unknown_116;
};
GUEST_OFFSET(ListPartInner, unknown_100, 100);
GUEST_OFFSET(ListPartInner, unknown_116, 116);

// unknown_4: the inner's answer (yes, back) once picked; unknown_12 the
// movie's id.
struct ListPart {
  u32_be vtable;
  u32_be unknown_4[2];
  u32_be unknown_12;
  u32_be inner_address;  // Its own `inner`.
  ListPartInner inner;
};
GUEST_OFFSET(ListPart, inner, 20);

struct NodeScreen {
  PairedNodeTable nodes;
  StateTable machine;
  u32_be movie_loaded;
  u32_be opens_at_start;  // Opens its movie at the mode's start, else waits for the open message.
  u32_be deletes_movie;  // Suspending deletes the movie (set by the mode's Init).
  uint8_t unknown_10080[20];
  u32_be unknown_10100;  // Its UI movie's id (15).
  ScreenPages pages;     // Draw runs the page, Update the step.
  uint8_t unknown_10132[60];  // With unknown_10192 and unknown_10200: the courses' MenuList.
  u32_be unknown_10192;
  uint8_t unknown_10196[4];
  u32_be unknown_10200;
  uint8_t unknown_10204[60];  // With unknown_10264 and unknown_10272: the two-item toggle's MenuList.
  u32_be unknown_10264;
  uint8_t unknown_10268[4];
  u32_be unknown_10272;
  i32_be words[69];  // From +10276.
};
GUEST_OFFSET(NodeScreen, machine, 460);
GUEST_OFFSET(NodeScreen, movie_loaded, 10068);
GUEST_OFFSET(NodeScreen, unknown_10100, 10100);
GUEST_OFFSET(NodeScreen, pages, 10104);
GUEST_OFFSET(NodeScreen, unknown_10192, 10192);
GUEST_OFFSET(NodeScreen, words, 10276);
GUEST_SIZE(NodeScreen, 10552);

// A screen in the menus' screen sets.
struct MachineSlot {
  StateTable machine;
  uint8_t unknown_9608[32];
};
GUEST_SIZE(MachineSlot, 9640);

struct VtableMachineSlot {
  u32_be vtable;
  MachineSlot slot;
};
GUEST_SIZE(VtableMachineSlot, 9644);

// Type7Screen0.
struct VtableMachine {
  u32_be vtable;
  StateTable machine;
};
GUEST_SIZE(VtableMachine, 9612);

// The type 6 menus' screens.
struct Type6Screens {
  u32_be vtable;
  StateTable screen_0;  // Type6Screen0.
  uint8_t unknown_9612[60];
  StateTable machine_9672;
  uint8_t unknown_19280[152];
  uint8_t list_screen[10964];   // Type6ListScreen (recompiled).
  NodeScreen node_screen;       // Type6NodeScreen.
  uint8_t panel_screen[11744];  // Type6PanelScreen (recompiled).
  VtableMachineSlot screen_52692;
  MachineSlot screens[3];
  uint8_t unknown_91256;
  uint8_t unknown_91257[3];
  u32_be unknown_91260[2];
};
GUEST_OFFSET(Type6Screens, machine_9672, 9672);
GUEST_OFFSET(Type6Screens, list_screen, 19432);
GUEST_OFFSET(Type6Screens, node_screen, 30396);
GUEST_OFFSET(Type6Screens, panel_screen, 40948);
GUEST_OFFSET(Type6Screens, screen_52692, 52692);
GUEST_OFFSET(Type6Screens, screens, 62336);
GUEST_OFFSET(Type6Screens, unknown_91256, 91256);
GUEST_OFFSET(Type6Screens, unknown_91260, 91260);

// The type 7 menus' screens.
struct Type7Screens {
  u32_be vtable;
  VtableMachine screen_0;  // Type7Screen0.
  uint8_t unknown_9616[48];
  StateTable machine_9664;
  uint8_t unknown_19272[156];
  uint8_t list_screen[11180];   // Type7ListScreen (recompiled).
  uint8_t panel_screen[11744];  // Type7PanelScreen (recompiled).
  VtableMachineSlot screen_42352;
  MachineSlot screens[2];
  uint8_t unknown_71276;
  uint8_t unknown_71277[3];
  u32_be unknown_71280[2];
};
GUEST_OFFSET(Type7Screens, machine_9664, 9664);
GUEST_OFFSET(Type7Screens, list_screen, 19428);
GUEST_OFFSET(Type7Screens, panel_screen, 30608);
GUEST_OFFSET(Type7Screens, screen_42352, 42352);
GUEST_OFFSET(Type7Screens, screens, 51996);
GUEST_OFFSET(Type7Screens, unknown_71276, 71276);
GUEST_OFFSET(Type7Screens, unknown_71280, 71280);

void ConstructPairedNodeTable(PairedNodeTable* table, uint32_t vtable);
void ConstructPanelGroupBase(PanelGroup* group);

// The screens' and panels' constructors (their guest addresses' adapters call
// these; the originals return the object).
struct ColorListScreen;
struct PanelScreen;
struct Type6ListScreen;
void ConstructPanelCBase(PanelC* panel);                                // sub_8224B148
void ConstructPanelDBase(PanelD* panel);                                // sub_8224A9F0
void ConstructPanelEBase(PanelE* panel);                                // sub_8224C958
void ConstructPanelFBase(PanelF* panel);                                // sub_8224D468
void ConstructPanelSetBase(PanelSet* set);                              // sub_82248770
void ConstructListPartBase(ListPart* part);                             // sub_8224FD70
void ConstructListPartInnerBase(ListPartInner* inner);                  // sub_8224FF58
void ConstructMachineScreen(guest::Guest& g, MachineScreen* screen);    // sub_8224A9A8
void ConstructNodeListScreen(guest::Guest& g, NodeListScreen* screen);  // sub_822549B0
void ConstructType6Screens(guest::Guest& g, Type6Screens* screens);     // sub_82234B50
void ConstructType7Screens(guest::Guest& g, Type7Screens* screens);     // sub_822446C8
// These return what the originals leave in r3.
uint32_t ConstructType6PanelScreen(guest::Guest& g, PanelScreen* screen);     // sub_8222E480
uint32_t ConstructType7PanelScreen(guest::Guest& g, PanelScreen* screen);     // sub_8223DF38
uint32_t ConstructType6ListScreen(guest::Guest& g, Type6ListScreen* screen);  // sub_82230D80
uint32_t ConstructType7ListScreen(guest::Guest& g, ColorListScreen* screen);  // sub_82240758
uint32_t ConstructColorListScreen(guest::Guest& g, ColorListScreen* screen);  // sub_82252A70

}  // namespace game
