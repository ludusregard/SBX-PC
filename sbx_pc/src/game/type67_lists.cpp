// The type 6 and 7 modes' list parts: the node tables that show, mark and
// color a list's items.

#include "base/integer_ops.h"
#include "game/car_registry.h"
#include "game/front_end_movies.h"
#include "game/car_spec.h"
#include "game/course_tables.h"
#include "game/front_end_screens.h"
#include "game/memory.h"
#include "game/menu_sounds.h"
#include "game/mode_tick.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/sound_layer.h"
#include "game/type67_screens.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "renderer/buffers.h"

#include <initializer_list>

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

// NodeTable's words, by index into `words` (from +8): the two node sets
// (sub-scenes of the table's movie), each item's named animation, eight more
// animations (picked by the third pair), each item's node, eight extra
// nodes, and the four mark children of an item's node.
constexpr int kItems = 27;
constexpr int kSecondSet = 0;
constexpr int kItemSet = 1;
constexpr int kItemAnimations = 2;
constexpr int kPairAnimations = 29;
constexpr int kItemNodes = 37;
constexpr int kExtraNodes = 64;
constexpr int kExtraNodeCount = 8;
constexpr int kMarkChildren = 72;
constexpr int kMarks = 4;

// NodeTable::unknown_312 is each item's marks, unknown_420 [0] the first of
// the items' nodes in the second set and [1] the first of its four header
// texts (-1 none). The pairs are (now, before): unknown_0 and unknown_4.
int32_t SecondSet(const NodeTable* t) { return t->words[kSecondSet]; }
int32_t ItemSet(const NodeTable* t) { return t->words[kItemSet]; }
int32_t ItemNode(const NodeTable* t, uint32_t item) { return t->words[kItemNodes + item]; }
int32_t ItemAnimation(const NodeTable* t, int32_t item) { return t->words[kItemAnimations + item]; }
int32_t SecondSetNodes(const NodeTable* t) { return t->unknown_420[0]; }
int32_t HeaderTexts(const NodeTable* t) { return t->unknown_420[1]; }
int32_t Now(const NodePair& pair) { return int32_t(pair.unknown_0); }
int32_t Before(const NodePair& pair) { return pair.unknown_4; }

// ColorNodeTable::unknown_476: [0] the selected color child (-1 none), then two
// grids of three columns: the animations a pair-3 move plays (row: before,
// column: now).
constexpr int kColorChild = 0;
constexpr int kMoveGridA = 1;
constexpr int kMoveGridB = 10;
// colors: the selected color's three words, then the others'.
constexpr int kSelectedColor = 0;
constexpr int kPlainColor = 4;

// The header texts' strings.
constexpr uint32_t kHeaderStrings[] = {403, 402, 408, 409};

void ShowNode(Guest& g, UiMovie* movie, int32_t set, int32_t node) {
  UiMovieShowNode(movie, set, node);  // UiMovie::ShowNode
}

void HideNode(Guest& g, UiMovie* movie, int32_t set, int32_t node) {
  UiMovieHideNode(movie, set, node);  // UiMovie::HideNode
}

MovieNode* MarkChild(MovieNode* node, int32_t child) {
  return Child(At<MovieGroup>(AddressOf(node)), uint32_t(child));
}

void SetMarkChildren(NodeTable* table, MovieNode* node, uint32_t marks) {
  for (int i = 0; i < kMarks; i++) {
    const int32_t child = table->words[kMarkChildren + i];
    if (child >= 0) {
      MarkChild(node, child)->visible = (marks & (1u << i)) != 0 ? 1 : 0;
    }
  }
}

void CopyColor(MovieNode* node, const u32_be* color) {
  node->red = int32_t(color[0]);
  node->green = int32_t(color[1]);
  node->blue = int32_t(color[2]);
}

// A named animation started and looped (PlayNamed then LoopNamed), finished
// first.
void RestartNamed(Guest& g, UiMovie* movie, int32_t named) {
  UiMovieFinishNamed(g, movie, named);
  PlayNamed(g, movie, named, 1);
}

void SetHeaderTexts(Guest& g, NodeTable* table, UiMovie* movie) {
  for (int i = 0; i < 4; i++) {
    SetSceneText(g, movie, SecondSet(table), uint32_t(HeaderTexts(table) + i), kHeaderStrings[i]);
  }
}

}  // namespace

UiMovie* NodeTableMovie(NodeTable* table) {
  return FindMovie(table->movie);
}

void NodeTableShowNode(Guest& g, NodeTable* table, uint32_t item, bool show, uint32_t marks) {
  if (item >= kItems || ItemNode(table, item) < 0) {
    return;
  }
  UiMovie* movie = NodeTableMovie(table);
  if (show) {
    ShowNode(g, movie, ItemSet(table), ItemNode(table, item));
    SetMarkChildren(table, UiMovieFindNode(movie, ItemSet(table), ItemNode(table, item)), marks);
    if (SecondSetNodes(table) > -1) {
      ShowNode(g, movie, SecondSet(table), SecondSetNodes(table) + int32_t(item));
    }
  } else {
    HideNode(g, movie, ItemSet(table), ItemNode(table, item));
    if (SecondSetNodes(table) > -1) {
      HideNode(g, movie, SecondSet(table), SecondSetNodes(table) + int32_t(item));
    }
  }
}

void NodeTableShow(Guest& g, NodeTable* table, uint32_t item, bool show) {
  if (item >= kItems || ItemNode(table, item) < 0) {
    return;
  }
  UiMovie* movie = NodeTableMovie(table);
  if (show) {
    ShowNode(g, movie, ItemSet(table), ItemNode(table, item));
    if (SecondSetNodes(table) > -1) {
      ShowNode(g, movie, SecondSet(table), SecondSetNodes(table) + int32_t(item));
    }
  } else {
    HideNode(g, movie, ItemSet(table), ItemNode(table, item));
    if (SecondSetNodes(table) > -1) {
      HideNode(g, movie, SecondSet(table), SecondSetNodes(table) + int32_t(item));
    }
  }
}

void NodeTableSetMarks(NodeTable* table, uint32_t item, uint32_t marks) {
  if (item >= kItems || ItemNode(table, item) < 0) {
    return;
  }
  UiMovie* movie = NodeTableMovie(table);
  SetMarkChildren(table, UiMovieFindNode(movie, ItemSet(table), ItemNode(table, item)), marks);
}

void NodeTableSetUpTexts(Guest& g, NodeTable* table) {
  UiMovie* movie = NodeTableMovie(table);
  for (int item = 0; item < kItems; item++) {
    if (ItemNode(table, item) >= 0) {
      HideNode(g, movie, ItemSet(table), ItemNode(table, item));
    }
    if (SecondSetNodes(table) > -1) {
      HideNode(g, movie, SecondSet(table), SecondSetNodes(table) + item);
    }
  }
  for (int i = 0; i < kExtraNodeCount; i++) {
    const int32_t node = table->words[kExtraNodes + i];
    if (node >= 0) {
      HideNode(g, movie, SecondSet(table), node);
    }
  }
  if (HeaderTexts(table) > -1) {
    SetHeaderTexts(g, table, movie);
  }
}

// The pairs in the order the values come: pair 2, pair 0, pair 1, pair 3.
void PairedNodeTableSetPairs(PairedNodeTable* table, const u32_be* values) {
  table->pairs[0].unknown_0 = values[1];
  table->pairs[1].unknown_0 = values[2];
  table->pairs[2].unknown_0 = values[0];
  table->pairs[3].unknown_0 = values[3];
}

void PairedNodeTableSavePairs(PairedNodeTable* table) {
  for (NodePair& pair : table->pairs) {
    pair.unknown_4 = Now(pair);
  }
}

// Pairs 0 and 1 are items (pair 3 picks pair 0's marks), pair 2 one of the
// eight more animations.
void PairedNodeTableRefresh(Guest& g, PairedNodeTable* paired) {
  NodeTable* table = &paired->table;
  NodePair* pairs = paired->pairs;
  UiMovie* movie = NodeTableMovie(table);
  for (int i = 0; i < 2; i++) {
    const int32_t before = Before(pairs[i]);
    if (before >= 0 && Now(pairs[i]) != before) {
      UiMovieFinishNamed(g, movie, ItemAnimation(table, before));
      NodeTableShowNode(g, table, uint32_t(before), false, 0);
    }
  }
  const int32_t first = Now(pairs[0]);
  if (first >= 0) {
    const int32_t named = ItemAnimation(table, first);
    NodeTableShowNode(g, table, uint32_t(first), true, base::Bit(uint32_t(Now(pairs[3]))));
    if (named >= 0) {
      RestartNamed(g, movie, named);
      UiMovieMoveNamedAnimation(movie, named, true);
    }
  }
  const int32_t second = Now(pairs[1]);
  if (second != Now(pairs[0]) && second >= 0) {
    const int32_t named = ItemAnimation(table, second);
    NodeTableShowNode(g, table, uint32_t(second), true, 0);
    if (named >= 0) {
      RestartNamed(g, movie, named);
      UiMovieMoveNamedAnimation(movie, named, true);
    }
  }
  const int32_t now = Now(pairs[2]);
  if (now >= 0) {
    const int32_t named = table->words[kPairAnimations + now];
    if (named >= 0) {
      RestartNamed(g, movie, named);
      UiMovieMoveNamedAnimation(movie, named, true);
    }
  }
  const int32_t before = Before(pairs[2]);
  if (before >= 0 && Now(pairs[2]) != before) {
    const int32_t named = table->words[kPairAnimations + before];
    if (named >= 0) {
      UiMovieFinishNamed(g, movie, named);
    }
  }
}

void ColorNodeTableClear(ColorNodeTable* table) {
  for (NodePair& pair : table->paired.pairs) {
    pair.unknown_0 = 0;
    pair.unknown_4 = -1;
  }
  table->unknown_476[kColorChild] = -1;
}

// From a record: pair 0's item, pair 3, pair 1, pair 2 (-1 when the third
// word is 1, else the fifth), then the two color marks.
void ColorNodeTableSet(ColorNodeTable* table, const u32_be* values) {
  NodePair* pairs = table->paired.pairs;
  pairs[0].unknown_0 = values[0];
  pairs[3].unknown_0 = values[1];
  pairs[1].unknown_0 = values[3];
  pairs[2].unknown_0 = values[2] == 1 ? uint32_t(-1) : uint32_t(values[4]);
  table->marks[0].unknown_0 = values[5];
  table->marks[1].unknown_0 = values[6];
}

void ColorNodeTableSavePairs(ColorNodeTable* table) {
  PairedNodeTableSavePairs(&table->paired);
  for (NodePair& mark : table->marks) {
    mark.unknown_4 = Now(mark);
  }
}

void ColorNodeTableSetColors(ColorNodeTable* table, uint32_t item, int32_t selected) {
  NodeTable* nodes = &table->paired.table;
  if (item >= kItems || ItemNode(nodes, item) < 0) {
    return;
  }
  MovieNode* node = UiMovieFindNode(NodeTableMovie(nodes), ItemSet(nodes), ItemNode(nodes, item));
  for (int i = 0; i < kMarks; i++) {
    const int32_t child = nodes->words[kMarkChildren + i];
    if (child >= 0) {
      CopyColor(MarkChild(node, child),
                &table->colors[i == selected ? kSelectedColor : kPlainColor]);
    }
  }
}

void ColorNodeTableClearColors(ColorNodeTable* table, uint32_t item) {
  NodeTable* nodes = &table->paired.table;
  if (item >= kItems || ItemNode(nodes, item) < 0) {
    return;
  }
  MovieNode* node = UiMovieFindNode(NodeTableMovie(nodes), ItemSet(nodes), ItemNode(nodes, item));
  for (int i = 0; i < kMarks; i++) {
    const int32_t child = nodes->words[kMarkChildren + i];
    if (child >= 0) {
      CopyColor(MarkChild(node, child), &table->colors[kPlainColor]);
    }
  }
}

// `finish` ends the animations it starts at once.
void ColorNodeTableRefresh(Guest& g, ColorNodeTable* table, bool finish) {
  NodeTable* nodes = &table->paired.table;
  NodePair* pairs = table->paired.pairs;
  UiMovie* movie = NodeTableMovie(nodes);
  const int32_t before = Before(pairs[0]);
  if (before >= 0 && Now(pairs[0]) != before) {
    UiMovieFinishNamed(g, movie, ItemAnimation(nodes, before));
    NodeTableShow(g, nodes, uint32_t(Before(pairs[0])), false);
    ColorNodeTableClearColors(table, uint32_t(Before(pairs[0])));
  }
  const int32_t item = Now(pairs[0]);
  if (item >= 0) {
    const int32_t named = ItemAnimation(nodes, item);
    NodeTableShow(g, nodes, uint32_t(item), true);
    if (named >= 0) {
      RestartNamed(g, movie, named);
      UiMovieMoveNamedAnimation(movie, named, true);
      if (finish) {
        UiMovieFinishNamed(g, movie, named);
      }
    }
    if (table->unknown_476[kColorChild] >= 0) {
      ColorNodeTableSetColors(table, uint32_t(Now(pairs[0])), table->unknown_476[kColorChild]);
    } else {
      ColorNodeTableClearColors(table, uint32_t(Before(pairs[0])));
    }
  }
  const int32_t now = Now(pairs[3]);
  const int32_t was = Before(pairs[3]);
  if (now != was && now >= 0 && was >= 0) {
    const i32_be* words = table->unknown_476;
    for (int grid : {kMoveGridA, kMoveGridB}) {
      const int32_t named = words[grid + 3 * Before(pairs[3]) + Now(pairs[3])];
      if (named >= 0) {
        RestartNamed(g, movie, named);
        if (finish) {
          UiMovieFinishNamed(g, movie, named);
        }
      }
    }
  }
  if (HeaderTexts(nodes) > -1) {
    for (int i = 0; i < 4; i++) {
      HideNode(g, movie, SecondSet(nodes), HeaderTexts(nodes) + i);
    }
    // The header text the item's kind shows.
    int32_t shown;
    switch (int32_t(Now(pairs[0]))) {
      case 0:
      case 1:
      case 5:
      case 6:
        shown = 2;
        break;
      case 2:
      case 3:
      case 4:
        shown = 3;
        break;
      default:
        ShowNode(g, movie, SecondSet(nodes), HeaderTexts(nodes));
        shown = 1;
        break;
    }
    ShowNode(g, movie, SecondSet(nodes), HeaderTexts(nodes) + shown);
  }
}

void ColorNodeTableReset(Guest& g, ColorNodeTable* table) {
  NodeTable* nodes = &table->paired.table;
  UiMovie* movie = NodeTableMovie(nodes);
  for (int item = 0; item < kItems; item++) {
    NodeTableShow(g, nodes, uint32_t(item), false);
    NodeTableSetMarks(nodes, uint32_t(item), nodes->unknown_312[item]);
    ColorNodeTableClearColors(table, uint32_t(item));
  }
  for (int i = 0; i < kExtraNodeCount; i++) {
    const int32_t node = nodes->words[kExtraNodes + i];
    if (node >= 0) {
      HideNode(g, movie, SecondSet(nodes), node);
    }
  }
  ColorNodeTableRefresh(g, table, true);
  ColorNodeTableSavePairs(table);
  if (HeaderTexts(nodes) > -1) {
    SetHeaderTexts(g, nodes, movie);
    for (int i = 0; i < 4; i++) {
      HideNode(g, movie, SecondSet(nodes), HeaderTexts(nodes) + i);
    }
  }
}

// Marks the selected item with color mark 0's bit, color mark 1's, or its own.
void ColorNodeTableMarkSelected(ColorNodeTable* table, int32_t which) {
  NodeTable* nodes = &table->paired.table;
  const int32_t item = Now(table->paired.pairs[0]);
  uint32_t marks;
  if (which == 0) {
    marks = base::Bit(uint32_t(Now(table->marks[0])));
  } else if (which == 1) {
    marks = base::Bit(uint32_t(Now(table->marks[1])));
  } else {
    marks = nodes->unknown_312[item];
  }
  NodeTableSetMarks(nodes, uint32_t(item), marks);
}

// ---- The list part: a yes/back prompt on its own movie, run by its inner
// object's page and step tables.

namespace {

// ListPartInner's tables in .data (writable): pages 0 to 2, steps 0 to 2.
constexpr uint32_t kInnerPages = 0x82627974;
constexpr uint32_t kInnerSteps = 0x82627980;
// The prompt's named animations by the selected item (read-only).
constexpr uint32_t kInnerSelectionAnimations = 0x82010FA0;

constexpr uint32_t kPartBaseVtable = 0x82010F2C;
constexpr uint32_t kInnerBaseVtable = 0x82010F7C;
constexpr uint32_t kInnerVtable = 0x82010FA8;
constexpr uint32_t kPartVtable = 0x82010FC4;

// The inner's prompt state (ListPartInner::unknown_112).
constexpr uint32_t kPromptOpening = 0;
constexpr uint32_t kPromptShown = 1;
constexpr uint32_t kPromptClosing = 2;
constexpr uint32_t kPromptDone = 3;
constexpr uint32_t kPromptLeaving = 4;

// Its pages and steps.
constexpr int32_t kPromptPage = 0;
constexpr int32_t kYesPage = 1;
constexpr int32_t kBackPage = 2;
constexpr int32_t kOpenStep = 0;
constexpr int32_t kCloseStep = 1;
constexpr int32_t kMoveStep = 2;

// Strings, sounds and named animations of the prompt.
constexpr uint32_t kPromptTitle = 10;
constexpr uint32_t kYesString = 0;
constexpr uint32_t kBackString = 1;
constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundCancel = 2;
constexpr uint32_t kSoundMove = 4;
constexpr uint32_t kSoundOpen = 5;
constexpr int32_t kOpenAnimation = 5;
constexpr int32_t kCloseAnimation = 6;
// SaveData +128936: player 0's option the prompt starts on (0 picks the second item).
constexpr uint32_t kPromptDefaultOption = 128936;

// ListPart's slots, and its inner's.
struct ListPartSlots {
  static constexpr uint32_t kOnOpen = 9;
  static constexpr uint32_t kOnClose = 10;
};
struct ListPartInnerSlots {
  static constexpr uint32_t kOpen = 1;
  static constexpr uint32_t kPick = 2;
  static constexpr uint32_t kInput = 3;
  static constexpr uint32_t kIsIdle = 4;
  static constexpr uint32_t kClose = 5;
  static constexpr uint32_t kCanLeave = 6;
};

MenuList* PromptMenu(ListPartInner* inner) { return At<MenuList>(AddressOf(inner->unknown_40)); }

uint32_t MenuSelection(ListPartInner* inner) { return PromptMenu(inner)->selection; }

int32_t SelectionAnimation(uint32_t selection) {
  return int32_t(*guest::Element<u32_be>(kInnerSelectionAnimations, selection));
}

uint32_t RunAnimations(Guest& g, UiMovie* movie) {
  return UiMovieRun(g, movie, 0u);
}

void LoopLast(Guest& g, UiMovie* movie) {
  UiMovieLoopLast(movie);
}

}  // namespace

// ListPartInner::Page0: the prompt's input. Leaving asked closes it; a move,
// yes or back plays its sound and runs the step to the next page.
uint32_t ListPartInnerPrompt(Guest& g, ListPartInner* inner) {
  ScreenPages& pages = inner->pages;
  if (inner->unknown_112 == kPromptLeaving) {
    StartTransition(&pages, kCloseStep, kNoPage, kBackPage);
  }
  MenuList* menu = PromptMenu(inner);
  game::MenuListUpdate(g, menu);
  if (menu->unknown_24[0] != 0) {
    PlayMenuSound(g, kSoundMove);
    StartTransition(&pages, kMoveStep, kNoPage, kPromptPage);
  } else if (game::MenuListAccepted(g, menu)) {
    PlayMenuSound(g, kSoundAccept);
    StartTransition(&pages, kCloseStep, kNoPage, kYesPage);
  } else if (game::MenuListCancelled(g, menu)) {
    PlayMenuSound(g, kSoundCancel);
    StartTransition(&pages, kCloseStep, kNoPage, kBackPage);
  }
  return 0;
}

// ListPartInner::Page1 and Page2: the answer (yes unless leaving was asked).
uint32_t ListPartInnerYes(ListPartInner* inner) {
  const bool yes = inner->unknown_116 == 0;
  inner->unknown_32[1] = yes ? 0 : 1;
  inner->unknown_32[0] = yes ? 1 : 0;
  return 1;
}

uint32_t ListPartInnerBack(ListPartInner* inner) {
  inner->unknown_32[0] = 0;
  inner->unknown_32[1] = 1;
  return 1;
}

uint32_t ListPartInnerCanLeave(ListPartInner* inner) {
  inner->unknown_116 = 1;
  const uint32_t state = inner->unknown_112;
  if (state == kPromptDone) {
    return 1;
  }
  if (state != kPromptClosing && state != kPromptLeaving) {
    inner->unknown_112 = kPromptLeaving;
  }
  return 0;
}

