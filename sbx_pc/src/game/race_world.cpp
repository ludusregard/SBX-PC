// Native race world and race manager (--native_race_world): world load and
// unload, racer vehicles, opponent and traffic streaming, start placement.

#include "game/math.h"
#include "game/race_world.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

#include "base/settings.h"
#include "game/game_modes.h"
#include "game/race_event.h"
#include "game/race_states.h"
#include "game/save_data.h"
#include "game/track_route.h"
#include "game/vehicle.h"

SBX_SETTING_BOOL(native_race_world, true, "Overrides", "Race", "Race world and racer manager.");

namespace {

namespace route = game::track_route;

using game::EventGroup;
using game::RaceData;
using game::RaceEvent;
using game::RaceEventEntry;
using game::RaceRacer;
using game::RaceRacers;
using game::RacerRecord;
using game::SaveData;
using game::SortedList;
using game::SortedListInsert;
using game::Vector;
using game::Vehicle;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::f32_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

constexpr uint32_t kRaceEvent = 0x826B5D50;      // -> race event
constexpr uint32_t kRaceData = 0x826B580C;       // -> race data
constexpr uint32_t kTrackCollision = 0x826B5808;  // -> track collision block
constexpr uint32_t kTrafficClock = 0x826B2A60;   // float, 0 at each world reset
// What RaceWorld::OnPausedTick returns.
constexpr uint32_t kPausedTickResult = 400;


bool BranchesMeet(uint8_t from, uint8_t to);
int32_t Neighbors(Guest& g, RaceRacers* manager, const i32_be* index);
void PlaceStarts(Guest& g, RaceEvent* event, int32_t start_kind, route::Place start);
void StreamOpponents(Guest& g, RaceRacers& manager, const RaceRacer& around, float give,
                     float keep);
void StreamTraffic(Guest& g, RaceRacers& manager, const RaceRacer& leader, float near, float drop,
                   const RaceRacer* second);
void MoveUnseen(Guest& g, RaceRacers& manager, const RaceRacer& human);

bool On() { return SBX_GET(native_race_world); }

RaceData* TheRaceData() { return At<RaceData>(*At<u32_be>(kRaceData)); }
const route::Route* TheRoute() { return At<route::Route>(route::kRoute); }

// Races 2 and 3 of this play mode count the distance driven.
constexpr uint32_t kDistancePlayMode = 1;

template <typename F>
void ForEachRacerVehicle(F f) {
  for (int32_t i = 0; i < game::TheRaceManager()->count; i++) {
    RaceRacer* racer = game::TheRaceManager()->racers[i];
    f(racer, game::VehicleGet(racer->vehicle));
  }
}

// --- Save data ---

// SaveData::FirstUnsetFlag: first clear bit of 0-5, or 6.
int32_t FirstUnsetFlag(const SaveData& save) {
  for (int32_t bit = 0; bit < 6; bit++) {
    if ((save.bits_6092 >> bit & 1) == 0) {
      return bit;
    }
  }
  return 6;
}

game::SavedCar& SelectedCar(SaveData& save) { return save.garage.Selected(); }

// SaveData::AddDistance: the gain over the selected car's distance goes to
// both save totals and the car.
void AddDistance(Guest& g, SaveData& save, double distance) {
  g.ctx.fpscr.disableFlushMode();
  const float gained = float(distance - double(float(SelectedCar(save).distance)));
  save.stats.distance_4860 = save.stats.distance_4860 + gained;
  save.stats.distance_5992 = save.stats.distance_5992 + gained;
  game::SavedCar& car = SelectedCar(save);
  car.distance = gained + car.distance;
}

// --- Race manager ---

// RaceManager::EntryOfRecord
RaceRacer* EntryOfRecord(int32_t record) {
  RaceRacers* manager = game::TheRaceManager();
  if (manager == nullptr) {
    return nullptr;
  }
  for (int32_t i = 0; i < manager->entry_count; i++) {
    if (manager->entries[i].record == record) {
      return &manager->entries[i];
    }
  }
  return nullptr;
}

// RaceManager::ResetWorld
void ResetWorld(Guest& g, RaceRacers& manager) {
  for (int i = 0; i < game::kRaceVehicles; i++) {
    u32_be& slot = game::RaceManagerVehicleSlot(manager, i);
    if (int32_t(slot) > 0) {
      g.Call(sub_820C1F00, game::VehicleGet(i));  // Vehicle::RemoveFromWorld
      slot = 0;
    }
    guest::StackFrame frame(g.ctx, 128);
    const uint32_t index = frame.Local(80);
    *At<u32_be>(index) = uint32_t(i);
    const uint32_t driver = g.Call(sub_82138158, index);  // AiDriver::Of
    g.Call(sub_82139548, driver);                         // AiDriver::Reset
  }
  g.Call(sub_820FEC48, *At<u32_be>(kTrackCollision));  // TrackCollision::ResetWorld
  *At<f32_be>(kTrafficClock) = 0.0f;
  manager.traffic_ticks = 0;
}

// RaceManager::TickVehicles
void TickVehicles(Guest& g) {
  for (int32_t i = 0; i < game::TheRaceManager()->count; i++) {
    const uint32_t handle = game::TheRaceManager()->racers[i]->vehicle;
    Vehicle* vehicle = game::VehicleGet(handle);
    const int32_t record = game::TheRaceManager()->racers[i]->record;
    game::Car* car = &TheRaceData()->racers.records[record].car;
    game::VehicleTick(g, vehicle, handle, car, true);
  }
}

// RaceManager::RefreshVehicles
void RefreshVehicles(Guest& g) {
  ForEachRacerVehicle([&](RaceRacer*, Vehicle* vehicle) {
    g.Call(sub_820BFF50, vehicle);  // Vehicle::Refresh
  });
}

// RaceWorld::Release: clears each racer vehicle's +2384.
void ReleaseRacers() {
  ForEachRacerVehicle([](RaceRacer*, Vehicle* vehicle) { vehicle->dynamics.unknown_2384 = 0; });
}

// Shared by RaceWorld::Abort and Unload.
void FreeWorld(Guest& g) {
  g.Call(sub_820C3988);  // Vehicles::Destroy
  g.Call(sub_82139D58);  // AiDrivers::Destroy
}

void FreeManager(Guest& g) {
  g.Call(sub_8258C868, *At<u32_be>(game::kRaceRacers));  // operator delete
  *At<u32_be>(game::kRaceRacers) = 0;
}

// RaceWorld::Unload
void Unload(Guest& g) {
  RaceData* race = TheRaceData();
  if (race->play_mode == kDistancePlayMode && (race->race_mode == 2 || race->race_mode == 3)) {
    SaveData* save = At<SaveData>(g.Call(sub_82105790, 0u));  // SaveData::Of
    const float trip = game::VehicleGet(0)->track_state.trip;
    AddDistance(g, *save, double(trip));
  }
  FreeWorld(g);
  g.Call(sub_820FF100, *At<u32_be>(kTrackCollision));  // TrackCollision::Unload
  FreeManager(g);
}

// RaceWorld::Abort: frees the world, machine back to loading.
void Abort(Guest& g, game::StateTable& machine) {
  FreeWorld(g);
  FreeManager(g);
  machine.state = 2;
}

// --- Route positions ---

// RoutePosition::StepToMainRoad
bool StepToMainRoad(Guest& g, route::Place* place, int16_t slices, int16_t branch_kind) {
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t kind = frame.Local(80);
  *At<i32_be>(kind) = branch_kind;
  const u32_be* masks = At<u32_be>(g.Call(sub_8213BDF8, kind));  // AiPath::BranchMasksFor
  place->slice = int16_t(place->slice + slices);
  route::ToMainRoad(TheRoute(), place, true);  // Keeps the slice.
  return route::Normalize(TheRoute(), place, masks);
}

// RaceWorld::ReleaseForStage: stage types 2 and 3 (any but 1 in play mode 6)
// hold the stage's racers again.
void ReleaseForStage() {
  ReleaseRacers();
  RaceData* race = TheRaceData();
  game::Stages& stages = race->stages;
  const game::Stage& stage = stages.stages[uint32_t(stages.unknown_804)];
  const uint32_t type = stage.unknown_0;
  const bool held = type == 2 || type == 3 || (race->play_mode == 6 && type != 1);
  if (!held) {
    return;
  }
  for (int32_t i = 0; i < int32_t(uint32_t(stage.unknown_76)); i++) {
    const game::StagePair* pair = guest::Element<game::StagePair>(guest::AddressOf(stage.pairs), uint32_t(i));
    RaceRacer* entry = EntryOfRecord(pair->unknown_0);
    game::VehicleGet(entry->vehicle)->dynamics.unknown_2384 = 1;
  }
}

// RaceManager::KeepItemCarPosition: first racer with an item.
void KeepItemCarPosition(Guest& g) {
  constexpr uint32_t kHasItem = 0x400;
  constexpr uint32_t kItemCarPosition = 0x826B5E94;
  guest::StackFrame frame(g.ctx, 144);
  game::Vector* position = At<game::Vector>(frame.Local(80));
  game::Racers& racers = TheRaceData()->racers;
  for (int32_t i = 0; i < game::TheRaceManager()->count; i++) {
    const RaceRacer* racer = game::TheRaceManager()->racers[i];
    const game::RacerRecord& record = racers.records[racer->record];
    Vehicle* vehicle = game::VehicleGet(racer->vehicle);
    const uint32_t at = g.Call(sub_82249148, vehicle->dynamics.body);  // RigidBody::Position
    g.Call(sub_82291B20, position, at);                                 // Vec4::Copy
    if (record.car.unknown_3888 & kHasItem) {
      f32_be* kept = At<f32_be>(kItemCarPosition);
      kept[0] = position->x;
      kept[1] = position->y;
      kept[2] = position->z;
      return;
    }
  }
}

// RaceManager::Create: stored at [0x826C7D9C].
void CreateManager(Guest& g) {
  const uint32_t memory = g.Call(sub_8258C000, uint32_t(sizeof(RaceRacers)));  // operator new
  *At<u32_be>(game::kRaceRacers) = memory;
  RaceRacers* manager = At<RaceRacers>(memory);
  if (manager == nullptr) {
    return;  // The game goes on to write the counts at 0 + 362,952.
  }
  *At<u32_be>(memory) = 0;
  for (int i = 0; i < RaceRacers::kEntries; i++) {
    RaceRacer& entry = manager->entries[i];
    entry.unseen_ticks = 0.0f;
    entry.flags = 0;
    entry.unknown_4 = i < RaceRacers::kRecordEntries ? -1 : 0;
    entry.vehicle = 0xFFFFFFFF;
    entry.traffic_pick = 0;
    entry.record = -1;
    entry.place.section = -1;
    entry.place.slice = -1;
  }
  for (i32_be& word : manager->unknown_2804) {
    word = -1;
  }
  manager->count = 0;
  manager->entry_count = 0;
  manager->opponents_with_vehicle = 0;
  manager->traffic_with_vehicle = 0;
  manager->traffic_allowed = 0;
  manager->unknown_2944 = 0;
  manager->traffic_ticks = 0;
  for (int i = 0; i < RaceRacers::kMax; i++) {
    manager->racers[i] = nullptr;
    manager->vehicle_slots[i] = 0;
  }
  for (i32_be& count : manager->neighbor_counts) {
    count = 0;
  }
}

// --- Streaming windows ---

// Distance around the leading human that keeps vehicles: start + speed (m/s)
// * factor, far edge capped at 800 m.
constexpr float kNearFactor = 2.0f;   // 0x820021A8
constexpr float kFarFactor = 5.0f;    // 0x820021B4
constexpr float kInnerStart = 250.0f;  // 0x82002A00
constexpr float kOuterStart = 280.0f;  // 0x82008860
constexpr float kFarthest = 800.0f;   // 0x82003364
constexpr float kNearOuterCap = 770.0f;  // 0x8200990C
constexpr float kNearInnerCap = 740.0f;  // 0x82009908
constexpr uint32_t kHuman = 0x4;  // RacerFlags::kFirstHuman

struct StreamWindows {
  float far_inner;   // StreamOpponents' give and keep.
  float far_outer;
  float near_inner;  // StreamTraffic's.
  float near_outer;
};

// fmadds.
float MultiplyAdd(float a, float b, float c) {
  return float(std::fma(double(a), double(b), double(c)));
}

void CapWindows(StreamWindows& w) {
  if (w.far_outer > kFarthest) {
    w.far_outer = kFarthest;
    w.far_inner = kNearOuterCap;
    if (w.near_outer > kNearOuterCap) {
      w.near_outer = kNearOuterCap;
      w.near_inner = kNearInnerCap;
    }
  }
}

// Opponents first, then traffic.
void StreamWith(Guest& g, RaceRacers* manager, RaceRacer* entry, RaceRacer* second,
                const StreamWindows& w) {
  manager->count = 0;
  StreamOpponents(g, *manager, *entry, w.far_inner, w.far_outer);
  StreamTraffic(g, *manager, *entry, w.near_inner, w.near_outer, second);
}

// The game reads through a null one.
RaceRacer* FirstHuman(RaceRacers* manager) {
  for (int32_t i = 0; i < manager->entry_count; i++) {
    if (manager->entries[i].flags & kHuman) {
      return &manager->entries[i];
    }
  }
  return nullptr;
}

StreamWindows WindowsFor(float speed) {
  StreamWindows w;
  w.near_inner = MultiplyAdd(speed, kNearFactor, kInnerStart);
  w.near_outer = MultiplyAdd(speed, kNearFactor, kOuterStart);
  w.far_inner = MultiplyAdd(speed, kFarFactor, kInnerStart);
  w.far_outer = MultiplyAdd(speed, kFarFactor, kOuterStart);
  CapWindows(w);
  return w;
}

// RaceManager::StreamNear: streams around the first human, or nothing without one.
RaceRacer* StreamNear(Guest& g, RaceRacers* manager) {
  RaceRacer* human = FirstHuman(manager);
  if (human == nullptr) {
    return nullptr;
  }
  g.ctx.fpscr.disableFlushMode();
  const float speed = game::VehicleGet(human->vehicle)->dynamics.speed;
  StreamWith(g, manager, human, nullptr, WindowsFor(speed));
  return human;
}

// RaceManager::StreamCruise
void StreamCruise(Guest& g, RaceRacers* manager) {
  RaceRacer* human = StreamNear(g, manager);
  if (human != nullptr) {
    MoveUnseen(g, *manager, *human);
  }
}

// RaceManager::StreamTwoPlayers: around the leader, windows sized by the faster car.
void StreamTwoPlayers(Guest& g, RaceRacers* manager) {
  constexpr uint32_t kCompareFlags = 0x20 | 0x40;
  RaceRacer* leader = &manager->entries[0];
  RaceRacer* other = &manager->entries[1];
  if (TheRaceData()->camera_flags & kCompareFlags) {
    game::RaceProgress* progress = At<game::RaceProgress>(*At<u32_be>(game::kRaceProgress));
    g.ctx.fpscr.disableFlushMode();
    if (progress->Result(0).route_distance < progress->Result(1).route_distance) {
      leader = &manager->entries[1];
      other = &manager->entries[0];
    }
  }
  g.ctx.fpscr.disableFlushMode();
  const float leader_speed = game::VehicleGet(leader->vehicle)->dynamics.speed;
  const float other_speed = game::VehicleGet(other->vehicle)->dynamics.speed;
  const float speed = leader_speed < other_speed ? other_speed : leader_speed;
  const float far_step = speed * kFarFactor;
  const float near_step = speed * kNearFactor;
  StreamWindows w;
  w.far_outer = far_step + kOuterStart;
  w.far_inner = far_step + kInnerStart;
  w.near_inner = near_step + kInnerStart;
  w.near_outer = near_step + kOuterStart;
  CapWindows(w);
  StreamWith(g, manager, leader, other, w);
}

// RaceManager::Stream
void Stream(Guest& g, RaceRacers* manager) {
  switch (TheRaceData()->race_mode) {
    case 2:
    case 3:
      StreamCruise(g, manager);
      break;
    case 5:
      StreamTwoPlayers(g, manager);
      break;
    case 0:
    case 1:
    case 4:
    case 6:
    case 7:
    case 8:
      StreamNear(g, manager);
      break;
    default:
      break;
  }
}

// --- Tick ---

constexpr uint32_t kLinkSide = 0x826B65D8;    // byte: linked race side 0 or 1, 255 none
constexpr uint32_t kLinkWord = 0x826B72E4;    // Xbox Live test word (0: not linked, probably)
constexpr uint32_t kItemFlag = 0x20;          // race data flag
constexpr uint32_t kFirstPlayer = 0x1, kSecondPlayer = 0x80;  // record player flags

// Item step: clears result +784 for the side's player (either for side > 1).
void ClearPlayerItems(Guest& g, uint8_t side) {
  game::RaceProgress* progress = At<game::RaceProgress>(*At<u32_be>(game::kRaceProgress));
  const bool linked = *At<u32_be>(kLinkWord) != 0;
  bool either = false;
  uint32_t mask = kFirstPlayer;
  if (side == 0) {
    mask = linked ? kFirstPlayer : kSecondPlayer;
  } else if (side == 1) {
    mask = linked ? kSecondPlayer : kFirstPlayer;
  } else {
    either = true;
  }
  game::Racers& racers = TheRaceData()->racers;
  for (int32_t i = 0; i < int32_t(uint32_t(racers.unknown_444768[0])); i++) {
    const uint32_t flags = racers.records[i].car.unknown_3888;
    const bool player = either ? (flags & (kFirstPlayer | kSecondPlayer)) != 0 : (flags & mask) == mask;
    if (player) {
      const RaceRacer* entry = EntryOfRecord(i);
      progress->Result(entry->record).unknown_784 = 0;
    }
  }
}

// RaceWorld::Tick
void Tick(Guest& g, game::RaceWorldMachine* world) {
  if (world->ticking != 0) {
    const uint8_t side = *At<uint8_t>(kLinkSide);
    if ((TheRaceData()->camera_flags & kItemFlag) != 0 && side != 255) {
      ClearPlayerItems(g, side);
    } else {
      g.Call(sub_82172268, world);  // RaceWorld::StageStep
    }
  }
  Stream(g, game::TheRaceManager());
  g.Call(sub_82138058);  // AiDrivers::UpdateAll
  TickVehicles(g);
  g.Call(sub_820FF1A0, *At<u32_be>(kTrackCollision));  // TrackCollision::Tick
  RefreshVehicles(g);
}

// --- Neighbors ---

// RaceManager::BranchesMeet: whether two branches count as one road.
bool BranchesMeet(uint8_t from, uint8_t to) {
  if (to == 0 || to == 29 || from == to) {
    return true;
  }
  switch (from) {
    case 0: case 4: case 5: case 6: case 7: case 8:
    case 11: case 12: case 13: case 14: case 29:
      return true;
    case 1:
      return (to >= 3 && to <= 5) || to == 11 || to == 12;
    case 2:
      return to == 3 || to == 4 || to == 6 || to == 11 || to == 12;
    case 3:
      return to == 1 || to == 2 || to == 6 || to == 8 || to == 13;
    default:
      return false;
  }
}

// RaceManager::Neighbors: AI/traffic within 500 m: ahead 1, behind 2, both 3.
int32_t Neighbors(Guest& g, RaceRacers* manager, const i32_be* index) {
  constexpr float kNear = 500.0f;
  constexpr uint32_t kInUse = 0x1, kHumans = 0x4 | 0x8, kRestart = 0x20;
  g.ctx.fpscr.disableFlushMode();
  float ahead = kNear;
  float behind = -kNear;
  const route::Place* place = &guest::Element<RaceRacer>(guest::AddressOf(manager->entries),
                                                         uint32_t(int32_t(*index)))->place;
  if (place->section < 0) {
    return 0;
  }
  const route::Route* route = TheRoute();
  const uint8_t branch = route->SectionAt(uint16_t(place->section))->branch;
  for (int32_t i = 0; i < manager->entry_count; i++) {
    if (*index == i) {
      continue;
    }
    const RaceRacer& other = manager->entries[i];
    const uint32_t flags = other.flags;
    if ((flags & kInUse) == 0 || (flags & (kRestart | kHumans)) != 0 || other.place.section < 0 ||
        route->SectionAt(uint16_t(other.place.section))->branch != branch) {
      continue;
    }
    const float distance = route::Distance(g, route, place, &other.place);
    if (distance > 0.0f) {
      if (distance < ahead) {
        ahead = distance;
      }
    } else if (distance > behind) {
      behind = distance;
    }
  }
  if (ahead < kNear) {
    return behind > -kNear ? 3 : 1;
  }
  return behind > -kNear ? 2 : 0;
}

// --- Race event starts ---

// Groups 0-3 start at their own sections; the one picked by the start kind is
// placed around the player's start instead.
constexpr int kStartGroups = 4;
// Group 0's two, group 1's two, group 2's, group 3's (0x82008D30).
constexpr int16_t kGroupSections[] = {284, 218, 153, 107, 44, 66};
// Per mode: kGroupSections index for the second half, or -1 for both ways
// from the player (0x82008D5C).
constexpr int16_t kSplitSection[] = {1, 0, 3, 2, -1, -1};
// Start kind (0-19) -> mode, from the original's jump table; mode -> group.
constexpr int32_t kStartModes[] = {0, 1, 0, 1, 2, 3, 2, 3, 0, 1, 0, 1, 4, 5, 0, 1, 2, 3, 4, 5};
constexpr int32_t kModeGroups[] = {0, 0, 1, 1, 2, 3};
// Meters (0x82008D80, 0x82001FAC).
constexpr float kBackMeters = -40.0f;
constexpr float kSpacingMeters = 2000.0f;

// fctiwz: toward zero, saturated (NaN as the lowest).
int32_t Truncate(double value) {
  if (std::isnan(value) || value <= double(INT32_MIN)) {
    return INT32_MIN;
  }
  if (value >= double(INT32_MAX)) {
    return INT32_MAX;
  }
  return int32_t(value);
}

// RaceEvent::PlaceEntry
void PlaceEntry(const route::Route* route, RaceEvent* event, int16_t list_index,
                route::Place* place, int16_t step, const u32_be* masks) {
  RaceEventEntry* entry =
      guest::Element<RaceEventEntry>(event->list.address, uint32_t(int32_t(list_index)));
  route::Normalize(route, place, masks);
  entry->start = *place;
  place->slice = int16_t(uint16_t(place->slice) + uint16_t(step));
}

// The group is passed as the branch kind.
const u32_be* GroupMasks(Guest& g, int32_t group) {
  guest::StackFrame frame(g.ctx, 96);
  i32_be* kind = At<i32_be>(frame.Local(80));
  *kind = group;
  return At<u32_be>(g.Call(sub_8213BDF8, kind));  // AiPath::BranchMasksFor
}

EventGroup& Group(RaceEvent* event, int32_t group) {
  return *guest::Element<EventGroup>(guest::AddressOf(event->groups), uint32_t(group));
}

void PlaceEntries(RaceEvent* event, EventGroup& group, int32_t first, int32_t stride,
                  route::Place* place, int16_t step, const u32_be* masks) {
  const game::EventGroupEntry* entries = group.entries;
  for (int32_t i = first; i < group.open; i += stride) {
    PlaceEntry(TheRoute(), event, entries[i].list_index, place, step, masks);
  }
}

// RaceEvent::PlaceGroupSplit
void PlaceGroupSplit(Guest& g, RaceEvent* event, route::Place place, int16_t step, int32_t index,
                     int32_t mode) {
  EventGroup& group = Group(event, index);
  const u32_be* masks = GroupMasks(g, index);
  const game::EventGroupEntry* entries = group.entries;
  const int32_t half = (group.open + 1) / 2;
  for (int32_t i = 0; i < half; i++) {
    PlaceEntry(TheRoute(), event, entries[i].list_index, &place, step, masks);
  }
  place.section = kGroupSections[kSplitSection[mode]];
  place.slice = 0;
  route::ToMainRoad(TheRoute(), &place, false);
  PlaceEntries(event, group, half > 0 ? half : 0, 1, &place, step, masks);
}

// RaceEvent::PlaceGroupAt
void PlaceGroupAt(Guest& g, RaceEvent* event, route::Place from, uint16_t step, int32_t index,
                  bool both_ways) {
  EventGroup& group = Group(event, index);
  const u32_be* masks = GroupMasks(g, index);
  const game::EventGroupEntry* entries = group.entries;
  route::Place place = from;
  int16_t stride = int16_t(step);
  int32_t forward = group.open;
  if (both_ways && forward > 0) {
    forward = (forward + 2) / 2;
  }
  int32_t i = 0;
  for (; i < forward; i++) {
    PlaceEntry(TheRoute(), event, entries[i].list_index, &place, stride, masks);
  }
  if (both_ways) {
    place = from;
    stride = int16_t(-stride);
    place.slice = int16_t(uint16_t(place.slice) + uint16_t(stride));
  }
  PlaceEntries(event, group, i, 1, &place, stride, masks);
}

// RaceEvent::PlaceGroupAlternating
void PlaceGroupAlternating(Guest& g, RaceEvent* event, route::Place first, route::Place second,
                           int16_t step, int32_t index) {
  EventGroup& group = Group(event, index);
  const u32_be* masks = GroupMasks(g, index);
  route::ToMainRoad(TheRoute(), &first, false);
  route::ToMainRoad(TheRoute(), &second, false);
  PlaceEntries(event, group, 0, 2, &first, step, masks);
  PlaceEntries(event, group, 1, 2, &second, step, masks);
}

// RaceEvent::PlaceGroupDefault
void PlaceGroupDefault(Guest& g, RaceEvent* event, uint16_t step, int32_t index) {
  auto section_start = [](int which) {
    route::Place place;
    place.section = kGroupSections[which];
    place.slice = 0;
    return place;
  };
  switch (uint32_t(index)) {
    case 0:
      PlaceGroupAlternating(g, event, section_start(0), section_start(1), int16_t(step), index);
      break;
    case 1:
      PlaceGroupAlternating(g, event, section_start(2), section_start(3), int16_t(step), index);
      break;
    case 2:
      PlaceGroupAt(g, event, section_start(4), step, index, true);
      break;
    case 3:
      PlaceGroupAt(g, event, section_start(5), step, index, true);
      break;
    default:
      break;
  }
}

// RaceEvent::PlaceStarts: the own group splits once a clear flag is set.
void PlaceStarts(Guest& g, RaceEvent* event, int32_t start_kind, route::Place start) {
  const route::Route* route = TheRoute();
  const route::File* file = route->file;
  const SaveData* save = At<SaveData>(g.Call(sub_82105790, 0u));  // SaveData::Of
  const int32_t flags_set = FirstUnsetFlag(*save);
  g.ctx.fpscr.disableFlushMode();
  const float slice_length = file->slice_length;
  const float back = kBackMeters / slice_length;
  const float apart = kSpacingMeters / slice_length;
  route::Place place = start;
  place.slice = int16_t(uint16_t(place.slice) - uint16_t(Truncate(double(back))));
  const uint16_t step = uint16_t(Truncate(double(apart)));
  route::ToMainRoad(route, &place, true);
  int32_t mode = -1;
  int32_t own_group = -1;
  if (uint32_t(start_kind) < std::size(kStartModes)) {
    mode = kStartModes[start_kind];
    own_group = kModeGroups[mode];
  }
  for (int32_t i = 0; i < kStartGroups; i++) {
    if (i != own_group) {
      PlaceGroupDefault(g, event, step, i);
    } else if (kSplitSection[mode] < 0) {
      PlaceGroupAt(g, event, place, step, i, true);
    } else if (flags_set > 0) {
      PlaceGroupSplit(g, event, place, int16_t(step), i, mode);
    } else {
      PlaceGroupAt(g, event, place, step, i, false);
    }
  }
}

// --- Vector library (matrix_math.cpp) ---

// Each in the scalar unit's mode, as the library's overrides set it.

// Vec3::Sub (sub_82291AA8): a - b, w 1.0.
Vector VecSub(Guest& g, const Vector& a, const Vector& b) {
  g.ctx.fpscr.disableFlushMode();
  Vector out;
  game::vec::Sub(out, a, b);
  return out;
}

// Vec3::Add (sub_82291A68): a + b, w 1.0.
Vector VecAdd(Guest& g, const Vector& a, const Vector& b) {
  g.ctx.fpscr.disableFlushMode();
  Vector out;
  game::vec::Add(out, a, b);
  return out;
}

// Vec3::Normalize (sub_82291BF0): returns the old length.
float VecNormalize(Guest& g, Vector& v) {
  g.ctx.fpscr.disableFlushMode();
  const Vector in = v;
  return game::vec::Normalize(v, in);
}

// Vec3::Dot (sub_82291BB0).
float VecDot(Guest& g, const Vector& a, const Vector& b) {
  g.ctx.fpscr.disableFlushMode();
  return game::vec::Dot(a, b);
}

// Vec4::ScaleTo (sub_82291AE8): v x s, w too.
Vector VecScale(Guest& g, const Vector& v, float s) {
  g.ctx.fpscr.disableFlushMode();
  Vector out;
  game::vec::ScaleTo(out, v, double(s));
  return out;
}

// Vec3::Direction (sub_82291C40): distance only.
float VecDistance(Guest& g, const Vector& a, const Vector& b) {
  g.ctx.fpscr.disableFlushMode();
  Vector direction;
  return game::vec::Direction(direction, a, b);
}

// --- Racer vehicles ---

using Flags = RaceRacer;

constexpr uint32_t kTickLength = 0x82609328;  // float physics step length, writable
constexpr float kPlacingSpeed = 70.0f;        // km/h (0x820098B4)
constexpr uint32_t kRecordDriver = 1;         // AiDriver::Setup hold
// Slot ticks wrap past an hour back to 60.
constexpr int32_t kSlotTicksMost = 216000;
constexpr int32_t kSlotTicksWrapped = 60;
constexpr uint32_t kNoVehicle = 0xFFFFFFFF;

RacerRecord& RecordOf(int32_t record) { return TheRaceData()->racers.records[record]; }

bool HasVehicle(const RaceRacer& entry) { return entry.vehicle != kNoVehicle; }

int32_t SlotOf(RaceRacers& manager, uint32_t vehicle) {
  return int32_t(uint32_t(game::RaceManagerVehicleSlot(manager, int(vehicle))));
}

void SetSlot(RaceRacers& manager, uint32_t vehicle, uint32_t value) {
  game::RaceManagerVehicleSlot(manager, int(vehicle)) = value;
}

void CountSlotTick(RaceRacers& manager, uint32_t vehicle) {
  SetSlot(manager, vehicle, uint32_t(SlotOf(manager, vehicle) + 1));
  if (SlotOf(manager, vehicle) > kSlotTicksMost) {
    SetSlot(manager, vehicle, kSlotTicksWrapped);
  }
}

// Slot 0 or freed, else -1.
int32_t FreeVehicle(RaceRacers& manager) {
  for (int i = 0; i < game::kRaceVehicles; i++) {
    const int32_t slot = SlotOf(manager, uint32_t(i));
    if (slot == 0 || slot == -1) {
      return i;
    }
  }
  return -1;
}

// Full SetUp only for a slot freed before (-1).
void SetUpVehicle(Guest& g, RaceRacers& manager, uint32_t vehicle, game::Car* car) {
  Vehicle* v = game::VehicleGet(vehicle);
  if (SlotOf(manager, vehicle) == -1) {
    g.Call(sub_820C2F70, v, car);  // Vehicle::SetUp
  } else {
    g.Call(sub_820C31D0, v, car);  // Vehicle::ResetForCar
  }
}

// CarInput::Clear on a copy; the two bytes it leaves come from the
// original's stack, 0 here.
void ClearInput(uint32_t vehicle) {
  game::CarInput* input = At<game::CarInput>(*guest::Element<u32_be>(game::kCarInputs, vehicle & 0xFF));
  game::CarInput cleared;
  std::memset(&cleared, 0, sizeof(cleared));
  *input = cleared;
}

// AiDriver::Setup is called through its address: it takes guest word addresses.
void SetUpDriver(Guest& g, RaceRacer& entry, const i32_be* item) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t hold = frame.Local(80);
  *At<u32_be>(hold) = kRecordDriver;
  g.Call(sub_8216EEA0, &entry.vehicle, item, hold);  // AiDriver::Setup
}

