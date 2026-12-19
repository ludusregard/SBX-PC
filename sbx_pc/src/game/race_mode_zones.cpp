// Race mode 2's camera zones (--native_race_mode_zones): eight route ranges
// on the course, each with a speed, a side of the route's line and a point.
// When the followed car crosses into one above its speed and on its side,
// the zone is set off (its index and stage words in the race mode member,
// which race_camera.cpp's camera step reads); it ends when the car leaves.

#include "base/settings.h"
#include "game/game_modes.h"
#include "game/race_camera.h"
#include "game/vehicle.h"

SBX_SETTING_BOOL(native_race_mode_zones, true, "Overrides", "Race",
                 "Race mode 2's camera zones.");

namespace game {

namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;

constexpr int32_t kZones = 8;

// The zones are the member's unknown_68528; their state words follow them.
RaceModeMember* MemberOfZones(Block1104* zones) {
  _Pragma("clang diagnostic push");
  _Pragma("clang diagnostic ignored \"-Winvalid-offsetof\"");
  constexpr uint32_t kZonesOffset = offsetof(RaceModeMember, unknown_68528);
  _Pragma("clang diagnostic pop");
  return At<RaceModeMember>(AddressOf(zones) - kZonesOffset);
}

// A zone's set-up: its start on the route, the sections that don't count,
// its speed, side and point.
struct ZoneSetUp {
  int16_t section;
  int16_t slice;
  int32_t excluded[2];  // 0 for none.
  float speed;
  uint32_t side;
  float x, y, z;
  uint32_t record_local;  // Where the original's frame holds the start.
};

constexpr float kSpeed = 200.0f;      // 0x8200275C
constexpr float kFastSpeed = 250.0f;  // 0x82002A00
constexpr float kZoneWord = 3.0f;     // 0x820021A4
constexpr float kOne = 1.0f;          // 0x82000A20
constexpr float kZero = 0.0f;         // 0x82000A24

// The course's zones (the floats from 0x82012170 to 0x820121C0, 0x82002940).
constexpr ZoneSetUp kZoneSetUps[kZones] = {
    {249, 71, {0, 0}, kSpeed, 0, -2622.860107421875f, 24.887800216674805f, 889.1799926757812f, 84},
    {278, 47, {0, 0}, kSpeed, 0, -1291.47998046875f, kZero, -2545.72998046875f, 100},
    {283, 41, {280, 282}, kSpeed, 1, -523.0130004882812f, kZero, -1202.489990234375f, 92},
    {223, 0, {0, 0}, kSpeed, 1, -608.3880004882812f, 1.4375f, -1535.56005859375f, 108},
    {204, 48, {0, 0}, kFastSpeed, 0, -2840.010009765625f, 18.125f, -4333.68994140625f, 80},
    {222, 15, {221, 0}, kSpeed, 0, -554.6129760742188f, 0.25f, -1271.18994140625f, 88},
    {54, 78, {0, 0}, kSpeed, 1, -4884.10986328125f, 34.249900817871094f, -836.1519775390625f, 96},
    {56, 102, {0, 0}, kFastSpeed, 0, -9055.1796875f, 48.499900817871094f, -480.2980041503906f, 104},
};
constexpr uint32_t kSetUpFrame = 592;

// The car's route place (Vehicle::Identity's + 4).
const RoutePoint* CarPlace(Guest& g, uint32_t vehicle) {
  return At<RoutePoint>(g.Call(sub_820BFFA0, vehicle) + 4);  // Vehicle::Identity
}

bool UpdateCrossing(Guest& g, Block1104* zone, const RoutePoint* place) {
  return g.Call(sub_820FE9B8, &zone->range, place) != 0;  // RouteRange::UpdateCrossing
}

}  // namespace

// The camera zones' set-up (sub_82290970): the zones built, nothing set off,
// `vehicle` followed.
void RaceModeZonesSetUp(Guest& g, Block1104* zones, uint32_t vehicle) {
  guest::StackFrame frame(g.ctx, kSetUpFrame);
  for (int32_t i = 0; i < kZones; i++) {
    const ZoneSetUp& setup = kZoneSetUps[i];
    Block1104* zone = &zones[i];
    RoutePoint* start = At<RoutePoint>(frame.Local(setup.record_local));
    start->section = setup.section;
    start->slice = setup.slice;
    g.Call(sub_820FE090, &zone->range, start);  // RouteRange::InitAt
    zone->range.include_beside = 0;
    for (int32_t section : setup.excluded) {
      if (section != 0) {
        g.Call(sub_820FE988, &zone->range, section);  // RouteRange::Exclude
      }
    }
    zone->side = setup.side;
    zone->unknown_1064 = setup.speed;
    zone->unknown_1072 = Vector{setup.x, setup.y, setup.z, kOne};
    zone->unknown_1088 = kZoneWord;
  }
  RaceModeMember* member = MemberOfZones(zones);
  member->unknown_77360 = -1;
  member->unknown_77372 = vehicle;
  member->unknown_77364 = 0;
  member->unknown_77368 = 0;
  member->zone_ticks = 0;
}