// ListPartInner::Open: the prompt on movie `movie_id`, its page 0 after the
// opening step.
void ListPartInnerOpen(Guest& g, ListPartInner* inner, uint32_t movie_id) {
  ScreenPages& pages = inner->pages;
  pages.page = kNoPage;
  pages.next = kPromptPage;
  pages.unknown_8 = 0;
  pages.pending = kOpenStep;
  pages.pending_after = kNoPage;
  pages.unknown_20 = -1;
  pages.unknown_24 = 0;
  UiMovie* movie = FindMovie(movie_id);
  ResetPose(g, movie);
  SetSceneText(g, movie, -1, 0, kPromptTitle);
  SetSceneText(g, movie, 1, 3, kYesString);
  SetSceneText(g, movie, 1, 4, kBackString);
  movie->cursor = 1;
  InitMenuList(g, PromptMenu(inner), 2, 2, 1);
  const uint8_t* save = reinterpret_cast<const uint8_t*>(SaveDataOf(0));
  const uint32_t option = *reinterpret_cast<const u32_be*>(save + kPromptDefaultOption);
  game::MenuListSetSelection(PromptMenu(inner), option == 0 ? 1u : 0u);  // MenuList::Select
  inner->unknown_112 = kPromptOpening;
  inner->unknown_116 = 0;
}

// Step0: the opening animation, then the selection's looping animation.
uint32_t ListPartInnerOpenStep(Guest& g, ListPartInner* inner, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  if (inner->pages.unknown_24 == 0) {
    PlayNamed(g, movie, kOpenAnimation);
    inner->pages.unknown_24 = 1;
    inner->unknown_112 = kPromptOpening;
    PlayMenuSound(g, kSoundOpen);
  }
  const bool done = RunAnimations(g, movie) == 0;
  if (done) {
    PlayNamed(g, movie, SelectionAnimation(MenuSelection(inner)), 1);
    LoopLast(g, movie);
    if (inner->unknown_112 != kPromptLeaving) {
      inner->unknown_112 = kPromptShown;
    }
  }
  return done ? 1 : 0;
}

// Step1: the closing animation.
uint32_t ListPartInnerCloseStep(Guest& g, ListPartInner* inner, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  if (inner->pages.unknown_24 == 0) {
    PlayNamed(g, movie, kCloseAnimation);
    inner->pages.unknown_24 = 1;
    inner->unknown_112 = kPromptClosing;
    PlayMenuSound(g, kSoundOpen);
  }
  const bool done = RunAnimations(g, movie) == 0;
  if (done) {
    UiMovieFinishAll(g, movie);
    inner->unknown_112 = kPromptDone;
  }
  return done ? 1 : 0;
}

// Step2: the selection moved: the old selection's animation finished, the
// new one's looped.
uint32_t ListPartInnerMoveStep(Guest& g, ListPartInner* inner, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  if (inner->pages.unknown_24 == 0) {
    UiMovieFinishNamed(g, movie, SelectionAnimation(PromptMenu(inner)->previous_selection));
    PlayNamed(g, movie, SelectionAnimation(MenuSelection(inner)), 1);
    LoopLast(g, movie);
    inner->pages.unknown_24 = 1;
  }
  RunAnimations(g, movie);
  return 1;
}

// ListPartInner::Input: the running step (from the step table), then the
// page or step after it; else the movie run. Answers the step's or the run's.
uint32_t ListPartInnerInput(Guest& g, ListPartInner* inner, uint32_t movie_id) {
  const int32_t step = inner->pages.pending;
  UiMovie* movie = FindMovie(movie_id);
  if (step == kNoPage) {
    return RunAnimations(g, movie);
  }
  const uint32_t done = g.CallAddress(*guest::Element<u32_be>(kInnerSteps, uint32_t(step)), inner, movie_id);
  if (done != 0) {
    FinishTransition(&inner->pages);
  }
  return done;
}

// ---- ListScreen: the list screens' base (their node, scene and animation
// numbers are words of ListScreen::unknown_9712 and unknown_9792).

namespace {

constexpr uint32_t kListScreenVtable = 0x82010EC8;

// unknown_9712 by index: the title's three text nodes, the items' scene, the
// main scene (the title's texts and the arrows), the icons' scene, the scroll
// text's scene, the title node, the two arrow nodes, and three selection nodes.
constexpr int kTitleTextNode = 0;
constexpr int kTitleFirstText = 1;
constexpr int kTitleSecondText = 2;
constexpr int kItemScene = 3;
constexpr int kMainScene = 4;
constexpr int kIconScene = 5;
constexpr int kScrollScene = 7;
constexpr int kTitleNode = 9;
constexpr int kArrowNodes = 10;
constexpr int kSelectionNode = 12;
constexpr int kPreviousNode = 13;
constexpr int kCurrentNode = 14;
// unknown_9792 by index: the arrows' two texture entries, the icons' first
// node, the scroll text's node, the toggle's two animations, the selection's
// animation, and three arrays of looping animations by selection.
constexpr int kArrowShownTexture = 2;
constexpr int kArrowHiddenTexture = 3;
constexpr int kIconNodes = 5;
constexpr int kScrollNode = 6;
constexpr int kToggleAnimations = 25;
constexpr int kSelectionAnimation = 27;
constexpr int kItemLoops = 36;
constexpr int kSecondLoops = 46;
constexpr int kThirdLoops = 56;

constexpr uint32_t kTitleString = 322;

int32_t Word9712(const ListScreen* s, int i) { return s->unknown_9712[i]; }
int32_t Word9792(const ListScreen* s, int i) { return s->unknown_9792[i]; }

void SetNodeTexture(Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t entry) {
  UiMovieSetNodeTexture(movie, scene, node, entry);  // UiMovie::SetNodeTexture
}

MoviePicture* FindPicture(UiMovie* movie, int32_t scene, int32_t node) {
  return At<MoviePicture>(AddressOf(UiMovieFindNode(movie, scene, node)));
}

// A named animation started and looped.
void LoopNamedAnimation(Guest& g, UiMovie* movie, int32_t named) {
  RestartNamed(g, movie, named);
  UiMovieMoveNamedAnimation(movie, named, true);
}

void LoopBySelection(Guest& g, ListScreen* screen, MenuList* menu, int first) {
  UiMovie* movie = ListScreenMovie(screen);
  const int32_t selection = int32_t(menu->selection);
  if (selection < 0) {
    return;
  }
  const int32_t named = Word9792(screen, first + selection);
  if (named >= 0) {
    LoopNamedAnimation(g, movie, named);
  }
}

}  // namespace

UiMovie* ListScreenMovie(ListScreen* screen) { return FindMovie(screen->unknown_9680[0]); }

// ListScreen::ShowSelection: the selection's animation restarted and the
// selection nodes' pictures set to the menu's selection (or the one before).
void ListScreenShowSelection(Guest& g, ListScreen* screen, MenuList* menu) {
  UiMovie* movie = ListScreenMovie(screen);
  const uint32_t selection = menu->selection;
  const int32_t previous = int32_t(menu->previous_selection);
  const int32_t named = Word9792(screen, kSelectionAnimation);
  if (named >= 0) {
    UiMovieFinishNamed(g, movie, named);
    PlayNamed(g, movie, named, 1);
  }
  const int32_t scene = Word9712(screen, kItemScene);
  if (scene >= 0) {
    if (previous >= 0 && Word9712(screen, kPreviousNode) >= 0) {
      FindPicture(movie, scene, Word9712(screen, kPreviousNode))->texture_entry = uint32_t(previous);
    }
    if (Word9712(screen, kCurrentNode) >= 0) {
      FindPicture(movie, Word9712(screen, kItemScene), Word9712(screen, kCurrentNode))->texture_entry = selection;
    }
    for (int32_t i = 0; i < int32_t(screen->unknown_9784); i++) {
      const uint32_t previous_nodes = screen->unknown_9772[0];
      if (previous_nodes != 0 && previous >= 0) {
        const int32_t node = *guest::Element<i32_be>(previous_nodes, uint32_t(i));
        if (node >= 0) {
          FindPicture(movie, Word9712(screen, kItemScene), node)->texture_entry = uint32_t(previous);
        }
      }
      const uint32_t current_nodes = screen->unknown_9772[1];
      if (current_nodes != 0) {
        const int32_t node = *guest::Element<i32_be>(current_nodes, uint32_t(i));
        if (node >= 0) {
          FindPicture(movie, Word9712(screen, kItemScene), node)->texture_entry = selection;
        }
      }
    }
  }
  if (Word9712(screen, kSelectionNode) >= 0) {
    FindPicture(movie, -1, Word9712(screen, kSelectionNode))->texture_entry = selection;
  }
}

void ListScreenLoopItem(Guest& g, ListScreen* screen, MenuList* menu) {
  LoopBySelection(g, screen, menu, kItemLoops);
}

void ListScreenLoopSecond(Guest& g, ListScreen* screen, MenuList* menu) {
  LoopBySelection(g, screen, menu, kSecondLoops);
}

void ListScreenLoopThird(Guest& g, ListScreen* screen, MenuList* menu) {
  LoopBySelection(g, screen, menu, kThirdLoops);
}

// ListScreen::SetIcons: icons 0 to 3 to their first textures (the last two
// to entry 1), icons 4 and 5 hidden.
void ListScreenSetIcons(Guest& g, ListScreen* screen) {
  UiMovie* movie = ListScreenMovie(screen);
  constexpr uint32_t kEntries[] = {0, 0, 1, 1};
  for (int i = 0; i < 4; i++) {
    SetNodeTexture(g, movie, Word9712(screen, kIconScene), Word9792(screen, kIconNodes) + i, kEntries[i]);
  }
  HideNode(g, movie, Word9712(screen, kIconScene), Word9792(screen, kIconNodes) + 4);
  HideNode(g, movie, Word9712(screen, kIconScene), Word9792(screen, kIconNodes) + 5);
}

// ListScreen::SetScrollText: a new string on the scroll text (scrolling as
// asked); -1 none.
void ListScreenSetScrollText(Guest& g, ListScreen* screen, int32_t string, uint32_t scrolling) {
  if (string == screen->unknown_10140) {
    return;
  }
  UiMovie* movie = ListScreenMovie(screen);
  const int32_t scene = Word9712(screen, kScrollScene);
  if (scene >= 0 && Word9792(screen, kScrollNode) >= 0 && string >= 0) {
    UiMovieRestartTextScroll(g, movie, scene,
                             Word9792(screen, kScrollNode));  // UiMovie::RestartScroll
    SetSceneText(g, movie, Word9712(screen, kScrollScene), uint32_t(Word9792(screen, kScrollNode)),
                 uint32_t(string));
    UiMovieScrollText(g, movie, Word9712(screen, kScrollScene), Word9792(screen, kScrollNode),
           scrolling);  // UiMovie::ScrollText
  }
  screen->unknown_10140 = string;
}

void ListScreenClearScrollText(Guest& g, ListScreen* screen) {
  UiMovie* movie = ListScreenMovie(screen);
  const int32_t scene = Word9712(screen, kScrollScene);
  if (scene >= 0 && Word9792(screen, kScrollNode) >= 0) {
    UiMovieClearText(g, movie, scene, Word9792(screen, kScrollNode));
  }
  screen->unknown_10136 = 0;
  screen->unknown_10140 = -1;
}

// ListScreen::SetArrows: arrow 0 or 1's picture, shown or not.
void ListScreenSetArrow(ListScreen* screen, int32_t which, bool shown) {
  const int32_t node = Word9712(screen, kArrowNodes + (which == 0 ? 0 : 1));
  const int32_t scene = Word9712(screen, kMainScene);
  if (node < 0 || scene < 0) {
    return;
  }
  UiMovie* movie = ListScreenMovie(screen);
  const int32_t entry = Word9792(screen, shown ? kArrowShownTexture : kArrowHiddenTexture);
  if (entry < 0) {
    return;
  }
  FindPicture(movie, scene, node)->texture_entry =
      uint32_t(Word9792(screen, shown ? kArrowShownTexture : kArrowHiddenTexture));
}

// ListScreen::SetUpMovie: the movie back to its pose, the node table reset,
// the title node shown or hidden, the arrows off, the icons set.
void ListScreenSetUpMovie(Guest& g, ListScreen* screen) {
  UiMovie* movie = ListScreenMovie(screen);
  ResetPose(g, movie);
  if (screen->table != 0) {
    g.CallVirtual(At<NodeTable>(screen->table), 1);  // The table's reset.
  }
  const int32_t scene = Word9712(screen, kItemScene);
  if (scene >= 0 && Word9712(screen, kTitleNode) >= 0) {
    if (screen->unknown_9788 != 0) {
      ShowNode(g, movie, scene, Word9712(screen, kTitleNode));
    } else {
      HideNode(g, movie, scene, Word9712(screen, kTitleNode));
    }
  }
  ListScreenSetArrow(screen, 0, false);
  ListScreenSetArrow(screen, 1, false);
  ListScreenSetIcons(g, screen);
}

// ListScreen::OnToggleMoved: the two-item toggle's arrows and animations
// follow its selection.
void ListScreenOnToggleMoved(Guest& g, ListScreen* screen, MenuList* menu) {
  UiMovie* movie = ListScreenMovie(screen);
  const bool first = menu->selection == 0;
  ListScreenSetArrow(screen, 0, first);
  ListScreenSetArrow(screen, 1, !first);
  const int32_t off = Word9792(screen, kToggleAnimations + (first ? 1 : 0));
  if (off >= 0) {
    UiMovieFinishNamed(g, movie, off);
  }
  const int32_t on = Word9792(screen, kToggleAnimations + (first ? 0 : 1));
  if (on >= 0) {
    LoopNamedAnimation(g, movie, Word9792(screen, kToggleAnimations + (first ? 0 : 1)));
  }
}

void ListScreenShowToggle(Guest& g, ListScreen* screen, MenuList* menu) {
  UiMovie* movie = ListScreenMovie(screen);
  ListScreenSetArrow(screen, int32_t(menu->selection), true);
  const int32_t named = Word9792(screen, kToggleAnimations + (menu->selection == 0 ? 0 : 1));
  if (named >= 0) {
    LoopNamedAnimation(g, movie, named);
  }
}

// ListScreen::Show: the movie set up, the title's texts, the part's input
// off, the screen's reset and menus.
void ListScreenShow(Guest& g, ListScreen* screen, uint32_t messages) {
  guest::StackFrame frame(g.ctx, 128);  // The original's: SetUpMenus' item record sits where its does.
  ListScreenSetUpMovie(g, screen);
  UiMovie* movie = ListScreenMovie(screen);
  const int32_t scene = Word9712(screen, kMainScene);
  if (scene >= 0) {
    if (Word9712(screen, kTitleTextNode) >= 0) {
      SetSceneText(g, movie, scene, uint32_t(Word9712(screen, kTitleTextNode)), kTitleString);
    }
    if (Word9712(screen, kTitleFirstText) != 0) {
      SetSceneText(g, movie, Word9712(screen, kMainScene), uint32_t(Word9712(screen, kTitleFirstText)), 0);
    }
    if (Word9712(screen, kTitleSecondText) != 0) {
      SetSceneText(g, movie, Word9712(screen, kMainScene), uint32_t(Word9712(screen, kTitleSecondText)), 1);
    }
  }
  screen->part_input = 0;
  g.CallVirtual(screen, ListScreenSlots::kReset);
  g.CallVirtual(screen, ListScreenSlots::kSetUpMenus, messages);
}

// ---- Member function tables: the pages' and steps' tables the screens build
// in .data on first use (a guard word's bit 0), entries {function, this
// adjustment}.

uint32_t MemberTable(uint32_t table, uint32_t guard, std::initializer_list<uint32_t> functions) {
  u32_be& built = *At<u32_be>(guard);
  if ((built & 1) == 0) {
    built = built | 1;
    u32_be* entries = At<u32_be>(table);
    for (uint32_t function : functions) {
      *entries++ = function;
      *entries++ = 0;
    }
  }
  return table;
}

uint32_t CallMember(Guest& g, uint32_t table, int32_t index, void* object) {
  struct Member {
    u32_be function;
    u32_be adjustment;  // Added to the object's address.
  };
  const Member* entry = guest::Element<Member>(table, uint32_t(index));
  return g.CallAddress(entry->function, AddressOf(object) + entry->adjustment);
}

// ---- NodeListScreen and TitledListScreen (the type 6 list screen's bases):
// three menus (items, the item's list, a two-item toggle) over a paired node
// table.

namespace {

constexpr uint32_t kNodeListScreenVtable = 0x82011208;
constexpr uint32_t kTitledListScreenVtable = 0x82011278;

// The fade passes (read-only words).
constexpr int32_t kFadeInPasses = 5;    // [0x82001BE4]
constexpr int32_t kFadeOutPasses = 15;  // [0x82001BE8]

// TitledListScreen's page and step tables.
constexpr uint32_t kTitledPages = 0x8280EF90;
constexpr uint32_t kTitledPagesGuard = 0x8280EFD8;
constexpr uint32_t kTitledSteps = 0x8280EFDC;
constexpr uint32_t kTitledStepsGuard = 0x8280EFF4;

// Its pages and steps.
constexpr int32_t kItemsPage = 2;
constexpr int32_t kPartPage = 3;
constexpr int32_t kPartWaitPage = 4;
constexpr int32_t kFadePage = 7;
constexpr int32_t kLeavePage = 8;
constexpr int32_t kOpeningStep = 0;
constexpr int32_t kLeavingStep = 1;
constexpr int32_t kItemStep = 2;

// unknown_9792's named animations by index: the opening's and leaving's,
// the opening's looping ones, the list's moves, and the scroll's moves.
constexpr int kListOpenAnimation = 10;
constexpr int kListLeaveAnimation = 11;
constexpr int kOpenLoopA = 16;
constexpr int kOpenLoopB = 17;
constexpr int kOpenOnce = 18;
constexpr int kShownLoops[] = {19, 21, 22, 23};
constexpr int kShownRestart = 20;
constexpr int kOpenSecond = 24;
constexpr int kMoveUp = 28;
constexpr int kMoveDown = 29;
constexpr int kScrollUp = 34;
constexpr int kScrollDown = 35;
constexpr int kItemCursorChild = 9;  // The cursor's child of the item list node.
constexpr int kItemListNode = 8;     // unknown_9712's.

// NodeListScreen's three MenuLists: +10144 the items, +10216 the item's
// list, +10288 a two-item toggle.
MenuList* ItemsMenu(NodeListScreen* s) { return At<MenuList>(AddressOf(s->unknown_10144)); }
MenuList* ListMenu(NodeListScreen* s) { return At<MenuList>(AddressOf(s->unknown_10216)); }
MenuList* ToggleMenu(NodeListScreen* s) { return At<MenuList>(AddressOf(s->unknown_10288)); }

void PlayIf(Guest& g, UiMovie* movie, int32_t named, uint32_t with_next) {
  if (named >= 0) {
    PlayNamed(g, movie, named, with_next);
  }
}

void PlayLoopIf(Guest& g, UiMovie* movie, int32_t named) {
  if (named >= 0) {
    PlayNamed(g, movie, named, 1);
    UiMovieMoveNamedAnimation(movie, named, true);
  }
}

void MenuUpdate(Guest& g, MenuList* menu) { game::MenuListUpdate(g, menu); }
bool MenuAccepted(Guest& g, MenuList* menu) { return game::MenuListAccepted(g, menu); }
bool MenuCancelled(Guest& g, MenuList* menu) { return game::MenuListCancelled(g, menu); }

}  // namespace

// NodeListScreen::LoadItem: the item's record (from the screen's ItemInfo,
// on the original's frame) into the node table's pairs and the two info
// bits.
void NodeListScreenLoadItem(Guest& g, NodeListScreen* screen, uint32_t item) {
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t record = frame.Local(80);
  g.CallVirtual(screen, ListScreenSlots::kItemInfo, item, record);
  if (screen->screen.table != 0) {
    PairedNodeTableSetPairs(&screen->nodes, At<u32_be>(record));
  }
  // Each bit's test is of a constant: both words take the record's bit 0.
  const uint32_t flags = At<u32_be>(record)[3];
  for (u32_be& info : screen->screen.item_info) {
    info = flags & 1;
  }
}

// TitledListScreen::Page2: the item list and the toggle; accept opens the
// list part, cancel fades out and leaves.
void TitledListScreenItemsPage(Guest& g, NodeListScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so LoadItem's record sits where its does.
  ScreenPages* pages = &screen->screen.pages;
  MenuList* list = ListMenu(screen);
  MenuUpdate(g, list);
  if (list->unknown_24[0] != 0 || list->unknown_4[0] != list->unknown_4[1]) {
    PlayMenuSound(g, kSoundMove);
    g.CallVirtual(screen, ListScreenSlots::kSetItemTexts, list->unknown_4[0]);
    PairedNodeTableSavePairs(&screen->nodes);
    NodeListScreenLoadItem(g, screen, ListMenu(screen)->unknown_4[0] + ListMenu(screen)->selection);
    StartTransition(pages, kItemStep, kNoPage, kItemsPage);
  } else if (MenuAccepted(g, list)) {
    PlayMenuSound(g, kSoundAccept);
    ShowPage(pages, kPartPage);
  } else if (MenuCancelled(g, list)) {
    PlayMenuSound(g, kSoundCancel);
    StartTransition(pages, kLeavingStep, kNoPage, kFadePage);
    ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
  } else {
    MenuList* toggle = ToggleMenu(screen);
    MenuUpdate(g, toggle);
    MenuList* items = ItemsMenu(screen);
    MenuUpdate(g, items);
    if (toggle->unknown_24[0] != 0) {
      PlayMenuSound(g, kSoundMove);
      ListScreenOnToggleMoved(g, &screen->screen, toggle);
    }
    if (items->unknown_24[0] != 0) {
      PlayMenuSound(g, kSoundMove);
      ListScreenShowSelection(g, &screen->screen, items);
    }
  }
}

