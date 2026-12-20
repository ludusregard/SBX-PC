// Native AI drivers: each AI racer's tick, set-ups, resets, state changes
// and skill triggers.

#include "game/ai_drivers.h"

#include <climits>
#include <cmath>

#include "base/float_convert.h"
#include "base/integer_ops.h"
#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/memory.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/track_route.h"
#include "game/vehicle.h"
#include "renderer/buffers.h"


namespace game {
namespace {
using game::AiDriverOf;
using game::AiDriversUpdateAll;
using game::AiDriversStartRanked;
using game::AiDriversStartGroup;
using game::RaceTimeFromTicks;
using game::AiDriversDestroy;
using game::AiDriversCreate;
using game::ClearCarInput;
using game::AiDriversClearAll;
using game::BranchMasksFor;
using game::AiDriversAllSettled;

namespace route = track_route;

using guest::AddressOf;
using guest::At;
using guest::Guest;

constexpr uint32_t kPathPointDestructor = 0x821611F0;  // An empty one.
// Tick functions and path normalizers, stored and called by address.
constexpr uint32_t kUpdateStarting = 0x82138C58;
constexpr uint32_t kUpdateTrack = 0x821382F0;
constexpr uint32_t kNormalizeByLane = 0x82139ED8;
constexpr uint32_t kNormalizeByBranch = 0x8213B388;
// Writable data: read each time.
constexpr uint32_t kRaceDataPointer = 0x826B580C;
constexpr uint32_t kReactionScale = 0x82607690;

// AiDriver::flags.
constexpr uint32_t kAiDriving = 0x2;   // Also set on any stopped car, e.g. a player's after the race.
constexpr uint32_t kRacing = 0x4;     // Set by StartRace.
constexpr uint32_t kReversing = 0x20;  // Stuck: backs up.

// RaceRacer::flags.
constexpr uint32_t kAiRacer = 0x10;
// Vehicle::owner_flags bits: probably a player-driven car.
constexpr uint32_t kPlayerCar = 0x81;

constexpr float kPi = 3.14159274f;
constexpr float kTwoPi = 6.28318548f;
constexpr float kHalfPi = 1.57079637f;


// Flush-to-zero off, as the original sets it before scalar float steps.
void Scalar(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// Fused multiply-adds, rounded once from the double result.
float MulAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
float MulSub(float a, float b, float c) { return float(std::fma(double(a), double(b), -double(c))); }
// c - a * b.
float NegMulSub(float a, float b, float c) { return -MulSub(a, b, c); }

// A NaN's sign flips too, as in the game.
float Magnitude(float x) { return x >= 0.0f ? x : -x; }

float Sqrt(float x) { return float(std::sqrt(double(x))); }

using base::TruncateToInt32;

using base::Bit;

int32_t Clamp(int32_t value, int32_t low, int32_t high) {
  return value < low ? low : value > high ? high : value;
}

// --- Guest data ---------------------------------------------------------------

const route::Route* Route() { return At<route::Route>(route::kRoute); }
float SliceLength() { return Route()->file->slice_length; }

uint32_t DriverTable() { return *At<u32_be>(kAiDrivers); }

RaceRacers* Racers() { return At<RaceRacers>(*At<u32_be>(kRaceRacers)); }
RaceRacer* RacerAt(int32_t i) { return Racers()->racers[i]; }
int32_t RacerIndex(const RaceRacer* racer) { return int32_t(uint32_t(racer->vehicle)); }

int32_t RacerCount(Guest& g) { return game::RaceRacerCount(); }

uint32_t VehicleBits(const Vehicle* vehicle) { return vehicle->owner_flags; }

// Read as a signed halfword.
int32_t RacerMask(const AiDriver* driver) { return int16_t(uint16_t(driver->racers)); }

const Place* PlaceOf(const RoutePosition* position) {
  return reinterpret_cast<const Place*>(&position->section);
}

// Ring index from the path's first entry.
AiPathEntry* Entry(AiPath* path, int32_t index) {
  return &path->entries[(int32_t(path->first) + index) % kAiPathEntries];
}
// Null past the path's end.
AiPathEntry* EntryIfAny(AiPath* path, int32_t index) {
  return path->count > index ? Entry(path, index) : nullptr;
}

// Recompiled CRT math, doubles in f1 and f2.
double Atan2(Guest& g, float y, float x) {
  g.ctx.f1.f64 = double(y);
  g.ctx.f2.f64 = double(x);
  g.ctx.f1.f64 = crt::ArcTan2(g, g.ctx.f1.f64, g.ctx.f2.f64);  // atan2
  Scalar(g);
  return g.ctx.f1.f64;
}
double Sin(Guest& g, float x) {
  g.ctx.f1.f64 = double(x);
  g.ctx.f1.f64 = crt::Sin(g, g.ctx.f1.f64);  // sin
  Scalar(g);
  return g.ctx.f1.f64;
}
double Cos(Guest& g, float x) {
  g.ctx.f1.f64 = double(x);
  g.ctx.f1.f64 = crt::Cos(g, g.ctx.f1.f64);  // cos
  Scalar(g);
  return g.ctx.f1.f64;
}

// --- Race time -----------------------------------------------------------------


// --- Set-ups and resets ----------------------------------------------------------


void ClearOthers(AiDriver* driver) {
  driver->player_gap = 0.0f;
  driver->passed = 0;
  driver->passed_by = 0;
  driver->in_corner = 0;
  driver->stuck_count = 0;
  for (int i = 0; i < kAiDriverCount; i++) {
    AiOther& other = driver->others[i];
    other.gap = 200.0f;
    other.closing = 0.0f;
    other.change = 0.0f;
    other.factor = 1.0f;
    other.speed = 0.0f;
    other.meet_ticks = -1.0f;
    other.state = 0;
    other.ticks = -1;
    other.reaction = 0;
    other.both_flagged = 0;
    other.unknown_31 = 0;
    other.history = 0;
    other.unknown_34 = 0;
    driver->reactions[i] = -1;
  }
}

void ClearOther(AiOther& other) {
  other.gap = 200.0f;
  other.both_flagged = 0;
  other.closing = 0.0f;
  other.unknown_31 = 0;
  other.change = 0.0f;
  other.state = 0;
  other.speed = 0.0f;
  other.reaction = 0;
  other.factor = 1.0f;
  other.ticks = -1;
  other.meet_ticks = -1.0f;
  other.history = 0;
  other.unknown_34 = 0;
}

void ClearCorner(AiCorner& corner) {
  corner.data.address = 0;
  corner.table.address = 0;
  corner.number = 0;
  corner.start = 0;
  corner.end = 0;
  corner.position = 0;
  corner.direction = 1.0f;
  corner.across = 0.0f;
  corner.unknown_24 = 0;
  corner.join_in_slope = 0.0f;
  corner.join_out_slope = 0.0f;
  corner.joins_in = 0;
  corner.joins_out = 0;
  corner.kind = 0;
}

void ClearCorners(AiPath* path) {
  path->corner_count = 0;
  for (AiCorner& corner : path->corners) {
    ClearCorner(corner);
  }
}

// AiSkill::Reset
void ResetSkill(AiSkill* skill) {
  for (AiTrigger& trigger : skill->triggers) {
    trigger.timer = 0;
    trigger.active = 0;
  }
  for (i16_be& value : skill->values) {
    value = 0;
  }
  skill->percent = 100.0f;
  skill->values[0] = 500;
  skill->values[1] = 80;
  skill->values[2] = -100;
}

void ClearSkill(AiSkill* skill) {
  ResetSkill(skill);
  skill->source.address = 0;
  skill->run_triggers = 0;
}

void ClearTriggers(AiSkill* skill) {
  for (AiTrigger& trigger : skill->triggers) {
    trigger.timer = 0;
    trigger.active = 0;
  }
}

// AiSkill::SetSource
void SetSkillSource(AiSkill* skill, uint32_t source) {
  ClearTriggers(skill);
  ResetSkill(skill);
  skill->run_triggers = 0;
  skill->source.address = source;
  if (source != 0) {
    ResetSkill(skill);
  }
}

// AiSkill::Load
void LoadSkill(AiSkill* skill) {
  if (const AiSkillSource* source = skill->source) {
    for (int i = 0; i < 7; i++) {
      skill->values[i] = source->values[i];
    }
    ClearTriggers(skill);
  } else {
    ResetSkill(skill);
    skill->values[1] = 100;
    const RaceData* race = At<RaceData>(*At<u32_be>(kRaceDataPointer));
    if (race->play_mode == 0) {
      skill->values[3] = -5;
    }
  }
  skill->percent = 100.0f;
}

// AiPath::Reset
void ResetPath(AiPath* path) {
  path->look_ahead = 1;
  path->count = 0;
  path->first = 0;
  path->plan_count = 0;
  for (AiPathEntry& entry : path->entries) {
    entry.point = Vector{0.0f, 0.0f, 0.0f, 1.0f};
    entry.place.section = -1;
    entry.place.slice = -1;
    entry.lane = -1;
    entry.offset = 0.0f;
    entry.step = 0.0f;
    entry.low = 0.0f;
    entry.high = 0.0f;
    entry.room_low = 0.0f;
    entry.room_high = 0.0f;
    entry.target = 0.0f;
    entry.slice.address = 0;
  }
  ClearCorners(path);
  path->section_count = 0;
  for (i16_be& section : path->sections) {
    section = -1;
  }
}

// AiPath::ResetFor
void ResetPathFor(AiPath* path, AiDriver* driver) {
  path->driver = driver;
  path->largest_step = 0.0f;
  path->normalizer = kNormalizeByLane;
  path->branch_kinds[0] = -1;
  path->mode = 1;
  path->branch_kinds[1] = -1;
  ResetPath(path);
}

// AiPath::SetMode: 1 by lane, 0 by branch.
void SetPathMode(AiPath* path, uint32_t mode) {
  if (mode == path->mode) {
    return;
  }
  path->mode = mode;
  if (mode == 0) {
    path->normalizer = kNormalizeByBranch;
  } else if (mode == 1) {
    path->normalizer = kNormalizeByLane;
  }
  ResetPath(path);
}

// Clears +32 to +76.
void ClearState(AiDriver* driver) {
  driver->state = 0;
  driver->previous_state = 0;
  driver->racers = 0;
  driver->plan_place.section = -1;
  driver->plan_place.slice = -1;
  for (Vector& v : driver->plan) {
    v = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  }
}

// AiDriver::ClearPlan
void ClearPlan(AiDriver* driver) {
  ClearState(driver);
  AiPath* path = &driver->path;
  if (path->branch_kinds[0] != -1 || path->branch_kinds[1] != -1) {
    path->branch_kinds[0] = -1;
    path->branch_kinds[1] = -1;
    ResetPath(path);
  }
}

// AiDriver::Stop: the AI keeps the car, stopped.
void StopDriving(AiDriver* driver) {
  constexpr float kStoppedCruiseSpeed = 73.0f;  // [0x82008890]
  driver->flags = (driver->flags & ~7u) | kAiDriving;
  if (driver->vehicle.address != 0) {
    SetPathMode(&driver->path, 1);
  }
  driver->skill.run_triggers = 0;
  ResetSkill(&driver->skill);
  driver->cruise_speed = kStoppedCruiseSpeed;
  if (Vehicle* vehicle = driver->vehicle) {
    vehicle->dynamics.brake_efficiency = 1.0f;
  }
}

// AiDriver::Resume
void ResumeDriving(AiDriver* driver) {
  driver->flags = driver->flags & ~7u;
  if (driver->vehicle.address != 0) {
    SetPathMode(&driver->path, 0);
  }
  ResetSkill(&driver->skill);
  driver->skill.run_triggers = 0;
  driver->cruise_speed = float(int16_t(driver->skill.values[0]));
}

// AiDriver::ResetControl
void ResetControl(AiDriver* driver) {
  driver->flags = (driver->flags & ~3u) | kAiDriving;
  StopDriving(driver);
}

// AiDriver::StopAndClear
void StopAndClear(AiDriver* driver) {
  ResetControl(driver);
  ClearPlan(driver);
}

// AiDriver::ClearFollow
void ClearFollow(AiDriver* driver) {
  driver->cruise_speed = 500.0f;
  driver->lane = -1;
  driver->flags = 0;
  driver->place.section = -1;
  driver->place.slice = -1;
  ClearState(driver);
}

// AiDriver::ClearCarState
void ClearCarState(AiDriver* driver) {
  driver->point = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  driver->target = 0;
  driver->heading = 0.0f;
  driver->speed = 0.0f;
  driver->yaw_rate = 0.0f;
  driver->steer_limit_right = 0.0f;
  driver->steer_limit_left = 0.0f;
  driver->half_width = 0.0f;
  driver->half_length = 0.0f;
  driver->half_width_car = 0.0f;
  driver->diagonal = 0.0f;
  driver->unknown_132 = 0.0f;
  driver->unknown_136 = 0.0f;
  driver->unknown_140 = 0.0f;
  driver->across = 0.0f;
  driver->road_angle = 0.0f;
  driver->slip = 0.0f;
  driver->along = 0.0f;
  driver->speed_limit_ahead = 500.0f;
  driver->speed_limit = 500.0f;
  ClearOthers(driver);
}

void ResetFollow(AiDriver* driver) {
  ClearFollow(driver);
  ClearCarState(driver);
}


// AiDriver::ResetOthers
void ResetOthers(AiDriver* driver) {
  ClearOthers(driver);
  for (int32_t i = 0; i < kAiDriverCount; i++) {
    if (i == driver->index) {
      continue;
    }
    AiDriver* other = AiDriverOf(i);
    ClearOther(other->others[driver->index]);
  }
}

// AiDriver::Reset
void ResetDriver(AiDriver* driver) {
  ResetFollow(driver);
  ResetPathFor(&driver->path, driver);
  driver->target_speed = 0.0f;
  driver->target_point = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  driver->handbrake = 0;
  driver->target_heading = 0.0f;
  driver->target_angle = 0.0f;
  driver->steering = 0.0f;
  driver->throttle = 0.0f;
  driver->brake = 0.0f;
  driver->update = kUpdateStarting;
  driver->steer_request = 0.0f;
  driver->throttle_request = 0.0f;
  driver->brake_request = 0.0f;
  ResetOthers(driver);
}

// AiDriver::InitPath: AiDrivers::Create clears the table after.
void InitDriver(AiDriver* driver) {
  driver->place.section = 0;
  driver->place.slice = 0;
  driver->plan[0].w = 1.0f;
  driver->plan[1].w = 1.0f;
  driver->point.w = 1.0f;
  for (AiPathEntry& entry : driver->path.entries) {
    entry.point.w = 1.0f;
    entry.place.section = 0;
    entry.place.slice = 0;
  }
  driver->target_point.w = 1.0f;
}


// AiDriver::SetParams: the skill's source is the profile's +120.
void SetParams(AiDriver* driver, uint32_t profile) {
  driver->profile.address = profile;
  const ItemRecord* record = driver->profile;
  SetSkillSource(&driver->skill, record != nullptr ? AddressOf(record->ai_skill) : 0);
}

// AiDriver::SetSkill
void SetSkill(AiDriver* driver, uint32_t run_triggers) {
  LoadSkill(&driver->skill);
  driver->skill.run_triggers = run_triggers;
  driver->cruise_speed = float(int32_t(driver->skill.values[0]));
  if (Vehicle* vehicle = driver->vehicle) {
    vehicle->dynamics.brake_efficiency = 1.0f;
  }
}

// --- Reading the car ---------------------------------------------------------------

// Angle::Wrap
void WrapAngle(f32_be* angle) {
  const float a = *angle;
  if (a > kPi) {
    *angle = a - kTwoPi;
  } else if (a < -kPi) {
    *angle = a + kTwoPi;
  }
}

// AiDriver::ReadCar: false without a vehicle.
bool ReadCar(AiDriver* driver) {
  const Vehicle* vehicle = driver->vehicle;
  if (vehicle == nullptr) {
    return false;
  }
  const CarData& car = vehicle->car_data;
  float length = -car.unknown_1760.z;
  if (length < car.unknown_1776.z) {
    length = car.unknown_1776.z;
  }
  driver->half_length = length;
  const float flipped = -car.unknown_1760.x;
  const float width = flipped < car.unknown_1776.x ? float(car.unknown_1776.x) : flipped;
  driver->half_width = length;
  driver->half_width_car = width;
  driver->unknown_132 = 0.4f;
  driver->unknown_136 = 1.4f;
  driver->diagonal = Sqrt(MulAdd(width, width, length * length));
  driver->unknown_132 = MulAdd(car.axles[0].grip_forward * 0.5f, 0.6f, 0.4f);
  driver->unknown_140 = MulAdd(2000.0f / car.inertia.y, 0.5f, 0.9f);
  if (driver->unknown_140 > 1.0f) {
    driver->unknown_140 = 1.0f;
  }
  driver->unknown_136 = MulAdd(car.rear_brake + car.front_brake, 0.05f, 1.4f);
  return true;
}

// AiDriver::UpdateHalfWidth: the car's reach across the road at its angle.
void UpdateHalfWidth(Guest& g, AiDriver* driver) {
  const float cosine = float(Cos(g, driver->road_angle));
  const float sine = float(Sin(g, driver->road_angle));
  driver->half_width =
      MulAdd(driver->half_width_car, std::fabs(sine), driver->half_length * std::fabs(cosine));
}

// AiDriver::UpdateLane
void UpdateLane(Guest& g, AiDriver* driver) {
  const RoutePosition* position = &driver->vehicle->route_position;
  const int32_t lane = route::LaneAt(g, Route(), &position->point, PlaceOf(position));
  Scalar(g);
  const route::Place place = route::ClampPlace(*PlaceOf(position));
  driver->lane = int16_t(lane);
  driver->place = place;
}

bool IsFree(const AiDriver* driver);
void UpdateAgainstPlayer(Guest& g, AiDriver* driver);

// AiDriver::ReadVehicle: `slice` is the path's slice ahead, or null.
void ReadVehicle(Guest& g, AiDriver* driver, const Slice* slice) {
  Vehicle* vehicle = driver->vehicle;
  const RoutePosition* position = &vehicle->route_position;
  const RigidBody* body = vehicle->dynamics.body;
  const Vector& spin = body->angular_velocity;
  driver->point = position->point;
  driver->point.w = 1.0f;
  const float speed = game::VehicleSpeedKmh(g, vehicle);  // Vehicle::GetSpeedKmh
  Scalar(g);
  driver->speed = speed;
  vehicle = driver->vehicle;
  driver->speed_limit_ahead = 500.0f;
  driver->speed_limit = 500.0f;
  driver->yaw_rate = vehicle->dynamics.step_rate * spin.y * -0.0166666675f;
  const Matrix& orientation = body->orientation;
  const float x = orientation.right.x;
  if (x == 0.0f && orientation.right.z == 0.0f) {
    driver->heading = 0.0f;
  } else {
    driver->heading = float(Atan2(g, x, orientation.right.z));
  }
  vehicle = driver->vehicle;
  driver->steer_limit_right = vehicle->dynamics.steering_high;
  driver->steer_limit_left = -vehicle->dynamics.steering_low;
  if (slice != nullptr) {
    const float dx = driver->point.x - slice->center.x;
    const float dz = driver->point.z - slice->center.z;
    driver->across = MulAdd(dz, slice->side_z, dx * slice->side_x);
    const float road = float(Atan2(g, slice->side_z, -slice->side_x));
    driver->road_angle = road - driver->heading;
    WrapAngle(&driver->road_angle);
    UpdateHalfWidth(g, driver);
  } else {
    driver->across = 0.0f;
  }
  const Slice& own = Route()->SliceAt(*PlaceOf(position));
  const float dx = driver->point.x - own.center.x;
  const float dz = driver->point.z - own.center.z;
  driver->along = MulAdd(dz, own.forward_z, dx * own.forward_x);
  UpdateAgainstPlayer(g, driver);
  driver->target = -1;
}

// AiDriver::ReadVehicleOwnSlice
void ReadVehicleOwnSlice(Guest& g, AiDriver* driver) {
  const RoutePosition* position = &driver->vehicle->route_position;
  ReadVehicle(g, driver, &Route()->SliceAt(*PlaceOf(position)));
}

// AiDriver::UpdateAgainstPlayer: also the stuck count: a slow free car counts
// up to 4,500, then backs up until the count is spent.
void UpdateAgainstPlayer(Guest& g, AiDriver* driver) {
  const int32_t count = RacerCount(g);
  driver->player_gap = 0.0f;
  driver->passed = 0;
  driver->passed_by = 0;
  for (int32_t i = 0; i < count; i++) {
    const int32_t index = RacerIndex(RacerAt(i));
    if (index < 0 || driver->index == index) {
      continue;
    }
    const Vehicle* vehicle = game::VehicleGet(index);
    if ((VehicleBits(vehicle) & kPlayerCar) == 0) {
      continue;
    }
    const AiOther& other = driver->others[index];
    if (other.both_flagged == 1) {
      if (other.history & 0x2) {
        driver->passed = uint16_t(driver->passed + 1);
      }
      if (other.history & 0x4) {
        driver->passed_by = uint16_t(driver->passed_by + 1);
      }
    }
    driver->player_gap = other.gap;
    break;
  }
  Scalar(g);
  const float speed = driver->speed;
  if (!(speed < 25.0f) || !IsFree(driver)) {
    driver->flags = driver->flags & ~kReversing;
    driver->stuck_count = 0;
    return;
  }
  const uint32_t flags = driver->flags;
  if (flags & kReversing) {
    const uint16_t left = uint16_t(driver->stuck_count - uint16_t(TruncateToInt32(speed)));
    driver->stuck_count = left;
    if (int16_t(left) > 0) {
      return;
    }
    driver->stuck_count = 0;
    driver->flags = flags & ~kReversing;
    return;
  }
  const uint16_t stuck = driver->stuck_count;
  if (!(float(int16_t(stuck)) < 4500.0f)) {
    driver->flags = flags | kReversing;
    return;
  }
  if (speed < 15.0f) {
    driver->stuck_count = uint16_t(stuck - uint16_t(TruncateToInt32(speed - 15.0f)));
  }
}

// AiDriver::IsFree: state 0 or 6, and not a player's car still racing.
bool IsFree(const AiDriver* driver) {
  const Vehicle* vehicle = driver->vehicle;
  if (vehicle == nullptr) {
    return false;
  }
  if ((VehicleBits(vehicle) & kPlayerCar) != 0 && (driver->flags & kAiDriving) == 0) {
    return false;
  }
  return driver->state == 0 || driver->state == 6;
}

// --- The other racers -----------------------------------------------------------

// AiOther::UpdateFlags: last ahead 0x8, behind 0x10; changed to ahead 0x4,
// to behind 0x2.
void UpdateOtherFlags(AiOther* other) {
  int16_t history = int16_t(other->history & ~0x6);
  other->history = uint16_t(history);
  if (other->state == 3) {
    history = int16_t(history | 0x8);
    other->history = uint16_t(history);
    if ((history & 0x10) == 0) {
      return;
    }
    history = int16_t((history | 0x4) & ~0x10);
  } else if (other->state == 1) {
    history = int16_t(history | 0x10);
    other->history = uint16_t(history);
    if ((history & 0x8) == 0) {
      return;
    }
    history = int16_t((history | 0x2) & ~0x8);
  } else {
    return;
  }
  other->history = uint16_t(history);
}

// AiOther::Update: gap positive ahead. State 2 beside (within `reach`),
// 3 ahead, 1 behind.
void UpdateOther(AiOther* other, const f32_be* gap, const f32_be* reach) {
  const float old = other->gap;
  if (old < -200.0f || old > 200.0f) {
    other->closing = 0.0f;
    other->state = 0;
    other->change = 0.0f;
    other->meet_ticks = -1.0f;
  } else {
    const float change = *gap - old;
    const float last = other->change;
    other->change = change;
    other->closing = (last + change) * 0.5f;
    const float now = *gap;
    const float sum = *reach + now;
    float meet = 0.0f;
    bool apart = false;
    if (sum < 0.0f) {
      apart = true;
      meet = sum;
    } else {
      const float difference = now - *reach;
      if (difference > 0.0f) {
        apart = true;
        meet = difference;
      }
    }
    if (!apart) {
      other->state = 2;
      other->meet_ticks = 0.0f;
    } else {
      const float closing = other->closing;
      float ticks = -1.0f;
      if (closing * meet < 0.0f) {
        const int32_t whole = TruncateToInt32(-(meet / closing));
        if (whole < 10000) {
          ticks = float(whole) * 0.7f;
        }
      }
      other->meet_ticks = ticks;
      other->state = *gap > 0.0f ? 3 : 1;
    }
  }
  other->gap = *gap;
  UpdateOtherFlags(other);
}

// AiOther::Mirror
void MirrorOther(AiOther* to, const AiOther* from, const f32_be* speed) {
  to->gap = -from->gap;
  to->closing = -from->closing;
  to->change = -from->change;
  to->meet_ticks = from->meet_ticks;
  to->both_flagged = from->both_flagged;
  to->unknown_31 = from->unknown_31;
  const uint16_t state = from->state;
  to->state = int16_t(state) == 1 ? 3 : int16_t(state) == 3 ? 1 : state;
  UpdateOtherFlags(to);
  to->speed = *speed;
}

// AiDriver::CompareWith
void CompareWith(Guest& g, AiDriver* driver, int32_t index) {
  AiDriver* other_driver = AiDriverOf(index);
  AiOther* other = &driver->others[index];
  if (other_driver->vehicle.address == 0) {
    other->gap = 200.0f;
    other->both_flagged = 0;
    other->unknown_31 = 0;
    other->state = 0;
    other->reaction = 0;
    other->closing = 0.0f;
    other->ticks = -1;
    other->change = 0.0f;
    other->history = 0;
    other->speed = 0.0f;
    other->unknown_34 = 0;
    other->factor = 1.0f;
    other->meet_ticks = -1.0f;
    return;
  }
  const RoutePosition* mine = &driver->vehicle->route_position;
  const RoutePosition* theirs = &other_driver->vehicle->route_position;
  const float distance = route::Distance(g, Route(), PlaceOf(theirs), PlaceOf(mine));
  Scalar(g);
  const float reach = (other_driver->half_width_car + driver->half_width_car) * 0.8f;
  other->speed = other_driver->speed;
  f32_be gap = (driver->along + distance) - other_driver->along;
  f32_be reach_be = reach;
  other->both_flagged = (driver->flags & kRacing) != 0 && (other_driver->flags & kRacing) != 0;
  other->unknown_31 = 0;
  UpdateOther(other, &gap, &reach_be);
  MirrorOther(&other_driver->others[driver->index], other, &driver->speed);
}

// AiDriver::KeepsGapFrom: states 2 and 3 follow or hold off.
bool KeepsGapFrom(const AiDriver* driver, int32_t index) {
  const int32_t state = driver->state;
  if (state == 0) {
    return true;
  }
  if (RacerMask(driver) & Bit(index)) {
    return false;
  }
  if (uint32_t(state - 2) > 1) {
    return true;
  }
  if (!(driver->others[index].gap > 0.0f)) {
    return true;
  }
  const AiDriver* other = AiDriverOf(index);
  return uint32_t(other->state - 2) > 1;
}

// AiOther::PlanReaction: reaction 0x1 hold, 0x2 give way.
void PlanReaction(AiOther* other, const AiSkill* skill, const f32_be* scale, bool racing) {
  const uint16_t state = other->state;
  other->factor = 1.0f;
  if (state == 0) {
    other->ticks = -1;
    other->reaction = 0;
    return;
  }
  auto give_way = [&](int32_t percent) {
    other->reaction = uint16_t(other->reaction | 0x2);
    other->factor = float(percent) * 0.01f;
  };
  auto hold = [&]() { other->reaction = uint16_t(other->reaction | 0x1); };
  if (state == 2) {
    other->ticks = 1;
    if (Clamp(skill->values[5], 0, 100) > 0) {
      return;
    }
    hold();
    return;
  }
  if (state == 3) {
    if (other->gap > 10.0f) {
      const float meet = other->meet_ticks;
      if (meet < 0.0f) {
        other->ticks = -1;
        return;
      }
      other->ticks = int16_t(TruncateToInt32(meet * *scale));
      if (other->unknown_31 != 1) {
        return;
      }
      const int32_t percent = Clamp(skill->values[5], 0, 100);
      if (percent <= 0) {
        return;
      }
      give_way(percent);
      return;
    }
    if (!racing) {
      other->ticks = 1;
      hold();
      return;
    }
    other->ticks = -1;
    if (other->unknown_31 != 1) {
      return;
    }
    const int32_t percent = Clamp(skill->values[5], 0, 100);
    if (percent <= 0) {
      return;
    }
    other->ticks = 1;
    give_way(percent);
    return;
  }
  if (state != 1) {
    return;
  }
  if (!racing && other->speed > 60.0f && !(other->closing > 0.1f) && other->gap < -10.0f) {
    other->ticks = -1;
    return;
  }
  if (other->gap > -10.0f && !(other->closing < -0.1f)) {
    other->ticks = 1;
    hold();
    return;
  }
  const float meet = other->meet_ticks;
  if (meet < 0.0f) {
    other->ticks = -1;
    return;
  }
  hold();
  const int32_t percent = Clamp(skill->values[6], 0, 100);
  other->ticks = int16_t(TruncateToInt32((float(percent) + 100.0f) * meet * *scale * 0.01f));
}

// AiDriver::ReactToOthers: racers planned within `ticks` path entries.
void ReactToOthers(Guest& g, AiDriver* driver, const i32_be* ticks) {
  const route::File* file = Route()->file;
  const AiSkill* skill = &AiDriverOf(driver->index)->skill;
  const int32_t count = RacerCount(g);
  Scalar(g);
  f32_be scale = *At<f32_be>(kReactionScale) * 0.277777791f / file->slice_length * driver->speed;
  int32_t found = 0;
  for (int32_t i = 0; i < count; i++) {
    const int32_t index = RacerIndex(RacerAt(i));
    if (driver->index == index) {
      continue;
    }
    AiOther* other = &driver->others[index];
    other->reaction = 0;
    bool plan = KeepsGapFrom(driver, index);
    if (!plan) {
      if ((RacerMask(driver) & Bit(index)) == 0) {
      } else {
        other->factor = 1.0f;
        if (driver->state == 2) {
          // Following it.
          if (other->gap < 0.0f) {
            other->reaction = 4;
            other->ticks = int16_t(TruncateToInt32(-(other->gap / file->slice_length)));
          }
        } else if (driver->state == 3) {
          // Holding it off. The original tests gap < -10 && gap > 10 ([0x82002734],
          // [0x82001FB0]), which is never true, so ticks is always 1.
          const float gap = other->gap;
          other->reaction = 1;
          if (gap < -10.0f && gap > 10.0f) {
            other->ticks = int16_t(TruncateToInt32(std::fabs(gap) / file->slice_length));
          } else {
            other->ticks = 1;
          }
        } else {
          plan = true;
        }
      }
    }
    if (plan) {
      PlanReaction(other, skill, &scale, (driver->flags & kRacing) != 0);
    }
    if (other->reaction != 0 && other->ticks >= 0 && other->ticks < *ticks) {
      driver->reactions[found++] = index;
    }
  }
  driver->reactions[found] = -1;
  // By ticks until met; ties: the nearer ahead first.
  for (int32_t i = 1; i < found; i++) {
    for (int32_t j = i; j < found; j++) {
      const int32_t a = driver->reactions[i - 1];
      const int32_t b = driver->reactions[j];
      const AiOther& first = driver->others[a];
      const AiOther& second = driver->others[b];
      const bool swap = first.ticks > second.ticks ||
                        (first.ticks == second.ticks && !(second.gap > 0.0f) &&
                         first.gap < second.gap);
      if (swap) {
        driver->reactions[i - 1] = b;
        driver->reactions[j] = a;
      }
    }
  }
}

// AiDriver::AdjustForOther: for a racer closing from behind.
void AdjustForOther(AiDriver* driver, const AiOther* other, const i32_be* ahead) {
  const float gap = other->gap;
  if (!(gap < 0.0f)) {
    return;
  }
  const int32_t ticks = other->ticks;
  if (ticks < 0) {
    return;
  }
  if (other->state != 1) {
    return;
  }
  if (!(other->closing > 0.0f)) {
    return;
  }
  if (other->reaction & 0x4) {
    return;
  }
  float room = -gap;
  if (*ahead != 0 && ticks > 1) {
    room = MulAdd(float(ticks - 1), SliceLength(), room);
  }
  if (room < 0.0f) {
    room = 0.0f;
  }
  const float speed = driver->speed;
  const float factor = speed > 100.0f ? 100.0f / speed : 1.0f;
  const float limit = MulAdd(factor * driver->unknown_136, room, other->speed);
  if (limit < driver->speed_limit) {
    driver->speed_limit = limit;
  }
  if (other->gap < -30.0f) {
    return;
  }
  if (limit < driver->speed_limit_ahead) {
    driver->speed_limit_ahead = limit;
  }
}

// --- The path's corners -----------------------------------------------------------

// AiPath::IsSlow: a started corner of kind 2 or 3.
bool PathIsSlow(const AiPath* path) {
  for (int32_t i = 0; i < path->corner_count; i++) {
    const AiCorner& corner = path->corners[i];
    if (corner.start > 0) {
      return false;
    }
    if (int32_t(corner.kind) >= 2 && int32_t(corner.kind) <= 3) {
      return true;
    }
  }
  return false;
}

// AiPath::HasKind2Ahead
bool PathHasKind2(const AiPath* path) {
  for (int32_t i = 0; i < path->corner_count; i++) {
    const AiCorner& corner = path->corners[i];
    if (corner.start > 0) {
      return false;
    }
    if (int32_t(corner.kind) == 2) {
      return true;
    }
  }
  return false;
}

// AiPath::TargetPoint: false past the path's end.
bool TargetPoint(AiPath* path, Vector* out, float distance) {
  const int32_t look = path->look_ahead;
  if (look + 1 >= path->count) {
    return false;
  }
  const float length = SliceLength();
  const AiPathEntry* from = Entry(path, look);
  const AiPathEntry* to = Entry(path, look + 1);
  float t = NegMulSub(float(look), length, distance) / length;
  float rest;
  if (t < 0.0f) {
    t = 0.0f;
    rest = 1.0f;
  } else if (!(t < 1.0f)) {
    t = 1.0f;
    rest = 0.0f;
  } else {
    rest = 1.0f - t;
  }
  out->x = MulAdd(to->point.x, t, from->point.x * rest);
  out->y = MulAdd(to->point.y, t, from->point.y * rest);
  out->z = MulAdd(to->point.z, t, from->point.z * rest);
  return true;
}

// AiPath::RefreshPoints
void RefreshPoints(AiPath* path) {
  for (int32_t i = 1; i < path->plan_count; i++) {
    AiPathEntry* entry = Entry(path, i);
    const Slice* slice = entry->slice;
    const float offset = entry->offset;
    entry->point.x = MulAdd(slice->side_x, offset, slice->center.x);
    entry->point.y = slice->center.y;
    entry->point.z = MulAdd(slice->side_z, offset, slice->center.z);
  }
}

// AiPathEntry::SetLaneOffset
void SetLaneOffset(AiPathEntry* entry) {
  const Slice* slice = entry->slice;
  const int32_t lanes = slice->lanes & 0x0F;
  const int32_t lane = entry->lane;
  if (lane < 0) {
    entry->lane = 0;
  } else if (!(lane < lanes)) {
    entry->lane = lanes > 1 ? lanes - 1 : 0;
  }
  const float count = float(int32_t(slice->lanes & 0x0F));
  const float middle = NegMulSub(count - 1.0f, 0.5f, float(int32_t(entry->lane)));
  const float offset = middle / count * slice->width;
  entry->offset = offset;
  entry->target = offset;
}

// AiPath::NormalizeByLane: the lane-mode normalizer.
bool NormalizeByLane(AiPathEntry* entry, Place* place, i16_be* lane, const u32_be* masks) {
  const bool found = masks == nullptr ? route::NormalizeLane(Route(), place, lane)
                                      : route::NormalizeLaneMasked(Route(), place, lane, masks);
  if (!found) {
    return false;
  }
  entry->slice = const_cast<Slice*>(&Route()->SliceAt(*place));
  entry->place.section = place->section;
  entry->place.slice = place->slice;
  entry->lane = int32_t(*lane);
  SetLaneOffset(entry);
  return true;
}

// AiPath::MeasureOthers' result per racer, in AvoidOthers' frame.
struct OtherOnPath {
  i16_be entry;     // The path entry it's met at.
  i16_be until;     // The entry the reaction lasts to.
  f32_be across;    // Its offset across the road there.
  f32_be distance;  // The path's length to it.
  f32_be reach;     // The two cars' half widths.
  f32_be center;    // Set by AvoidOthers and ChooseSideForOther.
};
static_assert(sizeof(OtherOnPath) == 20);

// AiPath::MeasureOthers: the list ends at the first met past the path.
void MeasureOthers(Guest& g, AiPath* path, OtherOnPath* out) {
  const int32_t count = RacerCount(g);
  Scalar(g);
  int32_t entry_index = 2;
  float distance = 0.0f;
  for (int32_t k = 0; k < count; k++, out++) {
    AiDriver* driver = path->driver;
    const int32_t index = driver->reactions[k];
    if (index < 0) {
      continue;
    }
    const AiDriver* other_driver = AiDriverOf(index);
    out->across = 0.0f;
    out->distance = 0.0f;
    out->until = 0;
    out->reach = 0.0f;
    out->entry = 0;
    out->center = 0.0f;
    const AiOther& other = path->driver->others[index];
    const uint16_t ticks = uint16_t(other.ticks);
    if (!(entry_index > int16_t(ticks))) {
      while (entry_index < path->count) {
        distance = Entry(path, entry_index)->step + distance;
        entry_index++;
        if (!(entry_index <= int16_t(ticks))) {
          break;
        }
      }
    }
    out->entry = int16_t(ticks);
    int32_t until;
    if (other.reaction & 0x4) {
      until = int16_t(uint16_t(other.ticks) + 1);
    } else {
      until = other.ticks + 1;
      if (!(path->plan_count < until)) {
        until = path->plan_count;
      }
    }
    out->distance = distance;
    out->until = int16_t(until);
    out->reach = path->driver->half_width + other_driver->half_width;
    if (other.ticks >= path->count) {
      path->driver->reactions[k] = -1;
      return;
    }
    const float length = SliceLength();
    const float gap = other.gap;
    float across;
    if (gap > length) {
      across = other_driver->across;
    } else {
      int32_t ahead = TruncateToInt32(-gap / length) + 1;
      if (ahead < 0) {
        ahead = 0;
      }
      if (ahead < path->count) {
        const Slice* slice = Entry(path, ahead)->slice;
        const float dx = other_driver->point.x - slice->center.x;
        const float dz = other_driver->point.z - slice->center.z;
        across = MulAdd(dz, slice->side_z, dx * slice->side_x);
      } else {
        across = other_driver->across;
      }
    }
    out->across = across;
  }
}

// AiPath::SpreadOffset: an entry that hits its limit spreads the rest back
// over the ones before it.
void SpreadOffset(AiPath* path, const i32_be* from, const i32_be* to, const f32_be* delta) {
  if (!(*to > *from)) {
    return;
  }
  const float step = *delta / float(*to - *from + 1);
  i32_be k = *to;
  for (k = k - 1; k >= *from; k = k - 1) {
    AiPathEntry* entry = EntryIfAny(path, k);
    const float offset = MulAdd(float(k - *from + 1), step, entry->offset);
    float limit;
    if (offset < entry->low) {
      f32_be rest = entry->low - entry->offset;
      SpreadOffset(path, from, &k, &rest);
      limit = entry->low;
    } else if (offset > entry->high) {
      f32_be rest = entry->high - entry->offset;
      SpreadOffset(path, from, &k, &rest);
      limit = entry->high;
    } else {
      entry->offset = offset;
      continue;
    }
    entry->offset = limit;
    if (k >= *to - 1) {
      return;
    }
    const float share = (limit - offset) / float(*to - k);
    for (int32_t j = k + 1; j < *to; j++) {
      entry->offset = MulAdd(float(*to - j), share, entry->offset);
    }
    return;
  }
}

// AiPath::DropPassedSections: all of them when its section isn't listed.
void DropPassedSections(AiPath* path) {
  const int32_t count = path->section_count;
  if (count <= 0) {
    return;
  }
  const int32_t section = path->driver->place.section;
  if (path->sections[0] == section) {
    return;
  }
  int32_t found = 0;
  for (int32_t i = 1; i < path->section_count; i++) {
    if (path->sections[i] == section) {
      found = i;
      break;
    }
  }
  if (found == 0) {
    path->section_count = 0;
    for (i16_be& s : path->sections) {
      s = -1;
    }
    return;
  }
  int32_t j = 0;
  for (; j < path->section_count - found; j++) {
    path->sections[j] = path->sections[j + found];
  }
  for (; j < 8; j++) {
    path->sections[j] = -1;
  }
  path->section_count = int16_t(path->section_count - found);
}

// AiPath::ApplyCornerLine
void ApplyCornerLine(AiPath* path, int32_t index) {
  AiCorner* corner = &path->corners[index];
  const RouteCorner* data = corner->data;
  if (data == nullptr) {
    return;
  }
  const RouteCornerEntry* table = corner->table;
  if (table == nullptr) {
    return;
  }
  const int32_t entries = data->entry_count;
  if (corner->position >= entries) {
    return;
  }
  int32_t i = int16_t(uint16_t(corner->start) + uint16_t(corner->position));
  if (i >= path->count) {
    return;
  }
  if (i < 0) {
    corner->position = int16_t(corner->position - i);
    i = 0;
  }
  while (i < path->count) {
    const int32_t position = corner->position;
    if (position >= entries) {
      return;
    }
    AiPathEntry* entry = EntryIfAny(path, i);
    entry->target = table[position].offset;
    if (corner->joins_in == 1 && position < data->turn_in) {
      entry->target = MulAdd(float(data->turn_in - position), corner->join_in_slope, entry->target);
    }
    if (corner->joins_out == 1 && corner->position > data->apex) {
      entry->target = MulAdd(float(corner->position - data->apex), corner->join_out_slope, entry->target);
    }
    corner->position = int16_t(uint16_t(corner->position) + 1);
    i = int16_t(i + 1);
  }
}

// AiPath::JoinCorners: `a` before `b`, joined from slice `*at`.
void JoinCorners(AiCorner* a, AiCorner* b, i32_be* at) {
  const RouteCorner* first = a->data;
  const RouteCorner* second = b->data;
  int32_t skipped = 0;
  const float sum = first->points[0].radius + second->points[2].radius;
  const int32_t count = second->entry_count;
  const int32_t exit = second->exit - count;
  if (*at < exit) {
    skipped = exit - *at;
    *at = exit;
  }
  const float inverse = 1.0f / sum;
  const float second_share = second->points[2].radius * inverse;
  const float gap = a->table[skipped].offset - b->table[*at + count - 1].offset;
  const float span = (float(*at - second->apex + count) + float(int32_t(first->turn_in))) * 0.5f;
  const float per = 1.0f / span;
  b->join_out_slope = second_share * per * gap;
  a->join_in_slope = first->points[0].radius * inverse * -gap * per;
  b->joins_out = 1;
  a->joins_in = 1;
  if (b->position > second->apex) {
    b->position = int16_t(uint16_t(second->apex));
  }
  a->position = int16_t(skipped);
}

// The entries two overlapping same-direction corners are joined at.
struct OverlapJoin {
  int32_t first_entry;
  int32_t second_entry;
};
OverlapJoin OverlapEntries(const AiCorner* a, const AiCorner* b, int32_t overlap) {
  const int32_t turn_in = a->data->turn_in;
  OverlapJoin join{overlap, b->data->entry_count - 1};
  if (overlap > turn_in) {
    join.second_entry += turn_in - overlap;
    join.first_entry = turn_in;
  }
  return join;
}

float TableOffset(const AiCorner* corner, int32_t entry) {
  return guest::Element<RouteCornerEntry>(corner->table.address, uint32_t(entry))->offset;
}

// AiPath::JoinCornersByExit: the second's exit radius is below 100.
void JoinCornersByExit(AiCorner* a, AiCorner* b, int32_t overlap) {
  const OverlapJoin join = OverlapEntries(a, b, overlap);
  const int32_t span = a->data->turn_in - overlap;
  const float gap = TableOffset(b, join.second_entry) - TableOffset(a, join.first_entry);
  a->position = int16_t(join.first_entry);
  a->joins_in = 1;
  a->join_in_slope = gap / float(span);
}

// AiPath::JoinCornersByEntry: the second's exit radius is 100 or more.
void JoinCornersByEntry(AiCorner* a, AiCorner* b, int32_t overlap) {
  const OverlapJoin join = OverlapEntries(a, b, overlap);
  const RouteCorner* second = b->data;
  const float gap = TableOffset(a, join.first_entry) - TableOffset(b, join.second_entry);
  b->joins_out = 1;
  b->join_out_slope = gap / float(join.second_entry - second->apex);
  if (b->position > second->apex) {
    b->position = int16_t(uint16_t(second->apex));
  }
  a->position = int16_t(join.first_entry);
}

// --- Branches -----------------------------------------------------------------------

// RaceData::course_flags route bits the branches follow.
constexpr uint32_t kBranchFlags = 0x10 | 0x4 | 0x8 | 0x20;
// Read-only, 16 bytes apart, each ending with 0.
constexpr uint32_t kBranchMaskLists = 0x820088B8;
// Indexed by a profile's two bytes.
constexpr uint32_t kPreferredSections = 0x82008950;
struct PreferredSectionList {
  i16_be sections[32];  // Ended by a negative.
};
static_assert(sizeof(PreferredSectionList) == 64);

// Profiles of race_kind 4 or 5 only.
const i16_be* PreferredSections(const int8_t* a, const int8_t* b);
const i16_be* PreferredSectionsOf(const ItemRecord* profile) {
  if (profile == nullptr || uint32_t(profile->race_kind - 4) > 1) {
    return nullptr;
  }
  return PreferredSections(&profile->location, &profile->location_offset);
}

const RaceProgress* Progress() { return At<RaceProgress>(*At<u32_be>(kRaceProgress)); }

uint32_t CourseFlags() { return At<RaceData>(*At<u32_be>(kRaceDataPointer))->course_flags; }


// AiPath::RaceAllowsSides: modes 4, 7, 8, and 5 with wall_mode 1 or 3.
bool RaceAllowsSides() {
  const int32_t mode = At<RaceData>(*At<u32_be>(kRaceDataPointer))->race_mode;
  if (mode == 4) {
    return true;
  }
  if (mode == 5) {
    const int32_t word = Progress()->entry.wall_mode;
    return word == 1 || word == 3;
  }
  return mode > 6 && mode <= 8;
}

// AiPath::PreferredSections
const i16_be* PreferredSections(const int8_t* a, const int8_t* b) {
  const int32_t first = *a;
  if (uint32_t(first - 4) > 5) {
    return nullptr;
  }
  const int32_t index = (first - 4) * 2 + *b;
  if (uint32_t(index) > 11) {
    return nullptr;
  }
  return guest::Element<PreferredSectionList>(kPreferredSections, uint32_t(index))->sections;
}

// AiPath::CompareBranches: -1 the second, 1 the first, 0 either. Masks are
// scanned from the preferred list's length on.
int32_t CompareBranches(const AiPath* path, const route::Section* first, const route::Section* second,
                        const i16_be* first_number, const i16_be* second_number, const u32_be* masks) {
  if (uint32_t((second->kind & 0x0F) - 1) <= 3) {
    return -1;
  }
  if (uint32_t((first->kind & 0x0F) - 1) <= 3) {
    return 1;
  }
  const AiDriver* driver = path->driver;
  const Vehicle* vehicle = driver->vehicle;
  const bool bit4 = vehicle != nullptr && (VehicleBits(vehicle) & 0x4) != 0;
  if (!bit4) {
    if (uint32_t(second->branch - 7) <= 1) {
      return -1;
    }
    if (uint32_t(first->branch - 7) <= 1) {
      return 1;
    }
  }
  int32_t scanned = 0;
  const ItemRecord* profile = driver->profile;
  if (profile != nullptr && uint32_t(profile->race_kind - 4) <= 1) {
    const i16_be* list = PreferredSectionsOf(profile);
    if (list != nullptr) {
      const int32_t a = *first_number;
      for (int32_t section = list[0]; section >= 0; section = list[++scanned]) {
        if (section == a) {
          return -1;
        }
        if (section == *second_number) {
          return 1;
        }
      }
    }
  }
  if (masks == nullptr) {
    return 0;
  }
  const int32_t first_bit = Bit(first->branch);
  const int32_t second_bit = Bit(second->branch);
  for (const u32_be* mask = masks + scanned; *mask != 0; mask++) {
    const uint32_t m = *mask;
    if (first_bit & m) {
      return (second_bit & m) == 0 ? -1 : 0;
    }
    if (second_bit & m) {
      return 1;
    }
  }
  return 0;
}

// -1 none.
int32_t BranchKindOf(uint32_t flags, uint32_t branch) {
  switch (branch) {
    case 1:
    case 5:
      return 5;
    case 2:
    case 6:
      return 4;
    case 3:
    case 8:
    case 13:
      return (flags & 0x8) ? 7 : -1;
    case 4:
    case 7:
    case 14:
      return (flags & 0x4) ? 6 : -1;
    case 11:
      return (flags & 0x10) ? 2 : -1;
    case 12:
      return (flags & 0x20) ? 3 : -1;
    default:
      return -1;
  }
}

// AiPath::LeaderBranchKind: the leader is the driver nearest the player.
void LeaderBranchKind(const AiPath* path, i32_be* kind, f32_be* gap) {
  const uint32_t flags = CourseFlags();
  if ((flags & kBranchFlags) == 0) {
    return;
  }
  const AiDriver* driver = path->driver;
  const Vehicle* vehicle = driver->vehicle;
  if (vehicle == nullptr) {
    return;
  }
  if (*kind != -1 && !(driver->player_gap > *gap)) {
    return;
  }
  const RoutePosition* position = &vehicle->route_position;
  if (int16_t(uint16_t(position->section)) < 0) {
    return;
  }
  const route::Section* section = Route()->SectionAt(position->section);
  const int32_t found = BranchKindOf(flags, section->branch);
  if (found < 0) {
    return;
  }
  *kind = found;
  *gap = driver->player_gap;
}

// --- The race event's fixed sections ------------------------------------------------

// AiPath::NoteFixedSections
void NoteFixedSections(Guest& g, const AiPath* path) {
  RaceEvent* event = race_event::Current();
  Scalar(g);
  const Vehicle* vehicle = path->driver->vehicle;
  if (event == nullptr || vehicle == nullptr || vehicle->track_state.wrong_way != 0) {
    return;
  }
  const Place place = *PlaceOf(&vehicle->route_position);
  const int32_t section = place.section;
  const int32_t slice = place.slice;
  event->on_stretch[1] = 0;
  if (section == 13) {
    if (slice >= 0 && slice < 10) {
      event->on_stretch[0] = 1;
    }
  } else if (section == 14 && slice >= 0 && slice < 5) {
    event->on_stretch[1] = 1;
  } else {
    event->on_stretch[0] = 0;
  }
  event->on_stretch[3] = 0;
  if (section == 4) {
    if (slice >= 0 && slice < 10) {
      event->on_stretch[2] = 1;
    }
  } else if (section == 5 && slice >= 0 && slice < 5) {
    event->on_stretch[3] = 1;
  } else {
    event->on_stretch[2] = 0;
  }
}

// --- The skill's triggers' conditions ----------------------------------------------

int32_t RaceSeconds() {
  const uint32_t time = RaceTimeFromTicks(int32_t(uint32_t(Progress()->entry.clock_ticks)));
  return int32_t((time >> 16) & 0x7FFF) * 60 + int32_t((time >> 10) & 0x3F);
}

// The race entry part whose item is the driver's profile.
const RaceEntryPart* ProgressResult(const AiDriver* driver) {
  const ItemRecord* profile = driver->profile;
  if (profile == nullptr) {
    return nullptr;
  }
  const RaceEntry& entry = Progress()->entry;
  const int32_t count = int32_t(entry.unknown_0);
  for (int32_t i = 0; i < count; i++) {
    const RaceEntryPart* part = guest::Element<RaceEntryPart>(AddressOf(entry.parts), uint32_t(i));
    if (int32_t(part->unknown_4) == profile->id) {
      return part;
    }
  }
  return nullptr;
}

// Skill trigger measures for kinds 4 to 7. SP is in percent of 12,000.
int32_t RouteDistanceMeasure(const AiDriver* driver) {
  const RaceEntryPart* part = ProgressResult(driver);
  return part != nullptr ? TruncateToInt32(part->route_distance) : 0;
}

float SpMeasure(const AiDriver* driver) {
  constexpr float kPercentOfSp = 0.00833333377f;  // [0x82007FF8], 1 / 120
  const RaceEntryPart* part = ProgressResult(driver);
  return part != nullptr ? float(int32_t(part->unknown_784)) * kPercentOfSp : 0.0f;
}

// AiSkill::TriggerStarts
bool TriggerStarts(Guest& g, AiDriver* driver, const AiTriggerSource* entry) {
  const uint32_t kind = uint32_t(int32_t(entry->kind));
  const int32_t value = entry->value;
  switch (kind) {
    case 0:
      return !(driver->player_gap < float(value));
    case 1:
      return !(driver->player_gap > float(-value));
    case 2:
      return !(RaceSeconds() < value);
    case 3:
      return !(RaceSeconds() > value);
    case 4:
    case 5: {
      const int32_t measure = RouteDistanceMeasure(driver);
      return kind == 4 ? !(measure < value) : !(measure > value);
    }
    case 6:
    case 7: {
      const double measure = SpMeasure(driver);
      const double v = double(float(value));
      return kind == 6 ? !(measure < v) : !(measure > v);
    }
    case 8:
      return driver->in_corner == 0;
    case 9:
      return driver->in_corner != 0;
    case 10:
      return driver->vehicle != nullptr && (driver->vehicle->contact_flags & 1) != 0;
    case 11:
      return int16_t(uint16_t(driver->passed)) > 0;
    case 12:
      return int16_t(uint16_t(driver->passed_by)) > 0;
    case 13:
      return (*At<u32_be>(*At<u32_be>(kCarInputs)) & 0x100) != 0;
    case 14:
      return (*At<u32_be>(*At<u32_be>(kCarInputs)) & 0x20000) != 0;
    default:
      return false;
  }
}

// AiSkill::TriggerEnds: kinds 10 to 14 run on a timer.
bool TriggerEnds(Guest& g, AiTrigger* trigger, AiDriver* driver, const AiTriggerSource* entry) {
  const uint32_t kind = uint32_t(int32_t(entry->kind));
  if (kind > 14) {
    return true;
  }
  if (kind >= 10) {
    trigger->timer = uint16_t(trigger->timer - 1);
    return trigger->timer == 0;
  }
  return !TriggerStarts(g, driver, entry);
}

// AiPath::JoinCornersShort: the second's table ends `*at` slices before the
// first starts.
void JoinCornersShort(AiCorner* a, AiCorner* b, const i32_be* at) {
  const RouteCorner* first = a->data;
  const RouteCorner* second = b->data;
  const int32_t gap_slices = *at;
  const float sum = first->points[0].radius + second->points[2].radius;
  const int32_t count = second->entry_count;
  const float gap = a->table[0].offset - b->table[count - 1].offset;
  b->joins_out = 1;
  const float into_first = float(first->turn_in + gap_slices);
  const float inverse = 1.0f / sum;
  b->join_out_slope = inverse * second->points[2].radius * gap / float(count - second->apex + gap_slices);
  a->joins_in = 1;
  a->join_in_slope = first->points[0].radius * inverse * -gap / into_first;
  if (b->position > second->apex) {
    b->position = int16_t(uint16_t(second->apex));
  }
  a->position = 0;
}

// AiPath::SharesSections: same order from the first one they share.
bool SharesSections(const AiPath* path, const RouteCorner* corner) {
  const int32_t count = path->section_count;
  const int32_t theirs = corner->section_count;
  for (int32_t i = 0; i < count; i++) {
    for (int32_t j = 0; j < theirs; j++) {
      if (path->sections[i] != corner->sections[j]) {
        continue;
      }
      const int32_t back = i > j ? j : i;
      int32_t p = i - back;
      int32_t q = j - back;
      for (; p < count; p++, q++) {
        if (q >= theirs) {
          return true;
        }
        if (uint16_t(path->sections[p]) != uint16_t(corner->sections[q])) {
          return false;
        }
      }
      return true;
    }
  }
  return false;
}

// AiPath::WithinRoadAt: checked a car's diagonal ahead.
bool WithinRoadAt(const AiPath* path, const f32_be* offset) {
  const int32_t ahead = TruncateToInt32(path->driver->diagonal / SliceLength()) + 1;
  if (ahead >= path->count) {
    return false;
  }
  const Slice* slice = Entry(const_cast<AiPath*>(path), ahead)->slice;
  const float half = slice->width * 0.5f;
  const float x = *offset;
  if (x > slice->right_margin + half) {
    return false;
  }
  return x >= -half - slice->left_margin;
}

// AiPathEntry::Widen
void WidenEntry(AiPathEntry* entry, const f32_be* width, const f32_be* shift) {
  entry->room_low = entry->low + *width;
  const float high = entry->high - *width;
  entry->room_high = high;
  const float s = *shift;
  if (s > 0.0f) {
    entry->room_low = entry->room_low + s;
  } else {
    entry->room_high = s + high;
  }
  const float low = entry->room_low;
  const float top = entry->room_high;
  if (!(low > top)) {
    return;
  }
  const float middle = (top + low) * 0.5f;
  entry->room_high = middle;
  entry->room_low = middle;
}

void OtherRoom(const AiPathEntry* other, const Slice* slice, float wider_low, float wider_high,
               float center, float* low, float* high) {
  float lo = wider_low;
  float hi = wider_high;
  if (lo < slice->low) {
    lo = slice->low;
  }
  if (hi > slice->high) {
    hi = slice->high;
  }
  float a = center + lo;
  float b = center + hi;
  if (a > b) {
    a = (b + a) * 0.5f;
    b = a;
  }
  *low = a;
  *high = b;
}

// AiPathEntry::NarrowToOther
void NarrowToOther(AiPathEntry* entry, const AiPathEntry* other, const f32_be* width, const f32_be* center) {
  if (other == nullptr || other->slice.address == 0) {
    return;
  }
  const float w = *width;
  float low, high;
  OtherRoom(other, other->slice, other->low - w, other->high + w, *center, &low, &high);
  if (entry->low < low) {
    entry->low = low;
    entry->room_low = low;
  }
  if (entry->high > high) {
    entry->high = high;
    entry->room_high = high;
  }
}

// AiPathEntry::NarrowToOtherEx
bool NarrowToOtherEx(AiPathEntry* entry, const AiPathEntry* other, const f32_be* step, const f32_be* center,
                     f32_be* low_width, f32_be* high_width, const f32_be* most) {
  if (other == nullptr || other->slice.address == 0) {
    return false;
  }
  float low, high;
  OtherRoom(other, other->slice, other->low - *low_width, other->high + *high_width, *center, &low, &high);
  bool narrowed = false;
  if (entry->low < low) {
    entry->low = low;
    entry->room_low = low;
    if (*low_width < *most) {
      *low_width = *step + *low_width;
    }
    narrowed = true;
  } else {
    *low_width = *step;
  }
  if (entry->high > high) {
    entry->high = high;
    entry->room_high = high;
    if (*high_width < *most) {
      *high_width = *step + *high_width;
    }
    return true;
  }
  *high_width = *step;
  return narrowed;
}

// AiPathEntry::BlockLeft and BlockRight
void BlockLeft(AiPathEntry* entry, f32_be* edge, const f32_be* width, f32_be* reach) {
  *edge = *edge - entry->step;
  *reach = *reach + entry->step;
  *reach = *width + *reach;
  if (*edge < *reach) {
    *reach = *edge;
  }
  const float x = *reach;
  if (!(entry->room_low < x)) {
    return;
  }
  entry->room_low = x;
  if (x > entry->room_high) {
    entry->room_low = entry->room_high;
  }
}

void BlockRight(AiPathEntry* entry, f32_be* edge, const f32_be* width, f32_be* reach) {
  *edge = *edge - entry->step;
  *reach = *reach + entry->step;
  *reach = *width + *reach;
  if (*edge > *reach) {
    *reach = *edge;
  }
  const float x = *reach;
  if (!(entry->room_high > x)) {
    return;
  }
  entry->room_high = x;
  if (x < entry->room_low) {
    entry->room_high = entry->room_low;
  }
}

// The table follows the RouteCorner.
RouteCornerEntry* EntriesOf(const RouteCorner* data) {
  const RouteCorner* end = data + 1;
  return const_cast<RouteCornerEntry*>(reinterpret_cast<const RouteCornerEntry*>(end));
}

// AiCorner::Init: `listed` is the corner's number and start slice.
void InitCorner(AiCorner* corner, const RouteCorner* data, const u16_be* listed, uint16_t slice) {
  corner->data = const_cast<RouteCorner*>(data);
  corner->table = EntriesOf(data);
  corner->number = listed[0];
  const int16_t start = int16_t(slice - uint16_t(listed[1]));
  corner->start = start;
  corner->position = 0;
  corner->end = int16_t(uint16_t(data->entry_count) + uint16_t(start));
  corner->direction = data->sign < 0.0f ? -1.0f : 1.0f;
  corner->kind = 0;
}

// AiPath::NormalizeByBranch: the branch-mode normalizer.
bool NormalizeByBranch(AiPath* path, AiPathEntry* entry, Place* place, const i16_be* lane, const u32_be* masks) {
  const ItemRecord* profile = path->driver->profile;
  bool found;
  if (profile != nullptr && uint32_t(profile->race_kind - 4) <= 1) {
    const i16_be* preferred = PreferredSectionsOf(profile);
    found = route::NormalizePath(Route(), place, preferred, masks);
  } else {
    found = route::Normalize(Route(), place, masks);
  }
  if (!found) {
    return false;
  }
  const Slice* slice = &Route()->SliceAt(*place);
  entry->slice = const_cast<Slice*>(slice);
  entry->place.section = place->section;
  entry->place.slice = place->slice;
  entry->offset = 0.0f;
  entry->target = 0.0f;
  entry->lane = int32_t(*lane);
  entry->point.x = slice->center.x;
  entry->point.y = slice->center.y;
  entry->point.z = slice->center.z;
  return true;
}

// AiPath::ClampOffset
void ClampOffset(AiPath* path, AiPathEntry* entry, const i32_be* to, const i32_be* from) {
  const float offset = entry->offset;
  float limit;
  if (offset < entry->low) {
    limit = entry->low;
  } else if (offset > entry->high) {
    limit = entry->high;
  } else {
    return;
  }
  const f32_be delta = limit - offset;
  SpreadOffset(path, from, to, &delta);
  entry->offset = offset < entry->low ? float(entry->low) : float(entry->high);
}

// AiPath::ApplyCornerLines
void ApplyCornerLines(AiPath* path) {
  for (int32_t i = 0; i < path->corner_count; i++) {
    ApplyCornerLine(path, i);
  }
}

// AiPath::NarrowBehind: stops at the first entry that doesn't narrow.
void NarrowBehind(AiPath* path, const AiPathEntry* other, AiPathEntry* entry, const f32_be* step,
                  const f32_be* most) {
  f32_be low_width = *step;
  f32_be high_width = low_width;
  int32_t index = path->count - 1;
  while (true) {
    const f32_be center = -other->step;
    if (!NarrowToOtherEx(entry, other, step, &center, &low_width, &high_width, most)) {
      return;
    }
    index--;
    other = entry;
    if (index < 0) {
      return;
    }
    entry = EntryIfAny(path, index);
    if (entry == nullptr) {
      return;
    }
  }
}

// AiPath::KeepToCornerSide
void KeepToCornerSide(AiPath* path, const AiCorner* corner, const i32_be* end, const f32_be* margin,
                      const f32_be* shift) {
  int32_t i = corner->start < 1 ? 1 : int32_t(corner->start);
  const int32_t last = *end;
  float m = *margin;
  const float s = *shift;
  if (corner->direction < 0.0f) {
    if (s < 0.0f) {
      m = s + m;
    }
    for (; i < last; i++) {
      AiPathEntry* entry = Entry(path, i);
      const float high = entry->high - m;
      if (high < entry->room_high) {
        entry->room_high = high;
      }
      if (entry->room_high < entry->room_low) {
        entry->room_high = entry->room_low;
      }
    }
  } else {
    if (s > 0.0f) {
      m = s + m;
    }
    for (; i < last; i++) {
      AiPathEntry* entry = Entry(path, i);
      const float low = entry->low + m;
      if (low > entry->room_low) {
        entry->room_low = low;
      }
      if (entry->room_low > entry->room_high) {
        entry->room_low = entry->room_high;
      }
    }
  }
}

// AiPath::AdvanceCorners
void AdvanceCorners(Guest& g, AiPath* path, const u16_be* passed) {
  for (int32_t k = path->corner_count - 1; k >= 0; k--) {
    AiCorner* corner = &path->corners[k];
    corner->end = int16_t(uint16_t(corner->end) - uint16_t(*passed));
    corner->start = int16_t(uint16_t(corner->start) - uint16_t(*passed));
    if (corner->end > 0) {
      continue;
    }
    int32_t j = k;
    for (; j < path->corner_count - 1; j++) {
      renderer::Memcpy(g, AddressOf(&path->corners[j]), AddressOf(&path->corners[j + 1]),
                       uint32_t(sizeof(AiCorner)));  // memcpy
    }
    Scalar(g);
    ClearCorner(path->corners[j]);
    path->corner_count = int16_t(uint16_t(path->corner_count) - 1);
  }
}

// Shared by AvoidOnLeft and AvoidOnRight.
float AvoidEdge(const OtherOnPath* other_on_path, const AiOther* other, float across, float center, float clear) {
  float edge = center + clear;
  const bool beyond = clear > 0.0f ? across < edge : across > edge;
  if (beyond && other->gap < 0.0f) {
    edge = MulAdd(float(other_on_path->until + 1), edge - across, edge);
  }
  return edge;
}

// Capped at the path's largest step.
f32_be AvoidStep(const AiPath* path, const OtherOnPath* other_on_path, float edge, float across) {
  f32_be step = edge - across;
  const int32_t entries = other_on_path->entry;
  if (entries > 1) {
    step = step / float(entries - 1);
  }
  const float largest = path->largest_step;
  if (largest + step < 0.0f) {
    step = -largest;
  } else if (step - largest > 0.0f) {
    step = largest;
  }
  return step;
}

// AiPath::AvoidOnLeft
void AvoidOnLeft(AiPath* path, const OtherOnPath* other_on_path, const AiOther* other) {
  AiDriver* driver = path->driver;
  const uint32_t mode = path->mode;
  const float center = other_on_path->center * other->factor;
  float slide = 0.0f;
  const float across = driver->across;
  f32_be reach = across;
  if (mode != 1) {
    slide = driver->slip;
  }
  if (across < center) {
    const i32_be by_branch = mode != 1;
    AdjustForOther(driver, other, &by_branch);
  }
  float edge = AvoidEdge(other_on_path, other, across, center, 0.699999988f) + 0.300000012f;
  if (slide > 0.0f) {
    edge = MulAdd(slide, 0.200000003f, edge);
  }
  f32_be edge_be = edge;
  if (!(across < edge)) {
    float x = edge;
    for (int32_t i = 1; i < other_on_path->until; i++) {
      AiPathEntry* entry = Entry(path, i);
      x = x - entry->step;
      if (entry->room_low < x) {
        entry->room_low = x;
        if (x > entry->room_high) {
          entry->room_low = entry->room_high;
        }
      }
    }
    return;
  }
  f32_be step = AvoidStep(path, other_on_path, edge, across);
  for (int32_t i = 1; i < other_on_path->until; i++) {
    BlockLeft(Entry(path, i), &edge_be, &step, &reach);
  }
}

// AiPath::AvoidOnRight
void AvoidOnRight(AiPath* path, const OtherOnPath* other_on_path, const AiOther* other) {
  AiDriver* driver = path->driver;
  const float center = other_on_path->center * other->factor;
  const float across = driver->across;
  f32_be reach = across;
  if (across > center) {
    const i32_be mode = int32_t(path->mode);
    AdjustForOther(driver, other, &mode);
  }
  float edge = AvoidEdge(other_on_path, other, across, center, -0.699999988f);
  const float slide = driver->slip;
  edge = edge - 0.300000012f;
  if (slide < 0.0f) {
    edge = MulAdd(slide, 0.200000003f, edge);
  }
  f32_be edge_be = edge;
  if (!(across > edge)) {
    float x = edge;
    for (int32_t i = 1; i < other_on_path->until; i++) {
      AiPathEntry* entry = Entry(path, i);
      x = x - entry->step;
      if (entry->room_high > x) {
        entry->room_high = x;
        if (x < entry->room_low) {
          entry->room_high = entry->room_low;
        }
      }
    }
    return;
  }
  f32_be step = AvoidStep(path, other_on_path, edge, across);
  for (int32_t i = 1; i < other_on_path->until; i++) {
    BlockRight(Entry(path, i), &edge_be, &step, &reach);
  }
}

// AiPath::ChooseSideForOther
void ChooseSideForOther(AiPath* path, OtherOnPath* other_on_path, const AiOther* other) {
  const AiDriver* driver = path->driver;
  const float clear = other_on_path->reach + 0.200000003f;
  const int32_t ticks = other->ticks;
  const float ahead = driver->across + other_on_path->distance;
  float room_low = 0.0f;
  float room_high = 0.0f;
  if (ticks < path->count) {
    const AiPathEntry* entry = Entry(path, ticks);
    room_low = entry->room_low;
    room_high = entry->room_high;
  }
  const int32_t state = int16_t(uint16_t(other->state));
  const float at = other_on_path->across;
  const float side = ahead - at;
  enum { kLeft, kRight, kBySide } choice;
  if (state == 1) {
    const float wide = clear + 1.0f;
    if (!(at + wide > room_high)) {
      choice = !(side < 0.0f) ? kLeft : !(at - wide < room_low) ? kRight : kLeft;
    } else if (!(at - wide < room_low)) {
      choice = kRight;
    } else if (!(at + clear > room_high)) {
      choice = !(side < 0.0f) ? kLeft : !(at - clear < room_low) ? kRight : kLeft;
    } else {
      choice = !(at - clear < room_low) ? kRight : kBySide;
    }
  } else if (uint32_t(state - 2) <= 1) {
    choice = kBySide;
  } else {
    return;
  }
  if (choice == kBySide) {
    choice = !(side < 0.0f) ? kLeft : kRight;
  }
  if (choice == kLeft) {
    other_on_path->center = at + clear;
    AvoidOnLeft(path, other_on_path, other);
  } else {
    other_on_path->center = at - clear;
    AvoidOnRight(path, other_on_path, other);
  }
}

// AiPath::AvoidOthers
void AvoidOthers(Guest& g, AiPath* path) {
  const int32_t count = RacerCount(g);
  Scalar(g);
  OtherOnPath measured[16];
  for (int k = 0; k < 7; k++) {
    measured[k].across = 0.0f;
    measured[k].entry = 0;
    measured[k].distance = 0.0f;
    measured[k].until = 0;
    measured[k].reach = 0.0f;
    measured[k].center = 0.0f;
  }
  MeasureOthers(g, path, measured);
  for (int32_t k = 0; k < count; k++) {
    const int32_t index = path->driver->reactions[k];
    if (index < 0) {
      return;
    }
    const AiOther* other = &path->driver->others[index];
    OtherOnPath* m = &measured[k];
    const uint16_t reaction = other->reaction;
    if (reaction & 0x1) {
      ChooseSideForOther(path, m, other);
    } else if ((reaction & 0x6) != 0 && k == 0) {
      m->center = m->across;
      AvoidOnLeft(path, m, other);
      AvoidOnRight(path, m, other);
    }
  }
}

// AiPath::FindSideSection: a packed place; the car's own when none.
void FindSideSection(Guest& g, AiPath* path, u32_be* out, const Vector* point, const u32_be* masks) {
  const RoutePosition* position = &path->driver->vehicle->route_position;
  const Place start = route::ClampPlace(*PlaceOf(position));
  if (start.section < 0 || start.slice < 0) {
    return;
  }
  const int16_t slice = start.slice;
  uint32_t best = route::Pack(start);
  Place current = start;
  const route::Section* section = Route()->SectionAt(uint16_t(start.section));
  // Side links 6 to 9.
  const route::Section* origin = Route()->SectionAt(uint16_t(start.section));
  for (int k = 0; k < 4; k++) {
    const Place* link = &origin->links[route::Section::kLeft + k];
    const int16_t number = link->section;
    if (number < 0) {
      continue;
    }
    const route::Section* other = Route()->SectionAt(uint16_t(number));
    if (CompareBranches(path, section, other, &current.section, &link->section, masks) <= 0) {
      continue;
    }
    Place place;
    place.section = number;
    place.slice = slice;
    route::Normalize(Route(), &place, masks);
    if (!route::OnSlice(g, Route(), point, &place, nullptr)) {
      Scalar(g);
      continue;
    }
    Scalar(g);
    current = route::ClampPlace(place);
    best = route::Pack(current);
    section = other;
  }
  *out = best;
}

// AiPath::SetRanges
void SetRanges(AiPath* path, const i32_be* end) {
  AiDriver* driver = path->driver;
  f32_be shift = driver->slip * 0.200000003f;
  const f32_be width = driver->half_width + 0.600000024f;
  if (path->mode == 1) {
    shift = 0.0f;
  } else {
    const float s = shift;
    if (s < -1.0f) {
      shift = -1.0f;
    } else if (s > 1.0f) {
      shift = 1.0f;
    }
  }
  for (int32_t i = 1; i < *end; i++) {
    WidenEntry(Entry(path, i), &width, &shift);
  }
  for (int32_t c = 0; c < path->corner_count; c++) {
    KeepToCornerSide(path, &path->corners[c], end, &driver->diagonal, &shift);
  }
}

float LimitStep(const AiPath* path, float offset, float base) {
  float change = offset - base;
  const float largest = path->largest_step;
  if (largest + change < 0.0f) {
    change = -largest;
  } else if (change - largest > 0.0f) {
    change = largest;
  }
  return change + base;
}

// AiPath::FollowTargets
void FollowTargets(AiPath* path) {
  AiPathEntry* before = EntryIfAny(path, 0);
  i32_be k = 1;
  const i32_be from = 1;
  for (; k < path->plan_count; k = k + 1) {
    AiPathEntry* entry = EntryIfAny(path, k);
    const float target = before->target;
    const float base = entry->step + before->offset;
    entry->offset = target;
    if (target < entry->room_low) {
      entry->offset = entry->room_low;
    } else if (target > entry->room_high) {
      entry->offset = entry->room_high;
    }
    entry->offset = LimitStep(path, entry->offset, base);
    ClampOffset(path, entry, &k, &from);
    before = entry;
  }
}

// AiPath::ContinueLine
void ContinueLine(AiPath* path, const AiPathEntry* before, i32_be* k, const i32_be* from) {
  while (*k < path->plan_count) {
    AiPathEntry* entry = EntryIfAny(path, *k);
    const float base = entry->step + before->offset;
    entry->offset = base;
    float limit;
    bool held = true;
    if (base < entry->room_low) {
      limit = entry->room_low;
    } else if (base > entry->room_high) {
      limit = entry->room_high;
    } else {
      held = false;
      limit = 0.0f;
    }
    if (held) {
      entry->offset = limit;
      entry->offset = LimitStep(path, limit, base);
    }
    ClampOffset(path, entry, k, from);
    *k = *k + 1;
    before = entry;
  }
}

void FitEntry(AiPath* path, AiPathEntry* entry, float base, i32_be* k, const i32_be* from) {
  const float offset = entry->offset;
  if (offset < entry->room_low) {
    entry->offset = entry->room_low;
  } else if (offset > entry->room_high) {
    entry->offset = entry->room_high;
  }
  entry->offset = LimitStep(path, entry->offset, base);
  ClampOffset(path, entry, k, from);
}

// AiPath::ApproachCorner: true when the plan ended first.
bool ApproachCorner(AiPath* path, const AiCorner* corner, i32_be* k, ptr<AiPathEntry>* before) {
  int32_t end = corner->start + 1;
  bool reached = false;
  const int32_t first = *k;
  if (!(end > first)) {
    return false;
  }
  const AiPathEntry* at = EntryIfAny(path, end);
  const i32_be from = first;
  const float target = at != nullptr ? float(at->target) : float(corner->table->offset);
  const float toward = MulSub(target, 0.800000011f, (*before)->offset);
  const float half = path->largest_step * 0.5f;
  float step = toward / float(end - first);
  if (half + step < 0.0f) {
    step = -half;
  } else if (step - half > 0.0f) {
    step = half;
  }
  if (!(end < path->plan_count)) {
    end = path->plan_count;
    reached = true;
  }
  if (!(first < end)) {
    return reached;
  }
  do {
    AiPathEntry* entry = EntryIfAny(path, *k);
    const float base = (*before)->offset + entry->step;
    entry->offset = base + step;
    FitEntry(path, entry, base, k, &from);
    *before = entry;
    *k = *k + 1;
  } while (*k < end);
  return reached;
}

float RunShare(AiPath* path, const i32_be* k, const ptr<AiPathEntry>* before, int32_t* end, bool* reached,
               float scale) {
  const AiPathEntry* last = *before;
  float behind = last->target - last->offset;
  if (scale != 1.0f) {
    behind = behind * scale;
  }
  const float share = behind / float(*end - *k);
  if (!(*end < path->plan_count)) {
    *end = path->plan_count;
    *reached = true;
  }
  return share;
}

// AiPath::CornerToEntry
bool CornerToEntry(AiPath* path, const AiCorner* corner, i32_be* k, ptr<AiPathEntry>* before) {
  int32_t end = corner->data->turn_in + corner->start;
  bool reached = false;
  if (!(end > *k)) {
    return false;
  }
  const i32_be from = *k;
  const float share = RunShare(path, k, before, &end, &reached, 1.0f);
  if (!(*k < end)) {
    return reached;
  }
  do {
    AiPathEntry* entry = EntryIfAny(path, *k);
    const AiPathEntry* last = *before;
    const float target = entry->target;
    const float direction = corner->direction;
    const float inside = direction * target;
    float base = target + last->offset - last->target;
    if (direction * base < inside) {
      entry->offset = share + base;
    } else {
      base = entry->step + last->offset;
      entry->offset = base * direction < inside ? target : base;
    }
    FitEntry(path, entry, base, k, &from);
    *before = entry;
    *k = *k + 1;
  } while (*k < end);
  return reached;
}

// AiPath::CornerToApex
bool CornerToApex(AiPath* path, const AiCorner* corner, i32_be* k, ptr<AiPathEntry>* before) {
  int32_t end = corner->data->apex + corner->start;
  bool reached = false;
  if (!(end > *k)) {
    return false;
  }
  const i32_be from = *k;
  const float share = RunShare(path, k, before, &end, &reached, 1.0f);
  if (!(*k < end)) {
    return reached;
  }
  do {
    AiPathEntry* entry = EntryIfAny(path, *k);
    const AiPathEntry* last = *before;
    const float target = entry->target;
    const float base = last->offset + target - last->target;
    const float eased = share + base;
    entry->offset = eased;
    const float direction = corner->direction;
    if (direction * eased < direction * target) {
      entry->offset = target;
    }
    FitEntry(path, entry, base, k, &from);
    *before = entry;
    *k = *k + 1;
  } while (*k < end);
  return reached;
}

// AiPath::CornerToExit
bool CornerToExit(AiPath* path, const AiCorner* corner, i32_be* k, ptr<AiPathEntry>* before) {
  int32_t end = corner->data->exit + corner->start;
  bool reached = false;
  if (!(end > *k)) {
    return false;
  }
  const i32_be from = *k;
  const float share = RunShare(path, k, before, &end, &reached, 0.800000011f);
  if (!(*k < end)) {
    return reached;
  }
  do {
    AiPathEntry* entry = EntryIfAny(path, *k);
    const AiPathEntry* last = *before;
    const float target = entry->target;
    const float base = MulAdd(target - last->target, 0.800000011f, last->offset);
    entry->offset = base;
    const float direction = corner->direction;
    if (direction * base < direction * target) {
      entry->offset = share + base;
    }
    FitEntry(path, entry, base, k, &from);
    *before = entry;
    *k = *k + 1;
  } while (*k < end);
  return reached;
}

// AiPath::PlanCorners
void PlanCorners(AiPath* path, AiPathEntry* first, i32_be* k, i32_be* from) {
  ptr<AiPathEntry> before = first;
  for (int32_t c = 0; c < path->corner_count; c++) {
    AiCorner* corner = &path->corners[c];
    if (corner->data.address == 0 || corner->table.address == 0) {
      continue;
    }
    const int32_t start = corner->start;
    if (start >= 1 && *k > start) {
      *k = start;
      before = EntryIfAny(path, start - 1);
    }
    if (*k < *from) {
      const int32_t f = *from;
      *k = f;
      before = EntryIfAny(path, f - 1);
    }
    if (ApproachCorner(path, corner, k, &before) || CornerToEntry(path, corner, k, &before) ||
        CornerToApex(path, corner, k, &before) || CornerToExit(path, corner, k, &before)) {
      return;
    }
    *from = corner->data->exit + corner->start;
  }
  *from = int32_t(*k);
  ContinueLine(path, before, k, from);
}

// AiPath::PlanLine
void PlanLine(AiPath* path) {
  AiPathEntry* first = EntryIfAny(path, 0);
  i32_be from = 1;
  i32_be k = 1;
  if (path->corner_count > 0) {
    PlanCorners(path, first, &k, &from);
  } else {
    ContinueLine(path, first, &k, &from);
  }
}

// AiPath::BranchMasks: 0 for a car with bit 0x4 but none of the three ids.
uint32_t BranchMasks(const AiPath* path) {
  const AiDriver* driver = path->driver;
  const ItemRecord* profile = driver->profile;
  const Vehicle* vehicle = driver->vehicle;
  if (path->branch_kinds[0] != -1) {
    return kBranchMaskLists + (uint32_t(int32_t(path->branch_kinds[0])) << 4);
  }
  if (path->branch_kinds[1] != -1) {
    return kBranchMaskLists + (uint32_t(int32_t(path->branch_kinds[1])) << 4);
  }
  if (profile != nullptr) {
    return BranchMasksFor(profile->location);
  }
  if (vehicle != nullptr && (VehicleBits(vehicle) & kPlayerCar) == 0) {
    if ((VehicleBits(vehicle) & 0x4) == 0) {
      return kBranchMaskLists;
    }
    const Car* car = vehicle->car;
    if (car == nullptr) {
      return 0;
    }
    const int32_t id = int32_t(car->car_id);
    return id == 66 || id == 67 || id == 70 ? kBranchMaskLists + 128 : 0;
  }
  if (!RaceAllowsSides()) {
    return kBranchMaskLists;
  }
  const uint32_t course = uint32_t(At<RaceData>(*At<u32_be>(kRaceDataPointer))->course);
  switch (course) {
    case 2:
    case 3:
      return kBranchMaskLists + 16;
    case 4:
      return kBranchMaskLists + 32;
    case 5:
      return kBranchMaskLists + 48;
    default:
      return kBranchMaskLists;
  }
}

// AiPath::KeepBranch: whether it keeps to `b` rather than `a`.
bool KeepBranch(Guest& g, const AiPath* path, const Place* a, const Place* b, const Vector* point) {
  const u32_be* masks = At<u32_be>(BranchMasks(path));
  const route::Section* first = Route()->SectionAt(uint16_t(a->section));
  const route::Section* second = Route()->SectionAt(uint16_t(b->section));
  const int32_t order = CompareBranches(path, first, second, &a->section, &b->section, masks);
  if (order != 0) {
    return order < 0;
  }
  const bool on = route::LocateAt(g, Route(), point, b) != 0;
  Scalar(g);
  return on;
}

// AiPath::FollowLeaderBranch: within 50 meters of a player's car.
void FollowLeaderBranch(Guest& g, AiPath* path) {
  int32_t kind = -1;
  const AiDriver* driver = path->driver;
  const uint32_t flags = CourseFlags();
  const ItemRecord* profile = driver->profile;
  if ((driver->flags & kRacing) != 0 && (flags & kBranchFlags) != 0 && profile != nullptr) {
    const int32_t profile_kind = profile->race_kind;
    if (!(profile_kind >= 4 && profile_kind <= 5) && !(driver->player_gap > -50.0f)) {
      const int32_t count = RacerCount(g);
      uint32_t player = 0;
      for (int32_t i = 0; i < count; i++) {
        const int32_t index = RacerIndex(RacerAt(i));
        if (index < 0) {
          continue;
        }
        const uint32_t vehicle = AddressOf(game::VehicleGet(index));
        if (vehicle != 0 && (VehicleBits(At<Vehicle>(vehicle)) & kPlayerCar) != 0) {
          player = vehicle;
          break;
        }
      }
      Scalar(g);
      if (player != 0) {
        const RoutePosition* position = &At<Vehicle>(player)->route_position;
        if (int16_t(uint16_t(position->section)) >= 0) {
          kind = BranchKindOf(flags, Route()->SectionAt(position->section)->branch);
        }
      }
    }
  }
  if (path->branch_kinds[1] != kind) {
    path->branch_kinds[1] = kind;
    ResetPath(path);
  }
}

void JoinCornerPair(Guest& g, AiPath* path, AiCorner* a, AiCorner* b);

// AiPath::AddCornersAt: adds at most one corner.
void AddCornersAt(Guest& g, AiPath* path, const AiPathEntry* entry) {
  const Slice* slice = entry->slice;
  const int32_t listed = slice->corner_count;
  const u16_be* list = slice->corners;
  if (listed <= 0) {
    return;
  }
  const int32_t corners = path->corner_count;
  if (corners > 0 && path->corners[corners - 1].end > path->count) {
    return;
  }
  const route::File* file = Route()->file;
  for (int32_t j = 0; j < listed; j++, list += 2) {
    bool taken = false;
    for (int32_t c = 0; corners > 0 && c < path->corner_count; c++) {
      if (int32_t(uint16_t(list[0])) == int32_t(int16_t(uint16_t(path->corners[c].number)))) {
        taken = true;
        break;
      }
    }
    if (taken) {
      continue;
    }
    const RouteCorner* data = *guest::Element<ptr<RouteCorner>>(file->corners, uint16_t(list[0]));
    if (data == nullptr || !(data->exit > int32_t(uint16_t(list[1])))) {
      continue;
    }
    if (!SharesSections(path, data)) {
      continue;
    }
    if (corners >= 8) {
      return;
    }
    AiCorner* corner = &path->corners[corners];
    InitCorner(corner, data, list, uint16_t(path->count));
    if (path->corner_count > 0) {
      JoinCornerPair(g, path, corner, &path->corners[path->corner_count - 1]);
    }
    path->corner_count = int16_t(uint16_t(path->corner_count) + 1);
    return;
  }
}

// AiPath::JoinCornerPair
void JoinCornerPair(Guest& g, AiPath* path, AiCorner* a, AiCorner* b) {
  const RouteCorner* second = b->data;
  if (second == nullptr || b->table.address == 0 || a->data.address == 0 || a->table.address == 0) {
    return;
  }
  const int32_t gap = a->start - b->start - second->entry_count;
  if (gap < 0) {
    if (a->direction != b->direction) {
      i32_be at = gap;
      JoinCorners(a, b, &at);
      return;
    }
    if (second->points[2].radius < 100.0f) {
      JoinCornersByExit(a, b, -gap);
    } else {
      JoinCornersByEntry(a, b, -gap);
    }
    return;
  }
  if (SliceLength() * float(gap) > 100.0f) {
    return;
  }
  const i32_be at = gap;
  JoinCornersShort(a, b, &at);
}

// AiPath::DropOffRouteCorners
void DropOffRouteCorners(AiPath* path) {
  int32_t kept = 0;
  for (int32_t i = 0; i < path->corner_count; i++) {
    const RouteCorner* data = path->corners[i].data;
    if (data != nullptr && SharesSections(path, data)) {
      kept = i + 1;
      continue;
    }
    if (kept > 1) {
      AiCorner* last = &path->corners[kept - 1];
      if (last->joins_out == 1) {
        last->joins_out = 0;
        if (last->position > last->data->apex) {
          last->position = int16_t(uint16_t(last->data->apex));
        }
        last->join_out_slope = 0.0f;
      }
    }
    for (int32_t j = kept; j < path->corner_count; j++) {
      ClearCorner(path->corners[j]);
    }
    path->corner_count = int16_t(kept);
    return;
  }
}

// AiPath::LeftEntry: backing out of the entry drops the whole path.
bool LeftEntry(Guest& g, AiPath* path, const Vector* point, AiPathEntry* entry) {
  AiDriver* driver = path->driver;
  Place* place = &driver->place;
  if (uint16_t(entry->place.section) == uint16_t(place->section) &&
      uint16_t(entry->place.slice) == uint16_t(place->slice)) {
    const int32_t lane = entry->lane;
    if (lane < 0 || lane == driver->lane) {
      return false;
    }
  }
  const Slice* slice = entry->slice;
  const float dz = point->z - slice->center.z;
  const float dx = point->x - slice->center.x;
  const float length = SliceLength();
  const float along = MulAdd(slice->forward_x, dx, slice->forward_z * dz);
  if (along > length) {
    return true;
  }
  if (along < -length) {
    path->count = 0;
    return true;
  }
  const float half = slice->width * 0.5f;
  const f32_be across = MulAdd(slice->side_x, dx, slice->side_z * dz);
  if (across > half || across < -half) {
    if (across > slice->right_margin + half) {
      return true;
    }
    if (across < -half - slice->left_margin) {
      return true;
    }
    if (!KeepBranch(g, path, &entry->place, place, point)) {
      return true;
    }
    if (!WithinRoadAt(path, &across)) {
      return true;
    }
  }
  int32_t lane = 0;
  if (entry->lane >= 0) {
    lane = int16_t(route::LaneAt(g, Route(), point, &entry->place));
    Scalar(g);
    if (entry->lane != lane) {
      return true;
    }
  }
  place->section = entry->place.section;
  place->slice = entry->place.slice;
  driver->lane = int16_t(lane);
  return false;
}

void ClearEntry(AiPathEntry* entry) {
  entry->point = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  entry->place.section = -1;
  entry->place.slice = -1;
  entry->lane = -1;
  entry->slice.address = 0;
  entry->offset = 0.0f;
  entry->step = 0.0f;
  entry->low = 0.0f;
  entry->high = 0.0f;
  entry->room_low = 0.0f;
  entry->room_high = 0.0f;
  entry->target = 0.0f;
}

void LineThroughPoint(AiPathEntry* entry, const Vector* point) {
  const Slice* slice = entry->slice;
  const float dx = point->x - slice->center.x;
  const float dz = point->z - slice->center.z;
  const float offset = MulAdd(dz, slice->side_z, dx * slice->side_x);
  entry->offset = offset;
  entry->point.x = MulAdd(slice->side_x, offset, slice->center.x);
  entry->point.y = slice->center.y;
  entry->point.z = MulAdd(slice->side_z, offset, slice->center.z);
}

// AiPath::DropPassed: six at most, else the path starts over.
void DropPassed(Guest& g, AiPath* path, const Vector* point) {
  if (uint16_t(path->first) >= 32768 || path->count <= 0) {
    return;
  }
  const uint16_t before = uint16_t(path->count);
  if (!LeftEntry(g, path, point, &path->entries[path->first])) {
    return;
  }
  int left = 5;
  do {
    ClearEntry(&path->entries[path->first]);
    path->count = int16_t(uint16_t(path->count) - 1);
    if (path->count <= 0 || --left < 0) {
      ResetPath(path);
      return;
    }
    path->first = int16_t((path->first + 1) % kAiPathEntries);
  } while (LeftEntry(g, path, point, &path->entries[path->first]));
  if (path->count <= 0) {
    return;
  }
  AiPathEntry* first = &path->entries[path->first];
  const u16_be passed = uint16_t(before - uint16_t(path->count));
  AdvanceCorners(g, path, &passed);
  DropPassedSections(path);
  LineThroughPoint(first, point);
}

void RoomOfSlice(AiPathEntry* entry) {
  const Slice* slice = entry->slice;
  entry->low = slice->low;
  entry->high = slice->high;
  entry->room_high = entry->high;
  entry->room_low = entry->low;
}

void AddSection(AiPath* path, uint16_t section) {
  path->sections[path->section_count] = int16_t(section);
  path->section_count = int16_t(uint16_t(path->section_count) + 1);
  DropOffRouteCorners(path);
}

// AiPath::Extend: up to 200 meters, ten entries a tick.
void Extend(Guest& g, AiPath* path, const Vector* point) {
  const float length = SliceLength();
  const float most_slices = 200.0f / length;
  f32_be step = length * 0.00999999978f;
  const f32_be most_step = length * 0.100000001f;
  int32_t limit = TruncateToInt32(most_slices);
  if (!(limit < kAiPathEntries)) {
    limit = kAiPathEntries;
  }
  const int32_t count = path->count;
  if (!(count + 10 > limit)) {
    limit = count + 10;
  }
  // Called by address: place and lane live in a guest frame.
  guest::StackFrame frame(g.ctx, 208);
  i16_be* lane = At<i16_be>(frame.Local(80));
  Place* place = At<Place>(frame.Local(84));
  *lane = 0;
  *At<u32_be>(frame.Local(84)) = 0u;
  const uint32_t masks = BranchMasks(path);
  AiPathEntry* before = nullptr;
  if (count > 0) {
    before = EntryIfAny(path, count - 1);
    place->section = before->place.section;
    place->slice = int16_t(uint16_t(before->place.slice) + 1);
    *lane = int16_t(int32_t(before->lane));
  } else {
    FindSideSection(g, path, At<u32_be>(frame.Local(84)), point, At<u32_be>(masks));
    *lane = path->mode == 1 ? int16_t(path->driver->lane) : int16_t(-1);
  }
  while (path->count < limit) {
    AiPathEntry* entry = Entry(path, path->count);
    ClearEntry(entry);
    const uint32_t moved = g.CallAddress(path->normalizer, path, entry, frame.Local(84), frame.Local(80), masks);
    Scalar(g);
    if (moved != 1) {
      break;
    }
    place->section = entry->place.section;
    place->slice = int16_t(uint16_t(entry->place.slice) + 1);
    if (before != nullptr) {
      if (uint16_t(before->place.section) == uint16_t(entry->place.section)) {
        entry->step = 0.0f;
      } else {
        const Slice* slice = entry->slice;
        const Slice* last = before->slice;
        entry->step = MulAdd(last->center.z - slice->center.z, slice->side_z,
                             (last->center.x - slice->center.x) * slice->side_x);
        AddSection(path, uint16_t(entry->place.section));
      }
      RoomOfSlice(entry);
      NarrowToOther(entry, before, &step, &entry->step);
      NarrowBehind(path, entry, before, &step, &most_step);
    } else if (uint16_t(path->count) == 0) {
      const uint16_t section = uint16_t(entry->place.section);
      RoomOfSlice(entry);
      LineThroughPoint(entry, point);
      AddSection(path, section);
    }
    AddCornersAt(g, path, entry);
    before = entry;
    path->count = int16_t(uint16_t(path->count) + 1);
  }
  if (path->mode != 1) {
    ApplyCornerLines(path);
  }
  AiDriver* driver = path->driver;
  if (driver == nullptr) {
    return;
  }
  uint32_t in_corner = 0;
  for (int32_t c = 0; c < path->corner_count; c++) {
    const AiCorner& corner = path->corners[c];
    const RouteCorner* data = corner.data;
    if (data == nullptr) {
      continue;
    }
    const int32_t look = path->look_ahead;
    if (look >= data->begin + corner.start && look <= data->exit + corner.start) {
      in_corner = 1;
      break;
    }
  }
  driver->in_corner = in_corner;
}

// AiPath::Update: plans to the look-ahead plus 20 meters.
void UpdatePath(Guest& g, AiPath* path) {
  AiDriver* driver = path->driver;
  i32_be end = 0;
  const route::File* file = Route()->file;
  const Vector* point = &driver->point;
  if (uint16_t(driver->lane) >= 32768) {
    return;
  }
  FollowLeaderBranch(g, path);
  DropPassed(g, path, point);
  Extend(g, path, point);
  const int16_t count = path->count;
  const uint16_t beyond = uint16_t(TruncateToInt32(-20.0f / file->slice_length));
  const uint16_t plan = uint16_t(uint16_t(path->look_ahead) - beyond + 1);
  path->plan_count = int16_t(plan);
  if (int16_t(plan) > count) {
    path->plan_count = count;
  }
  if (count <= 1 || (path->driver->flags & 1) != 0) {
    return;
  }
  path->largest_step = Route()->file->slice_length / (path->driver->speed + 20.0f) * 12.0f;
  end = path->plan_count * 4;
  if (end > count) {
    end = count;
  }
  SetRanges(path, &end);
  ReactToOthers(g, path->driver, &end);
  const AiDriver* now = path->driver;
  const int32_t first = now->reactions[0];
  const int32_t ticks = first >= 0 ? int32_t(now->others[first].ticks) : -1;
  if (ticks >= 0) {
    AvoidOthers(g, path);
  }
  if (path->mode == 1) {
    FollowTargets(path);
  } else {
    PlanLine(path);
  }
  RefreshPoints(path);
}

// --- The target speed ---------------------------------------------------------------

// AiDriver::SpeedOverDistance
float SpeedOverDistance(const AiDriver* driver, const float* distance) {
  const float speed = driver->speed;
  const float factor = speed > 100.0f ? 100.0f / speed : 1.0f;
  return *distance * factor * driver->unknown_136;
}

// AiDriver::CornerFactor
float CornerFactor(const AiDriver* driver, const f32_be* radius, const f32_be* width) {
  float factor = 30.0f;
  const float r = *radius;
  if (r > 10.0f) {
    const float grow = Sqrt(r - 10.0f) * driver->unknown_140 * driver->unknown_132;
    factor = MulAdd(grow, 10.0f, 30.0f);
  }
  const float w = *width;
  if (w < driver->diagonal) {
    factor = NegMulSub(driver->diagonal - w, 10.0f, factor);
  }
  if (factor < 30.0f) {
    factor = 30.0f;
  }
  return factor;
}

// AiDriver::LimitSpeed
void LimitSpeed(AiDriver* driver, const f32_be* scale, const f32_be* radius, const f32_be* width,
                const i32_be* slices) {
  const float factor = CornerFactor(driver, radius, width);
  float speed = *scale * factor;
  const int32_t count = *slices;
  if (count > 0) {
    const float distance = SliceLength() * float(count);
    speed = SpeedOverDistance(driver, &distance) + speed;
  }
  if (driver->target_speed > speed) {
    driver->target_speed = speed;
  }
}

// AiDriver::LimitSpeedBlend
void LimitSpeedBlend(AiDriver* driver, const f32_be* scale, const RouteCornerPoint* point,
                     const f32_be* blend_radius, const f32_be* fraction, const i32_be* slices) {
  const float radius = point->radius;
  const float blend = *blend_radius;
  f32_be eased;
  const f32_be* used = &point->radius;
  if (!(radius < blend)) {
    eased = MulAdd(1.0f - *fraction, radius, *fraction * blend);
    used = &eased;
  }
  LimitSpeed(driver, scale, used, &point->width, slices);
}

// AiDriver::LimitByCurve
void LimitByCurve(const AiDriver* driver, const AiCorner* corner, f32_be* fraction,
                  const i32_be* index, const AiPathEntry* entry) {
  const int32_t i = *index;
  if (i < 0) {
    return;
  }
  const RouteCorner* data = corner->data;
  if (i >= data->entry_count) {
    return;
  }
  if (entry == nullptr) {
    return;
  }
  const float line = corner->table[i].offset;
  const float off = driver->across - line;
  const float edge = off < 0.0f ? float(entry->low) : float(entry->high);
  const float room = edge - line;
  if (!(room * off > 0.0f)) {
    return;
  }
  const float f = off / room;
  if (!(f < 1.0f)) {
    *fraction = 1.0f;
  } else if (f > *fraction) {
    *fraction = f;
  }
}

// AiDriver::LimitForCorner
void LimitForCorner(AiDriver* driver, const f32_be* speed_scale, AiCorner* corner) {
  f32_be scale = *speed_scale;
  f32_be fraction = 0.0f;
  AiPath* path = &driver->path;
  const RouteCorner* data = corner->data;
  const int32_t start = corner->start;
  const int32_t count = path->count;
  const int32_t turn_in = data->turn_in + start;
  const int32_t apex = data->apex + start;
  i32_be slices = 1 - start;
  corner->across = 0.0f;
  if (turn_in >= 0 && turn_in < count) {
    const AiPathEntry* entry = Entry(path, turn_in);
    if (corner->direction < 0.0f) {
      corner->across = driver->across - entry->room_low;
    } else {
      corner->across = entry->room_high - driver->across;
    }
  }
  // AiPath::ClearCornerKind, inlined; it ignores the skill's corner value.
  corner->kind = 0;
  if (count > 1) {
    LimitByCurve(driver, corner, &fraction, &slices, Entry(path, 1));
    const int32_t look = path->look_ahead;
    const int32_t next = look + 1;
    if (count > next) {
      slices = look + 1 - start;
      LimitByCurve(driver, corner, &fraction, &slices, EntryIfAny(path, next));
    }
  }
  int32_t to_exit;
  if (apex >= 0) {
    if (turn_in > 0) {
      slices = start - path->look_ahead;
      LimitSpeedBlend(driver, &scale, &data->points[0], &data->blend_radius, &fraction, &slices);
    }
    if (turn_in < apex) {
      slices = turn_in - path->look_ahead;
      LimitSpeedBlend(driver, &scale, &data->points[1], &data->blend_radius, &fraction, &slices);
    }
    to_exit = apex - path->look_ahead;
  } else {
    if (data->exit + start < 0) {
      return;
    }
    to_exit = -apex;
  }
  slices = to_exit;
  LimitSpeedBlend(driver, &scale, &data->points[2], &data->blend_radius, &fraction, &slices);
}

void UpdateState(Guest& g, AiDriver* driver, f32_be* speed);

// AiDriver::UpdateTargetSpeed
void UpdateTargetSpeed(Guest& g, AiDriver* driver, const f32_be* scale) {
  float speed;
  if ((driver->flags & kRacing) == 0) {
    const uint32_t bits = VehicleBits(driver->vehicle);
    if (bits & 0x60000000) {
      speed = 70.0f;
    } else if (bits & 0x1C000000) {
      speed = 0.0f;
    } else {
      speed = 73.0f;
    }
  } else {
    speed = driver->cruise_speed;
  }
  driver->target_speed = speed;
  if (driver->state != 0) {
    UpdateState(g, driver, &driver->target_speed);
  }
  for (int32_t i = 0; i < driver->path.corner_count; i++) {
    LimitForCorner(driver, scale, &driver->path.corners[i]);
  }
}

// AiDriver::UpdateSpeed: 0.25% a skill point, -100 to 100.
void UpdateSpeed(Guest& g, AiDriver* driver) {
  const int32_t points = Clamp(driver->skill.values[3], -100, 100);
  const f32_be scale = MulAdd(float(int32_t(int16_t(points))), 0.00249999994f, 1.0f);
  UpdateTargetSpeed(g, driver, &scale);
}

// --- The states ------------------------------------------------------------------

// AiDriver::PickTarget: kept once picked.
void PickTarget(AiDriver* driver) {
  if (driver->target >= 0) {
    return;
  }
  driver->target = -1;
  float best = 0.0f;
  for (int32_t i = 0; i < kAiDriverCount; i++) {
    if (driver->index == i || (Bit(i) & RacerMask(driver)) == 0) {
      continue;
    }
    const float gap = driver->others[i].gap;
    const bool none = driver->target < 0;
    bool take;
    if (gap < 0.0f) {
      take = none || gap > best;
    } else {
      take = none || best < 0.0f || gap < best;
    }
    if (take) {
      driver->target = i;
      best = driver->others[i].gap;
    }
  }
}

// AiDriver::PickTargetBehind
void PickTargetBehind(AiDriver* driver) {
  driver->target = -1;
  float best = 0.0f;
  for (int32_t i = 0; i < kAiDriverCount; i++) {
    if (driver->index == i || (Bit(i) & RacerMask(driver)) == 0) {
      continue;
    }
    const float gap = driver->others[i].gap;
    if (!(gap < 0.0f)) {
      continue;
    }
    if (driver->target < 0 || gap > best) {
      driver->target = i;
      best = driver->others[i].gap;
    }
  }
}

// AiDriver::UpdateState2: following its target.
void UpdateState2(AiDriver* driver, f32_be* speed) {
  PickTarget(driver);
  const int32_t index = driver->target;
  if (index < 0) {
    return;
  }
  const AiOther& other = driver->others[index];
  float gap = other.gap;
  float limit;
  if (gap > 12.5f) {
    if (gap < 100.0f) {
      limit = AiDriverOf(index)->speed * 0.9f;
      if (limit > 60.0f) {
        limit = 60.0f;
      }
    } else {
      limit = 20.0f;
    }
  } else {
    if (!(gap < 0.0f)) {
      return;
    }
    const AiDriver* target = AiDriverOf(index);
    gap = other.gap;
    if (!(gap > -12.5f)) {
      const float raise = gap > -25.0f ? target->speed * 1.2f : 500.0f;
      if (raise > *speed) {
        *speed = raise;
      }
      return;
    }
    limit = target->speed;
    if (!(gap < -7.5f)) {
      if (!(limit < 60.0f)) {
        limit = limit * 0.9f;
      } else {
        limit = limit * 0.9f < 20.0f ? 0.0f : 20.0f;
      }
    }
  }
  if (limit < *speed) {
    *speed = limit;
  }
}

// AiDriver::UpdateState3: holding off its target.
void UpdateState3(AiDriver* driver, f32_be* speed) {
  float raise = *speed;
  PickTarget(driver);
  const int32_t index = driver->target;
  if (index < 0) {
    return;
  }
  const AiOther& other = driver->others[index];
  const float gap = other.gap;
  if (gap > 0.0f) {
    const AiDriver* target = AiDriverOf(index);
    const float now = other.gap;
    float limit;
    if (now < 2.5f) {
      limit = target->speed;
    } else if (now < 10.0f) {
      limit = target->speed * 0.9f;
    } else if (now < 100.0f) {
      limit = target->speed * 0.9f;
      if (!(limit < 60.0f)) {
        limit = 60.0f;
      }
    } else {
      limit = 20.0f;
    }
    if (limit < *speed) {
      *speed = limit;
    }
    return;
  }
  if (gap < -100.0f) {
    raise = 500.0f;
  } else if (gap < -2.5f) {
    raise = AiDriverOf(index)->speed * 1.2f;
  }
  if (raise > *speed) {
    *speed = raise;
  }
}

// AiDriver::UpdateState4: racing its target.
void UpdateState4(AiDriver* driver, f32_be* speed) {
  PickTarget(driver);
  const int32_t index = driver->target;
  if (index < 0) {
    return;
  }
  const float gap = driver->others[index].gap;
  if (gap < 0.0f) {
    if (gap < -50.0f) {
      return;
    }
    *speed = 20.0f;
  } else {
    if (gap > 50.0f) {
      return;
    }
    *speed = 500.0f;
  }
}

// AiDriver::UpdateState5: letting the nearest named racer behind pass.
void UpdateState5(AiDriver* driver, f32_be* speed) {
  PickTargetBehind(driver);
  const int32_t index = driver->target;
  if (index < 0) {
    return;
  }
  if (!(driver->others[index].gap > -30.0f)) {
    return;
  }
  const float limit = AiDriverOf(index)->speed * 0.7f;
  if (*speed > limit) {
    *speed = limit;
  }
}

// State 6's limit, behind a racer also in state 6.
void LimitBehindState6(AiDriver* driver, f32_be* speed) {
  constexpr float kOfOthers = 0.699999988f;  // [0x82002A18]
  PickTargetBehind(driver);
  const int32_t target = driver->target;
  if (target < 0) {
    return;
  }
  const AiDriver* other = AiDriverOf(target);
  if (other->state != 6) {
    return;
  }
  const AiOther* seen = guest::Element<AiOther>(AddressOf(driver->others), uint32_t(target));
  float limit = other->speed;
  const float room =
      NegMulSub(driver->half_width_car, 2.0f, -float(seen->gap)) - other->half_width_car;
  if (!(room < 0.0f)) {
    const float own_speed = driver->speed;
    const float scale = own_speed > 100.0f ? 100.0f / own_speed : 1.0f;
    limit = MulAdd(scale * driver->unknown_136, room, limit);
  }
  limit = limit * kOfOthers;
  if (*speed > limit) {
    *speed = limit;
  }
}

// AiDriver::UpdateState
void UpdateState(Guest& g, AiDriver* driver, f32_be* speed) {
  switch (int32_t(driver->state)) {
    case 2:
      UpdateState2(driver, speed);
      return;
    case 3:
      UpdateState3(driver, speed);
      return;
    case 4:
      UpdateState4(driver, speed);
      return;
    case 5:
      UpdateState5(driver, speed);
      return;
    case 6: {
      float limit = driver->speed - 10.0f;
      if (limit < 73.0f) {
        limit = 73.0f;
      }
      if (limit < driver->target_speed) {
        driver->target_speed = limit;
      }
      LimitBehindState6(driver, speed);
      return;
    }
    default:
      return;
  }
}

// AiDriver::IsSettled
bool IsSettled(AiDriver* driver) {
  if (driver->state == 0) {
    return true;
  }
  driver->target = -1;
  PickTarget(driver);
  const int32_t index = driver->target;
  if (index < 0) {
    return true;
  }
  const float gap = driver->others[index].gap;
  float limit;
  if (driver->state == 2) {
    limit = 20.0f;
  } else if (driver->state == 3) {
    limit = 1.5f;
  } else {
    return true;
  }
  if (gap > limit) {
    return false;
  }
  return !(gap < -limit);
}

// --- Pedals --------------------------------------------------------------------------

// AiDriver::ThrottleForSpeed
void ThrottleForSpeed(AiDriver* driver) {
  if (!(driver->speed > 20.0f)) {
    return;
  }
  const float over = driver->speed - driver->target_speed;
  if (over > 10.0f) {
    driver->throttle_request = 0.0f;
    driver->brake_request = 1.29999995f;
  } else if (over > 0.0f) {
    driver->throttle_request = 0.0f;
    driver->brake_request = 0.0f;
  } else if (over > -5.0f) {
    const float most = -over * 0.2f;
    if (most < driver->throttle_request) {
      driver->throttle_request = most;
    }
    driver->brake_request = 0.0f;
  }
  if (driver->speed > driver->speed_limit) {
    driver->throttle_request = 0.0f;
  }
  if (driver->flags & kRacing) {
    return;
  }
  const float angle = driver->target_angle;
  if (angle > kHalfPi || angle < -kHalfPi) {
    driver->throttle_request = 0.0f;
  }
}

void EaseThrottle(AiDriver* driver, float amount) {
  const float throttle = driver->throttle_request;
  if (throttle < amount) {
    driver->throttle_request = 0.0f;
  } else {
    driver->throttle_request = throttle - amount;
  }
}

// AiDriver::EaseThrottleForSteer
void EaseThrottleForSteer(AiDriver* driver) {
  const float amount = Magnitude(driver->slip) * 0.100000001f;
  if (!(amount > 0.0f)) {
    return;
  }
  EaseThrottle(driver, amount);
}

// AiDriver::EaseThrottleForSlide
void EaseThrottleForSlide(const AiDriver* driver_const, const i32_be* steering) {
  AiDriver* driver = const_cast<AiDriver*>(driver_const);
  const float speed = driver->speed;
  if (speed < 20.0f) {
    return;
  }
  const Vehicle* vehicle = driver->vehicle;
  const uint32_t drive = vehicle != nullptr ? uint32_t(vehicle->car_data.drive_type) : 3;
  float rate = 6.98131704f;
  if (drive < 1) {
    rate = 5.23598766f;
  } else if (drive == 1) {
    rate = 10.4719753f;
  }
  const float grip = driver->unknown_140 * driver->unknown_132;
  float amount = MulSub(std::fabs(driver->target_heading), speed, grip * rate);
  if (!(amount > 0.0f)) {
    return;
  }
  amount = amount * (*steering != 0 ? 0.200000003f : 0.0500000007f);
  if (!(amount > 0.0f)) {
    return;
  }
  EaseThrottle(driver, amount);
}

void EasePedal(f32_be* pedal, float request) {
  float delta = request - *pedal;
  if (delta > 0.200000003f) {
    delta = 0.200000003f;
  }
  const float now = *pedal + delta;
  *pedal = now;
  if (now < 0.0f) {
    *pedal = 0.0f;
  } else if (now > 1.0f) {
    *pedal = 1.0f;
  }
}

bool CapBrake(AiDriver* driver, float limit) {
  float brake = driver->brake_request;
  if (!(limit < brake)) {
    driver->brake_request = 0.0f;
    return false;
  }
  if (brake < 0.0f) {
    brake = 0.0f;
  } else if (brake > 1.0f - limit) {
    brake = 1.0f - limit;
  }
  driver->brake_request = brake;
  return true;
}

// AiDriver::UpdatePedals
void UpdatePedals(AiDriver* driver) {
  const bool kind2 = PathHasKind2(&driver->path);
  ThrottleForSpeed(driver);
  i32_be steering = 0;
  if (!kind2) {
    const float yaw = std::fabs(driver->yaw_rate);
    if (yaw > 0.0f) {
      EaseThrottle(driver, yaw);
    }
    EaseThrottleForSteer(driver);
    steering = 1;
  }
  EaseThrottleForSlide(driver, &steering);
  const float brake = driver->brake_request;
  if (brake > 0.0f) {
    driver->throttle_request = 0.0f;
    driver->brake_request = brake > 0.300000012f ? brake - 0.300000012f : 0.0f;
  }
  if (CapBrake(driver, Magnitude(driver->slip * 0.25f))) {
    CapBrake(driver, Magnitude(driver->steering * 2.0f));
  }
  EasePedal(&driver->throttle, driver->throttle_request);
  EasePedal(&driver->brake, driver->brake_request);
}

// AiDriver::LimitThrottle
void LimitThrottle(AiDriver* driver) {
  const float cap = float(int32_t(int16_t(Clamp(driver->skill.values[1], 0, 100)))) * 0.00999999978f;
  const float throttle = driver->throttle;
  if (throttle < 0.0f) {
    driver->throttle = 0.0f;
  } else if (throttle > cap) {
    driver->throttle = cap;
  }
  const Vehicle* vehicle = driver->vehicle;
  const float limit = vehicle->car_data.rev_limit_normalized;
  const float rpm = vehicle->dynamics.rpm;
  if (rpm < limit * 0.949999988f) {
    return;
  }
  if (rpm > limit * 1.00999999f) {
    driver->throttle = 0.0f;
    return;
  }
  const float now = driver->throttle;
  const float most = rpm > limit * 0.980000019f ? 0.300000012f : 0.5f;
  if (now < 0.0f) {
    driver->throttle = 0.0f;
    return;
  }
  if (now > most) {
    driver->throttle = most;
  }
}

// --- Steering ---------------------------------------------------------------------

void AccumulateSteer(AiDriver* driver);

void SteerIntoCorner(Guest& g, AiDriver* driver, AiCorner* corner);
void SteerThroughCorner(AiDriver* driver, AiCorner* corner);

// AiDriver::UpdateSteerInput: by the first corner with a kind.
void UpdateSteerInput(Guest& g, AiDriver* driver) {
  AiPath* path = &driver->path;
  for (int32_t i = 0; i < path->corner_count; i++) {
    AiCorner* corner = &path->corners[i];
    if (corner->data.address == 0) {
      continue;
    }
    switch (int32_t(corner->kind)) {
      case 1:
        AccumulateSteer(driver);
        return;
      case 2:
        SteerIntoCorner(g, driver, corner);
        return;
      case 3:
        SteerThroughCorner(driver, corner);
        return;
      default:
        break;
    }
  }
  AccumulateSteer(driver);
}

// AiDriver::AccumulateSteer
void AccumulateSteer(AiDriver* driver) {
  const float angle = driver->target_angle;
  const float toward = driver->target_heading + angle;
  const float slip = driver->slip;
  const float against = angle * slip;
  const float request = toward + driver->steer_request;
  driver->steer_request = request;
  if (!(against < 0.0f)) {
    return;
  }
  float extra = Magnitude(slip * 0.200000003f);
  const float speed = driver->speed;
  if (speed < 200.0f) {
    extra = speed * 0.00499999989f * extra;
  }
  extra = extra - 1.0f;
  if (!(extra > 0.0f)) {
    return;
  }
  driver->steer_request = extra < 3.0f ? MulAdd(angle, extra, request) : MulAdd(angle, 3.0f, request);
}

// Room on the corner's outside at the path's second entry.
bool RoomOutside(AiDriver* driver, const AiCorner* corner, float* room) {
  AiPath* path = &driver->path;
  if (path->count <= 1) {
    return false;
  }
  const AiPathEntry* next = Entry(path, 1);
  if (next->slice.address == 0) {
    return false;
  }
  if (corner->direction < 0.0f) {
    *room = driver->across - next->room_low;
  } else {
    *room = next->room_high - driver->across;
  }
  return true;
}

// AiDriver::SteerTowardApex: whether the driver steers into the corner.
bool SteerTowardApex(AiDriver* driver, const AiCorner* corner, f32_be* room) {
  constexpr float kHalf = 0.5f;  // [0x82001BDC]
  float outside;
  if (!RoomOutside(driver, corner, &outside)) {
    AccumulateSteer(driver);
    return false;
  }
  *room = outside;
  if (!(outside > driver->half_width)) {
    AccumulateSteer(driver);
    return false;
  }
  const float angle = driver->target_angle;
  if (!(corner->direction * angle > 0.0f)) {
    AccumulateSteer(driver);
    return true;
  }
  const float inward = angle * kHalf;
  const float request = driver->target_heading + driver->steer_request + inward;
  driver->steer_request = request;
  const float diagonal = driver->diagonal;
  if (diagonal > outside) {
    driver->steer_request = MulAdd(1.0f - outside / diagonal, inward, request);
  }
  return true;
}

// Corner kind 3.
void SteerThroughCorner(AiDriver* driver, AiCorner* corner) {
  constexpr float kSlowSpeed = 20.0f;  // [0x82002520]
  const float outward = -float(corner->direction);
  if (!(driver->speed > kSlowSpeed)) {
    AccumulateSteer(driver);
    return;
  }
  f32_be room = 0.0f;
  if (!SteerTowardApex(driver, corner, &room)) {
    return;
  }
  const float speed = driver->speed;
  const float target = driver->target_speed;
  bool cut;
  if (driver->target_angle * outward < 0.0f) {
    cut = speed > target ||
          (driver->across * outward < 0.0f && driver->yaw_rate * outward < 0.0f);
  } else {
    cut = speed > target && !(driver->target_heading * outward < 0.0f);
  }
  if (cut) {
    driver->throttle_request = 0.0f;
  }
}

// AiDriver::LimitInCorner: `may_slide` allows the handbrake.
void LimitInCorner(AiDriver* driver, const AiCorner* corner, bool may_slide) {
  constexpr float kFast = 100.0f;      // [0x82002A10]
  constexpr float kSlow = 20.0f;       // [0x82002520]
  constexpr float kOfTarget = 0.8f;    // [0x82001068]
  constexpr float kSteerFrom = 0.2f;   // [0x820021C8]
  constexpr float kYawFrom = 0.4f;     // [0x820029E8]
  constexpr float kSlideSteer = 1.2f;  // [0x820029AC]
  const float speed = driver->speed;
  if (speed < kFast) {
    if (speed < kSlow || speed < driver->target_speed * kOfTarget) {
      return;
    }
  }
  const float inward = -float(corner->direction);
  const float request = driver->steer_request;
  const float limit = request < 0.0f ? driver->steer_limit_left : driver->steer_limit_right;
  const float steer = request / limit * inward;
  if (!(steer > kSteerFrom)) {
    return;
  }
  const float yaw = driver->yaw_rate * inward;
  if (yaw < kYawFrom) {
    driver->throttle_request = 0.0f;
    driver->steer_request = request * 2.0f;
  }
  if (!may_slide || !(steer > kSlideSteer) || yaw < kSteerFrom) {
    return;
  }
  float most = 1.0f;
  if (driver->unknown_132 < 1.0f) {
    most = driver->unknown_132;
  }
  if (!(yaw < most)) {
    return;
  }
  driver->throttle_request = 0.0f;
  driver->handbrake = 1;
}

// AiDriver::SteerToCornerEntry: too little room outside makes it kind 3.
void SteerToCornerEntry(Guest& g, AiDriver* driver, AiCorner* corner, const i32_be* from) {
  constexpr float kMostTurn = 0.785398185f;  // [0x82001F9C], [0x820088A8] negated
  AiPath* path = &driver->path;
  int32_t index = *from;
  if (index < path->look_ahead) {
    index = path->look_ahead;
  }
  if (index >= path->count) {
    AccumulateSteer(driver);
    return;
  }
  float room = 0.0f;
  RoomOutside(driver, corner, &room);
  if (room < driver->half_width) {
    corner->kind = 3;
    SteerThroughCorner(driver, corner);
    return;
  }
  const AiPathEntry* entry = EntryIfAny(path, index);
  if (entry == nullptr) {
    AccumulateSteer(driver);
    return;
  }
  const float dx = entry->point.x - driver->point.x;
  const float dz = entry->point.z - driver->point.z;
  if (dx == 0.0f && dz == 0.0f) {
    AccumulateSteer(driver);
    return;
  }
  f32_be turn = -(float(Atan2(g, dx, dz)) - driver->heading);
  WrapAngle(&turn);
  const float angle = driver->target_angle;
  if (angle * turn != 0.0f) {
    driver->steer_request = driver->steer_request + angle;
  }
  const float request = driver->target_heading + driver->steer_request;
  driver->steer_request = request;
  if (!(room < 0.0f)) {
    float inward = room / driver->diagonal * turn;
    if (inward < -kMostTurn) {
      inward = -kMostTurn;
    } else if (inward > kMostTurn) {
      inward = kMostTurn;
    }
    driver->steer_request = request + inward;
  }
  LimitInCorner(driver, corner, false);
}

// Corner kind 2: as kind 3 once its apex is behind.
void SteerIntoCorner(Guest& g, AiDriver* driver, AiCorner* corner) {
  const RouteCorner* data = corner->data;
  const int32_t start = corner->start;
  if (int32_t(uint32_t(int32_t(data->apex)) + uint32_t(start)) < 0) {
    corner->kind = 3;
    SteerThroughCorner(driver, corner);
    return;
  }
  const i32_be turn_in = int32_t(uint32_t(int32_t(data->turn_in)) + uint32_t(start));
  SteerToCornerEntry(g, driver, corner, &turn_in);
}

// AiDriver::UpdateSteering
void UpdateSteering(Guest& g, AiDriver* driver) {
  UpdateSteerInput(g, driver);
  float damping = 0.300000012f;
  float slack = 0.400000006f;
  if (!PathIsSlow(&driver->path)) {
    const float yaw = driver->yaw_rate;
    if (yaw > 0.0199999996f || yaw < -0.0199999996f) {
      driver->steer_request = NegMulSub(yaw, 0.200000003f, driver->steer_request);
    }
  } else {
    damping = 0.200000003f;
    slack = 0.600000024f;
  }
  const float yaw = driver->yaw_rate;
  if (yaw > slack) {
    driver->steer_request = NegMulSub(yaw - slack, damping, driver->steer_request);
  } else if (yaw < -slack) {
    driver->steer_request = NegMulSub(yaw + slack, damping, driver->steer_request);
  }
  float request = driver->steer_request;
  request = request / (request < 0.0f ? float(driver->steer_limit_left) : float(driver->steer_limit_right));
  const float steering = driver->steering;
  driver->steer_request = request;
  const float change = request - steering;
  float delta;
  if (change + 0.200000003f < 0.0f) {
    delta = -0.200000003f;
  } else if (change - 0.200000003f > 0.0f) {
    delta = 0.200000003f;
  } else {
    delta = change;
  }
  const float now = steering + delta;
  driver->steering = now;
  if (now + 1.0f < 0.0f) {
    driver->steering = -1.0f;
  } else if (now - 1.0f > 0.0f) {
    driver->steering = 1.0f;
  }
}

// AiDriver::SteerToTarget: false without a target point.
bool SteerToTarget(Guest& g, AiDriver* driver) {
  AiPath* path = &driver->path;
  const route::File* file = Route()->file;
  float ahead = driver->speed * (PathIsSlow(path) ? 0.224999994f : 0.155000001f);
  if (ahead < 12.5f) {
    ahead = 12.5f;
  }
  float along = driver->along;
  if (along < 0.0f) {
    along = 0.0f;
  }
  const float distance = ahead + along;
  int32_t slices = TruncateToInt32(distance / file->slice_length);
  if (slices > 78) {
    slices = 78;
  }
  path->look_ahead = int16_t(slices);
  if (!TargetPoint(path, &driver->target_point, distance)) {
    return false;
  }
  const float dx = driver->target_point.x - driver->point.x;
  const float dz = driver->target_point.z - driver->point.z;
  if (dx == 0.0f && dz == 0.0f) {
    driver->target_angle = 0.0f;
  } else {
    driver->target_angle = float(Atan2(g, dx, dz)) - driver->heading;
    WrapAngle(&driver->target_angle);
    driver->target_angle = -driver->target_angle;
  }
  const Vehicle* vehicle = driver->vehicle;
  const float cosine = float(Cos(g, driver->target_angle));
  const float sine = float(Sin(g, driver->target_angle));
  const Vector& velocity = vehicle->dynamics.ground_velocity;
  driver->slip = MulAdd(velocity.z, cosine, sine * velocity.x);
  driver->target_heading = driver->vehicle->dynamics.slip_term + driver->target_angle;
  WrapAngle(&driver->target_heading);
  return true;
}

int16_t InputValue(float value) { return int16_t(TruncateToInt32(value * 32767.0f)); }

// AiDriver::Drive: bit 0x04000000 is a car held by the race.
void Drive(Guest& g, AiDriver* driver, CarInput* input) {
  const Vehicle* vehicle = driver->vehicle;
  driver->throttle_request = 1.5f;
  driver->handbrake = 0;
  driver->brake_request = 0.0f;
  driver->steer_request = 0.0f;
  if (!SteerToTarget(g, driver)) {
    driver->steering = 0.0f;
    driver->handbrake = 0;
    driver->brake = 0.0f;
    driver->throttle = 0.0f;
  } else if ((VehicleBits(vehicle) & 0x04000000) == 0) {
    UpdateSpeed(g, driver);
    if (driver->skill.values[4] <= 0 && driver->target_speed > driver->speed_limit_ahead) {
      driver->target_speed = driver->speed_limit_ahead;
    }
    if (driver->target_speed < 20.0f) {
      driver->target_speed = 20.0f;
    }
    UpdateSteering(g, driver);
    UpdatePedals(driver);
    if (driver->flags & kReversing) {
      input->flags = input->flags | CarInput::kReverse;
      driver->steering = driver->steering * -0.5f;
      driver->throttle = 0.0f;
    }
  } else {
    driver->steering = 0.0f;
    driver->throttle = 0.0f;
    driver->brake = 1.0f;
    input->handbrake = 32767;
  }
  if (driver->handbrake != 0) {
    input->handbrake = 32767;
  }
  LimitThrottle(driver);
  const float brake = driver->brake;
  if (brake > 0.0f) {
    driver->throttle = 0.0f;
  }
  input->throttle = InputValue(driver->throttle);
  input->steering = InputValue(driver->steering);
  input->brake = InputValue(brake);
}

// --- The skill's triggers ------------------------------------------------------------

// AiSkill::Update: whether the percentage changed.
bool UpdateSkill(Guest& g, AiSkill* skill, AiDriver* driver) {
  bool changed = false;
  const AiSkillSource* source = skill->source;
  if (source == nullptr || skill->run_triggers != 1) {
    return false;
  }
  for (int t = 0; t < 3; t++) {
    const AiTriggerSource* entry = &source->triggers[t];
    if (entry->kind == -1) {
      continue;
    }
    AiTrigger* trigger = &skill->triggers[t];
    if (trigger->active == 0) {
      if (!TriggerStarts(g, driver, entry)) {
        continue;
      }
      trigger->timer = 150;
      trigger->active = 1;
      skill->percent = float(int32_t(entry->value)) + skill->percent;
    } else {
      if (!TriggerEnds(g, trigger, driver, entry)) {
        continue;
      }
      trigger->active = 0;
      skill->percent = skill->percent - float(int32_t(entry->value));
    }
    changed = true;
  }
  return changed;
}

// --- The tick ---------------------------------------------------------------------

// AiDriver::UpdateTrack: the tick once the car is read.
void UpdateTrack(Guest& g, AiDriver* driver) {
  UpdateLane(g, driver);
  AiPath* path = &driver->path;
  if (path->count > 1) {
    ReadVehicle(g, driver, Entry(path, 1)->slice);
  } else {
    ReadVehicleOwnSlice(g, driver);
  }
  if (UpdateSkill(g, &driver->skill, driver)) {
    if (Vehicle* vehicle = driver->vehicle) {
      vehicle->dynamics.brake_efficiency = driver->skill.percent * 0.00999999978f;
    }
  }
  if (VehicleBits(driver->vehicle) & kPlayerCar) {
    NoteFixedSections(g, path);
  }
}

// AiDriver::UpdateStarting: the tick until the car is read.
void UpdateStarting(Guest& g, AiDriver* driver) {
  if (ReadCar(driver)) {
    UpdateTrack(g, driver);
    driver->update = kUpdateTrack;
  }
}

// AiDriver::UpdateIdle
void UpdateIdle(Guest& g, AiDriver* driver) {
  if (driver->flags & kAiDriving) {
    ResumeDriving(driver);
  }
  UpdatePath(g, &driver->path);
  driver->steering = 0.0f;
  driver->handbrake = 0;
  driver->throttle = 0.0f;
  driver->brake = 0.0f;
}

// AiDriver::StartRace
void StartRace(AiDriver* driver) {
  uint32_t flags = driver->flags & ~1u;
  driver->flags = flags;
  const Vehicle* vehicle = driver->vehicle;
  const bool player = vehicle != nullptr && (VehicleBits(vehicle) & kPlayerCar) != 0;
  flags = player ? flags & ~kAiDriving : flags | kAiDriving;
  driver->flags = flags;
  driver->flags = flags | kRacing;
  if (vehicle != nullptr) {
    SetPathMode(&driver->path, 0);
  }
  SetSkill(driver, 1);
  ClearPlan(driver);
}

// AiDriver::Update
void UpdateDriver(Guest& g, AiDriver* driver, CarInput* input, const i32_be* stop) {
  const uint32_t flags = driver->flags;
  if (!(flags & kAiDriving) || *stop == int32_t((flags >> 2) & 1)) {
    if (*stop != 0) {
      ResetControl(driver);
    } else {
      StartRace(driver);
    }
  }
  UpdatePath(g, &driver->path);
  Drive(g, driver, input);
}

// AiDriver::DriveCar
void DriveCar(Guest& g, CarInput* input, int32_t index, int32_t stop) {
  Vehicle* vehicle = game::VehicleGet(index);
  Scalar(g);
  if (vehicle->dynamics.automatic == 0) {
    vehicle->dynamics.automatic = 1;
  }
  if ((VehicleBits(vehicle) & kPlayerCar) != 0 && vehicle->dynamics.nitrous_on != 0) {
    vehicle->dynamics.nitrous_on = 0;
  }
  ClearCarInput(input);
  input->kind = int8_t(CarInput::kAiDriver);
  const i32_be stop_be = stop;
  UpdateDriver(g, AiDriverOf(index), input, &stop_be);
}

// --- State changes -------------------------------------------------------------------

void EnterState(AiDriver* driver, int32_t state, uint32_t racers) {
  const int32_t before = driver->state;
  driver->state = state;
  driver->previous_state = before;
  driver->racers = uint16_t(racers);
}

// AiDriver::Restart
void Restart(Guest& g, AiDriver* driver, const i32_be* mask) {
  ResetControl(driver);
  ResetPath(&driver->path);
  EnterState(driver, 5, uint32_t(int32_t(*mask)));
}

// AiDriver::SetState2or3
void SetState2or3(Guest& g, AiDriver* driver, const i32_be* mask, const i32_be* hold) {
  ResetControl(driver);
  ClearPlan(driver);
  ResetPath(&driver->path);
  EnterState(driver, *hold != 0 ? 3 : 2, uint32_t(int32_t(*mask)));
}

// AiDriver::SetStateFromList: the first two hold off each other, the rest
// follow the one two places ahead.
void SetStateFromList(Guest& g, AiDriver* driver, const i32_be* mask, const i32_be* count,
                      const i32_be* list) {
  ResetControl(driver);
  ClearPlan(driver);
  const int32_t n = *count;
  if (n <= 1) {
    return;
  }
  if (n <= 2) {
    ResetPath(&driver->path);
    EnterState(driver, 3, uint32_t(int32_t(*mask)));
    return;
  }
  int32_t place = 0;
  while (place < n && driver->index != list[place]) {
    place++;
  }
  if (place >= n) {
    return;
  }
  int32_t racers;
  int32_t state;
  if (place == 0) {
    racers = Bit(list[1]);
    state = 3;
  } else if (place == 1) {
    racers = Bit(list[0]);
    state = 3;
  } else {
    racers = Bit(list[place - 2]);
    state = 2;
  }
  ResetPath(&driver->path);
  EnterState(driver, state, uint32_t(racers));
}

// AiDriver::SetState4
void SetState4(Guest& g, AiDriver* driver, const i32_be* mask) {
  ResetControl(driver);
  ClearPlan(driver);
  ResetPath(&driver->path);
  EnterState(driver, 4, uint32_t(int32_t(*mask)));
}

// --- All the drivers ---------------------------------------------------------------

AiDriver* RacerDriver(int32_t index) { return guest::Element<AiDriver>(DriverTable(), uint32_t(index)); }

void CompareWith(Guest& g, AiDriver* driver, int32_t index);


// AiDrivers::ResetAll
void ResetAll(Guest& g) {
  const int32_t count = RacerCount(g);
  i32_be mask = 0;
  if (DriverTable() == 0 || count <= 0) {
    return;
  }
  const RaceRacers* racers = Racers();
  int32_t bits = 0;
  for (int32_t i = 0; i < count; i++) {
    const RaceRacer* racer = racers->racers[i];
    if ((racer->flags & kAiRacer) == 0 && RacerIndex(racer) >= 0) {
      bits |= Bit(RacerIndex(racer));
    }
  }
  mask = bits;
  for (int32_t i = 0; i < count; i++) {
    const RaceRacer* racer = racers->racers[i];
    if ((racer->flags & kAiRacer) == 0 && RacerIndex(racer) >= 0) {
      Restart(g, RacerDriver(RacerIndex(racer)), &mask);
    }
  }
}


bool IsSettled(AiDriver* driver);



// AiDrivers::DestroyRings: the last driver first.
void DestroyRings(Guest& g, uint32_t table) {
  for (int i = kAiDriverCount - 1; i >= 0; i--) {
    AiDriver* driver = guest::Element<AiDriver>(table, uint32_t(i));
    game::ArrayDestroy(g, driver->path.entries, uint32_t(sizeof(AiPathEntry)), kAiPathEntries,
                       kPathPointDestructor);
  }
}




}  // namespace

void AiDriverResetControl(AiDriver* driver) { ResetControl(driver); }
void AiDriverReset(AiDriver* driver) { ResetDriver(driver); }
void AiDriversResetAll(Guest& g) { ResetAll(g); }
void AiDriverUpdateIdle(Guest& g, AiDriver* driver) { UpdateIdle(g, driver); }
void AiDriverSetParams(AiDriver* driver, uint32_t profile) { SetParams(driver, profile); }
void AiDriverStartRace(AiDriver* driver) { StartRace(driver); }
void CarInputClear(CarInput* input) { ClearCarInput(input); }
void AiDriverDriveCar(Guest& g, CarInput* input, int32_t index, int32_t stop) {
  DriveCar(g, input, index, stop);
}

// AiDrivers::AllSettled: tests a copy of each driver, since IsSettled
// changes its target.
bool AiDriversAllSettled(Guest& g) {
  const int32_t count = RacerCount(g);
  guest::StackFrame frame(g.ctx, 6288);
  const uint32_t copy = frame.Local(80);
  float slowest = 70.0f;
  int32_t found = 0;
  if (DriverTable() != 0) {
    for (int32_t i = 0; i < count; i++) {
      const RaceRacer* racer = RacerAt(i);
      if ((racer->flags & kAiRacer) == 0 || RacerIndex(racer) < 0) {
        continue;
      }
      renderer::Memcpy(g, copy, AddressOf(RacerDriver(RacerIndex(racer))), 6128u);  // memcpy
      Scalar(g);
      found++;
      AiDriver* driver = At<AiDriver>(copy);
      if (!IsSettled(driver)) {
        return false;
      }
      const float speed = driver->speed;
      if (slowest > speed) {
        slowest = speed;
      }
    }
    if (found == 1) {
      return true;
    }
  }
  return slowest + 5.0f > 70.0f;
}

// AiPath::BranchMasksFor: the first list when none applies.
uint32_t BranchMasksFor(int32_t kind) {
  const uint32_t flags = CourseFlags();
  if ((flags & kBranchFlags) == 0 || uint32_t(kind) > 9) {
    return kBranchMaskLists;
  }
  const bool flag10 = (flags & 0x10) != 0;
  switch (kind) {
    case 1:
    case 6:
    case 7:
      if (flags & (0x4 | 0x8)) {
        return kBranchMaskLists + 16;
      }
      [[fallthrough]];
    case 2:
    case 8:
      if (flag10) {
        return kBranchMaskLists + 32;
      }
      [[fallthrough]];
    case 3:
    case 9:
      if (flags & 0x20) {
        return kBranchMaskLists + 48;
      }
      return kBranchMaskLists;
    default:
      return kBranchMaskLists;
  }
}

// AiDrivers::ClearAll
void AiDriversClearAll(Guest& g) {
  const int32_t count = RacerCount(g);
  if (DriverTable() == 0 || count <= 0) {
    return;
  }
  for (int32_t i = 0; i < count; i++) {
    StopAndClear(RacerDriver(RacerIndex(RacerAt(i))));
  }
}

void ClearCarInput(CarInput* input) {
  input->throttle = 0;
  input->brake = 0;
  input->handbrake = 0;
  input->steering = 0;
  input->flags = 0;
  input->kind = 0;
  input->throttle_feel = 0;
  input->brake_feel = 0;
  input->steering_feel = 0;
  input->look = 0;
}

// AiDrivers::Create
void AiDriversCreate(Guest& g) {
  const uint32_t table =
      memory::OperatorNew(g, uint32_t(kAiDriverCount * sizeof(AiDriver)));  // operator new
  Scalar(g);
  if (table != 0) {
    for (int i = 0; i < kAiDriverCount; i++) {
      InitDriver(guest::Element<AiDriver>(table, uint32_t(i)));
    }
  }
  *At<u32_be>(kAiDrivers) = table;
  if (table == 0) {
    return;
  }
  game::crt::FillMemory(table, 0u, uint32_t(kAiDriverCount * sizeof(AiDriver)));  // memset
  for (int32_t i = 0; i < kAiDriverCount; i++) {
    const uint32_t vehicle = AddressOf(game::VehicleGet(i));
    Scalar(g);
    AiDriver* driver = RacerDriver(i);
    ClearSkill(&driver->skill);
    driver->profile.address = 0;
    ResetDriver(driver);
    RacerDriver(i)->index = i;
    if (vehicle != 0) {
      RacerDriver(i)->vehicle.address = vehicle;
    }
  }
}

// AiDrivers::Destroy
void AiDriversDestroy(Guest& g) {
  const uint32_t table = DriverTable();
  if (table != 0) {
    DestroyRings(g, table);
    memory::OperatorDelete(g, table);  // operator delete
  }
  *At<u32_be>(kAiDrivers) = 0u;
}

// RaceTime::FromTicks: ticks (30 a second) packed as bit 31 sign, 15 bits
// minutes, 6 seconds, 10 milliseconds.
uint32_t RaceTimeFromTicks(int32_t ticks) {
  const uint32_t sign = ticks < 0 ? 0x80000000u : 0;
  uint32_t rest = ticks < 0 ? 0u - uint32_t(ticks) : uint32_t(ticks);
  const uint32_t minutes = (rest / 1800) & 0x7FFF;
  rest -= minutes * 1800;
  const uint32_t seconds = (rest / 30) & 0x3F;
  rest -= seconds * 30;
  const uint32_t milliseconds = rest * 1000 / 30;
  return sign | minutes << 16 | seconds << 10 | (milliseconds & 0x3FF);
}

// AiDrivers::StartGroup
void AiDriversStartGroup(Guest& g) {
  const int32_t count = RacerCount(g);
  i32_be mask = 0;
  i32_be kind = -1;
  f32_be gap = -100.0f;
  if (DriverTable() == 0 || count <= 0) {
    return;
  }
  int32_t bits = 0;
  for (int32_t i = 0; i < count; i++) {
    const RaceRacer* racer = RacerAt(i);
    const uint32_t flags = racer->flags;
    const int32_t index = RacerIndex(racer);
    if ((flags & kAiRacer) == 0 || index < 0) {
      continue;
    }
    if ((flags & 0xC) == 0) {
      bits |= Bit(index);
    }
    LeaderBranchKind(&RacerDriver(index)->path, &kind, &gap);
  }
  mask = bits;
  for (int32_t i = 0; i < count; i++) {
    const RaceRacer* racer = RacerAt(i);
    const int32_t index = RacerIndex(racer);
    if (index < 0) {
      continue;
    }
    const uint32_t flags = racer->flags;
    AiDriver* driver = RacerDriver(index);
    if ((flags & kAiRacer) == 0) {
      continue;
    }
    if ((flags & 0xC) == 0) {
      const i32_be hold = 0;
      SetState2or3(g, driver, &mask, &hold);
    }
    AiPath* path = &driver->path;
    if (path->branch_kinds[0] != kind) {
      path->branch_kinds[0] = kind;
      ResetPath(path);
    }
  }
}

// AiDrivers::StartRanked: a player's car ranks last.
void AiDriversStartRanked(Guest& g) {
  const int32_t count = RacerCount(g);
  i32_be mask = 0;
  i32_be ranked = 0;
  i32_be kind = -1;
  f32_be gap = -100.0f;
  i32_be list[32];
  if (DriverTable() == 0 || count <= 0) {
    return;
  }
  int32_t bits = 0;
  int32_t n = 0;
  for (int32_t i = 0; i < count; i++) {
    const RaceRacer* racer = RacerAt(i);
    if ((racer->flags & kAiRacer) == 0) {
      continue;
    }
    const int32_t index = RacerIndex(racer);
    if (index < 0) {
      continue;
    }
    bits |= Bit(index);
    LeaderBranchKind(&RacerDriver(index)->path, &kind, &gap);
    list[n++] = index;
  }
  ranked = n;
  mask = bits;
  if (n > 2) {
    for (int32_t i = 1; i < n; i++) {
      for (int32_t j = i; j < n; j++) {
        const AiDriver* a = RacerDriver(list[i - 1]);
        const AiDriver* b = RacerDriver(list[j]);
        if (VehicleBits(a->vehicle) & kPlayerCar) {
          continue;
        }
        if ((VehicleBits(b->vehicle) & kPlayerCar) == 0 && a->player_gap > b->player_gap) {
          continue;
        }
        const int32_t swap = list[j];
        list[j] = list[i - 1];
        list[i - 1] = swap;
      }
    }
  }
  for (int32_t i = 0; i < count; i++) {
    const RaceRacer* racer = RacerAt(i);
    const int32_t index = RacerIndex(racer);
    if (index < 0) {
      continue;
    }
    AiDriver* driver = RacerDriver(index);
    if (racer->flags & kAiRacer) {
      SetStateFromList(g, driver, &mask, &ranked, list);
      AiPath* path = &driver->path;
      if (path->branch_kinds[0] != kind) {
        path->branch_kinds[0] = kind;
        ResetPath(path);
      }
    } else {
      SetState4(g, driver, &mask);
    }
  }
}

// AiDrivers::UpdateAll: each pair is compared by the lower index's driver.
void AiDriversUpdateAll(Guest& g) {
  const int32_t count = RacerCount(g);
  if (DriverTable() == 0 || count <= 0) {
    return;
  }
  for (int32_t i = 0; i < count; i++) {
    AiDriver* driver = RacerDriver(RacerIndex(RacerAt(i)));
    g.CallAddress(driver->update, driver);
    Scalar(g);
  }
  for (int32_t i = 0; i < count; i++) {
    const int32_t a = RacerIndex(RacerAt(i));
    for (int32_t j = i + 1; j < count; j++) {
      const int32_t b = RacerIndex(RacerAt(j));
      if (a < b) {
        CompareWith(g, RacerDriver(a), b);
      } else {
        CompareWith(g, RacerDriver(b), a);
      }
    }
  }
}

// AiDriver::Of: no bounds check.
AiDriver* AiDriverOf(int32_t index) {
  const uint32_t table = DriverTable();
  if (table == 0) {
    return nullptr;
  }
  return guest::Element<AiDriver>(table, uint32_t(index));
}

}  // namespace game

// --- Adapters --------------------------------------------------------------------

using namespace game;
using guest::At;
using guest::Guest;

#define SBX_AI_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();        \
  Guest g(ctx, base);           \
  Scalar(g);

namespace {
AiDriver* DriverIn(const PPCRegister& r) { return At<AiDriver>(r.u32); }
AiPath* PathIn(const PPCRegister& r) { return At<AiPath>(r.u32); }
}  // namespace

// CarInput::Clear: returns r3 as passed.
extern "C" GUEST_FUNC(sub_820C9488) {
  SBX_AI_FALLBACK(sub_820C9488)
  ClearCarInput(At<CarInput>(ctx.r3.u32));
}

// RaceTime::FromTicks
extern "C" GUEST_FUNC(sub_821018B0) {
  SBX_AI_FALLBACK(sub_821018B0)
  ctx.r3.u64 = RaceTimeFromTicks(ctx.r3.s32);
}

// AiDriver::Stop, Resume, ResetControl and StopAndClear
extern "C" GUEST_FUNC(sub_82137ED0) {
  SBX_AI_FALLBACK(sub_82137ED0)
  StopDriving(DriverIn(ctx.r3));
}

extern "C" GUEST_FUNC(sub_82137F58) {
  SBX_AI_FALLBACK(sub_82137F58)
  ResumeDriving(DriverIn(ctx.r3));
}

extern "C" GUEST_FUNC(sub_82137FD8) {
  SBX_AI_FALLBACK(sub_82137FD8)
  ResetControl(DriverIn(ctx.r3));
}

extern "C" GUEST_FUNC(sub_82138A68) {
  SBX_AI_FALLBACK(sub_82138A68)
  StopAndClear(DriverIn(ctx.r3));
}

// Steering into a corner (kind 2) and through one (kind 3)
extern "C" GUEST_FUNC(sub_821395E0) {
  SBX_AI_FALLBACK(sub_821395E0)
  SteerIntoCorner(g, DriverIn(ctx.r3), At<AiCorner>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82138438) {
  SBX_AI_FALLBACK(sub_82138438)
  SteerThroughCorner(DriverIn(ctx.r3), At<AiCorner>(ctx.r4.u32));
}

// AiDriver::SteerToCornerEntry
extern "C" GUEST_FUNC(sub_82138CA0) {
  SBX_AI_FALLBACK(sub_82138CA0)
  SteerToCornerEntry(g, DriverIn(ctx.r3), At<AiCorner>(ctx.r4.u32), At<i32_be>(ctx.r5.u32));
}

// AiDriver::SteerTowardApex
extern "C" GUEST_FUNC(sub_82137A28) {
  SBX_AI_FALLBACK(sub_82137A28)
  ctx.r3.u64 = SteerTowardApex(DriverIn(ctx.r3), At<AiCorner>(ctx.r4.u32), At<f32_be>(ctx.r5.u32)) ? 1 : 0;
}

// AiDriver::LimitInCorner
extern "C" GUEST_FUNC(sub_82137D58) {
  SBX_AI_FALLBACK(sub_82137D58)
  LimitInCorner(DriverIn(ctx.r3), At<AiCorner>(ctx.r4.u32), *At<i32_be>(ctx.r5.u32) != 0);
}

// State 6's limit
extern "C" GUEST_FUNC(sub_82144B30) {
  SBX_AI_FALLBACK(sub_82144B30)
  LimitBehindState6(DriverIn(ctx.r3), At<f32_be>(ctx.r4.u32));
}

// AiPath::JoinCornersByExit and ByEntry
extern "C" GUEST_FUNC(sub_8213A870) {
  SBX_AI_FALLBACK(sub_8213A870)
  JoinCornersByExit(At<AiCorner>(ctx.r4.u32), At<AiCorner>(ctx.r5.u32), *At<i32_be>(ctx.r6.u32));
}

extern "C" GUEST_FUNC(sub_8213A900) {
  SBX_AI_FALLBACK(sub_8213A900)
  JoinCornersByEntry(At<AiCorner>(ctx.r4.u32), At<AiCorner>(ctx.r5.u32), *At<i32_be>(ctx.r6.u32));
}

// A skill trigger's measures. The route distance in r3, the SP percent in f1.
extern "C" GUEST_FUNC(sub_8213E0E8) {
  SBX_AI_FALLBACK(sub_8213E0E8)
  ctx.r3.u64 = uint32_t(RouteDistanceMeasure(DriverIn(ctx.r3)));
}

extern "C" GUEST_FUNC(sub_8213E170) {
  SBX_AI_FALLBACK(sub_8213E170)
  ctx.f1.f64 = double(SpMeasure(DriverIn(ctx.r3)));
}

// AiDriver::SetParams
extern "C" GUEST_FUNC(sub_821377D8) {
  SBX_AI_FALLBACK(sub_821377D8)
  SetParams(DriverIn(ctx.r3), ctx.r4.u32);
}

// AiDriver::SteerToTarget
extern "C" GUEST_FUNC(sub_821377F8) {
  SBX_AI_FALLBACK(sub_821377F8)
  ctx.r3.u64 = SteerToTarget(g, DriverIn(ctx.r3));
}

// AiDriver::AccumulateSteer
extern "C" GUEST_FUNC(sub_82137980) {
  SBX_AI_FALLBACK(sub_82137980)
  AccumulateSteer(DriverIn(ctx.r3));
}

// AiDriver::LimitByCurve
extern "C" GUEST_FUNC(sub_82137B50) {
  SBX_AI_FALLBACK(sub_82137B50)
  LimitByCurve(DriverIn(ctx.r3), At<AiCorner>(ctx.r4.u32), At<f32_be>(ctx.r5.u32),
               At<i32_be>(ctx.r6.u32), At<AiPathEntry>(ctx.r7.u32));
}

// AiDriver::ThrottleForSpeed
extern "C" GUEST_FUNC(sub_82137BE8) {
  SBX_AI_FALLBACK(sub_82137BE8)
  ThrottleForSpeed(DriverIn(ctx.r3));
}

// AiDriver::LimitSpeed
extern "C" GUEST_FUNC(sub_82137CC8) {
  SBX_AI_FALLBACK(sub_82137CC8)
  LimitSpeed(DriverIn(ctx.r3), At<f32_be>(ctx.r4.u32), At<f32_be>(ctx.r5.u32),
             At<f32_be>(ctx.r6.u32), At<i32_be>(ctx.r7.u32));
}

// AiDriver::SetSkill
extern "C" GUEST_FUNC(sub_82137E58) {
  SBX_AI_FALLBACK(sub_82137E58)
  SetSkill(DriverIn(ctx.r3), *At<u32_be>(ctx.r4.u32));
}

// AiDriver::Restart
extern "C" GUEST_FUNC(sub_82137FF0) {
  SBX_AI_FALLBACK(sub_82137FF0)
  Restart(g, DriverIn(ctx.r3), At<i32_be>(ctx.r4.u32));
}

// AiDrivers::UpdateAll.
extern "C" GUEST_FUNC(sub_82138058) {
  SBX_AI_FALLBACK(sub_82138058)
  AiDriversUpdateAll(g);
}

// AiDriver::Of
extern "C" GUEST_FUNC(sub_82138158) {
  SBX_AI_FALLBACK(sub_82138158)
  ctx.r3.u64 = AddressOf(AiDriverOf(*At<i32_be>(ctx.r3.u32)));
}

// AiDrivers::ResetAll.
extern "C" GUEST_FUNC(sub_82138180) {
  SBX_AI_FALLBACK(sub_82138180)
  ResetAll(g);
}

// AiDriver::ClearPlan
extern "C" GUEST_FUNC(sub_82138250) {
  SBX_AI_FALLBACK(sub_82138250)
  ClearPlan(DriverIn(ctx.r3));
}

// AiDriver::UpdateTrack: a tick function.
extern "C" GUEST_FUNC(sub_821382F0) {
  SBX_AI_FALLBACK(sub_821382F0)
  UpdateTrack(g, DriverIn(ctx.r3));
}

// AiDriver::UpdateIdle
extern "C" GUEST_FUNC(sub_821383D8) {
  SBX_AI_FALLBACK(sub_821383D8)
  UpdateIdle(g, DriverIn(ctx.r3));
}

// AiDriver::UpdateState
extern "C" GUEST_FUNC(sub_821384F8) {
  SBX_AI_FALLBACK(sub_821384F8)
  UpdateState(g, DriverIn(ctx.r3), At<f32_be>(ctx.r4.u32));
}

// AiDriver::LimitSpeedBlend
extern "C" GUEST_FUNC(sub_82138570) {
  SBX_AI_FALLBACK(sub_82138570)
  LimitSpeedBlend(DriverIn(ctx.r3), At<f32_be>(ctx.r4.u32), At<RouteCornerPoint>(ctx.r5.u32),
                  At<f32_be>(ctx.r6.u32), At<f32_be>(ctx.r7.u32), At<i32_be>(ctx.r8.u32));
}

// AiDriver::EaseThrottleForSteer
extern "C" GUEST_FUNC(sub_821385C8) {
  SBX_AI_FALLBACK(sub_821385C8)
  EaseThrottleForSteer(DriverIn(ctx.r3));
}

// AiDriver::EaseThrottleForSlide
extern "C" GUEST_FUNC(sub_82138618) {
  SBX_AI_FALLBACK(sub_82138618)
  EaseThrottleForSlide(DriverIn(ctx.r3), At<i32_be>(ctx.r4.u32));
}

// AiDriver::LimitThrottle
extern "C" GUEST_FUNC(sub_821386E0) {
  SBX_AI_FALLBACK(sub_821386E0)
  LimitThrottle(DriverIn(ctx.r3));
}

// AiDriver::StartRace
extern "C" GUEST_FUNC(sub_821387D0) {
  SBX_AI_FALLBACK(sub_821387D0)
  StartRace(DriverIn(ctx.r3));
}

// AiDriver::SetState2or3
extern "C" GUEST_FUNC(sub_82138878) {
  SBX_AI_FALLBACK(sub_82138878)
  SetState2or3(g, DriverIn(ctx.r3), At<i32_be>(ctx.r4.u32), At<i32_be>(ctx.r5.u32));
}

// AiDriver::SetStateFromList
extern "C" GUEST_FUNC(sub_821388F0) {
  SBX_AI_FALLBACK(sub_821388F0)
  SetStateFromList(g, DriverIn(ctx.r3), At<i32_be>(ctx.r4.u32), At<i32_be>(ctx.r5.u32),
                   At<i32_be>(ctx.r6.u32));
}

// AiDriver::SetState4
extern "C" GUEST_FUNC(sub_821389F8) {
  SBX_AI_FALLBACK(sub_821389F8)
  SetState4(g, DriverIn(ctx.r3), At<i32_be>(ctx.r4.u32));
}

// AiDrivers::StartGroup and StartRanked.
extern "C" GUEST_FUNC(sub_82138AB0) {
  SBX_AI_FALLBACK(sub_82138AB0)
  AiDriversStartGroup(g);
}

extern "C" GUEST_FUNC(sub_82139350) {
  SBX_AI_FALLBACK(sub_82139350)
  AiDriversStartRanked(g);
}

// AiDrivers::ClearAll.
extern "C" GUEST_FUNC(sub_82138BF0) {
  SBX_AI_FALLBACK(sub_82138BF0)
  AiDriversClearAll(g);
}

// AiDriver::UpdateStarting: a tick function.
extern "C" GUEST_FUNC(sub_82138C58) {
  SBX_AI_FALLBACK(sub_82138C58)
  UpdateStarting(g, DriverIn(ctx.r3));
}

// AiDriver::UpdatePedals
extern "C" GUEST_FUNC(sub_82138EC8) {
  SBX_AI_FALLBACK(sub_82138EC8)
  UpdatePedals(DriverIn(ctx.r3));
}

// AiDriver::LimitForCorner
extern "C" GUEST_FUNC(sub_821390C0) {
  SBX_AI_FALLBACK(sub_821390C0)
  LimitForCorner(DriverIn(ctx.r3), At<f32_be>(ctx.r4.u32), At<AiCorner>(ctx.r5.u32));
}

// AiDriver::UpdateTargetSpeed
extern "C" GUEST_FUNC(sub_82139638) {
  SBX_AI_FALLBACK(sub_82139638)
  UpdateTargetSpeed(g, DriverIn(ctx.r3), At<f32_be>(ctx.r4.u32));
}

// AiDriver::UpdateSteerInput
extern "C" GUEST_FUNC(sub_82139710) {
  SBX_AI_FALLBACK(sub_82139710)
  UpdateSteerInput(g, DriverIn(ctx.r3));
}

// AiDriver::UpdateSpeed
extern "C" GUEST_FUNC(sub_82139770) {
  SBX_AI_FALLBACK(sub_82139770)
  UpdateSpeed(g, DriverIn(ctx.r3));
}

// AiDrivers::AllSettled
extern "C" GUEST_FUNC(sub_82139898) {
  SBX_AI_FALLBACK(sub_82139898)
  ctx.r3.u64 = AiDriversAllSettled(g);
}

// AiDriver::UpdateSteering
extern "C" GUEST_FUNC(sub_82139990) {
  SBX_AI_FALLBACK(sub_82139990)
  UpdateSteering(g, DriverIn(ctx.r3));
}

// AiDriver::Drive
extern "C" GUEST_FUNC(sub_82139AF8) {
  SBX_AI_FALLBACK(sub_82139AF8)
  Drive(g, DriverIn(ctx.r3), At<CarInput>(ctx.r4.u32));
}

// AiDrivers::Create.
extern "C" GUEST_FUNC(sub_82139C80) {
  SBX_AI_FALLBACK(sub_82139C80)
  AiDriversCreate(g);
}

// AiDrivers::Destroy.
extern "C" GUEST_FUNC(sub_82139D58) {
  SBX_AI_FALLBACK(sub_82139D58)
  AiDriversDestroy(g);
}

// AiDriver::Update
extern "C" GUEST_FUNC(sub_82139DB0) {
  SBX_AI_FALLBACK(sub_82139DB0)
  UpdateDriver(g, DriverIn(ctx.r3), At<CarInput>(ctx.r4.u32), At<i32_be>(ctx.r5.u32));
}

// AiPathEntry::SetLaneOffset
extern "C" GUEST_FUNC(sub_82139E40) {
  SBX_AI_FALLBACK(sub_82139E40)
  SetLaneOffset(At<AiPathEntry>(ctx.r3.u32));
}

// AiPath::NormalizeByLane (a normalizer)
extern "C" GUEST_FUNC(sub_82139ED8) {
  SBX_AI_FALLBACK(sub_82139ED8)
  ctx.r3.u64 = NormalizeByLane(At<AiPathEntry>(ctx.r4.u32), At<Place>(ctx.r5.u32),
                               At<i16_be>(ctx.r6.u32), At<u32_be>(ctx.r7.u32));
}

// AiPath::TargetPoint
extern "C" GUEST_FUNC(sub_82139F88) {
  SBX_AI_FALLBACK(sub_82139F88)
  ctx.r3.u64 = TargetPoint(PathIn(ctx.r3), At<Vector>(ctx.r4.u32), float(ctx.f1.f64));
}

// AiPath::RefreshPoints
extern "C" GUEST_FUNC(sub_8213A088) {
  SBX_AI_FALLBACK(sub_8213A088)
  RefreshPoints(PathIn(ctx.r3));
}

// AiPath::MeasureOthers
extern "C" GUEST_FUNC(sub_8213A100) {
  SBX_AI_FALLBACK(sub_8213A100)
  MeasureOthers(g, PathIn(ctx.r3), At<OtherOnPath>(ctx.r4.u32));
}

// AiPath::SpreadOffset
extern "C" GUEST_FUNC(sub_8213A310) {
  SBX_AI_FALLBACK(sub_8213A310)
  SpreadOffset(PathIn(ctx.r3), At<i32_be>(ctx.r4.u32), At<i32_be>(ctx.r5.u32), At<f32_be>(ctx.r6.u32));
}

// AiPath::DropPassedSections
extern "C" GUEST_FUNC(sub_8213A4C8) {
  SBX_AI_FALLBACK(sub_8213A4C8)
  DropPassedSections(PathIn(ctx.r3));
}

// AiPath::ApplyCornerLine
extern "C" GUEST_FUNC(sub_8213A5D8) {
  SBX_AI_FALLBACK(sub_8213A5D8)
  ApplyCornerLine(PathIn(ctx.r3), *At<i32_be>(ctx.r4.u32));
}

// AiPath::JoinCorners
extern "C" GUEST_FUNC(sub_8213A750) {
  SBX_AI_FALLBACK(sub_8213A750)
  JoinCorners(At<AiCorner>(ctx.r4.u32), At<AiCorner>(ctx.r5.u32), At<i32_be>(ctx.r6.u32));
}

// AiPath::NoteFixedSections
extern "C" GUEST_FUNC(sub_8213ACC8) {
  SBX_AI_FALLBACK(sub_8213ACC8)
  NoteFixedSections(g, PathIn(ctx.r3));
}

// AiPath::PreferredSections
extern "C" GUEST_FUNC(sub_8213ADD8) {
  SBX_AI_FALLBACK(sub_8213ADD8)
  ctx.r3.u64 = AddressOf(PreferredSections(At<int8_t>(ctx.r3.u32), At<int8_t>(ctx.r4.u32)));
}

// AiPath::CompareBranches
extern "C" GUEST_FUNC(sub_8213B208) {
  SBX_AI_FALLBACK(sub_8213B208)
  ctx.r3.s64 = CompareBranches(PathIn(ctx.r3), At<route::Section>(ctx.r4.u32), At<route::Section>(ctx.r5.u32),
                               At<i16_be>(ctx.r6.u32), At<i16_be>(ctx.r7.u32), At<u32_be>(ctx.r8.u32));
}

// AiPath::LeaderBranchKind
extern "C" GUEST_FUNC(sub_8213BC70) {
  SBX_AI_FALLBACK(sub_8213BC70)
  LeaderBranchKind(PathIn(ctx.r3), At<i32_be>(ctx.r4.u32), At<f32_be>(ctx.r5.u32));
}

// AiPath::RaceAllowsSides
extern "C" GUEST_FUNC(sub_8213BD98) {
  SBX_AI_FALLBACK(sub_8213BD98)
  ctx.r3.u64 = RaceAllowsSides();
}

// AiPath::BranchMasksFor
extern "C" GUEST_FUNC(sub_8213BDF8) {
  SBX_AI_FALLBACK(sub_8213BDF8)
  ctx.r3.u64 = BranchMasksFor(*At<i32_be>(ctx.r3.u32));
}

// AiSkill::TriggerStarts
extern "C" GUEST_FUNC(sub_8213E260) {
  SBX_AI_FALLBACK(sub_8213E260)
  ctx.r3.u64 = TriggerStarts(g, DriverIn(ctx.r4), At<AiTriggerSource>(ctx.r5.u32));
}

// AiSkill::TriggerEnds
extern "C" GUEST_FUNC(sub_8213E450) {
  SBX_AI_FALLBACK(sub_8213E450)
  ctx.r3.u64 = TriggerEnds(g, At<AiTrigger>(ctx.r3.u32), DriverIn(ctx.r4), At<AiTriggerSource>(ctx.r5.u32));
}

// AiPath::JoinCornersShort
extern "C" GUEST_FUNC(sub_8213A9A8) {
  SBX_AI_FALLBACK(sub_8213A9A8)
  JoinCornersShort(At<AiCorner>(ctx.r4.u32), At<AiCorner>(ctx.r5.u32), At<i32_be>(ctx.r6.u32));
}

// AiPath::SharesSections
extern "C" GUEST_FUNC(sub_8213AA90) {
  SBX_AI_FALLBACK(sub_8213AA90)
  ctx.r3.u64 = SharesSections(PathIn(ctx.r3), At<RouteCorner>(ctx.r4.u32));
}

// AiPath::WithinRoadAt
extern "C" GUEST_FUNC(sub_8213AC20) {
  SBX_AI_FALLBACK(sub_8213AC20)
  ctx.r3.u64 = WithinRoadAt(PathIn(ctx.r3), At<f32_be>(ctx.r4.u32));
}

// AiPathEntry::Widen
extern "C" GUEST_FUNC(sub_8213AE28) {
  SBX_AI_FALLBACK(sub_8213AE28)
  WidenEntry(At<AiPathEntry>(ctx.r3.u32), At<f32_be>(ctx.r4.u32), At<f32_be>(ctx.r5.u32));
}

// AiPathEntry::NarrowToOther
extern "C" GUEST_FUNC(sub_8213AEA0) {
  SBX_AI_FALLBACK(sub_8213AEA0)
  NarrowToOther(At<AiPathEntry>(ctx.r3.u32), At<AiPathEntry>(ctx.r4.u32), At<f32_be>(ctx.r5.u32),
                At<f32_be>(ctx.r6.u32));
}

// AiPathEntry::NarrowToOtherEx
extern "C" GUEST_FUNC(sub_8213AF40) {
  SBX_AI_FALLBACK(sub_8213AF40)
  ctx.r3.u64 = NarrowToOtherEx(At<AiPathEntry>(ctx.r3.u32), At<AiPathEntry>(ctx.r4.u32), At<f32_be>(ctx.r5.u32),
                               At<f32_be>(ctx.r6.u32), At<f32_be>(ctx.r7.u32), At<f32_be>(ctx.r8.u32),
                               At<f32_be>(ctx.r9.u32));
}

// AiPathEntry::BlockLeft and BlockRight
extern "C" GUEST_FUNC(sub_8213B048) {
  SBX_AI_FALLBACK(sub_8213B048)
  BlockLeft(At<AiPathEntry>(ctx.r3.u32), At<f32_be>(ctx.r4.u32), At<f32_be>(ctx.r5.u32), At<f32_be>(ctx.r6.u32));
}

extern "C" GUEST_FUNC(sub_8213B0B0) {
  SBX_AI_FALLBACK(sub_8213B0B0)
  BlockRight(At<AiPathEntry>(ctx.r3.u32), At<f32_be>(ctx.r4.u32), At<f32_be>(ctx.r5.u32), At<f32_be>(ctx.r6.u32));
}

// AiCorner::Init
extern "C" GUEST_FUNC(sub_8213B118) {
  SBX_AI_FALLBACK(sub_8213B118)
  InitCorner(At<AiCorner>(ctx.r3.u32), At<RouteCorner>(ctx.r4.u32), At<u16_be>(ctx.r5.u32), *At<u16_be>(ctx.r6.u32));
}

// AiPath::NormalizeByBranch (a normalizer)
extern "C" GUEST_FUNC(sub_8213B388) {
  SBX_AI_FALLBACK(sub_8213B388)
  ctx.r3.u64 = NormalizeByBranch(PathIn(ctx.r3), At<AiPathEntry>(ctx.r4.u32), At<Place>(ctx.r5.u32),
                                 At<i16_be>(ctx.r6.u32), At<u32_be>(ctx.r7.u32));
}

// AiPath::KeepToCornerSide
extern "C" GUEST_FUNC(sub_8213B498) {
  SBX_AI_FALLBACK(sub_8213B498)
  KeepToCornerSide(PathIn(ctx.r3), At<AiCorner>(ctx.r4.u32), At<i32_be>(ctx.r5.u32), At<f32_be>(ctx.r6.u32),
                   At<f32_be>(ctx.r7.u32));
}

// AiPath::AvoidOnLeft and AvoidOnRight
extern "C" GUEST_FUNC(sub_8213B5B0) {
  SBX_AI_FALLBACK(sub_8213B5B0)
  AvoidOnLeft(PathIn(ctx.r3), At<OtherOnPath>(ctx.r4.u32), At<AiOther>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_8213B7D0) {
  SBX_AI_FALLBACK(sub_8213B7D0)
  AvoidOnRight(PathIn(ctx.r3), At<OtherOnPath>(ctx.r4.u32), At<AiOther>(ctx.r5.u32));
}

// AiPath::ClampOffset
extern "C" GUEST_FUNC(sub_8213B9D8) {
  SBX_AI_FALLBACK(sub_8213B9D8)
  ClampOffset(PathIn(ctx.r3), At<AiPathEntry>(ctx.r4.u32), At<i32_be>(ctx.r5.u32), At<i32_be>(ctx.r6.u32));
}

// AiPath::ApplyCornerLines
extern "C" GUEST_FUNC(sub_8213BA48) {
  SBX_AI_FALLBACK(sub_8213BA48)
  ApplyCornerLines(PathIn(ctx.r3));
}

// AiPath::AdvanceCorners
extern "C" GUEST_FUNC(sub_8213BAA0) {
  SBX_AI_FALLBACK(sub_8213BAA0)
  AdvanceCorners(g, PathIn(ctx.r3), At<u16_be>(ctx.r4.u32));
}

// AiPath::NarrowBehind
extern "C" GUEST_FUNC(sub_8213BBC0) {
  SBX_AI_FALLBACK(sub_8213BBC0)
  NarrowBehind(PathIn(ctx.r3), At<AiPathEntry>(ctx.r4.u32), At<AiPathEntry>(ctx.r5.u32), At<f32_be>(ctx.r6.u32),
               At<f32_be>(ctx.r7.u32));
}

// AiPath::ChooseSideForOther
extern "C" GUEST_FUNC(sub_8213C1F8) {
  SBX_AI_FALLBACK(sub_8213C1F8)
  ChooseSideForOther(PathIn(ctx.r3), At<OtherOnPath>(ctx.r4.u32), At<AiOther>(ctx.r5.u32));
}

// AiPath::AvoidOthers
extern "C" GUEST_FUNC(sub_8213CFC0) {
  SBX_AI_FALLBACK(sub_8213CFC0)
  AvoidOthers(g, PathIn(ctx.r3));
}

// AiPath::FindSideSection
extern "C" GUEST_FUNC(sub_8213BFC0) {
  SBX_AI_FALLBACK(sub_8213BFC0)
  FindSideSection(g, PathIn(ctx.r3), At<u32_be>(ctx.r4.u32), At<Vector>(ctx.r5.u32), At<u32_be>(ctx.r6.u32));
}

// AiPath::SetRanges
extern "C" GUEST_FUNC(sub_8213C0E0) {
  SBX_AI_FALLBACK(sub_8213C0E0)
  SetRanges(PathIn(ctx.r3), At<i32_be>(ctx.r4.u32));
}

// AiPath::FollowTargets
extern "C" GUEST_FUNC(sub_8213C308) {
  SBX_AI_FALLBACK(sub_8213C308)
  FollowTargets(PathIn(ctx.r3));
}

// AiPath::ContinueLine
extern "C" GUEST_FUNC(sub_8213C438) {
  SBX_AI_FALLBACK(sub_8213C438)
  ContinueLine(PathIn(ctx.r3), At<AiPathEntry>(ctx.r4.u32), At<i32_be>(ctx.r5.u32), At<i32_be>(ctx.r6.u32));
}

// AiPath::DropOffRouteCorners
extern "C" GUEST_FUNC(sub_8213C538) {
  SBX_AI_FALLBACK(sub_8213C538)
  DropOffRouteCorners(PathIn(ctx.r3));
}

// AiPath::JoinCornerPair
extern "C" GUEST_FUNC(sub_8213C670) {
  SBX_AI_FALLBACK(sub_8213C670)
  JoinCornerPair(g, PathIn(ctx.r3), At<AiCorner>(ctx.r4.u32), At<AiCorner>(ctx.r5.u32));
}

// AiPath::ApproachCorner, CornerToEntry, CornerToApex and CornerToExit
extern "C" GUEST_FUNC(sub_8213C760) {
  SBX_AI_FALLBACK(sub_8213C760)
  ctx.r3.u64 = ApproachCorner(PathIn(ctx.r3), At<AiCorner>(ctx.r4.u32), At<i32_be>(ctx.r5.u32),
                              At<ptr<AiPathEntry>>(ctx.r6.u32));
}

extern "C" GUEST_FUNC(sub_8213C948) {
  SBX_AI_FALLBACK(sub_8213C948)
  ctx.r3.u64 = CornerToEntry(PathIn(ctx.r3), At<AiCorner>(ctx.r4.u32), At<i32_be>(ctx.r5.u32),
                             At<ptr<AiPathEntry>>(ctx.r6.u32));
}

extern "C" GUEST_FUNC(sub_8213CB00) {
  SBX_AI_FALLBACK(sub_8213CB00)
  ctx.r3.u64 = CornerToApex(PathIn(ctx.r3), At<AiCorner>(ctx.r4.u32), At<i32_be>(ctx.r5.u32),
                            At<ptr<AiPathEntry>>(ctx.r6.u32));
}

extern "C" GUEST_FUNC(sub_8213CC90) {
  SBX_AI_FALLBACK(sub_8213CC90)
  ctx.r3.u64 = CornerToExit(PathIn(ctx.r3), At<AiCorner>(ctx.r4.u32), At<i32_be>(ctx.r5.u32),
                            At<ptr<AiPathEntry>>(ctx.r6.u32));
}

// AiPath::BranchMasks
extern "C" GUEST_FUNC(sub_8213CE30) {
  SBX_AI_FALLBACK(sub_8213CE30)
  ctx.r3.u64 = BranchMasks(PathIn(ctx.r3));
}

// AiPath::PlanCorners
extern "C" GUEST_FUNC(sub_8213D0C0) {
  SBX_AI_FALLBACK(sub_8213D0C0)
  PlanCorners(PathIn(ctx.r3), At<AiPathEntry>(ctx.r4.u32), At<i32_be>(ctx.r5.u32), At<i32_be>(ctx.r6.u32));
}

// AiPath::AddCornersAt
extern "C" GUEST_FUNC(sub_8213D278) {
  SBX_AI_FALLBACK(sub_8213D278)
  AddCornersAt(g, PathIn(ctx.r3), At<AiPathEntry>(ctx.r4.u32));
}

// AiPath::KeepBranch
extern "C" GUEST_FUNC(sub_8213D3B8) {
  SBX_AI_FALLBACK(sub_8213D3B8)
  ctx.r3.u64 = KeepBranch(g, PathIn(ctx.r3), At<Place>(ctx.r4.u32), At<Place>(ctx.r5.u32), At<Vector>(ctx.r6.u32));
}

// AiPath::FollowLeaderBranch
extern "C" GUEST_FUNC(sub_8213D450) {
  SBX_AI_FALLBACK(sub_8213D450)
  FollowLeaderBranch(g, PathIn(ctx.r3));
}

// AiPath::Extend
extern "C" GUEST_FUNC(sub_8213D600) {
  SBX_AI_FALLBACK(sub_8213D600)
  Extend(g, PathIn(ctx.r3), At<Vector>(ctx.r4.u32));
}

// AiPath::LeftEntry
extern "C" GUEST_FUNC(sub_8213DA48) {
  SBX_AI_FALLBACK(sub_8213DA48)
  ctx.r3.u64 = LeftEntry(g, PathIn(ctx.r3), At<Vector>(ctx.r4.u32), At<AiPathEntry>(ctx.r5.u32));
}

// AiPath::DropPassed
extern "C" GUEST_FUNC(sub_8213DBE8) {
  SBX_AI_FALLBACK(sub_8213DBE8)
  DropPassed(g, PathIn(ctx.r3), At<Vector>(ctx.r4.u32));
}

// AiPath::PlanLine and AiPath::Update
extern "C" GUEST_FUNC(sub_8213DDB8) {
  SBX_AI_FALLBACK(sub_8213DDB8)
  PlanLine(PathIn(ctx.r3));
}

extern "C" GUEST_FUNC(sub_8213DE38) {
  SBX_AI_FALLBACK(sub_8213DE38)
  UpdatePath(g, PathIn(ctx.r3));
}

// AiPath::IsSlow
extern "C" GUEST_FUNC(sub_8213AB68) {
  SBX_AI_FALLBACK(sub_8213AB68)
  ctx.r3.u64 = PathIsSlow(PathIn(ctx.r3));
}

// AiPath::HasKind2Ahead
extern "C" GUEST_FUNC(sub_8213ABC8) {
  SBX_AI_FALLBACK(sub_8213ABC8)
  ctx.r3.u64 = PathHasKind2(PathIn(ctx.r3));
}

// AiCorner::ClearKind: returns r3 as passed.
extern "C" GUEST_FUNC(sub_8213B190) {
  SBX_AI_FALLBACK(sub_8213B190)
  At<AiCorner>(ctx.r3.u32)->kind = 0;
}

// AiPath::ClearCorners: returns r3 as passed.
extern "C" GUEST_FUNC(sub_8213B1A0) {
  SBX_AI_FALLBACK(sub_8213B1A0)
  ClearCorners(PathIn(ctx.r3));
}

// AiPath::Reset
extern "C" GUEST_FUNC(sub_8213BEB8) {
  SBX_AI_FALLBACK(sub_8213BEB8)
  ResetPath(PathIn(ctx.r3));
}

// AiPath::SetMode
extern "C" GUEST_FUNC(sub_8213BF78) {
  SBX_AI_FALLBACK(sub_8213BF78)
  SetPathMode(PathIn(ctx.r3), *At<u32_be>(ctx.r4.u32));
}

// AiPath::ResetFor
extern "C" GUEST_FUNC(sub_8213CF88) {
  SBX_AI_FALLBACK(sub_8213CF88)
  ResetPathFor(PathIn(ctx.r3), DriverIn(ctx.r4));
}

// AiSkill::Reset and AiSkill::Clear: returns r3 as passed.
extern "C" GUEST_FUNC(sub_8213DFA0) {
  SBX_AI_FALLBACK(sub_8213DFA0)
  ResetSkill(At<AiSkill>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8213E008) {
  SBX_AI_FALLBACK(sub_8213E008)
  ClearSkill(At<AiSkill>(ctx.r3.u32));
}

// AiSkill::Load
extern "C" GUEST_FUNC(sub_8213E038) {
  SBX_AI_FALLBACK(sub_8213E038)
  LoadSkill(At<AiSkill>(ctx.r3.u32));
}

// AiSkill::SetSource
extern "C" GUEST_FUNC(sub_8213E208) {
  SBX_AI_FALLBACK(sub_8213E208)
  SetSkillSource(At<AiSkill>(ctx.r3.u32), ctx.r4.u32);
}

// AiSkill::Update
extern "C" GUEST_FUNC(sub_8213E600) {
  SBX_AI_FALLBACK(sub_8213E600)
  ctx.r3.u64 = UpdateSkill(g, At<AiSkill>(ctx.r3.u32), DriverIn(ctx.r4));
}

// AiDriver::Reset
extern "C" GUEST_FUNC(sub_82139548) {
  SBX_AI_FALLBACK(sub_82139548)
  ResetDriver(DriverIn(ctx.r3));
}

// AiDriver::InitPath: returns r3 as passed.
extern "C" GUEST_FUNC(sub_821397E8) {
  SBX_AI_FALLBACK(sub_821397E8)
  InitDriver(DriverIn(ctx.r3));
}

// AiDrivers::DestroyRings
extern "C" GUEST_FUNC(sub_82139838) {
  SBX_AI_FALLBACK(sub_82139838)
  DestroyRings(g, ctx.r3.u32);
}

// AiDriver::UpdateLane
extern "C" GUEST_FUNC(sub_82143868) {
  SBX_AI_FALLBACK(sub_82143868)
  UpdateLane(g, DriverIn(ctx.r3));
}

// AiDriver::ReadCar
extern "C" GUEST_FUNC(sub_821438C0) {
  SBX_AI_FALLBACK(sub_821438C0)
  ctx.r3.u64 = ReadCar(DriverIn(ctx.r3));
}

// AiDriver::KeepsGapFrom
extern "C" GUEST_FUNC(sub_821439B8) {
  SBX_AI_FALLBACK(sub_821439B8)
  ctx.r3.u64 = KeepsGapFrom(DriverIn(ctx.r3), *At<i32_be>(ctx.r4.u32));
}

// AiDriver::SpeedOverDistance
extern "C" GUEST_FUNC(sub_82143A50) {
  SBX_AI_FALLBACK(sub_82143A50)
  const float distance = *At<f32_be>(ctx.r4.u32);
  ctx.f1.f64 = double(SpeedOverDistance(DriverIn(ctx.r3), &distance));
}

// AiDriver::PickTarget and PickTargetBehind
extern "C" GUEST_FUNC(sub_82143A88) {
  SBX_AI_FALLBACK(sub_82143A88)
  PickTarget(DriverIn(ctx.r3));
}

extern "C" GUEST_FUNC(sub_82143B28) {
  SBX_AI_FALLBACK(sub_82143B28)
  PickTargetBehind(DriverIn(ctx.r3));
}

// AiDriver::UpdateHalfWidth
extern "C" GUEST_FUNC(sub_82143BA0) {
  SBX_AI_FALLBACK(sub_82143BA0)
  UpdateHalfWidth(g, DriverIn(ctx.r3));
}

// AiDriver::AdjustForOther
extern "C" GUEST_FUNC(sub_82143C10) {
  SBX_AI_FALLBACK(sub_82143C10)
  AdjustForOther(DriverIn(ctx.r3), At<AiOther>(ctx.r4.u32), At<i32_be>(ctx.r5.u32));
}

// AiDriver::CornerFactor
extern "C" GUEST_FUNC(sub_82143D10) {
  SBX_AI_FALLBACK(sub_82143D10)
  ctx.f1.f64 = double(CornerFactor(DriverIn(ctx.r3), At<f32_be>(ctx.r4.u32), At<f32_be>(ctx.r5.u32)));
}

// Angle::Wrap
extern "C" GUEST_FUNC(sub_82143D78) {
  SBX_AI_FALLBACK(sub_82143D78)
  WrapAngle(At<f32_be>(ctx.r3.u32));
}

// AiOther::UpdateFlags
extern "C" GUEST_FUNC(sub_82143DC0) {
  SBX_AI_FALLBACK(sub_82143DC0)
  UpdateOtherFlags(At<AiOther>(ctx.r3.u32));
}

// AiOther::Update
extern "C" GUEST_FUNC(sub_82143E38) {
  SBX_AI_FALLBACK(sub_82143E38)
  UpdateOther(At<AiOther>(ctx.r3.u32), At<f32_be>(ctx.r4.u32), At<f32_be>(ctx.r5.u32));
}

// AiOther::Mirror
extern "C" GUEST_FUNC(sub_82143F80) {
  SBX_AI_FALLBACK(sub_82143F80)
  MirrorOther(At<AiOther>(ctx.r3.u32), At<AiOther>(ctx.r4.u32), At<f32_be>(ctx.r5.u32));
}

// AiOther::PlanReaction
extern "C" GUEST_FUNC(sub_82144010) {
  SBX_AI_FALLBACK(sub_82144010)
  PlanReaction(At<AiOther>(ctx.r3.u32), At<AiSkill>(ctx.r4.u32), At<f32_be>(ctx.r5.u32), ctx.r6.u32 != 0);
}

// AiDriver::ClearOthers: returns r3 as passed.
extern "C" GUEST_FUNC(sub_82144298) {
  SBX_AI_FALLBACK(sub_82144298)
  ClearOthers(DriverIn(ctx.r3));
}

// AiDriver::ResetOthers
extern "C" GUEST_FUNC(sub_82144330) {
  SBX_AI_FALLBACK(sub_82144330)
  ResetOthers(DriverIn(ctx.r3));
}

// AiDriver::CompareWith
extern "C" GUEST_FUNC(sub_821443F0) {
  SBX_AI_FALLBACK(sub_821443F0)
  CompareWith(g, DriverIn(ctx.r3), *At<i32_be>(ctx.r4.u32));
}

// AiDriver::ReactToOthers
extern "C" GUEST_FUNC(sub_82144558) {
  SBX_AI_FALLBACK(sub_82144558)
  ReactToOthers(g, DriverIn(ctx.r3), At<i32_be>(ctx.r4.u32));
}

// AiDriver::UpdateState2 to 5
extern "C" GUEST_FUNC(sub_821447D8) {
  SBX_AI_FALLBACK(sub_821447D8)
  UpdateState2(DriverIn(ctx.r3), At<f32_be>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82144958) {
  SBX_AI_FALLBACK(sub_82144958)
  UpdateState3(DriverIn(ctx.r3), At<f32_be>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82144AB0) {
  SBX_AI_FALLBACK(sub_82144AB0)
  UpdateState4(DriverIn(ctx.r3), At<f32_be>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82144C18) {
  SBX_AI_FALLBACK(sub_82144C18)
  UpdateState5(DriverIn(ctx.r3), At<f32_be>(ctx.r4.u32));
}

// AiDriver::IsSettled
extern "C" GUEST_FUNC(sub_82144C98) {
  SBX_AI_FALLBACK(sub_82144C98)
  ctx.r3.u64 = IsSettled(DriverIn(ctx.r3));
}

// AiDriver::IsFree
extern "C" GUEST_FUNC(sub_82144D48) {
  SBX_AI_FALLBACK(sub_82144D48)
  ctx.r3.u64 = IsFree(DriverIn(ctx.r3));
}

// AiDriver::ClearFollow
extern "C" GUEST_FUNC(sub_82144D98) {
  SBX_AI_FALLBACK(sub_82144D98)
  ClearFollow(DriverIn(ctx.r3));
}

// AiDriver::ClearCarState: returns r3 as passed.
extern "C" GUEST_FUNC(sub_82144E18) {
  SBX_AI_FALLBACK(sub_82144E18)
  ClearCarState(DriverIn(ctx.r3));
}

// AiDriver::UpdateAgainstPlayer
extern "C" GUEST_FUNC(sub_82144E98) {
  SBX_AI_FALLBACK(sub_82144E98)
  UpdateAgainstPlayer(g, DriverIn(ctx.r3));
}

// AiDriver::ResetFollow
extern "C" GUEST_FUNC(sub_82145048) {
  SBX_AI_FALLBACK(sub_82145048)
  ResetFollow(DriverIn(ctx.r3));
}

// AiDriver::ReadVehicle
extern "C" GUEST_FUNC(sub_82145080) {
  SBX_AI_FALLBACK(sub_82145080)
  ReadVehicle(g, DriverIn(ctx.r3), At<Slice>(ctx.r4.u32));
}

// AiDriver::ReadVehicleOwnSlice
extern "C" GUEST_FUNC(sub_82145260) {
  SBX_AI_FALLBACK(sub_82145260)
  ReadVehicleOwnSlice(g, DriverIn(ctx.r3));
}

// AiDriver::DriveCar
extern "C" GUEST_FUNC(sub_8215D5C8) {
  SBX_AI_FALLBACK(sub_8215D5C8)
  const uint32_t input = ctx.r3.u32;
  DriveCar(g, At<CarInput>(input), ctx.r4.s32, ctx.r5.s32);
  ctx.r3.u64 = input;
}
