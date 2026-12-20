// The type 8 list screens' parts: under the list, each
// player's block of settings (the list screen's player block, the color list
// screen's color block), run as a list part's inner object with its own page
// and step tables.

#include "game/memory.h"
#include "game/race_screens.h"
#include "game/save_data.h"
#include "game/screen_constructors.h"
#include "game/type8_mode.h"

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/mode_tick.h"
#include "game/race_screens.h"
#include "game/type67_screens.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/xact.h"

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;


// The inner parts' tables in .data (writable): the list part's steps 0 and 1
// and pages 0 to 2, the color part's the same; each player's menu controller.
constexpr uint32_t kListSteps = 0x826279C0;
constexpr uint32_t kListPages = 0x826279C8;
constexpr uint32_t kColorSteps = 0x82627998;
constexpr uint32_t kColorPages = 0x826279A0;
constexpr uint32_t kPlayerControllers = 0x826279B8;

// The players' block words (read-only tables, a word or two a player).
constexpr uint32_t kPlayerScenes = 0x82011138;
constexpr uint32_t kPlayerItemAnimations = 0x82011110;  // Two tables, a word a player each.
constexpr uint32_t kPlayerOtherItemAnimations = 0x82011118;
constexpr uint32_t kPlayerReadyAnimations = 0x820110E0;    // Two words a player.
constexpr uint32_t kPlayerOpeningAnimations = 0x820110F0;  // Two words a player.
constexpr uint32_t kPlayerSettingAnimations = 0x82011120;  // Two words a player.
constexpr uint32_t kPlayerReadyLoops = 0x82011130;
constexpr uint32_t kPlayerShownLoops = 0x82011100;
constexpr uint32_t kPlayerOtherShownLoops = 0x82011108;

constexpr uint32_t kColorScenes = 0x82011080;
constexpr uint32_t kColorItemAnimations = 0x82011048;  // Three tables, a word a player each.
constexpr uint32_t kColorReadyAnimations = 0x82010FF8;    // Three words a player.
constexpr uint32_t kColorOpeningAnimations = 0x82011010;  // Three words a player.
constexpr uint32_t kColorSideAnimations = 0x82011060;     // Two words a player.
constexpr uint32_t kColorNumberLoops = 0x82011070;
constexpr uint32_t kColorReadyLoops = 0x82011078;
constexpr uint32_t kColorShownLoopsA = 0x82011028;  // Two words a player.
constexpr uint32_t kColorShownLoopsB = 0x82011038;  // Two words a player.
constexpr uint32_t kSwatchAlpha = 0x82000A24;       // A float (0).

// The inner parts' pages and steps.
constexpr int32_t kPickPage = 0;
constexpr int32_t kYesPage = 1;
constexpr int32_t kBackPage = 2;
constexpr int32_t kOpenStep = 0;
constexpr int32_t kCloseStep = 1;

// Named animations of the part's movie.
constexpr int32_t kListOpenAnimation = 47;
constexpr int32_t kColorOpenAnimation = 46;
constexpr int32_t kCloseAnimation = 48;

// Strings.
constexpr uint32_t kTitleString = 11;
constexpr uint32_t kNumberTitleString = 12;
constexpr uint32_t kNumberString = 8;  // With the number (the selection + 1).

constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundCancel = 2;  // Player 1's is 3.
constexpr uint32_t kSoundMove = 4;

constexpr uint32_t kUpDown[4] = {kMenuDown, kMenuUp, kMenuLeft, kMenuRight};
constexpr uint32_t kLeftRight[4] = {kMenuRight, kMenuLeft, kMenuDown, kMenuUp};

// MenuList::Init with the accept and cancel actions, inside the caller's frame.
void InitMenu(Guest& g, const guest::StackFrame& frame, MenuList* menu, uint32_t count,
              const uint32_t (&actions)[4]) {
  InitMenuList(g, menu, count, count, 1u,
               {actions[0], actions[1], actions[2], actions[3], uint32_t(kMenuAccept),
                uint32_t(kMenuCancel)});  // MenuList::Init
}

void SelectItem(Guest& g, MenuList* menu, uint32_t item) {
  game::MenuListSetSelection(menu, item);  // MenuList::SetSelection
}
uint32_t Selection(Guest& g, MenuList* menu) {
  return game::MenuListSelection(menu);  // MenuList::Selection
}
uint32_t PreviousSelection(Guest& g, MenuList* menu) {
  return MenuListPreviousSelection(menu);  // MenuList::PreviousSelection
}
void UpdateMenu(Guest& g, MenuList* menu) { game::MenuListUpdate(g, menu); }
bool Accepted(Guest& g, MenuList* menu) { return game::MenuListAccepted(g, menu); }
bool Cancelled(Guest& g, MenuList* menu) { return game::MenuListCancelled(g, menu); }
void ReleaseMenu(Guest& g, MenuList* menu) { game::ReleaseMenuList(g, menu); }

uint32_t RunAnimations(Guest& g, UiMovie* movie) {
  return UiMovieRun(g, movie, 0u);
}
void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string) {
  UiMovieSetNodeText(g, movie, node, string);
}

// A named animation finished, then played and looped.
void Restart(Guest& g, UiMovie* movie, int32_t named) {
  UiMovieFinishNamed(g, movie, named);
  PlayNamed(g, movie, named, 1);
  LoopNamed(movie, named);
}

MovieNode* ChildOf(MovieNode* node, int32_t child) {
  return Child(At<MovieGroup>(AddressOf(node)), uint32_t(child));
}
MoviePicture* PictureOf(MovieNode* node) { return At<MoviePicture>(AddressOf(node)); }

// A block word picked by a menu's selection (no bounds check, as the original).
int32_t WordAt(const i32_be* words, uint32_t index) {
  return *Element<i32_be>(AddressOf(words), index);
}

using game::memory::DeleteIfFlagged;

