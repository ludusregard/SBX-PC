// Track zones.
//
// The game hardcodes each zone's ranges in its own set-up function; here they're
// one table (kZoneRanges, checked against the image) added by SetUpZone.

#include "game/track_zones.h"
#include "base/settings.h"
#include "game/memory.h"
#include "game/race_setup.h"
#include "game/vehicle.h"
#include "game/vehicle_accessors.h"
#include "renderer/buffers.h"

namespace {
using game::RouteRangeUpdate;
using game::RouteRangeTest;
using game::RacerVehicle;
using game::RouteRangeInit;
using game::RouteRangeAddBranch;

using game::FixedList;
using game::RoutePoint;
using game::RouteRange;
using game::TrackZones;
using game::Zone;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

// Slices counted along a range's path by the last OnPath.
constexpr uint32_t kSlicesCounted = 0x825F31FC;
constexpr uint32_t kRacersFirst = 717;  // RaceRacers::racers, in words.
// One class per zone, 12 bytes apart.
constexpr uint32_t kZoneVtables = 0x820117C0;
constexpr uint32_t kRaceData = 0x826B580C;
constexpr uint32_t kSecondCarModel = 0x826B72E0;  // Flags at word 1.
constexpr uint32_t kCreateFrameBytes = 240;  // TrackZones::Create's stack frame.


using RouteSection = game::track_route::Section;
// Links 6 to 9.
constexpr int kBeside = RouteSection::kLeft;

const RouteSection* Section(int32_t number) {
  return At<game::track_route::Route>(game::track_route::kRoute)->SectionAt(uint16_t(number));
}

// RouteRange::ToNeighbor: false when the slice ends up below 0 (out is still written).
bool ToNeighbor(RoutePoint* out, int16_t section, RoutePoint point) {
  const RouteSection* from = Section(point.section);
  const RouteSection* to = Section(section);
  bool shared = false;
  for (int i = 0; i < 2; i++) {
    for (int j = 0; j < 2; j++) {
      const int16_t a = from->links[i].section, b = to->links[j].section;
      if (a != -1 && b != -1 && a == b) {
        shared = true;
      }
    }
  }
  int32_t slice = point.slice;
  bool ok = true;
  if (shared && from->slice_count != to->slice_count) {
    slice = slice - from->slice_count + to->slice_count;
    ok = slice >= 0;
  }
  out->section = section;
  out->slice = int16_t(slice);
  return ok;
}

// RouteRange::WithinEnds
bool WithinEnds(RouteRange* range, RoutePoint point) {
  const RoutePoint start = range->start, end = range->end;
  const int16_t on = point.section;
  const int16_t slice = point.slice;
  bool after_start = !(start.section == on && start.slice > slice);
  bool before_end = !(end.section == on && end.slice < slice);
  if (range->include_beside != 0) {
    const RouteSection* start_section = Section(start.section);
    const RouteSection* end_section = Section(end.section);
    for (int k = 0; k < 4; k++) {
      RoutePoint a{start_section->links[kBeside + k].section, -1};
      RoutePoint b{end_section->links[kBeside + k].section, -1};
      if (a.section != -1 && ToNeighbor(&a, a.section, start)) {
        if (a.section == on && a.slice > slice) {
          after_start = false;
        }
        // Game quirk kept: b isn't moved yet here, so any slice from 0 on counts as past it.
        if (b.section == on && slice > -1) {
          before_end = false;
        }
      }
      if (b.section != -1 && ToNeighbor(&b, b.section, end)) {
        if (a.section == on && a.slice > slice) {
          after_start = false;
        }
        if (b.section == on && b.slice < slice) {
          before_end = false;
        }
      }
    }
  }
  return after_start && before_end;
}

// RouteRange::OnPath: also counts slices along the way into kSlicesCounted.
uint32_t OnPath(RouteRange* range, RoutePoint point) {
  if (range->state == RouteRange::kOff) {
    return RouteRange::kOff;
  }
  u32_be* counted = At<u32_be>(kSlicesCounted);
  *counted = uint32_t(int32_t(point.slice));
  const int16_t on = point.section;
  const int16_t end = range->end.section;
  int16_t at = range->start.section;
  if (on == at) {
    return WithinEnds(range, point) ? RouteRange::kOnIt : RouteRange::kNotOnIt;
  }
  if (end == at) {
    return RouteRange::kNotOnIt;
  }
  uint32_t result = RouteRange::kNotOnIt;
  for (;;) {
    const RouteSection* section = Section(at);
    const int16_t was = at;
    if (on == at && WithinEnds(range, point)) {
      result = RouteRange::kOnIt;
    }
    *counted = *counted + uint32_t(int32_t(section->slice_count));

    int links = 0;
    for (int i = 0; i < 3; i++) {
      const int16_t next = section->links[RouteSection::kForward + i].section;
      if (on == next) {
        if (WithinEnds(range, point)) {
          result = RouteRange::kOnIt;
        }
        break;
      }
      if (next != -1) {
        links++;
      }
    }
    if (result == RouteRange::kOnIt) {
      return result;
    }

    if (links == 1) {
      int i = 0;
      while (i < 3 && section->links[i].section == -1) {
        i++;
      }
      if (i == 3) {
        return result;
      }
      at = section->links[i].section;
    } else if (links > 1) {
      // A fork: the last link listed in forks wins.
      int16_t previous = -1;
      for (int i = 0; i < 3; i++) {
        if (at == previous) {
          break;
        }
        previous = section->links[i].section;
        if (range->forks.Contains(previous)) {
          at = previous;
        }
      }
    } else {
      return result;
    }
    if (was == at || end == at) {
      return result;
    }
  }
}



// Zone::Update
void UpdateZone(Guest& g, Zone* zone) {
  const game::RoutePosition* position =
      game::VehicleRoutePosition(At<game::Vehicle>(zone->vehicle));  // Vehicle::Identity
  const RoutePoint point{int16_t(position->section), int16_t(position->slice)};
  zone->inside = 0;
  for (uint32_t i = 0; i < uint32_t(int32_t(zone->ranges.count)); i++) {
    if (RouteRangeUpdate(zone->ranges.ItemAtPosition(i), point)) {
      zone->inside = 1;
      break;
    }
  }
}

Zone* ZoneAt(TrackZones* zones, uint32_t position) {
  return *zones->list.ItemAtPosition(position);
}

// --- The set-ups ---



// ZoneRanges::Insert
RouteRange* InsertRange(Guest& g, FixedList<16, RouteRange>* list, const RouteRange* range,
                        uint32_t position) {
  list->Link(int16_t(position));
  RouteRange* copy = list->ItemAtPosition(position);
  renderer::Memcpy(g, AddressOf(copy), AddressOf(range), uint32_t(sizeof(RouteRange)));  // memcpy
  return copy;
}

// Zone::Reset
void ResetZone(Zone* zone, uint32_t index, uint32_t vehicle) {
  zone->ranges.Reset();
  zone->index = index;
  zone->inside = 0;
  zone->vehicle = vehicle;
}

// A zone's set-up: its class's first virtual function and its stack frame size
// (the range it builds sits at +96).
struct ZoneSetUp {
  uint32_t function;
  uint32_t frame_bytes;
};

// By class (kZoneVtables + 12 * class).
constexpr ZoneSetUp kZoneSetUps[TrackZones::kZones] = {
    {0x82289208, 1184},  // 0
    {0x82289270, 1184},  // 1
    {0x822892D8, 1184},  // 2
    {0x82289340, 1184},  // 3
    {0x822893A8, 1184},  // 4
    {0x82289410, 1184},  // 5
    {0x82289478, 1184},  // 6
    {0x822894E0, 1184},  // 7
    {0x82289548, 1184},  // 8
    {0x822895B0, 1184},  // 9
    {0x82289618, 1184},  // 10
    {0x82289680, 1184},  // 11
    {0x822896E8, 1184},  // 12
    {0x82289750, 1184},  // 13
    {0x822897B8, 1184},  // 14
    {0x82289820, 1184},  // 15
    {0x82289888, 1184},  // 16
    {0x822898F0, 1184},  // 17
    {0x82289958, 1184},  // 18
    {0x822899C0, 1184},  // 19
    {0x82289A28, 1184},  // 20
    {0x82289A90, 1184},  // 21
    {0x82289AF8, 1184},  // 22
    {0x82289B60, 1184},  // 23
    {0x82289BC8, 1184},  // 24
    {0x82289C30, 1184},  // 25
    {0x82289C98, 1184},  // 26
    {0x82289D00, 1184},  // 27
    {0x82289D68, 1184},  // 28
    {0x82289DD0, 1184},  // 29
    {0x82289E38, 1184},  // 30
    {0x82289EA0, 1184},  // 31
    {0x82289F08, 1184},  // 32
    {0x82289FB0, 1184},  // 33
    {0x8228A058, 1184},  // 34
    {0x8228A100, 1184},  // 35
    {0x8228A168, 1184},  // 36
    {0x8228A208, 1200},  // 37
    {0x8228A3B0, 1184},  // 38
    {0x8228A458, 1216},  // 39
    {0x8228A608, 1184},  // 40
    {0x8228A6B0, 1184},  // 41
    {0x8228A758, 1184},  // 42
    {0x8228A800, 1200},  // 43
    {0x8228A9A8, 1184},  // 44
    {0x8228AA50, 1184},  // 45
    {0x8228AAF8, 1184},  // 46
    {0x8228AB60, 1200},  // 47
    {0x8228AC58, 1200},  // 48
    {0x8228AD50, 1184},  // 49
    {0x8228ADF0, 1200},  // 50
    {0x8228AF90, 1184},  // 51
    {0x8228B048, 1184},  // 52
    {0x8228B0E8, 1216},  // 53
    {0x8228B1D0, 1184},  // 54
    {0x8228B238, 1184},  // 55
    {0x8228B298, 1184},  // 56
    {0x8228B340, 1184},  // 57
    {0x8228B3E8, 1184},  // 58
    {0x8228B450, 1184},  // 59
    {0x8228B4B8, 1184},  // 60
    {0x8228B578, 1184},  // 61
    {0x8228B620, 1184},  // 62
    {0x8228B6D0, 1184},  // 63
    {0x8228B778, 1184},  // 64
    {0x8228B7E0, 1184},  // 65
    {0x8228B880, 1184},  // 66
    {0x8228B938, 1184},  // 67
    {0x8228B9D8, 1184},  // 68
    {0x8228BA88, 1216},  // 69
};

struct ZoneRange {
  static constexpr int16_t kNoFork = -1;
  struct End {
    int16_t section;
    int16_t slice;
    RoutePoint Point() const { return RoutePoint{section, slice}; }
  };