// Page3: the list part opened, its input on.
void TitledListScreenPartPage(Guest& g, NodeListScreen* screen) {
  ListScreen* list = &screen->screen;
  if (list->unknown_9676 != 0) {
    g.CallVirtual(At<ListPart>(list->unknown_9676), 1);  // ListPartBase::Open
    list->part_input = 1;
  }
  ShowPage(&list->pages, kPartWaitPage);
}

// Page4: the part's answer: yes sets the race and fades out, back returns to
// the list.
void TitledListScreenPartWaitPage(Guest& g, NodeListScreen* screen) {
  ListScreen* list = &screen->screen;
  if (list->unknown_9676 == 0) {
    ShowPage(&list->pages, kLeavePage);
    return;
  }
  if (g.CallVirtual(At<ListPart>(list->unknown_9676), 2) == 0) {  // ListPartBase::Pick
    return;
  }
  ListPart* part = At<ListPart>(list->unknown_9676);
  if (part->unknown_4[0] != 0) {
    StartTransition(&list->pages, kLeavingStep, kNoPage, kFadePage);
    ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
    list->race_set = 1;
    list->part_input = 0;
  } else if (part->unknown_4[1] != 0) {
    ShowPage(&list->pages, kItemsPage);
    list->part_input = 0;
  } else {
    return;
  }
  g.CallVirtual(At<ListPart>(list->unknown_9676), 4);  // ListPartBase::Close
}

// Page7: waits for the fade out.
void TitledListScreenFadePage(NodeListScreen* screen) {
  const ScreenFades& fades = TheScreenFades();
  if ((fades.out_count[0] | fades.in_count[0]) != 0) {
    return;
  }
  ShowPage(&screen->screen.pages, kLeavePage);
}

// Step0: the opening animations, the scroll text and the fade in; once
// they're done, the shown animations and the lists' selections.
uint32_t TitledListScreenOpeningStep(Guest& g, NodeListScreen* screen) {
  ListScreen* list = &screen->screen;
  UiMovie* movie = ListScreenMovie(list);
  if (list->pages.unknown_24 == 0) {
    PlayIf(g, movie, Word9792(list, kOpenOnce), 1);
    PlayLoopIf(g, movie, Word9792(list, kOpenLoopA));
    PlayLoopIf(g, movie, Word9792(list, kOpenLoopB));
    PlayIf(g, movie, Word9792(list, kOpenSecond), 1);
    PlayIf(g, movie, Word9792(list, kListOpenAnimation), 0);
    g.CallVirtual(screen, 26, ListMenu(screen)->unknown_4[0]);  // The screen's ShowMarks.
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    ListScreenSetScrollText(g, list, int32_t(screen->unknown_10820), 1);
    list->pages.unknown_24 = 1;
  }
  bool done = RunAnimations(g, movie) == 0;
  if (Word9792(list, kListOpenAnimation) < 0 && Word9792(list, kOpenOnce) < 0) {
    done = true;
  }
  if (done) {
    for (int index : kShownLoops) {
      PlayLoopIf(g, movie, Word9792(list, index));
    }
    if (Word9792(list, kShownRestart) >= 0) {
      LoopNamedAnimation(g, movie, Word9792(list, kShownRestart));
    }
    ListScreenLoopItem(g, list, ListMenu(screen));
    ListScreenShowToggle(g, list, ToggleMenu(screen));
    PairedNodeTableRefresh(g, &screen->nodes);
  }
  return done ? 1 : 0;
}

// Step1: the leaving animation, then everything finished and a fade out.
// The started word is left 0: the first part runs on every call.
uint32_t TitledListScreenLeavingStep(Guest& g, NodeListScreen* screen) {
  ListScreen* list = &screen->screen;
  UiMovie* movie = ListScreenMovie(list);
  if (list->pages.unknown_24 == 0) {
    PlayIf(g, movie, Word9792(list, kListLeaveAnimation), 0);
    if (Word9792(list, kShownRestart) >= 0) {
      UiMovieFinishNamed(g, movie, Word9792(list, kShownRestart));
    }
  }
  bool done = RunAnimations(g, movie) == 0;
  if (Word9792(list, kListLeaveAnimation) < 0) {
    done = true;
  }
  if (done) {
    UiMovieFinishAll(g, movie);
    ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
  }
  return done ? 1 : 0;
}

// TitledListScreen::OnItemMoved: the node table refreshed, the items'
// looping animations moved to the new selection, the move's animation (or
// the cursor's place) and the scroll's.
void TitledListScreenOnItemMoved(Guest& g, NodeListScreen* screen) {
  ListScreen* list = &screen->screen;
  UiMovie* movie = ListScreenMovie(list);
  MenuList* menu = ListMenu(screen);
  const int32_t selection = int32_t(menu->selection);
  const int32_t previous = int32_t(menu->previous_selection);
  const int32_t moved = selection - previous;
  const int32_t scrolled = int32_t(menu->unknown_4[0]) - int32_t(menu->unknown_4[1]);
  const uint32_t cursor_moves = menu->unknown_32;
  PairedNodeTableRefresh(g, &screen->nodes);
  for (int32_t item : {previous, selection}) {
    UiMovieFinishNamed(g, movie, Word9792(list, kItemLoops + item));
    UiMovieMoveNamedAnimation(movie, Word9792(list, kItemLoops + item), false);
  }
  UiMovieFinishNamed(g, movie, Word9792(list, kMoveUp));
  UiMovieFinishNamed(g, movie, Word9792(list, kMoveDown));
  PlayNamed(g, movie, Word9792(list, kItemLoops + selection), 1);
  UiMovieMoveNamedAnimation(movie, Word9792(list, kItemLoops + selection), true);
  if (cursor_moves == 0) {
    if (moved > 0) {
      PlayNamed(g, movie, Word9792(list, kMoveDown), 1);
    } else if (moved < 0) {
      PlayNamed(g, movie, Word9792(list, kMoveUp), 1);
    }
  } else {
    MovieNode* node = UiMovieFindNode(movie, -1, Word9712(list, kItemListNode));
    MovieNode* cursor = Child(At<MovieGroup>(AddressOf(node)), uint32_t(Word9792(list, kItemCursorChild)));
    cursor->y = float(double(int32_t(uint32_t(selection) * 40)));
  }
  if (scrolled != 0) {
    UiMovieFinishNamed(g, movie, Word9792(list, kScrollUp));
    UiMovieFinishNamed(g, movie, Word9792(list, kScrollDown));
    PlayNamed(g, movie, Word9792(list, scrolled < 0 ? kScrollDown : kScrollUp), 1);
  }
  g.CallVirtual(screen, 26, ListMenu(screen)->unknown_4[0]);  // The screen's ShowMarks.
}

}  // namespace game

namespace {

using game::ColorNodeTable;
using game::NodeTable;
using game::PairedNodeTable;
using guest::At;
using guest::u32_be;

constexpr uint32_t kNodeBaseVtable = 0x82010CA4;

}  // namespace

// NodeTable::~NodeTable
extern "C" GUEST_FUNC(sub_82245870) {
  SBX_TYPE67_FALLBACK(sub_82245870)
  At<NodeTable>(ctx.r3.u32)->vtable = kNodeBaseVtable;
}

