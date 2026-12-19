// Race screen helpers (--native_race_screens). The screens' ticks, draws and
// transitions are still recompiled.

// The race screens' shared helpers (--native_race_screens): the screens' pages,
// their UI movie calls and lists, the screens' blocks made and freed, and
// small getters. The screens themselves are in pause_menu.cpp,
// race_dialog.cpp, career_results.cpp and after_race_menu.cpp.

#include "game/race_screens.h"

#include "base/settings.h"
#include "game/front_end_screens.h"
#include "game/menu.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"

SBX_SETTING_BOOL(native_race_screens, true, "Overrides", "Race", "Race screens and menu lists.");

namespace {

using game::CareerResults;
using game::MenuList;
using game::RaceResults;
using game::ScreenPages;
using game::SplitPauseData;
using game::SplitPauseMenu;
using game::SplitResults;
using game::Kind6Menu;
using guest::At;
using guest::Guest;
using guest::u32_be;

bool On() { return SBX_GET(native_race_screens); }

// [each] the object.
constexpr uint32_t kCareerResults = 0x826C7FA8;
constexpr uint32_t kRaceResults = 0x8280DE28;
constexpr uint32_t kSplitResults = 0x8280DE2C;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

template <typename T>
T* Object(uint32_t address) {
  return At<T>(Global(address));
}

}  // namespace