  uint8_t zone;
  End start;
  End end;
  int16_t fork = kNoFork;
};

// Every zone's ranges in its set-up's order (RouteRange::Init's ends,
// RouteRange::AddBranch's section).
constexpr ZoneRange kZoneRanges[] = {
    {0, {248, 0}, {248, 43}},
    {1, {186, 113}, {183, 25}},
    {2, {287, 4}, {288, 23}},
    {3, {288, 24}, {289, 24}},
    {4, {224, 112}, {178, 31}},
    {5, {119, 43}, {125, 21}},
    {6, {115, 52}, {116, 23}},
    {7, {95, 10}, {97, 17}},
    {8, {139, 10}, {139, 51}},
    {9, {109, 40}, {91, 41}},
    {10, {6, 12}, {6, 53}},
    {11, {9, 69}, {9, 108}},
    {12, {2, 17}, {2, 25}},
    {13, {270, 52}, {272, 21}},
    {14, {206, 1}, {207, 17}},
    {15, {25, 9}, {26, 15}},
    {16, {265, 5}, {265, 45}},
    {17, {199, 1}, {200, 25}},
    {18, {260, 40}, {261, 23}},
    {19, {203, 127}, {171, 17}},
    {20, {46, 17}, {47, 17}},
    {21, {252, 94}, {253, 17}},
    {22, {194, 22}, {174, 17}},
    {23, {76, 89}, {83, 19}},
    {24, {30, 683}, {29, 19}},
    {25, {56, 210}, {57, 25}},
    {26, {276, 81}, {277, 23}},
    {27, {219, 77}, {220, 19}},
    {28, {140, 19}, {142, 9}},
    {29, {14, 99}, {16, 0}},
    {30, {33, 5}, {35, 13}},
    {31, {72, 104}, {73, 11}},
    {32, {246, 39}, {246, 87}},
    {32, {181, 88}, {182, 14}},
    {33, {246, 88}, {247, 26}},
    {33, {181, 25}, {181, 87}},
    {34, {248, 0}, {249, 68}},
    {34, {186, 113}, {185, 25}},
    {35, {249, 69}, {250, 53}},
    {36, {251, 14}, {251, 93}},
    {36, {186, 40}, {186, 80}},
    {37, {252, 94}, {256, 15}},
    {37, {252, 94}, {242, 25}, 239},
    {37, {194, 22}, {191, 20}, 188},
    {37, {194, 22}, {177, 25}, 174},
    {37, {76, 89}, {82, 28}, 79},
    {37, {76, 89}, {257, 0}, 83},
    {38, {258, 1}, {258, 155}},
    {38, {193, 55}, {194, 21}},
    {39, {260, 40}, {263, 17}, 261},
    {39, {260, 40}, {237, 15}, 235},
    {39, {203, 127}, {197, 25}, 195},
    {39, {203, 127}, {173, 14}, 171},
    {39, {46, 17}, {49, 26}, 47},
    {39, {46, 17}, {52, 15}, 50},
    {40, {264, 45}, {264, 120}},
    {40, {202, 5}, {203, 77}},
    {41, {265, 5}, {267, 17}},
    {41, {199, 1}, {202, 6}},
    {42, {269, 74}, {269, 236}},
    {42, {204, 119}, {205, 21}},
    {43, {270, 52}, {274, 31}},
    {43, {270, 52}, {234, 9}, 232},
    {43, {206, 1}, {209, 20}, 207},
    {43, {206, 1}, {1, 2}, 168},
    {43, {25, 9}, {24, 22}, 22},
    {43, {25, 9}, {28, 30}, 26},
    {44, {276, 81}, {277, 23}},
    {44, {210, 0}, {210, 131}},
    {45, {278, 80}, {279, 21}},
    {45, {215, 5}, {217, 18}},
    {46, {223, 41}, {212, 3}},
    {47, {280, 15}, {280, 55}},
    {47, {281, 15}, {281, 55}},
    {47, {221, 51}, {223, 40}},
    {47, {222, 51}, {223, 40}},
    {48, {282, 0}, {285, 11}},
    {48, {283, 0}, {285, 11}},
    {48, {219, 77}, {221, 50}},
    {48, {219, 77}, {222, 50}},
    {49, {286, 0}, {286, 50}},
    {49, {219, 24}, {219, 55}},
    {50, {287, 4}, {290, 7}, 288},
    {50, {287, 4}, {245, 9}, 243},
    {50, {225, 17}, {227, 13}},
    {50, {178, 17}, {180, 9}},
    {50, {119, 43}, {124, 14}, 122},
    {50, {119, 43}, {127, 28}, 125},
    {51, {290, 8}, {291, 14}},
    {51, {224, 112}, {94, 25}, 243},
    {52, {291, 15}, {291, 80}},
    {52, {224, 75}, {224, 110}},
    {53, {115, 52}, {119, 3}, 113},
    {53, {95, 10}, {103, 17}, 96},
    {53, {95, 10}, {103, 17}, 97},
    {54, {115, 20}, {115, 51}},
    {55, {0, 0}, {0, 0}},
    {56, {113, 37}, {114, 97}},
    {56, {105, 145}, {106, 36}},
    {57, {112, 232}, {113, 36}},
    {57, {107, 10}, {107, 78}},
    {58, {107, 288}, {107, 348}},
    {59, {111, 112}, {111, 257}},
    {60, {139, 10}, {146, 12}, 142},
    {60, {109, 40}, {93, 13}, 91},
    {61, {151, 1}, {152, 45}},
    {61, {161, 55}, {161, 149}},
    {62, {6, 12}, {8, 69}},
    {62, {9, 69}, {11, 16}},
    {63, {5, 20}, {5, 90}},
    {63, {12, 80}, {13, 70}},
    {64, {17, 27}, {19, 13}},
    {65, {30, 205}, {30, 292}},
    {65, {45, 374}, {45, 504}},
    {66, {30, 683}, {34, 20}, 31},
    {66, {38, 0}, {44, 35}},
    {67, {55, 258}, {55, 476}},
    {67, {75, 271}, {75, 379}},
    {68, {56, 75}, {56, 181}},
    {68, {72, 104}, {74, 20}, 73},
    {69, {56, 210}, {58, 35}, 57},
    {69, {67, 56}, {72, 10}, 69},
    {69, {67, 56}, {72, 10}, 70},
};

const ZoneSetUp* FindSetUp(uint32_t function) {
  for (const ZoneSetUp& setup : kZoneSetUps) {
    if (setup.function == function) {
      return &setup;
    }
  }
  return nullptr;
}

// ZoneN::Setup: as in the game, each range is built at the set-up's frame + 96
// and copied in whole, so unfilled list slots carry what the stack held there.
void SetUpZone(Guest& g, Zone* zone, const ZoneSetUp& setup, uint32_t index, uint32_t vehicle) {
  const uint8_t number = uint8_t(&setup - kZoneSetUps);
  ResetZone(zone, index, vehicle);
  guest::StackFrame frame(g.ctx, setup.frame_bytes);
  RouteRange* work = At<RouteRange>(frame.Local(96));
  for (const ZoneRange& range : kZoneRanges) {
    if (range.zone != number) {
      continue;
    }
    RouteRangeInit(work, range.start.Point(), range.end.Point());
    if (range.fork != ZoneRange::kNoFork) {
      RouteRangeAddBranch(work, range.fork);
    }
    InsertRange(g, &zone->ranges, work, uint32_t(int32_t(zone->ranges.count)));
  }
}

// --- The zones' owner ---

// TrackZones::TrackZones
TrackZones* ConstructTrackZones(TrackZones* zones) {
  for (int i = 0; i < TrackZones::kZones; i++) {
    zones->zones[i].vtable = kZoneVtables + 12 * i;
  }
  return zones;
}


game::RaceData* RaceData() { return At<game::RaceData>(*At<u32_be>(kRaceData)); }

// Which racer the zones follow. word_444820 is read before the owner is made,
// as the game does. stage is Stages::Copy's destination.
uint32_t FollowedRacer(Guest& g, int32_t word_444820, uint32_t stage) {
  game::RaceData* race = RaceData();
  if (race->play_mode != game::RaceData::kPlaySystemLink || word_444820 != 2) {
    return 0;
  }
  game::Stage* current = At<game::Stage>(stage);
  game::StagesCopy(g, current, &race->stages, -1);
  if (current->unknown_0 == 1) {
    return 0;
  }
  return At<u32_be>(kSecondCarModel)[1] == 0 ? 1 : 0;
}

// Unknown set-ups go through the vtable with index and vehicle at frame + 96.
void SetUpZoneOf(Guest& g, const guest::StackFrame& frame, Zone* zone, uint32_t index,
                 uint32_t vehicle) {
  const uint32_t function = At<u32_be>(zone->vtable)[0];
  if (const ZoneSetUp* setup = FindSetUp(function)) {
    SetUpZone(g, zone, *setup, index, vehicle);
    return;
  }
  u32_be* handed = At<u32_be>(frame.Local(96));
  handed[0] = index;
  handed[1] = vehicle;
  g.CallAddress(function, zone, frame.Local(96));
}

// TrackZones::Create: runs in the original's frame size: Stages::Copy copies
// into it, and the set-ups' work ranges sit below it where the game has them.
void CreateTrackZones(Guest& g) {
  guest::StackFrame frame(g.ctx, kCreateFrameBytes);
  const int32_t word_444820 = RaceData()->racers.unknown_444768[1];
  const uint32_t address =
      game::memory::OperatorNew(g, uint32_t(sizeof(TrackZones)));  // operator new
  TrackZones* zones = address != 0 ? ConstructTrackZones(At<TrackZones>(address)) : nullptr;
  *At<u32_be>(game::kTrackZones) = AddressOf(zones);
  if (zones == nullptr) {
    return;  // The game goes on with the null owner; nothing after this works without one.
  }
  const uint32_t vehicle = RacerVehicle(g, FollowedRacer(g, word_444820, frame.Local(112)));
  zones->list.Reset();
  for (Zone& zone : zones->zones) {
    zones->list.Insert(&zone, uint32_t(int32_t(zones->list.count)));
  }
  for (uint32_t i = 0; i < uint32_t(TrackZones::kZones); i++) {
    SetUpZoneOf(g, frame, ZoneAt(zones, i), i, vehicle);
  }
}

}  // namespace

