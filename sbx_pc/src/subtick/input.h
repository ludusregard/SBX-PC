// Input sampled between ticks for the cars' two physics steps a tick
// (--subtick, --subtick_input).

#pragma once

#include "guest.h"

#include <cstdint>
#include <vector>

namespace guest {
struct Guest;
}

namespace subtick {

// The wrapped input calls (input.cpp): ActionMappers::Update (sub_8210B140,
// `list` the mapper list), ActionMapper::Update (sub_8210C4A8) and
// PlayerControl::ReadPad (sub_8215DBF8: `record` the car input record; the
// game's answer back).
uint32_t UpdateActionMappers(guest::Guest& g, uint32_t list);
void UpdateActionMapper(guest::Guest& g, uint32_t mapper);
uint32_t ReadPlayerPad(guest::Guest& g, uint32_t record, uint32_t vehicle, uint32_t pad,
                       uint32_t dispatcher, uint32_t may_pause);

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
void Input_OnRenderOnlyPass(guest::Guest& g, float progress);

// Main thread: the last sample carries over as the next tick's first.
void Input_OnLogicPassFinished();

// The tick's physics input from its samples, oldest first (the first is last
// tick's and gets no weight).
ControlSample Input_Aggregate(const std::vector<ControlSample>& samples);

// Write leaves the rest of the record alone.
ControlSample Input_ReadSample(uint8_t* base, uint32_t record);
void Input_WriteSample(uint8_t* base, uint32_t record, const ControlSample& sample);

}  // namespace subtick
