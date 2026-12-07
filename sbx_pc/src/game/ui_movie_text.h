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

}  // namespace game
