// Car parameter tables (assets 72 to 83) in memory: the parameter object at
// [0x826B2B28], each car's 8,432-byte spec, the wheels and the aero parts.
// The tables load little-endian and are swapped in place; the aero parts are
// swapped as they're copied out. Words that are only swapped are named by
// offset.

#pragma once

#include "game/guest_types.h"

#include <bit>

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

// Reverses a field's bytes in place.
template <typename T>
void SwapBytes(guest::be<T>& field) {
  field.raw = std::byteswap(field.raw);
}

template <typename T, size_t N>
void SwapBytes(guest::be<T> (&fields)[N]) {
  for (auto& field : fields) {
    SwapBytes(field);
  }
}

// Swapped as three words with w set to 1.0 (sub_820C94F0).
struct SpecVector {
  u32_be xyz[3];
  f32_be w;
};
GUEST_SIZE(SpecVector, 16);

struct SpecBlock264 {
  u32_be words_0[3];
  uint8_t unknown_12[4];
  u32_be words_16[3];
  uint8_t unknown_28[4];
  u32_be words_32[15];
};
GUEST_SIZE(SpecBlock264, 92);

// Read by Vehicle::SetupFromCar.
struct SpecBlock1 {
  // Two views: the words as the load swaps them, and their meaning
  // (game/vehicle_setup.cpp).
  union {
    struct {
      uint8_t unknown_0[16];
      SpecVector vectors[5];
      u32_be matrices[2][16];
      u32_be words_224[5];
      u32_be words_244[5];
      SpecBlock264 block_264;
      u32_be words_356[3];
      u32_be words_368[40];
      u32_be words_528[28];
    };
    struct {
      uint8_t unknown_0_b[16];
      f32_be inertia_factors[3];
      uint8_t unknown_28[4];
      f32_be dimensions[3];  // Length, height, width.
      uint8_t unknown_44[4];
      f32_be center_of_mass_offset[3];
      uint8_t unknown_60[4];
      f32_be box_low[3];  // Collision box corners.
      uint8_t unknown_76[4];
      f32_be box_high[3];
      uint8_t unknown_92[4];
      f32_be front_camber;  // Degrees.
      f32_be front_angle_212;
      f32_be front_tire_48;
      f32_be front_grip_factor;
      f32_be front_152;
      f32_be front_156;
      uint8_t unknown_120[16];
      f32_be front_differential[3];
      f32_be front_height;
      f32_be front_suspension_24;
      f32_be front_preload;
      f32_be rear_camber;  // Degrees.
      f32_be rear_angle_212;
      f32_be rear_tire_48;
      f32_be rear_grip_factor;
      f32_be rear_152;
      f32_be rear_156;
      uint8_t unknown_184[16];
      f32_be rear_differential[3];
      f32_be rear_height;
      f32_be rear_suspension_24;
      f32_be rear_preload;
      f32_be front_suspension[3];  // Spring, bump, rebound.
      f32_be front_ride_height;
      f32_be front_anti_roll;
      f32_be rear_suspension[3];
      f32_be rear_ride_height;
      f32_be rear_anti_roll;
      f32_be front_brake_fade;
      f32_be front_brake;
      f32_be front_abs_threshold;
      uint8_t unknown_276[4];
      f32_be rear_brake_fade;
      f32_be rear_brake;
      f32_be rear_abs_threshold;
      uint8_t unknown_292[4];
      f32_be brake_heat_limit;
      f32_be brake_heat_start;
      f32_be unknown_332_value;
      f32_be handbrake_rate;
      f32_be unknown_148_value;
      f32_be unknown_308_value;
      f32_be brake_split;
      f32_be values_276[8];  // CarData::unknown_276.
      u32_be drive_type;
      u32_be axle_table_index;
      f32_be front_torque_share;
      u32_be gear_count;
      f32_be final_drive;
      f32_be unknown_1540;
      f32_be unknown_1544;
      f32_be gear_ratios[9];  // Reverse first; negatives are made positive.
      f32_be gear_table_1464[9];
      f32_be gear_table_1500[9];
      f32_be shift_times[9];
      uint8_t unknown_528[4];
      f32_be mass;
      f32_be wheelbase;
      f32_be front_track;
      f32_be rear_track;
      f32_be front_wheel_offset;  // Added to the track with non-stock wheels.
      f32_be rear_wheel_offset;
      f32_be reverse_throttle_rate;
      f32_be front_lift;
      f32_be rear_lift;
      f32_be aero_1708;
      f32_be aero_1704;
      f32_be box_1792;
      f32_be box_1796;
      f32_be load_transfer[3];
      f32_be roll_axis_w;
      f32_be idle_rpm;
      f32_be unknown_1832;
      f32_be front_mass_share;
      f32_be rear_mass_share;
      f32_be steering_rate;
      f32_be steering_return_rate;
      f32_be steering_328;
      f32_be max_steering_angle;
      u32_be unknown_632;  // Car::SetModel: settings levels 4 and 5.
      u32_be unknown_636;
    };
  };
};
GUEST_SIZE(SpecBlock1, 640);
GUEST_OFFSET(SpecBlock1, matrices, 96);
GUEST_OFFSET(SpecBlock1, block_264, 264);
GUEST_OFFSET(SpecBlock1, words_528, 528);
GUEST_OFFSET(SpecBlock1, inertia_factors, 16);
GUEST_OFFSET(SpecBlock1, dimensions, 32);
GUEST_OFFSET(SpecBlock1, center_of_mass_offset, 48);
GUEST_OFFSET(SpecBlock1, box_low, 64);
GUEST_OFFSET(SpecBlock1, box_high, 80);
GUEST_OFFSET(SpecBlock1, front_camber, 96);
GUEST_OFFSET(SpecBlock1, front_angle_212, 100);
GUEST_OFFSET(SpecBlock1, front_tire_48, 104);
GUEST_OFFSET(SpecBlock1, front_grip_factor, 108);
GUEST_OFFSET(SpecBlock1, front_152, 112);
GUEST_OFFSET(SpecBlock1, front_156, 116);
GUEST_OFFSET(SpecBlock1, front_differential, 136);
GUEST_OFFSET(SpecBlock1, front_height, 148);
GUEST_OFFSET(SpecBlock1, front_suspension_24, 152);
GUEST_OFFSET(SpecBlock1, front_preload, 156);
GUEST_OFFSET(SpecBlock1, rear_camber, 160);
GUEST_OFFSET(SpecBlock1, rear_angle_212, 164);
GUEST_OFFSET(SpecBlock1, rear_tire_48, 168);
GUEST_OFFSET(SpecBlock1, rear_grip_factor, 172);
GUEST_OFFSET(SpecBlock1, rear_152, 176);
GUEST_OFFSET(SpecBlock1, rear_156, 180);
GUEST_OFFSET(SpecBlock1, rear_differential, 200);
GUEST_OFFSET(SpecBlock1, rear_height, 212);
GUEST_OFFSET(SpecBlock1, rear_suspension_24, 216);
GUEST_OFFSET(SpecBlock1, rear_preload, 220);
GUEST_OFFSET(SpecBlock1, front_suspension, 224);
GUEST_OFFSET(SpecBlock1, front_ride_height, 236);
GUEST_OFFSET(SpecBlock1, front_anti_roll, 240);
GUEST_OFFSET(SpecBlock1, rear_suspension, 244);
GUEST_OFFSET(SpecBlock1, rear_ride_height, 256);
GUEST_OFFSET(SpecBlock1, rear_anti_roll, 260);
GUEST_OFFSET(SpecBlock1, front_brake_fade, 264);
GUEST_OFFSET(SpecBlock1, front_brake, 268);
GUEST_OFFSET(SpecBlock1, front_abs_threshold, 272);
GUEST_OFFSET(SpecBlock1, rear_brake_fade, 280);
GUEST_OFFSET(SpecBlock1, rear_brake, 284);
GUEST_OFFSET(SpecBlock1, rear_abs_threshold, 288);
GUEST_OFFSET(SpecBlock1, brake_heat_limit, 296);
GUEST_OFFSET(SpecBlock1, brake_heat_start, 300);
GUEST_OFFSET(SpecBlock1, unknown_332_value, 304);
GUEST_OFFSET(SpecBlock1, handbrake_rate, 308);
GUEST_OFFSET(SpecBlock1, unknown_148_value, 312);
GUEST_OFFSET(SpecBlock1, unknown_308_value, 316);
GUEST_OFFSET(SpecBlock1, brake_split, 320);
GUEST_OFFSET(SpecBlock1, values_276, 324);
GUEST_OFFSET(SpecBlock1, drive_type, 356);
GUEST_OFFSET(SpecBlock1, axle_table_index, 360);
GUEST_OFFSET(SpecBlock1, front_torque_share, 364);
GUEST_OFFSET(SpecBlock1, gear_count, 368);
GUEST_OFFSET(SpecBlock1, final_drive, 372);
GUEST_OFFSET(SpecBlock1, unknown_1540, 376);
GUEST_OFFSET(SpecBlock1, unknown_1544, 380);
GUEST_OFFSET(SpecBlock1, gear_ratios, 384);
GUEST_OFFSET(SpecBlock1, gear_table_1464, 420);
GUEST_OFFSET(SpecBlock1, gear_table_1500, 456);
GUEST_OFFSET(SpecBlock1, shift_times, 492);
GUEST_OFFSET(SpecBlock1, mass, 532);
GUEST_OFFSET(SpecBlock1, wheelbase, 536);
GUEST_OFFSET(SpecBlock1, front_track, 540);
GUEST_OFFSET(SpecBlock1, rear_track, 544);
GUEST_OFFSET(SpecBlock1, front_wheel_offset, 548);
GUEST_OFFSET(SpecBlock1, rear_wheel_offset, 552);
GUEST_OFFSET(SpecBlock1, reverse_throttle_rate, 556);
GUEST_OFFSET(SpecBlock1, front_lift, 560);
GUEST_OFFSET(SpecBlock1, rear_lift, 564);
GUEST_OFFSET(SpecBlock1, aero_1708, 568);
GUEST_OFFSET(SpecBlock1, aero_1704, 572);
GUEST_OFFSET(SpecBlock1, box_1792, 576);
GUEST_OFFSET(SpecBlock1, box_1796, 580);
GUEST_OFFSET(SpecBlock1, load_transfer, 584);
GUEST_OFFSET(SpecBlock1, roll_axis_w, 596);
GUEST_OFFSET(SpecBlock1, idle_rpm, 600);
GUEST_OFFSET(SpecBlock1, unknown_1832, 604);
GUEST_OFFSET(SpecBlock1, front_mass_share, 608);
GUEST_OFFSET(SpecBlock1, rear_mass_share, 612);
GUEST_OFFSET(SpecBlock1, steering_rate, 616);
GUEST_OFFSET(SpecBlock1, steering_return_rate, 620);
GUEST_OFFSET(SpecBlock1, steering_328, 624);
GUEST_OFFSET(SpecBlock1, max_steering_angle, 628);

