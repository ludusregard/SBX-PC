// Tick replay's UI movies on frames between ticks (renderer/kept_ui.h).

#include "renderer/kept_ui.h"

#include "base/log.h"
#include "base/settings.h"
#include "renderer/kept_frame.h"
#include "renderer/kept_patches.h"
#include "subtick/ui_blend.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

SBX_SETTING_DECLARE(bool, tick_replay_ui);  // subtick/ui_samples.cpp

namespace renderer {

namespace {

struct State {
  // The kept frame the lookups are for, and its notes.
  uint64_t frame_serial = ~0ull;
  std::shared_ptr<const subtick::TickNotes> notes;
  std::unordered_multimap<uint64_t, uint32_t> by_hash;  // note index by its tick vertices
  std::vector<int32_t> by_draw;  // kept draw -> note (-1 none, -2 not looked up yet)
  std::vector<uint8_t> taken;    // notes already given to a draw
  // --log_tick_replay
  uint64_t moved = 0, held = 0, scissors = 0;
};

State& S() {
  static State state;
  return state;
}

void Prepare(State& s, const KeptFrame& kept) {
  if (kept.frame_serial == s.frame_serial) {
    return;
  }
  s.frame_serial = kept.frame_serial;
  s.notes = subtick::TickNotes_Find(kept.info->serial);
  s.by_hash.clear();
  s.by_draw.assign(kept.draws.size(), -2);
  s.taken.clear();
  if (!s.notes) {
    return;
  }
  const auto& notes = s.notes->ui_draws;
  s.taken.assign(notes.size(), 0);
  for (uint32_t i = 0; i < notes.size(); i++) {
    s.by_hash.emplace(notes[i].hash, i);
  }
}

// The note whose tick vertices are the draw's: the first not given to
// another draw (the same vertices drawn twice take one each, in order).
int32_t Find(State& s, const uint8_t* bytes, uint32_t size) {
  if (s.by_hash.empty()) {
    return -1;
  }
  const auto& notes = s.notes->ui_draws;
  const auto [first, last] = s.by_hash.equal_range(subtick::UiDraw_Hash(bytes, size));
  int32_t free = -1, any = -1;  // the lowest matching note not taken, and any
  for (auto it = first; it != last; ++it) {
    const subtick::UiDrawNote& note = notes[it->second];
    if (note.tick.size() != size || std::memcmp(note.tick.data(), bytes, size) != 0) {
      continue;
    }
    const int32_t i = int32_t(it->second);
    any = any < 0 ? i : std::min(any, i);
    if (!s.taken[size_t(i)]) {
      free = free < 0 ? i : std::min(free, i);
    }
  }
  const int32_t found = free >= 0 ? free : any;
  if (found >= 0) {
    s.taken[size_t(found)] = 1;
  }
  return found;
}

}  // namespace

bool KeptUi_Apply(const KeptFrame& kept, const KeptDraw& draw, const uint8_t* tick_bytes,
                  KeptConstants& c, float amount, int32_t scissor_move[4]) {
  std::fill(scissor_move, scissor_move + 4, 0);
  if (!SBX_GET(tick_replay_ui) || !kept.info || !c.inline_vertices || !tick_bytes ||
      c.inline_stride != subtick::kUiVertexBytes || c.inline_bytes == 0) {
    return false;
  }
  State& s = S();
  Prepare(s, kept);
  const ptrdiff_t index = &draw - kept.draws.data();
  if (!s.notes || index < 0 || size_t(index) >= s.by_draw.size()) {
    return false;
  }
  int32_t& n = s.by_draw[size_t(index)];
  if (n == -2) {
    n = Find(s, tick_bytes, c.inline_bytes);
  }
  if (n < 0) {
    return false;
  }
  const subtick::UiDrawNote& note = s.notes->ui_draws[size_t(n)];
  const float t = std::clamp(amount - kept.info->amount, 0.0f, 1.0f);
  const bool counted = t > 0.0f;  // not the self-test at the tick's point
  if (note.at[0].size() != note.tick.size() || note.at[1].size() != note.tick.size()) {
    // Still since the last tick: as the tick drew it.
    std::memcpy(c.inline_vertices, note.tick.data(), note.tick.size());
    s.held += counted;
    return false;
  }
  // Between the tick and half a tick on, then on to a whole tick.
  const bool first_half = t <= 0.5f;
  const uint8_t* from = first_half ? note.tick.data() : note.at[0].data();
  const uint8_t* to = first_half ? note.at[0].data() : note.at[1].data();
  const float u = first_half ? 2.0f * t : 2.0f * t - 1.0f;
  subtick::UiDraw_Lerp(from, to, u, c.inline_vertices, note.tick.size());
  s.moved += counted;
  if (!note.clipped) {
    return false;
  }
  const auto& clip_from = note.clip[first_half ? 0 : 1];
  const auto& clip_to = note.clip[first_half ? 1 : 2];
  bool moved = false;
  for (int k = 0; k < 4; k++) {
    const float value = float(clip_from[size_t(k)]) +
                        float(clip_to[size_t(k)] - clip_from[size_t(k)]) * u;
    scissor_move[k] = int32_t(std::lround(value)) - int32_t(note.clip[0][size_t(k)]);
    moved = moved || scissor_move[k] != 0;
  }
  s.scissors += moved && counted;
  return moved;
}

void KeptUi_Log() {
  State& s = S();
  const subtick::UiSampleCounts m = subtick::UiSamples_TakeCounts();
  if (s.moved + s.held + m.movies == 0) {
    return;
  }
  SBX_LOG_INFO("tick replay: UI movies: {} draws moved to the frame's time ({} with their "
               "scissor), {} held as the tick drew them (stopped since the tick before); main "
               "thread: {} movie updates sampled, {} draws noted moving, {} noted still after "
               "moving, {} draws with no match in a sample, {} texts moved as a whole, {} "
               "samples skipped (a command list chunk open or 3/4 full)",
               s.moved, s.scissors, s.held, m.movies, m.noted, m.held, m.unpaired, m.shifted,
               m.skipped);
  s.moved = s.held = s.scissors = 0;
}

}  // namespace renderer