#define SBX_TRACK_ZONES_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();                 \
  Guest g(ctx, base);

// --- The lists ---

namespace game {

// TrackZones::Destroy
void TrackZonesDestroy(Guest& g) {
  u32_be* owner = At<u32_be>(game::kTrackZones);
  if (*owner != 0) {
    memory::OperatorDelete(g, *owner);  // operator delete
    *owner = 0;
  }
}

// RouteRange::AddBranch
void RouteRangeAddBranch(RouteRange* range, int32_t section) {
  range->forks.Insert(section, uint32_t(int32_t(range->forks.count)));
}

// RouteRange::Init
void RouteRangeInit(RouteRange* range, RoutePoint start, RoutePoint end) {
  range->start = start;
  range->end = end;
  range->forks.Reset();
  range->excluded.Reset();
  range->state = RouteRange::kNotOnIt;
  range->include_beside = 1;
}

// Racers::Vehicle: 0 when the racer isn't in the race.
uint32_t RacerVehicle(Guest& g, uint32_t number) {
  const uint32_t racers = *At<u32_be>(game::kRaceRacers);
  // The table is at +2868; number isn't bounds-checked, as in the original.
  const game::RaceRacer* racer =
      At<game::RaceRacer>(*guest::Element<u32_be>(racers, number + kRacersFirst));
  if (racer == nullptr || (racer->flags & game::RaceRacer::kActive) == 0) {
    return 0;
  }
  return AddressOf(game::VehicleGet(racer->vehicle));
}

// RouteRange::Test
uint32_t RouteRangeTest(RouteRange* range, RoutePoint point) {
  if (range->state == RouteRange::kOff) {
    return RouteRange::kOff;
  }
  if (range->excluded.Contains(point.section)) {
    return RouteRange::kNotOnIt;
  }
  const uint32_t result = OnPath(range, point);
  if (range->include_beside == 0 || result == RouteRange::kOnIt) {
    return result;
  }
  const RouteSection* section = Section(point.section);
  for (int k = 0; k < 4; k++) {
    const int16_t beside = section->links[kBeside + k].section;
    RoutePoint moved;
    if (beside != -1 && ToNeighbor(&moved, beside, point) &&
        OnPath(range, moved) == RouteRange::kOnIt) {
      return RouteRange::kOnIt;
    }
  }
  return result;
}

// RouteRange::CrossedStart: whether the range's start lies between its
// last point (`end`) and `point`: kNotOnIt for an excluded section; a point
// on a section beside the last one is moved onto it (the slice shifted by the
// sections' slice counts, kept when it stays at 0 or more). A range over the
// two points in order (with the forks and include_beside copied, built on the
// original's frame) is tested at the start.
uint32_t RouteRangeCrossedStart(Guest& g, RouteRange* range, const RoutePoint* point) {
  guest::StackFrame frame(g.ctx, 1200);
  RoutePoint moved = *point;
  if (range->excluded.Contains(point->section)) {
    return RouteRange::kNotOnIt;
  }
  const int16_t last = range->end.section;
  if (last != point->section) {
    for (int k = 0; k < 4; k++) {
      const int16_t beside = Section(point->section)->links[kBeside + k].section;
      if (beside == -1 || beside != last) {
        continue;
      }
      const int32_t count = Section(point->section)->slice_count;
      const int32_t beside_count = Section(beside)->slice_count;
      int32_t slice = point->slice;
      if (count != beside_count) {
        slice = int32_t(point->slice) - count + beside_count;
        if (slice < 0) {
          continue;
        }
      }
      moved.section = beside;
      moved.slice = int16_t(slice);
    }
  }
  RoutePoint from = range->end;
  RoutePoint to = moved;
  if (last == moved.section && range->end.slice > moved.slice) {
    from = moved;
    to = range->end;
  }
  RouteRange* passed = At<RouteRange>(frame.Local(96));
  RouteRangeInit(passed, from, to);
  passed->include_beside = range->include_beside;
  for (uint32_t i = 0; i < uint32_t(int32_t(range->forks.count)); i++) {
    passed->forks.Insert(*range->forks.ItemAtPosition(i), uint32_t(int32_t(passed->forks.count)));
  }
  return RouteRangeTest(passed, range->start) == RouteRange::kOnIt ? RouteRange::kOnIt
                                                                    : RouteRange::kNotOnIt;
}

// RouteRange::UpdateCrossing: the last point set on the first call; true
// once the range's start was crossed. The last point becomes `point`.
bool RouteRangeUpdateCrossing(Guest& g, RouteRange* range, const RoutePoint* point) {
  if (uint16_t(range->end.section) >= 0x8000) {
    range->end = *point;
  }
  if (uint16_t(point->section) < 0x8000) {
    range->state = RouteRangeCrossedStart(g, range, point);
  }
  const bool crossed = range->state == RouteRange::kOnIt;
  range->end = *point;
  return crossed;
}

// RouteRange::Update
bool RouteRangeUpdate(RouteRange* range, RoutePoint point) {
  if (uint16_t(point.section) < 0x8000) {
    range->state = RouteRangeTest(range, point);
  }
  return range->state == RouteRange::kOnIt;
}

}  // namespace game

