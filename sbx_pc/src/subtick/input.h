// Input sampled between ticks for the cars' two physics steps a tick
// (--subtick, --subtick_input).

#pragma once

#include "guest.h"

#include <cstdint>
#include <vector>

namespace subtick {

// The analog part of a car's control record, as the record builder
// (sub_8215DBF8) works it out.
struct ControlSample {
  float at = 0;  // 0 the last tick, 1 this tick
  int16_t axes[5] = {};  // record +4, +6, +8, +10, +12
  uint32_t presence = 0;  // record word 0's bits 0x4, 0x8 and 0x8000
};

// Word 0 bits set when axes 0, 1 and 3 are non-zero.
constexpr uint32_t kAxisOffsets[5] = {4, 6, 8, 10, 12};
constexpr uint32_t kPresenceBits = 0x4 | 0x8 | 0x8000;

// Main thread, start of a render-only pass: rereads the pads' analog values
// (digital state is put back, so presses still count once a tick) and takes a
// sample per player.
void Input_OnRenderOnlyPass(PPCContext& ctx, uint8_t* base, float progress);

// Main thread: the last sample carries over as the next tick's first.
void Input_OnLogicPassFinished();

// The tick's physics input from its samples, oldest first (the first is last
// tick's and gets no weight).
ControlSample Input_Aggregate(const std::vector<ControlSample>& samples);

// Write leaves the rest of the record alone.
ControlSample Input_ReadSample(uint8_t* base, uint32_t record);
void Input_WriteSample(uint8_t* base, uint32_t record, const ControlSample& sample);

}  // namespace subtick
