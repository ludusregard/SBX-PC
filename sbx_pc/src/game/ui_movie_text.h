// A UI movie's queued text draw. Text records and nodes are in
// ui_movie_nodes.h, the movie in ui_movies.h.

#pragma once

#include "game/guest_types.h"
#include "game/strings.h"
#include "game/ui_movies.h"

namespace game {

using guest::u32_be;

// Built by UiMovie::DrawQueuedText; TickerText::Offset reads text_id.
struct UiMovieTextDraw {
  TextStyle style;
  u32_be text_id;
};
GUEST_OFFSET(UiMovieTextDraw, text_id, 120);

// UiMovie::DrawQueuedText (sub_8211CF58)
void DrawQueuedText(guest::Guest& g, UiMovie* movie, MovieTextList* list, uint32_t draw_only);
void UiMoviesDelete(guest::Guest& g, uint32_t id);
void UiMovieDestruct(guest::Guest& g, UiMovie* movie);
void UiMovieDrawMirror(guest::Guest& g, MoviePrimitive* node);
void UiMovieFinishAll(guest::Guest& g, UiMovie* movie);
void UiMovieFinishNamed(guest::Guest& g, UiMovie* movie, int32_t named);
bool UiMoviesIsLoaded(uint32_t id);
void UiMovieLoad(guest::Guest& g, uint32_t movie, uint32_t asset);
void UiMovieMoveNamedAnimation(UiMovie* movie, int32_t named, bool to_looping);
// The text setters' check that a node is a text: on any other node the game's
// assert spins for good, so this never returns.
void UiMovieRequireTextNode(const MovieTextNode* node);

void UiMoviePlayNamed(guest::Guest& g, UiMovie* movie, int32_t named, uint32_t with_next,
                      uint32_t backwards, uint32_t remove_at_end, uint32_t hold);  // sub_8211DC88

}  // namespace game
