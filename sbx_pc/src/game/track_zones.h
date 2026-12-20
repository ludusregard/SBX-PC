// The 70 route stretches the player's car is checked against each tick, for
// the HUD's road names and signs.

#pragma once

#include "game/fixed_list.h"
#include "game/guest_types.h"
#include "game/track_route.h"

namespace game {

using guest::i16_be;
using guest::i32_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

using RoutePoint = track_route::Place;

struct RouteRange {
  enum State : uint32_t { kOff = 0, kNotOnIt = 1, kOnIt = 2 };

  u32_be state;
  RoutePoint start;
  RoutePoint end;
  FixedList<64, i32_be> forks;     // Sections to take where the route forks.
  FixedList<64, i32_be> excluded;  // Sections that don't count.
  u32_be include_beside;           // Sections beside the route count too.
};
GUEST_SIZE(RouteRange, 1064);
GUEST_OFFSET(RouteRange, forks, 12);
GUEST_OFFSET(RouteRange, excluded, 536);

struct Zone {
  u32_be vtable;
  FixedList<16, RouteRange> ranges;
  u32_be index;
  u32_be vehicle;  // A vehicle handle (Vehicle::Get).
  u32_be inside;
};
GUEST_SIZE(Zone, 17116);
GUEST_OFFSET(Zone, index, 17104);

struct TrackZones {
  static constexpr int kZones = 70;

  FixedList<128, ptr<Zone>> list;
  Zone zones[kZones];
};
GUEST_SIZE(TrackZones, 1199156);  // What TrackZones::Create allocates.
GUEST_OFFSET(TrackZones, zones, 1036);
constexpr uint32_t kTrackZones = 0x8280F1F4;  // Holds the zones' owner.

void TrackZonesDestroy(guest::Guest& g);  // sub_822888E8
void TrackZonesCreate(guest::Guest& g);   // sub_8228BB70
// TrackZones::Update (sub_82289118): each zone's virtual Update.
void TrackZonesUpdate(guest::Guest& g, TrackZones* zones);
// TrackZones::IsInside (sub_822891B8): the zone's virtual IsInside's answer.
uint32_t TrackZonesIsInside(guest::Guest& g, TrackZones* zones, uint32_t zone);
// RouteRange::InitAt (sub_820FE090): from `start`, no end yet; Exclude
// (sub_820FE988): a section that doesn't count; UpdateCrossing (sub_820FE9B8).
void RouteRangeInitAt(RouteRange* range, const RoutePoint* start);
void RouteRangeExclude(RouteRange* range, int32_t section);
bool RouteRangeUpdateCrossing(guest::Guest& g, RouteRange* range, const RoutePoint* point);
void RouteRangeAddBranch(RouteRange* range, int32_t section);
void RouteRangeInit(RouteRange* range, RoutePoint start, RoutePoint end);
uint32_t RacerVehicle(guest::Guest& g, uint32_t number);
uint32_t RouteRangeTest(RouteRange* range, RoutePoint point);
bool RouteRangeUpdate(RouteRange* range, RoutePoint point);

}  // namespace game
