// A UI movie's scene nodes (chunks of the movie file), text records and
// map, queued text items, quads and growing arrays. The movie itself, its
// file tables and animations are in ui_movies.h.

#pragma once

#include "game/fixed_list.h"
#include "game/guest_types.h"
#include "game/math.h"

namespace game {

using guest::f32_be;
using guest::i16_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// Node and chunk tags: three characters and a 0, big-endian.
constexpr uint32_t kTagGroup = 0x47525000;      // "GRP"
constexpr uint32_t kTagScene = 0x53434500;      // "SCE"
constexpr uint32_t kTagPicture = 0x50494300;    // "PIC"
constexpr uint32_t kTagPrimitive = 0x50524D00;  // "PRM"
constexpr uint32_t kTagText = 0x54585400;       // "TXT"
constexpr uint32_t kTagTransform = 0x54464D00;  // "TFM"
constexpr uint32_t kTagEnd = 0x54524D00;        // "TRM", a chunk list's end
constexpr uint32_t kTagXmd = 0x584D4400;        // "XMD"

// Screen pixels, all 0 for none. Either corner order works; the game sorts them.
struct MovieClip {
  i32_be x0;
  i32_be y0;
  i32_be x1;
  i32_be y1;
};
GUEST_SIZE(MovieClip, 16);

// MovieClip as the quads carry it.
struct MovieClip16 {
  i16_be x0;
  i16_be y0;
  i16_be x1;
  i16_be y1;
};
GUEST_SIZE(MovieClip16, 8);

// A quad vertex color, 0 to 255 each.
struct MovieColorWords {
  u32_be r, g, b, a;
};
GUEST_SIZE(MovieColorWords, 16);

// Every node's header. +12 to +83 is the pose a pose reset restores.
struct MovieNode {
  u32_be tag;
  u32_be size;  // From this chunk to the next.
  u32_be id;    // What animations name it by.
  f32_be x;     // Position.
  f32_be y;
  i32_be pivot_x;  // What it turns and scales about.
  i32_be pivot_y;
  f32_be scale_x;
  f32_be scale_y;
  f32_be rotation;  // Degrees.
  MovieClip clip;
  i32_be red, green, blue;  // 0 to 255
  f32_be alpha;             // 0 to 1
  i32_be layer;  // The file's layer offset until the load gives the drawing layer.
  u32_be size_flags;  // A text's font size (MovieTextNode::SizeFlags); not known for others.
  u32_be visible;
  char name[16];  // A scene's name (its named animations are "scene/animation").

  // Bits copied as they are.
  void SetPose(const MovieNode& from) {
    x = from.x;
    y = from.y;
    pivot_x = from.pivot_x;
    pivot_y = from.pivot_y;
    scale_x = from.scale_x;
    scale_y = from.scale_y;
    rotation = from.rotation;
    clip = from.clip;
    red = from.red;
    green = from.green;
    blue = from.blue;
    alpha = from.alpha;
    layer = from.layer;
    size_flags = from.size_flags;
    visible = from.visible;
  }
};
GUEST_SIZE(MovieNode, 100);
GUEST_OFFSET(MovieNode, id, 8);
GUEST_OFFSET(MovieNode, x, 12);
GUEST_OFFSET(MovieNode, scale_x, 28);
GUEST_OFFSET(MovieNode, clip, 40);
GUEST_OFFSET(MovieNode, red, 56);
GUEST_OFFSET(MovieNode, alpha, 68);
GUEST_OFFSET(MovieNode, layer, 72);
GUEST_OFFSET(MovieNode, size_flags, 76);
GUEST_OFFSET(MovieNode, visible, 80);

// A group's children are a range of its scene's child list; a scene's are
// in its own. A scene's 8-byte entries after +128 hold its children and animations.
struct MovieGroup {
  struct Entry {
    u32_be value;  // A pointer once the file is fixed up (an offset before).
    uint8_t unknown_4[4];
  };

  MovieNode node;
  i32_be first_child;  // In the scene's child list.
  i32_be child_count;
  u32_be children;  // A scene's: its child list's first entry.
  u32_be scene_child_count;
  u32_be animations;  // A scene's: its first animation entry.
  u32_be animation_count;
  u32_be entry_count;
  Entry entries[1];  // entry_count of them.

