// UI movie nodes, textures, texts, animation lists and unloading.
// Nothing is kept between calls.

#include "game/c_runtime.h"
#include "game/memory.h"
#include "game/render_services.h"
#include "game/ui_movie_nodes.h"

#include "base/settings.h"
#include "game/memory.h"
#include "game/strings.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movies.h"

#include <algorithm>
#include <cstdint>


namespace game {
namespace {
using game::UiMovieFindNode;

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;


// Guest addresses (writable data).
constexpr uint32_t kNoMovie = 0x826B59BC;     // UiMovies::Find's answer for a key not there.
constexpr uint32_t kNoText = 0x826B59B8;      // TextMap::Find's answer for an id not there.
constexpr uint32_t kScreenFlag = 0x826B5990;  // Cleared first by UiMovies::Reset.
// The words UiMovies::Reset clears after the table, in its order.
constexpr uint32_t kScreenWords[] = {0x826B5984, 0x826B598C, 0x826B5988, 0x826B59A0,
                                     0x826B5994, 0x826B5998, 0x826B599C};

// Read-only image data.
constexpr uint32_t kColors = 0x820083A0;     // SetNodeColor's colors: 12 bytes each.
constexpr uint32_t kEmptyText = 0x820083C4;  // An empty string.
constexpr float kNoTime = -1.0f;             // 0x82001BD8: an animation that isn't running.

// The deleting destructor's flags: an array, and freed.
constexpr uint32_t kDeleteArray = 2;
constexpr uint32_t kDeleteFree = 1;

constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kMemRelease = 0x8000;
constexpr uint32_t kPageReadWrite = 4;

constexpr int kLayerBuckets = 64;
constexpr uint32_t kBucketNodes = 64;

u32_be* Texture(UiMovie* movie, uint32_t index) {
  return Element<u32_be>(movie->textures.data, index);
}

// sub_scene -1 is the scene itself.
MovieNode* FindIn(MovieGroup* scene, int32_t sub_scene, int32_t index) {
  if (sub_scene != -1) {
    scene = reinterpret_cast<MovieGroup*>(Child(scene, uint32_t(sub_scene)));
  }
  return Child(scene, uint32_t(index));
}

u32_be* PictureTexture(UiMovie* movie, MoviePicture* picture) {
  return Texture(movie, picture->TextureEntryAt(picture->texture_entry)->index);
}

// ---- Nodes

// UiNode::CopyFields: by `to`'s tag.
void CopyNodeFields(MovieNode* to, MovieNode* from) {
  const uint32_t tag = to->tag;
  switch (tag) {
    case kTagGroup:
    case kTagPicture:
    case kTagPrimitive:
    case kTagScene:
    case kTagTransform:
    case kTagText:
      to->SetPose(*from);
      break;
  }
  if (tag == kTagPicture) {
    MoviePicture* out = reinterpret_cast<MoviePicture*>(to);
    const MoviePicture* in = reinterpret_cast<MoviePicture*>(from);
    out->width = in->width;
    out->height = in->height;
    out->texture_entry = in->texture_entry;
    std::copy(std::begin(in->unknown_112), std::end(in->unknown_112), out->unknown_112);
    out->source_left = in->source_left;
    out->source_top = in->source_top;
    out->source_right = in->source_right;
    out->source_bottom = in->source_bottom;
    out->flip_x = in->flip_x;
    out->flip_y = in->flip_y;
  } else if (tag == kTagPrimitive) {
    MoviePrimitive* out = reinterpret_cast<MoviePrimitive*>(to);
    MoviePrimitive* in = reinterpret_cast<MoviePrimitive*>(from);
    out->squared = in->squared;
    out->texture_entry = in->texture_entry;
    std::copy(std::begin(in->unknown_108), std::end(in->unknown_108), out->unknown_108);
    for (uint32_t i = 0; i < in->vertex_count; i++) {
      *out->VertexAt(i) = *in->VertexAt(i);
    }
  } else if (tag == kTagText) {
    MovieTextNode* out = reinterpret_cast<MovieTextNode*>(to);
    const MovieTextNode* in = reinterpret_cast<MovieTextNode*>(from);
    out->box_width = in->box_width;
    out->box_height = in->box_height;
    out->letter_spacing = in->letter_spacing;
    out->line_spacing = in->line_spacing;
    out->horizontal_align = in->horizontal_align;
    out->vertical_align = in->vertical_align;
    out->unknown_132 = in->unknown_132;
    out->unknown_136 = in->unknown_136;
  }
}

// UiMovie::ResetNodeFields: not the subtree.
void ResetNodeFields(UiMovie* movie, int32_t sub_scene, int32_t index) {
  MovieNode* from = FindIn(movie->file, sub_scene, index);
  MovieNode* live = FindIn(movie->live, sub_scene, index);
  MovieNode* saved = FindIn(movie->saved, sub_scene, index);
  CopyNodeFields(live, from);
  CopyNodeFields(saved, from);
}

// UiMovie::ResetNode
void ResetNode(UiMovie* movie, int32_t sub_scene, int32_t index) {
  MovieGroup* file_scene = movie->file;
  MovieGroup* live_scene = movie->live;
  MovieGroup* saved_scene = movie->saved;
  if (sub_scene != -1) {
    file_scene = reinterpret_cast<MovieGroup*>(Child(file_scene, uint32_t(sub_scene)));
    live_scene = reinterpret_cast<MovieGroup*>(Child(live_scene, uint32_t(sub_scene)));
    saved_scene = reinterpret_cast<MovieGroup*>(Child(saved_scene, uint32_t(sub_scene)));
  }
  MovieNode* from = Child(file_scene, uint32_t(index));
  MovieNode* live = Child(live_scene, uint32_t(index));
  MovieNode* saved = Child(saved_scene, uint32_t(index));
  live->SetPose(*from);
  saved->SetPose(*from);
  RestorePose(live_scene, file_scene, reinterpret_cast<MovieGroup*>(live),
              reinterpret_cast<MovieGroup*>(from));
  RestorePose(saved_scene, file_scene, reinterpret_cast<MovieGroup*>(saved),
              reinterpret_cast<MovieGroup*>(from));
}

// UiMovie::SetColor
void SetColor(MovieNode* node, uint32_t color) {
  const u32_be* rgb = Element<u32_be>(kColors, 3 * color);
  node->red = int32_t(uint32_t(rgb[0]));
  node->green = int32_t(uint32_t(rgb[1]));
  node->blue = int32_t(uint32_t(rgb[2]));
}

// UiMovie::SetLayer: 124 + 2n for the first 12, 580 + 2n up to 665 after.
void SetLayer(MovieNode* node, uint32_t number) {
  uint32_t layer;
  if (number <= 11) {
    layer = std::min((number + 62) * 2, 147u);
  } else if (number <= 43) {
    layer = std::min((number + 290) * 2, 665u);
  } else {
    layer = 665;
  }
  node->layer = int32_t(layer);
}

// UiMovie::SetNodeTexture: primitives and pictures only.
void SetTextureEntry(MovieNode* node, uint32_t entry) {
  if (node->tag == kTagPrimitive) {
    reinterpret_cast<MoviePrimitive*>(node)->texture_entry = entry;
  } else if (node->tag == kTagPicture) {
    reinterpret_cast<MoviePicture*>(node)->texture_entry = entry;
  }
}

// ---- The arrays

// Asks for 0xFFFFFFFF bytes when the size overflows.
void ReserveWords(Guest& g, MovieWords* words, uint32_t capacity) {
  if (capacity == words->capacity) {
    return;
  }
  const uint32_t bytes = capacity > 0x3FFFFFFFu ? 0xFFFFFFFFu : capacity * 4;
  const uint32_t block = memory::OperatorNewArray(g, bytes);  // operator new[]
  for (uint32_t i = 0; i < std::min(uint32_t(words->capacity), capacity); i++) {
    *Element<u32_be>(block, i) = uint32_t(*Element<u32_be>(words->data, i));
  }
  memory::OperatorDeleteArray(g, words->data);  // operator delete[]
  words->data = block;
  words->capacity = capacity;
}

void MakePairs(Guest& g, MoviePairs* pairs) {
  pairs->capacity = 64;
  const uint32_t block = memory::OperatorNewArray(g, 512u);  // operator new[]
  if (block != 0) {
    for (uint32_t i = 0; i < 64; i++) {
      MoviePairs::Pair* pair = Element<MoviePairs::Pair>(block, i);
      pair->key = 0;
      pair->value = 0;
    }
  }
  pairs->data.address = block;
}

void ReservePairs(Guest& g, MoviePairs* pairs, uint32_t capacity) {
  if (capacity == pairs->capacity) {
    return;
  }
  const uint32_t bytes = capacity > 0x1FFFFFFFu ? 0xFFFFFFFFu : capacity * 8;
  const uint32_t block = memory::OperatorNewArray(g, bytes);  // operator new[]
  if (block != 0) {
    for (uint32_t i = 0; i < capacity; i++) {
      MoviePairs::Pair* pair = Element<MoviePairs::Pair>(block, i);
      pair->key = 0;
      pair->value = 0;
    }
  }
  for (uint32_t i = 0; i < std::min(uint32_t(pairs->capacity), capacity); i++) {
    MoviePairs::Pair* to = Element<MoviePairs::Pair>(block, i);
    const MoviePairs::Pair* from = Element<MoviePairs::Pair>(pairs->data.address, i);
    to->key = int32_t(from->key);
    to->value = uint32_t(from->value);
  }
  memory::OperatorDeleteArray(g, pairs->data);  // operator delete[]
  pairs->data.address = block;
  pairs->capacity = capacity;
}

// UiMovies::Reset: at a screen's start. Table entries are marked free
// without freeing their movies.
void ResetMovies(Guest& g) {
  *At<u32_be>(kScreenFlag) = 0;
  const uint32_t command_list = g.CallVirtual(
      At<u32_be>(g.CallVirtual(At<u32_be>(*At<u32_be>(game::kRenderManager)), game::RenderManagerSlots::kScene)),
      game::RenderSceneSlots::kCommandList);
  const uint32_t renderer = g.CallVirtual(
      At<u32_be>(g.CallVirtual(At<u32_be>(*At<u32_be>(game::kRenderManager)), game::RenderManagerSlots::kScene)),
      game::RenderSceneSlots::kRenderQueue);
  SetMovieRenderer(renderer, command_list);
  MoviePairs* table = At<MoviePairs>(kUiMovieTable);
  for (uint32_t i = 0; i < table->count; i++) {
    MoviePairs::Pair* pair = Element<MoviePairs::Pair>(table->data.address, i);
    pair->key = -1;
    pair->value = 0;
  }
  for (uint32_t address : kScreenWords) {
    *At<u32_be>(address) = 0;
  }
}

// ---- Animation lists

// The looping list is searched before the queue.
template <typename Match>
AnimationSlot* FindSlot(UiMovie* movie, Match matches) {
  for (AnimationList* list : {&movie->looping, &movie->queue}) {
    const uint32_t count = uint32_t(int32_t(list->count));
    for (uint32_t i = 0; i < count; i++) {
      AnimationSlot* slot = list->ItemAtPosition(i);
      if (matches(*slot)) {
        return slot;
      }
    }
  }
  return nullptr;
}

float AnimationTime(AnimationSlot* slot) { return slot != nullptr ? float(slot->time) : kNoTime; }

}  // namespace

// ---- Text items and quads

// TextItem::TextItem
void MakeTextItem(MovieTextItem* item) {
  item->matrix = Identity();
  item->depth = 0.0f;
  item->node = nullptr;
  item->red = 0.0f;
  item->green = 0.0f;
  item->blue = 0.0f;
  item->alpha = 0.0f;
}

// TextItem::~TextItem
void ClearTextItem(MovieTextItem* item) {
  item->depth = 0.0f;
  item->node = nullptr;
  item->matrix = Identity();
}

// TextItem::operator=: all but +4 to +15 and +116 on.
void CopyTextItem(MovieTextItem* to, const MovieTextItem* from) {
  to->node = from->node;
  to->matrix = from->matrix;
  to->depth = from->depth;
  to->red = from->red;
  to->green = from->green;
  to->blue = from->blue;
  to->alpha = from->alpha;
  to->clip = from->clip;
}

// Quad::Quad
void MakeQuad(MovieQuad* quad) {
  quad->matrix = Identity();
  quad->unknown_64 = 0;
  quad->blend = 0;
  quad->unknown_72 = 2;
}

// TextItem's deleting destructor. An array block holds its count in the
// first word and the items 16 bytes on.
uint32_t DeleteTextItems(Guest& g, MovieTextItem* items, uint32_t flags) {
  if ((flags & kDeleteArray) != 0) {
    const uint32_t block = AddressOf(items) - 16;
    const int32_t count = int32_t(uint32_t(*At<u32_be>(block)));
    for (int32_t i = count - 1; i >= 0; i--) {
      ClearTextItem(Element<MovieTextItem>(AddressOf(items), uint32_t(i)));
    }
    if ((flags & kDeleteFree) != 0) {
      memory::OperatorDeleteArray(g, block);  // operator delete[]
    }
    return block;
  }
  ClearTextItem(items);
  if ((flags & kDeleteFree) != 0) {
    memory::OperatorDelete(g, items);  // operator delete
  }
  return AddressOf(items);
}

// TextList::TextList: the count is set by the movie's constructor.
void MakeTextList(Guest& g, MovieTextList* list) {
  constexpr uint32_t kBlock = 16 + MovieTextList::kItems * sizeof(MovieTextItem);
  list->capacity = MovieTextList::kItems;
  const uint32_t block = memory::OperatorNewArray(g, kBlock);  // operator new[]
  uint32_t items = 0;
  if (block != 0) {
    items = block + 16;
    *At<u32_be>(block) = MovieTextList::kItems;
    for (uint32_t i = 0; i < MovieTextList::kItems; i++) {
      MakeTextItem(Element<MovieTextItem>(items, i));
    }
  }
  list->items.address = items;
}

// ---- The arrays

void MakeWords(Guest& g, MovieWords* words) {
  words->capacity = 512;
  words->data = memory::OperatorNewArray(g, 2048u);  // operator new[]
  words->count = 0;
}

void AppendWord(Guest& g, MovieWords* words, uint32_t word) {
  if (words->count >= words->capacity) {
    ReserveWords(g, words, words->capacity * 2);
  }
  const uint32_t index = words->count;
  words->count = index + 1;
  *Element<u32_be>(words->data, index) = word;
}

void AppendPair(Guest& g, MoviePairs* pairs, MoviePairs::Pair pair) {
  if (pairs->count >= pairs->capacity) {
    ReservePairs(g, pairs, pairs->capacity * 2);
  }
  const uint32_t index = pairs->count;
  pairs->count = index + 1;
  *Element<MoviePairs::Pair>(pairs->data.address, index) = pair;
}

// UiMovies::Find: kNoMovie (a word of 0) for a missing key.
uint32_t FindPair(MoviePairs* pairs, int32_t key) {
  const uint32_t count = pairs->count;
  for (uint32_t i = 0; i < count; i++) {
    MoviePairs::Pair* pair = Element<MoviePairs::Pair>(pairs->data.address, i);
    if (pair->key == key) {
      return AddressOf(&pair->value);
    }
  }
  return kNoMovie;
}

// TextMap::Find: kNoText (a word of 0) for a missing id.
uint32_t FindTextSlot(MovieTextMap* map, int32_t id) {
  const uint32_t count = map->count;
  for (uint32_t i = 0; i < count; i++) {
    if (map->pairs[i].id == id) {
      return AddressOf(&map->pairs[i].record);
    }
  }
  return kNoText;
}

// TextMap::Set: no check against the map's 128 pairs, as in the game; the
// count is stored before the pair, so a 129th lands on it.
void SetText(MovieTextMap* map, int32_t id, MovieTextRecord* record) {
  const uint32_t count = map->count;
  for (uint32_t i = 0; i < map->count; i++) {
    if (map->pairs[i].id == id) {
      map->pairs[i].record = record;
      return;
    }
  }
  map->count = count + 1;
  MovieTextMap::Pair* pair = Element<MovieTextMap::Pair>(AddressOf(map->pairs), count);
  pair->id = id;
  pair->record = record;
}

// A missing id reads kNoText's word as its record, as the game does.
MovieTextRecord* FindText(UiMovie* movie, uint32_t id) {
  return At<MovieTextRecord>(*At<u32_be>(FindTextSlot(&movie->text_map, int32_t(id))));
}

// ---- The movie's texts and textures

// UiMovie::FreeTexts: the map's ids stay.
void FreeTexts(Guest& g, UiMovie* movie) {
  MovieTextMap& map = movie->text_map;
  for (uint32_t i = 0; i < map.count; i++) {
    memory::FreeVirtual(g, map.pairs[i].record->buffer, 0u, kMemRelease);  // VirtualFree
    memory::OperatorDelete(g, map.pairs[i].record);                      // operator delete
  }
  map.count = 0;
}

// UiMovie::GetText: the caller stores a new record in the map.
MovieTextRecord* GetText(Guest& g, UiMovie* movie, u32_be* id) {
  if (*id == 0) {
    *id = movie->text_map.count + 1;
  }
  MovieTextRecord* record = FindText(movie, *id);
  if (record != nullptr) {
    return record;
  }
  record = At<MovieTextRecord>(memory::OperatorNew(g, uint32_t(sizeof(MovieTextRecord))));
  const uint32_t buffer = memory::AllocateVirtual(g, 0u, MovieTextRecord::kBufferSize, kMemCommit,
                                 kPageReadWrite);  // VirtualAlloc
  record->buffer = buffer;
  game::crt::FillMemory(buffer, 0u, MovieTextRecord::kBufferSize);  // memset
  record->scroll_speed = 0.0f;
  record->scrolling = 0;
  record->scroll_frames = 0;
  record->scroll_delay = 0;
  record->page = 0;
  record->first_line = 0;
  return record;
}

// UiMovie::TextString
uint32_t TextString(UiMovie* movie, uint32_t id) {
  const MovieTextRecord* record = FindText(movie, id);
  return record != nullptr ? uint32_t(record->buffer) : kEmptyText;
}

// UiMovie::TextPage
uint32_t TextPage(UiMovie* movie, uint32_t id) {
  const MovieTextRecord* record = FindText(movie, id);
  return record != nullptr ? uint32_t(record->page) : 0;
}

// UiMovie::ClearTextIds
void ClearTextIds(UiMovie* movie) {
  MovieNode* chunk = &movie->live->node;
  while (chunk->tag != kTagEnd) {
    chunk = At<MovieNode>(AddressOf(chunk) + chunk->size);
    if (chunk->tag == kTagText) {
      reinterpret_cast<MovieTextNode*>(chunk)->text_id = 0;
    }
  }
}

// UiMovie::InitAnimationLists
void InitAnimationLists(UiMovie* movie) {
  for (u32_be& copy : movie->file_copies) {
    copy = 0;
  }
  movie->texture_set = 0;
  movie->live = nullptr;
  movie->saved = nullptr;
  movie->file = nullptr;
  movie->loaded = 0;
  movie->queue.Reset();
  movie->looping.Reset();
}

// UiMovie::Unload
void Unload(Guest& g, UiMovie* movie) {
  for (u32_be& copy : movie->file_copies) {
    memory::FreeVirtual(g, copy, 0u, kMemRelease);  // VirtualFree
  }
  movie->live = nullptr;
  movie->saved = nullptr;
  movie->file = nullptr;
  MovieWords& textures = movie->textures;
  while (textures.count != 0) {
    const uint32_t index = textures.count - 1;
    textures.count = index;
    MovieTexture* entry = At<MovieTexture>(*Element<u32_be>(textures.data, index));
    if (entry != nullptr) {
      entry->texture = 0;
      entry->width = 0;
      entry->height = 0;
      memory::OperatorDelete(g, entry);  // operator delete
    }
  }
  // The game copies each queued item out and destroys the copy, which only
  // touches its stack.
  movie->texts.count = 0;
  if (movie->texture_set != 0) {
    ReleaseXpr(g, &movie->texture_set);
  }
  movie->texture_set = 0;
  movie->loaded = 0;
  FreeTexts(g, movie);
}

// UiMovie::AssignLayers' buckets of children, on its frame.
struct LayerBucket {
  u32_be nodes[kBucketNodes];
  u32_be count;
};
GUEST_SIZE(LayerBucket, 260);

// UiMovie::AssignLayers: children bucketed by layer offset (at most 63),
// last child first. The buckets sit on the original's frame and aren't
// checked: a negative offset or a 65th child in a bucket writes outside them
// (the 65th over its bucket's count), as in the game.
void AssignLayers(Guest& g, UiMovie* movie, MovieGroup* scene, MovieGroup* group, uint32_t layer,
                  bool by_bucket) {
  constexpr uint32_t kFrameBytes = 16800;
  constexpr uint32_t kBucketsAt = 80;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  const uint32_t buckets = frame.Local(kBucketsAt);
  auto bucket_at = [&](int32_t offset) {
    return guest::Element<LayerBucket>(buckets, uint32_t(offset));
  };
  for (int k = 0; k < kLayerBuckets; k++) {
    bucket_at(k)->count = 0;
  }
  for (int32_t i = group->first_child + group->child_count - 1; i >= group->first_child; i--) {
    MovieNode* child = Child(scene, uint32_t(i));
    LayerBucket* bucket = bucket_at(std::min(int32_t(child->layer), kLayerBuckets - 1));
    const uint32_t count = bucket->count;
    bucket->count = count + 1;
    *guest::Element<u32_be>(AddressOf(bucket->nodes), count) = AddressOf(child);
  }
  for (int k = 0; k < kLayerBuckets; k++) {
    LayerBucket* bucket = bucket_at(k);
    const uint32_t count = bucket->count;
    for (uint32_t j = 0; j < count; j++) {
      MovieNode* node = At<MovieNode>(*guest::Element<u32_be>(AddressOf(bucket->nodes), j));
      if (by_bucket) {
        layer = uint32_t(k);
      }
      switch (uint32_t(node->tag)) {
        case kTagGroup:
          AssignLayers(g, movie, scene, reinterpret_cast<MovieGroup*>(node), layer, false);
          break;
        case kTagScene:
          AssignLayers(g, movie, reinterpret_cast<MovieGroup*>(node),
                       reinterpret_cast<MovieGroup*>(node), layer, false);
          break;
        case kTagPicture:
        case kTagPrimitive:
        case kTagText:
          SetLayer(node, layer);
          break;
      }
    }
  }
}

// ---- Animation lists

// AnimationList::RemoveAt
void RemoveAt(AnimationList* list, uint32_t position) {
  i16_be* link = position == 0 ? &list->head : &list->Walk(position - 1)->next;
  const int16_t taken = *link;
  AnimationList::Node* node = list->NodeAt(taken);
  *link = int16_t(node->next);
  node->next = int16_t(list->free_head);
  list->free_head = taken;
  list->count = int16_t(list->count - 1);
}

// AnimationList::Get
void GetSlot(AnimationSlot* to, AnimationList* list, uint32_t position) {
  *to = *list->ItemAtPosition(position);
}

// AnimationList::Insert: position is its low 16 bits.
AnimationSlot* InsertSlot(AnimationList* list, const AnimationSlot* slot, uint32_t position) {
  list->Link(int16_t(position));
  AnimationSlot* to = list->ItemAtPosition(position);
  *to = *slot;
  return to;
}

// UiMovie::FindNode (sub_8211A748): a node of the live scene.
MovieNode* UiMovieFindNode(UiMovie* movie, int32_t sub_scene, int32_t index) {
  return FindIn(movie->live, sub_scene, index);
}

// UiMovie::SwapTexture: returns the old texture.
uint32_t UiMovieSwapTexture(UiMovie* movie, uint32_t index, uint32_t texture) {
  u32_be* slot = Texture(movie, index);
  const uint32_t old = *slot;
  *slot = texture;
  return old;
}

void UiMovieResetNodeFields(UiMovie* movie, int32_t sub_scene, int32_t index) {
  ResetNodeFields(movie, sub_scene, index);
}

void UiMovieResetNode(UiMovie* movie, int32_t sub_scene, int32_t index) {
  ResetNode(movie, sub_scene, index);
}

MovieNode* UiMovieSetNodeColor(UiMovie* movie, int32_t sub_scene, int32_t index, uint32_t color) {
  MovieNode* node = UiMovieFindNode(movie, sub_scene, index);
  SetColor(node, color);
  return node;
}

void UiMovieSetColor(MovieNode* node, uint32_t color) { SetColor(node, color); }

MovieNode* UiMovieSetNodeTexture(UiMovie* movie, int32_t sub_scene, int32_t index,
                                 uint32_t entry) {
  MovieNode* node = UiMovieFindNode(movie, sub_scene, index);
  SetTextureEntry(node, entry);
  return node;
}

uint32_t UiMovieSetPictureTexture(UiMovie* movie, int32_t sub_scene, int32_t index,
                                  uint32_t texture) {
  MoviePicture* picture = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, sub_scene, index));
  const uint32_t old = *PictureTexture(movie, picture);
  *PictureTexture(movie, picture) = texture;
  return old;
}

