// The video scaler's filters (renderer::device's SendScaler): the filter
// types picked for the scaling, and each direction's coefficient table (16
// phases of up to 10 taps, in 1.9-style fixed point) with the scaler's
// register words, written as the graphics library writes them.
//
// The filter shapes use the library's vector math (its x^y, 2^x, sine and
// square root on the vector unit): scaler_filters.cpp reproduces each of
// those steps as the generated code does them, so every word matches.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace renderer::device::scaler {

using guest::Guest;

// The scaler's filters and register words for a source part, an output
// place and a front buffer (each two 16-bit halves: x or width high, y or
// height low; source 0, 0 for the whole front buffer). `height_filter` and
// `width_filter` are the filter type words (0: picked here, then written);
// `height_parameters` and `width_parameters` three floats each (sharpness
// and the like, clamped to -1..1); `tables` the 1408-byte record written.
// 0 when the scaling can't be done (too much shrinking for the display's
// clock), with the table not written (the types may be); else 1.
uint32_t MakeFilters(Guest& g, uint32_t device, uint32_t source_xy, uint32_t source_wh,
                     uint32_t output_xy, uint32_t output_wh, uint32_t front_buffer_wh,
                     uint32_t height_filter, uint32_t height_parameters, uint32_t width_filter,
                     uint32_t width_parameters, uint32_t tables);

}  // namespace renderer::device::scaler
