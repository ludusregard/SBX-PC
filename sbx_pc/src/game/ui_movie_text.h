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

// TickerText::Offset (sub_8211B9D0): a scrolling text's x. TickerText::Step
// (sub_8211BB10): counts a frame of its scroll. Both wrapped by subtick.
float TickerTextOffset(guest::Guest& g, UiMovie* movie, UiMovieTextDraw* draw);
void TickerTextStep(UiMovie* movie, int32_t text_id);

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

// The text setters (scene -1 is the live scene; child a child's index). The
// format arguments are the original's variadic ones.
MovieTextMap* UiMovieSetText(guest::Guest& g, UiMovie* movie, int32_t scene, uint32_t child,
                             uint32_t string_id, uint64_t arg0 = 0, uint64_t arg1 = 0,
                             uint64_t arg2 = 0, uint64_t arg3 = 0);  // sub_8211C3C8
void UiMovieSetCharText(guest::Guest& g, UiMovie* movie, int32_t scene, uint32_t child,
                        uint32_t string);  // sub_8211C498
void UiMovieClearText(guest::Guest& g, UiMovie* movie, int32_t scene,
                      uint32_t child);  // sub_8211C640
void UiMovieSetTextScroll(guest::Guest& g, UiMovie* movie, int32_t scene, uint32_t child,
                          uint32_t delay, float speed);  // sub_8211C6C0
MovieTextMap* UiMovieScrollText(guest::Guest& g, UiMovie* movie, int32_t scene, uint32_t child,
                                uint32_t scrolling);  // sub_8211C740
void UiMovieRestartTextScroll(guest::Guest& g, UiMovie* movie, int32_t scene,
                              uint32_t child);  // sub_8211C7C8
void UiMovieSetNumberText(guest::Guest& g, UiMovie* movie, int32_t scene, uint32_t child,
                          uint64_t value);  // sub_8211C908
void UiMovieSetNodeText(guest::Guest& g, UiMovie* movie, MovieNode* node, uint32_t string_id,
                        uint64_t arg0 = 0, uint64_t arg1 = 0, uint64_t arg2 = 0,
                        uint64_t arg3 = 0, uint64_t arg4 = 0);  // sub_8211C9B0
void UiMovieSetNodeCharText(guest::Guest& g, UiMovie* movie, MovieNode* node,
                            uint32_t string);  // sub_8211CA68
void UiMovieSetNodeNumberText(guest::Guest& g, UiMovie* movie, MovieNode* node,
                              uint64_t value);  // sub_8211CBE0
void UiMovieSetNodeTextV(guest::Guest& g, UiMovie* movie, MovieNode* node, uint32_t string_id,
                         uint32_t args);  // sub_8211CDA0
void UiMovieClearNodeText(guest::Guest& g, UiMovie* movie, MovieNode* node);  // sub_8211CE18
bool UiMovieRevealText(guest::Guest& g, UiMovie* movie, int32_t scene,
                       uint32_t child);  // sub_8211DA40
bool UiMovieHasMoreText(guest::Guest& g, UiMovie* movie, int32_t scene,
                        uint32_t child);  // sub_8211DA98
// name: a name record's address.
void UiMovieSetChildNameText(guest::Guest& g, UiMovie* movie, int32_t scene, uint32_t child,
                             uint32_t name);  // sub_8211DAF0

// Animations and the draw.
void UiMovieDraw(guest::Guest& g, UiMovie* movie);  // sub_8211D440
void UiMoviePlay(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t animation,
                 uint32_t with_next, uint32_t backwards, uint32_t remove_at_end,
                 uint32_t hold);  // sub_8211DB38
void UiMovieMoveAnimation(UiMovie* movie, int32_t scene, int32_t animation,
                          bool to_looping);  // sub_8211DDA0
void UiMovieLoop(UiMovie* movie, int32_t scene, int32_t animation);    // sub_8211DF98
void UiMovieUnloop(UiMovie* movie, int32_t scene, int32_t animation);  // sub_8211DFE8
void UiMovieLoopLast(UiMovie* movie);                                  // sub_8211DFA8
void UiMovieFinish(guest::Guest& g, UiMovie* movie, int32_t scene,
                   int32_t animation);  // sub_8211DFF8
uint32_t UiMovieRun(guest::Guest& g, UiMovie* movie, uint32_t draw_only);  // sub_8211E378
NamedAnimation* NamedAnimationConstruct(guest::Guest& g, NamedAnimation* named);  // sub_8211D3D0
NamedAnimation* NamedAnimationAssign(guest::Guest& g, NamedAnimation* to,
                                     const NamedAnimation* from);  // sub_8211E4D8

// The movie table.
bool UiMoviesOpen(guest::Guest& g, uint32_t id, uint32_t asset);  // sub_8211E9C8
void UiMoviesDeleteAll(guest::Guest& g);                          // sub_8211E530

}  // namespace game
