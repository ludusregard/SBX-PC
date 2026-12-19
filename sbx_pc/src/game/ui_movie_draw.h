// UI movie drawing: the draw context, rest pose, animations, key curves and the
// movie file's fix-ups. Nodes are in ui_movie_nodes.h, the file in ui_movies.h.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"
#include "game/ui_movie_nodes.h"

namespace game {

using guest::f32_be;
using guest::ptr;
using guest::u32_be;

// Handed down the node tree, a copy per child. UiMovie +64.
struct MovieDrawContext {
  Matrix matrix;
  MovieClip clip;
  f32_be red, green, blue, alpha;  // 0 to 1
  ptr<MovieWords> textures;        // MovieTexture pointers.
  ptr<MovieTextList> text_list;
  u32_be unknown_104;  // -1 from UiMovie::Draw.
  u32_be scaled;       // Set once a node on the way down scales.
};
GUEST_SIZE(MovieDrawContext, 112);
GUEST_OFFSET(MovieDrawContext, clip, 64);
GUEST_OFFSET(MovieDrawContext, red, 80);
GUEST_OFFSET(MovieDrawContext, textures, 96);
GUEST_OFFSET(MovieDrawContext, scaled, 108);

struct MovieAnimation;
struct MovieChunk;
struct MovieFile;
struct MovieTrackKey;
struct MovieTrackProperty;
struct XmdFile;

// UiMovie::Child (sub_82582D50)
MovieNode* Child(MovieGroup* group, uint32_t index);
// MovieChunks::Find (sub_82582CC0): searches after chunk.
MovieChunk* FindChunk(MovieChunk* chunk, uint32_t tag);

// UiMovie::SetRenderer (sub_82582E90)
void SetMovieRenderer(uint32_t renderer, uint32_t command_list);
// DrawContext::DrawContext (sub_82583028).
void InitContext(MovieDrawContext* context);
// UiMovie::Draw (sub_825850F8): draws at layer 0.
void DrawMovie(guest::Guest& g, MovieDrawContext* context, MovieGroup* scene,
               MovieWords* textures, MovieTextList* text_list, uint32_t unknown_104);
// UiMovie::DrawQuad (sub_825842E0)
void DrawQuad(guest::Guest& g, MovieQuad* quad, uint64_t key);
// UiMovie::ResetClipAfter (sub_825831B8)
void ResetClip(guest::Guest& g, uint64_t key);

// UiMovie::RestorePose (sub_82119D50): only a subtree when both groups are given.
void RestorePose(MovieGroup* live_scene, MovieGroup* rest_scene, MovieGroup* live_group,
                 MovieGroup* rest_group);

// UiMovie::TrackProperty (sub_82585560)
MovieTrackProperty* TrackProperty(guest::Guest& g, uint32_t id);
// UiMovie::ApplyAnimation (sub_82585FD8): returns whether it's still running.
bool ApplyAnimation(guest::Guest& g, MovieGroup* node, MovieAnimation* animation, double time,
                    uint32_t backwards);
// Key curves (sub_82585118, sub_82585228, sub_82585310).
int32_t EaseInteger(guest::Guest& g, const MovieTrackKey* from, const MovieTrackKey* to,
                    double t);
double CubicFloat(guest::Guest& g, const MovieTrackKey* from, const MovieTrackKey* to, double t);
int32_t CubicInteger(guest::Guest& g, const MovieTrackKey* from, const MovieTrackKey* to,
                     double t);
// The unsigned words' (sub_825851A0, sub_82585438): the low word of the result.
uint32_t EaseUnsigned(guest::Guest& g, const MovieTrackKey* from, const MovieTrackKey* to,
                      double t);
uint32_t CubicUnsigned(guest::Guest& g, const MovieTrackKey* from, const MovieTrackKey* to,
                       double t);
// TextList::Grow (sub_82584350)
void GrowTextList(guest::Guest& g, MovieTextList* list, uint32_t capacity);

// XmdFile::Entry, XmdFile::Check, MovieFile::Scene, UiMovie::FixUpFile
// (sub_825863C8, sub_825863F0, sub_825865A8, sub_825865E8).
uint32_t XmdEntry(XmdFile* file, uint32_t index);
bool CheckXmd(XmdFile* file);
MovieGroup* FileScene(MovieFile* file);
bool FixUpFile(MovieFile* file);

}  // namespace game
