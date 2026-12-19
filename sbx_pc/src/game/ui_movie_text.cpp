// UI movie text setters, animation starts and finishes, the draw, and the
// movie table (--native_ui_movies, defined in ui_movies.cpp). UiMovie::Update
// and the ticker text's step and offset go through Guest::Call because
// subtick wraps them. Nothing is kept between calls.

#include "base/float_convert.h"
#include "game/race_camera.h"
#include "game/ui_movie_text.h"

#include "base/settings.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/std_types.h"
#include "game/ui_movies.h"
#include "hooks/intro_movie.h"
#include "hooks/native_calls.h"
#include "subtick/ui_samples.h"

#include <bit>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <thread>

SBX_SETTING_DECLARE(bool, native_ui_movies);

namespace game {
namespace {
using game::UiMovieMoveNamedAnimation;
using game::UiMovieLoad;
using game::UiMoviesIsLoaded;
using game::UiMovieFinishNamed;
using game::UiMovieFinishAll;
using game::UiMovieDrawMirror;
using game::UiMovieDestruct;
using game::UiMoviesDelete;

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::StackFrame;

bool On() { return SBX_GET(native_ui_movies); }

// The read-only float the starts and finishes load (0x82000A24).
constexpr float kZero = 0.0f;
// A scrolling text's speed (0x820021B8) and the frames it waits first.
constexpr float kScrollSpeed = 4.0f;
constexpr uint32_t kScrollDelay = 45;
// The game's string ids for a number: 8 for 0, 9 for any other.
constexpr uint32_t kStringZero = 8;
constexpr uint32_t kStringNumber = 9;
// UiMovie::OnLoaded (sub_8211E6C0), the movie file's load callback.
constexpr uint32_t kOnLoaded = 0x8211E6C0;
// VirtualAlloc's MEM_COMMIT and PAGE_READWRITE; VirtualFree's MEM_RELEASE.
constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kPageReadWrite = 4;
constexpr uint32_t kMemRelease = 0x8000;

uint32_t StringTableAddress() { return *At<u32_be>(kStringTable); }
MoviePairs* MovieTable() { return At<MoviePairs>(kUiMovieTable); }

// --- Nodes and texts ---

// scene -1 is the live scene itself.
MovieTextNode* FindNode(UiMovie* movie, int32_t scene, uint32_t child) {
  MovieGroup* parent = movie->live;
  if (scene != -1) {
    parent = reinterpret_cast<MovieGroup*>(Child(parent, uint32_t(scene)));
  }
  return reinterpret_cast<MovieTextNode*>(Child(parent, child));
}

MovieTextRecord* ClearedText(Guest& g, UiMovie* movie, MovieTextNode* node) {
  MovieTextRecord* text = GetText(g, movie, &node->text_id);
  g.Call(sub_8258C950, text->buffer, 0u, MovieTextRecord::kBufferSize);  // memset
  return text;
}

// Reads text_id again: GetText may have just given it one.
void MapText(UiMovie* movie, const MovieTextNode* node, MovieTextRecord* text) {
  SetText(&movie->text_map, int32_t(uint32_t(node->text_id)), text);
}

// UiMovie::SetNodeText (sub_8211C9B0) and SetText's work.
void FormatText(Guest& g, UiMovie* movie, MovieTextNode* node, uint32_t string_id,
                uint32_t args) {
  MovieTextRecord* text = ClearedText(g, movie, node);
  text->page = 0;
  StringsFormatV(g, StringTableAddress(), text->buffer, string_id & 0xFFFF, args);
  MapText(movie, node, text);
}

// UiMovie::SetNodeTextV (sub_8211CDA0): no page reset.
void FormatTextV(Guest& g, UiMovie* movie, MovieTextNode* node, uint32_t string_id,
                 uint32_t args) {
  MovieTextRecord* text = ClearedText(g, movie, node);
  StringsFormatV(g, StringTableAddress(), text->buffer, string_id & 0xFFFF, args);
  MapText(movie, node, text);
}

void SetCharText(Guest& g, UiMovie* movie, MovieTextNode* node, uint32_t string) {
  MovieTextRecord* text = ClearedText(g, movie, node);
  game::FontFromMultibyte(g, text->buffer, string);
  MapText(movie, node, text);
}

// The whole register goes on, as the original hands it. The va_list is on
// the guest stack: Strings::Format reads its arguments by guest address.
void SetNumberText(Guest& g, UiMovie* movie, MovieTextNode* node, uint64_t value) {
  StackFrame frame(g.ctx, 96);
  const uint32_t args = frame.Local(80);
  MovieTextRecord* text = ClearedText(g, movie, node);
  const bool zero = int32_t(uint32_t(value)) == 0;
  *At<guest::be<uint64_t>>(args) = zero ? 0 : value;
  StringsFormat(g, StringTableAddress(), text->buffer, zero ? kStringZero : kStringNumber, args);
  MapText(movie, node, text);
}

// UiMovie::ClearText (sub_8211C640)
void ClearText(Guest& g, UiMovie* movie, MovieTextNode* node) {
  MovieTextRecord* text = ClearedText(g, movie, node);
  text->scroll_frames = 0;
  MapText(movie, node, text);
}

// UiMovie::ClearNodeText (sub_8211CE18)
void ClearNodeText(Guest& g, UiMovie* movie, MovieTextNode* node) {
  MapText(movie, node, ClearedText(g, movie, node));
}

// sub_8211C6C0
void SetScrollSpeed(Guest& g, UiMovie* movie, MovieTextNode* node, uint32_t delay, float speed) {
  MovieTextRecord* text = GetText(g, movie, &node->text_id);
  text->scroll_delay = int32_t(delay);
  text->scroll_speed = speed;
  MapText(movie, node, text);
}

// UiMovie::ScrollText (sub_8211C740)
void ScrollText(Guest& g, UiMovie* movie, MovieTextNode* node, uint32_t scrolling) {
  MovieTextRecord* text = GetText(g, movie, &node->text_id);
  text->scrolling = scrolling;
  text->scroll_delay = int32_t(kScrollDelay);
  text->scroll_speed = kScrollSpeed;
  MapText(movie, node, text);
}

// sub_8211C7C8
void RestartScroll(Guest& g, UiMovie* movie, MovieTextNode* node) {
  MovieTextRecord* text = GetText(g, movie, &node->text_id);
  text->scroll_frames = 0;
  MapText(movie, node, text);
}

// PageCount counts page breaks.
bool HasNextPage(const MovieTextRecord* text) {
  const int32_t pages = int32_t(PageCount(At<u16_be>(text->buffer)));
  return int32_t(text->page + 1) <= pages;
}

// sub_8211CAF8
bool ShowNextPage(Guest& g, UiMovie* movie, MovieTextNode* node) {
  MovieTextRecord* text = GetText(g, movie, &node->text_id);
  const bool more = HasNextPage(text);
  if (more) {
    text->page += 1;
  }
  MapText(movie, node, text);
  return more;
}

// sub_8211CB88
bool HasMorePages(Guest& g, UiMovie* movie, MovieTextNode* node) {
  return HasNextPage(GetText(g, movie, &node->text_id));
}

// A racer's name record (save data, tuning screen).
struct NameRecord {
  uint8_t unknown_0[4];
  u32_be kind;
  guest::i16_be index;
  uint8_t flag;
  uint8_t unknown_11;
  u32_be second_kind;
  guest::i16_be second_index;
  uint8_t second_flag;
};
GUEST_OFFSET(NameRecord, kind, 4);
GUEST_OFFSET(NameRecord, index, 8);
GUEST_OFFSET(NameRecord, flag, 10);
GUEST_OFFSET(NameRecord, second_kind, 12);
GUEST_OFFSET(NameRecord, second_index, 16);
GUEST_OFFSET(NameRecord, second_flag, 18);

int32_t NameString(int32_t base, int32_t index, int32_t count) {
  return index >= 0 && index < count ? base + index : -1;
}

constexpr uint32_t kNameKindWhole = 5;        // One string, 6012 + index (0 to 70).
constexpr uint32_t kTwoPartNameString = 533;  // Its two parts' strings.

int32_t FirstNamePart(const NameRecord* name) {
  const int32_t index = name->index;
  switch (uint32_t(name->kind)) {
    case 0:
      return NameString(name->flag != 0 ? 5652 : 5832, index, 90);
    case 1:
      return NameString(6083, index, 4);
    case 4:
      return NameString(5547, index, 105);
    default:
      return -1;
  }
}

int32_t SecondNamePart(const NameRecord* name) {
  const int32_t index = name->second_index;
  switch (int32_t(uint32_t(name->second_kind))) {
    case 2:
      return NameString(name->second_flag != 0 ? 5742 : 5922, index, 90);
    case 3:
      return NameString(6087, index, 6);
    default:
      return -1;
  }
}

// UiMovie::SetNameText (sub_8211CC68): a node that isn't a text stops in
// SetNodeText's assert.
void SetNameText(Guest& g, UiMovie* movie, MovieTextNode* node, const NameRecord* name) {
  StackFrame frame(g.ctx, 112);
  const uint32_t args = frame.Local(80);
  guest::be<uint64_t>* slots = At<guest::be<uint64_t>>(args);
  uint32_t string_id;
  int32_t first = 0, second = 0;
  if (name->kind == kNameKindWhole) {
    const int32_t index = name->index;
    if (index < 0 || index >= 71) {
      return;
    }
    string_id = uint32_t(6012 + index);
  } else {
    first = FirstNamePart(name);
    second = SecondNamePart(name);
    if (first == -1 || second == -1) {
      return;
    }
    string_id = kTwoPartNameString;
    slots[0] = uint64_t(int64_t(first));
    slots[1] = uint64_t(int64_t(second));
  }
  UiMovieRequireTextNode(node);
  FormatText(g, movie, node, string_id, args);
}

// --- Animations ---

// A backwards slot ends at 0, applied as running forwards.
void ApplyAtEnd(Guest& g, const AnimationSlot* slot) {
  const double time =
      slot->backwards != 0 ? double(kZero) : double(float(slot->animation->length));
  ApplyAnimation(g, slot->target, slot->animation, time, 0);
}

void TakeFirst(AnimationList& list) {
  const int16_t first = list.head;
  AnimationList::Node* node = list.NodeAt(first);
  list.head = node->next;
  node->next = list.free_head;
  list.free_head = first;
  list.count = int16_t(list.count - 1);
}

uint32_t Count(const AnimationList& list) { return uint32_t(int32_t(int16_t(list.count))); }

// memcpy goes through Guest::Call because an SBX hook wraps it, so the
// slot must be on the guest stack.
void Queue(Guest& g, UiMovie* movie, AnimationSlot* slot) {
  InsertSlot(&movie->queue, slot, Count(movie->queue));
  g.Call(sub_8258CB90, &movie->last_started, slot, uint32_t(sizeof(AnimationSlot)));  // memcpy
}

// UiMovie::Play (sub_8211DB38): scene -1 is the live scene itself.
void Play(Guest& g, UiMovie* movie, int32_t scene, int32_t animation, uint32_t with_next,
          uint32_t backwards, uint32_t remove_at_end, uint32_t hold) {
  StackFrame frame(g.ctx, 192);
  MovieGroup* scene_node = movie->live;
  if (scene != -1) {
    scene_node = reinterpret_cast<MovieGroup*>(Child(scene_node, uint32_t(scene)));
  }
  MovieAnimation* played = At<MovieAnimation>(scene_node->Animation(uint32_t(animation)));
  const uint32_t looping = Count(movie->looping);
  for (uint32_t i = 0; i < looping; i++) {
    const AnimationSlot* slot = movie->looping.ItemAtPosition(i);
    if (slot->scene_index == scene && slot->index == animation) {
      return;
    }
  }
  AnimationSlot* slot = At<AnimationSlot>(frame.Local(80));
  slot->index = animation;
  slot->scene_index = scene;
  slot->named_index = -1;
  slot->target = scene_node;
  slot->animation = played;
  slot->time = backwards != 0 ? played->length : f32_be(kZero);
  slot->with_next = with_next;
  slot->backwards = backwards;
  slot->remove_at_end = remove_at_end;
  slot->hold = hold;
  Queue(g, movie, slot);
}

// UiMovie::PlayNamed (sub_8211DC88)
void PlayNamed(Guest& g, UiMovie* movie, int32_t named, uint32_t with_next, uint32_t backwards,
               uint32_t remove_at_end, uint32_t hold) {
  StackFrame frame(g.ctx, 160);
  if (named < 0) {
    return;
  }
  const uint32_t looping = Count(movie->looping);
  for (uint32_t i = 0; i < looping; i++) {
    if (movie->looping.ItemAtPosition(i)->named_index == named) {
      return;
    }
  }
  NamedAnimation* entry = Element<NamedAnimation>(AddressOf(movie->named), uint32_t(named));
  AnimationSlot* slot = At<AnimationSlot>(frame.Local(80));
  slot->index = -1;
  slot->scene_index = -1;
  slot->named_index = named;
  slot->target.address = entry->scene;
  slot->animation = entry->animation;
  slot->time = backwards != 0 ? entry->animation->length : f32_be(kZero);
  slot->with_next = with_next;
  slot->backwards = backwards;
  slot->remove_at_end = remove_at_end;
  slot->hold = hold;
  Queue(g, movie, slot);
}

// Moves the first match between the queue and the looping list.
template <typename Match>
void MoveSlot(UiMovie* movie, bool to_looping, Match matches) {
  AnimationList& from = to_looping ? movie->queue : movie->looping;
  AnimationList& to = to_looping ? movie->looping : movie->queue;
  AnimationSlot copy;
  const uint32_t count = Count(from);
  for (uint32_t i = 0; i < count; i++) {
    GetSlot(&copy, &from, i);
    if (matches(copy)) {
      RemoveAt(&from, i);
      InsertSlot(&to, &copy, Count(to));
      return;
    }
  }
}

// UiMovie::MoveAnimation (sub_8211DDA0)
void MoveAnimation(UiMovie* movie, int32_t scene, int32_t animation, bool to_looping) {
  MoveSlot(movie, to_looping, [&](const AnimationSlot& slot) {
    return slot.scene_index == scene && slot.index == animation;
  });
}

// UiMovie::LoopLast (sub_8211DFA8)
void LoopLast(UiMovie* movie) {
  const AnimationSlot& last = movie->last_started;
  if (last.named_index != -1) {
    UiMovieMoveNamedAnimation(movie, last.named_index, true);
    return;
  }
  MoveAnimation(movie, last.scene_index, last.index, true);
}

// The live scene keeps the end pose.
template <typename Match>
void FinishQueued(Guest& g, UiMovie* movie, Match matches) {
  const uint32_t count = Count(movie->queue);
  for (uint32_t i = 0; i < count; i++) {
    AnimationSlot* slot = movie->queue.ItemAtPosition(i);
    if (matches(*slot)) {
      ApplyAtEnd(g, slot);
      RemoveAt(&movie->queue, i);
      return;
    }
  }
}

// UiMovie::Finish (sub_8211DFF8)
void Finish(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  MoveAnimation(movie, scene, animation, false);
  FinishQueued(g, movie, [&](const AnimationSlot& slot) {
    return slot.scene_index == scene && slot.index == animation;
  });
}

// UiMovie::Draw (sub_8211D440): as the update draws, without applying animations.
void Draw(Guest& g, UiMovie* movie) {
  RestorePose(movie->saved, movie->live, nullptr, nullptr);
  DrawMovie(g, &movie->draw_context, movie->live, &movie->textures, &movie->texts, 0xFFFFFFFFu);
  DrawQueuedText(g, movie, &movie->texts, 0);
  ResetClip(g, 676);
  ResetClip(g, 148);
}

// --- The movie table ---

// sub_8211C338
void SetMoviePair(Guest& g, MoviePairs* table, int32_t key, uint32_t value) {
  const uint32_t count = table->count;
  for (uint32_t i = 0; i < count; i++) {
    MoviePairs::Pair* pair = Element<MoviePairs::Pair>(table->data.address, i);
    if (pair->key == key) {
      pair->value = value;
      return;
    }
  }
  MoviePairs::Pair pair;
  pair.key = key;
  pair.value = value;
  AppendPair(g, table, pair);
}

uint32_t FindMovie(uint32_t id) { return *At<u32_be>(FindPair(MovieTable(), int32_t(id))); }

// UiMovies::DeleteAll (sub_8211E488)
void DeleteAllMovies(Guest& g) {
  MoviePairs* table = MovieTable();
  for (uint32_t i = 0; i < table->count; i++) {
    UiMoviesDelete(g, uint32_t(int32_t(Element<MoviePairs::Pair>(table->data.address, i)->key)));
  }
}

// UiMovies::Open (sub_8211E9C8): a failed allocation (0) is used anyway, as
// in the game.
bool OpenMovie(Guest& g, uint32_t id, uint32_t asset) {
  if (FindMovie(id) != 0) {
    return false;
  }
  const uint32_t movie = g.Call(sub_8258C000, uint32_t(sizeof(UiMovie)));  // operator new
  if (movie != 0) {
    ConstructMovie(g, At<UiMovie>(movie));
  }
  InitAnimationLists(MovieAt(movie));
  MovieAt(movie)->id = id;
  UiMovieLoad(g, movie, asset);
  SetMoviePair(g, MovieTable(), int32_t(id), movie);
  return true;
}

// The texture set's XPR file.
struct TextureSetFile {
  uint8_t unknown_0[12];
  u32_be record_count;
};
GUEST_OFFSET(TextureSetFile, record_count, 12);

// D3DSURFACE_DESC, from Texture::GetLevelDesc.
struct LevelDescription {
  uint8_t unknown_0[24];
  u32_be width;
  u32_be height;
};
GUEST_OFFSET(LevelDescription, width, 24);

// --- The named animations ---

using game::String;

// The game's recompiled std::string functions. The allocator arguments'
// bytes are never read.
void StringMake(Guest& g, String* text, uint32_t allocator) {
  g.Call(sub_82578268, text, allocator);  // std::string::string(allocator)
}
void StringAppend(Guest& g, String* text, uint32_t chars, uint32_t count) {
  g.Call(sub_820A6F18, text, chars, count);  // std::string::append(chars, count)
}
void StringAssign(Guest& g, uint32_t to, String* from, uint32_t allocator) {
  g.Call(sub_825788C0, to, from, 0u, 0xFFFFFFFFu, allocator);  // std::string::assign(from, 0, npos)
}
void StringDestroy(Guest& g, uint32_t text) {
  game::StringTidy(g, At<game::String>(text), true, 0);
}

// The temporaries' frame, cleared first: the game makes them over stack
// bytes it never writes (two allocator bytes, the strings' unused words).
struct NamedFrame {
  uint8_t linkage[80];
  uint8_t allocators[16];
  String path;
  uint8_t unknown_124[4];
  NamedAnimation named;
  uint8_t unknown_164[12];
};
GUEST_OFFSET(NamedFrame, path, 96);
GUEST_OFFSET(NamedFrame, named, 128);

// NamedAnimation::NamedAnimation (sub_8211D3D0)
void MakeNamedAnimation(Guest& g, NamedAnimation* named) {
  StackFrame stack(g.ctx, uint32_t(sizeof(NamedFrame)));
  NamedFrame* frame = At<NamedFrame>(stack.Local(0));
  std::memset(frame->allocators, 0, sizeof(NamedFrame) - offsetof(NamedFrame, allocators));
  StringMake(g, &frame->path, AddressOf(&frame->allocators[0]));
  StringAssign(g, AddressOf(named), &frame->path, AddressOf(&frame->allocators[1]));
  StringDestroy(g, AddressOf(&frame->path));
  named->scene = 0;
  named->animation = 0;
}

// UiMovie::MakeNamedAnimations (sub_8211E538): names are "scene/animation",
// child scenes first.
void MakeNamedAnimations(Guest& g, UiMovie* movie, MovieGroup* scene) {
  constexpr uint32_t kSlash = 0x82001DC0;  // "/"
  for (uint32_t i = 0; i < scene->scene_child_count; i++) {
    MovieNode* child = Child(scene, i);
    if (child->tag == kTagScene) {
      MakeNamedAnimations(g, movie, reinterpret_cast<MovieGroup*>(child));
    }
  }
  for (uint32_t i = 0; i < scene->animation_count; i++) {
    MovieAnimation* animation = At<MovieAnimation>(scene->Animation(i));
    StackFrame stack(g.ctx, uint32_t(sizeof(NamedFrame)));
    NamedFrame* frame = At<NamedFrame>(stack.Local(0));
    std::memset(frame->allocators, 0, sizeof(NamedFrame) - offsetof(NamedFrame, allocators));
    StringMake(g, &frame->path, AddressOf(&frame->allocators[0]));
    const char* name = scene->node.name;
    StringAppend(g, &frame->path, AddressOf(name), uint32_t(std::strlen(name)));
    StringAppend(g, &frame->path, kSlash, 1u);
    StringAppend(g, &frame->path, AddressOf(animation->name), uint32_t(std::strlen(animation->name)));
    StringAssign(g, AddressOf(&frame->named), &frame->path, AddressOf(&frame->allocators[1]));
    const uint32_t index = movie->named_count;
    frame->named.scene = AddressOf(scene);
    frame->named.animation.address = AddressOf(animation);
    movie->named_count = index + 1;
    g.Call(sub_8211E4D8, &movie->named[index], &frame->named);  // NamedAnimation::Assign
    StringDestroy(g, AddressOf(&frame->named));
    StringDestroy(g, AddressOf(&frame->path));
  }
}

// UiMovie::OnLoaded (sub_8211E6C0), Archive::Load's callback: XMD entry 0 is
// the X2D file, copied three times (live, saved pose, file). Entry 1, when
// there is one, is an XPR texture set. The level description is on the guest
// stack at +96 of the original's frame.
void OnLoaded(Guest& g, uint32_t archive, UiMovie* movie) {
  StackFrame frame(g.ctx, 192);
  XmdFile* xmd = At<XmdFile>(archive);
  CheckXmd(xmd);  // The answer isn't used.
  MovieChunk* file = At<MovieChunk>(XmdEntry(xmd, 0));
  MovieChunk* end_chunk = FindChunk(file, kTagEnd);
  const uint32_t size = end_chunk->next - AddressOf(file) + AddressOf(end_chunk);
  for (u32_be& copy : movie->file_copies) {
    copy = g.Call(sub_82292DD8, 0u, size, kMemCommit, kPageReadWrite);  // VirtualAlloc
  }
  for (u32_be& copy : movie->file_copies) {
    g.Call(sub_8258CB90, copy, file, size);  // memcpy
  }
  for (u32_be& copy : movie->file_copies) {
    FixUpFile(At<MovieFile>(copy));
  }
  movie->live = FileScene(At<MovieFile>(movie->file_copies[0]));
  movie->saved = FileScene(At<MovieFile>(movie->file_copies[1]));
  movie->file = FileScene(At<MovieFile>(movie->file_copies[2]));
  for (MovieGroup* scene : {movie->live.get(), movie->saved.get(), movie->file.get()}) {
    AssignLayers(g, movie, scene, scene, 0, true);
  }
  ClearTextIds(movie);
  FreeTexts(g, movie);
  movie->named_count = 0;
  MakeNamedAnimations(g, movie, movie->live.get());

  if (g.Call(sub_822B8A88, archive) != 1) {  // XmdFile::Count
    const uint32_t records = At<TextureSetFile>(XmdEntry(xmd, 1))->record_count;
    uint32_t set = g.Call(sub_8258C000, 24u);  // operator new
    if (set != 0) {
      game::XprConstruct(At<game::XPR>(set));
    }
    movie->texture_set = set;
    g.Call(sub_8257C880, movie->texture_set, XmdEntry(xmd, 1));  // XPR::Create
    LevelDescription* description = At<LevelDescription>(frame.Local(96));
    for (uint32_t i = 0; i < records; i++) {
      MovieTexture* texture = At<MovieTexture>(g.Call(sub_8258C000, 12u));  // operator new
      texture->texture = 0;
      texture->width = 0;
      texture->height = 0;
      texture->texture = g.Call(sub_8257CA30, movie->texture_set, i);  // XPR::GetTexture
      g.Call(sub_822A3160, texture->texture, 0u, description);        // Texture::GetLevelDesc
      texture->width = description->width;
      texture->height = description->height;
      AppendWord(g, &movie->textures, AddressOf(texture));
    }
  }
  g.Call(sub_82292D70, archive, 0u, kMemRelease);  // VirtualFree
  movie->loaded = 1;
}

// --- The queued texts and the mirror ---

using base::TruncateToInt32;

// Toward zero, held at the type's ends (2^63 gives the top one); a NaN gives the lowest value.
int64_t TruncateToInt64(double value) {
  constexpr double kTwoTo63 = 9223372036854775808.0;
  if (std::isnan(value) || value < -kTwoTo63) {
    return INT64_MIN;
  }
  return value >= kTwoTo63 ? INT64_MAX : int64_t(value);
}

// Read-only floats.
constexpr float kOne = 1.0f;               // 0x82000A20
constexpr float kByteToUnit = 1 / 255.0f;  // 0x820021C0
constexpr float kByteMax = 255.0f;         // 0x82000C54
constexpr float kSmallGlyphs = 0.65f;      // 0x820029E4
constexpr float kSecondOffset = 2.0f;      // 0x820021A8
constexpr float kMirrorScale = 0.8f;       // 0x82001068
constexpr uint32_t kTextBufferSize = 2048;
constexpr uint32_t kStyleUnknown64 = 24;
constexpr uint8_t kSecondColor = 128;
constexpr uint32_t kMirrorQuadKey = 597;
constexpr uint32_t kMirrorBlend = 4;
constexpr uint32_t kMirrorVertices = 16;  // The frame's room for the quad's vertices.

void StoreWord(uint8_t (&field)[4], uint32_t value) { *reinterpret_cast<u32_be*>(field) = value; }

// Truncated toward zero; the low byte is kept.
uint8_t ColorByte(int32_t node_value, float item_value) {
  float value = float(node_value) * kByteToUnit;
  value = value * item_value;
  value = value * kByteMax;
  return uint8_t(uint64_t(TruncateToInt64(double(value))));
}

// kSmall also sets the glyph scale.
uint32_t FontPageFor(uint32_t flags, TextStyle* style) {
  if ((flags & MovieTextNode::kPage0) != 0) {
    return 0;
  }
  if ((flags & MovieTextNode::kPage1) != 0) {
    return 1;
  }
  if ((flags & MovieTextNode::kPage2) == 0) {
    if ((flags & MovieTextNode::kPage3) != 0) {
      return 3;
    }
    if ((flags & MovieTextNode::kSmall) != 0) {
      style->glyph_scale_x = kSmallGlyphs;
      style->glyph_scale_y = kSmallGlyphs;
    }
  }
  return 2;
}

// Spills r`first` to r10 into the caller's parameter area (rN at r1 + 8N - 8)
// as a variadic original does. Returns the va_list.
uint32_t SpillArguments(PPCContext& ctx, int first) {
  const PPCRegister* registers[] = {&ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  for (int n = first; n <= 10; n++) {
    *At<guest::be<uint64_t>>(ctx.r1.u32 + 8 * n - 8) = registers[n - 6]->u64;
  }
  return ctx.r1.u32 + 8 * first - 8;
}

// TickerText::Offset (sub_8211B9D0): a scrolling text's x. It holds at the
// draw's x for its delay, then moves left at its speed; once its end has
// passed the left of the scaled box it wraps round by the box width plus the
// text's width.
float TickerTextOffset(Guest& g, UiMovie* movie, UiMovieTextDraw* draw) {
  constexpr double kOneScale = 1.0;  // 0x82002210 (read-only)
  const TextStyle& style = draw->style;
  const double scaled_by = double(float(style.scale_x)) - kOneScale;
  const float start = float(-std::fma(scaled_by, double(float(int32_t(style.scale_origin_x))),
                                      -double(float(int32_t(style.x)))));
  const uint32_t text = TextString(movie, draw->text_id);
  g.Call(sub_82108C50, *At<u32_be>(kFont), draw, text);  // Font::TextWidth
  const float width = float(g.ctx.f1.f64);
  const uint32_t slot = FindTextSlot(&movie->text_map, int32_t(uint32_t(draw->text_id)));
  const MovieTextRecord* record = At<MovieTextRecord>(*At<u32_be>(slot));
  if (int32_t(uint32_t(record->scroll_frames)) < record->scroll_delay) {
    return float(int32_t(style.x));
  }
  const float scrolled = float(int32_t(uint32_t(record->scroll_frames) - uint32_t(record->scroll_delay)));
  const float end = start - width;
  float x = float(-std::fma(double(scrolled), double(float(record->scroll_speed)), -double(start)));
  if (!(x >= end)) {
    const float wrap = float(int32_t(style.box_width)) + width;
    do {
      x = wrap + x;
    } while (x < end);
  }
  return x;
}

// TickerText::Step (sub_8211BB10): counts a frame of the text's scroll.
void TickerTextStep(UiMovie* movie, int32_t text_id) {
  MovieTextMap* map = &movie->text_map;
  MovieTextRecord* record = At<MovieTextRecord>(*At<u32_be>(FindTextSlot(map, text_id)));
  record->scroll_frames = record->scroll_frames + 1;
  SetText(map, text_id, record);
}

}  // namespace

// The text setters' assert: on a node that isn't a text the original spins
// in place for good, so the calling thread stops here.
void UiMovieRequireTextNode(const MovieTextNode* node) {
  if (node->node.tag == kTagText) {
    return;
  }
  for (;;) {
    std::this_thread::sleep_for(std::chrono::hours(1));
  }
}

// UiMovie::DrawQueuedText: last first. TickerText::Offset and Step go
// through Guest::Call because subtick wraps them. The locals are on the
// guest stack (the original's frame) because recompiled callees are handed them.
void DrawQueuedText(Guest& g, UiMovie* movie, MovieTextList* list, uint32_t draw_only) {
  StackFrame frame(g.ctx, 2704);
  Vector* origin = At<Vector>(frame.Local(96));
  UiMovieTextDraw* draw = At<UiMovieTextDraw>(frame.Local(112));
  TextStyle* style = &draw->style;
  Matrix* matrix = At<Matrix>(frame.Local(304));
  const uint32_t buffer = frame.Local(496);
  while (list->count != 0) {
    g.Call(sub_8258C950, buffer, 0u, kTextBufferSize);  // memset
    const uint32_t last = list->count - 1;
    list->count = last;
    MovieTextItem item;
    CopyTextItem(&item, Element<MovieTextItem>(list->items.address, last));
    MovieTextNode* node = At<MovieTextNode>(item.node.address);
    *matrix = item.matrix;
    origin->x = kZero;
    origin->y = kZero;
    origin->z = kZero;
    origin->w = kOne;
    g.Call(sub_820AB518, origin, matrix, origin);  // Vec4::Transform
    node->node.scale_y = matrix->up.y;
    node->node.scale_x = matrix->right.x;
    node->node.clip = item.clip;

    style->x = TruncateToInt32(double(float(origin->x)));
    style->y = TruncateToInt32(double(float(origin->y)));
    style->scale_origin_x = node->node.pivot_x;
    style->scale_origin_y = node->node.pivot_y;
    style->rotation = node->node.rotation;
    style->red = ColorByte(node->node.red, item.red);
    style->green = ColorByte(node->node.green, item.green);
    style->blue = ColorByte(node->node.blue, item.blue);
    style->alpha = float(node->node.alpha) * float(item.alpha);
    style->scale_x = node->node.scale_x;
    style->scale_y = node->node.scale_y;
    style->glyph_scale_x = kOne;
    style->glyph_scale_y = kOne;
    style->clip_left = node->node.clip.x0;
    style->clip_top = node->node.clip.y0;
    style->clip_width = node->node.clip.x1;
    style->clip_height = node->node.clip.y1;
    StoreWord(style->unknown_64, kStyleUnknown64);
    style->box_width = TruncateToInt32(double(float(node->box_width)));
    style->box_height = TruncateToInt32(double(float(node->box_height)));
    style->horizontal_align = node->horizontal_align;
    style->vertical_align = node->vertical_align;
    style->letter_spacing = TruncateToInt32(double(float(node->letter_spacing)));
    style->line_spacing = TruncateToInt32(double(float(node->line_spacing)));
    style->second_red = kSecondColor;
    style->second_green = kSecondColor;
    style->second_blue = kSecondColor;
    style->second_offset_x = kSecondOffset;
    style->second_offset_y = kSecondOffset;
    style->second_alpha = kOne;
    style->second_pass = 0;
    style->layer = node->node.layer;
    draw->text_id = node->text_id;
    style->page = FontPageFor(node->node.size_flags, style);

    if (TextScrolls(movie, node->text_id) != 0) {
      g.Call(sub_8211B9D0, movie, draw);  // TickerText::Offset
      style->x = TruncateToInt32(g.ctx.f1.f64);
      if (draw_only == 0) {
        g.Call(sub_8211BB10, movie, node->text_id);  // TickerText::Step
      }
    }
    const uint32_t id = node->text_id;
    const int32_t skip = int32_t(TextFirstLine(movie, id));
    const int32_t page = int32_t(TextPage(movie, id));
    const uint32_t text = TextString(movie, id);
    CopyPage(At<u16_be>(buffer), At<u16_be>(text), page, skip);
    TextDraw(g, style, buffer);
    // Tick replay: the text's glyph draws for the frames between ticks, with
    // the scissor the font recorded.
    const int16_t clip[4] = {int16_t(int32_t(style->clip_left)), int16_t(int32_t(style->clip_top)),
                             int16_t(int32_t(style->clip_width)),
                             int16_t(int32_t(style->clip_height))};
    subtick::UiSamples_NoteText(id, uint32_t(int32_t(style->layer)), TextScrolls(movie, id) != 0,
                                style->x, style->y,
                                clip[0] != 0 || clip[1] != 0 || clip[2] != 0 || clip[3] != 0,
                                clip);
    ClearTextItem(&item);
  }
}

// UiMovies::Delete (sub_8211E418): the pair stays, with value 0.
void UiMoviesDelete(Guest& g, uint32_t id) {
  const uint32_t movie = FindMovie(id);
  if (movie == 0) {
    return;
  }
  Unload(g, At<UiMovie>(movie));
  UiMovieDestruct(g, At<UiMovie>(movie));
  g.Call(sub_8258C868, movie);  // operator delete
  SetMoviePair(g, MovieTable(), int32_t(id), 0);
}

// UiMovie::~UiMovie (sub_8211E320)
void UiMovieDestruct(Guest& g, UiMovie* movie) {
  DestroyNamedAnimations(g, movie->named);
  if (movie->texts.items != nullptr) {
    DeleteTextItems(g, movie->texts.items, 3);
  }
  g.Call(sub_8258C940, movie->textures.data);  // operator delete[]
}

// The HUD's rear-view mirror (sub_8211C0B8): a primitive textured with
// render target 0. Its locals are on the guest stack (the original's frame)
// because recompiled callees are handed them.
void UiMovieDrawMirror(Guest& g, MoviePrimitive* node) {
  StackFrame frame(g.ctx, 1248);
  MovieQuad* quad = At<MovieQuad>(frame.Local(160));
  LevelDescription* description = At<LevelDescription>(frame.Local(288));
  Matrix* scale = At<Matrix>(frame.Local(320));
  Vector* positions = At<Vector>(frame.Local(384));
  MovieColorWords* colors = At<MovieColorWords>(frame.Local(640));
  Vector* texcoords = At<Vector>(frame.Local(896));

  for (uint32_t i = 0; i < kMirrorVertices; i++) {
    positions[i].w = kOne;
  }
  MakeQuad(quad);
  *scale = Matrix{{kMirrorScale, kZero, kZero, kZero},
                  {kZero, kMirrorScale, kZero, kZero},
                  {kZero, kZero, kOne, kZero},
                  {kZero, kZero, kZero, kOne}};
  const uint32_t texture = (game::CameraPassesRenderTarget(0));  // CameraPasses::RenderTarget
  g.Call(sub_822A3160, texture, 0u, description);     // Texture::GetLevelDesc
  quad->texture = texture;
  quad->positions = positions;
  quad->colors = colors;
  quad->texcoords = texcoords;
  quad->vertex_count = node->vertex_count;
  if (node->vertex_count != 0) {
    const float width = float(double(uint32_t(description->width)));
    const float height = float(double(uint32_t(description->height)));
    for (uint32_t i = 0; i < node->vertex_count; i++) {
      const MovieVertex* vertex = node->VertexAt(i);
      Vector* position = &positions[i];
      position->x = float(vertex->x) + float(node->node.x);
      position->y = float(vertex->y) + float(node->node.y);
      position->z = kZero;
      position->w = kOne;
      g.Call(sub_820AB518, position, scale, position);  // Vec4::Transform
      texcoords[i].x = float(int32_t(vertex->u)) / width;
      texcoords[i].y = float(int32_t(vertex->v)) / height;
      colors[i].r = uint32_t(int32_t(node->node.red));
      colors[i].g = uint32_t(int32_t(node->node.green));
      colors[i].b = uint32_t(int32_t(node->node.blue));
      colors[i].a = uint32_t(TruncateToInt32(double(float(node->node.alpha) * kByteMax)));
      quad->clipped = 0;
      quad->clip = {0, 0, 0, 0};
    }
  }
  quad->blend = kMirrorBlend;
  quad->unknown_72 = 0;
  DrawQuad(g, quad, kMirrorQuadKey);
}

// UiMovie::FinishAll (sub_8211E1B8): the copy is on the guest stack (the
// original's frame, +80) because an SBX hook wraps memcpy.
void UiMovieFinishAll(Guest& g, UiMovie* movie) {
  StackFrame frame(g.ctx, 176);
  AnimationSlot* copy = At<AnimationSlot>(frame.Local(80));
  AnimationList& queue = movie->queue;
  AnimationList& looping = movie->looping;
  for (uint32_t n = Count(looping); n != 0; n--) {
    g.Call(sub_8258CB90, copy, looping.ItemAtPosition(0), uint32_t(sizeof(AnimationSlot)));
    TakeFirst(looping);
    InsertSlot(&queue, copy, Count(queue));
  }
  for (uint32_t n = Count(queue); n != 0; n--) {
    g.Call(sub_8258CB90, copy, queue.ItemAtPosition(0), uint32_t(sizeof(AnimationSlot)));
    ApplyAtEnd(g, copy);
    TakeFirst(queue);
  }
}

// UiMovie::UiMovieFinishNamed (sub_8211E0E0)
void UiMovieFinishNamed(Guest& g, UiMovie* movie, int32_t named) {
  UiMovieMoveNamedAnimation(movie, named, false);
  FinishQueued(g, movie, [&](const AnimationSlot& slot) { return slot.named_index == named; });
}

// UiMovies::IsLoaded (sub_8211C068): a missing id reads the flag of a movie
// at 0, as the game does.
bool UiMoviesIsLoaded(uint32_t id) { return MovieAt(FindMovie(id))->loaded != 0; }

// UiMovie::Load (sub_8211E958)
void UiMovieLoad(Guest& g, uint32_t movie, uint32_t asset) {
  const uint32_t size = g.Call(sub_820A0860, asset);  // Archive::GetSize
  const uint32_t buffer =
      g.Call(sub_82292DD8, 0u, size, kMemCommit, kPageReadWrite);  // VirtualAlloc
  g.Call(sub_8209DF80, asset, buffer, kOnLoaded, movie, 0u, 0u);   // Archive::Load
}

// UiMovie::UiMovieMoveNamedAnimation (sub_8211DEA8)
void UiMovieMoveNamedAnimation(UiMovie* movie, int32_t named, bool to_looping) {
  MoveSlot(movie, to_looping, [&](const AnimationSlot& slot) { return slot.named_index == named; });
}

// UiMovie::PlayNamed, with SBX's intro movie told which movie starts.
void UiMoviePlayNamed(Guest& g, UiMovie* movie, int32_t named, uint32_t with_next, uint32_t backwards,
                      uint32_t remove_at_end, uint32_t hold) {
  if (movie != nullptr) {
    hooks::IntroMovie_OnUiMovieStarted(movie->id);
  }
  PlayNamed(g, movie, named, with_next, backwards, remove_at_end, hold);
}

}  // namespace game

using namespace game;

#define SBX_UI_MOVIE_TEXT_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                   \
  if (!On()) {                           \
    __imp__##name(ctx, base);            \
    return;                              \
  }                                      \
  Guest g(ctx, base);


// --- Texts ---

// Adapters: r4 is a scene's index or -1, r5 a child's index.

// UiMovie::SetText: r7 on are the arguments. Returns the text map; a caller
// reads it.
extern "C" REX_FUNC(sub_8211C3C8) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211C3C8)
  const uint32_t string_id = ctx.r6.u32;
  const uint32_t args = SpillArguments(ctx, 7);
  UiMovie* movie = At<UiMovie>(ctx.r3.u32);
  MovieTextNode* node = FindNode(movie, int32_t(ctx.r4.u32), ctx.r5.u32);
  UiMovieRequireTextNode(node);
  FormatText(g, movie, node, string_id, args);
  ctx.r3.u64 = AddressOf(&movie->text_map);
}