void SetUpTrafficDriver(Guest& g, RaceRacer& entry) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t item = frame.Local(80), hold = frame.Local(84);
  *At<i32_be>(item) = -1;
  *At<u32_be>(hold) = kRecordDriver;
  g.Call(sub_8216EEA0, &entry.vehicle, item, hold);  // AiDriver::Setup
}

// One physics step after placing.
void StartVehicle(Guest& g, uint32_t handle, Vehicle* vehicle) {
  ClearInput(handle);
  game::VehicleSpeedAndPlace(g, reinterpret_cast<game::VehicleSpeedRecord*>(&vehicle->track_state),
                             vehicle);
  g.ctx.f1.f64 = double(float(*At<f32_be>(kTickLength)));
  g.Call(sub_820B6330, vehicle);  // Vehicle::PhysicsStep
  game::VehicleStatusUpdate(g, &vehicle->track_state, vehicle, nullptr, true);
}

// Vehicle::PlaceOnRoute, no lateral offset.
void PlaceVehicle(Guest& g, Vehicle* vehicle, route::Place* place, float speed_kmh, int32_t lane) {
  g.ctx.f1.f64 = double(speed_kmh);
  g.ctx.f2.f64 = 0.0;
  g.Call(sub_820C3418, vehicle, place, 0u, lane, 1u);  // Vehicle::PlaceOnRoute
}