// ---- Both inner parts (the list part's and the color part's).

// ListPartInner::Open's pages: no page, the opening step, then the pick.
void Type8InnerOpenPages(ScreenPages* pages) {
  pages->page = kNoPage;
  pages->next = kPickPage;
  pages->unknown_8 = 0;
  pages->pending = kOpenStep;
  pages->pending_after = kNoPage;
  pages->unknown_20 = -1;
  pages->unknown_24 = 0;
}

// Page1: yes once the screen fades are done.
uint32_t Type8InnerYesPage(Type8PartInnerBase* inner) {
  const ScreenFades& fades = TheScreenFades();
  if ((fades.out_count[0] | fades.in_count[0]) != 0) {
    return 0;
  }
  inner->yes = 1;
  inner->back = 0;
  return 1;
}

// Page2: back once the closing animation has ended.
uint32_t Type8InnerBackPage(Guest& g, Type8PartInnerBase* inner, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  if (UiMovieIsNamedActive(movie, uint32_t(kCloseAnimation)) != 0) {  // UiMovie::IsNamedActive
    return 0;
  }
  inner->yes = 0;
  inner->back = 1;
  return 1;
}

// Step1: the closing animation, then everything finished.
uint32_t Type8InnerCloseStep(Guest& g, Type8PartInnerBase* inner, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  if (inner->pages.unknown_24 == 0) {
    PlayNamed(g, movie, kCloseAnimation);
    inner->pages.unknown_24 = 1;
  }
  const bool done = RunAnimations(g, movie) == 0;
  if (done) {
    FinishMovie(g, movie);
  }
  return done ? 1 : 0;
}

// Input: the running step from `steps` (then the page or step after it);
// with none, the movie run. Answers the step's or the run's.
uint32_t Type8InnerInput(Guest& g, Type8PartInnerBase* inner, uint32_t steps, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  const int32_t step = inner->pages.pending;
  if (step == kNoPage) {
    return RunAnimations(g, movie);
  }
  const uint32_t done = g.CallAddress(*Element<u32_be>(steps, uint32_t(step)), inner, movie_id);
  if (done != 0) {
    FinishTransition(&inner->pages);
  }
  return done;
}

// Pick: the page from `pages` (0 while a step runs); r4 and r5 passed on.
uint32_t Type8InnerPick(Guest& g, Type8PartInnerBase* inner, uint32_t pages, uint32_t movie_id,
                        uint32_t argument) {
  const int32_t page = inner->pages.page;
  if (page == kNoPage) {
    return 0;
  }
  return g.CallAddress(*Element<u32_be>(pages, uint32_t(page)), inner, movie_id, argument);
}

// Page0's end, once both blocks have answered: both ready shows the yes page
// and fades out; player 0's cancel closes to the back page.
void Type8InnerAfterBlocks(Type8PartInnerBase* inner, bool both_ready, bool cancelled) {
  if (both_ready) {
    ShowPage(&inner->pages, kYesPage);
    ScreenFadesFadeOut(kType8FadeOutPasses, 0, 0, 0, 0);
  } else if (cancelled) {
    StartTransition(&inner->pages, kCloseStep, kNoPage, kBackPage);
  }
}

// ---- The list part's player block.

// Type8PlayerBlock::Type8PlayerBlock: the player's scene and animations from
// the tables.
void ConstructPlayerBlock(Type8PlayerBlock* block, uint32_t player) {
  block->menu.enabled = 0;
  block->menu.unknown_60 = 0;
  block->setting.enabled = 0;
  block->setting.unknown_60 = 0;
  block->player = player;
  block->cancelled = 0;
  block->scene = *Element<i32_be>(kPlayerScenes, player);
  block->node = 5;
  block->unknown_164 = 7;
  block->item_animations[0] = *Element<i32_be>(kPlayerItemAnimations, player);
  block->item_animations[1] = *Element<i32_be>(kPlayerOtherItemAnimations, player);
  block->unknown_188 = *Element<i32_be>(kPlayerReadyAnimations, player * 2);
  block->ready_animation = *Element<i32_be>(kPlayerReadyAnimations, player * 2 + 1);
  for (uint32_t i = 0; i < 2; i++) {
    block->opening_animations[i] = *Element<i32_be>(kPlayerOpeningAnimations, player * 2 + i);
    block->setting_animations[i] = *Element<i32_be>(kPlayerSettingAnimations, player * 2 + i);
  }
  block->title_child = 6;
  block->label_children[0] = 10;
  block->label_children[1] = 11;
  block->ready_loop = *Element<i32_be>(kPlayerReadyLoops, player);
  block->shown_loops[0] = *Element<i32_be>(kPlayerShownLoops, player);
  block->shown_loops[1] = *Element<i32_be>(kPlayerOtherShownLoops, player);
  block->cursor_children[0] = 8;
  block->cursor_children[1] = 9;
}

// SetUp: the two menus (the setting on its first item), the title and labels.
void PlayerBlockSetUp(Guest& g, Type8PlayerBlock* block, uint32_t movie_id) {
  guest::StackFrame frame(g.ctx, 160);
  const uint32_t controller = *Element<u32_be>(kPlayerControllers, block->player);
  InitMenu(g, frame, &block->menu, 2, kUpDown);
  block->menu.unknown_60 = controller;
  InitMenu(g, frame, &block->setting, 2, kLeftRight);
  block->setting.unknown_60 = controller;
  UiMovie* movie = FindMovie(movie_id);
  SetSceneText(g, movie, block->scene, uint32_t(block->title_child), kTitleString);
  MovieNode* node = UiMovieFindNode(movie, block->scene, block->node);
  SetNodeText(g, movie, ChildOf(node, block->label_children[0]), 0);
  SetNodeText(g, movie, ChildOf(node, block->label_children[1]), 1);
  movie->cursor = 1;
  block->ready = 0;
  block->cancelled = 0;
}