// List16::Link, List64::Link, List128::Link
extern "C" GUEST_FUNC(sub_82151288) {
  SBX_TRACK_ZONES_FALLBACK(sub_82151288)
  At<FixedList<16, RouteRange>>(ctx.r3.u32)->Link(int16_t(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820FE150) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FE150)
  At<FixedList<64, i32_be>>(ctx.r3.u32)->Link(int16_t(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82288988) {
  SBX_TRACK_ZONES_FALLBACK(sub_82288988)
  At<FixedList<128, u32_be>>(ctx.r3.u32)->Link(int16_t(ctx.r4.u32));
}

// List64::Insert, List128::Insert
extern "C" GUEST_FUNC(sub_820FE1B8) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FE1B8)
  At<FixedList<64, i32_be>>(ctx.r3.u32)->Insert(*At<i32_be>(ctx.r4.u32), ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_82289000) {
  SBX_TRACK_ZONES_FALLBACK(sub_82289000)
  At<FixedList<128, u32_be>>(ctx.r3.u32)->Insert(*At<u32_be>(ctx.r4.u32), ctx.r5.u32);
}

// --- The route ranges ---

// RouteRange::Init
extern "C" GUEST_FUNC(sub_820FDE20) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FDE20)
  const RoutePoint* ends = At<RoutePoint>(ctx.r4.u32);
  RouteRangeInit(At<RouteRange>(ctx.r3.u32), ends[0], ends[1]);
}

