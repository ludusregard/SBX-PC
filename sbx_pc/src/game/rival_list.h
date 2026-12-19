// The rival list (the build screen, TXR_MenuRivalList) and the UI movie text
// helpers only it uses (--native_car_screens). Its data is car_makers.h's
// RivalListScreen.

#pragma once

#include "game/car_makers.h"
#include "game/guest_types.h"
#include "game/stand_models.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"

namespace game {

// Strings::CountLines (sub_821088F8): 1 plus the line breaks before the end
// or the first 0xFFD1.
uint32_t CountLines(const guest::u16_be* text);

// A text child of the movie's live scene (scene -1) or of one of its scenes.
// UiMovie::SetFirstLine (sub_8211C540) and FirstLine (sub_8211C5C8): the
// text's first line shown.
void UiMovieSetFirstLine(guest::Guest& g, UiMovie* movie, int32_t scene, uint32_t child,
                         uint32_t line);
uint32_t UiMovieFirstLine(guest::Guest& g, UiMovie* movie, int32_t scene, uint32_t child);
// UiMovie::LineCount (sub_8211C850): the lines of the text's page.
uint32_t UiMovieLineCount(guest::Guest& g, UiMovie* movie, int32_t scene, uint32_t child);
// UiMovie::ScrollNodeText (sub_8211CE88) and ResetNodeTextScroll
// (sub_8211CEF0): a text node's ticker on or off, and its count restarted.
void UiMovieScrollNodeText(guest::Guest& g, UiMovie* movie, MovieTextNode* node,
                           uint32_t scrolling);
void UiMovieResetNodeTextScroll(guest::Guest& g, UiMovie* movie, MovieTextNode* node);

// GarageLights::SetMode (sub_82179818): 0 the stand's colors from the light
// table, 1 dark; other modes change nothing.
void GarageLightsSetMode(GarageLights* lights, int32_t mode);
// GarageStage::SetDark (sub_8217AFB0)
void GarageStageSetDark(GarageStageHolder* holder, int32_t dark);

}  // namespace game
