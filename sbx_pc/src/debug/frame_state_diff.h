// Finds game state that advances on render-only passes (--find_per_frame_state),
// which would run too fast with --subtick. Guest memory is compared around a
// sampled render-only pass; words that step like a timer are logged and, once
// seen in two samples, checked around every tick handler and delivered message
// to name the code that advances them. One sample every
// --find_per_frame_state_interval_ms (0: every pass; slow).

#pragma once

#include <cstdint>

namespace debug {

// Main thread, as a main loop pass starts (after the frame wait).
void FrameStateDiff_OnPassStart(uint8_t* base, bool render_only, bool in_race);

// Main thread, around a tick handler or delivered message on render-only passes.
void FrameStateDiff_Before(uint8_t* base);
void FrameStateDiff_After(uint8_t* base, const char* kind, uint32_t id);

}  // namespace debug