// RouteRange::InitAt: r4 the start's address; no end yet (-1, -1).
void game::RouteRangeInitAt(RouteRange* range, const RoutePoint* start) {
  RouteRangeInit(range, *start, RoutePoint{-1, -1});
}

extern "C" GUEST_FUNC(sub_820FE090) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FE090)
  game::RouteRangeInitAt(At<RouteRange>(ctx.r3.u32), At<RoutePoint>(ctx.r4.u32));
}

// RouteRange::Exclude: r4 a section that doesn't count.
void game::RouteRangeExclude(RouteRange* range, int32_t section) {
  range->excluded.Insert(section, uint32_t(int32_t(range->excluded.count)));
}

extern "C" GUEST_FUNC(sub_820FE988) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FE988)
  RouteRange* range = At<RouteRange>(ctx.r3.u32);
  game::RouteRangeExclude(range, int32_t(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(&range->excluded);  // As List64::Insert leaves it.
}

// RouteRange::CrossedStart: r4 the point's address.
extern "C" GUEST_FUNC(sub_820FE780) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FE780)
  ctx.r3.u64 = game::RouteRangeCrossedStart(g, At<RouteRange>(ctx.r3.u32), At<RoutePoint>(ctx.r4.u32));
}

// RouteRange::UpdateCrossing: r4 the point's address.
extern "C" GUEST_FUNC(sub_820FE9B8) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FE9B8)
  ctx.r3.u64 =
      game::RouteRangeUpdateCrossing(g, At<RouteRange>(ctx.r3.u32), At<RoutePoint>(ctx.r4.u32)) ? 1 : 0;
}

