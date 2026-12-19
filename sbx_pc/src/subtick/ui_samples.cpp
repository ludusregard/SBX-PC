// Tick replay's UI movie samples (subtick/ui_samples.h).

#include "subtick/ui_samples.h"

#include "base/settings.h"
#include "game/command_list.h"
#include "game/guest_types.h"
#include "game/strings.h"
#include "subtick/game_messages.h"
#include "subtick/tick_tags.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

SBX_SETTING_BOOL(tick_replay_ui, true, "Graphics", "Game/Frame Rate",
                 "Tick replay (experimental): menus, HUD and other UI animations move every "
                 "frame between ticks. Needs tick replay on.");
SBX_SETTING_DECLARE(bool, subtick);
SBX_SETTING_DECLARE(bool, native_ui_movies);     // game/ui_movies.cpp
SBX_SETTING_DECLARE(bool, native_render_queue);  // game/render_queue.cpp

namespace subtick {

namespace {

// The UI movies' command list (UiMovie::SetRenderer's, sub_82582E90).
constexpr uint32_t kUiCommandList = 0x8297307C;
constexpr uint32_t kVerticesPerGlyph = 6;
// A text's move over a tick past this is a wrap of a scrolling text or a
// jump, not motion (as render-only passes blend the ticker).
constexpr float kTextJump = 64.0f;
// Texture coordinates that move further than this in a tick are a switch
// (another sprite of the sheet), kept as the tick drew them.
constexpr float kTexcoordJump = 0.05f;

struct Captured {
  uint64_t key = 0;  // what tells the draw apart within the movie
  std::vector<uint8_t> bytes;
  std::array<int16_t, 4> clip{};
  bool clipped = false;
  bool text = false, scrolling = false;
  int32_t x = 0, y = 0;
};

enum class Phase { kNone, kTick, kSample };
Phase g_phase = Phase::kNone;
int g_sample = 0;
uint32_t g_movie = 0;
std::vector<Captured> g_tick;
std::array<std::vector<Captured>, 2> g_samples;

// The command lists put back after a sample.
struct ListCopy {
  uint32_t address = 0;
  uint8_t bytes[sizeof(game::CommandList)] = {};
};
std::array<ListCopy, 2> g_lists;
uint32_t g_list_count = 0;
uint32_t g_open_chunks = 0;

// Notes since the last hand-over, and the pass they belong to.
std::vector<UiDrawNote> g_pending;
uint64_t g_pending_pass = ~0ull;

// Per movie update (the movie and its update's turn this pass): the draws
// that moved on the last list's tick, so a draw that just stopped is still
// claimed once (the screen-space extrapolation would carry it on past its
// end).
struct Moved {
  uint64_t list = 0;
  std::unordered_set<uint64_t> draws;
};
std::unordered_map<uint64_t, Moved> g_moved;
uint64_t g_lists_taken = 0;
uint64_t g_turn_pass = ~0ull;
std::unordered_map<uint32_t, uint32_t> g_turns;  // movie -> updates this pass

std::mutex g_counts_mutex;
UiSampleCounts g_counts;

uint64_t Mix(uint64_t h, uint64_t v) {
  h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  return h;
}

uint32_t LoadWord(const uint8_t* p) {
  uint32_t w;
  std::memcpy(&w, p, 4);
  return std::byteswap(w);
}

void StoreWord(uint8_t* p, uint32_t w) {
  w = std::byteswap(w);
  std::memcpy(p, &w, 4);
}

float LoadFloat(const uint8_t* p) { return std::bit_cast<float>(LoadWord(p)); }
void StoreFloat(uint8_t* p, float v) { StoreWord(p, std::bit_cast<uint32_t>(v)); }

std::vector<Captured>* Target() {
  if (g_phase == Phase::kTick) {
    return &g_tick;
  }
  if (g_phase == Phase::kSample) {
    return &g_samples[size_t(g_sample)];
  }
  return nullptr;
}

std::vector<uint8_t> CopyVertices(uint32_t address, uint32_t count) {
  const uint8_t* from = guest::Host(address);
  return std::vector<uint8_t>(from, from + size_t(count) * kUiVertexBytes);
}

// For each tick draw, its index in `samples`, or -1: in order, each taking
// the next sample draw with its key a little way on (a node shown in one and
// not the other leaves the rest paired).
std::vector<int> Pair(const std::vector<Captured>& tick, const std::vector<Captured>& samples) {
  constexpr size_t kLookAhead = 32;
  std::vector<int> pairs(tick.size(), -1);
  size_t next = 0;
  for (size_t i = 0; i < tick.size(); i++) {
    for (size_t k = next; k < samples.size() && k < next + kLookAhead; k++) {
      if (samples[k].key == tick[i].key) {
        pairs[i] = int(k);
        next = k + 1;
        break;
      }
    }
  }
  return pairs;
}

// A text moved as a whole by its style's move (the glyphs as the tick drew
// them; the scissor clips them as the tick did).
bool Shifted(const Captured& tick, const Captured& sample, std::vector<uint8_t>& out) {
  const float dx = float(sample.x - tick.x), dy = float(sample.y - tick.y);
  out = tick.bytes;
  if (std::abs(dx) > kTextJump || std::abs(dy) > kTextJump) {
    return false;  // a scrolling text's wrap
  }
  for (size_t v = 0; v + kUiVertexBytes <= out.size(); v += kUiVertexBytes) {
    StoreFloat(out.data() + v, LoadFloat(out.data() + v) + dx);
    StoreFloat(out.data() + v + 4, LoadFloat(out.data() + v + 4) + dy);
  }
  return true;
}

// The sample's vertices for a tick draw, as the tick's layout has them.
void SampleVertices(const Captured& tick, const Captured& sample, std::vector<uint8_t>& out,
                    bool& shifted) {
  shifted = false;
  if (tick.text) {
    // The same glyphs (texture coordinates unchanged) take the sample's
    // vertices; a scrolling text, or one whose glyphs changed (clipped
    // differently, another string), moves as a whole.
    bool same = !tick.scrolling && sample.bytes.size() == tick.bytes.size();
    for (size_t v = 0; same && v + kUiVertexBytes <= tick.bytes.size(); v += kUiVertexBytes) {
      same = std::memcmp(tick.bytes.data() + v + 16, sample.bytes.data() + v + 16, 8) == 0;
    }
    if (same) {
      out = sample.bytes;
      return;
    }
    shifted = Shifted(tick, sample, out);
    return;
  }
  out = sample.bytes;
  // Texture coordinates that jumped (another sprite of the sheet) stay the tick's.
  bool jumped = false;
  for (size_t v = 0; v + kUiVertexBytes <= out.size() && !jumped; v += kUiVertexBytes) {
    for (size_t w = 16; w < 24; w += 4) {
      const float a = LoadFloat(tick.bytes.data() + v + w), b = LoadFloat(out.data() + v + w);
      jumped = jumped || !(std::abs(b - a) <= kTexcoordJump);
    }
  }
  if (jumped) {
    for (size_t v = 0; v + kUiVertexBytes <= out.size(); v += kUiVertexBytes) {
      std::memcpy(out.data() + v + 16, tick.bytes.data() + v + 16, 8);
    }
  }
}

void Count(const UiSampleCounts& add) {
  std::lock_guard lock(g_counts_mutex);
  g_counts.movies += add.movies;
  g_counts.noted += add.noted;
  g_counts.held += add.held;
  g_counts.unpaired += add.unpaired;
  g_counts.shifted += add.shifted;
  g_counts.skipped += add.skipped;
}

}  // namespace

uint64_t UiDraw_Hash(const uint8_t* bytes, size_t size) {
  uint64_t h = 0xCBF29CE484222325ull ^ size;
  size_t i = 0;
  for (; i + 8 <= size; i += 8) {
    uint64_t v;
    std::memcpy(&v, bytes + i, 8);
    h = (h ^ v) * 0x100000001B3ull;
    h ^= h >> 29;
  }
  for (; i < size; i++) {
    h = (h ^ bytes[i]) * 0x100000001B3ull;
  }
  return h;
}

void UiDraw_Lerp(const uint8_t* a, const uint8_t* b, float t, uint8_t* out, size_t size) {
  for (size_t v = 0; v + kUiVertexBytes <= size; v += kUiVertexBytes) {
    for (size_t w = 0; w < kUiVertexBytes; w += 4) {
      const uint32_t x = LoadWord(a + v + w), y = LoadWord(b + v + w);
      if (x == y) {
        StoreWord(out + v + w, x);
        continue;
      }
      if (w == 12) {
        // The color: a, r, g, b bytes.
        uint32_t c = 0;
        for (int shift = 0; shift < 32; shift += 8) {
          const float from = float((x >> shift) & 0xFF), to = float((y >> shift) & 0xFF);
          const float value = std::clamp(std::round(from + (to - from) * t), 0.0f, 255.0f);
          c |= uint32_t(value) << shift;
        }
        StoreWord(out + v + w, c);
        continue;
      }
      const float from = std::bit_cast<float>(x), to = std::bit_cast<float>(y);
      const float value = from + (to - from) * t;
      StoreWord(out + v + w, std::isfinite(value) ? std::bit_cast<uint32_t>(value) : x);
    }
  }
}

bool UiSamples_Wanted() {
  return SBX_GET(tick_replay_ui) && SBX_GET(subtick) && SBX_GET(native_ui_movies) &&
         SBX_GET(native_render_queue) && TickReplay_Mode() == TickReplayMode::kOn;
}

void UiSamples_BeginMovie(uint32_t movie) {
  g_movie = movie;
  g_tick.clear();
  g_samples[0].clear();
  g_samples[1].clear();
  g_phase = Phase::kTick;
}

void UiSamples_EndTickDraw() { g_phase = Phase::kNone; }

bool UiSamples_BeginSample(int index) {
  // The samples' draws are recorded into the command lists and dropped by the
  // render queue; the lists are put back after, so they take no room.
  g_list_count = 0;
  uint32_t addresses[2] = {*guest::At<guest::u32_be>(kUiCommandList), 0};
  const uint32_t font = *guest::At<guest::u32_be>(game::kFont);
  if (font != 0) {
    addresses[1] = guest::At<game::Font>(font)->command_list;
  }
  for (uint32_t address : addresses) {
    if (address == 0 || (g_list_count == 1 && g_lists[0].address == address)) {
      continue;
    }
    // Not in the middle of a chunk, and a quarter of the list still free (a
    // full list gives no room and the recorders would write at 0).
    const game::CommandList* list = guest::At<game::CommandList>(address);
    const uint32_t limit = list->slot_limit;
    if (list->chunk_open != 0 || uint32_t(list->slots_used) > limit - limit / 4) {
      Count({.skipped = 1});
      return false;
    }
    ListCopy& copy = g_lists[g_list_count++];
    copy.address = address;
    std::memcpy(copy.bytes, guest::Host(address), sizeof(copy.bytes));
  }
  g_open_chunks = *guest::At<guest::u32_be>(game::kOpenChunks);
  g_sample = index;
  g_samples[size_t(index)].clear();
  g_phase = Phase::kSample;
  return true;
}

void UiSamples_EndSample() {
  g_phase = Phase::kNone;
  for (uint32_t i = 0; i < g_list_count; i++) {
    std::memcpy(guest::Host(g_lists[i].address), g_lists[i].bytes, sizeof(g_lists[i].bytes));
  }
  *guest::At<guest::u32_be>(game::kOpenChunks) = g_open_chunks;
  g_list_count = 0;
}

bool UiSamples_Sampling() { return g_phase == Phase::kSample; }

float UiSamples_Progress() { return 0.5f * float(g_sample + 1); }

void UiSamples_NoteQuad(uint32_t vertices, uint32_t count, uint32_t layer, uint32_t texture,
                        uint32_t blend, bool clipped, const int16_t clip[4]) {
  std::vector<Captured>* to = Target();
  if (!to || vertices == 0 || count == 0) {
    return;
  }
  Captured& c = to->emplace_back();
  c.key = Mix(Mix(Mix(Mix(1, layer), texture), blend), count);
  c.bytes = CopyVertices(vertices, count);
  c.clipped = clipped;
  std::copy(clip, clip + 4, c.clip.begin());
}

void UiSamples_NoteText(uint32_t text_id, uint32_t layer, bool scrolling, int32_t x, int32_t y,
                        bool clipped, const int16_t clip[4]) {
  std::vector<Captured>* to = Target();
  if (!to) {
    return;
  }
  const game::FontChannels* channels = guest::At<game::FontChannels>(game::kFontChannels);
  for (uint32_t i = 0; i < 4; i++) {
    const uint32_t count = channels->glyph_counts[i] * kVerticesPerGlyph;
    if (count == 0 || channels->vertices[i] == 0) {
      continue;
    }
    Captured& c = to->emplace_back();
    c.key = Mix(Mix(Mix(2, text_id), layer), i);
    c.bytes = CopyVertices(channels->vertices[i], count);
    c.clipped = clipped;
    std::copy(clip, clip + 4, c.clip.begin());
    c.text = true;
    c.scrolling = scrolling;
    c.x = x;
    c.y = y;
  }
}

void UiSamples_FinishMovie() {
  g_phase = Phase::kNone;
  const uint64_t pass = GameMessages_PassNumber();
  if (pass != g_pending_pass) {
    g_pending.clear();  // a pass whose list wasn't taken
    g_pending_pass = pass;
  }
  if (pass != g_turn_pass) {
    g_turns.clear();
    g_turn_pass = pass;
  }
  const uint64_t update = Mix(g_movie, g_turns[g_movie]++);
  Moved& last = g_moved[update];
  const bool last_valid = last.list != 0 && last.list == g_lists_taken;
  Moved now;
  now.list = g_lists_taken + 1;
  UiSampleCounts counts;
  counts.movies = 1;
  const std::vector<int> pairs[2] = {Pair(g_tick, g_samples[0]), Pair(g_tick, g_samples[1])};
  std::unordered_map<uint64_t, uint32_t> seen;
  for (size_t i = 0; i < g_tick.size(); i++) {
    const Captured& tick = g_tick[i];
    const uint64_t identity = Mix(tick.key, seen[tick.key]++);
    UiDrawNote note;
    note.clip[0] = tick.clip;
    note.clipped = tick.clipped;
    bool have[2] = {false, false};
    for (int k = 0; k < 2; k++) {
      const int p = pairs[k][i];
      if (p < 0) {
        counts.unpaired++;
        continue;
      }
      const Captured& sample = g_samples[size_t(k)][size_t(p)];
      bool shifted = false;
      SampleVertices(tick, sample, note.at[size_t(k)], shifted);
      counts.shifted += shifted;
      note.clip[size_t(k) + 1] = tick.clipped && sample.clipped ? sample.clip : tick.clip;
      have[k] = true;
    }
    // Half a tick on missing: halfway to the whole tick; a whole tick on
    // missing (gone by then): held at half a tick on.
    if (!have[0] && have[1]) {
      note.at[0].resize(tick.bytes.size());
      UiDraw_Lerp(tick.bytes.data(), note.at[1].data(), 0.5f, note.at[0].data(), tick.bytes.size());
      for (int k = 0; k < 4; k++) {
        note.clip[1][size_t(k)] = int16_t((note.clip[0][size_t(k)] + note.clip[2][size_t(k)]) / 2);
      }
    } else if (have[0] && !have[1]) {
      note.at[1] = note.at[0];
      note.clip[2] = note.clip[1];
    }
    const bool moves = (have[0] || have[1]) &&
                       (note.at[0] != tick.bytes || note.at[1] != tick.bytes ||
                        note.clip[1] != note.clip[0] || note.clip[2] != note.clip[0]);
    if (moves) {
      now.draws.insert(identity);
      counts.noted++;
    } else if (last_valid && last.draws.contains(identity)) {
      note.at[0].clear();
      note.at[1].clear();
      note.clip[1] = note.clip[2] = note.clip[0];
      counts.held++;
    } else {
      continue;  // still: left to the screen-space extrapolation
    }
    note.tick = tick.bytes;
    note.hash = UiDraw_Hash(note.tick.data(), note.tick.size());
    g_pending.push_back(std::move(note));
  }
  last = std::move(now);
  g_tick.clear();
  g_samples[0].clear();
  g_samples[1].clear();
  Count(counts);
}

void UiSamples_TakeNotes(std::vector<UiDrawNote>& out) {
  g_lists_taken++;
  if (g_pending_pass == GameMessages_PassNumber()) {
    out.swap(g_pending);
  }
  g_pending.clear();
  // Updates that didn't run this list are forgotten.
  std::erase_if(g_moved, [](const auto& entry) { return entry.second.list + 1 < g_lists_taken; });
}

void UiSamples_DropNotes() { g_pending.clear(); }

UiSampleCounts UiSamples_TakeCounts() {
  std::lock_guard lock(g_counts_mutex);
  const UiSampleCounts counts = g_counts;
  g_counts = {};
  return counts;
}

}  // namespace subtick
