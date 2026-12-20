// The type 8 front-end mode (two players, never made in play: the main menu's
// split screen item is off) and its screens.

#pragma once

#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/menu.h"
#include "game/race_screens.h"
#include "game/screen_constructors.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

// A page or step table entry: a member function pointer (the function, and
// the adjustment added to the object).
struct MemberFunction {
  u32_be function;
  i32_be adjustment;
};
GUEST_SIZE(MemberFunction, 8);

// One player's car on the first screen's stand: the movie's three named
// animations for it and whether its stage model is made.
struct Type8StandBlock {
  u32_be shown;      // The car's in animations played (its stage ready).
  i32_be hidden_animation;
  i32_be shown_animation;  // Looped once shown.
  i32_be move_animation;
  u32_be model_made;  // GarageStage::ReloadModel's answer.
};
GUEST_SIZE(Type8StandBlock, 20);

// The mode's first screen (the member's +0): a five-item menu over the stand
// with both players' cars (UI movie 24).
struct Type8Screen0 {
  static constexpr uint32_t kVtable = 0x8201082C;

  u32_be vtable;
  FrontEndScreen screen;
  u32_be menu_active;  // The menu takes input (0 while the dialog asks).
  i32_be answer;       // The dialog's: 1 yes, 0 no, 2 back, -1 none yet.
  ScreenPages pages;   // Draw's pages, Update's steps.
  MenuList menu;
  Type8StandBlock stand[2];  // A player each.
};
GUEST_SIZE(Type8Screen0, 9792);
GUEST_OFFSET(Type8Screen0, screen, 4);
GUEST_OFFSET(Type8Screen0, menu_active, 9644);
GUEST_OFFSET(Type8Screen0, pages, 9652);
GUEST_OFFSET(Type8Screen0, menu, 9680);
GUEST_OFFSET(Type8Screen0, stand, 9752);

// The mode's yes/no and notice dialog (the member's +9792; UI movies 16 to 20).
struct Type8Dialog {
  static constexpr int32_t kNoState = 21;  // queued_state: none.

  FrontEndScreen screen;
  ScreenPages pages;
  MenuCursor cursor;  // Row 0 yes, 1 no.
  u32_be shown;       // Set once the movies have loaded and drawn.
  i32_be queued_state;  // Taken by the next Update (9 posts the closed message).
  u32_be movie;         // The movie shown (16 the question, 19 the notice).
  u32_be reopen;        // Set by Type7Dialog::QueueReopen: DrawWaiting opens.
};
GUEST_SIZE(Type8Dialog, 9752);
GUEST_OFFSET(Type8Dialog, pages, 9640);
GUEST_OFFSET(Type8Dialog, cursor, 9668);
GUEST_OFFSET(Type8Dialog, shown, 9736);
GUEST_OFFSET(Type8Dialog, reopen, 9748);

// ---- The panel screen (the member's +42740): both players' car pick, UI movie 4.

// A player's panels: each is its type 6 and 7 panel with the player's own
// nodes, and the player after it.
struct Panel8F {
  PanelF panel;  // unknown_4: the panel group.
  u32_be player;
};
GUEST_SIZE(Panel8F, 148);

struct Panel8E {
  PanelE panel;  // unknown_0: the panel group.
  u32_be player;
};
GUEST_SIZE(Panel8E, 164);

// The car's stats and the list's arrows.
struct Panel8C {
  PanelC panel;  // words[1]: the panel group; words[2] its scene; words[37] the arrows' node.
  u32_be player;
};
GUEST_SIZE(Panel8C, 324);

struct Panel8D {
  PanelD panel;  // unknown_4: the panel group.
  u32_be player;
};
GUEST_SIZE(Panel8D, 96);

struct ConfirmPanel8 {
  u32_be vtable;
  u32_be group;
  uint8_t unknown_8[4];
  i32_be words[7];  // From +12.
  u32_be player;
};
GUEST_SIZE(ConfirmPanel8, 44);
GUEST_OFFSET(ConfirmPanel8, words, 12);