// RouteRange::AddBranch
extern "C" GUEST_FUNC(sub_820FE750) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FE750)
  RouteRangeAddBranch(At<RouteRange>(ctx.r3.u32), int32_t(ctx.r4.u32));
}

// RouteRange::ToNeighbor
extern "C" GUEST_FUNC(sub_820FDD60) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FDD60)
  RoutePoint* out = At<RoutePoint>(ctx.r3.u32);
  const RoutePoint point = *At<RoutePoint>(ctx.r5.u32);
  ctx.r3.u64 = ToNeighbor(out, int16_t(ctx.r4.u32), point);
}

// RouteRange::WithinEnds, OnPath, Test, Update
extern "C" GUEST_FUNC(sub_820FDEE8) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FDEE8)
  ctx.r3.u64 = WithinEnds(At<RouteRange>(ctx.r3.u32), *At<RoutePoint>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820FE220) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FE220)
  ctx.r3.u64 = OnPath(At<RouteRange>(ctx.r3.u32), *At<RoutePoint>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820FE580) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FE580)
  ctx.r3.u64 = RouteRangeTest(At<RouteRange>(ctx.r3.u32), *At<RoutePoint>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820FE700) {
  SBX_TRACK_ZONES_FALLBACK(sub_820FE700)
  ctx.r3.u64 = RouteRangeUpdate(At<RouteRange>(ctx.r3.u32), *At<RoutePoint>(ctx.r4.u32));
}

