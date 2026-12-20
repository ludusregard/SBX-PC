// Race mode 2's camera zones: eight route ranges
// on the course, each with a speed, a side of the route's line and a point.
// When the followed car crosses into one above its speed and on its side,
// the zone is set off (its index and stage words in the race mode member,
// which race_camera.cpp's camera step reads); it ends when the car leaves.

#include "base/settings.h"
#include "game/course_tables.h"
#include "game/game_modes.h"
#include "game/race_camera.h"
#include "game/table_refs.h"
#include "game/track_zones.h"
#include "game/vehicle.h"
#include "game/vehicle_accessors.h"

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

// The zones' set-ups are FreeRunCameraZones' rows (game/course_tables.h): the
// start on the route, the sections that don't count (0 none), the speed, side
// and point (the original's floats from 0x82012170 to 0x820121C0, 0x82002940).
// Where the original's frame holds each zone's start:
constexpr uint32_t kStartLocals[kZones] = {84, 100, 92, 108, 80, 88, 96, 104};

constexpr float kZoneWord = 3.0f;     // 0x820021A4
constexpr float kOne = 1.0f;          // 0x82000A20
constexpr float kZero = 0.0f;         // 0x82000A24
constexpr uint32_t kSetUpFrame = 592;

// The car's route place (Vehicle::Identity's + 4).
const RoutePoint* CarPlace(Guest& g, uint32_t vehicle) {
  return At<RoutePoint>(AddressOf(game::VehicleRoutePosition(At<game::Vehicle>(vehicle))) +
                        4);  // Vehicle::Identity
}

bool UpdateCrossing(Guest& g, Block1104* zone, const RoutePoint* place) {
  return game::RouteRangeUpdateCrossing(g, &zone->range, place);  // RouteRange::UpdateCrossing
}

}  // namespace

// The camera zones' set-up (sub_82290970): the zones built, nothing set off,
// `vehicle` followed.
void RaceModeZonesSetUp(Guest& g, Block1104* zones, uint32_t vehicle) {
  guest::StackFrame frame(g.ctx, kSetUpFrame);
  for (int32_t i = 0; i < kZones; i++) {
    const game::FreeRunCameraZoneRow& setup = game::tables::kFreeRunCameraZones[uint32_t(i)];
    Block1104* zone = &zones[i];
    RoutePoint* start = At<RoutePoint>(frame.Local(kStartLocals[i]));
    start->section = setup.start.section;
    start->slice = setup.start.slice;
    game::RouteRangeInitAt(&zone->range, start);  // RouteRange::InitAt
    zone->range.include_beside = 0;
    for (const guest::i32_be& section : setup.excluded) {
      if (section != 0) {
        game::RouteRangeExclude(&zone->range, int32_t(section));  // RouteRange::Exclude
      }
    }
    zone->side = uint32_t(setup.side);
    zone->unknown_1064 = float(setup.speed);
    zone->unknown_1072 = Vector{float(setup.point[0]), float(setup.point[1]), float(setup.point[2]), kOne};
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
  g.ctx.fpscr.disableFlushMode();  // As the game's call.
  RaceModeMember* member = MemberOfZones(zones);
  const Viewport* viewport = At<Viewports>(*At<u32_be>(kViewports))->players[0];
  if (member->unknown_77368 == 0) {
    for (int32_t i = 0; i < kZones; i++) {
      Block1104* zone = &zones[i];
      if (!UpdateCrossing(g, zone, CarPlace(g, member->unknown_77372))) {
        continue;
      }
      const double speed = double(game::VehicleSpeedKmh(g,  // Vehicle::GetSpeedKmh
                                                        At<game::Vehicle>(member->unknown_77372)));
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
  GUEST_FUNC_PROLOGUE();                     \
  Guest g(ctx, base);

// r3 the member's zones, r4 the followed vehicle.
extern "C" GUEST_FUNC(sub_82290970) {
  SBX_RACE_MODE_ZONES_FALLBACK(sub_82290970)
  game::RaceModeZonesSetUp(g, At<Block1104>(ctx.r3.u32), ctx.r4.u32);
}

// r3 the zones, r4 the zone's index; 1 when the car is on its side.
extern "C" GUEST_FUNC(sub_82290918) {
  SBX_RACE_MODE_ZONES_FALLBACK(sub_82290918)
  ctx.r3.u64 = game::RaceModeZoneSideMatches(At<Block1104>(ctx.r3.u32), int32_t(ctx.r4.u32)) ? 1 : 0;
}

// r3 the zones.
extern "C" GUEST_FUNC(sub_82290E38) {
  SBX_RACE_MODE_ZONES_FALLBACK(sub_82290E38)
  game::RaceModeZonesTick(g, At<Block1104>(ctx.r3.u32));
}