struct SpecBlock2At8 {
  u32_be words_0[5];
  f32_be zeros[9];  // Zeroed by the swap.
  u32_be word_56;
};
GUEST_SIZE(SpecBlock2At8, 60);

struct SpecBlock2At132 {
  u32_be words_0[10];
  u32_be groups[3][5];
  u32_be words_100[17];
};
GUEST_SIZE(SpecBlock2At132, 168);

struct SpecBlock2 {
  // Same two views as SpecBlock1.
  union {
    struct {
      uint8_t unknown_0[8];
      SpecBlock2At8 block_8;
      uint8_t unknown_68[4];
      u32_be words_72[14];
      uint8_t unknown_128[3];
      uint8_t uses_car0_parts;  // Nonzero: no aero parts of its own.
      SpecBlock2At132 block_132;
      u32_be words_300[4];
      uint8_t unknown_316[24];
    };
    struct {
      uint8_t unknown_0_b[8];
      u32_be displacement;
      f32_be unknown_12;  // The dealer shows it as a whole number.
      f32_be unknown_16;
      f32_be unknown_20;  // The dealer shows it with string 437.
      f32_be unknown_24;
      uint8_t unknown_28[40];
      uint8_t engine_type;  // Cylinders: 0 three, 1 four, 2 six...; race event kind 34 looks for 7.
      uint8_t turbo;
      uint8_t unknown_70[18];
      u32_be model_year;  // Race event kind 36: 1990 to 1999.
      u32_be unknown_92;  // Race event kind 37: 4, with unknown_96 0.
      u32_be unknown_96;
      u32_be unknown_100;  // Shown by the car settings screen (its data's +600).
      u32_be value;  // The car's value, a garage car's first (Car::SpecValue).
      u32_be unknown_108;  // A garage car's +1880 (Car::SetModelAndClass).
      uint8_t unknown_112[8];
      u32_be unknown_120;  // Set: race event kind 49 counts a level of 0.
      uint8_t unknown_124[5];
      uint8_t unknown_129;  // Race event kind 32 matches one of its arguments.
      uint8_t unknown_130;
      uint8_t unknown_131_b[1];  // uses_car0_parts
      uint8_t unknown_132[168];
      f32_be ride_height_steps[4];  // Front lower, higher; rear lower, higher.
      uint8_t unknown_316_b[24];
    };
  };
};
GUEST_SIZE(SpecBlock2, 340);
GUEST_OFFSET(SpecBlock2, block_8, 8);
GUEST_OFFSET(SpecBlock2, words_72, 72);
GUEST_OFFSET(SpecBlock2, uses_car0_parts, 131);
GUEST_OFFSET(SpecBlock2, block_132, 132);
GUEST_OFFSET(SpecBlock2, words_300, 300);
GUEST_OFFSET(SpecBlock2, displacement, 8);
GUEST_OFFSET(SpecBlock2, unknown_20, 20);
GUEST_OFFSET(SpecBlock2, unknown_28, 28);
GUEST_OFFSET(SpecBlock2, engine_type, 68);
GUEST_OFFSET(SpecBlock2, turbo, 69);
GUEST_OFFSET(SpecBlock2, model_year, 88);
GUEST_OFFSET(SpecBlock2, value, 104);
GUEST_OFFSET(SpecBlock2, unknown_120, 120);
GUEST_OFFSET(SpecBlock2, unknown_129, 129);
GUEST_OFFSET(SpecBlock2, ride_height_steps, 300);