// UiMovie::SetCharText
extern "C" REX_FUNC(sub_8211C498) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211C498)
  const uint32_t string = ctx.r6.u32;
  UiMovie* movie = At<UiMovie>(ctx.r3.u32);
  MovieTextNode* node = FindNode(movie, int32_t(ctx.r4.u32), ctx.r5.u32);
  UiMovieRequireTextNode(node);
  SetCharText(g, movie, node, string);
}

// UiMovie::ClearText
extern "C" REX_FUNC(sub_8211C640) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211C640)
  UiMovie* movie = At<UiMovie>(ctx.r3.u32);
  ClearText(g, movie, FindNode(movie, int32_t(ctx.r4.u32), ctx.r5.u32));
}

// r6 the delay in frames, f1 the speed.
extern "C" REX_FUNC(sub_8211C6C0) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211C6C0)
  const uint32_t delay = ctx.r6.u32;
  const float speed = float(ctx.f1.f64);
  UiMovie* movie = At<UiMovie>(ctx.r3.u32);
  SetScrollSpeed(g, movie, FindNode(movie, int32_t(ctx.r4.u32), ctx.r5.u32), delay, speed);
}

// UiMovie::ScrollText: returns the text map; a caller may read it.
extern "C" REX_FUNC(sub_8211C740) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211C740)
  const uint32_t scrolling = ctx.r6.u32;
  UiMovie* movie = At<UiMovie>(ctx.r3.u32);
  ScrollText(g, movie, FindNode(movie, int32_t(ctx.r4.u32), ctx.r5.u32), scrolling);
  ctx.r3.u64 = AddressOf(&movie->text_map);
}