uint32_t UiMovieGetPictureTexture(UiMovie* movie, int32_t sub_scene, int32_t index) {
  MoviePicture* picture = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, sub_scene, index));
  return *PictureTexture(movie, picture);
}

void UiMovieResetPose(UiMovie* movie) {
  RestorePose(movie->live, movie->file, nullptr, nullptr);
  RestorePose(movie->saved, movie->file, nullptr, nullptr);
}

MovieNode* UiMovieShowNode(UiMovie* movie, int32_t sub_scene, int32_t index) {
  MovieNode* node = UiMovieFindNode(movie, sub_scene, index);
  node->visible = 1;
  return node;
}

MovieNode* UiMovieHideNode(UiMovie* movie, int32_t sub_scene, int32_t index) {
  MovieNode* node = UiMovieFindNode(movie, sub_scene, index);
  node->visible = 0;
  return node;
}

void ResetUiMovies(Guest& g) { ResetMovies(g); }

void MakeMoviePairs(Guest& g, MoviePairs* pairs) { MakePairs(g, pairs); }

float UiMovieAnimationTime(UiMovie* movie, int32_t scene, int32_t animation) {
  return AnimationTime(FindSlot(movie, [&](const AnimationSlot& s) {
    return s.scene_index == scene && s.index == animation;
  }));
}

