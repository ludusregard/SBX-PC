// Tick replay's UI movies (--tick_replay_ui): the UI movies' draws at the
// frame's time on frames between ticks.
//
// On a tick, right after a UI movie's update has advanced and drawn it
// (UiMovie::Update, subtick/per_frame_logic.cpp), the movie is drawn twice
// more without advancing: from its state before the update with its running
// animations moved on by half a tick and a whole tick, as render-only passes
// draw it with tick replay off. Those draws go nowhere (the render queue drops
// them and the command list is put back); their vertices are paired with the
// tick's own draws and go with the tick's list (TickNotes::ui_draws). Frames
// between ticks find the tick's draws in the kept frame by their vertices and
// draw them between the three samples at the frame's time since the tick
// frame (renderer/kept_ui.h).

#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace subtick {

// One UI draw of a tick: its vertices as the tick recorded them (24-byte
// vertices: x, y, z, color, u, v; guest byte order), and as drawn half a tick
// and a whole tick on (both empty: drawn as the tick drew it, which keeps the
// screen-space extrapolation off a draw that just stopped). `clip`: its
// scissor (left, top, right, bottom as recorded) at the tick and the samples.
struct UiDrawNote {
  std::vector<uint8_t> tick;
  std::array<std::vector<uint8_t>, 2> at;
  std::array<std::array<int16_t, 4>, 3> clip{};
  bool clipped = false;
  uint64_t hash = 0;  // UiDraw_Hash of `tick`
};

constexpr uint32_t kUiVertexBytes = 24;

uint64_t UiDraw_Hash(const uint8_t* bytes, size_t size);
// Vertices `a` to `b` at t (0 to 1): positions and texture coordinates
// linearly, colors per channel. At t 0 the result is `a` exactly.
void UiDraw_Lerp(const uint8_t* a, const uint8_t* b, float t, uint8_t* out, size_t size);

// Main thread. Whether this tick's UI movie updates are sampled (tick replay
// on, tick_replay_ui and subtick; the UI movies and render queue native).
bool UiSamples_Wanted();
// Around a UI movie's own update on a tick: its draws are noted as the tick's.
void UiSamples_BeginMovie(uint32_t movie);
void UiSamples_EndTickDraw();
// Around each sample (0: half a tick on, 1: a whole tick): false when it
// can't be taken (a command list chunk open). Sampling() is true between.
bool UiSamples_BeginSample(int index);
void UiSamples_EndSample();
bool UiSamples_Sampling();
// The sample's time since the tick, in ticks (0.5 or 1).
float UiSamples_Progress();
// After the samples: the tick's draws paired with theirs, noted for the list.
void UiSamples_FinishMovie();

// From the UI movie drawing while noting (no-ops otherwise): a quad's
// vertices (guest address, count) with what tells it apart in the movie
// (layer key, texture, blend) and its scissor; a queued text's glyph draws
// (read from the font's channels after Font::Draw), its style's x and y
// and whether it scrolls (the ticker).
void UiSamples_NoteQuad(uint32_t vertices, uint32_t count, uint32_t layer, uint32_t texture,
                        uint32_t blend, bool clipped, const int16_t clip[4]);
void UiSamples_NoteText(uint32_t text_id, uint32_t layer, bool scrolling, int32_t x, int32_t y,
                        bool clipped, const int16_t clip[4]);

// Main thread, as a list is handed over (TickNotes_Seal): the notes since the
// last list.
void UiSamples_TakeNotes(std::vector<UiDrawNote>& out);
void UiSamples_DropNotes();

// --log_tick_replay: the main thread's side, summed until taken.
struct UiSampleCounts {
  uint64_t movies = 0;     // movie updates sampled
  uint64_t noted = 0;      // draws noted moving
  uint64_t held = 0;       // draws noted still after moving the tick before
  uint64_t unpaired = 0;   // tick draws a sample had no match for
  uint64_t shifted = 0;    // texts moved as a whole (scrolling, or glyphs changed)
  uint64_t skipped = 0;    // samples not taken (a chunk open, the list 3/4 full)
};
UiSampleCounts UiSamples_TakeCounts();

}  // namespace subtick