// The screen's panel group: the players' frame nodes (scene, first node) and
// its two opening animations.
struct PanelGroup8 {
  PanelGroup group;
  uint8_t unknown_36[8];
  i32_be scene;
  i32_be first_node;  // The arrows (+0, +1), the question's frame (+2, +3), +4 and +5.
  i32_be opening_animation;
  i32_be loop_animation;
};
GUEST_SIZE(PanelGroup8, 60);
GUEST_OFFSET(PanelGroup8, scene, 44);

// Holds a panel group for the screen (vtable slots 1 and 2 step it).
struct SingleGroup {
  static constexpr uint32_t kStepSlot = 1;
  static constexpr uint32_t kOpenSlot = 2;

  u32_be vtable;
  u32_be group;
};
GUEST_SIZE(SingleGroup, 8);

static_assert(sizeof(PanelSet) == 1972, "PanelSet size");

struct Type8PanelScreen {
  static constexpr uint32_t kVtable = 0x820107A8;

  struct Player {
    Panel8F f;
    Panel8E e;
    Panel8C c;
    Panel8D d;
    ConfirmPanel8 confirm;
  };

  MachineScreen screen;
  i32_be page;  // Draw's: 0 the lists, 2 leaving (1 the question).
  Player players[2];
  PanelGroup8 group;
  u32_be car_lists_vtable;  // A PanelSetPair (sub_822491A0), a list set a player.
  PanelSet car_lists[2];
  SingleGroup holder;
  u32_be opened;       // Message 2: the mode has loaded.
  u32_be save_loaded;  // Cleared by message 31 (the save screen's answer).
  u32_be faded_in;
  u32_be asks_quit;  // Backing out asks to quit (else the screen fades out).
  i32_be answer;     // The question's: 0 yes, 1 no, 2 back, -1 none.
  u32_be unknown_15248;
};
GUEST_SIZE(Type8PanelScreen, 15252);
GUEST_OFFSET(Type8PanelScreen, page, 9656);
GUEST_OFFSET(Type8PanelScreen, players, 9660);
GUEST_OFFSET(Type8PanelScreen, group, 11212);
GUEST_OFFSET(Type8PanelScreen, car_lists, 11276);
GUEST_OFFSET(Type8PanelScreen, holder, 15220);
GUEST_OFFSET(Type8PanelScreen, answer, 15244);

// ---- The list screens' parts (type8_list_parts.cpp): both players' settings
// under the list, each player's block a cursor menu over its frame node.

// ListPartInnerBase: the inner part's pages and its answer.
struct Type8PartInnerBase {
  u32_be vtable;
  ScreenPages pages;  // Pick runs the page, Input the step.
  u32_be yes;         // The answer once picked: yes or back.
  u32_be back;
};
GUEST_SIZE(Type8PartInnerBase, 40);

// A player's block on the list screen's part: a two-item menu (the setting,
// ready) and the setting's two-item toggle.
struct Type8PlayerBlock {
  u32_be player;
  u32_be ready;      // Ready picked: the block waits, cancel takes it back.
  u32_be cancelled;  // Player 0's cancel leaves the part.
  MenuList menu;
  MenuList setting;
  i32_be scene;  // The frame's scene and node.
  i32_be node;
  i32_be unknown_164;
  i32_be title_child;        // String 11.
  i32_be label_children[2];  // The node's children with strings 0 and 1.
  i32_be item_animations[2];  // Looped on the menu's item.
  i32_be unknown_188;
  i32_be ready_animation;
  i32_be opening_animations[2];
  i32_be setting_animations[2];  // Looped on the setting's item.
  i32_be ready_loop;             // Looped while the menu is on ready.
  i32_be shown_loops[2];
  i32_be cursor_children[2];  // The setting's two cursor pictures under the node.
};
GUEST_SIZE(Type8PlayerBlock, 232);
GUEST_OFFSET(Type8PlayerBlock, setting, 84);
GUEST_OFFSET(Type8PlayerBlock, scene, 156);
GUEST_OFFSET(Type8PlayerBlock, item_animations, 180);
GUEST_OFFSET(Type8PlayerBlock, opening_animations, 196);
GUEST_OFFSET(Type8PlayerBlock, setting_animations, 204);
GUEST_OFFSET(Type8PlayerBlock, cursor_children, 224);