float UiMovieNamedAnimationTime(UiMovie* movie, int32_t named) {
  return AnimationTime(
      FindSlot(movie, [&](const AnimationSlot& s) { return s.named_index == named; }));
}

bool UiMovieIsNamedActive(UiMovie* movie, int32_t named) {
  return FindSlot(movie, [&](const AnimationSlot& s) { return s.named_index == named; }) !=
         nullptr;
}

}  // namespace game

using namespace game;

#define SBX_UI_MOVIE_NODES_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                  \
  Guest g(ctx, base);

// Adapters: r3 is the movie (or the object named). A node is r4, a
// sub-scene's index in the live scene or -1, and r5, its index there.

// UiNode::CopyFields: r4 gets r5's fields.
extern "C" GUEST_FUNC(sub_8211A078) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211A078)
  CopyNodeFields(At<MovieNode>(ctx.r4.u32), At<MovieNode>(ctx.r5.u32));
}

// UiMovie::ResetNodeFields
extern "C" GUEST_FUNC(sub_8211A300) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211A300)
  UiMovieResetNodeFields(At<UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32);
}

// UiMovie::ResetNode
extern "C" GUEST_FUNC(sub_8211A3B0) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211A3B0)
  UiMovieResetNode(At<UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32);
}

// UiMovie::FindNode
extern "C" GUEST_FUNC(sub_8211A748) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211A748)
  ctx.r3.u64 = AddressOf(UiMovieFindNode(At<UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32));
}