void PlayerBlockPlayOpening(Guest& g, Type8PlayerBlock* block, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  PlayNamed(g, movie, block->opening_animations[0], 1);
  PlayNamed(g, movie, block->opening_animations[1], 1);
  PlayNamed(g, movie, block->setting_animations[0], 1);
}

void PlayerBlockPlayReady(Guest& g, Type8PlayerBlock* block, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  UiMovieFinishNamed(g, movie, block->ready_loop);
  UiMovieFinishNamed(g, movie, block->opening_animations[1]);
  UiMovieFinishNamed(g, movie, block->ready_animation);
  PlayNamed(g, movie, block->ready_animation, 1);
}

// The setting's cursor: picture `selection` lit, the other not.
void PlayerBlockPlaceCursor(Guest& g, Type8PlayerBlock* block, uint32_t movie_id, uint32_t selection) {
  MovieNode* node = UiMovieFindNode(FindMovie(movie_id), block->scene, block->node);
  const bool first = selection == 0;
  const int32_t off = block->cursor_children[first ? 0 : 1];
  const int32_t on = block->cursor_children[first ? 1 : 0];
  PictureOf(ChildOf(node, off))->texture_entry = 0;
  PictureOf(ChildOf(node, on))->texture_entry = 1;
}

// The menu moved: its items' loops follow, the setting's loop stops when the
// menu leaves it, the ready loop runs while it's on ready.
void PlayerBlockShowMenuMove(Guest& g, Type8PlayerBlock* block, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  const uint32_t selection = Selection(g, &block->menu);
  const uint32_t previous = PreviousSelection(g, &block->menu);
  UiMovieFinishNamed(g, movie, WordAt(block->item_animations, previous));
  Restart(g, movie, WordAt(block->item_animations, selection));
  if (previous == 0) {
    UiMovieFinishNamed(g, movie, WordAt(block->setting_animations, Selection(g, &block->setting)));
  }
  if (selection == 1) {
    Restart(g, movie, block->ready_loop);
  } else if (previous == 1) {
    UiMovieFinishNamed(g, movie, block->ready_loop);
  }
}

// WhileReady: cancel takes ready back. Answers 1 (ready).
uint32_t PlayerBlockWhileReady(Guest& g, Type8PlayerBlock* block, uint32_t movie_id) {
  if (Cancelled(g, &block->menu)) {
    PlayMenuSound(g, kSoundCancel);
    block->ready = 0;
    PlayerBlockShowMenuMove(g, block, movie_id);
  }
  return 1;
}

// The loops of what's selected, after the opening.
void PlayerBlockShowSelections(Guest& g, Type8PlayerBlock* block, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  Restart(g, movie, WordAt(block->item_animations, Selection(g, &block->menu)));
  Restart(g, movie, block->shown_loops[0]);
  Restart(g, movie, block->shown_loops[1]);
  const uint32_t setting = Selection(g, &block->setting);
  PlayerBlockPlaceCursor(g, block, movie_id, setting);
  Restart(g, movie, WordAt(block->setting_animations, setting));
  Restart(g, movie, WordAt(block->setting_animations, setting));
}

void PlayerBlockSettingMoved(Guest& g, Type8PlayerBlock* block, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  const uint32_t selection = Selection(g, &block->setting);
  const uint32_t previous = PreviousSelection(g, &block->setting);
  UiMovieFinishNamed(g, movie, WordAt(block->setting_animations, previous));
  Restart(g, movie, WordAt(block->setting_animations, selection));
  PlayerBlockPlaceCursor(g, block, movie_id, selection);
}

void PlayerBlockUpdateSetting(Guest& g, Type8PlayerBlock* block, uint32_t movie_id) {
  UpdateMenu(g, &block->setting);
  if (block->setting.unknown_24[0] != 0) {
    PlayMenuSound(g, kSoundMove);
    PlayerBlockSettingMoved(g, block, movie_id);
  }
}

// Input: accept on ready makes the block ready (else moves the menu to
// ready), cancel marks it cancelled, a move shows it; on the setting the
// toggle runs. Answers 0 (not ready).
uint32_t PlayerBlockInput(Guest& g, Type8PlayerBlock* block, uint32_t movie_id) {
  MenuList* menu = &block->menu;
  UpdateMenu(g, menu);
  const uint32_t selection = Selection(g, menu);
  if (Accepted(g, menu)) {
    PlayMenuSound(g, kSoundAccept);
    if (selection == 1) {
      block->ready = 1;
      PlayerBlockPlayReady(g, block, movie_id);
      return 0;
    }
    SelectItem(g, menu, 1);
    PlayerBlockShowMenuMove(g, block, movie_id);
  } else if (Cancelled(g, menu)) {
    PlayMenuSound(g, kSoundCancel + (block->player != 0 ? 1 : 0));
    block->cancelled = 1;
  } else if (menu->unknown_24[0] != 0) {
    PlayMenuSound(g, kSoundMove);
    PlayerBlockShowMenuMove(g, block, movie_id);
  } else if (selection == 0) {
    PlayerBlockUpdateSetting(g, block, movie_id);
  }
  return 0;
}

uint32_t PlayerBlockRun(Guest& g, Type8PlayerBlock* block, uint32_t movie_id) {
  if (block->ready == 0) {
    return PlayerBlockInput(g, block, movie_id);
  }
  if (block->ready == 1) {
    return PlayerBlockWhileReady(g, block, movie_id);
  }
  return 1;
}

// Type8ListPartInner::Open: the pages, the movie's pose, both blocks set up.
void ListPartInnerOpen(Guest& g, Type8ListPartInner* inner, uint32_t movie_id) {
  Type8InnerOpenPages(&inner->base.pages);
  ResetPose(g, FindMovie(movie_id));
  PlayerBlockSetUp(g, &inner->players[0], movie_id);
  PlayerBlockSetUp(g, &inner->players[1], movie_id);
  inner->base.yes = 0;
  inner->base.back = 0;
}

