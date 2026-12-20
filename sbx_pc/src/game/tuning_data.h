// The tuning's designer numbers as data: SBX's engine tables TuningConstants,
// CarInchUps and WheelBrands (launcher/engine_tables.cpp has their stock rows,
// TABLES.xml their fields). Packages patch them like any table; the stock rows
// are the numbers the native code held, so the stock game reads the same.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game::tuning_data {

using guest::f32_be;
using guest::i32_be;

struct TuningConstantsRow {
  f32_be wheel_mass_off;   // TuneWheels: an aftermarket wheel's mass off its axle
  f32_be mass_per_inch;    // TuneWheels: added per inch-up
  f32_be width_per_inch;   // Tire::InchUp: the tire's width per inch-up
  f32_be offset_track;     // TuneTracks: track per wheel offset
  f32_be kit_track;        // TuneAero: track per body kit word
  f32_be no_spoiler_mass;  // TuneAero: rear mass off with the spoiler taken off
  f32_be word_152_mass;    // ApplyTuning: front mass off with set-up word +152 set
  f32_be curve_dip;        // RaiseTorqueCurve: a raised point's cap
};
static_assert(sizeof(TuningConstantsRow) == 32);

struct WheelBrandRow {
  i32_be first;          // its first stock wheel number
  i32_be count;          // its stock wheels
  i32_be logo;           // the brand page's logo texture entry, -1 none
  i32_be tab_animation;  // the tuning movie's named animation
  i32_be name;           // its name's string id
  i32_be price;          // each stock wheel's price
};
static_assert(sizeof(WheelBrandRow) == 24);

const TuningConstantsRow& Constants();

// The inch-ups the wheel shop offers a car (its row; 0 for a stock car past the rows).
int32_t MaxInchUp(int32_t car_id);

// The stock brands (17 rows, unless a patch adds rows).
uint32_t StockBrandCount();
const WheelBrandRow& Brand(uint32_t brand);  // brand < StockBrandCount()
// The stock brand a stock wheel number is in, and its index there; false past them.
bool BrandOfNumber(int32_t number, uint32_t& brand, int32_t& index);

}  // namespace game::tuning_data
