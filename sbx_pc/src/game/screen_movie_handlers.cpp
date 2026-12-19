// Small handlers of the type 6, 7 and 8 modes' screens around their UI
// movies: the panel screen's movie opening, the list screens' movie checks,
// a screen's reopen and movie 41's finish (--native_type67_modes, defined in
// type67_modes.cpp; --native_type8_mode, defined in type8_mode.cpp, for the
// type 8 list screens' movie delete).

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/race_screens.h"
#include "game/screen_constructors.h"
#include "game/ui_movie_text.h"

SBX_SETTING_DECLARE(bool, native_type67_modes);
SBX_SETTING_DECLARE(bool, native_type8_mode);

namespace {

using game::FrontEndScreen;
using game::ListScreen;
using game::ScreenPages;
using guest::At;
using guest::Guest;
using guest::u32_be;

// The panel screen's two group movies and their assets.
constexpr uint32_t kGroupMovieA = 4;
constexpr uint32_t kGroupMovieB = 28;
constexpr uint32_t kGroupAssetA = 22566;
constexpr uint32_t kGroupAssetB = 22567;

// [it]: the pages of the screen ReopenScreen reopens (writable).
constexpr uint32_t kReopenedPages = 0x8280F190;

// A list screen's movie id.
uint32_t ListMovie(const ListScreen* screen) { return screen->unknown_9680[0]; }

}  // namespace

namespace game {

// PanelScreen::OpenMovies: UiMovies::Open of both group movies.
void PanelScreenOpenMovies(Guest& g) {
  g.Call(sub_8211E9C8, kGroupMovieA, kGroupAssetA);  // UiMovies::Open
  g.Call(sub_8211E9C8, kGroupMovieB, kGroupAssetB);
}

// ListScreen::IsMovieLoaded: the screen's movie is loaded.
bool ListScreenMovieLoaded(const ListScreen* screen) { return UiMoviesIsLoaded(ListMovie(screen)); }

// A type 6/7 screen's reopen: with its movie loaded, its pages to page 0 at
// once and the machine to the start (4); else to opening the movie (1).
void ReopenScreen(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0) {
    screen->machine.state = 1;
    return;
  }
  ScreenPages* pages = At<ScreenPages>(*At<u32_be>(kReopenedPages));
  if (pages->page != 0) {
    pages->unknown_8 = pages->page;
  }
  pages->pending = kNoPage;
  pages->page = 0;
  pages->pending_after = kNoPage;
  screen->machine.state = 4;
}

// A type 6/7 screen's close: movie 41's animations finished.
void FinishMovie41(Guest& g) {
  constexpr uint32_t kMovie = 41;
  UiMovieFinishAll(g, FindMovie(kMovie));
}

}  // namespace game

#define SBX_SCREEN_MOVIE_FALLBACK(flag, name) \
  REX_FUNC_PROLOGUE();                        \
  if (!SBX_GET(flag)) {                       \
    __imp__##name(ctx, base);                 \
    return;                                   \
  }                                           \
  Guest g(ctx, base);                         \
  (void)g;

// PanelScreen::OpenMovies: r3 the screen, unread.
extern "C" REX_FUNC(sub_8222E1F8) {
  SBX_SCREEN_MOVIE_FALLBACK(native_type67_modes, sub_8222E1F8)
  game::PanelScreenOpenMovies(g);
}

// ListScreen::IsMovieLoaded: r3 the screen.
extern "C" REX_FUNC(sub_822310F0) {
  SBX_SCREEN_MOVIE_FALLBACK(native_type67_modes, sub_822310F0)
  ctx.r3.u64 = game::ListScreenMovieLoaded(At<ListScreen>(ctx.r3.u32)) ? 1 : 0;
}

// The type 8 list screens' movie delete: UiMovies::Delete of the screen's
// movie (r3 the screen).
extern "C" REX_FUNC(sub_8223C808) {
  SBX_SCREEN_MOVIE_FALLBACK(native_type8_mode, sub_8223C808)
  game::UiMoviesDelete(g, ListMovie(At<ListScreen>(ctx.r3.u32)));
}

// r3 the machine.
extern "C" REX_FUNC(sub_822745E0) {
  SBX_SCREEN_MOVIE_FALLBACK(native_type67_modes, sub_822745E0)
  game::ReopenScreen(At<FrontEndScreen>(ctx.r3.u32));
}

// r3 the machine, unread.
extern "C" REX_FUNC(sub_82274640) {
  SBX_SCREEN_MOVIE_FALLBACK(native_type67_modes, sub_82274640)
  game::FinishMovie41(g);
}