// A player's block on the color list screen's part: a three-item menu (the
// side, the number, ready), the side's two-item toggle and the number's
// five items.
struct Type8ColorBlock {
  u32_be player;
  u32_be ready;
  u32_be cancelled;
  MenuList menu;
  MenuList side;
  MenuList number;
  i32_be scene;
  i32_be node;         // The side's group (its cursor pictures and swatches).
  i32_be number_node;  // The number's group.
  i32_be marker_child;  // Under the number's group: shown while the menu is on the side.
  i32_be swatch_children[2];
  i32_be picture_children[2];
  i32_be title_child;        // String 11 (under the scene).
  i32_be label_children[2];  // Under `node`: strings 0 and 1.
  i32_be number_title_child;  // String 12.
  i32_be number_child;        // Under `number_node`: string 8 with the number.
  i32_be item_animations[3];
  i32_be ready_animations[3];    // PlayReady finishes and plays the third.
  i32_be opening_animations[3];  // The third is also finished by PlayReady.
  i32_be side_animations[2];
  i32_be number_loop;  // Looped while the menu is on the number.
  i32_be ready_loop;   // Looped while the menu is on ready.
  i32_be shown_loops_a[2];
  uint8_t unknown_340[4];
  i32_be shown_loops_b[2];
  uint8_t unknown_352[4];
  i32_be cursor_children[2];  // The side's cursor pictures under `node`.
};
GUEST_SIZE(Type8ColorBlock, 364);
GUEST_OFFSET(Type8ColorBlock, side, 84);
GUEST_OFFSET(Type8ColorBlock, number, 156);
GUEST_OFFSET(Type8ColorBlock, scene, 228);
GUEST_OFFSET(Type8ColorBlock, item_animations, 280);
GUEST_OFFSET(Type8ColorBlock, side_animations, 316);
GUEST_OFFSET(Type8ColorBlock, shown_loops_b, 344);
GUEST_OFFSET(Type8ColorBlock, cursor_children, 356);

struct Type8ListPartInner {
  static constexpr uint32_t kVtable = 0x82011140;

  Type8PartInnerBase base;
  Type8PlayerBlock players[2];
};
GUEST_SIZE(Type8ListPartInner, 504);

struct Type8ColorPartInner {
  static constexpr uint32_t kVtable = 0x82011088;

  Type8PartInnerBase base;
  Type8ColorBlock players[2];
};
GUEST_SIZE(Type8ColorPartInner, 768);

// ListPartBase with its inner part (as ListPart): the yes and back copied
// from the inner once picked, and its UI movie's id.
struct Type8PartHeader {
  u32_be vtable;
  u32_be yes;
  u32_be back;
  u32_be movie;
  u32_be inner_address;  // Its own inner.
};
GUEST_SIZE(Type8PartHeader, 20);

struct Type8ListPart {
  static constexpr uint32_t kVtable = 0x8201115C;

  Type8PartHeader header;
  Type8ListPartInner inner;
};
GUEST_SIZE(Type8ListPart, 524);

struct Type8ColorListPart {
  static constexpr uint32_t kVtable = 0x820110A4;

  Type8PartHeader header;
  Type8ColorPartInner inner;
};
GUEST_SIZE(Type8ColorListPart, 788);

// The parts' constructors and destructors (Type8ListPart sub_82251CF0 and
// sub_82251D50, Type8ColorListPart sub_82250AC8 and sub_82250B28).
void ConstructListPart(guest::Guest& g, Type8ListPart* part);
void DestroyListPart(guest::Guest& g, Type8ListPart* part);
void ConstructColorListPart(guest::Guest& g, Type8ColorListPart* part);
void DestroyColorListPart(guest::Guest& g, Type8ColorListPart* part);

// ---- The list screens (type8_lists.cpp)

// The list screens' base over NodeListScreen: a kind list (its menu at
// +10144: its scroll texts' strings), the course list (+10216) and a toggle
// (+10288), with a prompt from the list part.
struct Type8ListBase {
  static constexpr uint32_t kVtable = 0x820112E8;

  NodeListScreen base;  // base.unknown_10820: kind 0's scroll text string.
  u32_be kind_strings[3];  // Kinds 1 to 3's.
  u32_be course_string;    // The course list's scroll text.
  i32_be prompt_string;    // The list part's.
};
GUEST_SIZE(Type8ListBase, 10844);