// Restarts the scroll.
extern "C" REX_FUNC(sub_8211C7C8) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211C7C8)
  UiMovie* movie = At<UiMovie>(ctx.r3.u32);
  RestartScroll(g, movie, FindNode(movie, int32_t(ctx.r4.u32), ctx.r5.u32));
}

// UiMovie::SetNumberText
extern "C" REX_FUNC(sub_8211C908) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211C908)
  const uint64_t value = ctx.r6.u64;
  UiMovie* movie = At<UiMovie>(ctx.r3.u32);
  SetNumberText(g, movie, FindNode(movie, int32_t(ctx.r4.u32), ctx.r5.u32), value);
}

// UiMovie::SetNodeText: r4 a text node, r6 on its arguments.
extern "C" REX_FUNC(sub_8211C9B0) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211C9B0)
  MovieTextNode* node = At<MovieTextNode>(ctx.r4.u32);
  const uint32_t string_id = ctx.r5.u32;
  const uint32_t args = SpillArguments(ctx, 6);
  UiMovieRequireTextNode(node);
  FormatText(g, At<UiMovie>(ctx.r3.u32), node, string_id, args);
}

// UiMovie::SetNodeCharText
extern "C" REX_FUNC(sub_8211CA68) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211CA68)
  MovieTextNode* node = At<MovieTextNode>(ctx.r4.u32);
  UiMovieRequireTextNode(node);
  SetCharText(g, At<UiMovie>(ctx.r3.u32), node, ctx.r5.u32);
}