// Step0: both blocks' openings and the part's, then their selections.
uint32_t ListPartInnerOpenStep(Guest& g, Type8ListPartInner* inner, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  if (inner->base.pages.unknown_24 == 0) {
    PlayerBlockPlayOpening(g, &inner->players[0], movie_id);
    PlayerBlockPlayOpening(g, &inner->players[1], movie_id);
    PlayNamed(g, movie, kListOpenAnimation);
    inner->base.pages.unknown_24 = 1;
  }
  const bool done = RunAnimations(g, movie) == 0;
  if (done) {
    PlayerBlockShowSelections(g, &inner->players[0], movie_id);
    PlayerBlockShowSelections(g, &inner->players[1], movie_id);
  }
  return done ? 1 : 0;
}

// Page0: both blocks' input.
uint32_t ListPartInnerPickPage(Guest& g, Type8ListPartInner* inner, uint32_t movie_id) {
  const uint32_t first = PlayerBlockRun(g, &inner->players[0], movie_id);
  const uint32_t second = PlayerBlockRun(g, &inner->players[1], movie_id);
  Type8InnerAfterBlocks(&inner->base, first != 0 && second != 0, inner->players[0].cancelled != 0);
  return 0;
}

void ConstructListPartInner(Guest& g, Type8ListPartInner* inner) {
  ConstructListPartInnerBase(
      reinterpret_cast<ListPartInner*>(inner));  // ListPartInnerBase::ListPartInnerBase
  inner->base.vtable = Type8ListPartInner::kVtable;
  ConstructPlayerBlock(&inner->players[0], 0);
  ConstructPlayerBlock(&inner->players[1], 1);
}

void DestroyListPartInner(Guest& g, Type8ListPartInner* inner) {
  inner->base.vtable = Type8ListPartInner::kVtable;
  for (int i = 1; i >= 0; i--) {
    ReleaseMenu(g, &inner->players[i].setting);
    ReleaseMenu(g, &inner->players[i].menu);
  }
  game::ListPartInnerBaseDestroy(guest::At<game::ListPartInner>(guest::AddressOf(inner)));  // ListPartInnerBase::~ListPartInnerBase
}

// ---- The color part's color block.

void ConstructColorBlock(Type8ColorBlock* block, uint32_t player) {
  block->menu.enabled = 0;
  block->menu.unknown_60 = 0;
  block->side.enabled = 0;
  block->side.unknown_60 = 0;
  block->number.enabled = 0;
  block->number.unknown_60 = 0;
  block->player = player;
  block->cancelled = 0;
  block->scene = *Element<i32_be>(kColorScenes, player);
  block->node = 5;
  block->number_node = 7;
  block->marker_child = 3;
  block->swatch_children[0] = 12;
  block->swatch_children[1] = 13;
  block->picture_children[0] = 8;
  block->picture_children[1] = 9;
  block->title_child = 6;
  block->label_children[0] = 10;
  block->label_children[1] = 11;
  block->number_title_child = 8;
  block->number_child = 7;
  for (uint32_t i = 0; i < 3; i++) {
    block->item_animations[i] = *Element<i32_be>(kColorItemAnimations + 8 * i, player);
    block->ready_animations[i] = *Element<i32_be>(kColorReadyAnimations, player * 3 + i);
    block->opening_animations[i] = *Element<i32_be>(kColorOpeningAnimations, player * 3 + i);
  }
  for (uint32_t i = 0; i < 2; i++) {
    block->side_animations[i] = *Element<i32_be>(kColorSideAnimations, player * 2 + i);
    block->shown_loops_a[i] = *Element<i32_be>(kColorShownLoopsA, player * 2 + i);
    block->shown_loops_b[i] = *Element<i32_be>(kColorShownLoopsB, player * 2 + i);
  }
  block->number_loop = *Element<i32_be>(kColorNumberLoops, player);
  block->ready_loop = *Element<i32_be>(kColorReadyLoops, player);
  block->cursor_children[0] = 8;
  block->cursor_children[1] = 9;
}

// SetUp: the three menus (on the side, its first item, the number's third),
// the title, the labels and the number.
void ColorBlockSetUp(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  guest::StackFrame frame(g.ctx, 176);
  // The controller: a word of {0, 1} built on the frame, by the player.
  *At<u32_be>(frame.Local(96)) = 0;
  *At<u32_be>(frame.Local(100)) = 1;
  const uint32_t controller = *Element<u32_be>(frame.Local(96), block->player);
  InitMenu(g, frame, &block->menu, 3, kUpDown);
  block->menu.unknown_60 = controller;
  SelectItem(g, &block->menu, 0);
  InitMenu(g, frame, &block->side, 2, kLeftRight);
  block->side.unknown_60 = controller;
  SelectItem(g, &block->side, 0);
  InitMenu(g, frame, &block->number, 5, kLeftRight);
  block->number.unknown_60 = controller;
  SelectItem(g, &block->number, 2);
  UiMovie* movie = FindMovie(movie_id);
  MovieNode* node = UiMovieFindNode(movie, block->scene, block->node);
  SetSceneText(g, movie, block->scene, uint32_t(block->title_child), kTitleString);
  SetNodeText(g, movie, ChildOf(node, block->label_children[0]), 0);
  SetNodeText(g, movie, ChildOf(node, block->label_children[1]), 1);
  MovieNode* number_node = UiMovieFindNode(movie, block->scene, block->number_node);
  SetSceneText(g, movie, block->scene, uint32_t(block->number_title_child), kNumberTitleString);
  const uint32_t number = Selection(g, &block->number);
  UiMovieSetNodeText(g, movie, ChildOf(number_node, block->number_child), kNumberString,
         number + 1);  // UiMovie::SetNodeText
  movie->cursor = 1;
  block->ready = 0;
  block->cancelled = 0;
}