// The course list screen (the member's +19544).
struct Type8ListScreen {
  static constexpr uint32_t kVtable = 0x82010AD0;

  Type8ListBase list;
  Type8ListPart part;
};
GUEST_SIZE(Type8ListScreen, 11368);

// The color list screen (the member's +30912): ColorListScreen's layout
// with the type 8 color part.
struct Type8ColorListScreen {
  static constexpr uint32_t kVtable = 0x820109A8;

  ListScreen base;
  MenuList items;   // The first list (9 items).
  MenuList list;    // The item's list.
  MenuList toggle;  // Two items.
  MenuList colors;  // Three.
  ColorNodeTable nodes;
  i32_be texts[6];  // Scroll text strings.
  Type8ColorListPart part;
};
GUEST_OFFSET(Type8ColorListScreen, items, 10144);
GUEST_OFFSET(Type8ColorListScreen, nodes, 10432);
GUEST_OFFSET(Type8ColorListScreen, part, 11040);
GUEST_SIZE(Type8ColorListScreen, 11828);

// The fade passes: [0x82001BE4] in, [0x82001BE8] out.
constexpr int32_t kType8FadeInPasses = 5;
constexpr int32_t kType8FadeOutPasses = 15;
constexpr uint32_t kType8AskingPlayer = 0x8280DE7C;  // The dialog's asking player.
constexpr uint32_t kType8ModeBefore = 0x825F3268;    // The mode type before (1 the race).

// The mode's next-mode delegate's steps (Mode::Slot8Thunk to Slot10Thunk call
// the mode's vtable slots 8 to 10).
struct ModeType8Steps {
  static constexpr uint32_t kWaitForLoads = 0x8222D718;  // Slot 8.
  static constexpr uint32_t kPollTeardown = 0x8223B7E0;  // Slot 9.
  static constexpr uint32_t kTearDown = 0x8223B7D0;      // Slot 10.
  static constexpr uint32_t kNextMode = 0x8214F480;      // Mode::NextModeThunk
};

// StateTable::Add (sub_821062E8) for each transition as the type 8 screens'
// Inits make them on a guest frame of `frame_bytes` (the key at +80): each
// functor {HandlerVtables::kAdjusted, owner, function, 0} is built at `built`
// and copied whole to `copy` (its last two words the frame's, unwritten).
void AddAdjustedTransitionsOnFrame(guest::Guest& g, StateTable* machine, uint32_t owner,
                                   const Transition* transitions, const FunctorSlots* slots,
                                   size_t count, uint32_t frame_bytes);

// The member's screens as the mode's Init sets them up.
Type8Screen0* Type8Screen0Of(ModeType8Member* member);
Type8Dialog* Type8DialogOf(ModeType8Member* member);

// Type8Screen0::Init (sub_8223ACE0), Type8Dialog::Init (sub_822391F0)
void InitType8Screen0(guest::Guest& g, Type8Screen0* screen);
void InitType8Dialog(guest::Guest& g, Type8Dialog* dialog);
// ModeType8::AllLoaded (sub_8223B750): every screen's movie loaded.
bool Type8AllLoaded(ModeType8Member* member);

// Type8PanelScreen::~ and ::Type8PanelScreen (sub_822367C8, sub_82236B50),
// Type8ListScreen's and Type8ColorListScreen's constructors (sub_8223D480,
// sub_8223C2F8) and Type8ListBase::~ (sub_82254F90); the constructors return
// the screen.
void Type8PanelScreenDestroy(guest::Guest& g, Type8PanelScreen* screen);
Type8PanelScreen* Type8PanelScreenConstruct(guest::Guest& g, Type8PanelScreen* screen);
Type8ListScreen* Type8ListScreenConstruct(guest::Guest& g, Type8ListScreen* screen);
Type8ColorListScreen* Type8ColorListScreenConstruct(guest::Guest& g, Type8ColorListScreen* screen);
void Type8ListBaseDestroy(guest::Guest& g, Type8ListBase* screen);

// Type8Screen0::Type8Screen0 and ~Type8Screen0 (sub_8223B680, sub_8223A290).
void Type8Screen0Construct(guest::Guest& g, Type8Screen0* screen);
void Type8Screen0Destruct(guest::Guest& g, Type8Screen0* screen);

}  // namespace game