// --- The zones ---

// Zone::Reset
extern "C" GUEST_FUNC(sub_82288928) {
  SBX_TRACK_ZONES_FALLBACK(sub_82288928)
  const u32_be* values = At<u32_be>(ctx.r4.u32);
  ResetZone(At<Zone>(ctx.r3.u32), values[0], values[1]);
}

// Zone::IsInside
extern "C" GUEST_FUNC(sub_822888E0) {
  SBX_TRACK_ZONES_FALLBACK(sub_822888E0)
  ctx.r3.u64 = At<Zone>(ctx.r3.u32)->inside;
}

// ZoneRanges::Insert
extern "C" GUEST_FUNC(sub_82288F90) {
  SBX_TRACK_ZONES_FALLBACK(sub_82288F90)
  RouteRange* copy = InsertRange(g, At<FixedList<16, RouteRange>>(ctx.r3.u32),
                                 At<RouteRange>(ctx.r4.u32), ctx.r5.u32);
  ctx.r3.u64 = AddressOf(copy);
}

// Zone::Update
extern "C" GUEST_FUNC(sub_82289068) {
  SBX_TRACK_ZONES_FALLBACK(sub_82289068)
  UpdateZone(g, At<Zone>(ctx.r3.u32));
}

// Racers::Vehicle
extern "C" GUEST_FUNC(sub_820C94B8) {
  SBX_TRACK_ZONES_FALLBACK(sub_820C94B8)
  ctx.r3.u64 = RacerVehicle(g, ctx.r3.u32);
}

// --- The zones' owner ---

// TrackZones::TrackZones: returns r3 unchanged.
extern "C" GUEST_FUNC(sub_822889F0) {
  SBX_TRACK_ZONES_FALLBACK(sub_822889F0)
  ConstructTrackZones(At<TrackZones>(ctx.r3.u32));
}

// TrackZones::Destroy
extern "C" GUEST_FUNC(sub_822888E8) {
  SBX_TRACK_ZONES_FALLBACK(sub_822888E8)
  game::TrackZonesDestroy(g);
}

// TrackZones::Update: Zone::Update is virtual slot 1.
void game::TrackZonesUpdate(Guest& g, TrackZones* zones) {
  for (uint32_t i = 0; i < uint32_t(int32_t(zones->list.count)); i++) {
    g.CallVirtual(ZoneAt(zones, i), 1);
  }
}

extern "C" GUEST_FUNC(sub_82289118) {
  SBX_TRACK_ZONES_FALLBACK(sub_82289118)
  game::TrackZonesUpdate(g, At<TrackZones>(ctx.r3.u32));
}

// TrackZones::IsInside: Zone::IsInside is virtual slot 2; its r3 given back.
uint32_t game::TrackZonesIsInside(Guest& g, TrackZones* zones, uint32_t zone) {
  return g.CallVirtual(ZoneAt(zones, zone), 2);
}

extern "C" GUEST_FUNC(sub_822891B8) {
  SBX_TRACK_ZONES_FALLBACK(sub_822891B8)
  ctx.r3.u64 = game::TrackZonesIsInside(g, At<TrackZones>(ctx.r3.u32), ctx.r4.u32);
}

// TrackZones::Create
void game::TrackZonesCreate(Guest& g) { CreateTrackZones(g); }

extern "C" GUEST_FUNC(sub_8228BB70) {
  SBX_TRACK_ZONES_FALLBACK(sub_8228BB70)
  game::TrackZonesCreate(g);
}