// The car is on the zone's side of the route's line (sub_82290918).
bool RaceModeZoneSideMatches(Block1104* zones, int32_t index) {
  const RaceModeMember* member = MemberOfZones(zones);
  const Vehicle* car = At<Vehicle>(member->unknown_77372);
  const uint32_t side = zones[index].side;
  if (side == 0) {
    return car->track_state.across < kZero;
  }
  if (side == 1) {
    return !(car->track_state.across < kZero);
  }
  return false;
}

// The camera zones' tick (sub_82290E38): with none set off, the first zone
// the car crosses into, above its speed and on its side, is set off (stage
// 1, or 2 in viewport mode 4); a set-off zone's stages run on (stage 3
// counts 90 ticks) and the zone ends when the car leaves it.
void RaceModeZonesTick(Guest& g, Block1104* zones) {
  RaceModeMember* member = MemberOfZones(zones);
  const Viewport* viewport = At<Viewports>(*At<u32_be>(kViewports))->players[0];
  if (member->unknown_77368 == 0) {
    for (int32_t i = 0; i < kZones; i++) {
      Block1104* zone = &zones[i];
      if (!UpdateCrossing(g, zone, CarPlace(g, member->unknown_77372))) {
        continue;
      }
      g.Call(sub_820BFF60, uint32_t(member->unknown_77372));  // Vehicle::GetSpeedKmh
      const double speed = g.ctx.f1.f64;
      if (!(speed > double(float(zone->unknown_1064)))) {
        continue;
      }
      if (!RaceModeZoneSideMatches(zones, i)) {
        continue;
      }
      member->unknown_77360 = i;
      member->unknown_77368 = 1;
      member->unknown_77364 = 1;
      if (viewport->mode == 4) {
        member->unknown_77364 = 2;
        member->zone_ticks = 0;
      }
      return;
    }
    return;
  }
  if (member->unknown_77368 != 1) {
    return;
  }
  Block1104* zone = &zones[int32_t(member->unknown_77360)];
  switch (int32_t(uint32_t(member->unknown_77364))) {
    case 0:
      if (!UpdateCrossing(g, zone, CarPlace(g, member->unknown_77372))) {
        member->unknown_77360 = -1;
        member->unknown_77368 = 0;
      }
      break;
    case 1:
      member->unknown_77364 = 0;
      break;
    case 2:
      member->unknown_77364 = 3;
      break;
    case 3:
      if (member->zone_ticks >= 90) {
        member->zone_ticks = 0;
        member->unknown_77364 = 4;
      } else {
        member->zone_ticks = member->zone_ticks + 1;
      }
      break;
    case 4:
      member->unknown_77364 = 0;
      break;
    default:
      break;
  }
}

}  // namespace game

namespace {

using game::Block1104;
using guest::At;
using guest::Guest;

}  // namespace

#define SBX_RACE_MODE_ZONES_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();                       \
  if (!SBX_GET(native_race_mode_zones)) {    \
    __imp__##name(ctx, base);                \
    return;                                  \
  }                                          \
  Guest g(ctx, base);

// r3 the member's zones, r4 the followed vehicle.
extern "C" REX_FUNC(sub_82290970) {
  SBX_RACE_MODE_ZONES_FALLBACK(sub_82290970)
  game::RaceModeZonesSetUp(g, At<Block1104>(ctx.r3.u32), ctx.r4.u32);
}

// r3 the zones, r4 the zone's index; 1 when the car is on its side.
extern "C" REX_FUNC(sub_82290918) {
  SBX_RACE_MODE_ZONES_FALLBACK(sub_82290918)
  ctx.r3.u64 = game::RaceModeZoneSideMatches(At<Block1104>(ctx.r3.u32), int32_t(ctx.r4.u32)) ? 1 : 0;
}

// r3 the zones.
extern "C" REX_FUNC(sub_82290E38) {
  SBX_RACE_MODE_ZONES_FALLBACK(sub_82290E38)
  ctx.fpscr.disableFlushMode();
  game::RaceModeZonesTick(g, At<Block1104>(ctx.r3.u32));
}