// The number moved: its text reset and set to the selection + 1.
void ColorBlockNumberMoved(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  MovieNode* text =
      ChildOf(UiMovieFindNode(movie, block->scene, block->number_node), block->number_child);
  UiMovieClearNodeText(g, movie, text);  // UiMovie::ResetNodeText
  const uint32_t number = Selection(g, &block->number);
  UiMovieSetNodeText(g, movie, text, kNumberString, number + 1);
}

void ColorBlockPlayReady(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  UiMovieFinishNamed(g, movie, block->ready_loop);
  UiMovieFinishNamed(g, movie, block->opening_animations[2]);
  UiMovieFinishNamed(g, movie, block->ready_animations[2]);
  PlayNamed(g, movie, block->ready_animations[2], 1);
}

// The side's cursor: picture `selection` lit, the other not.
void ColorBlockPlaceSideCursor(Guest& g, Type8ColorBlock* block, uint32_t movie_id, uint32_t selection) {
  MovieNode* node = UiMovieFindNode(FindMovie(movie_id), block->scene, block->node);
  const bool first = selection == 0;
  const int32_t off = block->cursor_children[first ? 0 : 1];
  const int32_t on = block->cursor_children[first ? 1 : 0];
  PictureOf(ChildOf(node, off))->texture_entry = 0;
  PictureOf(ChildOf(node, on))->texture_entry = 1;
}

// The live scene's group of the block's scene, then its child `child`.
MovieNode* SceneGroupChild(UiMovie* movie, Type8ColorBlock* block, int32_t child) {
  MovieNode* scene = Child(movie->live.get(), uint32_t(block->scene));
  return ChildOf(scene, child);
}

// The side's swatches clear and their pictures lit.
void ColorBlockShowSwatches(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  MovieNode* group = SceneGroupChild(FindMovie(movie_id), block, block->node);
  const float alpha = guest::LoadFloat(g.base, kSwatchAlpha);
  for (int i = 0; i < 2; i++) {
    MovieNode* swatch = ChildOf(group, block->swatch_children[i]);
    MovieNode* picture = ChildOf(group, block->picture_children[i]);
    swatch->alpha = alpha;
    PictureOf(picture)->texture_entry = 1;
  }
}

// The marker under the number's group: shown when `off` is 0.
void ColorBlockShowMarker(Guest& g, Type8ColorBlock* block, uint32_t movie_id, uint32_t off) {
  MovieNode* group = SceneGroupChild(FindMovie(movie_id), block, block->number_node);
  ChildOf(group, block->marker_child)->visible = off == 0 ? 1 : 0;
}

void ColorBlockUpdateNumber(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  UpdateMenu(g, &block->number);
  if (block->number.unknown_24[0] != 0) {
    PlayMenuSound(g, kSoundMove);
    ColorBlockNumberMoved(g, block, movie_id);
  }
}

void ColorBlockPlayOpening(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  for (int32_t named : block->opening_animations) {
    PlayNamed(g, movie, named, 1);
  }
  ColorBlockShowMarker(g, block, movie_id, 1);
  ColorBlockShowSwatches(g, block, movie_id);
}

// The loops of what's selected, after the opening.
void ColorBlockShowSelections(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  Restart(g, movie, WordAt(block->item_animations, Selection(g, &block->menu)));
  Restart(g, movie, block->shown_loops_a[0]);
  Restart(g, movie, block->shown_loops_b[0]);
  Restart(g, movie, block->shown_loops_a[1]);
  Restart(g, movie, block->shown_loops_b[1]);
  const uint32_t side = Selection(g, &block->side);
  ColorBlockPlaceSideCursor(g, block, movie_id, side);
  Restart(g, movie, WordAt(block->side_animations, side));
}

// The menu moved: its items' loops follow, the marker shows on the side,
// the side's loop stops when the menu leaves it, the number's and ready's
// loops run while it's on them.
void ColorBlockShowMenuMove(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  const uint32_t selection = Selection(g, &block->menu);
  const uint32_t previous = PreviousSelection(g, &block->menu);
  UiMovieFinishNamed(g, movie, WordAt(block->item_animations, previous));
  Restart(g, movie, WordAt(block->item_animations, selection));
  if (selection == 1) {
    ColorBlockShowMarker(g, block, movie_id, 0);
    Restart(g, movie, block->number_loop);
  } else if (previous == 1) {
    UiMovieFinishNamed(g, movie, block->number_loop);
    ColorBlockShowMarker(g, block, movie_id, 1);
  }
  if (previous == 0) {
    UiMovieFinishNamed(g, movie, WordAt(block->side_animations, Selection(g, &block->side)));
  }
  if (selection == 2) {
    Restart(g, movie, block->ready_loop);
  } else if (previous == 2) {
    UiMovieFinishNamed(g, movie, block->ready_loop);
  }
}

void ColorBlockSideMoved(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  const uint32_t selection = Selection(g, &block->side);
  const uint32_t previous = PreviousSelection(g, &block->side);
  UiMovieFinishNamed(g, movie, WordAt(block->side_animations, previous));
  Restart(g, movie, WordAt(block->side_animations, selection));
  ColorBlockPlaceSideCursor(g, block, movie_id, selection);
}

uint32_t ColorBlockWhileReady(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  if (Cancelled(g, &block->menu)) {
    PlayMenuSound(g, kSoundCancel);
    block->ready = 0;
    ColorBlockShowMenuMove(g, block, movie_id);
  }
  return 1;
}

void ColorBlockUpdateSide(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  UpdateMenu(g, &block->side);
  if (block->side.unknown_24[0] != 0) {
    PlayMenuSound(g, kSoundMove);
    ColorBlockSideMoved(g, block, movie_id);
  }
}