// Only a vehicle in use (slot ticks > 0) is taken.
void TakeVehicle(Guest& g, RaceRacers& manager, RaceRacer& entry) {
  if (!HasVehicle(entry) || SlotOf(manager, entry.vehicle) <= 0) {
    return;
  }
  entry.flags = entry.flags & ~Flags::kActive;
  g.Call(sub_820C1F00, game::VehicleGet(entry.vehicle));  // Vehicle::RemoveFromWorld
  SetSlot(manager, entry.vehicle, 0);
  entry.vehicle = kNoVehicle;
}

void TakeTraffic(Guest& g, RaceRacers& manager, RaceRacer& entry) {
  g.Call(sub_820C1F00, game::VehicleGet(entry.vehicle));  // Vehicle::RemoveFromWorld
  entry.flags = 0;
  SetSlot(manager, entry.vehicle, 0);
  entry.vehicle = kNoVehicle;
}

// Unchecked 32-bit index, as the original.
void ListRacer(RaceRacers& manager, RaceRacer* entry) {
  *guest::Element<ptr<RaceRacer>>(AddressOf(manager.racers), uint32_t(int32_t(manager.count))) = entry;
  manager.count = manager.count + 1;
}

void ListOpponent(RaceRacers& manager, RaceRacer* entry) {
  ListRacer(manager, entry);
  manager.opponents_with_vehicle = manager.opponents_with_vehicle + 1;
}

void ListTraffic(RaceRacers& manager, RaceRacer* entry) {
  ListRacer(manager, entry);
  manager.traffic_with_vehicle = manager.traffic_with_vehicle + 1;
}

RaceRacer* TrafficEntry(RaceRacers& manager, int k) {
  return &manager.entries[RaceRacers::kRecordEntries + k];
}
constexpr int kTrafficEntries = RaceRacers::kEntries - RaceRacers::kRecordEntries;

// RaceManager::GiveVehicle: stage racers start at their record's start and
// speed (held at speed 0). Returns whether one was free.
bool GiveVehicle(Guest& g, RaceRacers& manager, RaceRacer& entry) {
  const int32_t free = FreeVehicle(manager);
  if (free < 0) {
    return false;
  }
  const uint32_t handle = uint32_t(free);
  entry.vehicle = handle;
  Vehicle* vehicle = game::VehicleGet(handle);
  RacerRecord& record = RecordOf(entry.record);
  SetUpVehicle(g, manager, handle, &record.car);
  route::Place place;
  float speed;
  if (entry.flags & Flags::kStage) {
    place = record.start;
    speed = record.start_speed;
    if (speed == 0.0f) {
      vehicle->dynamics.unknown_2384 = 1;
    }
  } else {
    place = entry.place;
    speed = kPlacingSpeed;
  }
  guest::StackFrame frame(g.ctx, 96);
  route::Place* at = At<route::Place>(frame.Local(80));
  *at = place;
  PlaceVehicle(g, vehicle, at, speed, 0);
  StartVehicle(g, handle, vehicle);
  entry.flags = entry.flags | Flags::kReset | Flags::kActive;
  SetSlot(manager, handle, 1);
  return true;
}

// RaceManager::ResetVehicles
void ResetVehicles(Guest& g, RaceRacers& manager, bool mark_reset) {
  manager.count = 0;
  manager.opponents_with_vehicle = 0;
  manager.traffic_with_vehicle = 0;
  auto reset = [&](RaceRacer& entry) {
    SetUpVehicle(g, manager, entry.vehicle, &RecordOf(entry.record).car);
    if (mark_reset) {
      entry.flags = entry.flags | Flags::kReset;
    }
    SetSlot(manager, entry.vehicle, 1);
    ClearInput(entry.vehicle);
    SetUpDriver(g, entry, &RecordOf(entry.record).unknown_3912);
  };
  for (int32_t i = 0; i < manager.entry_count; i++) {
    RaceRacer& entry = manager.entries[i];
    if (HasVehicle(entry)) {
      reset(entry);
      ListOpponent(manager, &entry);
    }
  }
  for (int k = 0; k < kTrafficEntries; k++) {
    RaceRacer& entry = *TrafficEntry(manager, k);
    if (HasVehicle(entry)) {
      reset(entry);
      ListTraffic(manager, &entry);
    }
  }
  manager.traffic_ticks = 0;
}

// --- Sorting entries by distance ---

// Humans first, stage racers and item cars next, the rest by ground
// distance + 1 m.
constexpr float kFirstKey = 0.0f;   // 0x82000A24
constexpr float kSecondKey = 0.01f;  // 0x820021EC
constexpr float kDistanceStart = 1.0f;  // 0x82000A20

// TrackRoute::SlicePoint point 0, w 0.
Vector SliceCenter(Guest& g, route::Place place) {
  Vector point;
  route::SlicePoint(g, reinterpret_cast<route::Point3*>(&point), 0, uint16_t(place.section),
                    place.slice);
  point.w = 0.0f;
  return point;
}