struct EngineStage {
  // Same two views as SpecBlock1.
  union {
    struct {
      uint8_t unknown_0[8];
      u32_be words[48];
      uint8_t unknown_200[4];
    };
    struct {
      uint8_t unknown_0_b[12];
      f32_be max_rpm;
      f32_be unknown_1276;
      f32_be rev_limit;
      f32_be torque;
      f32_be torque_curve[32];
      f32_be engine_inertia;
      f32_be torque_factor;
      f32_be engine_braking;
      f32_be engine_inertia_2;
      u32_be turbo;
      f32_be boost_gain;
      f32_be max_boost;
      f32_be boost_1624;
      f32_be boost_torque_loss;
      u32_be blow_off;
      f32_be unknown_1608;
    };
  };
};
GUEST_SIZE(EngineStage, 204);
GUEST_OFFSET(EngineStage, max_rpm, 12);
GUEST_OFFSET(EngineStage, unknown_1276, 16);
GUEST_OFFSET(EngineStage, rev_limit, 20);
GUEST_OFFSET(EngineStage, torque, 24);
GUEST_OFFSET(EngineStage, torque_curve, 28);
GUEST_OFFSET(EngineStage, engine_inertia, 156);
GUEST_OFFSET(EngineStage, torque_factor, 160);
GUEST_OFFSET(EngineStage, engine_braking, 164);
GUEST_OFFSET(EngineStage, engine_inertia_2, 168);
GUEST_OFFSET(EngineStage, turbo, 172);
GUEST_OFFSET(EngineStage, boost_gain, 176);
GUEST_OFFSET(EngineStage, max_boost, 180);
GUEST_OFFSET(EngineStage, boost_1624, 184);
GUEST_OFFSET(EngineStage, boost_torque_loss, 188);
GUEST_OFFSET(EngineStage, blow_off, 192);
GUEST_OFFSET(EngineStage, unknown_1608, 196);

