// AI driver types: a table of 7 drivers at [kAiDrivers], one per racer by
// index. Each keeps a path of up to 80 route slices ahead and steers along it.

#pragma once

#include "game/data_tables.h"
#include "game/guest_types.h"
#include "game/math.h"
#include "game/race_event.h"
#include "game/track_route.h"
#include "game/vehicle.h"

namespace game {

using guest::f32_be;
using guest::i16_be;
using guest::i32_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;
using track_route::Place;
using track_route::Slice;

struct AiDriver;

// A point of a route corner: what limits the speed there (meanings guessed).
struct RouteCornerPoint {
  f32_be radius;  // Its curve (probably): above 10.0 the car may go faster.
  f32_be width;  // The room (probably): below the car's diagonal it goes slower.
};
GUEST_SIZE(RouteCornerPoint, 8);
GUEST_OFFSET(RouteCornerPoint, radius, 0);
GUEST_OFFSET(RouteCornerPoint, width, 4);

// A corner of the route file's corners table, by number.
struct RouteCorner {
  i16_be entry_count;  // Its table's entries (one a slice of the corner).
  i16_be section_count;
  f32_be sign;  // Its sign gives the corner's direction.
  f32_be blend_radius;  // Past it, a point's radius is eased toward it by the corner's fraction.
  RouteCornerPoint points[3];  // Its entry, apex and exit (probably).
  i16_be sections[6];  // The route sections it runs through.
  i16_be begin;  // Slices from its start: where the driver is in it.
  i16_be turn_in;  // Slices from its start: where it turns in, its apex and its exit (probably).
  i16_be apex;
  i16_be exit;
};
GUEST_SIZE(RouteCorner, 56);
GUEST_OFFSET(RouteCorner, entry_count, 0);
GUEST_OFFSET(RouteCorner, section_count, 2);
GUEST_OFFSET(RouteCorner, sign, 4);
GUEST_OFFSET(RouteCorner, blend_radius, 8);
GUEST_OFFSET(RouteCorner, points, 12);
GUEST_OFFSET(RouteCorner, sections, 36);
GUEST_OFFSET(RouteCorner, begin, 48);
GUEST_OFFSET(RouteCorner, turn_in, 50);
GUEST_OFFSET(RouteCorner, apex, 52);
GUEST_OFFSET(RouteCorner, exit, 54);

// One entry of a corner's table (8 bytes, after the corner's 56).
struct RouteCornerEntry {
  uint8_t unknown_0[4];
  f32_be offset;  // The line's offset across the road there.
};
GUEST_SIZE(RouteCornerEntry, 8);
GUEST_OFFSET(RouteCornerEntry, offset, 4);

// A route corner the AI path runs through.
struct AiCorner {
  ptr<RouteCorner> data;
  ptr<RouteCornerEntry> table;  // The corner's entries (just past data).
  u16_be number;  // The corner's number in the route file's table.
  i16_be start;  // Its first slice, in path entries from the path's first.
  i16_be end;
  i16_be position;  // The next of its entries to apply.
  f32_be direction;  // 1.0 or -1.0.
  f32_be across;  // How far inside the corner's line the driver is.
  u32_be unknown_24;
  f32_be join_in_slope;  // Per slice: the slopes joining it to the corner before and the one after.
  f32_be join_out_slope;
  uint8_t joins_in;  // 1: join_in_slope is used.
  uint8_t joins_out;
  uint8_t unknown_38[2];
  u32_be kind;  // 1 to 3: how the driver steers through it (0 none).
};
GUEST_SIZE(AiCorner, 44);
GUEST_OFFSET(AiCorner, data, 0);
GUEST_OFFSET(AiCorner, table, 4);
GUEST_OFFSET(AiCorner, number, 8);
GUEST_OFFSET(AiCorner, start, 10);
GUEST_OFFSET(AiCorner, end, 12);
GUEST_OFFSET(AiCorner, position, 14);
GUEST_OFFSET(AiCorner, direction, 16);
GUEST_OFFSET(AiCorner, across, 20);
GUEST_OFFSET(AiCorner, join_in_slope, 28);
GUEST_OFFSET(AiCorner, join_out_slope, 32);
GUEST_OFFSET(AiCorner, joins_in, 36);
GUEST_OFFSET(AiCorner, joins_out, 37);
GUEST_OFFSET(AiCorner, kind, 40);

// One slice of an AI path's ring and the line across it.
struct AiPathEntry {
  Vector point;  // Where the line crosses the slice.
  Place place;  // The slice on the route.
  i32_be lane;
  f32_be offset;  // The line's offset across the road.
  f32_be step;  // Its distance from the entry before (probably).
  f32_be low;  // The room across the road: the lowest and highest offset.
  f32_be high;
  f32_be room_low;  // The room left after the other cars.
  f32_be room_high;
  f32_be target;  // The corners' line here.
  ptr<Slice> slice;  // The slice's record.
  uint8_t unknown_56[8];
};
GUEST_SIZE(AiPathEntry, 64);
GUEST_OFFSET(AiPathEntry, point, 0);
GUEST_OFFSET(AiPathEntry, place, 16);
GUEST_OFFSET(AiPathEntry, lane, 20);
GUEST_OFFSET(AiPathEntry, offset, 24);
GUEST_OFFSET(AiPathEntry, step, 28);
GUEST_OFFSET(AiPathEntry, low, 32);
GUEST_OFFSET(AiPathEntry, high, 36);
GUEST_OFFSET(AiPathEntry, room_low, 40);
GUEST_OFFSET(AiPathEntry, room_high, 44);
GUEST_OFFSET(AiPathEntry, target, 48);
GUEST_OFFSET(AiPathEntry, slice, 52);

// The path an AI driver keeps along the route (the driver's +480).
struct AiPath {
  ptr<AiDriver> driver;
  uint8_t unknown_4[12];
  AiPathEntry entries[80];  // A ring, from first.
  i16_be count;
  i16_be first;
  i16_be plan_count;  // How many entries the line is planned over.
  i16_be look_ahead;  // The entry the driver steers at.
  i16_be section_count;
  i16_be sections[8];  // The route sections the path runs through.
  i16_be corner_count;
  AiCorner corners[8];
  f32_be largest_step;
  u32_be mode;  // 1: by lane (NormalizeByLane), 0: by branch (NormalizeByBranch).
  i32_be branch_kinds[2];  // -1 none.
  u32_be normalizer;  // The function that moves a place along (by the mode).
};
GUEST_SIZE(AiPath, 5536);
GUEST_OFFSET(AiPath, driver, 0);
GUEST_OFFSET(AiPath, entries, 16);
GUEST_OFFSET(AiPath, count, 5136);
GUEST_OFFSET(AiPath, first, 5138);
GUEST_OFFSET(AiPath, plan_count, 5140);
GUEST_OFFSET(AiPath, look_ahead, 5142);
GUEST_OFFSET(AiPath, section_count, 5144);
GUEST_OFFSET(AiPath, sections, 5146);
GUEST_OFFSET(AiPath, corner_count, 5162);
GUEST_OFFSET(AiPath, corners, 5164);
GUEST_OFFSET(AiPath, largest_step, 5516);
GUEST_OFFSET(AiPath, mode, 5520);
GUEST_OFFSET(AiPath, branch_kinds, 5524);
GUEST_OFFSET(AiPath, normalizer, 5532);

// What an AI driver knows of another racer.
struct AiOther {
  f32_be gap;  // Along the route, ahead positive (200.0 far).
  f32_be closing;  // The gap's change, averaged over two ticks.
  f32_be change;  // The gap's last change.
  f32_be factor;
  f32_be speed;  // The other's speed.
  f32_be meet_ticks;  // Ticks until they meet (-1.0 none).
  u16_be state;  // 0 far, 1 behind, 2 beside, 3 ahead.
  i16_be ticks;  // An index along the path (-1 none).
  u16_be reaction;  // What to do (flags 0x1 to 0x4).
  uint8_t both_flagged;  // Both drivers have flag 0x4.
  uint8_t unknown_31;
  u16_be history;  // 0x8 was ahead, 0x10 was behind, 0x2 and 0x4 a change.
  u16_be unknown_34;
};
GUEST_SIZE(AiOther, 36);
GUEST_OFFSET(AiOther, gap, 0);
GUEST_OFFSET(AiOther, closing, 4);
GUEST_OFFSET(AiOther, change, 8);
GUEST_OFFSET(AiOther, factor, 12);
GUEST_OFFSET(AiOther, speed, 16);
GUEST_OFFSET(AiOther, meet_ticks, 20);
GUEST_OFFSET(AiOther, state, 24);
GUEST_OFFSET(AiOther, ticks, 26);
GUEST_OFFSET(AiOther, reaction, 28);
GUEST_OFFSET(AiOther, both_flagged, 30);
GUEST_OFFSET(AiOther, history, 32);

// One of the skill source's triggers: what it waits for and what it adds.
struct AiTriggerSource {
  i32_be kind;  // 0 to 14 (-1 none): the condition (AiSkill::TriggerStarts).
  i16_be value;  // Compared with the condition, and added to the percentage.
  uint8_t unknown_6[2];
};
GUEST_SIZE(AiTriggerSource, 8);
GUEST_OFFSET(AiTriggerSource, kind, 0);
GUEST_OFFSET(AiTriggerSource, value, 4);

// A skill's source (an item record's ai_skill).
struct AiSkillSource {
  i16_be values[7];
  uint8_t unknown_14[2];
  AiTriggerSource triggers[3];
};
GUEST_SIZE(AiSkillSource, 40);
GUEST_OFFSET(AiSkillSource, values, 0);
GUEST_OFFSET(AiSkillSource, triggers, 16);

struct AiTrigger {
  u16_be timer;
  uint8_t active;
  uint8_t unknown_3[1];
};
GUEST_SIZE(AiTrigger, 4);
GUEST_OFFSET(AiTrigger, timer, 0);
GUEST_OFFSET(AiTrigger, active, 2);

// The driver's skill: three triggers raise and lower its percentage.
struct AiSkill {
  ptr<AiSkillSource> source;  // The profile's, or none.
  i16_be values[7];  // +4 a speed, +6 a throttle cap (percent), +8 for the corners, +10 a steering scale, +12 a speed cap.
  uint8_t unknown_18[2];
  f32_be percent;  // Written to the vehicle's +2432 (x 0.01).
  AiTrigger triggers[3];
  u32_be run_triggers;  // 1: the triggers run.
};
GUEST_SIZE(AiSkill, 40);
GUEST_OFFSET(AiSkill, source, 0);
GUEST_OFFSET(AiSkill, values, 4);
GUEST_OFFSET(AiSkill, percent, 20);
GUEST_OFFSET(AiSkill, triggers, 24);
GUEST_OFFSET(AiSkill, run_triggers, 36);

struct AiDriver {
  i32_be index;  // The racer's index.
  Place place;  // Where its car is on the route.
  i16_be lane;
  uint8_t unknown_10[2];
  f32_be cruise_speed;  // 73.0, or the skill's speed.
  u32_be flags;
  uint8_t unknown_20[12];
  i32_be state;  // 0 to 6.
  i32_be previous_state;
  u16_be racers;  // A mask of racers the state concerns.
  Place plan_place;
  uint8_t unknown_46[2];
  Vector plan[2];
  Vector point;  // The car's position.
  f32_be heading;
  f32_be speed;  // km/h.
  f32_be yaw_rate;
  f32_be steer_limit_right;
  f32_be steer_limit_left;
  f32_be half_width;  // Across the road, at its angle to it.
  f32_be half_length;
  f32_be half_width_car;
  f32_be diagonal;
  f32_be unknown_132;
  f32_be unknown_136;
  f32_be unknown_140;
  f32_be across;  // Its offset across the road.
  f32_be road_angle;  // Its angle to the road.
  f32_be slip;
  f32_be along;  // Its offset along its slice.
  ptr<Vehicle> vehicle;
  f32_be speed_limit_ahead;  // 500.0 none.
  f32_be speed_limit;
  AiOther others[7];
  i32_be reactions[7];  // The racers to react to (-1 ends).
  i32_be target;  // The racer it follows or holds off (-1 none).
  u16_be passed;  // Counted against the others beside it.
  u16_be passed_by;
  f32_be player_gap;
  u32_be in_corner;  // The look-ahead entry is within a corner (AiPath::Extend).
  u16_be stuck_count;
  uint8_t unknown_470[2];
  ptr<ItemRecord> profile;  // Its racer's item record (its AI profile), or none.
  uint8_t unknown_476[4];
  AiPath path;
  AiSkill skill;
  f32_be target_speed;
  uint8_t unknown_6060[4];
  Vector target_point;
  f32_be target_heading;
  f32_be target_angle;
  f32_be steering;  // -1.0 to 1.0.
  f32_be throttle;  // 0.0 to 1.0.
  f32_be brake;
  uint8_t handbrake;
  uint8_t unknown_6101[3];
  f32_be steer_request;
  f32_be throttle_request;
  f32_be brake_request;
  u32_be update;  // The tick's function (UpdateStarting, then UpdateTrack).
  uint8_t unknown_6120[8];
};
GUEST_SIZE(AiDriver, 6128);
GUEST_OFFSET(AiDriver, index, 0);
GUEST_OFFSET(AiDriver, place, 4);
GUEST_OFFSET(AiDriver, lane, 8);
GUEST_OFFSET(AiDriver, cruise_speed, 12);
GUEST_OFFSET(AiDriver, flags, 16);
GUEST_OFFSET(AiDriver, state, 32);
GUEST_OFFSET(AiDriver, previous_state, 36);
GUEST_OFFSET(AiDriver, racers, 40);
GUEST_OFFSET(AiDriver, plan_place, 42);
GUEST_OFFSET(AiDriver, plan, 48);
GUEST_OFFSET(AiDriver, point, 80);
GUEST_OFFSET(AiDriver, heading, 96);
GUEST_OFFSET(AiDriver, speed, 100);
GUEST_OFFSET(AiDriver, yaw_rate, 104);
GUEST_OFFSET(AiDriver, steer_limit_right, 108);
GUEST_OFFSET(AiDriver, steer_limit_left, 112);
GUEST_OFFSET(AiDriver, half_width, 116);
GUEST_OFFSET(AiDriver, half_length, 120);
GUEST_OFFSET(AiDriver, half_width_car, 124);
GUEST_OFFSET(AiDriver, diagonal, 128);
GUEST_OFFSET(AiDriver, across, 144);
GUEST_OFFSET(AiDriver, road_angle, 148);
GUEST_OFFSET(AiDriver, slip, 152);
GUEST_OFFSET(AiDriver, along, 156);
GUEST_OFFSET(AiDriver, vehicle, 160);
GUEST_OFFSET(AiDriver, speed_limit_ahead, 164);
GUEST_OFFSET(AiDriver, speed_limit, 168);
GUEST_OFFSET(AiDriver, others, 172);
GUEST_OFFSET(AiDriver, reactions, 424);
GUEST_OFFSET(AiDriver, target, 452);
GUEST_OFFSET(AiDriver, passed, 456);
GUEST_OFFSET(AiDriver, passed_by, 458);
GUEST_OFFSET(AiDriver, player_gap, 460);
GUEST_OFFSET(AiDriver, in_corner, 464);
GUEST_OFFSET(AiDriver, stuck_count, 468);
GUEST_OFFSET(AiDriver, profile, 472);
GUEST_OFFSET(AiDriver, path, 480);
GUEST_OFFSET(AiDriver, skill, 6016);
GUEST_OFFSET(AiDriver, target_speed, 6056);
GUEST_OFFSET(AiDriver, target_point, 6064);
GUEST_OFFSET(AiDriver, target_heading, 6080);
GUEST_OFFSET(AiDriver, target_angle, 6084);
GUEST_OFFSET(AiDriver, steering, 6088);
GUEST_OFFSET(AiDriver, throttle, 6092);
GUEST_OFFSET(AiDriver, brake, 6096);
GUEST_OFFSET(AiDriver, handbrake, 6100);
GUEST_OFFSET(AiDriver, steer_request, 6104);
GUEST_OFFSET(AiDriver, throttle_request, 6108);
GUEST_OFFSET(AiDriver, brake_request, 6112);
GUEST_OFFSET(AiDriver, update, 6116);

constexpr uint32_t kAiDrivers = 0x826B5D4C;  // Holds the drivers' table (7 drivers), or 0.
constexpr int kAiDriverCount = 7;
constexpr int kAiPathEntries = 80;

// AiDriver::ResetControl (sub_82137FD8)
void AiDriverResetControl(AiDriver* driver);
// AiDriver::Reset (sub_82139548)
void AiDriverReset(AiDriver* driver);
// AiDrivers::ResetAll (sub_82138180)
void AiDriversResetAll(guest::Guest& g);
// AiDriver::UpdateIdle (sub_821383D8), SetParams (sub_821377D8; profile an
// item record or 0) and StartRace (sub_821387D0).
void AiDriverUpdateIdle(guest::Guest& g, AiDriver* driver);
void AiDriverSetParams(AiDriver* driver, uint32_t profile);
void AiDriverStartRace(AiDriver* driver);

// CarInput::Clear (sub_820C9488): keeps the last two bytes.
void CarInputClear(CarInput* input);
// AiDriver::DriveCar (sub_8215D5C8): stop not 0 holds the car.
void AiDriverDriveCar(guest::Guest& g, CarInput* input, int32_t index, int32_t stop);
bool AiDriversAllSettled(guest::Guest& g);
uint32_t BranchMasksFor(int32_t kind);
void AiDriversClearAll(guest::Guest& g);
void ClearCarInput(CarInput* input);
void AiDriversCreate(guest::Guest& g);
void AiDriversDestroy(guest::Guest& g);
uint32_t RaceTimeFromTicks(int32_t ticks);
void AiDriversStartGroup(guest::Guest& g);
void AiDriversStartRanked(guest::Guest& g);
void AiDriversUpdateAll(guest::Guest& g);
AiDriver* AiDriverOf(int32_t index);

}  // namespace game