uint8_t BranchOf(route::Place place) { return TheRoute()->SectionAt(uint16_t(place.section))->branch; }

// y dropped.
float GroundDistance(Guest& g, const Vector& point, const Vector& from) {
  Vector d = VecSub(g, point, from);
  d.y = kFirstKey;
  return VecNormalize(g, d);
}

// Guest stack SortedList: its nodes link by guest address.
struct SortedFrame {
  explicit SortedFrame(Guest& g) : frame(g.ctx, 1712), list(At<SortedList>(frame.Local(80))) { list->Clear(); }
  guest::StackFrame frame;
  SortedList* list;
};

template <typename F>
void ForEachSorted(const SortedList& list, F f) {
  int32_t n = 0;
  for (const SortedList::Node* node = list.smallest; node != nullptr; node = node->larger) {
    f(*At<RaceRacer>(node->value), float(node->key), n++);
  }
}

enum class SortKey { kTake, kFirst, kSecond, kDistance };

// Entries out of the race, or on a branch that doesn't meet the place's,
// lose their vehicle.
void SortEntries(Guest& g, RaceRacers& manager, SortedList& list, route::Place place,
                 bool second_first) {
  const uint8_t branch = BranchOf(place);
  for (int32_t i = 0; i < manager.entry_count; i++) {
    RaceRacer& entry = manager.entries[i];
    const uint32_t flags = entry.flags;
    SortKey kind = SortKey::kDistance;
    if (flags & (Flags::kRestart | Flags::kOut)) {
      kind = SortKey::kTake;
    } else if ((flags & Flags::kHuman) || (second_first && (flags & Flags::kSecondHuman))) {
      kind = SortKey::kFirst;
    } else if (flags & (Flags::kStage | Flags::kItem)) {
      kind = SortKey::kSecond;
    } else if (!BranchesMeet(branch, BranchOf(entry.place))) {
      kind = SortKey::kTake;
    }
    if (kind == SortKey::kTake) {
      TakeVehicle(g, manager, entry);
      continue;
    }
    float key = kind == SortKey::kFirst ? kFirstKey : kSecondKey;
    if (kind == SortKey::kDistance) {
      const Vector point = SliceCenter(g, entry.place);
      const Vector from = SliceCenter(g, place);
      key = GroundDistance(g, point, from) + kDistanceStart;
    }
    SortedListInsert(g, list, AddressOf(&entry), double(key));
  }
}

void TakePastFourth(Guest& g, RaceRacers& manager, const SortedList& list) {
  constexpr int32_t kKept = 4;
  ForEachSorted(list, [&](RaceRacer& entry, float, int32_t n) {
    if (n >= kKept) {
      TakeVehicle(g, manager, entry);
    }
  });
}

void ListTrafficInUse(RaceRacers& manager) {
  manager.traffic_with_vehicle = 0;
  for (int k = 0; k < kTrafficEntries; k++) {
    RaceRacer* entry = TrafficEntry(manager, k);
    if (entry->flags != 0) {
      ListTraffic(manager, entry);
    }
  }
}

constexpr int32_t kMostOpponents = 4;

// Up to four: nearer than `give` get one, up to `keep` keep theirs, the rest
// lose it. Returns false when no vehicle was free.
bool GiveByDistance(Guest& g, RaceRacers& manager, const SortedList& list, float give, float keep,
                    bool stop_when_full) {
  for (const SortedList::Node* node = list.smallest; node != nullptr; node = node->larger) {
    RaceRacer& entry = *At<RaceRacer>(node->value);
    const float key = node->key;
    if (uint32_t(int32_t(manager.opponents_with_vehicle)) >= uint32_t(kMostOpponents)) {
      TakeVehicle(g, manager, entry);
      continue;
    }
    if (key < give) {
      if (HasVehicle(entry)) {
        ListOpponent(manager, &entry);
        continue;
      }
      if (!GiveVehicle(g, manager, entry)) {
        if (stop_when_full) {
          return false;
        }
        constexpr uint32_t kNoVehicleText = 0x820098FC;
        g.Call(sub_821611F0, 500u, 220u, 0u, kNoVehicleText);  // Compiled-out print.
        continue;
      }
      ListOpponent(manager, &entry);
      ClearInput(entry.vehicle);
      SetUpDriver(g, entry, &RecordOf(entry.record).unknown_3912);
    } else if (key > keep) {
      TakeVehicle(g, manager, entry);
    } else if (HasVehicle(entry)) {
      ListOpponent(manager, &entry);
    }
  }
  return true;
}

RaceRacer* FirstHumanEntry(RaceRacers& manager) {
  for (int32_t i = 0; i < manager.entry_count; i++) {
    if (manager.entries[i].flags & Flags::kHuman) {
      return &manager.entries[i];
    }
  }
  return nullptr;
}

// Vehicle::Identity's place.
route::Place VehiclePlace(const RaceRacer& entry) {
  const game::RoutePosition& at = game::VehicleGet(entry.vehicle)->route_position;
  route::Place place;
  place.section = int16_t(uint16_t(at.section));
  place.slice = int16_t(uint16_t(at.slice));
  return place;
}

// RaceManager::ListRacers: without a human the game reads address 20; we skip.
void ListRacers(Guest& g, RaceRacers& manager) {
  RaceRacer* human = FirstHumanEntry(manager);
  if (human == nullptr) {
    return;
  }
  const route::Place place = VehiclePlace(*human);
  manager.count = 0;
  manager.opponents_with_vehicle = 0;
  SortedFrame sorted(g);
  SortEntries(g, manager, *sorted.list, place, false);
  ForEachSorted(*sorted.list, [&](RaceRacer& entry, float, int32_t) {
    if (HasVehicle(entry)) {
      ListOpponent(manager, &entry);
    }
  });
  ListTrafficInUse(manager);
}

// RaceManager::Refresh: without a human the game reads address 20; we skip.
void Refresh(Guest& g, RaceRacers& manager) {
  constexpr float kGive = 330.0f;  // 0x820098AC
  constexpr float kKeep = 380.0f;  // 0x820098B0
  constexpr uint32_t kNoTraffic = 0x4000;
  RaceRacer* human = FirstHumanEntry(manager);
  if (human == nullptr) {
    return;
  }
  const route::Place place = VehiclePlace(*human);
  manager.count = 0;
  manager.opponents_with_vehicle = 0;
  manager.traffic_with_vehicle = 0;
  SortedFrame sorted(g);
  SortEntries(g, manager, *sorted.list, place, true);
  TakePastFourth(g, manager, *sorted.list);
  GiveByDistance(g, manager, *sorted.list, kGive, kKeep, true);
  if (TheRaceData()->camera_flags & kNoTraffic) {
    for (int k = 0; k < kTrafficEntries; k++) {
      RaceRacer& entry = *TrafficEntry(manager, k);
      if (entry.flags != 0 && HasVehicle(entry)) {
        TakeTraffic(g, manager, entry);
      }
    }
  } else {
    ListTrafficInUse(manager);
  }
}

// RaceManager::StreamOpponents: `around` must have a vehicle.
void StreamOpponents(Guest& g, RaceRacers& manager, const RaceRacer& around, float give,
                     float keep) {
  const route::Place place = VehiclePlace(around);
  manager.opponents_with_vehicle = 0;
  SortedFrame sorted(g);
  SortEntries(g, manager, *sorted.list, place, true);
  TakePastFourth(g, manager, *sorted.list);
  GiveByDistance(g, manager, *sorted.list, give, keep, false);
}

// --- Traffic ---

// Traffic models 55-70 by running pick; table B for branches 7, 8, 13, 14.
constexpr int kTrafficPicks = 42;
constexpr int32_t kFirstTrafficModel = 55;
constexpr uint8_t kTrafficModels[kTrafficPicks] = {
    55, 62, 56, 64, 57, 58, 59, 60, 61, 57, 62, 63, 60, 69, 55, 56, 57, 58, 59, 60, 61,
    55, 62, 63, 57, 64, 68, 69, 55, 56, 57, 58, 59, 55, 60, 61, 62, 63, 65, 68, 62, 56};
constexpr uint8_t kTrafficModelsB[kTrafficPicks] = {
    55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 67, 68, 69, 55, 57, 58, 65, 59, 60, 56, 61,
    62, 70, 63, 65, 68, 69, 56, 57, 58, 59, 60, 61, 55, 66, 62, 63, 65, 68, 55, 56, 59};

// Traffic::PickModel: returns 0-15. A negative pick (never made) wraps here;
// the game reads before its table.
int32_t PickTrafficModel(int32_t pick, uint32_t branch) {
  const bool other = branch == 7 || branch == 8 || branch == 13 || branch == 14;
  const uint8_t* table = other ? kTrafficModelsB : kTrafficModels;
  int32_t index = pick % kTrafficPicks;
  if (index < 0) {
    index += kTrafficPicks;
  }
  return int32_t(table[index]) - kFirstTrafficModel;
}

void MakeTraffic(RaceRacers& manager, RaceRacer& entry, int32_t model, uint32_t flags,
                 int32_t pick) {
  entry.unknown_4 = model;
  entry.flags = flags;
  entry.record = manager.unknown_2804[model];
  entry.traffic_pick = uint32_t(pick);
  while (int32_t(uint32_t(entry.traffic_pick)) > kTrafficPicks) {
    entry.traffic_pick = entry.traffic_pick - kTrafficPicks;
  }
}

constexpr uint32_t kTrafficFlags = Flags::kTraffic | Flags::kActive;  // 0x42
constexpr uint32_t kNoTrafficRaceFlag = 0x4000;
constexpr uint32_t kNoNewTrafficRaceFlag = 0x2000;
constexpr uint32_t kTrafficAheadRaceFlag = 0x1000;
constexpr uint32_t kTrafficTicks = 90;  // Between two new traffic cars.
constexpr float kTrafficClearance = 20.0f;  // 0x82002520, from every racer

// fctiwz: toward zero, saturated (NaN as the lowest).
int32_t TruncateWord(float value) {
  const double v = double(value);
  if (!(v > -2147483649.0)) {
    return INT32_MIN;
  }
  if (v >= 2147483648.0) {
    return INT32_MAX;
  }
  return int32_t(v);
}

// RaceManager::StreamTraffic: `second` is the other player in a two-player
// race. New traffic spawns behind the leader when it drives the wrong way or
// is slower than 70 km/h / 1.5.
void StreamTraffic(Guest& g, RaceRacers& manager, const RaceRacer& leader, float near, float drop,
                   const RaceRacer* second) {
  Vehicle* lead = game::VehicleGet(leader.vehicle);
  const route::Place lead_place = VehiclePlace(leader);
  route::Place other_place = lead_place;
  if (second != nullptr) {
    other_place = VehiclePlace(*second);
  }
  const float slice_length = TheRoute()->file->slice_length;
  RaceData* race = TheRaceData();
  manager.traffic_with_vehicle = 0;
  if (race->camera_flags & kNoTrafficRaceFlag) {
    for (int k = 0; k < kTrafficEntries; k++) {
      RaceRacer& entry = *TrafficEntry(manager, k);
      if (entry.flags != 0) {
        TakeTraffic(g, manager, entry);
      }
    }
    return;
  }
  const Vector lead_point = SliceCenter(g, lead_place);
  Vector other_point;
  if (second != nullptr) {
    other_point = SliceCenter(g, other_place);
  }
  for (int k = 0; k < kTrafficEntries; k++) {
    RaceRacer& entry = *TrafficEntry(manager, k);
    if (entry.flags == 0) {
      continue;
    }
    CountSlotTick(manager, entry.vehicle);
    const Vector point = SliceCenter(g, VehiclePlace(entry));
    const float from_lead = GroundDistance(g, point, lead_point);
    const float from_other = second != nullptr ? GroundDistance(g, point, other_point) : from_lead;
    if (from_lead > drop && from_other > drop && SlotOf(manager, entry.vehicle) > 0) {
      TakeTraffic(g, manager, entry);
      continue;
    }
    ListTraffic(manager, &entry);
  }
  if (race->camera_flags & kNoNewTrafficRaceFlag) {
    return;
  }
  if (manager.traffic_with_vehicle >= manager.traffic_allowed ||
      uint32_t(manager.traffic_ticks) < kTrafficTicks) {
    if (uint32_t(manager.traffic_ticks) < kTrafficTicks) {
      manager.traffic_ticks = manager.traffic_ticks + 1;
    }
    return;
  }
  manager.traffic_ticks = 0;
  int k = 0;
  int32_t vehicle = -1;
  for (; k < kTrafficEntries; k++) {
    if (TrafficEntry(manager, k)->flags == 0) {
      vehicle = FreeVehicle(manager);
      if (vehicle >= 0) {
        break;
      }
    }
  }
  if (vehicle < 0) {
    return;
  }
  RaceRacer& entry = *TrafficEntry(manager, k);
  // The original's neighbor search for a place ahead can never run (it needs
  // fewer than zero listed cars with 0x800), so it's left out.
  guest::StackFrame frame(g.ctx, 96);
  route::Place* place = At<route::Place>(frame.Local(80));
  *place = lead_place;
  float step;
  bool behind;
  if (lead->track_state.wrong_way != 0) {
    *place = other_place;
    step = drop / slice_length;
    behind = true;
  } else if (race->camera_flags & kTrafficAheadRaceFlag) {
    step = near / slice_length;
    behind = false;
  } else {
    constexpr float kSpeedFactor = 1.5f;  // 0x82002760
    g.Call(sub_820BFF60, lead);  // Vehicle::GetSpeedKmh
    g.ctx.fpscr.disableFlushMode();
    behind = float(g.ctx.f1.f64) * kSpeedFactor < kPlacingSpeed;
    if (behind) {
      *place = other_place;
    }
    step = near / slice_length;
  }
  const int32_t slices = TruncateWord(behind ? kDistanceStart - step : step);
  StepToMainRoad(g, place, int16_t(slices), -1);
  Vector at = SliceCenter(g, *place);
  at.y = kFirstKey;
  RaceRacers* all = game::TheRaceManager();
  for (int32_t i = 0; i < all->count; i++) {
    Vector position = game::VehicleGet(all->racers[i]->vehicle)->dynamics.body->position;
    position.y = kFirstKey;
    if (VecDistance(g, at, position) < kTrafficClearance) {
      return;
    }
  }
  const int32_t pick = int32_t(uint32_t(race->unknown_827864[2]) + entry.traffic_pick + uint32_t(k));
  MakeTraffic(manager, entry, PickTrafficModel(pick, BranchOf(*place)),
              kTrafficFlags | Flags::kReset, pick);
  const int32_t lane = lead->track_state.across < 0.0f ? 0 : 1;
  entry.vehicle = uint32_t(vehicle);
  Vehicle* car = game::VehicleGet(entry.vehicle);
  SetUpVehicle(g, manager, entry.vehicle, &RecordOf(entry.record).car);
  SetSlot(manager, entry.vehicle, 1);
  PlaceVehicle(g, car, place, kPlacingSpeed, lane);
  StartVehicle(g, entry.vehicle, car);
  SetUpTrafficDriver(g, entry);
  ListTraffic(manager, &entry);
}