// NodeTable::SetPairs
extern "C" GUEST_FUNC(sub_82245880) {
  SBX_TYPE67_FALLBACK(sub_82245880)
  game::PairedNodeTableSetPairs(At<PairedNodeTable>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

// PairedNodeTable::SavePairs
extern "C" GUEST_FUNC(sub_822458A8) {
  SBX_TYPE67_FALLBACK(sub_822458A8)
  game::PairedNodeTableSavePairs(At<PairedNodeTable>(ctx.r3.u32));
}

// ColorNodeTable::Clear
extern "C" GUEST_FUNC(sub_82245988) {
  SBX_TYPE67_FALLBACK(sub_82245988)
  game::ColorNodeTableClear(At<ColorNodeTable>(ctx.r3.u32));
}

// ColorNodeTable::Set
extern "C" GUEST_FUNC(sub_822459B8) {
  SBX_TYPE67_FALLBACK(sub_822459B8)
  game::ColorNodeTableSet(At<ColorNodeTable>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

// ColorNodeTable::SavePairs
extern "C" GUEST_FUNC(sub_82245A08) {
  SBX_TYPE67_FALLBACK(sub_82245A08)
  game::ColorNodeTableSavePairs(At<ColorNodeTable>(ctx.r3.u32));
}

// NodeTable::DeletingDestructor
extern "C" GUEST_FUNC(sub_82245A40) {
  SBX_TYPE67_FALLBACK(sub_82245A40)
  const uint32_t self = ctx.r3.u32;
  At<NodeTable>(self)->vtable = kNodeBaseVtable;
  if (ctx.r4.u32 & 1) {
    game::memory::OperatorDelete(g, self);  // operator delete
  }
  ctx.r3.u64 = self;
}

// NodeTable::ShowNode
extern "C" GUEST_FUNC(sub_82245A88) {
  SBX_TYPE67_FALLBACK(sub_82245A88)
  game::NodeTableShowNode(g, At<NodeTable>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32 != 0, ctx.r6.u32);
}

// NodeScreen::SetUpTexts
extern "C" GUEST_FUNC(sub_82245B98) {
  SBX_TYPE67_FALLBACK(sub_82245B98)
  game::NodeTableSetUpTexts(g, At<NodeTable>(ctx.r3.u32));
}

// NodeTable::SetMarks
extern "C" GUEST_FUNC(sub_82245CA8) {
  SBX_TYPE67_FALLBACK(sub_82245CA8)
  game::NodeTableSetMarks(At<NodeTable>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// ColorNodeTable::SetColors
extern "C" GUEST_FUNC(sub_82245D50) {
  SBX_TYPE67_FALLBACK(sub_82245D50)
  game::ColorNodeTableSetColors(At<ColorNodeTable>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32);
}

// ColorNodeTable::ClearColors
extern "C" GUEST_FUNC(sub_82245E18) {
  SBX_TYPE67_FALLBACK(sub_82245E18)
  game::ColorNodeTableClearColors(At<ColorNodeTable>(ctx.r3.u32), ctx.r4.u32);
}

// NodeTable::Show
extern "C" GUEST_FUNC(sub_82245EB8) {
  SBX_TYPE67_FALLBACK(sub_82245EB8)
  game::NodeTableShow(g, At<NodeTable>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32 != 0);
}

// ColorNodeTable::Refresh
extern "C" GUEST_FUNC(sub_82245F68) {
  SBX_TYPE67_FALLBACK(sub_82245F68)
  game::ColorNodeTableRefresh(g, At<ColorNodeTable>(ctx.r3.u32), ctx.r4.u32 != 0);
}

// ColorNodeTable::Reset
extern "C" GUEST_FUNC(sub_82246208) {
  SBX_TYPE67_FALLBACK(sub_82246208)
  game::ColorNodeTableReset(g, At<ColorNodeTable>(ctx.r3.u32));
}

// ColorNodeTable::MarkSelected
extern "C" GUEST_FUNC(sub_82246370) {
  SBX_TYPE67_FALLBACK(sub_82246370)
  game::ColorNodeTableMarkSelected(At<ColorNodeTable>(ctx.r3.u32), ctx.r4.s32);
}

// PairedNodeTable::Refresh
extern "C" GUEST_FUNC(sub_822463B8) {
  SBX_TYPE67_FALLBACK(sub_822463B8)
  game::PairedNodeTableRefresh(g, At<PairedNodeTable>(ctx.r3.u32));
}

// --- The list part ---

namespace {

using game::ListPart;
using game::ListPartInner;
using game::ListPartInnerSlots;
using game::ListPartSlots;


void DestroyInner(guest::Guest& g, ListPartInner* inner) {
  inner->vtable = game::kInnerVtable;
  game::ReleaseMenuList(g, game::PromptMenu(inner));  // MenuList::Release
  inner->vtable = game::kInnerBaseVtable;
}

void DestroyPart(guest::Guest& g, ListPart* part) {
  part->vtable = game::kPartVtable;
  DestroyInner(g, &part->inner);
  part->vtable = game::kPartBaseVtable;
}

void DeleteIf(guest::Guest& g, uint32_t self, uint32_t flags) {
  if (flags & 1) {
    game::memory::OperatorDelete(g, self);  // operator delete
  }
}

}  // namespace

// ListPartBase::~ListPartBase
void game::ListPartBaseDestroy(ListPart* part) { part->vtable = kPartBaseVtable; }

extern "C" GUEST_FUNC(sub_8224FD98) {
  SBX_TYPE67_FALLBACK(sub_8224FD98)
  game::ListPartBaseDestroy(At<ListPart>(ctx.r3.u32));
}

// ListPartBase::Open: the inner opened on the part's movie.
extern "C" GUEST_FUNC(sub_8224FDA8) {
  SBX_TYPE67_FALLBACK(sub_8224FDA8)
  ListPart* part = At<ListPart>(ctx.r3.u32);
  if (part->inner_address != 0) {
    g.CallVirtual(At<ListPartInner>(part->inner_address), ListPartInnerSlots::kOpen, part->unknown_12);
  }
  g.CallVirtual(part, ListPartSlots::kOnOpen);
}

// ListPartBase::Pick: 1 with no inner; else the inner's pick, and once it
// answers, its yes and back copied.
extern "C" GUEST_FUNC(sub_8224FE08) {
  SBX_TYPE67_FALLBACK(sub_8224FE08)
  ListPart* part = At<ListPart>(ctx.r3.u32);
  const uint32_t argument = ctx.r4.u32;
  uint32_t picked = 1;
  if (part->inner_address != 0) {
    picked = g.CallVirtual(At<ListPartInner>(part->inner_address), ListPartInnerSlots::kPick,
                           part->unknown_12, argument);
    if (picked != 0) {
      ListPartInner* inner = At<ListPartInner>(part->inner_address);
      part->unknown_4[0] = inner->unknown_32[0];
      part->unknown_4[1] = inner->unknown_32[1];
    }
  }
  ctx.r3.u64 = picked;
}

// ListPartBase::Input
extern "C" GUEST_FUNC(sub_8224FE78) {
  SBX_TYPE67_FALLBACK(sub_8224FE78)
  ListPart* part = At<ListPart>(ctx.r3.u32);
  if (part->inner_address == 0) {
    return;
  }
  ctx.r3.u64 = g.CallVirtual(At<ListPartInner>(part->inner_address), ListPartInnerSlots::kInput,
                             part->unknown_12, ctx.r4.u32);
}

// ListPartBase::Close
extern "C" GUEST_FUNC(sub_8224FEA8) {
  SBX_TYPE67_FALLBACK(sub_8224FEA8)
  ListPart* part = At<ListPart>(ctx.r3.u32);
  if (part->inner_address != 0) {
    g.CallVirtual(At<ListPartInner>(part->inner_address), ListPartInnerSlots::kClose);
  }
  g.CallVirtual(part, ListPartSlots::kOnClose);
}

// ListPartBase::IsIdle and CanLeave: 1 with no inner.
extern "C" GUEST_FUNC(sub_8224FF08) {
  SBX_TYPE67_FALLBACK(sub_8224FF08)
  ListPart* part = At<ListPart>(ctx.r3.u32);
  ctx.r3.u64 = part->inner_address != 0
                   ? g.CallVirtual(At<ListPartInner>(part->inner_address), ListPartInnerSlots::kIsIdle)
                   : 1;
}

extern "C" GUEST_FUNC(sub_8224FF30) {
  SBX_TYPE67_FALLBACK(sub_8224FF30)
  ListPart* part = At<ListPart>(ctx.r3.u32);
  ctx.r3.u64 = part->inner_address != 0
                   ? g.CallVirtual(At<ListPartInner>(part->inner_address), ListPartInnerSlots::kCanLeave)
                   : 1;
}

// ListPartInnerBase::~ListPartInnerBase
void game::ListPartInnerBaseDestroy(ListPartInner* inner) { inner->vtable = kInnerBaseVtable; }

extern "C" GUEST_FUNC(sub_8224FF78) {
  SBX_TYPE67_FALLBACK(sub_8224FF78)
  game::ListPartInnerBaseDestroy(At<ListPartInner>(ctx.r3.u32));
}

// ListPartBase::DeletingDestructor and ListPartInnerBase's.
extern "C" GUEST_FUNC(sub_8224FF88) {
  SBX_TYPE67_FALLBACK(sub_8224FF88)
  const uint32_t self = ctx.r3.u32;
  At<ListPart>(ctx.r3.u32)->vtable = game::kPartBaseVtable;
  DeleteIf(g, self, ctx.r4.u32);
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_8224FFD0) {
  SBX_TYPE67_FALLBACK(sub_8224FFD0)
  const uint32_t self = ctx.r3.u32;
  At<ListPartInner>(ctx.r3.u32)->vtable = game::kInnerBaseVtable;
  DeleteIf(g, self, ctx.r4.u32);
  ctx.r3.u64 = self;
}

// ListPartInner::~ListPartInner
extern "C" GUEST_FUNC(sub_82250070) {
  SBX_TYPE67_FALLBACK(sub_82250070)
  DestroyInner(g, At<ListPartInner>(ctx.r3.u32));
}

// ListPartInner::Close
extern "C" GUEST_FUNC(sub_822500B8) {
  SBX_TYPE67_FALLBACK(sub_822500B8)
  // MenuList::Release; answers the r3 it leaves (the list, or VirtualFree's answer), as
  // the original does.
  game::MenuList* menu = game::PromptMenu(At<ListPartInner>(ctx.r3.u32));
  ctx.r3.u64 = guest::AddressOf(menu);
  game::ReleaseMenuList(g, menu);
  ctx.r3.u64 = ctx.r3.u32;
}

// ListPartInner::IsIdle: answers whether the prompt's first item is selected.
extern "C" GUEST_FUNC(sub_822500C0) {
  SBX_TYPE67_FALLBACK(sub_822500C0)
  ctx.r3.u64 = game::MenuSelection(At<ListPartInner>(ctx.r3.u32)) == 0 ? 1 : 0;
}

// ListPartInner::Page0, Page1 and Page2.
extern "C" GUEST_FUNC(sub_822500F0) {
  SBX_TYPE67_FALLBACK(sub_822500F0)
  ctx.r3.u64 = game::ListPartInnerPrompt(g, At<ListPartInner>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822501F0) {
  SBX_TYPE67_FALLBACK(sub_822501F0)
  ctx.r3.u64 = game::ListPartInnerYes(At<ListPartInner>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82250220) {
  SBX_TYPE67_FALLBACK(sub_82250220)
  ctx.r3.u64 = game::ListPartInnerBack(At<ListPartInner>(ctx.r3.u32));
}

// ListPartInner::CanLeave
extern "C" GUEST_FUNC(sub_82250240) {
  SBX_TYPE67_FALLBACK(sub_82250240)
  ctx.r3.u64 = game::ListPartInnerCanLeave(At<ListPartInner>(ctx.r3.u32));
}

// ListPart::~ListPart
extern "C" GUEST_FUNC(sub_822502E0) {
  SBX_TYPE67_FALLBACK(sub_822502E0)
  DestroyPart(g, At<ListPart>(ctx.r3.u32));
}

// ListPartInner::DeletingDestructor and ListPart's.
extern "C" GUEST_FUNC(sub_82250328) {
  SBX_TYPE67_FALLBACK(sub_82250328)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyInner(g, At<ListPartInner>(ctx.r3.u32));
  DeleteIf(g, self, flags);
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_822503B0) {
  SBX_TYPE67_FALLBACK(sub_822503B0)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyPart(g, At<ListPart>(ctx.r3.u32));
  DeleteIf(g, self, flags);
  ctx.r3.u64 = self;
}

// ListPartInner::Pick: the page's answer (0 while a step runs).
extern "C" GUEST_FUNC(sub_82250378) {
  SBX_TYPE67_FALLBACK(sub_82250378)
  ListPartInner* inner = At<ListPartInner>(ctx.r3.u32);
  const int32_t page = inner->pages.page;
  if (page == game::kNoPage) {
    ctx.r3.u64 = 0;
    return;
  }
  ctx.r3.u64 = g.CallAddress(*guest::Element<u32_be>(game::kInnerPages, uint32_t(page)), inner);
}

// ListPartInner::Open
extern "C" GUEST_FUNC(sub_82250400) {
  SBX_TYPE67_FALLBACK(sub_82250400)
  game::ListPartInnerOpen(g, At<ListPartInner>(ctx.r3.u32), ctx.r4.u32);
}

// ListPartInner::Step0, Step1 and Step2.
extern "C" GUEST_FUNC(sub_82250530) {
  SBX_TYPE67_FALLBACK(sub_82250530)
  ctx.r3.u64 = game::ListPartInnerOpenStep(g, At<ListPartInner>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82250610) {
  SBX_TYPE67_FALLBACK(sub_82250610)
  ctx.r3.u64 = game::ListPartInnerCloseStep(g, At<ListPartInner>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_822506B0) {
  SBX_TYPE67_FALLBACK(sub_822506B0)
  ctx.r3.u64 = game::ListPartInnerMoveStep(g, At<ListPartInner>(ctx.r3.u32), ctx.r4.u32);
}

// ListPartInner::Input
extern "C" GUEST_FUNC(sub_82250768) {
  SBX_TYPE67_FALLBACK(sub_82250768)
  ctx.r3.u64 = game::ListPartInnerInput(g, At<ListPartInner>(ctx.r3.u32), ctx.r4.u32);
}

// --- ListScreen ---

namespace {

using game::ListScreen;
using game::ListScreenSlots;
using game::MenuList;


constexpr uint32_t kStartState = 0;
constexpr uint32_t kOpenState = 1;
constexpr uint32_t kShowState = 4;
constexpr uint32_t kDoneState = 6;
constexpr uint32_t kLeavingState = 7;
constexpr uint32_t kWaitState = 9;
constexpr uint32_t kRaceState = 11;

}  // namespace

// ListScreen::OpenMovie
extern "C" GUEST_FUNC(sub_8224EE80) {
  SBX_TYPE67_FALLBACK(sub_8224EE80)
  ListScreen* screen = At<ListScreen>(ctx.r3.u32);
  screen->movie_loaded = 0;
  g.CallVirtual(screen, ListScreenSlots::kOpenMovie);
}

// ListScreen::Draw: the page, then the screen's after-draw.
extern "C" GUEST_FUNC(sub_8224EE98) {
  SBX_TYPE67_FALLBACK(sub_8224EE98)
  ListScreen* screen = At<ListScreen>(ctx.r3.u32);
  const uint32_t messages = ctx.r4.u32;
  guest::StackFrame frame(g.ctx, 112);  // The original's (its pages' records sit below it).
  g.CallVirtual(screen, ListScreenSlots::kDrawPage);
  g.CallVirtual(screen, ListScreenSlots::kAfterDraw, messages);
}

// ListScreen::Suspend and Resume.
extern "C" GUEST_FUNC(sub_8224EEF8) {
  SBX_TYPE67_FALLBACK(sub_8224EEF8)
  g.CallVirtual(At<ListScreen>(ctx.r3.u32), ListScreenSlots::kOnSuspend);
}

extern "C" GUEST_FUNC(sub_8224EF08) {
  SBX_TYPE67_FALLBACK(sub_8224EF08)
  g.CallVirtual(At<ListScreen>(ctx.r3.u32), ListScreenSlots::kOnResume);
}

// ListScreen::Init: page 0, no step; the screen's set-up and machine.
void game::InitListScreen(Guest& g, ListScreen* screen) {
  game::ScreenPages& pages = screen->pages;
  pages.next = 0;
  pages.unknown_20 = -1;
  pages.pending = game::kNoPage;
  pages.page = 0;
  pages.unknown_8 = 0;
  pages.unknown_24 = 0;
  g.CallVirtual(screen, ListScreenSlots::kSetUp);
  g.CallVirtual(screen, ListScreenSlots::kInitMachine);
  screen->machine.state = kStartState;
}

extern "C" GUEST_FUNC(sub_8224EF18) {
  SBX_TYPE67_FALLBACK(sub_8224EF18)
  game::InitListScreen(g, At<ListScreen>(ctx.r3.u32));
}

// ListScreen::OnEnter
extern "C" GUEST_FUNC(sub_8224EF90) {
  SBX_TYPE67_FALLBACK(sub_8224EF90)
  ListScreen* screen = At<ListScreen>(ctx.r3.u32);
  screen->movie_loaded = 0;
  screen->race_set = 0;
  g.CallVirtual(screen, ListScreenSlots::kOnEnter);
  screen->machine.state = screen->opens_at_start != 0 ? kOpenState : kWaitState;
}

// ListScreen::WaitForMovie
extern "C" GUEST_FUNC(sub_8224EFF0) {
  SBX_TYPE67_FALLBACK(sub_8224EFF0)
  ListScreen* screen = At<ListScreen>(ctx.r3.u32);
  const uint32_t messages = ctx.r4.u32;
  if (screen->movie_loaded == 0) {
    screen->movie_loaded = g.CallVirtual(screen, ListScreenSlots::kIsLoaded);
  }
  if (screen->movie_loaded != 0) {
    screen->was_loaded = 1;
    screen->machine.state = screen->opens_at_start != 0 ? kWaitState : kShowState;
  }
  g.CallVirtual(screen, ListScreenSlots::kOnLoaded, messages);
}

// ListScreen::OnLeft: done, or the race when one was set.
extern "C" GUEST_FUNC(sub_8224F088) {
  SBX_TYPE67_FALLBACK(sub_8224F088)
  ListScreen* screen = At<ListScreen>(ctx.r3.u32);
  g.CallVirtual(screen, ListScreenSlots::kOnLeft);
  screen->machine.state = screen->race_set == 1 ? kRaceState : kDoneState;
}

// ListScreen::Leave
extern "C" GUEST_FUNC(sub_8224F0D8) {
  SBX_TYPE67_FALLBACK(sub_8224F0D8)
  ListScreen* screen = At<ListScreen>(ctx.r3.u32);
  g.CallVirtual(screen, ListScreenSlots::kRelease);
  screen->machine.state = kLeavingState;
}

// ListScreen::Open
extern "C" GUEST_FUNC(sub_8224F118) {
  SBX_TYPE67_FALLBACK(sub_8224F118)
  ListScreen* screen = At<ListScreen>(ctx.r3.u32);
  screen->machine.state = kShowState;
  g.CallVirtual(screen, ListScreenSlots::kOnShow);
}

// ListScreen::Update: the running step to its end, else the movie run and the
// list part's input.
extern "C" GUEST_FUNC(sub_8224F130) {
  SBX_TYPE67_FALLBACK(sub_8224F130)
  ListScreen* screen = At<ListScreen>(ctx.r3.u32);
  const uint32_t messages = ctx.r4.u32;
  if (int32_t(screen->unknown_9680[0]) < 0) {
    return;
  }
  game::UiMovie* movie = game::ListScreenMovie(screen);
  if (screen->pages.pending != game::kNoPage) {
    if (g.CallVirtual(screen, ListScreenSlots::kRunStep) != 0) {
      game::FinishTransition(&screen->pages);
    }
    return;
  }
  game::RunAnimations(g, movie);
  if (screen->part_input != 0 && screen->unknown_9676 != 0) {
    g.CallVirtual(At<game::ListPart>(screen->unknown_9676), 3, messages);  // ListPartBase::Input
  }
}

// ListScreen::ShowSelection, LoopItemNode, LoopThirdNode and LoopSecondNode.
extern "C" GUEST_FUNC(sub_8224F228) {
  SBX_TYPE67_FALLBACK(sub_8224F228)
  game::ListScreenShowSelection(g, At<ListScreen>(ctx.r3.u32), At<MenuList>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8224F398) {
  SBX_TYPE67_FALLBACK(sub_8224F398)
  game::ListScreenLoopItem(g, At<ListScreen>(ctx.r3.u32), At<MenuList>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8224F448) {
  SBX_TYPE67_FALLBACK(sub_8224F448)
  game::ListScreenLoopThird(g, At<ListScreen>(ctx.r3.u32), At<MenuList>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8224F4F8) {
  SBX_TYPE67_FALLBACK(sub_8224F4F8)
  game::ListScreenLoopSecond(g, At<ListScreen>(ctx.r3.u32), At<MenuList>(ctx.r4.u32));
}

// ListScreen::SetIcons
extern "C" GUEST_FUNC(sub_8224F5A8) {
  SBX_TYPE67_FALLBACK(sub_8224F5A8)
  game::ListScreenSetIcons(g, At<ListScreen>(ctx.r3.u32));
}

// ListScreen::SetScrollText and ClearScrollText
extern "C" GUEST_FUNC(sub_8224F678) {
  SBX_TYPE67_FALLBACK(sub_8224F678)
  game::ListScreenSetScrollText(g, At<ListScreen>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_8224F718) {
  SBX_TYPE67_FALLBACK(sub_8224F718)
  game::ListScreenClearScrollText(g, At<ListScreen>(ctx.r3.u32));
}

// ListScreen::SetArrows
extern "C" GUEST_FUNC(sub_8224F788) {
  SBX_TYPE67_FALLBACK(sub_8224F788)
  game::ListScreenSetArrow(At<ListScreen>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32 != 0);
}

// ListScreen::~ListScreen and DeletingDestructor.
extern "C" GUEST_FUNC(sub_8224F830) {
  SBX_TYPE67_FALLBACK(sub_8224F830)
  At<ListScreen>(ctx.r3.u32)->vtable = game::kListScreenVtable;
}

extern "C" GUEST_FUNC(sub_8224FBC0) {
  SBX_TYPE67_FALLBACK(sub_8224FBC0)
  const uint32_t self = ctx.r3.u32;
  At<ListScreen>(ctx.r3.u32)->vtable = game::kListScreenVtable;
  DeleteIf(g, self, ctx.r4.u32);
  ctx.r3.u64 = self;
}

// ListScreen::SetUpMovie and Show.
extern "C" GUEST_FUNC(sub_8224F840) {
  SBX_TYPE67_FALLBACK(sub_8224F840)
  game::ListScreenSetUpMovie(g, At<ListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224F910) {
  SBX_TYPE67_FALLBACK(sub_8224F910)
  game::ListScreenShow(g, At<ListScreen>(ctx.r3.u32), ctx.r4.u32);
}

// ListScreen::OnToggleMoved and ShowToggle.
extern "C" GUEST_FUNC(sub_8224F9E0) {
  SBX_TYPE67_FALLBACK(sub_8224F9E0)
  game::ListScreenOnToggleMoved(g, At<ListScreen>(ctx.r3.u32), At<MenuList>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8224FB10) {
  SBX_TYPE67_FALLBACK(sub_8224FB10)
  game::ListScreenShowToggle(g, At<ListScreen>(ctx.r3.u32), At<MenuList>(ctx.r4.u32));
}

// ListScreen::LeavePage: the race set up, or back.
extern "C" GUEST_FUNC(sub_82253190) {
  SBX_TYPE67_FALLBACK(sub_82253190)
  ListScreen* screen = At<ListScreen>(ctx.r3.u32);
  g.CallVirtual(screen, screen->race_set != 0 ? ListScreenSlots::kSetUpRace : ListScreenSlots::kBack);
}

// --- NodeListScreen and TitledListScreen ---

namespace {

using game::NodeListScreen;


void DestroyNodeList(guest::Guest& g, NodeListScreen* screen) {
  screen->screen.vtable = game::kNodeListScreenVtable;
  screen->nodes.table.vtable = 0x82010CA4;  // NodeTable::~NodeTable
  for (game::MenuList* menu : {game::ToggleMenu(screen), game::ListMenu(screen), game::ItemsMenu(screen)}) {
    game::ReleaseMenuList(g, menu);  // MenuList::Release
  }
  screen->screen.vtable = game::kListScreenVtable;
}

}  // namespace

// NodeListScreen::ItemInfo: no item (three words -1).
extern "C" GUEST_FUNC(sub_82254A30) {
  SBX_TYPE67_FALLBACK(sub_82254A30)
  u32_be* record = At<u32_be>(ctx.r5.u32);
  record[0] = uint32_t(-1);
  record[1] = uint32_t(-1);
  record[2] = uint32_t(-1);
}

// NodeListScreen::~NodeListScreen and TitledListScreen's.
void game::NodeListScreenDestroy(Guest& g, NodeListScreen* screen) { DestroyNodeList(g, screen); }

extern "C" GUEST_FUNC(sub_82254A48) {
  SBX_TYPE67_FALLBACK(sub_82254A48)
  game::NodeListScreenDestroy(g, At<NodeListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82254B80) {
  SBX_TYPE67_FALLBACK(sub_82254B80)
  At<NodeListScreen>(ctx.r3.u32)->screen.vtable = game::kTitledListScreenVtable;
  DestroyNodeList(g, At<NodeListScreen>(ctx.r3.u32));
}

// NodeListScreen::LoadItem
extern "C" GUEST_FUNC(sub_82254AA8) {
  SBX_TYPE67_FALLBACK(sub_82254AA8)
  game::NodeListScreenLoadItem(g, At<NodeListScreen>(ctx.r3.u32), ctx.r4.u32);
}

// TitledListScreen::Page2, Page3, Page4 and Page7.
extern "C" GUEST_FUNC(sub_82254B90) {
  SBX_TYPE67_FALLBACK(sub_82254B90)
  game::TitledListScreenItemsPage(g, At<NodeListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82254D38) {
  SBX_TYPE67_FALLBACK(sub_82254D38)
  game::TitledListScreenPartPage(g, At<NodeListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82254DA8) {
  SBX_TYPE67_FALLBACK(sub_82254DA8)
  game::TitledListScreenPartWaitPage(g, At<NodeListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82254ED8) {
  SBX_TYPE67_FALLBACK(sub_82254ED8)
  game::TitledListScreenFadePage(At<NodeListScreen>(ctx.r3.u32));
}

// TitledListScreen::Reset: the opening step, then the item list.
extern "C" GUEST_FUNC(sub_82254FA0) {
  SBX_TYPE67_FALLBACK(sub_82254FA0)
  game::StartTransition(&At<NodeListScreen>(ctx.r3.u32)->screen.pages, game::kOpeningStep, game::kNoPage, game::kItemsPage);
}

// NodeListScreen::DeletingDestructor and TitledListScreen's.
extern "C" GUEST_FUNC(sub_82255388) {
  SBX_TYPE67_FALLBACK(sub_82255388)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyNodeList(g, At<NodeListScreen>(ctx.r3.u32));
  DeleteIf(g, self, flags);
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_822553D8) {
  SBX_TYPE67_FALLBACK(sub_822553D8)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  At<NodeListScreen>(ctx.r3.u32)->screen.vtable = game::kTitledListScreenVtable;
  DestroyNodeList(g, At<NodeListScreen>(ctx.r3.u32));
  DeleteIf(g, self, flags);
  ctx.r3.u64 = self;
}

// TitledListScreen::Draw: the page from its table.
extern "C" GUEST_FUNC(sub_82255430) {
  SBX_TYPE67_FALLBACK(sub_82255430)
  NodeListScreen* screen = At<NodeListScreen>(ctx.r3.u32);
  guest::StackFrame frame(g.ctx, 208);  // The original's (its pages' records sit below it).
  constexpr uint32_t kEmpty = game::Transition::kDoNothing;
  const uint32_t table = game::MemberTable(
      game::kTitledPages, game::kTitledPagesGuard,
      {kEmpty, kEmpty, 0x82254B90, 0x82254D38, 0x82254DA8, kEmpty, kEmpty, 0x82254ED8, 0x82253190});
  const int32_t page = screen->screen.pages.page;
  if (page != game::kNoPage) {
    game::CallMember(g, table, page, screen);
  }
}

// TitledListScreen::OnItemMoved
extern "C" GUEST_FUNC(sub_822555C0) {
  SBX_TYPE67_FALLBACK(sub_822555C0)
  game::TitledListScreenOnItemMoved(g, At<NodeListScreen>(ctx.r3.u32));
}

// TitledListScreen::Step0, Step1 and Step2.
extern "C" GUEST_FUNC(sub_82255790) {
  SBX_TYPE67_FALLBACK(sub_82255790)
  ctx.r3.u64 = game::TitledListScreenOpeningStep(g, At<NodeListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82255A40) {
  SBX_TYPE67_FALLBACK(sub_82255A40)
  ctx.r3.u64 = game::TitledListScreenLeavingStep(g, At<NodeListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822560C8) {
  SBX_TYPE67_FALLBACK(sub_822560C8)
  NodeListScreen* screen = At<NodeListScreen>(ctx.r3.u32);
  game::UiMovie* movie = game::ListScreenMovie(&screen->screen);
  if (screen->screen.pages.unknown_24 == 0) {
    game::TitledListScreenOnItemMoved(g, screen);
    screen->screen.pages.unknown_24 = 1;
  }
  game::RunAnimations(g, movie);
  ctx.r3.u64 = 1;
}

// TitledListScreen::Update: the step from its table.
extern "C" GUEST_FUNC(sub_82256310) {
  SBX_TYPE67_FALLBACK(sub_82256310)
  NodeListScreen* screen = At<NodeListScreen>(ctx.r3.u32);
  const int32_t step = screen->screen.pages.pending;
  const uint32_t table =
      game::MemberTable(game::kTitledSteps, game::kTitledStepsGuard, {0x82255790, 0x82255A40, 0x822560C8});
  ctx.r3.u64 = game::CallMember(g, table, step, screen);
}

// --- Type6ListScreen and Type7ListScreen ---

namespace {

constexpr uint32_t kType6ListScreenVtable = 0x82010660;
constexpr uint32_t kType6ListAsset = 22564;
constexpr uint32_t kType7ListAsset = 22569;

// .data tables: type 6's item strings (from the list's first item), type
// 7's item strings, its details' strings, its 28-byte item records and its
// title strings.
constexpr uint32_t kType6ItemStrings = 0x8262665C;
constexpr uint32_t kType7ItemStrings = 0x82626FAC;
constexpr uint32_t kType7DetailStrings = 0x82626FD0;
constexpr uint32_t kType7Items = 0x82626FF0;
constexpr uint32_t kType7TitleStrings = 0x826270EC;

// Type7ListScreen's item records.
struct Type7Item {
  u32_be unknown_0[2];
  guest::i32_be detail_count;  // The item's list's entries (MenuList::Init's count).
  u32_be details[2];    // Detail string indexes.
  u32_be unknown_20[2];
};
GUEST_SIZE(Type7Item, 28);

// The list screens' Back: menu music (bank 1 cue 0) stopped, cue 2 played.
constexpr uint32_t kSoundManager = 0x826B5960;
constexpr uint32_t kMenuBank = 1;
constexpr uint32_t kMusicCue = 0;
constexpr uint32_t kBackCue = 2;
constexpr uint32_t kListBackMessages[] = {6, 5};  // Type 6, type 7.

using game::InitMenu;

void SelectMenu(guest::Guest& g, game::MenuList* menu, uint32_t item) {
  game::MenuListSetSelection(menu, item);  // MenuList::Select
}

constexpr uint32_t kUpDown[4] = {game::kMenuDown, game::kMenuUp, game::kMenuLeft, game::kMenuRight};
constexpr uint32_t kLeftRight[4] = {game::kMenuRight, game::kMenuLeft, game::kMenuDown, game::kMenuUp};
constexpr uint32_t kShoulders[4] = {game::kMenuRightShoulder, game::kMenuLeftShoulder, game::kMenuLeft,
                                    game::kMenuRight};

void ListBack(guest::Guest& g, ListScreen* screen, game::MessageDispatcher* messages, uint32_t message) {
  struct Locals {
    u32_be stop_cue;
    u32_be stop_bank;
    u32_be play_cue;
    u32_be play_bank;
  };
  screen->machine.state = kWaitState;
  game::QueueMessage(messages, message);
  guest::StackFrame frame(g.ctx, 112);
  Locals* locals = At<Locals>(frame.Local(80));
  locals->stop_cue = kMusicCue;
  locals->stop_bank = kMenuBank;
  g.CallVirtual(At<u32_be>(*At<u32_be>(kSoundManager)), game::AudioManagerSlots::kStopCue,
                &locals->stop_bank, &locals->stop_cue);
  locals->play_bank = kMenuBank;
  locals->play_cue = kBackCue;
  game::PlaySoundCue(g, &locals->play_bank, &locals->play_cue);  // Sound::Play
}

// Shows node 17 when `marks` is set and node 18 unless it's 2 (type 6), or
// nodes 18 and 19 unless 0 and 6 (type 7).
void ShowMarkNodes(game::UiMovie* movie, int32_t first_node, bool first, bool second) {
  game::UiMovieFindNode(movie, -1, first_node)->visible = first ? 1 : 0;
  game::UiMovieFindNode(movie, -1, first_node + 1)->visible = second ? 1 : 0;
}

}  // namespace

void game::DestroyType6ListScreen(guest::Guest& g, Type6ListScreen* screen) {
  screen->base.screen.vtable = kType6ListScreenVtable;
  DestroyPart(g, &screen->part);
  screen->base.screen.vtable = game::kTitledListScreenVtable;
  DestroyNodeList(g, &screen->base);
}

extern "C" GUEST_FUNC(sub_82230F68) {
  SBX_TYPE67_FALLBACK(sub_82230F68)
  game::DestroyType6ListScreen(g, At<game::Type6ListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82231120) {
  SBX_TYPE67_FALLBACK(sub_82231120)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  game::Type6ListScreen* screen = At<game::Type6ListScreen>(self);
  screen->base.screen.vtable = kType6ListScreenVtable;
  DestroyPart(g, &screen->part);
  screen->base.screen.vtable = game::kTitledListScreenVtable;
  DestroyNodeList(g, &screen->base);
  DeleteIf(g, self, flags);
  ctx.r3.u64 = self;
}

// Type6ListScreen::OpenMovie and Type7ListScreen's.
extern "C" GUEST_FUNC(sub_82230FB0) {
  SBX_TYPE67_FALLBACK(sub_82230FB0)
  ctx.r3.u64 = game::UiMoviesOpen(g, At<ListScreen>(ctx.r3.u32)->unknown_9680[0], kType6ListAsset);
}

extern "C" GUEST_FUNC(sub_82240A80) {
  SBX_TYPE67_FALLBACK(sub_82240A80)
  ctx.r3.u64 = game::UiMoviesOpen(g, At<ListScreen>(ctx.r3.u32)->unknown_9680[0], kType7ListAsset);
}

// Type6ListScreen::Release and Type7ListScreen's: the movie and the menus.
extern "C" GUEST_FUNC(sub_82230FC0) {
  SBX_TYPE67_FALLBACK(sub_82230FC0)
  NodeListScreen* screen = At<NodeListScreen>(ctx.r3.u32);
  game::UiMoviesDelete(g, screen->screen.unknown_9680[0]);
  for (game::MenuList* menu : {game::ListMenu(screen), game::ToggleMenu(screen), game::ItemsMenu(screen)}) {
    game::ReleaseMenuList(g, menu);  // MenuList::Release
  }
}

extern "C" GUEST_FUNC(sub_82240A90) {
  SBX_TYPE67_FALLBACK(sub_82240A90)
  game::ColorListScreen* screen = At<game::ColorListScreen>(ctx.r3.u32);
  game::UiMoviesDelete(g, screen->base.unknown_9680[0]);
  for (game::MenuList* menu : {&screen->items, &screen->toggle, &screen->colors, &screen->list}) {
    game::ReleaseMenuList(g, menu);  // MenuList::Release
  }
}

// Type6ListScreen::SetUpMenus: the item list (8, 6 shown), the toggle (on
// item 1) and the items (3, on item 0), then item 0's texts and record. The
// races mod packages add (CourseRoutes rows past the stock ones) are rows
// after the 8; the list scrolls as it does.
extern "C" GUEST_FUNC(sub_82231008) {
  SBX_TYPE67_FALLBACK(sub_82231008)
  NodeListScreen* screen = At<NodeListScreen>(ctx.r3.u32);
  guest::StackFrame frame(g.ctx, 144);  // The original's: LoadItem's record sits where its does.
  const uint32_t rows = game::courses::kTimeAttackRows + game::courses::AddedRaceCount();
  InitMenu(g, frame, game::ListMenu(screen), rows, 6, kUpDown);
  InitMenu(g, frame, game::ToggleMenu(screen), 2, 2, kLeftRight);
  SelectMenu(g, game::ToggleMenu(screen), 1);
  InitMenu(g, frame, game::ItemsMenu(screen), 3, 3, kShoulders);
  SelectMenu(g, game::ItemsMenu(screen), 0);
  g.CallVirtual(screen, ListScreenSlots::kSetItemTexts, 0u);
  game::NodeListScreenLoadItem(g, screen, 0);
}

// Type6ListScreen::SetItemTexts: seven items' strings from `first` on. The
// added races' rows (after the 8) are their names; the row past the last
// reads the table's ninth word, as the stock list's does.
extern "C" GUEST_FUNC(sub_82231368) {
  SBX_TYPE67_FALLBACK(sub_82231368)
  game::UiMovie* movie = game::ListScreenMovie(At<ListScreen>(ctx.r3.u32));
  const uint32_t first = ctx.r4.u32;
  const uint32_t added = game::courses::AddedRaceCount();
  for (uint32_t i = 0; i < 7; i++) {
    const uint32_t row = first + i;
    uint32_t string = 0;
    if (const int32_t course = game::courses::AddedRaceAt(row); course >= 0) {
      string = game::courses::AddedRaceName(course);
    } else {
      const uint32_t index = row < game::courses::kTimeAttackRows ? row : row - added;
      string = *guest::Element<u32_be>(kType6ItemStrings, index);
    }
    game::SetSceneText(g, movie, 8, 5 + i, string);
  }
}

// Type6ListScreen::ShowMarks and Type7ListScreen's. `marks` is the first row
// shown: the up mark unless it's 0, the down mark unless the last row shows
// (8 rows, or 8 and the added races).
extern "C" GUEST_FUNC(sub_822313D8) {
  SBX_TYPE67_FALLBACK(sub_822313D8)
  const uint32_t marks = ctx.r4.u32;
  const uint32_t rows = game::courses::kTimeAttackRows + game::courses::AddedRaceCount();
  ShowMarkNodes(game::ListScreenMovie(At<ListScreen>(ctx.r3.u32)), 17, marks != 0, marks + 6 - rows != 0);
}

extern "C" GUEST_FUNC(sub_82240F88) {
  SBX_TYPE67_FALLBACK(sub_82240F88)
  const uint32_t marks = ctx.r4.u32;
  ShowMarkNodes(game::ListScreenMovie(At<ListScreen>(ctx.r3.u32)), 18, marks != 0, marks + 3 - 9 != 0);
}

// Type6ListScreen::Back and Type7ListScreen's.
extern "C" GUEST_FUNC(sub_82231458) {
  SBX_TYPE67_FALLBACK(sub_82231458)
  ListBack(g, At<ListScreen>(ctx.r3.u32), At<game::MessageDispatcher>(ctx.r4.u32), kListBackMessages[0]);
}

extern "C" GUEST_FUNC(sub_82241008) {
  SBX_TYPE67_FALLBACK(sub_82241008)
  ListBack(g, At<ListScreen>(ctx.r3.u32), At<game::MessageDispatcher>(ctx.r4.u32), kListBackMessages[1]);
}

// Type7ListScreen::ItemInfo: item (0 to 8)'s 28-byte record copied out.
extern "C" GUEST_FUNC(sub_82240AE0) {
  SBX_TYPE67_FALLBACK(sub_82240AE0)
  const uint32_t item = ctx.r4.u32;
  const uint32_t record = ctx.r5.u32;
  ctx.r3.u64 = record;
  if (item > 8) {
    return;
  }
  ctx.r3.u64 = renderer::Memcpy(g, record, guest::AddressOf(guest::Element<Type7Item>(kType7Items, item)),
                      uint32_t(sizeof(Type7Item)));  // memcpy
}

// Type7ListScreen::SetItemText: four strings of a row from `first` on.
extern "C" GUEST_FUNC(sub_82240D78) {
  SBX_TYPE67_FALLBACK(sub_82240D78)
  game::UiMovie* movie = game::ListScreenMovie(At<ListScreen>(ctx.r3.u32));
  const uint32_t strings = guest::AddressOf(guest::Element<u32_be>(kType7ItemStrings, ctx.r4.u32));
  for (uint32_t i = 0; i < 4; i++) {
    game::SetSceneText(g, movie, 21, 5 + i, *guest::Element<u32_be>(strings, i));
  }
}

// Type7ListScreen::ClearItemText: rows 0 to 2 cleared but `kept`.
extern "C" GUEST_FUNC(sub_82240DE8) {
  SBX_TYPE67_FALLBACK(sub_82240DE8)
  game::UiMovie* movie = game::ListScreenMovie(At<ListScreen>(ctx.r3.u32));
  const int32_t kept = ctx.r4.s32;
  for (int32_t i = 0; i < 3; i++) {
    if (i != kept) {
      UiMovieClearText(g, movie, 21, 5 + i);
    }
  }
}

// Type7ListScreen::SetDetails: the item's color list (its count from the
// record) and its two detail texts (cleared past the count).
extern "C" GUEST_FUNC(sub_82240E48) {
  SBX_TYPE67_FALLBACK(sub_82240E48)
  game::ColorListScreen* screen = At<game::ColorListScreen>(ctx.r3.u32);
  guest::StackFrame frame(g.ctx, 160);
  game::UiMovie* movie = game::ListScreenMovie(&screen->base);
  const Type7Item* item = guest::Element<Type7Item>(kType7Items, ctx.r4.u32);
  const int32_t count = item->detail_count;
  InitMenuList(g, &screen->list, count, 2u, 1u,
               {kUpDown[0], kUpDown[1], kUpDown[2], kUpDown[3], uint32_t(game::kMenuAccept),
                uint32_t(game::kMenuCancel)});  // MenuList::Init
  for (int32_t i = 0; i < 2; i++) {
    if (i < count) {
      const uint32_t detail = item->details[i];
      game::SetSceneText(g, movie, 9, uint32_t(5 + i), *guest::Element<u32_be>(kType7DetailStrings, detail));
    } else {
      UiMovieClearText(g, movie, 9, 5 + i);
    }
  }
}

// Type7ListScreen::SetTitle: three title strings.
void game::Type7ListScreenSetTitle(Guest& g, ListScreen* screen) {
  UiMovie* movie = ListScreenMovie(screen);
  for (uint32_t i = 0; i < 3; i++) {
    SetSceneText(g, movie, 20, 5 + i, *guest::Element<u32_be>(kType7TitleStrings, i));
  }
}

extern "C" GUEST_FUNC(sub_82240F18) {
  SBX_TYPE67_FALLBACK(sub_82240F18)
  game::Type7ListScreenSetTitle(g, At<ListScreen>(ctx.r3.u32));
}

// Type7ListScreen::SetUpMenus: the first list (9, 3 shown), the toggle (on
// item 1), the color list (3, on item 0), the item list (2), the title, then
// the first list's item loaded.
extern "C" GUEST_FUNC(sub_822410C8) {
  SBX_TYPE67_FALLBACK(sub_822410C8)
  game::ColorListScreen* screen = At<game::ColorListScreen>(ctx.r3.u32);
  guest::StackFrame frame(g.ctx, 144);  // The original's.
  InitMenu(g, frame, &screen->items, 9, 3, kUpDown);
  InitMenu(g, frame, &screen->toggle, 2, 2, kLeftRight);
  SelectMenu(g, &screen->toggle, 1);
  InitMenu(g, frame, &screen->colors, 3, 3, kUpDown);
  SelectMenu(g, &screen->colors, 0);
  InitMenu(g, frame, &screen->list, 2, 2, kUpDown);
  game::Type7ListScreenSetTitle(g, guest::At<game::ListScreen>(guest::AddressOf(screen)));  // Type7ListScreen::SetTitle
  game::ColorListScreenLoadItem(g, screen, screen->items.selection, -1);
}

// ---- ColorListScreen (the type 7 list screen's base): the color list, the
// item list and the item's list over a color node table, with a toggle and
// the list part.

namespace game {
namespace {

constexpr uint32_t kColorListScreenVtable = 0x82011190;

// ColorListScreen's page and step tables.
constexpr uint32_t kColorPages = 0x8280EED0;
constexpr uint32_t kColorPagesGuard = 0x8280EF28;
constexpr uint32_t kColorSteps = 0x8280EF30;
constexpr uint32_t kColorStepsGuard = 0x8280EF88;

// Its pages: the colors, the items, the item's list, the list part opened and
// its answer, then the leaving pages.
constexpr int32_t kColorsPage = 2;
constexpr int32_t kColorItemsPage = 3;
constexpr int32_t kColorListPage = 4;
constexpr int32_t kColorPartPage = 5;
constexpr int32_t kColorPartWaitPage = 6;
constexpr int32_t kColorLeaveNowPage = 7;
constexpr int32_t kColorFadePage = 9;
constexpr int32_t kColorLeavePage = 10;
// Its steps (Update's table).
constexpr int32_t kColorLeavingStep = 0;
constexpr int32_t kColorOpeningStep = 1;
constexpr int32_t kColorToItemsStep = 2;
constexpr int32_t kColorToColorsStep = 3;
constexpr int32_t kColorToListStep = 4;
constexpr int32_t kColorBackToItemsStep = 6;
constexpr int32_t kColorItemMovedStep = 7;
constexpr int32_t kColorListMovedStep = 8;
constexpr int32_t kColorMovedStep = 10;

// unknown_9792's words the color list adds: the leaving and items' named
// animations, the scroll's, the list's and colors' moves, the item list's
// cursor animations and two more arrays by item.
constexpr int kColorPartNode = 8;
constexpr int kColorLeaveAnimation = 11;
constexpr int kColorItemsAnimation = 12;
constexpr int kColorBackAnimation = 13;
constexpr int kColorListAnimation = 14;
constexpr int kColorItemsBackAnimation = 15;
constexpr int kColorListCursorChild = 4;  // Of unknown_9712's list node.
constexpr int kColorShownLoopB = 23;
constexpr int kColorShownLoops[] = {19, 21, 22};
constexpr int kColorMoveUp = 30;
constexpr int kColorMoveDown = 31;
constexpr int kListMoveUp = 32;
constexpr int kListMoveDown = 33;
constexpr int kItemsOpenAnimations = 66;   // By item.
constexpr int kItemsCloseAnimations = 76;  // By item.
// unknown_9712's: the item's list node (and its scene).
constexpr int kColorListNode = 6;
// The texts' strings: [selection] the colors', then the items', the list's
// and the part's.
constexpr int kItemsText = 3;
constexpr int kListText = 4;
constexpr int kPartText = 5;

// ListScreen::unknown_9708: the part's nodes are shown with it (ShowPartNodes).
bool HasPartNodes(const ColorListScreen* s) { return s->base.unknown_9708 != 0; }

int32_t ColorWord(const ColorListScreen* s, int i) { return Word9792(&s->base, i); }

void FinishIf(Guest& g, UiMovie* movie, int32_t named) {
  if (named >= 0) {
    UiMovieFinishNamed(g, movie, named);
  }
}

// RestartNamed and LoopNamedAnimation of a word that may be -1.
void RestartIf(Guest& g, UiMovie* movie, int32_t named) {
  if (named >= 0) {
    RestartNamed(g, movie, named);
  }
}

void LoopIf(Guest& g, UiMovie* movie, int32_t named) {
  if (named >= 0) {
    LoopNamedAnimation(g, movie, named);
  }
}

void ShowText(Guest& g, ColorListScreen* screen, int32_t text) {
  ListScreenSetScrollText(g, &screen->base, screen->texts[text], 1);
}

// The screen's item record (ItemInfo) set on the node table.
void SetItemRecord(Guest& g, ColorListScreen* screen, uint32_t item, uint32_t record) {
  g.CallVirtual(screen, ListScreenSlots::kItemInfo, item, record);
  ColorNodeTableSet(&screen->nodes, At<u32_be>(record));
}

uint32_t FirstItem(const MenuList* menu) { return menu->unknown_4[0] + menu->selection; }

// The toggle's input (every page's last).
void ToggleInput(Guest& g, ColorListScreen* screen) {
  MenuUpdate(g, &screen->toggle);
  if (screen->toggle.unknown_24[0] != 0) {
    PlayMenuSound(g, kSoundMove);
    ListScreenOnToggleMoved(g, &screen->base, &screen->toggle);
  }
}

// A cursor child's y set to the selection's row (40 a row).
void PlaceCursor(ColorListScreen* screen, int node, int child, int32_t row) {
  const int32_t scene_node = Word9712(&screen->base, node);
  if (scene_node < 0 || ColorWord(screen, child) < 0) {
    return;
  }
  MovieNode* list = UiMovieFindNode(ListScreenMovie(&screen->base), -1, scene_node);
  MovieNode* cursor = Child(At<MovieGroup>(AddressOf(list)), uint32_t(ColorWord(screen, child)));
  cursor->y = float(double(int32_t(uint32_t(row) * 40)));
}

// A menu's selection moved: the old selection's loop finished, the new one's
// restarted and looped, and the move's animation played once per row.
void PlayMove(Guest& g, ColorListScreen* screen, UiMovie* movie, int32_t selection, int32_t previous, int loops,
              int up, int down) {
  const int32_t moved = selection - previous;
  if (moved == 0) {
    return;
  }
  if (previous >= 0) {
    FinishIf(g, movie, ColorWord(screen, loops + previous));
  }
  if (selection >= 0) {
    LoopIf(g, movie, ColorWord(screen, loops + selection));
  }
  const int32_t named = ColorWord(screen, moved > 0 ? down : up);
  FinishIf(g, movie, ColorWord(screen, moved > 0 ? up : down));
  if (named < 0) {
    return;
  }
  const uint32_t rows = moved < 0 ? 0u - uint32_t(moved) : uint32_t(moved);
  for (uint32_t i = 0; i < rows; i++) {
    UiMovieFinishNamed(g, movie, named);
    PlayNamed(g, movie, named);
  }
  if (rows > 1) {
    UiMovieFinishNamed(g, movie, named);
  }
}

}  // namespace

// ColorListScreen::LoadItem: the item's record (on the original's frame) set
// on the node table; its color child from the record's `color` (-1 none, or
// past the record's count).
void ColorListScreenLoadItem(Guest& g, ColorListScreen* screen, uint32_t item, int32_t color) {
  guest::StackFrame frame(g.ctx, 144);
  const uint32_t record = frame.Local(80);
  SetItemRecord(g, screen, item, record);
  const u32_be* words = At<u32_be>(record);
  int32_t child = -1;
  if (color >= 0 && color < int32_t(words[2])) {
    child = int32_t(words[5 + color]);
  }
  screen->nodes.unknown_476[kColorChild] = child;
}

// Page2: the colors. A move shows its scroll text; accept goes to the items
// (the first loaded); cancel fades out and leaves.
void ColorListScreenColorsPage(Guest& g, ColorListScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);  // The original's: the item record at +80.
  ScreenPages* pages = &screen->base.pages;
  MenuList* colors = &screen->colors;
  MenuUpdate(g, colors);
  if (colors->unknown_24[0] != 0) {
    PlayMenuSound(g, kSoundMove);
    StartTransition(pages, kColorMovedStep, kNoPage, kColorsPage);
    ListScreenShowSelection(g, &screen->base, colors);
    ShowText(g, screen, int32_t(colors->selection));
  } else if (MenuAccepted(g, colors)) {
    PlayMenuSound(g, kSoundAccept);
    screen->items.unknown_4[0] = 0;
    SelectMenu(g, &screen->items, 0);
    SetItemRecord(g, screen, 0, frame.Local(80));
    screen->nodes.unknown_476[kColorChild] = -1;
    g.CallVirtual(screen, ColorListScreenSlots::kSetDetails, FirstItem(&screen->items));
    StartTransition(pages, kColorToItemsStep, kNoPage, kColorItemsPage);
  } else if (MenuCancelled(g, colors)) {
    PlayMenuSound(g, kSoundCancel);
    ShowPage(pages, kColorFadePage);
    ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
  } else {
    ToggleInput(g, screen);
  }
}

// Page3: the items. A move loads the item; accept goes to its list; cancel
// back to the colors.
void ColorListScreenItemsPage(Guest& g, ColorListScreen* screen) {
  guest::StackFrame frame(g.ctx, 160);  // The original's: the item record at +80.
  ScreenPages* pages = &screen->base.pages;
  MenuList* items = &screen->items;
  const int32_t color = int32_t(screen->list.selection);
  MenuUpdate(g, items);
  const uint32_t item = FirstItem(items);
  if (MenuListMoved(items)) {
    PlayMenuSound(g, kSoundMove);
    ColorNodeTableSavePairs(&screen->nodes);
    SetItemRecord(g, screen, item, frame.Local(80));
    screen->nodes.unknown_476[kColorChild] = -1;
    g.CallVirtual(screen, ColorListScreenSlots::kSetDetails, item);
    StartTransition(pages, kColorItemMovedStep, kNoPage, kColorItemsPage);
  } else if (MenuAccepted(g, items)) {
    PlayMenuSound(g, kSoundAccept);
    screen->list.unknown_4[0] = 0;
    SelectMenu(g, &screen->list, 0);
    StartTransition(pages, kColorToListStep, kNoPage, kColorListPage);
    ColorNodeTableSavePairs(&screen->nodes);
    ColorListScreenLoadItem(g, screen, item, color);
  } else if (MenuCancelled(g, items)) {
    PlayMenuSound(g, kSoundCancel);
    ColorNodeTableSavePairs(&screen->nodes);
    StartTransition(pages, kColorToColorsStep, kNoPage, kColorsPage);
  } else {
    ToggleInput(g, screen);
  }
}

// Page4: the item's list. A move loads its color; accept (the items' menu's,
// as the original reads) opens the part; cancel back to the items.
void ColorListScreenListPage(Guest& g, ColorListScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);  // The original's: the item record at +80.
  ScreenPages* pages = &screen->base.pages;
  MenuList* list = &screen->list;
  MenuList* items = &screen->items;
  MenuUpdate(g, list);
  if (MenuListMoved(list)) {
    PlayMenuSound(g, kSoundMove);
    const int32_t color = int32_t(list->selection);
    ColorListScreenLoadItem(g, screen, FirstItem(items), color);
    StartTransition(pages, kColorListMovedStep, kNoPage, kColorListPage);
  } else if (MenuAccepted(g, items)) {
    PlayMenuSound(g, kSoundAccept);
    ShowPage(pages, kColorPartPage);
  } else if (MenuCancelled(g, items)) {
    PlayMenuSound(g, kSoundCancel);
    StartTransition(pages, kColorBackToItemsStep, kNoPage, kColorItemsPage);
    SetItemRecord(g, screen, FirstItem(items), frame.Local(80));
    screen->nodes.unknown_476[kColorChild] = -1;
  } else {
    ToggleInput(g, screen);
  }
}

// ShowPartNodes: the toggle's, the list's and the part's node animations
// started (or finished when `hide`), the part's node shown or hidden.
void ColorListScreenShowPartNodes(Guest& g, ColorListScreen* screen, bool hide) {
  ListScreen* base = &screen->base;
  UiMovie* movie = ListScreenMovie(base);
  auto toggle_animation = [&] {
    return ColorWord(screen, kToggleAnimations + (screen->toggle.selection == 0 ? 0 : 1));
  };
  if (toggle_animation() >= 0) {
    if (hide) {
      UiMovieFinishNamed(g, movie, toggle_animation());
    } else {
      PlayNamed(g, movie, toggle_animation(), 1);
      UiMovieMoveNamedAnimation(movie, toggle_animation(), true);
    }
  }
  auto list_animation = [&] { return ColorWord(screen, kThirdLoops + int32_t(screen->list.selection)); };
  if (list_animation() >= 0) {
    if (hide) {
      UiMovieFinishNamed(g, movie, list_animation());
    } else {
      PlayNamed(g, movie, list_animation(), 1);
      UiMovieMoveNamedAnimation(movie, list_animation(), true);
    }
  }
  const int32_t node = ColorWord(screen, kColorPartNode);
  if (node >= 0) {
    if (hide) {
      HideNode(g, movie, Word9712(base, kMainScene), node);
    } else {
      ShowNode(g, movie, Word9712(base, kMainScene), node);
    }
  }
}

// Page5: the list part opened, its input on.
void ColorListScreenPartPage(Guest& g, ColorListScreen* screen) {
  ListScreen* base = &screen->base;
  if (base->unknown_9676 != 0) {
    g.CallVirtual(At<ListPart>(base->unknown_9676), 1);  // ListPartBase::Open
    base->part_input = 1;
  }
  ShowText(g, screen, kPartText);
  ShowPage(&base->pages, kColorPartWaitPage);
  if (HasPartNodes(screen)) {
    ColorListScreenShowPartNodes(g, screen, true);
  }
}

// Page6: the part's answer: yes sets the race and leaves (fading out unless
// the part's nodes are shown), back returns to the list.
void ColorListScreenPartWaitPage(Guest& g, ColorListScreen* screen) {
  ListScreen* base = &screen->base;
  if (base->unknown_9676 == 0) {
    ShowPage(&base->pages, kColorLeavePage);
    return;
  }
  if (g.CallVirtual(At<ListPart>(base->unknown_9676), 2) == 0) {  // ListPartBase::Pick
    return;
  }
  ListPart* part = At<ListPart>(base->unknown_9676);
  if (part->unknown_4[0] != 0) {
    if (HasPartNodes(screen)) {
      ShowPage(&base->pages, kColorLeaveNowPage);
    } else {
      StartTransition(&base->pages, kColorLeavingStep, kNoPage, kColorFadePage);
      ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
    }
    base->part_input = 0;
    base->race_set = 1;
    g.CallVirtual(At<ListPart>(base->unknown_9676), 4);  // ListPartBase::Close
  } else if (part->unknown_4[1] != 0) {
    ShowPage(&base->pages, kColorListPage);
    base->part_input = 0;
    g.CallVirtual(At<ListPart>(base->unknown_9676), 4);  // ListPartBase::Close
    ShowText(g, screen, kListText);
    if (HasPartNodes(screen)) {
      ColorListScreenShowPartNodes(g, screen, false);
    }
  }
}

// Page9: waits for the fade out, then finishes the movie's animations.
void ColorListScreenFadePage(Guest& g, ColorListScreen* screen) {
  const ScreenFades& fades = TheScreenFades();
  if ((fades.out_count[0] | fades.in_count[0]) != 0) {
    return;
  }
  ShowPage(&screen->base.pages, kColorLeavePage);
  UiMovieFinishAll(g, ListScreenMovie(&screen->base));
}

// Step0: the leaving animation, then everything finished and a fade out.
// The started word is left 0.
uint32_t ColorListScreenLeavingStep(Guest& g, ColorListScreen* screen) {
  ListScreen* base = &screen->base;
  UiMovie* movie = ListScreenMovie(base);
  if (base->pages.unknown_24 == 0) {
    PlayIf(g, movie, ColorWord(screen, kColorLeaveAnimation), 0);
  }
  bool done = RunAnimations(g, movie) == 0;
  if (ColorWord(screen, kColorLeaveAnimation) < 0) {
    done = true;
  }
  if (done) {
    UiMovieFinishAll(g, movie);
    ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
  }
  return done ? 1 : 0;
}

// Step1: the opening animations, the fade in, the colors' loops finished and
// the selection's scroll text; once done, the shown loops, the toggle and the
// selection's loop.
uint32_t ColorListScreenOpeningStep(Guest& g, ColorListScreen* screen) {
  ListScreen* base = &screen->base;
  UiMovie* movie = ListScreenMovie(base);
  if (base->pages.unknown_24 == 0) {
    RestartIf(g, movie, ColorWord(screen, kOpenOnce));
    RestartIf(g, movie, ColorWord(screen, kOpenSecond));
    RestartIf(g, movie, ColorWord(screen, kListOpenAnimation));
    LoopIf(g, movie, ColorWord(screen, kOpenLoopA));
    LoopIf(g, movie, ColorWord(screen, kOpenLoopB));
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    for (int i = 0; i < 10; i++) {
      FinishIf(g, movie, ColorWord(screen, kSecondLoops + i));
    }
    ListScreenClearScrollText(g, base);
    ShowText(g, screen, int32_t(screen->colors.selection));
    base->pages.unknown_24 = 1;
  }
  bool done = RunAnimations(g, movie) == 0;
  if (ColorWord(screen, kListOpenAnimation) < 0 && ColorWord(screen, kOpenOnce) < 0) {
    done = true;
  }
  if (done) {
    for (int index : kColorShownLoops) {
      LoopIf(g, movie, ColorWord(screen, index));
    }
    ListScreenShowToggle(g, base, &screen->toggle);
    ListScreenLoopSecond(g, base, &screen->colors);
  }
  return done ? 1 : 0;
}

// Step2: from the colors to the items: the node table reset, the items'
// texts, animations and cursor, the list's node hidden.
uint32_t ColorListScreenToItemsStep(Guest& g, ColorListScreen* screen) {
  ListScreen* base = &screen->base;
  UiMovie* movie = ListScreenMovie(base);
  if (base->pages.unknown_24 == 0) {
    g.CallVirtual(&screen->nodes, NodeTableSlots::kReset);
    g.CallVirtual(screen, ListScreenSlots::kSetItemTexts, screen->items.unknown_4[0]);
    PlayLoopIf(g, movie, ColorWord(screen, kColorShownLoopB));
    PlayLoopIf(g, movie, ColorWord(screen, kShownRestart));
    PlayIf(g, movie, ColorWord(screen, kColorItemsAnimation), 0);
    PlaceCursor(screen, kItemListNode, kItemCursorChild, int32_t(screen->items.selection));
    if (Word9712(base, kColorListNode) >= 0 && ColorWord(screen, kColorListCursorChild) >= 0) {
      HideNode(g, movie, Word9712(base, kColorListNode), ColorWord(screen, kColorListCursorChild));
    }
    g.CallVirtual(screen, ColorListScreenSlots::kShowMarks, screen->items.unknown_4[0]);
    ShowText(g, screen, kItemsText);
    base->pages.unknown_24 = 1;
  }
  bool done = RunAnimations(g, movie) == 0;
  const int32_t named = ColorWord(screen, kColorItemsAnimation);
  if (named < 0) {
    done = true;
  }
  if (done) {
    if (named >= 0) {
      UiMovieFinishNamed(g, movie, named);
    }
    ListScreenLoopItem(g, base, &screen->items);
    if (base->table != 0) {
      ColorNodeTableRefresh(g, &screen->nodes, false);
      ColorNodeTableMarkSelected(&screen->nodes, -1);
    }
  }
  return done ? 1 : 0;
}

// Step3: from the items back to the colors.
uint32_t ColorListScreenToColorsStep(Guest& g, ColorListScreen* screen) {
  ListScreen* base = &screen->base;
  UiMovie* movie = ListScreenMovie(base);
  if (base->pages.unknown_24 == 0) {
    FinishIf(g, movie, ColorWord(screen, kShownRestart));
    FinishIf(g, movie, ColorWord(screen, kItemLoops + int32_t(screen->items.selection)));
    FinishIf(g, movie, ColorWord(screen, kColorShownLoopB));
    PlayIf(g, movie, ColorWord(screen, kColorBackAnimation), 0);
    ShowText(g, screen, int32_t(screen->colors.selection));
    base->pages.unknown_24 = 1;
  }
  bool done = RunAnimations(g, movie) == 0;
  if (ColorWord(screen, kColorBackAnimation) < 0) {
    done = true;
  }
  if (done) {
    ListScreenLoopSecond(g, base, &screen->colors);
    FinishIf(g, movie, ColorWord(screen, kColorBackAnimation));
  }
  return done ? 1 : 0;
}

// Step4: from the items to the item's list.
uint32_t ColorListScreenToListStep(Guest& g, ColorListScreen* screen) {
  ListScreen* base = &screen->base;
  UiMovie* movie = ListScreenMovie(base);
  if (base->pages.unknown_24 == 0) {
    ColorNodeTableRefresh(g, &screen->nodes, false);
    ColorNodeTableMarkSelected(&screen->nodes, int32_t(screen->list.selection));
    const int32_t item = int32_t(screen->items.selection);
    g.CallVirtual(screen, ListScreenSlots::kClearItemText, item);
    FinishIf(g, movie, ColorWord(screen, kShownRestart));
    FinishIf(g, movie, ColorWord(screen, kItemLoops + item));
    FinishIf(g, movie, ColorWord(screen, kItemsCloseAnimations + item));
    PlayIf(g, movie, ColorWord(screen, kItemsOpenAnimations + item), 1);
    PlayIf(g, movie, ColorWord(screen, kColorListAnimation), 0);
    PlaceCursor(screen, kColorListNode, kColorListCursorChild, int32_t(screen->list.selection));
    ShowText(g, screen, kListText);
    base->pages.unknown_24 = 1;
  }
  bool done = RunAnimations(g, movie) == 0;
  const int32_t named = ColorWord(screen, kColorListAnimation);
  if (named < 0) {
    done = true;
  }
  if (done) {
    if (named >= 0) {
      UiMovieFinishNamed(g, movie, named);
    }
    if (ColorWord(screen, kColorListCursorChild) >= 0) {
      ShowNode(g, movie, Word9712(base, kColorListNode), ColorWord(screen, kColorListCursorChild));
    }
    ListScreenLoopThird(g, base, &screen->list);
  }
  return done ? 1 : 0;
}

// Step6: from the item's list back to the items. Done is read from the back
// animation's word, the items' back animation finished (as the original).
uint32_t ColorListScreenBackToItemsStep(Guest& g, ColorListScreen* screen) {
  ListScreen* base = &screen->base;
  UiMovie* movie = ListScreenMovie(base);
  if (base->pages.unknown_24 == 0) {
    g.CallVirtual(screen, ListScreenSlots::kSetItemTexts, screen->items.unknown_4[0]);
    ColorNodeTableRefresh(g, &screen->nodes, false);
    ColorNodeTableMarkSelected(&screen->nodes, -1);
    FinishIf(g, movie, ColorWord(screen, kThirdLoops + int32_t(screen->list.selection)));
    PlayLoopIf(g, movie, ColorWord(screen, kShownRestart));
    const int32_t item = int32_t(screen->items.selection);
    PlayIf(g, movie, ColorWord(screen, kItemsCloseAnimations + item), 1);
    FinishIf(g, movie, ColorWord(screen, kItemsOpenAnimations + item));
    PlayIf(g, movie, ColorWord(screen, kColorItemsBackAnimation), 0);
    if (ColorWord(screen, kColorListCursorChild) >= 0) {
      HideNode(g, movie, Word9712(base, kColorListNode), ColorWord(screen, kColorListCursorChild));
    }
    g.CallVirtual(screen, ColorListScreenSlots::kShowMarks, screen->items.unknown_4[0]);
    ShowText(g, screen, kItemsText);
    base->pages.unknown_24 = 1;
  }
  bool done = RunAnimations(g, movie) == 0;
  if (ColorWord(screen, kColorBackAnimation) < 0) {
    done = true;
  }
  if (done) {
    ListScreenLoopItem(g, base, &screen->items);
    if (ColorWord(screen, kColorBackAnimation) >= 0) {
      UiMovieFinishNamed(g, movie, ColorWord(screen, kColorItemsBackAnimation));
    }
  }
  return done ? 1 : 0;
}

// Step7: the items' selection moved (every call): the node table refreshed,
// the texts, the loops moved, the move's animation (or the cursor placed) and
// the scroll's, the marks.
uint32_t ColorListScreenItemMovedStep(Guest& g, ColorListScreen* screen) {
  ListScreen* base = &screen->base;
  UiMovie* movie = ListScreenMovie(base);
  MenuList* items = &screen->items;
  const int32_t selection = int32_t(items->selection);
  const int32_t previous = int32_t(items->previous_selection);
  const uint32_t cursor_moves = items->unknown_32;
  const int32_t moved = selection - previous;
  const int32_t scrolled = int32_t(items->unknown_4[0] - items->unknown_4[1]);
  ColorNodeTableRefresh(g, &screen->nodes, false);
  ColorNodeTableMarkSelected(&screen->nodes, -1);
  g.CallVirtual(screen, ListScreenSlots::kSetItemTexts, items->unknown_4[0]);
  for (int32_t item : {previous, selection}) {
    UiMovieFinishNamed(g, movie, ColorWord(screen, kItemLoops + item));
    UiMovieMoveNamedAnimation(movie, ColorWord(screen, kItemLoops + item), false);
  }
  UiMovieFinishNamed(g, movie, ColorWord(screen, kMoveUp));
  UiMovieFinishNamed(g, movie, ColorWord(screen, kMoveDown));
  PlayNamed(g, movie, ColorWord(screen, kItemLoops + selection), 1);
  UiMovieMoveNamedAnimation(movie, ColorWord(screen, kItemLoops + selection), true);
  if (cursor_moves == 0) {
    if (moved > 0) {
      PlayNamed(g, movie, ColorWord(screen, kMoveDown), 1);
    } else if (moved < 0) {
      PlayNamed(g, movie, ColorWord(screen, kMoveUp), 1);
    }
  } else {
    PlaceCursor(screen, kItemListNode, kItemCursorChild, selection);
  }
  if (scrolled != 0) {
    UiMovieFinishNamed(g, movie, ColorWord(screen, kScrollUp));
    UiMovieFinishNamed(g, movie, ColorWord(screen, kScrollDown));
    PlayNamed(g, movie, ColorWord(screen, scrolled < 0 ? kScrollDown : kScrollUp), 1);
  }
  g.CallVirtual(screen, ColorListScreenSlots::kShowMarks, items->unknown_4[0]);
  RunAnimations(g, movie);
  return 1;
}

// Step8: the item's list moved: the node table refreshed and marked, the
// moves played.
uint32_t ColorListScreenListMovedStep(Guest& g, ColorListScreen* screen) {
  ListScreen* base = &screen->base;
  UiMovie* movie = ListScreenMovie(base);
  const int32_t selection = int32_t(screen->list.selection);
  const int32_t previous = int32_t(screen->list.previous_selection);
  if (base->pages.unknown_24 == 0) {
    ColorNodeTableRefresh(g, &screen->nodes, false);
    ColorNodeTableMarkSelected(&screen->nodes, selection);
    PlayMove(g, screen, movie, selection, previous, kThirdLoops, kListMoveUp, kListMoveDown);
    base->pages.unknown_24 = 1;
  }
  RunAnimations(g, movie);
  return 1;
}

// Step10: the colors moved.
uint32_t ColorListScreenColorMovedStep(Guest& g, ColorListScreen* screen) {
  ListScreen* base = &screen->base;
  UiMovie* movie = ListScreenMovie(base);
  const int32_t selection = int32_t(screen->colors.selection);
  const int32_t previous = int32_t(screen->colors.previous_selection);
  if (base->pages.unknown_24 == 0) {
    PlayMove(g, screen, movie, selection, previous, kSecondLoops, kColorMoveUp, kColorMoveDown);
    base->pages.unknown_24 = 1;
  }
  RunAnimations(g, movie);
  return 1;
}

}  // namespace game

namespace {

using game::ColorListScreen;

void DestroyColorList(guest::Guest& g, ColorListScreen* screen) {
  screen->base.vtable = game::kColorListScreenVtable;
  screen->nodes.paired.table.vtable = kNodeBaseVtable;  // NodeTable::~NodeTable
  for (game::MenuList* menu : {&screen->colors, &screen->toggle, &screen->list, &screen->items}) {
    game::ReleaseMenuList(g, menu);  // MenuList::Release
  }
  screen->base.vtable = game::kListScreenVtable;
}

}  // namespace

// ColorListScreen::~ColorListScreen and DeletingDestructor.
void game::ColorListScreenDestroy(Guest& g,
                                  ColorListScreen* screen) { DestroyColorList(g, screen); }

extern "C" GUEST_FUNC(sub_82252B10) {
  SBX_TYPE67_FALLBACK(sub_82252B10)
  game::ColorListScreenDestroy(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822531B8) {
  SBX_TYPE67_FALLBACK(sub_822531B8)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyColorList(g, At<ColorListScreen>(self));
  DeleteIf(g, self, flags);
  ctx.r3.u64 = self;
}

// ColorListScreen::Reset: the opening step to the colors, the node table
// cleared.
extern "C" GUEST_FUNC(sub_82252B78) {
  SBX_TYPE67_FALLBACK(sub_82252B78)
  ColorListScreen* screen = At<ColorListScreen>(ctx.r3.u32);
  game::StartTransition(&screen->base.pages, game::kColorOpeningStep, game::kNoPage, game::kColorsPage);
  game::ColorNodeTableClear(&screen->nodes);
}

// ColorListScreen::LoadItem
extern "C" GUEST_FUNC(sub_82252BB0) {
  SBX_TYPE67_FALLBACK(sub_82252BB0)
  game::ColorListScreenLoadItem(g, At<ColorListScreen>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32);
}

// ColorListScreen's pages: 2, 3, 4, 5, 6, 7 and 9.
extern "C" GUEST_FUNC(sub_82252C30) {
  SBX_TYPE67_FALLBACK(sub_82252C30)
  game::ColorListScreenColorsPage(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82252E08) {
  SBX_TYPE67_FALLBACK(sub_82252E08)
  game::ColorListScreenItemsPage(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82252FD0) {
  SBX_TYPE67_FALLBACK(sub_82252FD0)
  game::ColorListScreenListPage(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82253F50) {
  SBX_TYPE67_FALLBACK(sub_82253F50)
  game::ColorListScreenPartPage(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82253FE8) {
  SBX_TYPE67_FALLBACK(sub_82253FE8)
  game::ColorListScreenPartWaitPage(g, At<ColorListScreen>(ctx.r3.u32));
}

// Page7: leaves at once.
extern "C" GUEST_FUNC(sub_82253168) {
  SBX_TYPE67_FALLBACK(sub_82253168)
  game::ShowPage(&At<ColorListScreen>(ctx.r3.u32)->base.pages, game::kColorLeavePage);
}

extern "C" GUEST_FUNC(sub_82253D28) {
  SBX_TYPE67_FALLBACK(sub_82253D28)
  game::ColorListScreenFadePage(g, At<ColorListScreen>(ctx.r3.u32));
}

// ColorListScreen::PlaceItemCursor and PlaceColorCursor.
extern "C" GUEST_FUNC(sub_82253C18) {
  SBX_TYPE67_FALLBACK(sub_82253C18)
  game::PlaceCursor(At<ColorListScreen>(ctx.r3.u32), game::kItemListNode, game::kItemCursorChild, ctx.r4.s32);
}

void game::ColorListScreenPlaceColorCursor(ColorListScreen* screen, int32_t row) {
  PlaceCursor(screen, kColorListNode, kColorListCursorChild, row);
}

extern "C" GUEST_FUNC(sub_82253CA0) {
  SBX_TYPE67_FALLBACK(sub_82253CA0)
  game::ColorListScreenPlaceColorCursor(At<ColorListScreen>(ctx.r3.u32), ctx.r4.s32);
}

// ColorListScreen::ShowPartNodes
extern "C" GUEST_FUNC(sub_82253DA8) {
  SBX_TYPE67_FALLBACK(sub_82253DA8)
  game::ColorListScreenShowPartNodes(g, At<ColorListScreen>(ctx.r3.u32), ctx.r4.u32 != 0);
}

// ColorListScreen's steps: 0, 1, 2, 3, 4, RunMovie (5 and 9), 6, 7, 8 and 10.
extern "C" GUEST_FUNC(sub_822534D0) {
  SBX_TYPE67_FALLBACK(sub_822534D0)
  ctx.r3.u64 = game::ColorListScreenLeavingStep(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82253208) {
  SBX_TYPE67_FALLBACK(sub_82253208)
  ctx.r3.u64 = game::ColorListScreenOpeningStep(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82254188) {
  SBX_TYPE67_FALLBACK(sub_82254188)
  ctx.r3.u64 = game::ColorListScreenToItemsStep(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822535A0) {
  SBX_TYPE67_FALLBACK(sub_822535A0)
  ctx.r3.u64 = game::ColorListScreenToColorsStep(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82254350) {
  SBX_TYPE67_FALLBACK(sub_82254350)
  ctx.r3.u64 = game::ColorListScreenToListStep(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822536D0) {
  SBX_TYPE67_FALLBACK(sub_822536D0)
  ctx.r3.u64 = game::RunAnimations(g, game::ListScreenMovie(&At<ColorListScreen>(ctx.r3.u32)->base));
}

extern "C" GUEST_FUNC(sub_82253718) {
  SBX_TYPE67_FALLBACK(sub_82253718)
  ctx.r3.u64 = game::ColorListScreenBackToItemsStep(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82254508) {
  SBX_TYPE67_FALLBACK(sub_82254508)
  ctx.r3.u64 = game::ColorListScreenItemMovedStep(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82253A78) {
  SBX_TYPE67_FALLBACK(sub_82253A78)
  ctx.r3.u64 = game::ColorListScreenListMovedStep(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822538F8) {
  SBX_TYPE67_FALLBACK(sub_822538F8)
  ctx.r3.u64 = game::ColorListScreenColorMovedStep(g, At<ColorListScreen>(ctx.r3.u32));
}

// ColorListScreen::Draw: the page from its table.
extern "C" GUEST_FUNC(sub_822546E8) {
  SBX_TYPE67_FALLBACK(sub_822546E8)
  ColorListScreen* screen = At<ColorListScreen>(ctx.r3.u32);
  guest::StackFrame frame(g.ctx, 240);  // The original's (its pages' records sit below it).
  constexpr uint32_t kEmpty = game::Transition::kDoNothing;
  const uint32_t table = game::MemberTable(
      game::kColorPages, game::kColorPagesGuard,
      {kEmpty, kEmpty, 0x82252C30, 0x82252E08, 0x82252FD0, 0x82253F50, 0x82253FE8, 0x82253168, kEmpty,
       0x82253D28, 0x82253190});
  const int32_t page = screen->base.pages.page;
  if (page != game::kNoPage) {
    game::CallMember(g, table, page, screen);
  }
}

// ColorListScreen::Update: the step from its table.
extern "C" GUEST_FUNC(sub_82254850) {
  SBX_TYPE67_FALLBACK(sub_82254850)
  ColorListScreen* screen = At<ColorListScreen>(ctx.r3.u32);
  guest::StackFrame frame(g.ctx, 240);  // The original's.
  const int32_t step = screen->base.pages.pending;
  const uint32_t table = game::MemberTable(
      game::kColorSteps, game::kColorStepsGuard,
      {0x822534D0, 0x82253208, 0x82254188, 0x822535A0, 0x82254350, 0x822536D0, 0x82253718, 0x82254508,
       0x82253A78, 0x822536D0, 0x822538F8});
  ctx.r3.u64 = game::CallMember(g, table, step, screen);
}

// Type7ListScreen::~Type7ListScreen and DeletingDestructor: the list part,
// then the color list.
namespace {

constexpr uint32_t kType7ListScreenVtable = 0x82010BD0;

}  // namespace

void game::DestroyType7ListScreen(guest::Guest& g, ColorListScreen* screen) {
  screen->base.vtable = kType7ListScreenVtable;
  DestroyPart(g, &screen->part);
  DestroyColorList(g, screen);
}

extern "C" GUEST_FUNC(sub_82240A38) {
  SBX_TYPE67_FALLBACK(sub_82240A38)
  game::DestroyType7ListScreen(g, At<ColorListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82240B08) {
  SBX_TYPE67_FALLBACK(sub_82240B08)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  game::DestroyType7ListScreen(g, At<ColorListScreen>(self));
  DeleteIf(g, self, flags);
  ctx.r3.u64 = self;
}

// ---- NodeScreen and Type6NodeScreen: the course records screen. A course
// list and a two-item toggle (the records without or with traffic) over a
// paired node table; the course's ten records from the save.

namespace game {
namespace {

// NodeScreen::words by index: the main scene (the title's texts and the
// arrows), the cursor's parent node, the opening's, leaving's and looping
// animations, the toggle's two, the list's moves and scrolls, each course's
// looping animation, the arrows' nodes, the title's texts, the records' three
// text columns, the arrows' two texture entries, the course picture's node
// and the cursor's child.
constexpr int kRecordsMainScene = 0;
constexpr int kRecordsCursorParent = 1;
constexpr int kRecordsOpenAnimation = 2;
constexpr int kRecordsLeaveAnimation = 3;
constexpr int kRecordsOpenLoopA = 4;
constexpr int kRecordsOpenLoopB = 5;
constexpr int kRecordsOpenOnce = 6;
constexpr int kRecordsShownLoops = 7;  // Four.
constexpr int kRecordsOpenSecond = 11;
constexpr int kRecordsToggleAnimations = 12;  // Two.
constexpr int kRecordsMoveUp = 15;
constexpr int kRecordsMoveDown = 16;
constexpr int kRecordsScrollDown = 17;
constexpr int kRecordsScrollUp = 18;
constexpr int kRecordsCourseLoops = 19;
constexpr int kRecordsOpenRestart = 29;  // Started unless still running.
constexpr int kRecordsArrowNodes = 30;
constexpr int kRecordsTitleTexts = 32;  // Three.
constexpr int kRecordsTimeTexts = 35;   // Ten each.
constexpr int kRecordsCarTexts = 45;
constexpr int kRecordsMakerTexts = 55;
constexpr int kRecordsArrowShownTexture = 65;
constexpr int kRecordsArrowHiddenTexture = 66;
constexpr int kRecordsCourseNode = 67;
constexpr int kRecordsCursorChild = 68;

constexpr uint32_t kRecordCount = 10;
constexpr uint32_t kTimeString = 529;  // Minutes, seconds, milliseconds.
constexpr uint32_t kRecordsTitleString = 322;
constexpr int32_t kCursorStep = 40;  // The cursor's y per row.

// Its pages and steps.
constexpr int32_t kCoursesPage = 2;
constexpr int32_t kRecordsFadePage = 4;
constexpr int32_t kRecordsLeavePage = 5;
constexpr int32_t kRecordsOpeningStep = 0;
constexpr int32_t kRecordsLeavingStep = 1;
constexpr int32_t kRecordsMoveStep = 2;

constexpr uint32_t kNodeScreenVtable = 0x82011368;
constexpr uint32_t kType6NodeScreenVtable = 0x82010738;

constexpr int32_t kRecordsFadeInPasses = 10;
constexpr int32_t kRecordsFadeOutPasses = 30;

int32_t RecordsWord(const NodeScreen* s, int i) { return s->words[i]; }

UiMovie* RecordsMovie(const NodeScreen* s) { return FindMovie(s->unknown_10100); }

MenuList* CourseMenu(NodeScreen* s) { return At<MenuList>(AddressOf(s->unknown_10132)); }
MenuList* TrafficMenu(NodeScreen* s) { return At<MenuList>(AddressOf(s->unknown_10204)); }

// The record's entry at `rank` (its slots linked from unknown_44).
const CourseEntry* RankedEntry(const CourseRecord* record, uint32_t rank) {
  const uint32_t slots = AddressOf(record->slots);
  const CourseSlot* slot = guest::Element<CourseSlot>(slots, uint32_t(int32_t(record->unknown_44)));
  for (uint32_t n = rank; n != 0; n--) {
    slot = guest::Element<CourseSlot>(slots, uint32_t(int32_t(slot->next)));
  }
  return guest::Element<CourseEntry>(AddressOf(record->entries), uint32_t(int32_t(int16_t(slot->index))));
}

void ClearSceneText(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieClearText(g, movie, scene, node);
}

void PlayLooped(Guest& g, UiMovie* movie, int32_t named) {
  PlayNamed(g, movie, named, 1);
  UiMovieMoveNamedAnimation(movie, named, true);
}

}  // namespace

// NodeScreen::ShowRecords: the course's records (time, the car's two texts)
// from the save, the rows past its count cleared; the course's picture.
void NodeScreenShowRecords(Guest& g, NodeScreen* screen, uint32_t course, uint32_t traffic) {
  UiMovie* movie = RecordsMovie(screen);
  const CourseKey key = {int32_t(course), int32_t(traffic)};
  const CourseRecord* record = At<CourseRecord>(AddressOf(CourseRecordOf(SaveDataOf(0)->course_records, key)));
  for (uint32_t i = 0; i < kRecordCount; i++) {
    const int32_t time_text = RecordsWord(screen, kRecordsTimeTexts + int(i));
    if (i < uint32_t(int32_t(int16_t(record->unknown_48)))) {
      const uint32_t time = RankedEntry(record, i)->times[0];
      uint32_t minutes = (time >> 16) & 0x7FFF;
      uint32_t seconds = 59;
      uint32_t milliseconds = 999;
      if (minutes > 59) {
        minutes = 59;
      } else {
        seconds = (time >> 10) & 63;
        milliseconds = time & 0x3FF;
      }
      SetMovieText(g, movie, uint32_t(time_text), kTimeString, minutes, seconds, milliseconds);
      SetSceneText(g, movie, -1, uint32_t(RecordsWord(screen, kRecordsCarTexts + int(i))),
                   CarString(CarText::kMaker, int32_t(uint32_t(RankedEntry(record, i)->words[0]))));
      SetSceneText(g, movie, -1, uint32_t(RecordsWord(screen, kRecordsMakerTexts + int(i))),
                   CarString(CarText::kName, int32_t(uint32_t(RankedEntry(record, i)->words[0]))));
    } else {
      ClearSceneText(g, movie, -1, time_text);
      ClearSceneText(g, movie, -1, RecordsWord(screen, kRecordsCarTexts + int(i)));
      ClearSceneText(g, movie, -1, RecordsWord(screen, kRecordsMakerTexts + int(i)));
    }
  }
  SetNodeTexture(g, movie, -1, RecordsWord(screen, kRecordsCourseNode), course);
}

// NodeScreen::SetArrows: arrow 0 or 1's picture, shown or not.
void NodeScreenSetArrow(NodeScreen* screen, int32_t which, bool shown) {
  const int32_t node = RecordsWord(screen, kRecordsArrowNodes + (which == 0 ? 0 : 1));
  if (node < 0) {
    return;
  }
  const int32_t scene = RecordsWord(screen, kRecordsMainScene);
  if (scene < 0) {
    return;
  }
  UiMovie* movie = RecordsMovie(screen);
  const int32_t entry = RecordsWord(screen, shown ? kRecordsArrowShownTexture : kRecordsArrowHiddenTexture);
  if (entry < 0) {
    return;
  }
  FindPicture(movie, scene, node)->texture_entry = uint32_t(entry);
}

uint32_t NodeScreenCourse(NodeScreen* screen) {
  const MenuList* courses = CourseMenu(screen);
  return courses->unknown_4[0] + courses->selection;
}

// NodeScreen::LoadItem: the course's record set (from the screen's ItemInfo,
// on the original's frame) into the node table's pairs.
void NodeScreenLoadItem(Guest& g, NodeScreen* screen) {
  guest::StackFrame frame(g.ctx, 128);
  const uint32_t record = frame.Local(80);
  g.CallVirtual(screen, NodeScreenSlots::kItemInfo, NodeScreenCourse(screen), record);
  PairedNodeTableSetPairs(&screen->nodes, At<u32_be>(record));
}

// NodeScreen::Refresh: the movie back to its pose, the header texts, the
// records, the arrows off, the icons.
void NodeScreenRefresh(Guest& g, NodeScreen* screen) {
  ResetPose(g, RecordsMovie(screen));
  g.CallVirtual(screen, NodeScreenSlots::kSetUpTexts);
  const uint32_t traffic = TrafficMenu(screen)->selection;
  NodeScreenShowRecords(g, screen, NodeScreenCourse(screen), traffic);
  NodeScreenSetArrow(screen, 0, false);
  NodeScreenSetArrow(screen, 1, false);
  g.CallVirtual(screen, NodeScreenSlots::kSetIcons);
}

// NodeScreen::ShowSelection: the course's looping animation restarted, the
// toggle's arrow and animation.
void NodeScreenShowSelection(Guest& g, NodeScreen* screen) {
  UiMovie* movie = RecordsMovie(screen);
  const int32_t selection = int32_t(CourseMenu(screen)->selection);
  if (selection >= 0) {
    const int32_t named = RecordsWord(screen, kRecordsCourseLoops + selection);
    if (named >= 0) {
      UiMovieFinishNamed(g, movie, named);
      PlayLooped(g, movie, named);
    }
  }
  MenuList* toggle = TrafficMenu(screen);
  NodeScreenSetArrow(screen, int32_t(toggle->selection), true);
  const int32_t named = RecordsWord(screen, kRecordsToggleAnimations + (toggle->selection == 0 ? 0 : 1));
  if (named >= 0) {
    PlayLooped(g, movie, named);
  }
}

// NodeScreen::OnToggleMoved: the toggle's arrows and animations follow its
// selection.
void NodeScreenOnToggleMoved(Guest& g, NodeScreen* screen) {
  UiMovie* movie = RecordsMovie(screen);
  const bool first = TrafficMenu(screen)->selection == 0;
  NodeScreenSetArrow(screen, 0, first);
  NodeScreenSetArrow(screen, 1, !first);
  const int32_t off = RecordsWord(screen, kRecordsToggleAnimations + (first ? 1 : 0));
  if (off >= 0) {
    UiMovieFinishNamed(g, movie, off);
  }
  const int32_t on = RecordsWord(screen, kRecordsToggleAnimations + (first ? 0 : 1));
  if (on >= 0) {
    UiMovieFinishNamed(g, movie, on);
    PlayLooped(g, movie, on);
  }
}

// NodeScreen::Show: refreshed, the title's texts, the opening step, the
// screen's menus.
void NodeScreenShow(Guest& g, NodeScreen* screen, uint32_t messages) {
  guest::StackFrame frame(g.ctx, 128);  // The original's: SetUpMenus' item record sits where its does.
  NodeScreenRefresh(g, screen);
  UiMovie* movie = RecordsMovie(screen);
  const int32_t scene = RecordsWord(screen, kRecordsMainScene);
  if (scene >= 0) {
    constexpr uint32_t kStrings[] = {kRecordsTitleString, 0, 1};
    for (int i = 0; i < 3; i++) {
      const int32_t text = RecordsWord(screen, kRecordsTitleTexts + i);
      if (text >= 0) {
        SetSceneText(g, movie, RecordsWord(screen, kRecordsMainScene), uint32_t(text), kStrings[i]);
      }
    }
  }
  StartTransition(&screen->pages, kRecordsOpeningStep, kNoPage, kCoursesPage);
  g.CallVirtual(screen, NodeScreenSlots::kSetUpMenus, messages);
}

// NodeScreen::Page2: the course list and the toggle; accept or cancel
// leaves.
void NodeScreenCoursesPage(Guest& g, NodeScreen* screen) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so LoadItem's record sits where its does.
  MenuList* courses = CourseMenu(screen);
  MenuUpdate(g, courses);
  if (courses->unknown_24[0] != 0 || courses->unknown_4[0] != courses->unknown_4[1]) {
    PlayMenuSound(g, kSoundMove);
    for (int i = 0; i < 3; i++) {
      screen->nodes.pairs[i].unknown_4 = Now(screen->nodes.pairs[i]);
    }
    NodeScreenLoadItem(g, screen);
    StartTransition(&screen->pages, kRecordsMoveStep, kNoPage, kCoursesPage);
  } else if (MenuAccepted(g, courses) || MenuCancelled(g, courses)) {
    PlayMenuSound(g, kSoundCancel);
    StartTransition(&screen->pages, kRecordsLeavingStep, kNoPage, kRecordsFadePage);
    return;
  } else {
    MenuList* toggle = TrafficMenu(screen);
    MenuUpdate(g, toggle);
    if (toggle->unknown_24[0] == 0) {
      return;
    }
    PlayMenuSound(g, kSoundMove);
    NodeScreenOnToggleMoved(g, screen);
  }
  const uint32_t traffic = TrafficMenu(screen)->selection;
  NodeScreenShowRecords(g, screen, NodeScreenCourse(screen), traffic);
}

// Page4: waits for the fade.
void NodeScreenFadePage(NodeScreen* screen) {
  const ScreenFades& fades = TheScreenFades();
  if ((fades.out_count[0] | fades.in_count[0]) != 0) {
    return;
  }
  ShowPage(&screen->pages, kRecordsLeavePage);
}

// Step0: the opening animations, marks, fade in and scroll text; once
// they're done, the shown animations, the selection and the node table.
uint32_t NodeScreenOpeningStep(Guest& g, NodeScreen* screen) {
  UiMovie* movie = RecordsMovie(screen);
  if (screen->pages.unknown_24 == 0) {
    PlayIf(g, movie, RecordsWord(screen, kRecordsOpenAnimation), 0);
    PlayIf(g, movie, RecordsWord(screen, kRecordsOpenOnce), 1);
    PlayLoopIf(g, movie, RecordsWord(screen, kRecordsOpenLoopA));
    PlayLoopIf(g, movie, RecordsWord(screen, kRecordsOpenLoopB));
    PlayIf(g, movie, RecordsWord(screen, kRecordsOpenSecond), 1);
    const int32_t restart = RecordsWord(screen, kRecordsOpenRestart);
    if (restart >= 0 && UiMovieIsNamedActive(movie, restart) == 0) {  // UiMovie::IsNamedActive
      PlayLooped(g, movie, RecordsWord(screen, kRecordsOpenRestart));
    }
    g.CallVirtual(screen, NodeScreenSlots::kShowMarks, CourseMenu(screen)->unknown_4[0]);
    ScreenFadesFadeIn(kRecordsFadeInPasses, 0, 0, 0, 0);
    g.CallVirtual(screen, NodeScreenSlots::kSetScrollText);
    screen->pages.unknown_24 = 1;
  }
  bool done = RunAnimations(g, movie) == 0;
  if (RecordsWord(screen, kRecordsOpenAnimation) < 0 && RecordsWord(screen, kRecordsOpenOnce) < 0) {
    done = true;
  }
  if (done) {
    for (int i = 0; i < 4; i++) {
      PlayLoopIf(g, movie, RecordsWord(screen, kRecordsShownLoops + i));
    }
    NodeScreenShowSelection(g, screen);
    PairedNodeTableRefresh(g, &screen->nodes);
  }
  return done ? 1 : 0;
}

// Step1: the leaving animation (its started word is left 0), then
// everything finished and a fade out.
uint32_t NodeScreenLeavingStep(Guest& g, NodeScreen* screen) {
  UiMovie* movie = RecordsMovie(screen);
  if (screen->pages.unknown_24 == 0) {
    PlayIf(g, movie, RecordsWord(screen, kRecordsLeaveAnimation), 0);
  }
  bool done = RunAnimations(g, movie) == 0;
  if (RecordsWord(screen, kRecordsLeaveAnimation) < 0) {
    done = true;
  }
  if (done) {
    UiMovieFinishAll(g, movie);
    ScreenFadesFadeOut(kRecordsFadeOutPasses, 0, 0, 0, 0);
  }
  return done ? 1 : 0;
}

// Step2: the course moved: its looping animation moved over, the node table,
// texts and marks; the move's animation (or the cursor's row) and the
// scroll's.
uint32_t NodeScreenMoveStep(Guest& g, NodeScreen* screen) {
  UiMovie* movie = RecordsMovie(screen);
  MenuList* courses = CourseMenu(screen);
  const int32_t selection = int32_t(courses->selection);
  const int32_t previous = int32_t(courses->previous_selection);
  const uint32_t cursor_rows = courses->unknown_32;  // Nonzero: the cursor moves, not the animations.
  const int32_t moved = selection - previous;
  const int32_t scrolled = int32_t(courses->unknown_4[0] - courses->unknown_4[1]);
  UiMovieFinishNamed(g, movie, RecordsWord(screen, kRecordsCourseLoops + previous));
  UiMovieMoveNamedAnimation(movie, RecordsWord(screen, kRecordsCourseLoops + previous), false);
  UiMovieFinishNamed(g, movie, RecordsWord(screen, kRecordsCourseLoops + selection));
  UiMovieMoveNamedAnimation(movie, RecordsWord(screen, kRecordsCourseLoops + selection), false);
  UiMovieFinishNamed(g, movie, RecordsWord(screen, kRecordsMoveUp));
  UiMovieFinishNamed(g, movie, RecordsWord(screen, kRecordsMoveDown));
  PairedNodeTableRefresh(g, &screen->nodes);
  g.CallVirtual(screen, NodeScreenSlots::kSetItemTexts, CourseMenu(screen)->unknown_4[0]);
  PlayLooped(g, movie, RecordsWord(screen, kRecordsCourseLoops + selection));
  if (cursor_rows == 0) {
    if (moved > 0) {
      PlayNamed(g, movie, RecordsWord(screen, kRecordsMoveDown), 1);
    } else if (moved < 0) {
      PlayNamed(g, movie, RecordsWord(screen, kRecordsMoveUp), 1);
    }
  } else {
    MovieNode* parent = UiMovieFindNode(movie, -1, RecordsWord(screen, kRecordsCursorParent));
    MarkChild(parent, RecordsWord(screen, kRecordsCursorChild))->y = float(selection * kCursorStep);
  }
  if (scrolled != 0) {
    UiMovieFinishNamed(g, movie, RecordsWord(screen, kRecordsScrollDown));
    UiMovieFinishNamed(g, movie, RecordsWord(screen, kRecordsScrollUp));
    PlayNamed(g, movie, RecordsWord(screen, scrolled < 0 ? kRecordsScrollUp : kRecordsScrollDown), 1);
  }
  g.CallVirtual(screen, NodeScreenSlots::kShowMarks, CourseMenu(screen)->unknown_4[0]);
  RunAnimations(g, movie);
  return 1;
}

void NodeScreenDestroy(Guest& g, NodeScreen* screen) {
  screen->nodes.table.vtable = kNodeScreenVtable;
  game::ReleaseMenuList(g, TrafficMenu(screen));  // MenuList::Release
  game::ReleaseMenuList(g, CourseMenu(screen));
  screen->nodes.table.vtable = kNodeBaseVtable;
}

// Type6NodeScreen's.

void DestroyType6NodeScreen(Guest& g, NodeScreen* screen) {
  screen->nodes.table.vtable = kType6NodeScreenVtable;
  NodeScreenDestroy(g, screen);
}

// Type6NodeScreen::SetUpMenus: the course list (8, 6 shown) and the toggle
// (on item 1), then the first course's texts, record set and records.
void Type6NodeScreenSetUpMenus(Guest& g, NodeScreen* screen) {
  guest::StackFrame frame(g.ctx, 144);  // The original's: LoadItem's record sits where its does.
  InitMenu(g, frame, CourseMenu(screen), 8, 6, kUpDown);
  MenuList* toggle = TrafficMenu(screen);
  InitMenu(g, frame, toggle, 2, 2, kLeftRight);
  SelectMenu(g, toggle, 1);
  g.CallVirtual(screen, NodeScreenSlots::kSetItemTexts, 0u);
  NodeScreenLoadItem(g, screen);
  const uint32_t traffic = TrafficMenu(screen)->selection;
  NodeScreenShowRecords(g, screen, NodeScreenCourse(screen), traffic);
}

}  // namespace game

namespace {

using game::NodeScreen;
using game::NodeScreenSlots;

// NodeScreen's page and step tables.
constexpr uint32_t kRecordsPages = 0x8280F080;
constexpr uint32_t kRecordsPagesGuard = 0x8280F0B0;
constexpr uint32_t kRecordsSteps = 0x8280F0B4;
constexpr uint32_t kRecordsStepsGuard = 0x8280F0CC;

// Type6NodeScreen's UI movie asset, its course strings (from the list's
// first item, shared with the type 6 list screen) and course record sets.
constexpr uint32_t kType6NodeAsset = 22565;
constexpr uint32_t kType6CourseStrings = 0x8262665C;
constexpr uint32_t kType6CourseRecordSets = 0x82626680;
constexpr uint32_t kType6CourseCount = 8;
constexpr uint32_t kType6RecordsMovie = 15;
constexpr uint32_t kType6RecordsBack = 6;  // The message Back queues.

}  // namespace

// NodeScreen::LoadItem
extern "C" GUEST_FUNC(sub_822569C8) {
  SBX_TYPE67_FALLBACK(sub_822569C8)
  game::NodeScreenLoadItem(g, At<NodeScreen>(ctx.r3.u32));
}

// NodeScreen::OpenMovie
extern "C" GUEST_FUNC(sub_82256A48) {
  SBX_TYPE67_FALLBACK(sub_82256A48)
  NodeScreen* screen = At<NodeScreen>(ctx.r3.u32);
  screen->movie_loaded = 0;
  g.CallVirtual(screen, NodeScreenSlots::kOpenMovie);
}

// NodeScreen::Page4 and Page5: the fade waited for, then Back and the wait.
extern "C" GUEST_FUNC(sub_82256A60) {
  SBX_TYPE67_FALLBACK(sub_82256A60)
  game::NodeScreenFadePage(At<NodeScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82256CA0) {
  SBX_TYPE67_FALLBACK(sub_82256CA0)
  NodeScreen* screen = At<NodeScreen>(ctx.r3.u32);
  g.CallVirtual(screen, NodeScreenSlots::kBack, ctx.r4.u32);  // The draw's messages.
  screen->machine.state = kWaitState;
}

// NodeScreen::Init: movie 15, the courses page, no step; the screen's set-up
// and machine.
void game::InitNodeScreen(Guest& g, NodeScreen* screen) {
  screen->unknown_10100 = kType6RecordsMovie;
  screen->nodes.table.movie = kType6RecordsMovie;
  game::ScreenPages& pages = screen->pages;
  pages.next = game::kCoursesPage;
  pages.page = game::kCoursesPage;
  pages.unknown_8 = game::kCoursesPage;
  pages.unknown_20 = -1;
  pages.pending = game::kNoPage;
  pages.unknown_24 = 0;
  g.CallVirtual(screen, NodeScreenSlots::kSetUp);
  g.CallVirtual(screen, NodeScreenSlots::kInitMachine);
  screen->machine.state = kStartState;
}

extern "C" GUEST_FUNC(sub_82256AA0) {
  SBX_TYPE67_FALLBACK(sub_82256AA0)
  game::InitNodeScreen(g, At<NodeScreen>(ctx.r3.u32));
}

// NodeScreen::OnEnter
extern "C" GUEST_FUNC(sub_82256B28) {
  SBX_TYPE67_FALLBACK(sub_82256B28)
  NodeScreen* screen = At<NodeScreen>(ctx.r3.u32);
  screen->movie_loaded = 0;
  g.CallVirtual(screen, NodeScreenSlots::kOnEnter);
  screen->machine.state = screen->opens_at_start != 0 ? kOpenState : kWaitState;
}

// NodeScreen::WaitForMovie
extern "C" GUEST_FUNC(sub_82256B80) {
  SBX_TYPE67_FALLBACK(sub_82256B80)
  NodeScreen* screen = At<NodeScreen>(ctx.r3.u32);
  const uint32_t messages = ctx.r4.u32;
  if (screen->movie_loaded == 0) {
    screen->movie_loaded = g.CallVirtual(screen, NodeScreenSlots::kIsLoaded);
  }
  if (screen->movie_loaded != 0) {
    screen->machine.state = screen->opens_at_start != 0 ? kWaitState : kShowState;
  }
  g.CallVirtual(screen, NodeScreenSlots::kOnLoaded, messages);
}

// NodeScreen::OnLeft, Leave and Open.
extern "C" GUEST_FUNC(sub_82256C10) {
  SBX_TYPE67_FALLBACK(sub_82256C10)
  NodeScreen* screen = At<NodeScreen>(ctx.r3.u32);
  g.CallVirtual(screen, NodeScreenSlots::kOnLeft);
  screen->machine.state = kDoneState;
}

extern "C" GUEST_FUNC(sub_82256C50) {
  SBX_TYPE67_FALLBACK(sub_82256C50)
  NodeScreen* screen = At<NodeScreen>(ctx.r3.u32);
  g.CallVirtual(screen, NodeScreenSlots::kRelease);
  screen->machine.state = kLeavingState;
}

extern "C" GUEST_FUNC(sub_82256C90) {
  SBX_TYPE67_FALLBACK(sub_82256C90)
  At<NodeScreen>(ctx.r3.u32)->machine.state = kShowState;
}

// NodeScreen::SetArrows
extern "C" GUEST_FUNC(sub_82256CE0) {
  SBX_TYPE67_FALLBACK(sub_82256CE0)
  game::NodeScreenSetArrow(At<NodeScreen>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32 != 0);
}

// NodeScreen::ShowRecords: r4 the course, r5 the toggle (traffic).
extern "C" GUEST_FUNC(sub_82256D88) {
  SBX_TYPE67_FALLBACK(sub_82256D88)
  game::NodeScreenShowRecords(g, At<NodeScreen>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// NodeScreen::Step0, Step1 and Step2.
extern "C" GUEST_FUNC(sub_82257838) {
  SBX_TYPE67_FALLBACK(sub_82257838)
  ctx.r3.u64 = game::NodeScreenOpeningStep(g, At<NodeScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82256FF8) {
  SBX_TYPE67_FALLBACK(sub_82256FF8)
  ctx.r3.u64 = game::NodeScreenLeavingStep(g, At<NodeScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822570C8) {
  SBX_TYPE67_FALLBACK(sub_822570C8)
  ctx.r3.u64 = game::NodeScreenMoveStep(g, At<NodeScreen>(ctx.r3.u32));
}

// NodeScreen::~NodeScreen and its deleting destructor.
extern "C" GUEST_FUNC(sub_822572C0) {
  SBX_TYPE67_FALLBACK(sub_822572C0)
  game::NodeScreenDestroy(g, At<NodeScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82257AE0) {
  SBX_TYPE67_FALLBACK(sub_82257AE0)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  game::NodeScreenDestroy(g, At<NodeScreen>(self));
  DeleteIf(g, self, flags);
  ctx.r3.u64 = self;
}

// NodeScreen::ItemInfo: no record set (all -1).
extern "C" GUEST_FUNC(sub_82257310) {
  SBX_TYPE67_FALLBACK(sub_82257310)
  u32_be* record = At<u32_be>(ctx.r5.u32);
  for (int i = 0; i < 4; i++) {
    record[i] = 0xFFFFFFFFu;
  }
}

// NodeScreen::Refresh, ShowSelection, OnToggleMoved and Show.
extern "C" GUEST_FUNC(sub_82257328) {
  SBX_TYPE67_FALLBACK(sub_82257328)
  game::NodeScreenRefresh(g, At<NodeScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822573F0) {
  SBX_TYPE67_FALLBACK(sub_822573F0)
  game::NodeScreenShowSelection(g, At<NodeScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822574E8) {
  SBX_TYPE67_FALLBACK(sub_822574E8)
  game::NodeScreenOnToggleMoved(g, At<NodeScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82257618) {
  SBX_TYPE67_FALLBACK(sub_82257618)
  game::NodeScreenShow(g, At<NodeScreen>(ctx.r3.u32), ctx.r4.u32);
}

// NodeScreen::Page2
extern "C" GUEST_FUNC(sub_822576F8) {
  SBX_TYPE67_FALLBACK(sub_822576F8)
  game::NodeScreenCoursesPage(g, At<NodeScreen>(ctx.r3.u32));
}

// NodeScreen::Draw: the page from its table (r4, the messages, passed on).
extern "C" GUEST_FUNC(sub_82257B30) {
  SBX_TYPE67_FALLBACK(sub_82257B30)
  NodeScreen* screen = At<NodeScreen>(ctx.r3.u32);
  guest::StackFrame frame(g.ctx, 160);  // The original's (its pages' records sit below it).
  constexpr uint32_t kEmpty = game::Transition::kDoNothing;
  const uint32_t table = game::MemberTable(kRecordsPages, kRecordsPagesGuard,
                                           {kEmpty, kEmpty, 0x822576F8, kEmpty, 0x82256A60, 0x82256CA0});
  const int32_t page = screen->pages.page;
  if (page != game::kNoPage) {
    game::CallMember(g, table, page, screen);
  }
}

// NodeScreen::Update: the running step to its end, else the movie run.
extern "C" GUEST_FUNC(sub_82257C38) {
  SBX_TYPE67_FALLBACK(sub_82257C38)
  NodeScreen* screen = At<NodeScreen>(ctx.r3.u32);
  const int32_t step = screen->pages.pending;
  if (int32_t(screen->unknown_10100) < 0) {
    return;
  }
  game::UiMovie* movie = game::RecordsMovie(screen);
  guest::StackFrame frame(g.ctx, 144);  // The original's.
  if (step == game::kNoPage) {
    game::RunAnimations(g, movie);
    return;
  }
  const uint32_t table = game::MemberTable(kRecordsSteps, kRecordsStepsGuard, {0x82257838, 0x82256FF8, 0x822570C8});
  if (game::CallMember(g, table, step, screen) != 0) {
    game::FinishTransition(&screen->pages);
  }
}

// --- Type6NodeScreen ---

extern "C" GUEST_FUNC(sub_82235300) {
  SBX_TYPE67_FALLBACK(sub_82235300)
  game::DestroyType6NodeScreen(g, At<NodeScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822354A8) {
  SBX_TYPE67_FALLBACK(sub_822354A8)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  game::DestroyType6NodeScreen(g, At<NodeScreen>(self));
  DeleteIf(g, self, flags);
  ctx.r3.u64 = self;
}

// Type6NodeScreen::OpenMovie
extern "C" GUEST_FUNC(sub_82235310) {
  SBX_TYPE67_FALLBACK(sub_82235310)
  ctx.r3.u64 = game::UiMoviesOpen(g, At<NodeScreen>(ctx.r3.u32)->unknown_10100, kType6NodeAsset);
}

// Type6NodeScreen::Release: the movie and the menus.
extern "C" GUEST_FUNC(sub_82235320) {
  SBX_TYPE67_FALLBACK(sub_82235320)
  NodeScreen* screen = At<NodeScreen>(ctx.r3.u32);
  game::UiMoviesDelete(g, screen->unknown_10100);
  game::ReleaseMenuList(g, game::CourseMenu(screen));  // MenuList::Release
  game::ReleaseMenuList(g, game::TrafficMenu(screen));
}

// Type6NodeScreen::SetUpMenus
extern "C" GUEST_FUNC(sub_82235360) {
  SBX_TYPE67_FALLBACK(sub_82235360)
  game::Type6NodeScreenSetUpMenus(g, At<NodeScreen>(ctx.r3.u32));
}

// Type6NodeScreen::IsLoaded
extern "C" GUEST_FUNC(sub_82235438) {
  SBX_TYPE67_FALLBACK(sub_82235438)
  ctx.r3.u64 = game::UiMoviesIsLoaded(At<NodeScreen>(ctx.r3.u32)->unknown_10100) ? 1 : 0;
}

// Type6NodeScreen::ItemInfo (also the type 6 list screen's): the course's
// record set from the .data table (none written past the eighth). An added
// race's row (the list's rows after the 8) shows no map nodes (-1).
extern "C" GUEST_FUNC(sub_82235468) {
  SBX_TYPE67_FALLBACK(sub_82235468)
  const uint32_t course = ctx.r4.u32;
  if (course >= kType6CourseCount) {
    if (game::courses::AddedRaceAt(course) >= 0) {
      u32_be* record = At<u32_be>(ctx.r5.u32);
      record[0] = uint32_t(-1);
      record[1] = uint32_t(-1);
      record[2] = uint32_t(-1);
      record[3] = 0;
    }
    return;
  }
  const u32_be* from = guest::Element<u32_be>(kType6CourseRecordSets, course * 4);
  u32_be* record = At<u32_be>(ctx.r5.u32);
  for (int i = 0; i < 4; i++) {
    record[i] = from[i];
  }
}

// Type6NodeScreen::SetText: seven courses' strings from `first` on.
extern "C" GUEST_FUNC(sub_82235500) {
  SBX_TYPE67_FALLBACK(sub_82235500)
  game::UiMovie* movie = game::RecordsMovie(At<NodeScreen>(ctx.r3.u32));
  const uint32_t strings = guest::AddressOf(guest::Element<u32_be>(kType6CourseStrings, ctx.r4.u32));
  for (uint32_t i = 0; i < 7; i++) {
    game::SetSceneText(g, movie, 5, 5 + i, *guest::Element<u32_be>(strings, i));
  }
}

// Type6NodeScreen::Back
extern "C" GUEST_FUNC(sub_82235570) {
  SBX_TYPE67_FALLBACK(sub_82235570)
  game::QueueMessage(At<game::MessageDispatcher>(ctx.r4.u32), kType6RecordsBack);
}

// Type6NodeScreen::SetIcons: icons 4 and 5 to entries 0 and 1, the rest
// hidden (scene 2 of movie 15).
extern "C" GUEST_FUNC(sub_822355C0) {
  SBX_TYPE67_FALLBACK(sub_822355C0)
  game::UiMovie* movie = game::FindMovie(kType6RecordsMovie);
  game::SetNodeTexture(g, movie, 2, 4, 0);
  game::SetNodeTexture(g, movie, 2, 5, 1);
  for (int32_t node : {6, 7, 8, 9, 13, 14}) {
    game::HideNode(g, movie, 2, node);
  }
}

// Type6NodeScreen::SetScrollText: string 935 scrolling on scene 1's text 0.
extern "C" GUEST_FUNC(sub_82235688) {
  SBX_TYPE67_FALLBACK(sub_82235688)
  game::UiMovie* movie = game::FindMovie(kType6RecordsMovie);
  UiMovieRestartTextScroll(g, movie, 1, 0);  // UiMovie::RestartScroll
  game::SetSceneText(g, movie, 1, 0, 935);
  UiMovieScrollText(g, movie, 1, 0, 1);
}

// Type6NodeScreen::ShowMarks: node 13 when `marks` is set, node 14 unless
// it's 2.
extern "C" GUEST_FUNC(sub_82235700) {
  SBX_TYPE67_FALLBACK(sub_82235700)
  const uint32_t marks = ctx.r4.u32;
  ShowMarkNodes(game::FindMovie(kType6RecordsMovie), 13, marks != 0, marks + 6 - 8 != 0);
}

// ---- SetUpRace: the race the list screens picked (slot 7).

namespace {

using game::Car;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;
using game::MenuList;
using game::RaceData;

constexpr uint32_t kRaceSetState = 10;
constexpr uint32_t kRaceRoute = 48;
constexpr uint32_t kAddRacerDistance = 0x82000A24;  // 0.0
constexpr uint32_t kListPartPickSlot = 5;  // ListPartBase: the part's pick.
constexpr int32_t kStageBuilt = -1;

RaceData* Race() { return At<RaceData>(*At<u32_be>(game::kRaceDataPointer)); }

MenuList* MenuAt(uint8_t* bytes) { return At<MenuList>(AddressOf(bytes)); }

// The menu's entry: its first shown plus the selection.
uint32_t MenuEntry(const MenuList* menu) { return menu->unknown_4[0] + menu->selection; }

// The player's racer from the mode's car (its model, then its bytes), with
// the list part's pick, built on the original's frame at `record`.
void AddPlayerRacer(Guest& g, uint32_t record, uint32_t car_address, uint32_t pick) {
  Car* car = At<Car>(record);
  game::race_setup::InitRecord(g, At<game::RacerRecord>(record));  // RacerRecord::Init
  game::race_setup::SetModel(g, car, At<game::Car>(car_address)->car_id);
  car->unknown_3892 = pick;
  renderer::Memcpy(g, record, car_address, 1880u);  // memcpy: a SavedCar's car bytes
  game::RefreshCar(g, *car);
  game::race_setup::RaceAddRacer(g, At<game::Car>(record), 0u, float(*At<guest::f32_be>(kAddRacerDistance)), 0u);  // Race::AddRacer
  game::race_setup::StagesAddRacer(&Race()->stages, 0, 2, kStageBuilt);
}

// Type6ListScreen::SetUpRace: a race on the picked course's route (48
// stages), its kind from the third menu or the first, the player's racer.
void SetUpType6Race(Guest& g, game::Type6ListScreen* screen) {
  guest::StackFrame frame(g.ctx, 4080);
  game::NodeListScreen* list = &screen->base;
  game::race_setup::ResetRaceData(g);  // RaceData::ResetGlobal
  game::race_setup::ClearStages(g, &Race()->stages);
  game::RaceDataSetCourseVariant(int32_t(MenuAt(list->unknown_10144)->selection));
  Race()->play_mode = 2;
  Race()->race_mode = 4;
  const uint32_t entry = MenuEntry(MenuAt(list->unknown_10216));
  // Entries past 7 are the added races (the list's rows after the 8); past
  // those, the frame's word (the original's switch default). The debug time
  // attack course, when set, in place of the picked one.
  const int32_t added = game::courses::AddedRaceAt(entry);
  const uint32_t picked = entry <= 7 ? entry : added >= 0 ? uint32_t(added) : uint32_t(*At<u32_be>(frame.Local(80)));
  const uint32_t route = uint32_t(game::courses::TimeAttackCourse(int32_t(picked)));
  game::race_setup::StagesSetRoute(g, &Race()->stages, route, kRaceRoute, -1);  // Stages::SetRoute
  game::race_setup::RaceSetRoute(g, route, kRaceRoute);  // Race::SetRoute
  if (MenuAt(list->unknown_10288)->selection == 0) {
    const uint32_t kind = MenuAt(list->unknown_10144)->selection;
    game::RaceDataSetWord59618(kind == 1 ? 2u : kind == 2 ? 1u : 3u);
  }
  const uint32_t pick = g.CallVirtual(At<u32_be>(list->screen.unknown_9676), kListPartPickSlot);
  AddPlayerRacer(g, frame.Local(96), game::kType6Car, pick);
  game::SaveDataOf(0)->options.unknown_0[5] = pick;
  game::race_setup::AddStage(1u);  // Race::AddStage
  game::race_setup::PlaceRacers(g);      // Race::PlaceRacers
  list->screen.machine.state = kRaceSetState;
}

// Type7ListScreen::SetUpRace: the route from the first menu's entry (some
// entries by the second menu's selection), the player's racer.
void SetUpType7Race(Guest& g, game::ColorListScreen* screen) {
  guest::StackFrame frame(g.ctx, 4064);
  game::race_setup::ResetRaceData(g);  // RaceData::ResetGlobal
  game::race_setup::ClearStages(g, &Race()->stages);
  game::RaceDataSetCourseVariant(int32_t(screen->colors.selection));
  game::courses::LatchCourseMap();  // the debug course map, for this free run
  Race()->play_mode = 3;
  Race()->race_mode = 6;
  const uint32_t entry = MenuEntry(&screen->items);
  const auto selected = [&] { return uint32_t(screen->list.selection); };
  uint32_t route = 0;
  switch (entry) {
    case 0: route = selected(); break;
    case 1: route = selected() + 2; break;
    case 2: route = selected() + 4; break;
    case 3: route = 6; break;
    case 4: route = 7; break;
    case 5: route = selected() + 8; break;
    case 6: route = selected() + 10; break;
    default:
      if (entry <= 14) {
        route = entry + 5;  // 7 to 14: routes 12 to 19.
      }
      break;
  }
  game::race_setup::RaceSetRoute(g, 0u, route);  // Race::SetRoute
  game::RaceDataSetWord59618(screen->toggle.selection == 0 ? 4u : 0u);
  game::RaceDataSetWord5961C(0u);
  const uint32_t pick = g.CallVirtual(At<u32_be>(screen->base.unknown_9676), kListPartPickSlot);
  AddPlayerRacer(g, frame.Local(80), game::kType7Car, pick);
  game::SaveDataOf(0)->options.unknown_0[5] = pick;
  game::race_setup::AddStage(4u);  // Race::AddStage
  game::race_setup::PlaceRacers(g);      // Race::PlaceRacers
  screen->base.machine.state = kRaceSetState;
}

}  // namespace

extern "C" GUEST_FUNC(sub_82231170) {
  SBX_TYPE67_FALLBACK(sub_82231170)
  SetUpType6Race(g, At<game::Type6ListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82240B58) {
  SBX_TYPE67_FALLBACK(sub_82240B58)
  SetUpType7Race(g, At<game::ColorListScreen>(ctx.r3.u32));
}

// Empty functions (a lone return; nothing in the image refers to them).
extern "C" GUEST_FUNC(sub_82240B04) {
  SBX_TYPE67_FALLBACK(sub_82240B04)
  (void)g;
}
