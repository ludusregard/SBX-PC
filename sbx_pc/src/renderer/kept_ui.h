// Tick replay's UI movies on frames between ticks (--tick_replay_ui): a kept
// draw the tick noted as a UI movie's (subtick/ui_samples.h), found by its
// vertices, is drawn between the tick's vertices and its samples half a tick
// and a whole tick on, at the frame's time since the tick frame (a - a0, as
// the cameras and cars move on from the tick frame). The tick frame shows
// the movies at the tick's time, so the frames between carry them on from
// there and reach the next tick's draw as it comes.
//
// Render thread only.

#pragma once

#include <cstdint>

namespace renderer {

struct KeptFrame;
struct KeptDraw;
struct KeptConstants;

// After KeptPatches_Apply, for a kept draw with inline vertices (`tick_bytes`
// its vertices as the tick drew them): a noted UI draw's vertices are set to
// the frame's time (replacing the screen-space extrapolation). Returns
// whether its scissor moves too, with the move (left, top, right, bottom, in
// the scissor's units) in `scissor_move`.
bool KeptUi_Apply(const KeptFrame& kept, const KeptDraw& draw, const uint8_t* tick_bytes,
                  KeptConstants& constants, float amount, int32_t scissor_move[4]);

// --log_tick_replay: one line with the draws moved since the last call and
// the main thread's samples.
void KeptUi_Log();

}  // namespace renderer
