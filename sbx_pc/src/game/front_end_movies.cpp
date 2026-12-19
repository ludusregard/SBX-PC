// The front end's screens' UI movie calls (--native_front_end's screens; the
// movies' own flag switches what they call).

#include "game/front_end_movies.h"

#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"

namespace game {

using guest::At;
using guest::Guest;

UiMovie* FindMovie(uint32_t id) {
  return MovieAt(*At<u32_be>(FindPair(At<MoviePairs>(kUiMovieTable), int32_t(id))));
}

bool MovieLoaded(uint32_t id) { return UiMoviesIsLoaded(id); }

void DeleteMovie(Guest& g, uint32_t id) { UiMoviesDelete(g, id); }

void FinishMovie(Guest& g, UiMovie* movie) { UiMovieFinishAll(g, movie); }

void PlayMovie(Guest& g, UiMovie* movie, int32_t animation) {
  g.Call(sub_8211DB38, movie, -1, animation, 0u, 0u, 0u, 0u);  // UiMovie::Play
}

void PlayAnimation(Guest& g, UiMovie* movie, int32_t scene, int32_t animation, uint32_t with_next) {
  g.Call(sub_8211DB38, movie, scene, animation, with_next, 0u, 0u, 0u);  // UiMovie::Play
}

void PlayNamed(Guest& g, UiMovie* movie, int32_t named, uint32_t with_next, uint32_t backwards,
               uint32_t remove_at_end, uint32_t hold) {
  g.Call(sub_8211DC88, movie, named, with_next, backwards, remove_at_end, hold);  // UiMovie::PlayNamed
}

void FinishNamed(Guest& g, UiMovie* movie, int32_t named) { UiMovieFinishNamed(g, movie, named); }

void LoopNamed(UiMovie* movie, int32_t named) { UiMovieMoveNamedAnimation(movie, named, true); }

uint32_t RunMovie(Guest& g, UiMovie* movie) {
  return g.Call(sub_8211D4B8, movie, 0u);  // UiMovie::Update
}

void SetMovieText(Guest& g, UiMovie* movie, uint32_t child, uint32_t string, uint64_t a,
                  uint64_t b, uint64_t c, uint64_t d) {
  g.Call(sub_8211C3C8, movie, -1, child, string, a, b, c, d);  // UiMovie::SetText
}

void SetSceneText(Guest& g, UiMovie* movie, int32_t scene, uint32_t child, uint32_t string) {
  g.Call(sub_8211C3C8, movie, scene, child, string, 0u, 0u, 0u, 0u);  // UiMovie::SetText
}

void SetMovieNumber(Guest& g, UiMovie* movie, uint32_t child, uint32_t value) {
  g.Call(sub_8211C908, movie, -1, child, value);  // UiMovie::SetNumberText
}

void SetNodeY(UiMovie* movie, int32_t scene, int32_t child, float y) {
  UiMovieFindNode(movie, scene, child)->y = y;
}

void SetNodeColor(Guest& g, UiMovie* movie, int32_t scene, int32_t child, uint32_t color) {
  g.Call(sub_8211A788, movie, scene, child, color);  // UiMovie::SetNodeColor
}

void ResetPose(Guest& g, UiMovie* movie) {
  g.Call(sub_8211AD78, movie);  // UiMovie::ResetPose
}

void LoopLastStarted(Guest& g, UiMovie* movie) { g.Call(sub_8211DFA8, movie); }

}  // namespace game