// ZoneN::Setup: virtual slot 0.
#define SBX_ZONE_SET_UP(address)                                                \
  extern "C" GUEST_FUNC(sub_##address) {                                        \
    SBX_TRACK_ZONES_FALLBACK(sub_##address)                                     \
    const u32_be* values = At<u32_be>(ctx.r4.u32);                              \
    SetUpZone(g, At<Zone>(ctx.r3.u32), *FindSetUp(0x##address), values[0], values[1]); \
  }

SBX_ZONE_SET_UP(82289208)  // Zone0::Setup
SBX_ZONE_SET_UP(82289270)  // Zone1::Setup
SBX_ZONE_SET_UP(822892D8)  // Zone2::Setup
SBX_ZONE_SET_UP(82289340)  // Zone3::Setup
SBX_ZONE_SET_UP(822893A8)  // Zone4::Setup
SBX_ZONE_SET_UP(82289410)  // Zone5::Setup
SBX_ZONE_SET_UP(82289478)  // Zone6::Setup
SBX_ZONE_SET_UP(822894E0)  // Zone7::Setup
SBX_ZONE_SET_UP(82289548)  // Zone8::Setup
SBX_ZONE_SET_UP(822895B0)  // Zone9::Setup
SBX_ZONE_SET_UP(82289618)  // Zone10::Setup
SBX_ZONE_SET_UP(82289680)  // Zone11::Setup
SBX_ZONE_SET_UP(822896E8)  // Zone12::Setup
SBX_ZONE_SET_UP(82289750)  // Zone13::Setup
SBX_ZONE_SET_UP(822897B8)  // Zone14::Setup
SBX_ZONE_SET_UP(82289820)  // Zone15::Setup
SBX_ZONE_SET_UP(82289888)  // Zone16::Setup
SBX_ZONE_SET_UP(822898F0)  // Zone17::Setup
SBX_ZONE_SET_UP(82289958)  // Zone18::Setup
SBX_ZONE_SET_UP(822899C0)  // Zone19::Setup
SBX_ZONE_SET_UP(82289A28)  // Zone20::Setup
SBX_ZONE_SET_UP(82289A90)  // Zone21::Setup
SBX_ZONE_SET_UP(82289AF8)  // Zone22::Setup
SBX_ZONE_SET_UP(82289B60)  // Zone23::Setup
SBX_ZONE_SET_UP(82289BC8)  // Zone24::Setup
SBX_ZONE_SET_UP(82289C30)  // Zone25::Setup
SBX_ZONE_SET_UP(82289C98)  // Zone26::Setup
SBX_ZONE_SET_UP(82289D00)  // Zone27::Setup
SBX_ZONE_SET_UP(82289D68)  // Zone28::Setup
SBX_ZONE_SET_UP(82289DD0)  // Zone29::Setup
SBX_ZONE_SET_UP(82289E38)  // Zone30::Setup
SBX_ZONE_SET_UP(82289EA0)  // Zone31::Setup
SBX_ZONE_SET_UP(82289F08)  // Zone32::Setup
SBX_ZONE_SET_UP(82289FB0)  // Zone33::Setup
SBX_ZONE_SET_UP(8228A058)  // Zone34::Setup
SBX_ZONE_SET_UP(8228A100)  // Zone35::Setup
SBX_ZONE_SET_UP(8228A168)  // Zone36::Setup
SBX_ZONE_SET_UP(8228A208)  // Zone37::Setup
SBX_ZONE_SET_UP(8228A3B0)  // Zone38::Setup
SBX_ZONE_SET_UP(8228A458)  // Zone39::Setup
SBX_ZONE_SET_UP(8228A608)  // Zone40::Setup
SBX_ZONE_SET_UP(8228A6B0)  // Zone41::Setup
SBX_ZONE_SET_UP(8228A758)  // Zone42::Setup
SBX_ZONE_SET_UP(8228A800)  // Zone43::Setup
SBX_ZONE_SET_UP(8228A9A8)  // Zone44::Setup
SBX_ZONE_SET_UP(8228AA50)  // Zone45::Setup
SBX_ZONE_SET_UP(8228AAF8)  // Zone46::Setup
SBX_ZONE_SET_UP(8228AB60)  // Zone47::Setup
SBX_ZONE_SET_UP(8228AC58)  // Zone48::Setup
SBX_ZONE_SET_UP(8228AD50)  // Zone49::Setup
SBX_ZONE_SET_UP(8228ADF0)  // Zone50::Setup
SBX_ZONE_SET_UP(8228AF90)  // Zone51::Setup
SBX_ZONE_SET_UP(8228B048)  // Zone52::Setup
SBX_ZONE_SET_UP(8228B0E8)  // Zone53::Setup
SBX_ZONE_SET_UP(8228B1D0)  // Zone54::Setup
SBX_ZONE_SET_UP(8228B238)  // Zone55::Setup
SBX_ZONE_SET_UP(8228B298)  // Zone56::Setup
SBX_ZONE_SET_UP(8228B340)  // Zone57::Setup
SBX_ZONE_SET_UP(8228B3E8)  // Zone58::Setup
SBX_ZONE_SET_UP(8228B450)  // Zone59::Setup
SBX_ZONE_SET_UP(8228B4B8)  // Zone60::Setup
SBX_ZONE_SET_UP(8228B578)  // Zone61::Setup
SBX_ZONE_SET_UP(8228B620)  // Zone62::Setup
SBX_ZONE_SET_UP(8228B6D0)  // Zone63::Setup
SBX_ZONE_SET_UP(8228B778)  // Zone64::Setup
SBX_ZONE_SET_UP(8228B7E0)  // Zone65::Setup
SBX_ZONE_SET_UP(8228B880)  // Zone66::Setup
SBX_ZONE_SET_UP(8228B938)  // Zone67::Setup
SBX_ZONE_SET_UP(8228B9D8)  // Zone68::Setup
SBX_ZONE_SET_UP(8228BA88)  // Zone69::Setup