  Entry* EntryAt(uint32_t index) {
    return guest::Element<Entry>(guest::AddressOf(entries), index);
  }
  // Scene::Animation (sub_82582D68)
  uint32_t Animation(uint32_t index) { return EntryAt(animations + index)->value; }
};
GUEST_OFFSET(MovieGroup, first_child, 100);
GUEST_OFFSET(MovieGroup, children, 108);
GUEST_OFFSET(MovieGroup, animations, 116);
GUEST_OFFSET(MovieGroup, entry_count, 124);
GUEST_OFFSET(MovieGroup, entries, 128);

// A textured rectangle from (0, 0) to its size.
struct MoviePicture {
  struct TextureEntry {
    u32_be index;  // In the movie's textures.
    uint8_t unknown_4[12];
  };

  MovieNode node;
  f32_be width;
  f32_be height;
  u32_be texture_entry;  // Which texture entry it shows.
  uint8_t unknown_112[4];
  i32_be source_left;  // The texture's pixels it shows.
  i32_be source_top;
  i32_be source_right;
  i32_be source_bottom;
  u32_be flip_x;
  u32_be flip_y;
  u32_be textured;
  TextureEntry texture_entries[1];

  // Picture::TextureEntry (sub_82582D40)
  TextureEntry* TextureEntryAt(uint32_t index) {
    return guest::Element<TextureEntry>(guest::AddressOf(texture_entries), index);
  }
};
GUEST_OFFSET(MoviePicture, width, 100);
GUEST_OFFSET(MoviePicture, texture_entry, 108);
inline void SetPictureFrame(MovieNode* picture, uint32_t frame) {
  reinterpret_cast<MoviePicture*>(picture)->texture_entry = frame;
}
GUEST_OFFSET(MoviePicture, source_left, 116);
GUEST_OFFSET(MoviePicture, flip_x, 132);
GUEST_OFFSET(MoviePicture, textured, 140);
GUEST_OFFSET(MoviePicture, texture_entries, 144);

struct MovieVertex {
  f32_be x, y;
  i32_be red, green, blue;  // 0 to 255
  f32_be alpha;             // 0 to 1
  i32_be u, v;              // In the texture's pixels.
};
GUEST_SIZE(MovieVertex, 32);

// Texture entries come first after +128, then the vertices.
struct MoviePrimitive {
  using TextureEntry = MoviePicture::TextureEntry;

  MovieNode node;
  u32_be squared;  // Its colors squared; also the quad's blend mode.
  u32_be texture_entry;
  uint8_t unknown_108[4];
  u32_be texture_count;  // 0 for none; its vertices come after them.
  u32_be vertex_count;
  uint8_t unknown_120[8];
  TextureEntry texture_entries[1];

  // Primitive::TextureEntry (sub_82582D10)
  TextureEntry* TextureEntryAt(uint32_t index) {
    return guest::Element<TextureEntry>(guest::AddressOf(texture_entries), index);
  }
  // Primitive::Vertex (sub_82582D20)
  MovieVertex* VertexAt(uint32_t index) {
    return guest::Element<MovieVertex>(guest::AddressOf(TextureEntryAt(texture_count)), index);
  }
};
GUEST_OFFSET(MoviePrimitive, squared, 100);
GUEST_OFFSET(MoviePrimitive, texture_entry, 104);
GUEST_OFFSET(MoviePrimitive, texture_count, 112);
GUEST_OFFSET(MoviePrimitive, vertex_count, 116);
GUEST_OFFSET(MoviePrimitive, texture_entries, 128);

struct MovieTextNode {
  // The node's size flags (MovieNode::size_flags): the first set picks the
  // font's page.
  enum SizeFlags : uint32_t {
    kPage0 = 1,
    kPage1 = 2,
    kPage2 = 4,
    kPage3 = 8,
    kSmall = 16,  // Page 2 with glyphs at 0.65.
  };

  MovieNode node;
  f32_be box_width;  // The box the text is aligned in.
  f32_be box_height;
  u32_be text_id;  // In the movie's text map; 0 until it has one.
  uint8_t unknown_112[4];
  f32_be letter_spacing;
  f32_be line_spacing;
  u32_be horizontal_align;
  u32_be vertical_align;
  u32_be unknown_132;
  u32_be unknown_136;
};
GUEST_SIZE(MovieTextNode, 140);
GUEST_OFFSET(MovieTextNode, box_width, 100);
GUEST_OFFSET(MovieTextNode, text_id, 108);
GUEST_OFFSET(MovieTextNode, letter_spacing, 116);
GUEST_OFFSET(MovieTextNode, vertical_align, 128);

// Made by UiMovie::GetText.
struct MovieTextRecord {
  static constexpr uint32_t kBufferSize = 2048;