// Shows the next page; 1 when there was one.
extern "C" REX_FUNC(sub_8211CAF8) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211CAF8)
  ctx.r3.u64 = ShowNextPage(g, At<UiMovie>(ctx.r3.u32), At<MovieTextNode>(ctx.r4.u32)) ? 1 : 0;
}

// Whether there's a next page.
extern "C" REX_FUNC(sub_8211CB88) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211CB88)
  ctx.r3.u64 = HasMorePages(g, At<UiMovie>(ctx.r3.u32), At<MovieTextNode>(ctx.r4.u32)) ? 1 : 0;
}

// UiMovie::SetNodeNumberText
extern "C" REX_FUNC(sub_8211CBE0) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211CBE0)
  const uint64_t value = ctx.r5.u64;
  SetNumberText(g, At<UiMovie>(ctx.r3.u32), At<MovieTextNode>(ctx.r4.u32), value);
}

// UiMovie::SetNameText
extern "C" REX_FUNC(sub_8211CC68) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211CC68)
  SetNameText(g, At<UiMovie>(ctx.r3.u32), At<MovieTextNode>(ctx.r4.u32),
              At<NameRecord>(ctx.r5.u32));
}

// UiMovie::SetNodeTextV: r6 a va_list.
extern "C" REX_FUNC(sub_8211CDA0) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211CDA0)
  FormatTextV(g, At<UiMovie>(ctx.r3.u32), At<MovieTextNode>(ctx.r4.u32), ctx.r5.u32, ctx.r6.u32);
}