// Input: as the player block's, with ready the third item and the side's or
// the number's toggle run on theirs.
uint32_t ColorBlockInput(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  MenuList* menu = &block->menu;
  UpdateMenu(g, menu);
  const uint32_t selection = Selection(g, menu);
  if (Accepted(g, menu)) {
    PlayMenuSound(g, kSoundAccept);
    if (selection == 2) {
      block->ready = 1;
      ColorBlockPlayReady(g, block, movie_id);
    } else if (selection < 2) {
      SelectItem(g, menu, 2);
      ColorBlockShowMenuMove(g, block, movie_id);
    }
  } else if (Cancelled(g, menu)) {
    PlayMenuSound(g, kSoundCancel + (block->player != 0 ? 1 : 0));
    block->cancelled = 1;
  } else if (menu->unknown_24[0] != 0) {
    PlayMenuSound(g, kSoundMove);
    ColorBlockShowMenuMove(g, block, movie_id);
  } else if (selection == 0) {
    ColorBlockUpdateSide(g, block, movie_id);
  } else if (selection == 1) {
    ColorBlockUpdateNumber(g, block, movie_id);
  }
  return 0;
}

uint32_t ColorBlockRun(Guest& g, Type8ColorBlock* block, uint32_t movie_id) {
  if (block->ready == 0) {
    return ColorBlockInput(g, block, movie_id);
  }
  if (block->ready == 1) {
    return ColorBlockWhileReady(g, block, movie_id);
  }
  return 1;
}

void ColorPartInnerOpen(Guest& g, Type8ColorPartInner* inner, uint32_t movie_id) {
  Type8InnerOpenPages(&inner->base.pages);
  ResetPose(g, FindMovie(movie_id));
  ColorBlockSetUp(g, &inner->players[0], movie_id);
  ColorBlockSetUp(g, &inner->players[1], movie_id);
  inner->base.yes = 0;
  inner->base.back = 0;
}

uint32_t ColorPartInnerOpenStep(Guest& g, Type8ColorPartInner* inner, uint32_t movie_id) {
  UiMovie* movie = FindMovie(movie_id);
  if (inner->base.pages.unknown_24 == 0) {
    ColorBlockPlayOpening(g, &inner->players[0], movie_id);
    ColorBlockPlayOpening(g, &inner->players[1], movie_id);
    PlayNamed(g, movie, kColorOpenAnimation);
    inner->base.pages.unknown_24 = 1;
  }
  const bool done = RunAnimations(g, movie) == 0;
  if (done) {
    ColorBlockShowSelections(g, &inner->players[0], movie_id);
    ColorBlockShowSelections(g, &inner->players[1], movie_id);
  }
  return done ? 1 : 0;
}

uint32_t ColorPartInnerPickPage(Guest& g, Type8ColorPartInner* inner, uint32_t movie_id) {
  const uint32_t first = ColorBlockRun(g, &inner->players[0], movie_id);
  const uint32_t second = ColorBlockRun(g, &inner->players[1], movie_id);
  Type8InnerAfterBlocks(&inner->base, first != 0 && second != 0, inner->players[0].cancelled != 0);
  return 0;
}

// The player's block (0 or 1; any other is address 0's) and its side's or
// number's selection.
MenuList* ColorBlockMenu(Type8ColorPartInner* inner, uint32_t player, uint32_t offset) {
  uint32_t block = 0;
  if (player == 0) {
    block = AddressOf(&inner->players[0]);
  } else if (player == 1) {
    block = AddressOf(&inner->players[1]);
  }
  return At<MenuList>(block + offset);
}

// IsFirstChoice: the player's side is on its first item.
uint32_t ColorPartInnerSideIsFirst(Guest& g, Type8ColorPartInner* inner, uint32_t player) {
  return Selection(g, ColorBlockMenu(inner, player, offsetof(Type8ColorBlock, side))) == 0 ? 1 : 0;
}

uint32_t ColorPartInnerNumber(Guest& g, Type8ColorPartInner* inner, uint32_t player) {
  return Selection(g, ColorBlockMenu(inner, player, offsetof(Type8ColorBlock, number)));
}

void ConstructColorPartInner(Guest& g, Type8ColorPartInner* inner) {
  ConstructListPartInnerBase(
      reinterpret_cast<ListPartInner*>(inner));  // ListPartInnerBase::ListPartInnerBase
  inner->base.vtable = Type8ColorPartInner::kVtable;
  ConstructColorBlock(&inner->players[0], 0);
  ConstructColorBlock(&inner->players[1], 1);
}

void DestroyColorPartInner(Guest& g, Type8ColorPartInner* inner) {
  inner->base.vtable = Type8ColorPartInner::kVtable;
  for (int i = 1; i >= 0; i--) {
    ReleaseMenu(g, &inner->players[i].number);
    ReleaseMenu(g, &inner->players[i].side);
    ReleaseMenu(g, &inner->players[i].menu);
  }
  game::ListPartInnerBaseDestroy(guest::At<game::ListPartInner>(guest::AddressOf(inner)));  // ListPartInnerBase::~ListPartInnerBase
}

}  // namespace

void ConstructListPart(Guest& g, Type8ListPart* part) {
  ConstructListPartBase(reinterpret_cast<ListPart*>(part));  // ListPartBase::ListPartBase
  part->header.vtable = Type8ListPart::kVtable;
  ConstructListPartInner(g, &part->inner);
  part->header.inner_address = AddressOf(&part->inner);
  part->header.movie = 20;
}

void DestroyListPart(Guest& g, Type8ListPart* part) {
  part->header.vtable = Type8ListPart::kVtable;
  DestroyListPartInner(g, &part->inner);
  game::ListPartBaseDestroy(guest::At<game::ListPart>(guest::AddressOf(part)));  // ListPartBase::~ListPartBase
}