// UiMovie::SetNodeColor
extern "C" GUEST_FUNC(sub_8211A788) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211A788)
  ctx.r3.u64 =
      AddressOf(UiMovieSetNodeColor(At<UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.u32));
}

// UiMovie::SetColor: r3 is left as is; a caller reads it on.
extern "C" GUEST_FUNC(sub_8211A800) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211A800)
  UiMovieSetColor(At<MovieNode>(ctx.r4.u32), ctx.r5.u32);
}

// UiMovie::SetLayer
extern "C" GUEST_FUNC(sub_8211A830) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211A830)
  SetLayer(At<MovieNode>(ctx.r4.u32), ctx.r5.u32);
}

// UiMovie::ClearTextIds
extern "C" GUEST_FUNC(sub_8211A890) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211A890)
  ClearTextIds(At<UiMovie>(ctx.r3.u32));
}

// UiMovie::SetNodeTexture
extern "C" GUEST_FUNC(sub_8211A8D8) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211A8D8)
  ctx.r3.u64 = AddressOf(
      UiMovieSetNodeTexture(At<UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.u32));
}

// MovieWords::Reserve
extern "C" GUEST_FUNC(sub_8211A958) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211A958)
  ReserveWords(g, At<MovieWords>(ctx.r3.u32), ctx.r4.u32);
}