// --- Entries without a vehicle ---

// Course flags allowing jumps for branch kinds 2 and 3.
constexpr uint32_t kJump2CourseFlag = 0x10, kJump3CourseFlag = 0x20;
constexpr int8_t kBranchKind2 = 2, kBranchKind3 = 3;  // item location = AiPath branch kind
constexpr float kJumpDistanceSquared = 6250000.0f;  // 0x82009910, 2,500 m

int8_t ItemBranchKind(Guest& g, int32_t item) {
  return At<game::ItemRecord>(g.Call(sub_821172E0, item))->location;  // DataTables::Item
}

// RaceManager::JumpSections: moves an unseen kind 2/3 driver onto its branch,
// unless it's within 2,500 m on the human's branch. Each jump clears its flag.
void JumpSections(Guest& g, RaceRacer& entry, const Vector& human, uint32_t human_branch,
                  u32_be& jump2, u32_be& jump3) {
  const int16_t item = int16_t(uint32_t(RecordOf(entry.record).unknown_3912));
  if (item < 0) {
    return;
  }
  const int8_t kind = ItemBranchKind(g, item);
  if (kind != kBranchKind2 && kind != kBranchKind3) {
    return;
  }
  u32_be& allowed = kind == kBranchKind3 ? jump3 : jump2;
  if (allowed == 0) {
    return;
  }
  const uint8_t branch = BranchOf(entry.place);
  const int32_t s = entry.place.section;
  bool kept;
  if (kind == kBranchKind3) {
    kept = branch == 12 || (s >= 79 && s <= 86) || s == 187 || s == 188 || s == 191 || s == 192 ||
           s == 194 || (s >= 251 && s <= 253) || s == 256 || s == 257;
  } else {
    kept = branch == 11 || (s >= 46 && s <= 52) || s == 193 || s == 194 || s == 197 || s == 198 ||
           (s >= 201 && s <= 203) || (s >= 258 && s <= 261) || (s >= 263 && s <= 265);
  }
  if (kept) {
    return;
  }
  if (branch == human_branch) {
    const Vector point = SliceCenter(g, entry.place);
    g.ctx.fpscr.disableFlushMode();
    const float dx = point.x - human.x;
    const float dz = point.z - human.z;
    const float squared = float(std::fma(double(dz), double(dz), double(dx * dx)));
    if (squared < kJumpDistanceSquared) {
      return;
    }
  }
  const bool on_branch_1 = human_branch == 1;
  entry.place.section = kind == kBranchKind3 ? (on_branch_1 ? 252 : 194) : (on_branch_1 ? 259 : 201);
  entry.place.slice = 0;
  allowed = 0;
}

// RaceManager::MoveUnseen: entries without a vehicle step one slice per
// slice time. A kind 2/3 driver already near a jump target turns that jump off.
void MoveUnseen(Guest& g, RaceRacers& manager, const RaceRacer& human) {
  constexpr float kPaceFactor = 1.5428572f;  // 0x82009914
  constexpr float kAheadFactor = 2.0f;       // 0x820021A8
  constexpr float kBehindFactor = 0.8f;      // 0x82001068
  constexpr float kBothFactor = 1.3f;        // 0x820029D0
  Vehicle* vehicle = game::VehicleGet(human.vehicle);
  const route::Place human_place = VehiclePlace(human);
  const Vector human_position = vehicle->dynamics.body->position;
  const RaceData* race = TheRaceData();
  const float slice_length = TheRoute()->file->slice_length;
  const uint32_t human_branch = BranchOf(human_place);
  const bool full = manager.opponents_with_vehicle == kMostOpponents;
  u32_be jump3 = (race->course_flags & kJump3CourseFlag) ? 1u : 0u;
  u32_be jump2 = (race->course_flags & kJump2CourseFlag) ? 1u : 0u;
  for (int32_t i = 0; i < manager.entry_count && (jump2 != 0 || jump3 != 0); i++) {
    const RaceRacer& entry = manager.entries[i];
    const int16_t item = int16_t(uint32_t(RecordOf(entry.record).unknown_3912));
    constexpr uint32_t kSkip = Flags::kOut | Flags::kRestart | Flags::kSecondHuman | Flags::kHuman;
    if (item < 0 || (entry.flags & kSkip) != 0) {
      continue;
    }
    const int32_t s = entry.place.section;
    const bool near3 = s == 187 || s == 188 || s == 193 || s == 194 || (s >= 251 && s <= 253);
    const bool near2 = (s >= 200 && s <= 203) || (s >= 258 && s <= 261);
    if (near3 && jump3 != 0 && ItemBranchKind(g, item) == kBranchKind3) {
      jump3 = 0;
    } else if (near2 && jump2 != 0 && ItemBranchKind(g, item) == kBranchKind2) {
      jump2 = 0;
    }
  }
  for (int32_t i = 0; i < manager.entry_count; i++) {
    RaceRacer& entry = manager.entries[i];
    const uint32_t flags = entry.flags;
    if (flags & (Flags::kRestart | Flags::kOut)) {
      continue;
    }
    if (flags & Flags::kActive) {
      entry.place = VehiclePlace(entry);
      entry.unseen_ticks = kFirstKey;
      CountSlotTick(manager, entry.vehicle);
      continue;
    }
    RacerRecord& record = RecordOf(entry.record);
    g.ctx.fpscr.disableFlushMode();
    entry.unseen_ticks = entry.unseen_ticks + kDistanceStart;
    JumpSections(g, entry, human_position, human_branch, jump2, jump3);
    float slice_time;
    if (full && (human.flags & Flags::kStage) && BranchesMeet(human_branch, BranchOf(entry.place))) {
      slice_time = slice_length * kPaceFactor;
      if (vehicle->track_state.wrong_way == 0) {
        const float pace = game::VehicleDistancePerFrame(g, vehicle);
        if (pace != kFirstKey) {
          slice_time = slice_length / game::VehicleDistancePerFrame(g, vehicle);
        }
      }
    } else {
      slice_time = slice_length * kPaceFactor;
      const i32_be index = i;
      switch (Neighbors(g, &manager, &index)) {
        case 1:
          slice_time = slice_time * kAheadFactor;
          break;
        case 2:
          slice_time = slice_time * kBehindFactor;
          break;
        case 3:
          slice_time = slice_time * kBothFactor;
          break;
        default:
          break;
      }
    }
    g.ctx.fpscr.disableFlushMode();
    if (entry.unseen_ticks < slice_time) {
      continue;
    }
    const int32_t item = record.unknown_3912;  // Whole word here.
    const int32_t kind = item >= 0 ? ItemBranchKind(g, item) : -1;
    game::RoutePositionStep(g, &entry.place, 1, int16_t(kind));
    g.ctx.fpscr.disableFlushMode();
    entry.unseen_ticks = entry.unseen_ticks - slice_time;
  }
}

// --- Neighbors ---

// First and last slice centers, y 0.
struct GroundLine {
  Vector from;
  Vector to;
};

GroundLine SectionLine(Guest& g, int16_t section) {
  const int16_t last = int16_t(TheRoute()->SectionAt(uint16_t(section))->slice_count - 1);
  route::Place first, end;
  first.section = section;
  first.slice = 0;
  end.section = section;
  end.slice = last;
  GroundLine line;
  line.from = SliceCenter(g, first);
  line.from.y = kFirstKey;
  line.to = SliceCenter(g, end);
  line.to.y = kFirstKey;
  return line;
}

// RaceManager::NearSegment
bool NearSegment(Guest& g, const GroundLine& line, float radius, const Vector& point) {
  constexpr float kPastStart = 0.0f;  // 0x82000A24
  constexpr float kLengths = 2.0f;    // 0x820021A8
  const Vector along = VecSub(g, line.to, line.from);
  Vector unit = along;
  const float length = VecNormalize(g, unit);
  const Vector to_point = VecSub(g, point, line.from);
  const float t = VecDot(g, to_point, along) / length;
  const Vector foot = VecAdd(g, VecScale(g, unit, t), line.from);
  const float distance = VecDistance(g, foot, point);
  return distance < radius && t > kPastStart && t < length * kLengths;
}

// Branches 11 and 12 neighbor only themselves, the others only other branches.
bool CanNeighbor(uint8_t branch, uint8_t other) {
  if (branch == 11 || branch == 12) {
    return other == branch;
  }
  return other != branch;
}

// RaceManager::BuildNeighbors: each list starts with the section itself.
void BuildNeighbors(Guest& g, RaceRacers& manager) {
  constexpr float kNear = 20.0f;  // 0x82002520
  const int32_t sections = int32_t(uint32_t(TheRoute()->file->section_count));
  for (int32_t i = 0; i < sections; i++) {
    i32_be* list = manager.neighbor_lists[i];
    const uint8_t branch = TheRoute()->SectionAt(uint16_t(i))->branch;
    list[0] = i;
    int32_t count = 1;
    if (branch != 29 && branch != 0) {
      const GroundLine line = SectionLine(g, int16_t(i));
      for (int32_t j = 0; j < sections; j++) {
        const route::Section* other = TheRoute()->SectionAt(uint16_t(j));
        if (j == i || other->branch == 29 || other->branch == 0) {
          continue;
        }
        bool linked = false;
        for (const route::Place& link : other->links) {
          if (link.section != -1 && link.section == i) {
            linked = true;
            break;
          }
        }
        if (linked || !CanNeighbor(branch, other->branch)) {
          continue;
        }
        const GroundLine near = SectionLine(g, int16_t(j));
        if (NearSegment(g, line, kNear, near.from) || NearSegment(g, line, kNear, near.to)) {
          list[count] = j;
          count++;
        }
      }
    }
    manager.neighbor_counts[i] = count;
  }
}

// --- Racers added at the race start ---