// UiMovie::ClearNodeText
extern "C" REX_FUNC(sub_8211CE18) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211CE18)
  ClearNodeText(g, At<UiMovie>(ctx.r3.u32), At<MovieTextNode>(ctx.r4.u32));
}

// UiMovie::RevealText: 1 when there was a next page.
extern "C" REX_FUNC(sub_8211DA40) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DA40)
  UiMovie* movie = At<UiMovie>(ctx.r3.u32);
  ctx.r3.u64 = ShowNextPage(g, movie, FindNode(movie, int32_t(ctx.r4.u32), ctx.r5.u32)) ? 1 : 0;
}

// Whether there's a next page.
extern "C" REX_FUNC(sub_8211DA98) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DA98)
  UiMovie* movie = At<UiMovie>(ctx.r3.u32);
  ctx.r3.u64 = HasMorePages(g, movie, FindNode(movie, int32_t(ctx.r4.u32), ctx.r5.u32)) ? 1 : 0;
}

// UiMovie::SetChildNameText
extern "C" REX_FUNC(sub_8211DAF0) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DAF0)
  const NameRecord* name = At<NameRecord>(ctx.r6.u32);
  UiMovie* movie = At<UiMovie>(ctx.r3.u32);
  SetNameText(g, movie, FindNode(movie, int32_t(ctx.r4.u32), ctx.r5.u32), name);
}