namespace game {

void ScreenPagesInit(ScreenPages* pages, int32_t page) {
  pages->next = page;
  pages->page = page;
  pages->unknown_8 = page;
  pages->unknown_20 = -1;
  pages->pending = -1;
  pages->unknown_24 = 0;
}

void ScreenPagesGo(ScreenPages* pages, int32_t page, int32_t step, int32_t after) {
  if (step == -1) {
    pages->page = page;
    pages->pending = -1;
    pages->pending_after = -1;
    return;
  }
  pages->pending = step;
  pages->pending_after = after;
  pages->next = page;
  pages->page = -1;
}

void ScreenPagesFinish(ScreenPages* pages, bool done) {
  if (!done) {
    return;
  }
  const int32_t after = pages->pending_after;
  if (after == -1) {
    const int32_t next = pages->next;
    pages->pending = -1;
    pages->page = next;
  } else {
    pages->unknown_20 = 0;
    pages->pending = after;
    pages->pending_after = -1;
  }
  pages->unknown_24 = 0;
}

void PlayAnimation(Guest& g, uint32_t movie, int32_t scene, int32_t animation, uint32_t with_next) {
  g.Call(sub_8211DB38, movie, scene, animation, with_next, 0u, 0u, 0u);  // UiMovie::Play
}

void LoopAnimation(Guest& g, uint32_t movie, int32_t scene, int32_t animation) {
  g.Call(sub_8211DF98, movie, scene, animation);  // UiMovie::Loop
}

void FinishAnimation(Guest& g, uint32_t movie, int32_t scene, int32_t animation) {
  g.Call(sub_8211DFF8, movie, scene, animation);  // UiMovie::Finish
}

void LoopLastAnimation(Guest& g, uint32_t movie) { g.Call(sub_8211DFA8, movie); }  // UiMovie::LoopLast

uint32_t RunScreenMovie(Guest& g, uint32_t movie) {
  return g.Call(sub_8211E378, movie, 0u);  // UiMovie::Run
}

void SetScreenNodeText(Guest& g, uint32_t movie, MovieNode* node, uint32_t string, uint32_t value) {
  g.Call(sub_8211C9B0, movie, node, string, value, 0u, 0u, 0u, 0u);  // UiMovie::SetNodeText
}

uint32_t ScreenMovieById(uint32_t id) {
  return *At<u32_be>(FindPair(At<MoviePairs>(kUiMovieTable), int32_t(id)));
}

void InitScreenList(Guest& g, MenuList* list, uint32_t count, uint32_t shown, uint32_t wraps,
                    uint32_t frame_bytes) {
  guest::StackFrame frame(g.ctx, frame_bytes);
  InitScreenListInFrame(g, list, count, shown, wraps, frame);
}

void InitScreenListInFrame(Guest& g, MenuList* list, uint32_t count, uint32_t shown,
                           uint32_t wraps, const guest::StackFrame& frame) {
  *At<u32_be>(frame.Local(84)) = uint32_t(kMenuAccept);
  *At<u32_be>(frame.Local(92)) = uint32_t(kMenuCancel);
  g.Call(sub_82209868, list, count, shown, wraps, uint32_t(kMenuDown), uint32_t(kMenuUp),
         uint32_t(kMenuLeft), uint32_t(kMenuRight));  // MenuList::Init
}

void InitMenu(Guest& g, const guest::StackFrame& frame, MenuList* list, uint32_t count,
              uint32_t shown, const uint32_t (&directions)[4]) {
  *At<u32_be>(frame.Local(84)) = uint32_t(kMenuAccept);
  *At<u32_be>(frame.Local(92)) = uint32_t(kMenuCancel);
  g.Call(sub_82209868, list, count, shown, 1u, directions[0], directions[1], directions[2],
         directions[3]);  // MenuList::Init
}

void RestoreScreenNode(Guest& g, uint32_t movie, int32_t group, int32_t index) {
  UiMovie* m = MovieAt(movie);
  auto node = [&](MovieGroup* scene) {
    MovieGroup* parent = group == -1 ? scene : reinterpret_cast<MovieGroup*>(Child(scene, uint32_t(group)));
    return Child(parent, uint32_t(index));
  };
  MovieNode* file = node(m->file.get());
  MovieNode* live = node(m->live.get());
  MovieNode* saved = node(m->saved.get());
  g.Call(sub_82119D50, movie, live, file, 0u, 0u);  // UiMovie::RestorePose
  g.Call(sub_82119D50, movie, saved, file, 0u, 0u);
}

// ---- The screens' blocks

namespace {

constexpr uint32_t kMemRelease = 0x8000;
// The error texts the frees print when there is nothing to free.
constexpr uint32_t kResultFinalizeError = 0x82010054;      // "Result::Finalize"
constexpr uint32_t kTimeAttackFinalizeError = 0x82010208;  // "ResultTimeAttack::Finalize"
constexpr uint32_t kVsFinalizeError = 0x82010244;          // "ResultVs::Finalize"
constexpr uint32_t kSplitPauseFinalizeError = 0x8200C9FC;  // "PauseVs::Finalize"
constexpr uint32_t kKind6Menu = 0x8280DE20;
constexpr uint32_t kKind6Word = 0x8280DE24;
constexpr uint32_t kSplitPauseMenu = 0x826C7F88;
constexpr uint32_t kSplitPauseData = 0x826C7F8C;
constexpr uint32_t kSplitPausePages = 0x826C7F90;
constexpr uint32_t kSplitPauseList = 0x826C7F94;

void Free(Guest& g, uint32_t pages) { g.Call(sub_82292D70, pages, 0u, kMemRelease); }  // VirtualFree

// A block freed and its global cleared; with none, the error text printed.
void FreeBlock(Guest& g, uint32_t global, uint32_t error) {
  if (Global(global) == 0) {
    g.Call(sub_82293CB8, error);  // OutputDebugStringA
    return;
  }
  Free(g, Global(global));
  Global(global) = 0;
}

// A list block: no flags yet, player 0.
void AllocList(Guest& g, uint32_t global) {
  Global(global) = AllocPages(g, sizeof(MenuList));
  if (MenuList* list = Object<MenuList>(global)) {
    list->enabled = 0;
    list->unknown_60 = 0;
  }
}

}  // namespace

void CareerResultsCreate(Guest& g) { Global(kCareerResults) = AllocPages(g, sizeof(CareerResults)); }
void CareerResultsDestroy(Guest& g) { FreeBlock(g, kCareerResults, kResultFinalizeError); }
void RaceResultsCreate(Guest& g) { Global(kRaceResults) = AllocPages(g, sizeof(RaceResults)); }
void RaceResultsDestroy(Guest& g) { FreeBlock(g, kRaceResults, kTimeAttackFinalizeError); }
void SplitResultsCreate(Guest& g) { Global(kSplitResults) = AllocPages(g, sizeof(SplitResults)); }
void SplitResultsDestroy(Guest& g) { FreeBlock(g, kSplitResults, kVsFinalizeError); }

// The link menu ready, nothing waiting; the word after its global cleared.
void Kind6MenuCreate(Guest& g) {
  Global(kKind6Menu) = AllocPages(g, sizeof(Kind6Menu));
  Global(kKind6Word) = 0;
  Kind6Menu* menu = Object<Kind6Menu>(kKind6Menu);
  menu->ready = 1;
  Object<Kind6Menu>(kKind6Menu)->waiting = 0;
  Object<Kind6Menu>(kKind6Menu)->cancelled = 0;
}
void Kind6MenuDestroy(Guest& g) { FreeBlock(g, kKind6Menu, kTimeAttackFinalizeError); }

void SplitPauseCreate(Guest& g) {
  Global(kSplitPauseMenu) = AllocPages(g, sizeof(SplitPauseMenu));
  Global(kSplitPauseData) = AllocPages(g, sizeof(SplitPauseData));
  AllocList(g, kSplitPauseList);
  Global(kSplitPausePages) = AllocPages(g, sizeof(ScreenPages));
  ScreenPagesInit(Object<ScreenPages>(kSplitPausePages), 0);
}

void SplitPauseDestroy(Guest& g) {
  if (Global(kSplitPauseMenu) == 0) {
    g.Call(sub_82293CB8, kSplitPauseFinalizeError);  // OutputDebugStringA
    return;
  }
  g.Call(sub_82209958, Global(kSplitPauseList));  // MenuList::Release
  for (const uint32_t global : {kSplitPauseMenu, kSplitPauseData, kSplitPauseList, kSplitPausePages}) {
    Free(g, Global(global));
    Global(global) = 0;
  }
}

}  // namespace game