void ConstructColorListPart(Guest& g, Type8ColorListPart* part) {
  ConstructListPartBase(reinterpret_cast<ListPart*>(part));  // ListPartBase::ListPartBase
  part->header.vtable = Type8ColorListPart::kVtable;
  ConstructColorPartInner(g, &part->inner);
  part->header.inner_address = AddressOf(&part->inner);
  part->header.movie = 20;
}

void DestroyColorListPart(Guest& g, Type8ColorListPart* part) {
  part->header.vtable = Type8ColorListPart::kVtable;
  DestroyColorPartInner(g, &part->inner);
  game::ListPartBaseDestroy(guest::At<game::ListPart>(guest::AddressOf(part)));  // ListPartBase::~ListPartBase
}

}  // namespace game

using namespace game;

#define SBX_TYPE8_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();         \
  Guest g(ctx, base);

namespace {

Type8PartInnerBase* InnerAt(uint32_t address) { return At<Type8PartInnerBase>(address); }
Type8PlayerBlock* PlayerBlockAt(uint32_t address) { return At<Type8PlayerBlock>(address); }
Type8ColorBlock* ColorBlockAt(uint32_t address) { return At<Type8ColorBlock>(address); }
Type8ListPartInner* ListInnerAt(uint32_t address) { return At<Type8ListPartInner>(address); }
Type8ColorPartInner* ColorInnerAt(uint32_t address) { return At<Type8ColorPartInner>(address); }

}  // namespace

// ---- Both inner parts: Page1, Page2 and Step1 (r3 the inner, r4 the movie's id).