// --- Animations ---

// UiMovie::Draw
extern "C" REX_FUNC(sub_8211D440) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211D440)
  Draw(g, At<UiMovie>(ctx.r3.u32));
}

// UiMovie::Play: r5 an animation's index, r6 to r9 with_next, backwards,
// remove_at_end and hold.
extern "C" REX_FUNC(sub_8211DB38) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DB38)
  if (ctx.r3.u32 != 0) {
    hooks::IntroMovie_OnUiMovieStarted(At<UiMovie>(ctx.r3.u32)->id);
  }
  Play(g, At<UiMovie>(ctx.r3.u32), int32_t(ctx.r4.u32), int32_t(ctx.r5.u32), ctx.r6.u32,
       ctx.r7.u32, ctx.r8.u32, ctx.r9.u32);
}

// UiMovie::LoopNamed: MoveNamedAnimation to the looping list.
extern "C" REX_FUNC(sub_8211DFA0) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DFA0)
  UiMovieMoveNamedAnimation(At<UiMovie>(ctx.r3.u32), int32_t(ctx.r4.u32), true);
}

// UiMovie::FinishNamed
extern "C" REX_FUNC(sub_8211E0E0) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211E0E0)
  UiMovieFinishNamed(g, At<UiMovie>(ctx.r3.u32), int32_t(ctx.r4.u32));
}