  u32_be buffer;
  u32_be scrolling;      // It scrolls (the garage's ticker).
  u32_be scroll_frames;  // Frames counted since it started (TickerText::Step).
  i32_be scroll_delay;   // Frames to wait before it scrolls.
  f32_be scroll_speed;
  u32_be page;        // The page shown (Strings::CopyPage).
  u32_be first_line;  // The page's lines skipped before the one shown first.
};
GUEST_SIZE(MovieTextRecord, 28);

struct MovieTextMap {
  struct Pair {
    i32_be id;
    ptr<MovieTextRecord> record;
  };
  static constexpr int kPairs = 128;

  Pair pairs[kPairs];
  u32_be count;
};
GUEST_SIZE(MovieTextMap, 1028);

// A text node with its draw context, drawn after the movie's nodes
// (UiMovie::DrawQueuedText).
struct MovieTextItem {
  ptr<MovieNode> node;
  uint8_t unknown_4[12];
  Matrix matrix;
  f32_be depth;
  f32_be red, green, blue, alpha;
  MovieClip clip;
  uint8_t unknown_116[12];
};
GUEST_SIZE(MovieTextItem, 128);
GUEST_OFFSET(MovieTextItem, matrix, 16);
GUEST_OFFSET(MovieTextItem, depth, 80);
GUEST_OFFSET(MovieTextItem, red, 84);
GUEST_OFFSET(MovieTextItem, clip, 100);

// One operator new[] block: the count at its start, the items 16 bytes on.
struct MovieTextList {
  static constexpr uint32_t kItems = 512;

  ptr<MovieTextItem> items;
  u32_be capacity;
  u32_be count;
};
GUEST_SIZE(MovieTextList, 12);

// A quad or primitive as the recorders take it, on the drawing function's
// stack. Vertices are three arrays of 16 bytes each.
struct MovieQuad {
  Matrix matrix;  // Identity; not read by the recorders.
  u32_be unknown_64;
  u32_be blend;  // 0 to 4; 5 and up set no blend state.
  u32_be unknown_72;
  uint8_t unknown_76[4];
  u32_be vertex_count;
  u32_be texture;  // The texture's handle, or 0 for none.
  ptr<Vector> positions;
  ptr<MovieColorWords> colors;
  ptr<Vector> texcoords;  // u and v; z and w not used.
  u32_be clipped;
  MovieClip16 clip;
  u32_be scaled;  // The context's: picks the recorders' sampler state.
};
GUEST_OFFSET(MovieQuad, blend, 68);
GUEST_OFFSET(MovieQuad, vertex_count, 80);
GUEST_OFFSET(MovieQuad, positions, 88);
GUEST_OFFSET(MovieQuad, clipped, 100);
GUEST_OFFSET(MovieQuad, clip, 104);
GUEST_OFFSET(MovieQuad, scaled, 112);

// The movie's textures: MovieTexture pointers.
struct MovieWords {
  u32_be data;
  u32_be capacity;
  u32_be count;
};
GUEST_SIZE(MovieWords, 12);

struct MovieTexture {
  u32_be texture;  // What the recorders hand the renderer.
  u32_be width;
  u32_be height;
};
GUEST_SIZE(MovieTexture, 12);

// The loaded movies' table, kUiMovieTable.
struct MoviePairs {
  struct Pair {
    i32_be key;
    u32_be value;
  };