// 21 front and 21 rear per spec, by type and grade. Lengths in meters, the
// rim in inches; Tire::InchUp changes the size and grip.
struct Tire {
  // Same two views as SpecBlock1.
  union {
    struct {
      uint8_t unknown_0[8];
      u32_be unknown_8[9];
      f32_be radius;  // Rim radius plus sidewall.
      f32_be width;
      u32_be unknown_52[3];
      f32_be grip_forward;
      f32_be grip_lateral;
      u32_be unknown_72[2];
      f32_be rim_diameter;
      f32_be aspect_ratio;
      f32_be rim_width;
    };
    struct {
      uint8_t unknown_0_b[8];
      f32_be grip_a;
      f32_be grip_b;
      f32_be tire_16;
      f32_be tire_20;
      f32_be grip_c;
      f32_be grip_d;
      f32_be tire_32;
      f32_be tire_36;
      uint8_t unknown_40[4];
      uint8_t unknown_44_b[4];  // radius
      uint8_t unknown_48_b[4];  // width
      f32_be mass;
      f32_be tire_56;
      f32_be tire_60;
      uint8_t unknown_64_b[4];  // grip_forward
      uint8_t unknown_68_b[4];  // grip_lateral
      f32_be tire_72;
      f32_be tire_76;
      uint8_t unknown_80[12];
    };
  };
};
GUEST_SIZE(Tire, 92);
GUEST_OFFSET(Tire, radius, 44);
GUEST_OFFSET(Tire, width, 48);
GUEST_OFFSET(Tire, grip_forward, 64);
GUEST_OFFSET(Tire, rim_diameter, 80);
GUEST_OFFSET(Tire, rim_width, 88);
GUEST_OFFSET(Tire, grip_a, 8);
GUEST_OFFSET(Tire, tire_16, 16);
GUEST_OFFSET(Tire, tire_20, 20);
GUEST_OFFSET(Tire, grip_c, 24);
GUEST_OFFSET(Tire, grip_d, 28);
GUEST_OFFSET(Tire, tire_32, 32);
GUEST_OFFSET(Tire, tire_36, 36);
GUEST_OFFSET(Tire, mass, 52);
GUEST_OFFSET(Tire, tire_56, 56);
GUEST_OFFSET(Tire, tire_60, 60);
GUEST_OFFSET(Tire, tire_72, 72);
GUEST_OFFSET(Tire, tire_76, 76);