// UiMovie::Run: a jump to UiMovie::Update (sub_8211D4B8), through
// Guest::Call for subtick's override.
extern "C" REX_FUNC(sub_8211E378) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211E378)
  ctx.r3.u64 = g.Call(sub_8211D4B8, ctx.r3.u32, ctx.r4.u32);
}

// UiMovie::DrawQueuedText
extern "C" REX_FUNC(sub_8211CF58) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211CF58)
  DrawQueuedText(g, At<UiMovie>(ctx.r3.u32), At<MovieTextList>(ctx.r4.u32), ctx.r5.u32);
}

// The HUD's rear-view mirror
extern "C" REX_FUNC(sub_8211C0B8) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211C0B8)
  UiMovieDrawMirror(g, At<MoviePrimitive>(ctx.r3.u32));
}

// UiMovie::PlayNamed: r5 to r8 as Play's r6 to r9.
extern "C" REX_FUNC(sub_8211DC88) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DC88)
  UiMoviePlayNamed(g, At<UiMovie>(ctx.r3.u32), int32_t(ctx.r4.u32), ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                   ctx.r8.u32);
}

// UiMovie::MoveAnimation: r6 nonzero moves queue to looping list, 0 back.
extern "C" REX_FUNC(sub_8211DDA0) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DDA0)
  MoveAnimation(At<UiMovie>(ctx.r3.u32), int32_t(ctx.r4.u32), int32_t(ctx.r5.u32),
                ctx.r6.u32 != 0);
}

