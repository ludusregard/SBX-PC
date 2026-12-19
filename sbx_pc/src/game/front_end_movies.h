// The front end's screens' UI movie calls (front_end_movies.cpp) and their
// pages' helpers (title_screen.cpp).

#pragma once

#include "game/guest_types.h"

namespace game {

struct ScreenPages;
struct UiMovie;

// The movie with that id (UiMovies::Find; a missing movie is address 0's,
// which the originals read).
UiMovie* FindMovie(uint32_t id);
bool MovieLoaded(uint32_t id);                      // UiMovies::IsLoaded
void DeleteMovie(guest::Guest& g, uint32_t id);     // UiMovies::Delete
void FinishMovie(guest::Guest& g, UiMovie* movie);  // UiMovie::FinishAll
// UiMovie::Play (sub_8211DB38) of one of the live scene's animations, and
// PlayNamed (sub_8211DC88) of a named one.
void PlayMovie(guest::Guest& g, UiMovie* movie, int32_t animation);
// The same of scene `scene`'s animations (-1 the live scene).
void PlayAnimation(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t animation,
                   uint32_t with_next = 0);
void PlayNamed(guest::Guest& g, UiMovie* movie, int32_t named, uint32_t with_next = 0,
               uint32_t backwards = 0, uint32_t remove_at_end = 0, uint32_t hold = 0);
void FinishNamed(guest::Guest& g, UiMovie* movie, int32_t named);  // UiMovie::FinishNamed
void LoopNamed(UiMovie* movie, int32_t named);                      // UiMovie::LoopNamed
// UiMovie::Update (sub_8211D4B8, through subtick's wrapper): 0 once the
// animation playing has ended.
uint32_t RunMovie(guest::Guest& g, UiMovie* movie);
// UiMovie::SetText (sub_8211C3C8) on a child of the live scene with a
// string's arguments (at most four words; the rest are passed as 0).
void SetMovieText(guest::Guest& g, UiMovie* movie, uint32_t child, uint32_t string,
                  uint64_t a = 0, uint64_t b = 0, uint64_t c = 0, uint64_t d = 0);
// The same on a child of one of the live scene's scenes.
void SetSceneText(guest::Guest& g, UiMovie* movie, int32_t scene, uint32_t child, uint32_t string);
// UiMovie::SetNumberText (sub_8211C908) on a child of the live scene.
void SetMovieNumber(guest::Guest& g, UiMovie* movie, uint32_t child, uint32_t value);
// A node's y (scene -1 the live scene).
void SetNodeY(UiMovie* movie, int32_t scene, int32_t child, float y);
// UiMovie::SetNodeColor (sub_8211A788)
void SetNodeColor(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t child, uint32_t color);
// UiMovie::ResetPose (sub_8211AD78): the live scene back to the file's pose.
void ResetPose(guest::Guest& g, UiMovie* movie);
// sub_8211DFA8: the animation last started moved to the looping list.
void LoopLastStarted(guest::Guest& g, UiMovie* movie);

// ---- The screens' pages and sounds (title_screen.cpp)

// A screen's transition (ScreenPages::pending) or page none.
constexpr int32_t kNoPage = -1;

// A float argument for SetMovieText: the double's bits.
uint64_t FloatArgument(float value);
// ScreenPages: a running transition's end (as ScreenPages::Finish with a
// nonzero answer); a transition started from the page shown, `after` queued
// after it and `next_page` shown once they end (the page shown is kept as the
// previous unless it is `next_page`); a page shown at once (the page shown
// kept as the previous likewise); no page and no transition.
void FinishTransition(ScreenPages* pages);
void StartTransition(ScreenPages* pages, int32_t transition, int32_t after, int32_t next_page);
void ShowPage(ScreenPages* pages, int32_t page);
void HidePage(ScreenPages* pages);
// MenuSound::Play (sub_82110318)
void PlayMenuSound(guest::Guest& g, uint32_t sound);

}  // namespace game