// RaceManager::AddRacers: stage racers go behind the player's start (on the
// main road on day 1); traffic records are listed by model instead.
void AddRacers(Guest& g, RaceRacers& manager, game::Racers& racers) {
  constexpr uint32_t kPlayer = 0x1, kPlayer2 = 0x80, kTrafficRecord = 0x4, kHeldBack = 0x100;
  constexpr int32_t kRecordSpacing = 30;  // slices
  constexpr float kGive = 330.0f;         // 0x820098AC
  constexpr float kTrafficSpread = 300.0f;  // 0x820098A8
  constexpr float kTrafficBack = 15.0f;     // 0x820029A8
  constexpr int32_t kTrafficOffset = 15;
  constexpr uint32_t kMostTraffic = 3;
  const float slice_length = TheRoute()->file->slice_length;
  BuildNeighbors(g, manager);
  const int32_t record_count = int32_t(uint32_t(racers.unknown_444768[0]));
  RacerRecord* player = nullptr;
  for (int32_t i = 0; i < record_count; i++) {
    if (racers.records[i].car.unknown_3888 & kPlayer) {
      player = &racers.records[i];
      break;
    }
  }
  if (player == nullptr) {
    return;  // The game reads address 3904.
  }
  RaceData* race = TheRaceData();
  if (race->play_mode == 1 && race->race_mode == 2 && game::race_event::Current() != nullptr) {
    SaveData* save = At<SaveData>(g.Call(sub_82105790, 0u));  // SaveData::Of
    PlaceStarts(g, game::race_event::Current(), int32_t(uint32_t(save->unknown_6108)),
                player->start);
  }
  bool to_main_road = false;
  if (race->play_mode == 1) {
    SaveData* save = At<SaveData>(g.Call(sub_82105790, 0u));  // SaveData::Of
    to_main_road = int32_t(save->day) == 1;
  }
  int32_t stage_step = 1;       // Stage racers: slices behind on the route...
  int32_t stage_back = -1;      // ...or on the main road.
  int32_t others_back = kRecordSpacing;
  for (int32_t i = 0; i < int32_t(uint32_t(racers.unknown_444768[0])); i++) {
    RacerRecord& record = racers.records[i];
    const uint32_t car_flags = record.car.unknown_3888;
    if ((car_flags & (kPlayer | kPlayer2 | 0x2)) == 0) {
      if (car_flags & kTrafficRecord) {
        manager.unknown_2804[manager.unknown_2944] = i;
        manager.unknown_2944 = manager.unknown_2944 + 1;
      }
      continue;
    }
    if ((car_flags & kPlayer) == 0 && (car_flags & kPlayer2) == 0) {
      if (uint16_t(record.start.section) == 0xFFFF) {
        record.start = player->start;
      }
      if (race->stages.HasRacer(i, -1)) {
        record.start = player->start;
        const int32_t item = record.unknown_3912;
        const int16_t kind = int16_t(item >= 0 ? ItemBranchKind(g, item) : -1);
        if (to_main_road) {
          StepToMainRoad(g, &record.start, int16_t(stage_back), kind);
        } else {
          game::RoutePositionStep(g, &record.start, int16_t(stage_step), kind);
        }
        stage_step++;
        stage_back--;
      } else if (record.unknown_3912 >= 0 && record.unknown_3916 >= 0) {
        const RaceEvent* event = At<RaceEvent>(*At<u32_be>(kRaceEvent));
        record.start = guest::Element<RaceEventEntry>(event->list.address,
                                                      uint32_t(int32_t(record.unknown_3916)))->start;
        others_back += kRecordSpacing;
      } else {
        StepToMainRoad(g, &record.start, int16_t(others_back), -1);
        others_back += kRecordSpacing;
      }
    }
    RaceRacer& entry = manager.entries[manager.entry_count];
    entry.record = i;
    entry.unknown_4 = manager.entry_count;
    entry.place = record.start;
    entry.flags = Flags::kEntry;
    if (car_flags & kPlayer) {
      entry.flags = Flags::kHuman;
    } else if (car_flags & kPlayer2) {
      entry.flags = Flags::kSecondHuman;
    }
    if (car_flags & kHeldBack) {
      entry.flags = entry.flags | Flags::kRestart;
    }
    manager.entry_count = manager.entry_count + 1;
  }
  // First vehicles: the human, then by distance.
  const route::Place start = player->start;
  const uint8_t branch = BranchOf(start);
  SortedFrame sorted(g);
  for (int32_t i = 0; i < manager.entry_count; i++) {
    RaceRacer& entry = manager.entries[i];
    if (entry.flags & Flags::kRestart) {
      continue;
    }
    float key = kFirstKey;
    if ((entry.flags & Flags::kHuman) == 0) {
      if (!BranchesMeet(branch, BranchOf(entry.place))) {
        continue;
      }
      key = GroundDistance(g, SliceCenter(g, entry.place), SliceCenter(g, start));
    }
    SortedListInsert(g, *sorted.list, AddressOf(&entry), double(key));
  }
  manager.opponents_with_vehicle = 0;
  for (const SortedList::Node* node = sorted.list->smallest; node != nullptr; node = node->larger) {
    RaceRacer& entry = *At<RaceRacer>(node->value);
    if (uint32_t(int32_t(manager.opponents_with_vehicle)) >= uint32_t(kMostOpponents) ||
        !(float(node->key) < kGive)) {
      entry.flags = entry.flags & ~Flags::kActive;
      continue;
    }
    entry.flags = entry.flags | Flags::kActive;
    entry.vehicle = uint32_t(int32_t(manager.count));
    manager.racers[manager.count] = &entry;
    SetSlot(manager, uint32_t(int32_t(manager.count)), 1);
    ClearInput(entry.vehicle);
    SetUpDriver(g, entry, &RecordOf(entry.record).unknown_3912);
    manager.opponents_with_vehicle = manager.opponents_with_vehicle + 1;
    manager.count = manager.count + 1;
  }
  manager.traffic_allowed = int32_t(std::min(uint32_t(racers.unknown_444768[2]), kMostTraffic));
  const int32_t traffic = manager.traffic_allowed;
  manager.traffic_with_vehicle = 0;
  if (traffic == 0 || manager.unknown_2944 == 0 || (race->camera_flags & kNoNewTrafficRaceFlag)) {
    return;
  }
  g.ctx.fpscr.disableFlushMode();
  const float per_slice = 1.0f / slice_length;
  const int32_t back = TruncateWord(
      float(std::fma(double(per_slice), double(kTrafficSpread), -double(kTrafficBack))));
  const int32_t spacing = TruncateWord((kTrafficSpread / float(traffic + 1)) * per_slice);
  guest::StackFrame frame(g.ctx, 96);
  route::Place* ahead = At<route::Place>(frame.Local(80));
  route::Place* place = At<route::Place>(frame.Local(84));
  *ahead = start;
  StepToMainRoad(g, ahead, int16_t(back), -1);
  const uint32_t seed_step = race->unknown_827864[2];
  const int32_t half = spacing / 2;
  const int32_t quarter = spacing / 4;
  int32_t offset = -2 * spacing;
  uint32_t seed = 0;
  int32_t model = 0;
  for (int32_t k = 0; k < traffic; k++) {
    RaceRacer& entry = *TrafficEntry(manager, k);
    *place = *ahead;
    // Recompiled division gives 0 for a 0 divisor; the 360 traps.
    const int32_t mixed = int32_t(uint32_t(race->unknown_827864[2]) + uint32_t(model));
    const int32_t rest = half != 0 ? mixed % half : mixed;
    int32_t slices = offset - rest + quarter;
    slices += slices > 0 ? kTrafficOffset : -kTrafficOffset;
    const int32_t pick = int32_t(seed) % 10 + int32_t(uint32_t(entry.traffic_pick)) + k;
    StepToMainRoad(g, place, int16_t(slices), -1);
    model = PickTrafficModel(pick, BranchOf(*place));
    MakeTraffic(manager, entry, model, kTrafficFlags, pick);
    entry.vehicle = uint32_t(int32_t(manager.count));
    manager.racers[manager.count] = &entry;
    SetSlot(manager, entry.vehicle, 1);
    manager.count = manager.count + 1;
    manager.traffic_with_vehicle = manager.traffic_with_vehicle + 1;
    ClearInput(entry.vehicle);
    SetUpTrafficDriver(g, entry);
    entry.place = *place;
    offset += -2 * spacing;
    seed += seed_step;
  }
}

// RaceWorld::OnLoaded: held stages set 0x2000 (no new traffic); 30 settle
// ticks after placing.
void OnLoaded(Guest& g) {
  constexpr uint32_t kStageHeld = 0x2000, kLoaded = 0x200;
  constexpr int kSettleTicks = 30;
  RaceData* race = TheRaceData();
  const uint32_t stage_type = race->stages.StageAt(-1).unknown_0;
  const bool held = race->stages.IsType2Or3(-1) || (race->play_mode == 6 && stage_type != 1);
  if (held) {
    race->camera_flags = race->camera_flags | kStageHeld;
  }
  g.Call(sub_820C39E0);  // Vehicles::Create
  for (uint32_t i = 0; i < uint32_t(game::kRaceVehicles); i++) {
    Vehicle* vehicle = game::VehicleGet(i);
    g.Call(sub_820C2F70, vehicle, &race->racers.records[0].car);  // Vehicle::SetUp
    g.Call(sub_820C1F00, vehicle);                                // Vehicle::RemoveFromWorld
  }
  g.Call(sub_82139C80);  // AiDrivers::Create
  CreateManager(g);
  RaceRacers* manager = game::TheRaceManager();
  if (manager == nullptr) {
    return;  // operator new failed; the game goes on through address 0.
  }
  AddRacers(g, *manager, race->racers);
  for (int32_t i = 0; i < manager->count; i++) {
    const RaceRacer* entry = manager->racers[i];
    g.Call(sub_820C31D0, game::VehicleGet(entry->vehicle), &RecordOf(entry->record).car);  // Vehicle::ResetForCar
  }
  for (int32_t i = 0; i < manager->count; i++) {
    const RaceRacer* entry = manager->racers[i];
    Vehicle* vehicle = game::VehicleGet(entry->vehicle);
    RacerRecord& record = RecordOf(entry->record);
    const bool in_stage = race->stages.HasRacer(entry->record, -1);
    vehicle->dynamics.unknown_2384 = held && in_stage ? 1 : 0;
    const int32_t lane = race->race_mode == 0 || race->race_mode == 1 ? -1 : i % 2;
    guest::StackFrame frame(g.ctx, 96);
    route::Place* place = At<route::Place>(frame.Local(80));
    *place = route::ClampPlace(manager->racers[i]->place);
    PlaceVehicle(g, vehicle, place, record.start_speed, lane);
  }
  for (int tick = 0; tick < kSettleTicks; tick++) {
    g.Call(sub_82138058);  // AiDrivers::UpdateAll
    for (int32_t i = 0; i < manager->count; i++) {
      const RaceRacer* entry = manager->racers[i];
      Vehicle* vehicle = game::VehicleGet(entry->vehicle);
      // Built on the stack (bytes the clear leaves are 0 here), then copied.
      guest::StackFrame frame(g.ctx, 112);
      game::CarInput* driven = At<game::CarInput>(frame.Local(80));
      std::memset(driven, 0, sizeof(*driven));
      g.Call(sub_8215D5C8, driven, entry->vehicle, 1u);  // AiDriver::DriveCar
      *At<game::CarInput>(*guest::Element<u32_be>(game::kCarInputs, entry->vehicle & 0xFF)) = *driven;
      game::VehicleTick(g, vehicle, entry->vehicle, nullptr, true);
    }
    g.Call(sub_820FF1A0, *At<u32_be>(kTrackCollision));  // TrackCollision::Tick
  }
  for (int32_t i = 0; i < manager->count; i++) {
    const RaceRacer* entry = manager->racers[i];
    game::VehicleGet(entry->vehicle)->track_state.trip = RecordOf(entry->record).unknown_3920;
  }
  ListRacers(g, *manager);
  race->camera_flags = race->camera_flags | kLoaded;
  KeepItemCarPosition(g);
}

// --- Start placement ---

RaceRacer* PlayerEntry() {
  game::Racers& racers = TheRaceData()->racers;
  for (int32_t i = 0; i < int32_t(uint32_t(racers.unknown_444768[0])); i++) {
    if (racers.records[i].car.unknown_3888 & 0x1) {
      return EntryOfRecord(i);
    }
  }
  return nullptr;
}

// Drives and ticks the racers `settles` accepts.
template <typename F>
void SettleTicks(Guest& g, int ticks, F settles) {
  for (int tick = 0; tick < ticks; tick++) {
    g.Call(sub_82138058);  // AiDrivers::UpdateAll
    for (int32_t i = 0; i < game::RaceRacerCount(); i++) {
      RaceRacer& entry = *game::TheRaceManager()->racers[i];
      Vehicle* vehicle = game::VehicleGet(entry.vehicle);
      if (!settles(entry)) {
        continue;
      }
      // Built on the stack (bytes the clear leaves are 0 here), then copied.
      guest::StackFrame frame(g.ctx, 112);
      game::CarInput* driven = At<game::CarInput>(frame.Local(80));
      std::memset(driven, 0, sizeof(*driven));
      g.Call(sub_8215D5C8, driven, entry.vehicle, 1u);  // AiDriver::DriveCar
      *At<game::CarInput>(*guest::Element<u32_be>(game::kCarInputs, entry.vehicle & 0xFF)) = *driven;
      game::VehicleTick(g, vehicle, entry.vehicle, nullptr, true);
      entry.place = VehiclePlace(entry);
    }
    g.Call(sub_820FF1A0, *At<u32_be>(kTrackCollision));  // TrackCollision::Tick
  }
}