  ptr<Pair> data;
  u32_be capacity;
  u32_be count;
};
GUEST_SIZE(MoviePairs, 12);

// ---- Used by the other movie files.

struct UiMovie;
struct AnimationSlot;
using AnimationList = FixedList<32, AnimationSlot>;

// TextItem::TextItem, ~TextItem and operator= (sub_8211A9E8, sub_8211AA98,
// sub_8211B0A0), and Quad::Quad (sub_8211AB18).
void MakeTextItem(MovieTextItem* item);
void ClearTextItem(MovieTextItem* item);
void CopyTextItem(MovieTextItem* to, const MovieTextItem* from);
void MakeQuad(MovieQuad* quad);
// TextItem's deleting destructor (sub_8211B160)
uint32_t DeleteTextItems(guest::Guest& g, MovieTextItem* items, uint32_t flags);
// TextList::TextList (sub_8211B1E8)
void MakeTextList(guest::Guest& g, MovieTextList* list);

// MovieWords::MovieWords and Append (sub_8211AFE8, sub_8211B038).
void MakeWords(guest::Guest& g, MovieWords* words);
void AppendWord(guest::Guest& g, MovieWords* words, uint32_t word);
// UiMovies::Find (sub_8211B5C0) and MoviePairs::Append (sub_8211B628).
uint32_t FindPair(MoviePairs* pairs, int32_t key);
void AppendPair(guest::Guest& g, MoviePairs* pairs, MoviePairs::Pair pair);

// TextMap::Find and Set (sub_8211B4E0, sub_8211B540).
uint32_t FindTextSlot(MovieTextMap* map, int32_t id);
void SetText(MovieTextMap* map, int32_t id, MovieTextRecord* record);
MovieTextRecord* FindText(UiMovie* movie, uint32_t id);
// UiMovie::GetText, TextString and TextPage (sub_8211B830, sub_8211B8F0,
// sub_8211B940).
MovieTextRecord* GetText(guest::Guest& g, UiMovie* movie, u32_be* id);
uint32_t TextString(UiMovie* movie, uint32_t id);
uint32_t TextPage(UiMovie* movie, uint32_t id);
// UiMovie::FreeTexts, ClearTextIds, InitAnimationLists and Unload
// (sub_8211AE60, sub_8211A890, sub_8211ABB8, sub_8211B710).
void FreeTexts(guest::Guest& g, UiMovie* movie);
void ClearTextIds(UiMovie* movie);
void InitAnimationLists(UiMovie* movie);
void Unload(guest::Guest& g, UiMovie* movie);
// UiMovie::AssignLayers (sub_8211BEE0)
void AssignLayers(guest::Guest& g, UiMovie* movie, MovieGroup* scene, MovieGroup* group,
                  uint32_t layer, bool by_bucket);

// AnimationList::RemoveAt, Get and Insert (sub_8211B250, sub_8211B468,
// sub_8211B6A0).
void RemoveAt(AnimationList* list, uint32_t position);
void GetSlot(AnimationSlot* to, AnimationList* list, uint32_t position);
AnimationSlot* InsertSlot(AnimationList* list, const AnimationSlot* slot, uint32_t position);
MovieNode* UiMovieFindNode(UiMovie* movie, int32_t sub_scene, int32_t index);

uint32_t UiMovieSwapTexture(UiMovie* movie, uint32_t index, uint32_t texture);  // sub_8211AD60

// UiMovie's node calls on a node of the live scene (`sub_scene` -1 for none):
// ResetNodeFields, ResetNode (sub_8211A300, sub_8211A3B0), SetNodeColor,
// SetNodeTexture, ShowNode, HideNode (sub_8211A788, sub_8211A8D8,
// sub_8211ADD0, sub_8211AE18: the node back), SetPictureTexture (the old
// texture back) and GetPictureTexture (sub_8211AC78, sub_8211ACF8).
void UiMovieResetNodeFields(UiMovie* movie, int32_t sub_scene, int32_t index);
void UiMovieResetNode(UiMovie* movie, int32_t sub_scene, int32_t index);
MovieNode* UiMovieSetNodeColor(UiMovie* movie, int32_t sub_scene, int32_t index, uint32_t color);
MovieNode* UiMovieSetNodeTexture(UiMovie* movie, int32_t sub_scene, int32_t index,
                                 uint32_t entry);
MovieNode* UiMovieShowNode(UiMovie* movie, int32_t sub_scene, int32_t index);
MovieNode* UiMovieHideNode(UiMovie* movie, int32_t sub_scene, int32_t index);
uint32_t UiMovieSetPictureTexture(UiMovie* movie, int32_t sub_scene, int32_t index,
                                  uint32_t texture);
uint32_t UiMovieGetPictureTexture(UiMovie* movie, int32_t sub_scene, int32_t index);
// UiMovie::SetColor (sub_8211A800): a node's color.
void UiMovieSetColor(MovieNode* node, uint32_t color);
// UiMovie::ResetPose (sub_8211AD78): the live and saved scenes back to the file's.
void UiMovieResetPose(UiMovie* movie);
// UiMovies::Reset (sub_8211AED0) and MoviePairs::MoviePairs (sub_8211B2B8).
void ResetUiMovies(guest::Guest& g);
void MakeMoviePairs(guest::Guest& g, MoviePairs* pairs);
// UiMovie::AnimationTime and NamedAnimationTime (sub_8211BBD0, sub_8211BCE8:
// -1.0 when not running) and IsNamedActive (sub_8211BDE8).
float UiMovieAnimationTime(UiMovie* movie, int32_t scene, int32_t animation);
float UiMovieNamedAnimationTime(UiMovie* movie, int32_t named);
bool UiMovieIsNamedActive(UiMovie* movie, int32_t named);

}  // namespace game