struct Paint {
  static constexpr uint16_t kSolid = 0;
  static constexpr uint16_t kTwoShade = 1;

  u16_be type;
  uint8_t unknown_2[2];
  u16_be hue;
  uint8_t saturation;
  uint8_t unknown_7;
  u16_be unknown_8;
  uint8_t unknown_10[2];
  u16_be shade2_hue;  // Second shade, set by the swap from the type.
  uint8_t shade2_saturation;
  uint8_t shade2_value;
  u16_be unknown_16;
  uint8_t unknown_18[2];
};
GUEST_SIZE(Paint, 20);
GUEST_OFFSET(Paint, shade2_hue, 12);

struct SpecPaints {
  uint8_t unknown_0[8];
  Paint paints[13];
  u32_be unknown_268;
};
GUEST_SIZE(SpecPaints, 272);

struct WheelColor {
  u16_be unknown_0;
  uint8_t unknown_2[2];
  u16_be unknown_4;
  uint8_t unknown_6[2];
  u32_be unknown_8;
};
GUEST_SIZE(WheelColor, 12);

// A spec's stock wheel, or a table 73 record.
struct SpecWheel {
  uint8_t unknown_0[8];
  WheelColor colors[2];
  u32_be unknown_32[2];
  i32_be model;  // Counted from 0 in the file, from 1 once loaded.
  u32_be unknown_44;
};
GUEST_SIZE(SpecWheel, 48);
GUEST_OFFSET(SpecWheel, model, 40);