extern "C" GUEST_FUNC(sub_82251CB0) {
  SBX_TYPE8_FALLBACK(sub_82251CB0)
  ctx.r3.u64 = Type8InnerYesPage(InnerAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822522D8) {
  SBX_TYPE8_FALLBACK(sub_822522D8)
  ctx.r3.u64 = Type8InnerBackPage(g, InnerAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82252348) {
  SBX_TYPE8_FALLBACK(sub_82252348)
  ctx.r3.u64 = Type8InnerCloseStep(g, InnerAt(ctx.r3.u32), ctx.r4.u32);
}

// ---- The list part: r3 the block or the inner, r4 the movie's id.

// Type8PlayerBlock::Type8PlayerBlock: r4 the player.
extern "C" GUEST_FUNC(sub_82251AE0) {
  SBX_TYPE8_FALLBACK(sub_82251AE0)
  ConstructPlayerBlock(PlayerBlockAt(ctx.r3.u32), ctx.r4.u32);
}

// Type8ListPartInner::Type8ListPartInner and ~Type8ListPartInner.
extern "C" GUEST_FUNC(sub_82251BE8) {
  SBX_TYPE8_FALLBACK(sub_82251BE8)
  const uint32_t self = ctx.r3.u32;
  ConstructListPartInner(g, ListInnerAt(self));
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_82251C40) {
  SBX_TYPE8_FALLBACK(sub_82251C40)
  DestroyListPartInner(g, ListInnerAt(ctx.r3.u32));
}

// Type8ListPart::Type8ListPart and ~Type8ListPart.
extern "C" GUEST_FUNC(sub_82251CF0) {
  SBX_TYPE8_FALLBACK(sub_82251CF0)
  const uint32_t self = ctx.r3.u32;
  ConstructListPart(g, At<Type8ListPart>(self));
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_82251D50) {
  SBX_TYPE8_FALLBACK(sub_82251D50)
  DestroyListPart(g, At<Type8ListPart>(ctx.r3.u32));
}

// The inner's and the part's deleting destructors.
extern "C" GUEST_FUNC(sub_82251D98) {
  SBX_TYPE8_FALLBACK(sub_82251D98)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyListPartInner(g, ListInnerAt(self));
  DeleteIfFlagged(g, self, flags);
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_82251DE8) {
  SBX_TYPE8_FALLBACK(sub_82251DE8)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyListPart(g, At<Type8ListPart>(self));
  DeleteIfFlagged(g, self, flags);
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_82251E38) {
  SBX_TYPE8_FALLBACK(sub_82251E38)
  PlayerBlockSetUp(g, PlayerBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82251F60) {
  SBX_TYPE8_FALLBACK(sub_82251F60)
  PlayerBlockPlayOpening(g, PlayerBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82252000) {
  SBX_TYPE8_FALLBACK(sub_82252000)
  PlayerBlockShowMenuMove(g, PlayerBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82252120) {
  SBX_TYPE8_FALLBACK(sub_82252120)
  PlayerBlockPlayReady(g, PlayerBlockAt(ctx.r3.u32), ctx.r4.u32);
}

// Type8PlayerBlock::PlaceCursor: r5 the setting's selection.
extern "C" GUEST_FUNC(sub_822521B0) {
  SBX_TYPE8_FALLBACK(sub_822521B0)
  PlayerBlockPlaceCursor(g, PlayerBlockAt(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_82252240) {
  SBX_TYPE8_FALLBACK(sub_82252240)
  ListPartInnerOpen(g, ListInnerAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_822523E8) {
  SBX_TYPE8_FALLBACK(sub_822523E8)
  ctx.r3.u64 = PlayerBlockWhileReady(g, PlayerBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82252450) {
  SBX_TYPE8_FALLBACK(sub_82252450)
  PlayerBlockShowSelections(g, PlayerBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_822525C8) {
  SBX_TYPE8_FALLBACK(sub_822525C8)
  PlayerBlockSettingMoved(g, PlayerBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82252680) {
  SBX_TYPE8_FALLBACK(sub_82252680)
  ctx.r3.u64 = ListPartInnerOpenStep(g, ListInnerAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82252730) {
  SBX_TYPE8_FALLBACK(sub_82252730)
  PlayerBlockUpdateSetting(g, PlayerBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82252790) {
  SBX_TYPE8_FALLBACK(sub_82252790)
  ctx.r3.u64 = Type8InnerInput(g, InnerAt(ctx.r3.u32), kListSteps, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82252840) {
  SBX_TYPE8_FALLBACK(sub_82252840)
  ctx.r3.u64 = PlayerBlockInput(g, PlayerBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82252930) {
  SBX_TYPE8_FALLBACK(sub_82252930)
  ctx.r3.u64 = ListPartInnerPickPage(g, ListInnerAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82252A38) {
  SBX_TYPE8_FALLBACK(sub_82252A38)
  ctx.r3.u64 = Type8InnerPick(g, InnerAt(ctx.r3.u32), kListPages, ctx.r4.u32, ctx.r5.u32);
}

// ---- The color part.

// Type8ColorBlock::Type8ColorBlock: r4 the player.
extern "C" GUEST_FUNC(sub_82250818) {
  SBX_TYPE8_FALLBACK(sub_82250818)
  ConstructColorBlock(ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_822509A8) {
  SBX_TYPE8_FALLBACK(sub_822509A8)
  const uint32_t self = ctx.r3.u32;
  ConstructColorPartInner(g, ColorInnerAt(self));
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_82250A00) {
  SBX_TYPE8_FALLBACK(sub_82250A00)
  DestroyColorPartInner(g, ColorInnerAt(ctx.r3.u32));
}

// Type8ColorPartInner::IsFirstChoice: r4 the player.
extern "C" GUEST_FUNC(sub_82250A80) {
  SBX_TYPE8_FALLBACK(sub_82250A80)
  ctx.r3.u64 = ColorPartInnerSideIsFirst(g, ColorInnerAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82250AC8) {
  SBX_TYPE8_FALLBACK(sub_82250AC8)
  const uint32_t self = ctx.r3.u32;
  ConstructColorListPart(g, At<Type8ColorListPart>(self));
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_82250B28) {
  SBX_TYPE8_FALLBACK(sub_82250B28)
  DestroyColorListPart(g, At<Type8ColorListPart>(ctx.r3.u32));
}

// Type8ColorListPart's slots 11 and 12: the inner's IsFirstChoice and the
// player's number.
extern "C" GUEST_FUNC(sub_82250B70) {
  SBX_TYPE8_FALLBACK(sub_82250B70)
  ctx.r3.u64 = ColorPartInnerSideIsFirst(g, &At<Type8ColorListPart>(ctx.r3.u32)->inner, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82250B78) {
  SBX_TYPE8_FALLBACK(sub_82250B78)
  ctx.r3.u64 = ColorPartInnerNumber(g, &At<Type8ColorListPart>(ctx.r3.u32)->inner, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82250BA0) {
  SBX_TYPE8_FALLBACK(sub_82250BA0)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyColorPartInner(g, ColorInnerAt(self));
  DeleteIfFlagged(g, self, flags);
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_82250BF0) {
  SBX_TYPE8_FALLBACK(sub_82250BF0)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyColorListPart(g, At<Type8ColorListPart>(self));
  DeleteIfFlagged(g, self, flags);
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_82250C40) {
  SBX_TYPE8_FALLBACK(sub_82250C40)
  ColorBlockSetUp(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82250E28) {
  SBX_TYPE8_FALLBACK(sub_82250E28)
  ColorBlockNumberMoved(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82250EA8) {
  SBX_TYPE8_FALLBACK(sub_82250EA8)
  ColorBlockPlayReady(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

// Type8ColorBlock::PlaceCursorC: r5 the side's selection.
extern "C" GUEST_FUNC(sub_82250F38) {
  SBX_TYPE8_FALLBACK(sub_82250F38)
  ColorBlockPlaceSideCursor(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_82250FC8) {
  SBX_TYPE8_FALLBACK(sub_82250FC8)
  ColorBlockShowSwatches(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

// Type8ColorBlock::PlaceCursorA: r5 nonzero hides the marker.
extern "C" GUEST_FUNC(sub_82251060) {
  SBX_TYPE8_FALLBACK(sub_82251060)
  ColorBlockShowMarker(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_822510D8) {
  SBX_TYPE8_FALLBACK(sub_822510D8)
  ColorPartInnerOpen(g, ColorInnerAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82251170) {
  SBX_TYPE8_FALLBACK(sub_82251170)
  ColorBlockUpdateNumber(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_822511D0) {
  SBX_TYPE8_FALLBACK(sub_822511D0)
  ColorBlockPlayOpening(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82251278) {
  SBX_TYPE8_FALLBACK(sub_82251278)
  ColorBlockShowSelections(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82251420) {
  SBX_TYPE8_FALLBACK(sub_82251420)
  ColorBlockShowMenuMove(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_822515B8) {
  SBX_TYPE8_FALLBACK(sub_822515B8)
  ColorBlockSideMoved(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82251670) {
  SBX_TYPE8_FALLBACK(sub_82251670)
  ctx.r3.u64 = ColorPartInnerOpenStep(g, ColorInnerAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82251720) {
  SBX_TYPE8_FALLBACK(sub_82251720)
  ctx.r3.u64 = ColorBlockWhileReady(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82251788) {
  SBX_TYPE8_FALLBACK(sub_82251788)
  ColorBlockUpdateSide(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_822517E8) {
  SBX_TYPE8_FALLBACK(sub_822517E8)
  ctx.r3.u64 = Type8InnerInput(g, InnerAt(ctx.r3.u32), kColorSteps, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82251898) {
  SBX_TYPE8_FALLBACK(sub_82251898)
  ctx.r3.u64 = ColorBlockInput(g, ColorBlockAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_822519A0) {
  SBX_TYPE8_FALLBACK(sub_822519A0)
  ctx.r3.u64 = ColorPartInnerPickPage(g, ColorInnerAt(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82251AA8) {
  SBX_TYPE8_FALLBACK(sub_82251AA8)
  ctx.r3.u64 = Type8InnerPick(g, InnerAt(ctx.r3.u32), kColorPages, ctx.r4.u32, ctx.r5.u32);
}