// TextItem::TextItem
extern "C" GUEST_FUNC(sub_8211A9E8) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211A9E8)
  MakeTextItem(At<MovieTextItem>(ctx.r3.u32));
}

// TextItem::~TextItem
extern "C" GUEST_FUNC(sub_8211AA98) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211AA98)
  ClearTextItem(At<MovieTextItem>(ctx.r3.u32));
}

// Quad::Quad
extern "C" GUEST_FUNC(sub_8211AB18) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211AB18)
  MakeQuad(At<MovieQuad>(ctx.r3.u32));
}

// UiMovie::InitAnimationLists: r3 is left as is; a caller reads it.
extern "C" GUEST_FUNC(sub_8211ABB8) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211ABB8)
  InitAnimationLists(At<UiMovie>(ctx.r3.u32));
}

// UiMovie::SetPictureTexture: returns the old texture.
extern "C" GUEST_FUNC(sub_8211AC78) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211AC78)
  ctx.r3.u64 =
      UiMovieSetPictureTexture(At<UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.u32);
}

// UiMovie::GetPictureTexture
extern "C" GUEST_FUNC(sub_8211ACF8) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211ACF8)
  ctx.r3.u64 = UiMovieGetPictureTexture(At<UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32);
}

// UiMovie::SwapTexture: returns the old texture.
extern "C" GUEST_FUNC(sub_8211AD60) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211AD60)
  ctx.r3.u64 = UiMovieSwapTexture(At<UiMovie>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// UiMovie::ResetPose
extern "C" GUEST_FUNC(sub_8211AD78) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211AD78)
  UiMovieResetPose(At<UiMovie>(ctx.r3.u32));
}