// RaceStart::Place: standing start. Race mode 8 is a linked race: each car
// starts at the link's place, still.
void PlaceStart(Guest& g, game::RaceStates* states, bool settle, bool main_road) {
  constexpr int32_t kLinkedRaceMode = 8;
  constexpr uint32_t kLinkHalfwords = 0x826B65DA;  // linked start section, slice
  RaceData* race = TheRaceData();
  route::Place player_place;
  player_place.section = -1;
  player_place.slice = -1;
  if (const RaceRacer* player = PlayerEntry()) {
    player_place = player->place;
  }
  bool back_on_main_road = main_road;
  if (!back_on_main_road && race->play_mode == 1) {
    SaveData* save = At<SaveData>(g.Call(sub_82105790, 0u));  // SaveData::Of
    back_on_main_road = int32_t(save->day) == 1;
  }
  int32_t placed = 0;
  int32_t ahead = 1;
  int32_t back = -1;
  for (int32_t i = 0; i < game::RaceRacerCount(); i++) {
    RaceRacer& entry = *game::TheRaceManager()->racers[i];
    Vehicle* vehicle = game::VehicleGet(entry.vehicle);
    RacerRecord& record = RecordOf(entry.record);
    if (!race->stages.HasRacer(entry.record, -1)) {
      continue;
    }
    const uint32_t stage_type = race->stages.StageAt(-1).unknown_0;
    const bool linked = race->race_mode == kLinkedRaceMode;
    vehicle->dynamics.unknown_2384 = race->stages.IsType2Or3(-1) || linked ? 1 : 0;
    int32_t lane = placed % 2;
    guest::StackFrame frame(g.ctx, 96);
    route::Place* place = At<route::Place>(frame.Local(80));
    if (linked) {
      if (*At<u32_be>(kLinkWord) != 0) {
        *place = route::Unpack(states->progress->unknown_7244);
      } else {
        place->section = int16_t(uint16_t(At<guest::u16_be>(kLinkHalfwords)[0]));
        place->slice = int16_t(uint16_t(At<guest::u16_be>(kLinkHalfwords)[1]));
      }
      route::ToMainRoad(TheRoute(), place, true);
      const int32_t lanes = TheRoute()->SliceAt(*place).lanes & 0xF;
      if (lane >= lanes) {
        lane = lanes - 1;
        game::RoutePositionStep(g, place, -1, -1);
      }
      PlaceVehicle(g, vehicle, place, 0.0f, lane);
      record.start = *place;
      placed++;
      continue;
    }
    *place = player_place;
    if ((record.car.unknown_3888 & 0x1) == 0) {
      const int32_t item = record.unknown_3912;
      const int16_t kind = int16_t(item >= 0 ? ItemBranchKind(g, item) : -1);
      const bool along = race->stages.IsType2Or3(-1) || stage_type == 3 || stage_type == 1;
      if (back_on_main_road && !race->stages.IsType2Or3(-1)) {
        StepToMainRoad(g, place, int16_t(back), kind);
      } else if (along) {
        game::RoutePositionStep(g, place, int16_t(ahead), kind);
      } else {
        StepToMainRoad(g, place, int16_t(ahead), kind);
      }
      ahead++;
      back--;
    }
    PlaceVehicle(g, vehicle, place, record.start_speed, lane);
    placed++;
  }
  if (!settle) {
    return;
  }
  const uint32_t stage_type = race->stages.StageAt(-1).unknown_0;
  const int ticks = race->play_mode == 6 && stage_type != 1 ? 300 : 30;
  SettleTicks(g, ticks, [&](const RaceRacer& entry) { return race->stages.HasRacer(entry.record, -1); });
}

// RaceStart::PlaceRolling: item cars (all AI on day 1 or held stages) roll
// from the player's place.
void PlaceRolling(Guest& g, game::RaceStates* states, bool settle) {
  constexpr float kRollingSpeed = 70.0f;  // 0x82009734
  PlaceStart(g, states, false, false);
  RaceData* race = TheRaceData();
  const RaceRacer* player = PlayerEntry();
  if (player == nullptr) {
    return;  // The game reads address 8.
  }
  bool all = false;
  if (race->play_mode == 1) {
    SaveData* save = At<SaveData>(g.Call(sub_82105790, 0u));  // SaveData::Of
    all = int32_t(save->day) == 1 || race->stages.IsType2Or3(-1);
  }
  int32_t placed = 0;
  int32_t ahead = 10;
  int32_t back = -10;
  for (int32_t i = 0; i < game::RaceRacerCount(); i++) {
    RaceRacer& entry = *game::TheRaceManager()->racers[i];
    Vehicle* vehicle = game::VehicleGet(entry.vehicle);
    RacerRecord& record = RecordOf(entry.record);
    if (!race->stages.HasRacer(entry.record, -1)) {
      continue;
    }
    vehicle->dynamics.unknown_2384 = 0;
    if ((record.car.unknown_3888 & 0x1) != 0 || ((entry.flags & Flags::kItem) == 0 && !all)) {
      continue;
    }
    entry.place = player->place;
    StepToMainRoad(g, &entry.place, int16_t(all ? ahead : back), -1);
    PlaceVehicle(g, vehicle, &entry.place, kRollingSpeed, placed % 2);
    placed++;
    ahead += 2;
    back -= 2;
  }
  if (!settle) {
    return;
  }
  SettleTicks(g, 30, [&](const RaceRacer& entry) {
    return (entry.flags & Flags::kItem) != 0 && race->stages.HasRacer(entry.record, -1);
  });
}

// --- State machine ---

// Guest handler addresses.
constexpr uint32_t kOnLoad = 0x8216E3F8;          // RaceWorld::OnLoad
constexpr uint32_t kOnLoaded = 0x82171950;        // RaceWorld::OnLoaded
constexpr uint32_t kNothing = 0x821611F0;         // empty function
constexpr uint32_t kRelease = 0x8216F220;         // RaceWorld::Release
constexpr uint32_t kReleaseForStage = 0x8216F280;  // RaceWorld::ReleaseForStage
constexpr uint32_t kTick = 0x82172A80;            // RaceWorld::Tick
constexpr uint32_t kAbort = 0x8216F1C8;           // RaceWorld::Abort
constexpr uint32_t kPausedTick = 0x8216E408;      // RaceWorld::OnPausedTick
constexpr uint32_t kUnload = 0x8216F110;          // RaceWorld::Unload

// States: 1 loading track, 2 waiting for course (message 3: loaded), 3 ready,
// 7 racing, 24 paused, 32 aborted, 37 ending, 35 done.
constexpr game::Transition kWorldRules[] = {
    {1, 0, kOnLoad, 2},        {2, 3, kOnLoaded, 0},     {2, 0, kNothing, 0},
    {2, 4, 0, 3},              {3, 5, kRelease, 7},      {3, 46, kRelease, 7},
    {3, 17, kReleaseForStage, 7}, {3, 42, 0, 24},       {7, 0, kTick, 0},
    {7, 28, kRelease, 0},      {7, 29, 0, 24},           {7, 31, 0, 24},
    {7, 58, 0, 24},            {7, 44, kAbort, 32},      {24, 0, kPausedTick, 0},
    {24, 29, 0, 7},            {24, 58, 0, 7},           {24, 44, kAbort, 32},
    {24, 0, kPausedTick, 0},   {24, 31, 0, 7},           {7, 49, 0, 37},
    {24, 49, 0, 37},           {37, 0, kNothing, 0},     {37, 50, kUnload, 35},
};

// RaceWorld::Init
void InitWorld(game::RaceWorldMachine* world) {
  world->machine.state = 1;
  world->ticking = 0;
  RaceData* race = TheRaceData();
  if (race->play_mode == 6 && int32_t(uint32_t(race->stages.StageAt(-1).unknown_76)) >= 2) {
    world->ticking = 1;
  }
  game::AddTransitions(&world->machine, AddressOf(world), kWorldRules);
}

}  // namespace

// --- Sorted list ---

namespace game {

void SortedListInsert(guest::Guest& g, SortedList& list, uint32_t value, double key) {
  using Node = SortedList::Node;
  g.ctx.fpscr.disableFlushMode();
  Node& node = list.nodes[list.used];
  list.used = list.used + 1;
  node.key = float(key);
  node.value = value;
  Node* at = list.cursor;
  if (list.smallest.get() == nullptr) {
    node.smaller = nullptr;
    node.larger = nullptr;
    list.smallest = &node;
  } else if (double(float(at->key)) > key) {
    // Walk toward smaller keys.
    for (;;) {
      Node* smaller = at->smaller;
      if (smaller == nullptr) {
        at->smaller = &node;
        node.smaller = nullptr;
        node.larger = at;
        list.smallest = &node;
        break;
      }
      at = smaller;
      if (float(at->key) < float(node.key)) {
        Node* larger = at->larger;
        if (larger != nullptr) {
          larger->smaller = &node;
        }
        node.larger = at->larger;
        at->larger = &node;
        node.smaller = at;
        break;
      }
    }
  } else {
    // Walk toward larger keys.
    for (;;) {
      Node* larger = at->larger;
      if (larger == nullptr) {
        at->larger = &node;
        node.smaller = at;
        node.larger = nullptr;
        break;
      }
      at = larger;
      if (float(at->key) > float(node.key)) {
        Node* smaller = at->smaller;
        if (smaller != nullptr) {
          smaller->larger = &node;
        } else {
          list.smallest = &node;
        }
        node.larger = at;
        node.smaller = at->smaller;
        at->smaller = &node;
        break;
      }
    }
  }
  list.cursor = &node;
}

}  // namespace game

#define SBX_RACE_WORLD_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();                  \
  if (!On()) {                          \
    __imp__##name(ctx, base);           \
    return;                             \
  }                                     \
  guest::Guest g(ctx, base);

// RoutePosition::ToMainRoad: r3 position, r4 keep slice.
extern "C" REX_FUNC(sub_82141F90) {
  SBX_RACE_WORLD_FALLBACK(sub_82141F90)
  ctx.r3.u64 = route::ToMainRoad(TheRoute(), At<route::Place>(ctx.r3.u32), ctx.r4.u32 != 0);
}

// RaceWorld::Tick: r3 machine.
extern "C" REX_FUNC(sub_82172A80) {
  SBX_RACE_WORLD_FALLBACK(sub_82172A80)
  Tick(g, At<game::RaceWorldMachine>(ctx.r3.u32));
}