// Table 72.
struct CarSpec {
  SpecBlock1 block1;
  SpecBlock2 block2;
  EngineStage stages[16];
  Tire front_tires[21];
  Tire rear_tires[21];
  SpecPaints paints;
  SpecWheel stock_wheel;
  uint8_t unknown_8428[4];
};
GUEST_SIZE(CarSpec, 8432);
GUEST_OFFSET(CarSpec, block2, 640);
GUEST_OFFSET(CarSpec, stages, 980);
GUEST_OFFSET(CarSpec, front_tires, 4244);
GUEST_OFFSET(CarSpec, rear_tires, 6176);
GUEST_OFFSET(CarSpec, paints, 8108);
GUEST_OFFSET(CarSpec, stock_wheel, 8380);

// Tables 74 to 80. With no level it's the defaults: four 0.0, two 1.0, 0.
struct AeroPart {
  f32_be values[4];
  f32_be scales[2];
  u32_be unknown_24;
};
GUEST_SIZE(AeroPart, 28);

// Tables 81 and 82 (body kits).
struct AeroPart36 {
  AeroPart part;
  u32_be unknown_28;
  u32_be unknown_32;
};
GUEST_SIZE(AeroPart36, 36);

// Table 83: all 1.0 in the data; no reader found.
struct Record83 {
  u32_be words[10];
};
GUEST_SIZE(Record83, 40);

// The parameter object at [0x826B2B28].
struct CarParams {
  static constexpr int kPartTables = 9;  // Tables 74 to 82.

  u32_be loads_pending;
  u32_be block;   // All twelve tables load into this one block.
  u32_be wheels;  // Table 73 (SpecWheel).
  u32_be specs;   // Table 72 (CarSpec).
  u32_be parts[kPartTables];
  u32_be table_83;  // Record83.
  u32_be spec_count;
  u32_be wheel_count;
  u32_be first_wheel_of_model[100];
  u32_be model_count;  // Last model + 1.
};
GUEST_SIZE(CarParams, 468);
GUEST_OFFSET(CarParams, block, 4);
GUEST_OFFSET(CarParams, parts, 16);
GUEST_OFFSET(CarParams, table_83, 52);
GUEST_OFFSET(CarParams, first_wheel_of_model, 64);

struct Car;

// car_specs.cpp

// Params::Init (sub_820C9700), Params::Load (sub_820CC048), Params::Free
// (sub_820C9B30)
void InitCarParams(guest::Guest& g);
void LoadCarParams(guest::Guest& g);
void FreeCarParams(guest::Guest& g);

// Params::GetCarParts (sub_820C9BA0): tables 74 to 82 for `car`.
void GetCarParts(uint32_t car, uint32_t parts[CarParams::kPartTables]);

// AeroParts::Get82 (sub_820CBA30): `level` counts from 1; with no level, the
// defaults.
void GetBodyKitPart(guest::Guest& g, AeroPart36& out, const uint32_t parts[CarParams::kPartTables],
                    int32_t level);
// Params::GetCarParts (sub_820C9BA0) into guest words; `out` back.
u32_be* GetCarPartsInto(u32_be* out, uint32_t car);
// AeroParts::Get74 to Get82 (sub_820CB5E8 to sub_820CBA30; `table` 74 to 82)
// from the nine part words at `parts`; `out` back.
AeroPart36* GetAeroPartOf(guest::Guest& g, uint32_t table, AeroPart36* out, const u32_be* parts,
                          int32_t level);
// Params::CountBodyKits (sub_820CBAC0): table 82's first two records whose
// first float isn't 0.0.
uint32_t CountBodyKits(guest::Guest& g, const u32_be* parts);

// Car::Refresh (sub_820C47A8): rebuilds the car's working copy of its spec,
// tires, aero parts and wheels.
void RefreshCar(guest::Guest& g, Car& car);

// Params::Exists (sub_820C9B78)
bool CarParamsLoaded();
// Params::GetCarSpec (sub_820C9C38)
CarSpec* CarSpecOf(uint32_t id);
// Params::FirstWheelOfModel (sub_820C9C80): first record + 1, or 0 for a
// model below 1.
uint32_t FirstWheelOfModel(int32_t model);
SpecWheel* ParamsGetWheel(int32_t n);
void UnloadBootData(guest::Guest& g);

}  // namespace game