// UiMovie::ShowNode and HideNode
extern "C" GUEST_FUNC(sub_8211ADD0) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211ADD0)
  ctx.r3.u64 = AddressOf(UiMovieShowNode(At<UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32));
}

extern "C" GUEST_FUNC(sub_8211AE18) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211AE18)
  ctx.r3.u64 = AddressOf(UiMovieHideNode(At<UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32));
}

// UiMovie::FreeTexts
extern "C" GUEST_FUNC(sub_8211AE60) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211AE60)
  FreeTexts(g, At<UiMovie>(ctx.r3.u32));
}

// UiMovies::Reset
extern "C" GUEST_FUNC(sub_8211AED0) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211AED0)
  ResetUiMovies(g);
}

// MovieWords::MovieWords
extern "C" GUEST_FUNC(sub_8211AFE8) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211AFE8)
  const uint32_t words = ctx.r3.u32;
  MakeWords(g, At<MovieWords>(words));
  ctx.r3.u64 = words;
}

// MovieWords::Append
extern "C" GUEST_FUNC(sub_8211B038) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B038)
  AppendWord(g, At<MovieWords>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// TextItem::operator=
extern "C" GUEST_FUNC(sub_8211B0A0) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B0A0)
  CopyTextItem(At<MovieTextItem>(ctx.r3.u32), At<MovieTextItem>(ctx.r4.u32));
}