// RaceManager::StreamNear, StreamCruise, StreamTwoPlayers: r3 manager.
extern "C" REX_FUNC(sub_82170D20) {
  SBX_RACE_WORLD_FALLBACK(sub_82170D20)
  StreamNear(g, At<RaceRacers>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821720C0) {
  SBX_RACE_WORLD_FALLBACK(sub_821720C0)
  StreamCruise(g, At<RaceRacers>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82170BE0) {
  SBX_RACE_WORLD_FALLBACK(sub_82170BE0)
  StreamTwoPlayers(g, At<RaceRacers>(ctx.r3.u32));
}

// RaceManager::Create
extern "C" REX_FUNC(sub_8216F478) {
  SBX_RACE_WORLD_FALLBACK(sub_8216F478)
  CreateManager(g);
}

// RaceWorld::ReleaseForStage, RaceManager::KeepItemCarPosition (r3 unread).
extern "C" REX_FUNC(sub_8216F280) {
  SBX_RACE_WORLD_FALLBACK(sub_8216F280)
  ReleaseForStage();
}

extern "C" REX_FUNC(sub_82170E50) {
  SBX_RACE_WORLD_FALLBACK(sub_82170E50)
  KeepItemCarPosition(g);
}

// RaceManager::BranchesMeet: r3, r4 branch bytes.
extern "C" REX_FUNC(sub_8216E708) {
  SBX_RACE_WORLD_FALLBACK(sub_8216E708)
  ctx.r3.u64 = BranchesMeet(uint8_t(ctx.r3.u32), uint8_t(ctx.r4.u32)) ? 1 : 0;
}

// RaceManager::Neighbors: r3 manager, r4 &entry index.
extern "C" REX_FUNC(sub_8216E7C8) {
  SBX_RACE_WORLD_FALLBACK(sub_8216E7C8)
  ctx.r3.s64 = Neighbors(g, At<RaceRacers>(ctx.r3.u32), At<i32_be>(ctx.r4.u32));
}

// RaceEvent::PlaceStartsCurrent: r3 &start kind, r4 &start place.
extern "C" REX_FUNC(sub_821433C0) {
  SBX_RACE_WORLD_FALLBACK(sub_821433C0)
  PlaceStarts(g, At<RaceEvent>(*At<u32_be>(kRaceEvent)), *At<i32_be>(ctx.r3.u32),
              *At<route::Place>(ctx.r4.u32));
}

// RaceEvent::PlaceStarts: r3 event, r4 &start kind, r5 &start place.
extern "C" REX_FUNC(sub_82143120) {
  SBX_RACE_WORLD_FALLBACK(sub_82143120)
  PlaceStarts(g, At<RaceEvent>(ctx.r3.u32), *At<i32_be>(ctx.r4.u32), *At<route::Place>(ctx.r5.u32));
}

// RaceEvent::PlaceGroupDefault: r3 event, r4 &step, r5 &group.
extern "C" REX_FUNC(sub_82142D38) {
  SBX_RACE_WORLD_FALLBACK(sub_82142D38)
  PlaceGroupDefault(g, At<RaceEvent>(ctx.r3.u32), *At<guest::u16_be>(ctx.r4.u32),
                    *At<i32_be>(ctx.r5.u32));
}

// RaceEvent::PlaceGroupAlternating: r3 event, r4/r5 places as words, r6 &step,
// r7 &group.
extern "C" REX_FUNC(sub_82142500) {
  SBX_RACE_WORLD_FALLBACK(sub_82142500)
  PlaceGroupAlternating(g, At<RaceEvent>(ctx.r3.u32), route::Unpack(ctx.r4.u32),
                        route::Unpack(ctx.r5.u32), *At<guest::i16_be>(ctx.r6.u32),
                        *At<i32_be>(ctx.r7.u32));
}

// RaceEvent::PlaceGroupAt: r3 event, r4 &place, r5 step, r6 &group, r7 &both ways.
extern "C" REX_FUNC(sub_821423C8) {
  SBX_RACE_WORLD_FALLBACK(sub_821423C8)
  PlaceGroupAt(g, At<RaceEvent>(ctx.r3.u32), *At<route::Place>(ctx.r4.u32), uint16_t(ctx.r5.u32),
               *At<i32_be>(ctx.r6.u32), *At<u32_be>(ctx.r7.u32) != 0);
}

// RaceEvent::PlaceGroupSplit: r3 event, r4 place word, r5 &step, r6 &group, r7 &mode.
extern "C" REX_FUNC(sub_821422A8) {
  SBX_RACE_WORLD_FALLBACK(sub_821422A8)
  PlaceGroupSplit(g, At<RaceEvent>(ctx.r3.u32), route::Unpack(ctx.r4.u32),
                  *At<guest::i16_be>(ctx.r5.u32), *At<i32_be>(ctx.r6.u32),
                  *At<i32_be>(ctx.r7.u32));
}

// RaceEvent::PlaceEntry: r3 event, r4 route, r5 &list index, r6 place, r7 &step,
// r8 branch masks.
extern "C" REX_FUNC(sub_82141AD8) {
  SBX_RACE_WORLD_FALLBACK(sub_82141AD8)
  PlaceEntry(At<route::Route>(ctx.r4.u32), At<RaceEvent>(ctx.r3.u32),
             *At<guest::i16_be>(ctx.r5.u32), At<route::Place>(ctx.r6.u32),
             *At<guest::i16_be>(ctx.r7.u32), At<u32_be>(ctx.r8.u32));
}

// RaceEvent::Entry: r3 &list index, current event.
extern "C" REX_FUNC(sub_82141E90) {
  SBX_RACE_WORLD_FALLBACK(sub_82141E90)
  const RaceEvent* event = At<RaceEvent>(*At<u32_be>(kRaceEvent));
  ctx.r3.u64 = guest::AddressOf(
      guest::Element<RaceEventEntry>(event->list.address, uint32_t(*At<i32_be>(ctx.r3.u32))));
}

// RaceWorld::OnPausedTick.
extern "C" REX_FUNC(sub_8216E408) {
  SBX_RACE_WORLD_FALLBACK(sub_8216E408)
  ctx.r3.u64 = kPausedTickResult;
}

// SortedList::Clear: r3 list, returned.
extern "C" REX_FUNC(sub_8216E930) {
  SBX_RACE_WORLD_FALLBACK(sub_8216E930)
  guest::At<SortedList>(ctx.r3.u32)->Clear();
}

// SortedList::Insert: r3 list, r4 value, f1 key.
extern "C" REX_FUNC(sub_8216E948) {
  SBX_RACE_WORLD_FALLBACK(sub_8216E948)
  SortedListInsert(g, *At<SortedList>(ctx.r3.u32), ctx.r4.u32, ctx.f1.f64);
}

// SaveData::FirstUnsetFlag: r3 save data.
extern "C" REX_FUNC(sub_82112120) {
  SBX_RACE_WORLD_FALLBACK(sub_82112120)
  ctx.r3.s64 = FirstUnsetFlag(*At<SaveData>(ctx.r3.u32));
}

// SaveData::AddDistance: r3 save data, f1 new distance (r4 unread).
extern "C" REX_FUNC(sub_82116DA0) {
  SBX_RACE_WORLD_FALLBACK(sub_82116DA0)
  AddDistance(g, *At<SaveData>(ctx.r3.u32), ctx.f1.f64);
}

// RoutePosition::StepToMainRoad: r3 position, r4 slices, r5 branch kind.
extern "C" REX_FUNC(sub_8216EDC0) {
  SBX_RACE_WORLD_FALLBACK(sub_8216EDC0)
  ctx.r3.u64 = StepToMainRoad(g, At<route::Place>(ctx.r3.u32), int16_t(ctx.r4.u32),
                              int16_t(ctx.r5.u32));
}

// RaceWorld::OnLoad (r3 unread).
extern "C" REX_FUNC(sub_8216E3F8) {
  SBX_RACE_WORLD_FALLBACK(sub_8216E3F8)
  g.Call(sub_820FF4B8, *At<u32_be>(kTrackCollision));  // TrackCollision::Load
}

// RaceManager::EntryOfRecord: r3 record index.
extern "C" REX_FUNC(sub_8216E450) {
  SBX_RACE_WORLD_FALLBACK(sub_8216E450)
  ctx.r3.u64 = guest::AddressOf(EntryOfRecord(ctx.r3.s32));
}

// RaceManager::ResetWorld: r3 manager.
extern "C" REX_FUNC(sub_8216E510) {
  SBX_RACE_WORLD_FALLBACK(sub_8216E510)
  ResetWorld(g, *At<RaceRacers>(ctx.r3.u32));
}

// RaceWorld::Unload, Abort (r3 machine), Release.
extern "C" REX_FUNC(sub_8216F110) {
  SBX_RACE_WORLD_FALLBACK(sub_8216F110)
  Unload(g);
}

extern "C" REX_FUNC(sub_8216F1C8) {
  SBX_RACE_WORLD_FALLBACK(sub_8216F1C8)
  Abort(g, *At<game::StateTable>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8216F220) {
  SBX_RACE_WORLD_FALLBACK(sub_8216F220)
  ReleaseRacers();
}

// RaceManager::TickVehicles, RefreshVehicles (r3 unread).
extern "C" REX_FUNC(sub_8216F398) {
  SBX_RACE_WORLD_FALLBACK(sub_8216F398)
  TickVehicles(g);
}

extern "C" REX_FUNC(sub_8216F420) {
  SBX_RACE_WORLD_FALLBACK(sub_8216F420)
  RefreshVehicles(g);
}

// RaceManager::Stream: r3 manager.
extern "C" REX_FUNC(sub_821721F8) {
  SBX_RACE_WORLD_FALLBACK(sub_821721F8)
  Stream(g, At<RaceRacers>(ctx.r3.u32));
}

// Empty race world transition handler.
extern "C" REX_FUNC(sub_82172260) {
  SBX_RACE_WORLD_FALLBACK(sub_82172260)
}

// RaceManager::GiveVehicle: r3 manager, r4 entry.
extern "C" REX_FUNC(sub_8216E590) {
  SBX_RACE_WORLD_FALLBACK(sub_8216E590)
  ctx.r3.u64 = GiveVehicle(g, *At<RaceRacers>(ctx.r3.u32), *At<RaceRacer>(ctx.r4.u32)) ? 1 : 0;
}

// RaceManager::ResetVehicles: r3 manager, r4 mark reset.
extern "C" REX_FUNC(sub_8216F5D8) {
  SBX_RACE_WORLD_FALLBACK(sub_8216F5D8)
  ResetVehicles(g, *At<RaceRacers>(ctx.r3.u32), ctx.r4.u32 != 0);
}

// RaceManager::ListRacers, Refresh: r3 manager.
extern "C" REX_FUNC(sub_8216FD10) {
  SBX_RACE_WORLD_FALLBACK(sub_8216FD10)
  ListRacers(g, *At<RaceRacers>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8216F838) {
  SBX_RACE_WORLD_FALLBACK(sub_8216F838)
  Refresh(g, *At<RaceRacers>(ctx.r3.u32));
}

// RaceManager::StreamOpponents: r3 manager, r4 entry, f1 give, f2 keep.
extern "C" REX_FUNC(sub_8216FFD8) {
  SBX_RACE_WORLD_FALLBACK(sub_8216FFD8)
  StreamOpponents(g, *At<RaceRacers>(ctx.r3.u32), *At<RaceRacer>(ctx.r4.u32), float(ctx.f1.f64),
                  float(ctx.f2.f64));
}

// RaceManager::StreamTraffic: r3 manager, r4 leader, r5 other player or 0,
// f1 spawn distance, f2 drop distance.
extern "C" REX_FUNC(sub_821703B8) {
  SBX_RACE_WORLD_FALLBACK(sub_821703B8)
  StreamTraffic(g, *At<RaceRacers>(ctx.r3.u32), *At<RaceRacer>(ctx.r4.u32), float(ctx.f1.f64),
                float(ctx.f2.f64), At<RaceRacer>(ctx.r5.u32));
}

// RaceManager::MoveUnseen: r3 manager, r4 human entry.
extern "C" REX_FUNC(sub_82171CE8) {
  SBX_RACE_WORLD_FALLBACK(sub_82171CE8)
  MoveUnseen(g, *At<RaceRacers>(ctx.r3.u32), *At<RaceRacer>(ctx.r4.u32));
}

// RaceManager::JumpSections: r3 entry, r4 &human position, r5 &human branch,
// r6 &jump2 flag, r7 &jump3 flag.
extern "C" REX_FUNC(sub_821716B8) {
  SBX_RACE_WORLD_FALLBACK(sub_821716B8)
  JumpSections(g, *At<RaceRacer>(ctx.r3.u32), *At<Vector>(ctx.r4.u32), *At<u32_be>(ctx.r5.u32),
               *At<u32_be>(ctx.r6.u32), *At<u32_be>(ctx.r7.u32));
}

// RaceManager::AddRacers: r3 manager, r4 race data racers.
extern "C" REX_FUNC(sub_82170F10) {
  SBX_RACE_WORLD_FALLBACK(sub_82170F10)
  AddRacers(g, *At<RaceRacers>(ctx.r3.u32), *At<game::Racers>(ctx.r4.u32));
}

// RaceManager::BuildNeighbors: r3 &manager->neighbor_lists.
extern "C" REX_FUNC(sub_8216EB60) {
  SBX_RACE_WORLD_FALLBACK(sub_8216EB60)
  BuildNeighbors(g, *At<RaceRacers>(ctx.r3.u32 - uint32_t(offsetof(RaceRacers, neighbor_lists))));
}

// RaceManager::NearSegment: r3 line, f1 radius, r4 point.
extern "C" REX_FUNC(sub_8216EA68) {
  SBX_RACE_WORLD_FALLBACK(sub_8216EA68)
  ctx.r3.u64 =
      NearSegment(g, *At<GroundLine>(ctx.r3.u32), float(ctx.f1.f64), *At<Vector>(ctx.r4.u32)) ? 1 : 0;
}

// Traffic::PickModel: r3 pick, r4 branch.
extern "C" REX_FUNC(sub_8216EF18) {
  SBX_RACE_WORLD_FALLBACK(sub_8216EF18)
  ctx.r3.s64 = PickTrafficModel(ctx.r3.s32, ctx.r4.u32);
}

// RaceWorld::OnLoaded (r3 unread).
extern "C" REX_FUNC(sub_82171950) {
  SBX_RACE_WORLD_FALLBACK(sub_82171950)
  OnLoaded(g);
}

// RaceStart::Place: r3 race states, r4 settle, r5 main road.
extern "C" REX_FUNC(sub_82163CC8) {
  SBX_RACE_WORLD_FALLBACK(sub_82163CC8)
  PlaceStart(g, At<game::RaceStates>(ctx.r3.u32), ctx.r4.u32 != 0, ctx.r5.u32 != 0);
}

// RaceStart::PlaceRolling: r3 race states, r4 settle.
extern "C" REX_FUNC(sub_82164188) {
  SBX_RACE_WORLD_FALLBACK(sub_82164188)
  PlaceRolling(g, At<game::RaceStates>(ctx.r3.u32), ctx.r4.u32 != 0);
}

// RaceWorld::Init: r3 machine.
extern "C" REX_FUNC(sub_82172BE8) {
  SBX_RACE_WORLD_FALLBACK(sub_82172BE8)
  InitWorld(At<game::RaceWorldMachine>(ctx.r3.u32));
}