#define SBX_RACE_SCREENS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                  \
  if (!On()) {                          \
    __imp__##name(ctx, base);           \
    return;                             \
  }                                     \
  Guest g(ctx, base);

// ScreenPages::Init: r4 the page. Go: r4 the page, r5 the step, r6 the step
// after. Finish: r4 nonzero once the step has ended.
extern "C" REX_FUNC(sub_82209840) {
  SBX_RACE_SCREENS_FALLBACK(sub_82209840)
  game::ScreenPagesInit(At<ScreenPages>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" REX_FUNC(sub_82209810) {
  SBX_RACE_SCREENS_FALLBACK(sub_82209810)
  game::ScreenPagesGo(At<ScreenPages>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.s32);
}

extern "C" REX_FUNC(sub_822097D0) {
  SBX_RACE_SCREENS_FALLBACK(sub_822097D0)
  game::ScreenPagesFinish(At<ScreenPages>(ctx.r3.u32), ctx.r4.s32 != 0);
}

// MenuList::Selection, SetSelection, SetEnabled and IsEnabled
extern "C" REX_FUNC(sub_8242B828) {
  SBX_RACE_SCREENS_FALLBACK(sub_8242B828)
  ctx.r3.u64 = uint32_t(At<MenuList>(ctx.r3.u32)->selection);
}

extern "C" REX_FUNC(sub_822099C8) {
  SBX_RACE_SCREENS_FALLBACK(sub_822099C8)
  MenuList* list = At<MenuList>(ctx.r3.u32);
  const uint32_t old = list->selection;
  list->selection = ctx.r4.u32;
  list->previous_selection = old;
}

extern "C" REX_FUNC(sub_822099A8) {
  SBX_RACE_SCREENS_FALLBACK(sub_822099A8)
  *guest::Element<u32_be>(At<MenuList>(ctx.r3.u32)->enabled, ctx.r4.u32) = ctx.r5.u32;
}

extern "C" REX_FUNC(sub_822099B8) {
  SBX_RACE_SCREENS_FALLBACK(sub_822099B8)
  ctx.r3.u64 = uint32_t(*guest::Element<u32_be>(At<MenuList>(ctx.r3.u32)->enabled, ctx.r4.u32));
}

// RaceScreens::RunMovie18: UI movie 18 run (r3 unused); r3 its answer.
extern "C" REX_FUNC(sub_82209790) {
  SBX_RACE_SCREENS_FALLBACK(sub_82209790)
  ctx.r3.u64 = game::RunScreenMovie(g, game::ScreenMovieById(18));
}

// The screens' blocks made and freed.
extern "C" REX_FUNC(sub_82216E08) {
  SBX_RACE_SCREENS_FALLBACK(sub_82216E08)
  game::CareerResultsCreate(g);
}

extern "C" REX_FUNC(sub_82216E40) {
  SBX_RACE_SCREENS_FALLBACK(sub_82216E40)
  game::CareerResultsDestroy(g);
}

extern "C" REX_FUNC(sub_8221CF18) {
  SBX_RACE_SCREENS_FALLBACK(sub_8221CF18)
  game::RaceResultsCreate(g);
}

extern "C" REX_FUNC(sub_8221CF50) {
  SBX_RACE_SCREENS_FALLBACK(sub_8221CF50)
  game::RaceResultsDestroy(g);
}

extern "C" REX_FUNC(sub_8221D5B8) {
  SBX_RACE_SCREENS_FALLBACK(sub_8221D5B8)
  game::SplitResultsCreate(g);
}

extern "C" REX_FUNC(sub_8221D5F0) {
  SBX_RACE_SCREENS_FALLBACK(sub_8221D5F0)
  game::SplitResultsDestroy(g);
}

extern "C" REX_FUNC(sub_82219A78) {
  SBX_RACE_SCREENS_FALLBACK(sub_82219A78)
  game::Kind6MenuCreate(g);
}

extern "C" REX_FUNC(sub_82219AD8) {
  SBX_RACE_SCREENS_FALLBACK(sub_82219AD8)
  game::Kind6MenuDestroy(g);
}

extern "C" REX_FUNC(sub_8220E5F0) {
  SBX_RACE_SCREENS_FALLBACK(sub_8220E5F0)
  game::SplitPauseCreate(g);
}

extern "C" REX_FUNC(sub_8220D9D0) {
  SBX_RACE_SCREENS_FALLBACK(sub_8220D9D0)
  game::SplitPauseDestroy(g);
}