// TextItem's deleting destructor
extern "C" GUEST_FUNC(sub_8211B160) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B160)
  ctx.r3.u64 = DeleteTextItems(g, At<MovieTextItem>(ctx.r3.u32), ctx.r4.u32);
}

// TextList::TextList
extern "C" GUEST_FUNC(sub_8211B1E8) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B1E8)
  const uint32_t list = ctx.r3.u32;
  MakeTextList(g, At<MovieTextList>(list));
  ctx.r3.u64 = list;
}

// AnimationList::RemoveAt
extern "C" GUEST_FUNC(sub_8211B250) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B250)
  RemoveAt(At<AnimationList>(ctx.r3.u32), ctx.r4.u32);
}

// MoviePairs::MoviePairs
extern "C" GUEST_FUNC(sub_8211B2B8) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B2B8)
  const uint32_t pairs = ctx.r3.u32;
  MakeMoviePairs(g, At<MoviePairs>(pairs));
  ctx.r3.u64 = pairs;
}

// MoviePairs::Reserve
extern "C" GUEST_FUNC(sub_8211B330) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B330)
  ReservePairs(g, At<MoviePairs>(ctx.r3.u32), ctx.r4.u32);
}

// AnimationList::LinkFree
extern "C" GUEST_FUNC(sub_8211B400) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B400)
  At<AnimationList>(ctx.r3.u32)->Link(int16_t(ctx.r4.u32));
}