// UiMovie::MoveNamedAnimation: r5 as MoveAnimation's r6.
extern "C" REX_FUNC(sub_8211DEA8) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DEA8)
  UiMovieMoveNamedAnimation(At<UiMovie>(ctx.r3.u32), int32_t(ctx.r4.u32), ctx.r5.u32 != 0);
}

// UiMovie::Loop and Unloop: MoveAnimation to the looping list, and back.
extern "C" REX_FUNC(sub_8211DF98) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DF98)
  MoveAnimation(At<UiMovie>(ctx.r3.u32), int32_t(ctx.r4.u32), int32_t(ctx.r5.u32), true);
}

extern "C" REX_FUNC(sub_8211DFE8) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DFE8)
  MoveAnimation(At<UiMovie>(ctx.r3.u32), int32_t(ctx.r4.u32), int32_t(ctx.r5.u32), false);
}

// UiMovie::UnloopNamed: MoveNamedAnimation back to the queue.
extern "C" REX_FUNC(sub_8211DFF0) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DFF0)
  UiMovieMoveNamedAnimation(At<UiMovie>(ctx.r3.u32), int32_t(ctx.r4.u32), false);
}

// UiMovie::LoopLast
extern "C" REX_FUNC(sub_8211DFA8) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DFA8)
  LoopLast(At<UiMovie>(ctx.r3.u32));
}

// UiMovie::Finish
extern "C" REX_FUNC(sub_8211DFF8) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211DFF8)
  Finish(g, At<UiMovie>(ctx.r3.u32), int32_t(ctx.r4.u32), int32_t(ctx.r5.u32));
}

// UiMovie::FinishAll
extern "C" REX_FUNC(sub_8211E1B8) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211E1B8)
  UiMovieFinishAll(g, At<UiMovie>(ctx.r3.u32));
}

// NamedAnimation::NamedAnimation
extern "C" REX_FUNC(sub_8211D3D0) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211D3D0)
  const uint32_t named = ctx.r3.u32;
  MakeNamedAnimation(g, At<NamedAnimation>(named));
  ctx.r3.u64 = named;
}

// UiMovie::MakeNamedAnimations
extern "C" REX_FUNC(sub_8211E538) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211E538)
  MakeNamedAnimations(g, At<UiMovie>(ctx.r3.u32), At<MovieGroup>(ctx.r4.u32));
}

// NamedAnimation::Assign
extern "C" REX_FUNC(sub_8211E4D8) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211E4D8)
  const uint32_t to_address = ctx.r3.u32;
  NamedAnimation* to = At<NamedAnimation>(to_address);
  const NamedAnimation* from = At<NamedAnimation>(ctx.r4.u32);
  g.Call(sub_820917E8, to, from, 0u, -1);
  to->scene = from->scene;
  to->animation = from->animation;
  ctx.r3.u64 = to_address;
}

// --- The movie table ---

// UiMovies::IsLoaded
extern "C" REX_FUNC(sub_8211C068) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211C068)
  ctx.r3.u64 = UiMoviesIsLoaded(ctx.r3.u32) ? 1 : 0;
}

// The table set: r4 and r5 point at the key and value.
extern "C" REX_FUNC(sub_8211C338) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211C338)
  SetMoviePair(g, At<MoviePairs>(ctx.r3.u32), *At<i32_be>(ctx.r4.u32), *At<u32_be>(ctx.r5.u32));
}

// UiMovie::~UiMovie
extern "C" REX_FUNC(sub_8211E320) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211E320)
  UiMovieDestruct(g, At<UiMovie>(ctx.r3.u32));
}

// UiMovies::Delete
extern "C" REX_FUNC(sub_8211E418) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211E418)
  UiMoviesDelete(g, ctx.r3.u32);
}

// UiMovies::DeleteAll, and the jump to it (sub_8211E530).
extern "C" REX_FUNC(sub_8211E488) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211E488)
  DeleteAllMovies(g);
}

extern "C" REX_FUNC(sub_8211E530) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211E530)
  DeleteAllMovies(g);
}

// UiMovie::OnLoaded: r4 the archive, r6 the movie.
extern "C" REX_FUNC(sub_8211E6C0) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211E6C0)
  OnLoaded(g, ctx.r4.u32, At<UiMovie>(ctx.r6.u32));
}

// TickerText::Offset (r3 the movie, r4 the draw; f1 back) and Step (r3 the
// movie, r4 the text id), called from subtick's wrappers
// (src/subtick/per_frame_logic.cpp).
void hooks::NativeUiMovies_TickerOffset(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_8211B9D0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.fpscr.disableFlushMode();
  const float x = TickerTextOffset(g, At<UiMovie>(ctx.r3.u32), At<UiMovieTextDraw>(ctx.r4.u32));
  ctx.f1.f64 = double(x);
}

void hooks::NativeUiMovies_TickerStep(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_8211BB10(ctx, base);
    return;
  }
  TickerTextStep(At<UiMovie>(ctx.r3.u32), int32_t(ctx.r4.u32));
}

// UiMovie::Load
extern "C" REX_FUNC(sub_8211E958) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211E958)
  UiMovieLoad(g, ctx.r3.u32, ctx.r4.u32);
}

// UiMovies::Open
extern "C" REX_FUNC(sub_8211E9C8) {
  SBX_UI_MOVIE_TEXT_FALLBACK(sub_8211E9C8)
  const uint32_t id = ctx.r3.u32;
  const uint32_t asset = ctx.r4.u32;
  const bool opened = OpenMovie(g, id, asset);
  if (opened) {
    hooks::IntroMovie_OnUiMovieOpened(id, asset);
  }
  ctx.r3.u64 = opened ? 1 : 0;
}