// AnimationList::Get: r3 is the slot copied to.
extern "C" GUEST_FUNC(sub_8211B468) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B468)
  GetSlot(At<AnimationSlot>(ctx.r3.u32), At<AnimationList>(ctx.r4.u32), ctx.r5.u32);
}

// TextMap::Set: r3 is left as is; callers read it on.
extern "C" GUEST_FUNC(sub_8211B540) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B540)
  SetText(At<MovieTextMap>(ctx.r3.u32), *At<i32_be>(ctx.r4.u32),
          At<MovieTextRecord>(*At<u32_be>(ctx.r5.u32)));
}

// TextMap::Find
extern "C" GUEST_FUNC(sub_8211B4E0) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B4E0)
  ctx.r3.u64 = FindTextSlot(At<MovieTextMap>(ctx.r3.u32), *At<i32_be>(ctx.r4.u32));
}

// UiMovies::Find
extern "C" GUEST_FUNC(sub_8211B5C0) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B5C0)
  ctx.r3.u64 = FindPair(At<MoviePairs>(ctx.r3.u32), *At<i32_be>(ctx.r4.u32));
}

// MoviePairs::Append
extern "C" GUEST_FUNC(sub_8211B628) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B628)
  AppendPair(g, At<MoviePairs>(ctx.r3.u32), *At<MoviePairs::Pair>(ctx.r4.u32));
}

// AnimationList::Insert
extern "C" GUEST_FUNC(sub_8211B6A0) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B6A0)
  ctx.r3.u64 = AddressOf(
      InsertSlot(At<AnimationList>(ctx.r3.u32), At<AnimationSlot>(ctx.r4.u32), ctx.r5.u32));
}

// UiMovie::Unload
extern "C" GUEST_FUNC(sub_8211B710) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B710)
  Unload(g, At<UiMovie>(ctx.r3.u32));
}

// UiMovie::GetText
extern "C" GUEST_FUNC(sub_8211B830) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B830)
  ctx.r3.u64 = AddressOf(GetText(g, At<UiMovie>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)));
}

// UiMovie::TextString
extern "C" GUEST_FUNC(sub_8211B8F0) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B8F0)
  ctx.r3.u64 = TextString(At<UiMovie>(ctx.r3.u32), ctx.r4.u32);
}

// UiMovie::TextPage
extern "C" GUEST_FUNC(sub_8211B940) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211B940)
  ctx.r3.u64 = TextPage(At<UiMovie>(ctx.r3.u32), ctx.r4.u32);
}

// UiMovie::AnimationTime: -1.0 when not running.
extern "C" GUEST_FUNC(sub_8211BBD0) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211BBD0)
  ctx.f1.f64 = double(UiMovieAnimationTime(At<UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32));
}

// UiMovie::NamedAnimationTime
extern "C" GUEST_FUNC(sub_8211BCE8) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211BCE8)
  ctx.f1.f64 = double(UiMovieNamedAnimationTime(At<UiMovie>(ctx.r3.u32), ctx.r4.s32));
}

// UiMovie::IsNamedActive
extern "C" GUEST_FUNC(sub_8211BDE8) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211BDE8)
  ctx.r3.u64 = UiMovieIsNamedActive(At<UiMovie>(ctx.r3.u32), ctx.r4.s32) ? 1 : 0;
}

// UiMovie::AssignLayers
extern "C" GUEST_FUNC(sub_8211BEE0) {
  SBX_UI_MOVIE_NODES_FALLBACK(sub_8211BEE0)
  AssignLayers(g, At<UiMovie>(ctx.r3.u32), At<MovieGroup>(ctx.r4.u32), At<MovieGroup>(ctx.r5.u32),
               ctx.r6.u32, ctx.r7.u32 != 0);
}
