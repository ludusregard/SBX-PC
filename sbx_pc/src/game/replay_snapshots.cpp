// Native replay snapshots: race state saved and
// restored for the replay. Each save/restore pair is one field copy list run
// either way (types in game/replay_snapshots.h). The original's memcpys stay
// guest calls.

#include "game/memory.h"
#include "game/physics.h"
#include "game/replay_snapshots.h"

#include "base/settings.h"
#include "game/race_world.h"
#include "game/vehicle.h"
#include "game/vehicle_accessors.h"
#include "renderer/buffers.h"

#include <cstring>


namespace {
using game::RaceReplaySaveStart;
using game::RaceReplaySaveEnd;
using game::RaceReplayRestoreSnapshot;

using game::BodyState;
using game::CollisionObject;
using game::InputRecordings;
using game::Matrix;
using game::RaceRacers;
using game::RaceSnapshot;
using game::Record5232;
using game::Vector;
using game::Member1136;
using game::Member1136Snapshot;
using game::Member4080;
using game::MemberWheelState;
using game::Part464;
using game::PartPoint;
using game::PartShapes;
using game::PartSnapshot;
using game::RoutePosition;
using game::TrackSnapshot;
using game::Vehicle;
using guest::At;
using guest::Guest;
using guest::u32_be;


// Floats by their bits.
template <typename T>
void Copy(T& to, const T& from) {
  std::memcpy(&to, &from, sizeof(T));
}

// Through the game's memcpy (sub_8258CB90), as the original.
template <typename T>
void Memcpy(Guest& g, T& to, const T& from) {
  renderer::Memcpy(g, guest::AddressOf(&to), guest::AddressOf(&from), uint32_t(sizeof(T)));
}

// --- Track positions ---

template <typename To, typename From>
void TransferTrack(Guest& g, To& to, const From& from, RoutePosition* to_routes[5],
                   const RoutePosition* from_routes[5]) {
  to.owner_flags = from.owner_flags;
  to.contact_flags = from.contact_flags;
  Memcpy(g, to.track_state, from.track_state);
  for (int i = 0; i < 5; i++) {
    to_routes[i]->CopyFrom(*from_routes[i]);
  }
}

void VehicleRoutes(Vehicle& vehicle, RoutePosition* routes[5]) {
  routes[0] = &vehicle.route_position;
  for (int i = 0; i < Vehicle::kWheels; i++) {
    routes[i + 1] = &vehicle.wheel_route_positions[i];
  }
}

// --- Parts ---

template <typename To, typename From>
void TransferPart(To& to, const From& from) {
  Copy(to.field_16, from.field_16);
  Copy(to.field_48, from.field_48);
  Copy(to.field_128, from.field_128);
  Copy(to.field_176, from.field_176);
  for (int i = 0; i < 5; i++) {
    Copy(to.points[i].field_0, from.points[i].field_0);
  }
  Copy(to.field_480, from.field_480);
}

// The original's field order.
void CopyPartSnapshot(PartSnapshot& to, const PartSnapshot& from) {
  Copy(to.field_128, from.field_128);
  Copy(to.field_176, from.field_176);
  for (int i = 0; i < 5; i++) {
    Copy(to.points[i].field_0, from.points[i].field_0);
  }
  Copy(to.field_480, from.field_480);
  Copy(to.field_16, from.field_16);
  Copy(to.field_48, from.field_48);
}

void CopyShapes(PartShapes& to, const PartShapes& from) {
  CopyPartSnapshot(to.parts[0], from.parts[0]);
  CopyPartSnapshot(to.parts[1], from.parts[1]);
  Copy(to.field_928, from.field_928);
}

// --- Body states (same layout both ways) ---

void CopyBody(BodyState& to, const BodyState& from) {
  to.field_0 = from.field_0;
  Copy(to.field_4, from.field_4);
  Copy(to.field_16, from.field_16);
  Copy(to.field_64, from.field_64);
  Copy(to.field_128, from.field_128);
  Copy(to.field_176, from.field_176);
  Copy(to.field_400, from.field_400);
}

// --- Member1136 ---

void CopyWheel(MemberWheelState& to, const MemberWheelState& from) {
  Copy(to.field_0, from.field_0);
  Copy(to.field_4, from.field_4);
  Copy(to.field_32, from.field_32);
  Copy(to.field_96, from.field_96);
  Copy(to.field_224, from.field_224);
  Copy(to.field_228, from.field_228);
  Copy(to.field_352, from.field_352);
}

// The original's field order.
template <typename To, typename From>
void TransferMember(Guest& g, To& to, const From& from) {
  Copy(to.field_0, from.field_0);
  Copy(to.field_64, from.field_64);
  Copy(to.field_276, from.field_276);
  Copy(to.field_280, from.field_280);
  Copy(to.field_348, from.field_348);
  for (int i = 0; i < 4; i++) {
    CopyWheel(to.wheels[i], from.wheels[i]);
  }
  Copy(to.field_1904, from.field_1904);
  Copy(to.field_2016, from.field_2016);
  Copy(to.field_2176, from.field_2176);
  Memcpy(g, to.field_2204, from.field_2204);
  Copy(to.field_2348, from.field_2348);
  Copy(to.field_2380, from.field_2380);
  Copy(to.field_2388, from.field_2388);
  Copy(to.field_2400, from.field_2400);
  Copy(to.field_2404, from.field_2404);
  Copy(to.field_2428, from.field_2428);
  Copy(to.field_2416, from.field_2416);
  Copy(to.field_2424, from.field_2424);
  Copy(to.field_2440, from.field_2440);
  Copy(to.field_2444, from.field_2444);
  Copy(to.field_2448, from.field_2448);
  Copy(to.field_2456, from.field_2456);
  Copy(to.field_2464, from.field_2464);
  Copy(to.field_2504, from.field_2504);
  Copy(to.field_2508, from.field_2508);
  Copy(to.field_2512, from.field_2512);
  Copy(to.field_2516, from.field_2516);
  Copy(to.field_2624, from.field_2624);
  Copy(to.field_2628, from.field_2628);
  Copy(to.field_2664, from.field_2664);
  Copy(to.field_2924, from.field_2924);
  Copy(to.field_2928, from.field_2928);
  Copy(to.field_2932, from.field_2932);
  Copy(to.field_2948, from.field_2948);
  Copy(to.field_2952, from.field_2952);
  Copy(to.field_2960, from.field_2960);
  Copy(to.field_2964, from.field_2964);
  Memcpy(g, to.field_2984, from.field_2984);
  Memcpy(g, to.field_3044, from.field_3044);
  Copy(to.field_3104, from.field_3104);
  Copy(to.field_3128, from.field_3128);
  Copy(to.field_3132, from.field_3132);
  Copy(to.field_3168, from.field_3168);
  Copy(to.field_3240, from.field_3240);
}


// --- Track positions, as functions ---

void RestoreTrack(Guest& g, const TrackSnapshot& snapshot, Vehicle& vehicle) {
  RoutePosition* to[5];
  VehicleRoutes(vehicle, to);
  const RoutePosition* from[5];
  for (int i = 0; i < 5; i++) {
    from[i] = &snapshot.routes[i];
  }
  TransferTrack(g, vehicle, snapshot, to, from);
}

void SaveTrack(Guest& g, TrackSnapshot& snapshot, Vehicle& vehicle) {
  RoutePosition* routes[5];
  VehicleRoutes(vehicle, routes);
  RoutePosition* to[5];
  const RoutePosition* from[5];
  for (int i = 0; i < 5; i++) {
    to[i] = &snapshot.routes[i];
    from[i] = routes[i];
  }
  TransferTrack(g, snapshot, vehicle, to, from);
}

void CopyTrack(Guest& g, TrackSnapshot& to, const TrackSnapshot& from) {
  RoutePosition* to_routes[5];
  const RoutePosition* from_routes[5];
  for (int i = 0; i < 5; i++) {
    to_routes[i] = &to.routes[i];
    from_routes[i] = &from.routes[i];
  }
  TransferTrack(g, to, from, to_routes, from_routes);
}

// --- Collision object (Member4080) ---

void CopyVector(Guest& g, Vector& to, const Vector& from) {
  *(&to) = *(&from);  // Vec4::Copy
}

void CopyMatrix(Guest& g, Matrix& to, const Matrix& from) {
  *(&to) = *(&from);  // Matrix::CopyRows
}

Part464& PlacedPart(const guest::ptr<game::Shape>& shape) { return *At<Part464>(shape.address); }

// Member4080::Restore: also points the shape record's template at its own shape.
void RestoreMember4080(Guest& g, const Member4080& snapshot, CollisionObject* object) {
  if (snapshot.has_object == 0 || object == nullptr) {
    return;
  }
  game::CollisionShape& shape = object->shape;
  CopyVector(g, shape.bounds_low, snapshot.shapes.box.bounds_low);
  CopyVector(g, shape.bounds_high, snapshot.shapes.box.bounds_high);
  CopyMatrix(g, shape.motion, snapshot.shapes.box.motion);
  shape.bottom_lowering = snapshot.shapes.box.bottom_lowering;
  shape.shape.address = object->template_shape.address;
  Part464& previous = PlacedPart(shape.previous);
  Part464& current = PlacedPart(shape.current);
  TransferPart(previous, snapshot.shapes.parts[0]);
  TransferPart(current, snapshot.shapes.parts[1]);
  CopyVector(g, object->unknown_160[0], snapshot.pushes.largest_push);
  CopyVector(g, object->unknown_160[1], snapshot.pushes.torque_sum);
  object->push_count = snapshot.pushes.push_count;
  CopyVector(g, object->size, snapshot.sizes.size);
  object->torque_scale = snapshot.sizes.torque_scale;
  object->moved = snapshot.sizes.moved;
  CopyVector(g, object->unknown_304, snapshot.push_out);
}

// Member4080::Save
void SaveMember4080(Guest& g, Member4080& snapshot, const CollisionObject* object) {
  if (object == nullptr) {
    snapshot.has_object = 0;
    return;
  }
  snapshot.has_object = 1;
  const game::CollisionShape& shape = object->shape;
  CopyVector(g, snapshot.shapes.box.bounds_low, shape.bounds_low);
  CopyVector(g, snapshot.shapes.box.bounds_high, shape.bounds_high);
  CopyMatrix(g, snapshot.shapes.box.motion, shape.motion);
  snapshot.shapes.box.bottom_lowering = shape.bottom_lowering;
  const Part464& previous = PlacedPart(shape.previous);
  const Part464& current = PlacedPart(shape.current);
  TransferPart(snapshot.shapes.parts[0], previous);
  TransferPart(snapshot.shapes.parts[1], current);
  CopyVector(g, snapshot.pushes.largest_push, object->unknown_160[0]);
  CopyVector(g, snapshot.pushes.torque_sum, object->unknown_160[1]);
  snapshot.pushes.push_count = object->push_count;
  CopyVector(g, snapshot.sizes.size, object->size);
  snapshot.sizes.torque_scale = object->torque_scale;
  snapshot.sizes.moved = object->moved;
  CopyVector(g, snapshot.push_out, object->unknown_304);
}

void CopyMember4080(Member4080& to, const Member4080& from) {
  Copy(to.has_object, from.has_object);
  CopyShapes(to.shapes, from.shapes);
  Copy(to.field_1056, from.field_1056);
  Copy(to.field_1104, from.field_1104);
  Copy(to.field_1136, from.field_1136);
}

// --- Vehicle record (Record5232) ---

BodyState& VehicleBody(const Vehicle& vehicle) {
  return *At<BodyState>(vehicle.dynamics.body.address);
}

Member1136& VehicleMember(Vehicle& vehicle) { return *At<Member1136>(guest::AddressOf(&vehicle)); }

void RestoreRecord(Guest& g, const Record5232& record, Vehicle& vehicle) {
  RestoreTrack(g, record.track, vehicle);
  CopyBody(VehicleBody(vehicle), record.body);
  TransferMember(g, VehicleMember(vehicle), record.member);
  RestoreMember4080(g, record.member_4080, vehicle.dynamics.collision_object);
}

void SaveRecord(Guest& g, Record5232& record, Vehicle& vehicle) {
  SaveTrack(g, record.track, vehicle);
  CopyBody(record.body, VehicleBody(vehicle));
  TransferMember(g, record.member, VehicleMember(vehicle));
  SaveMember4080(g, record.member_4080, vehicle.dynamics.collision_object);
}

void CopyRecord(Guest& g, Record5232& to, const Record5232& from) {
  CopyTrack(g, to.track, from.track);
  CopyBody(to.body, from.body);
  TransferMember(g, to.member, from.member);
  CopyMember4080(to.member_4080, from.member_4080);
}

// --- Race snapshots ---

RaceRacers* Manager() { return game::TheRaceManager(); }
InputRecordings& Recordings() { return *At<InputRecordings>(*At<u32_be>(game::kInputRecordings)); }

u32_be& VehicleSlot(RaceRacers& manager, int vehicle) {
  return game::RaceManagerVehicleSlot(manager, vehicle);
}

// RaceSnapshot::Save: vehicles not in use keep their old record.
void SaveSnapshot(Guest& g, RaceSnapshot& snapshot) {
  snapshot.unknown_2852 = 0;
  for (int i = 0; i < RaceSnapshot::kVehicles; i++) {
    Vehicle* vehicle = game::VehicleGet(i);
    if (vehicle->owner_flags != 0) {
      SaveRecord(g, snapshot.records[i], *vehicle);
    }
  }
  RaceRacers& manager = *Manager();
  for (int i = 0; i < RaceRacers::kEntries; i++) {
    Memcpy(g, snapshot.entries[i], manager.entries[i]);
  }
  for (int i = 0; i < RaceSnapshot::kVehicles; i++) {
    snapshot.vehicle_slots[i] = VehicleSlot(manager, i);
  }
  snapshot.racer_count = manager.count;
  snapshot.entry_count = manager.entry_count;
  snapshot.opponents_with_vehicle = manager.opponents_with_vehicle;
  snapshot.traffic_with_vehicle = manager.traffic_with_vehicle;
  snapshot.traffic_allowed = manager.traffic_allowed;
  snapshot.traffic_ticks = manager.traffic_ticks;
}

// RaceSnapshot::Destroy: runs the empty RoutePosition destructor, last first.
void DestroySnapshot(Guest& g, RaceSnapshot& snapshot) {
  constexpr uint32_t kEmptyDestructor = 0x821611F0;
  for (int i = RaceSnapshot::kVehicles - 1; i >= 0; i--) {
    RoutePosition* wheels = &snapshot.records[i].track.routes[1];
    game::ArrayDestroy(g, wheels, uint32_t(sizeof(RoutePosition)), int32_t(Vehicle::kWheels),
                       kEmptyDestructor);
  }
}

// RaceSnapshot::Copy
void CopySnapshot(Guest& g, RaceSnapshot& to, const RaceSnapshot& from) {
  renderer::Memcpy(g, guest::AddressOf(&to), guest::AddressOf(&from),
                   uint32_t(offsetof(RaceSnapshot, unknown_2852)));  // memcpy
  to.unknown_2852 = from.unknown_2852;
  for (int i = 0; i < RaceSnapshot::kVehicles; i++) {
    CopyRecord(g, to.records[i], from.records[i]);
  }
}

void RewindRecordings() {
  for (game::InputRecording& player : Recordings().players) {
    player.count = 0;
  }
}

void ResettleVehicle(Guest& g, Vehicle& vehicle) {
  game::LinkTrackPositions(g, &vehicle);  // Vehicle::LinkTrackPositions
  game::CollisionObjectResetTransform(g, At<CollisionObject>(vehicle.dynamics.collision_object.address));
}

// For RaceReplay::RestoreEnd. Skips a player's car (probably) that touched nothing.
void PlaceRestoredVehicle(Guest& g, Vehicle& vehicle) {
  constexpr uint32_t kPlayersCars = 0x81;
  if ((vehicle.owner_flags & kPlayersCars) != 0 && vehicle.contact_flags == 0) {
    return;
  }
  g.ctx.fpscr.disableFlushMode();
  const uint32_t right_side = vehicle.track_state.across > 0.0f ? 1 : 0;
  const double speed = double(game::VehicleSpeedKmh(g, &vehicle));  // Vehicle::GetSpeedKmh
  const uint32_t identity =
      guest::AddressOf(game::VehicleRoutePosition(&vehicle));  // Vehicle::Identity
  // No lateral offset.
  game::PlaceVehicleOnRoute(g, &vehicle, At<game::track_route::Place>(identity + 4), speed, 0.0,
                            int32_t(right_side), true);  // Vehicle::PlaceOnRoute
}



// InputRecordings::~InputRecordings
void DestroyRecordings(Guest& g, InputRecordings& recordings, bool free) {
  DestroySnapshot(g, recordings.end);
  DestroySnapshot(g, recordings.start);
  if (free) {
    game::memory::OperatorDelete(g, &recordings);  // operator delete
  }
}


}  // namespace

// --- Replay::Keep ---

namespace game {

void KeepReplay(Guest& g, Replay& replay, RaceData& race, const InputRecordings& recordings,
                const SaveData* save, bool previous_stage) {
  renderer::Memcpy(g, guest::AddressOf(replay.race_head), guest::AddressOf(&race.course),
                   uint32_t(sizeof(replay.race_head)));  // memcpy
  for (int i = 0; i < 4; i++) {
    replay.racers_counts[i] = race.racers.unknown_444768[i];
  }
  replay.unknown_215348 = race.unknown_827864[2];
  // The original calls the empty RoutePosition::~RoutePosition on each record first.
  for (int i = 0; i < Racers::kRecords; i++) {
    const RacerRecord& record = race.racers.records[i];
    ReplayRacer& racer = replay.racers[i];
    renderer::Memcpy(g, guest::AddressOf(&racer.car), guest::AddressOf(&record.car),
                     uint32_t(sizeof(racer.car)));  // memcpy
    racer.start = record.start;
    racer.start_speed = record.start_speed;
    racer.unknown_1896 = record.unknown_3912;
    racer.unknown_1900 = record.unknown_3920;
    racer.car_flags = record.car.unknown_3888;
    racer.unknown_4 = record.car.unknown_3892;
  }

  // Last race entry words come from the race data at [0x826B580C]; with no
  // entries the original reads guest address 3916.
  const Stage& stage = race.stages.StageAt(previous_stage ? int32_t(race.stages.unknown_804) - 1 : -1);
  renderer::Memcpy(g, guest::AddressOf(&replay.stage), guest::AddressOf(&stage),
                   uint32_t(sizeof(Stage)));  // memcpy
  const RaceEntries& entries = At<RaceData>(*At<u32_be>(kRaceDataPointer))->entries;
  const int32_t count = int32_t(entries.unknown_381792);
  const uint32_t entry =
      count > 0 ? guest::AddressOf(guest::Element<RaceEntry>(guest::AddressOf(entries.entries), uint32_t(count - 1))) : 0;
  std::memcpy(replay.entry_words, guest::Host(entry + offsetof(RaceEntry, wall_mode)), sizeof(replay.entry_words));
  std::memcpy(replay.race_tail, race.unknown_827876, sizeof(replay.race_tail));  // Through race_mode.

  CopySnapshot(g, replay.snapshot, recordings.start);
  renderer::Memcpy(g, guest::AddressOf(&replay.inputs), guest::AddressOf(&recordings.players[0]),
                   uint32_t(sizeof(InputRecording)));  // memcpy

  replay.course = race.course;
  std::memcpy(&replay.unknown_4, race.unknown_28, 4);
  replay.course_variant = race.course_variant;
  for (int i = 0; i < 4; i++) {
    const int32_t index = replay.stage.pairs[i].unknown_0;  // Unchecked, as the original.
    replay.car_ids[i] = guest::Element<ReplayRacer>(guest::AddressOf(replay.racers), uint32_t(index))->car.car_id;
  }
  replay.stage_type = replay.stage.unknown_0;
  if (save != nullptr) {
    replay.save_unknown_8 = save->unknown_8;
    std::memcpy(replay.unknown_33, save->unknown_9, 3);
    std::memcpy(replay.save_entries, save->entries_12, sizeof(replay.save_entries));
  } else {
    replay.save_unknown_8 = 0;
    for (SaveEntry& entry : replay.save_entries) {  // SaveEntry's clear, unknown_7 left.
      entry.unknown_0 = 6;
      entry.unknown_4 = 0;
      entry.unknown_6 = 1;
    }
  }
  replay.unknown_215372 = 0;
}

// InputRecordings::Destroy: leaves the pointer as it is.
void InputRecordingsDestroy(Guest& g) {
  const uint32_t address = *At<u32_be>(game::kInputRecordings);
  if (address != 0) {
    DestroyRecordings(g, *At<InputRecordings>(address), true);
  }
}

// Replay::Destroy: leaves the pointer as it is.
void ReplayDestroy(Guest& g) {
  const uint32_t address = *At<u32_be>(game::kReplay);
  if (address != 0) {
    DestroySnapshot(g, At<game::Replay>(address)->snapshot);
    memory::OperatorDelete(g, address);  // operator delete
  }
}

// RaceReplay::RestoreStart, RestoreEnd
void RaceReplayRestoreSnapshot(Guest& g, RaceSnapshot InputRecordings::*which, bool place_on_route) {
  // The originals' frames (RestoreStart 144, RestoreEnd 160): RaceManager::
  // ResetVehicles builds the cleared inputs below them.
  guest::StackFrame frame(g.ctx, place_on_route ? 160 : 144);
  RewindRecordings();
  game::RaceManagerResetWorld(g, *Manager());
  RaceRacers& manager = *Manager();
  const RaceSnapshot& snapshot = Recordings().*which;
  for (int i = 0; i < RaceRacers::kEntries; i++) {
    Memcpy(g, manager.entries[i], snapshot.entries[i]);
  }
  for (int i = 0; i < RaceSnapshot::kVehicles; i++) {
    VehicleSlot(manager, i) = snapshot.vehicle_slots[i];
  }
  manager.count = snapshot.racer_count;
  manager.entry_count = snapshot.entry_count;
  manager.opponents_with_vehicle = snapshot.opponents_with_vehicle;
  manager.traffic_with_vehicle = snapshot.traffic_with_vehicle;
  manager.traffic_allowed = snapshot.traffic_allowed;
  manager.traffic_ticks = snapshot.traffic_ticks;
  game::RaceManagerResetVehicles(g, *Manager(), true);
  for (int i = 0; i < RaceSnapshot::kVehicles; i++) {
    const Record5232& record = (Recordings().*which).records[i];
    if (record.track.owner_flags == 0) {
      continue;
    }
    Vehicle& vehicle = *game::VehicleGet(i);
    RestoreRecord(g, (Recordings().*which).records[i], vehicle);
    if (place_on_route) {
      PlaceRestoredVehicle(g, vehicle);
    }
    ResettleVehicle(g, vehicle);
  }
  game::RaceManagerListRacers(g, *Manager());
  Recordings().unknown_2238992 = 1;  // restored
}

// RaceReplay::SaveEnd: block B.
void RaceReplaySaveEnd(Guest& g) {
  for (Record5232& record : Recordings().end.records) {
    record.track.owner_flags = 0;
  }
  SaveSnapshot(g, Recordings().end);
}

// RaceReplay::SaveStart: saves block A, then resets the world to it as the
// replay will start.
void RaceReplaySaveStart(Guest& g) {
  // The original's frame: RaceManager::ResetVehicles builds the cleared
  // inputs below it.
  guest::StackFrame frame(g.ctx, 144);
  RewindRecordings();
  for (Record5232& record : Recordings().start.records) {
    record.track.owner_flags = 0;
  }
  for (Record5232& record : Recordings().end.records) {
    record.track.owner_flags = 0;
  }
  SaveSnapshot(g, Recordings().start);
  game::RaceManagerResetWorld(g, *Manager());
  game::RaceManagerResetVehicles(g, *Manager(), false);
  for (int i = 0; i < RaceSnapshot::kVehicles; i++) {
    if (Recordings().start.records[i].track.owner_flags == 0) {
      continue;
    }
    Vehicle& vehicle = *game::VehicleGet(i);
    RestoreRecord(g, Recordings().start.records[i], vehicle);
    ResettleVehicle(g, vehicle);
  }
  game::RaceManagerListRacers(g, *Manager());
}

}  // namespace game

#define SBX_SNAPSHOTS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();             \
  Guest g(ctx, base);

// r3 snapshot or copy destination, r4 live object or copy source. Copies
// return the destination; saves/restores don't keep r3 (no caller reads it).

// Record5232::RestoreTrack, SaveTrack: r4 vehicle.
extern "C" GUEST_FUNC(sub_82104480) {
  SBX_SNAPSHOTS_FALLBACK(sub_82104480)
  RestoreTrack(g, *At<TrackSnapshot>(ctx.r3.u32), *At<Vehicle>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_821044F0) {
  SBX_SNAPSHOTS_FALLBACK(sub_821044F0)
  SaveTrack(g, *At<TrackSnapshot>(ctx.r3.u32), *At<Vehicle>(ctx.r4.u32));
}

// Record5232::CopyTrack
extern "C" GUEST_FUNC(sub_82104560) {
  SBX_SNAPSHOTS_FALLBACK(sub_82104560)
  const uint32_t to = ctx.r3.u32;
  CopyTrack(g, *At<TrackSnapshot>(to), *At<TrackSnapshot>(ctx.r4.u32));
  ctx.r3.u64 = to;
}

// BodyState::Restore, Save, Copy
extern "C" GUEST_FUNC(sub_82103320) {
  SBX_SNAPSHOTS_FALLBACK(sub_82103320)
  CopyBody(*At<BodyState>(ctx.r4.u32), *At<BodyState>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82103B68) {
  SBX_SNAPSHOTS_FALLBACK(sub_82103B68)
  CopyBody(*At<BodyState>(ctx.r3.u32), *At<BodyState>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82103CC8) {
  SBX_SNAPSHOTS_FALLBACK(sub_82103CC8)
  CopyBody(*At<BodyState>(ctx.r3.u32), *At<BodyState>(ctx.r4.u32));
}

// Member1136::Restore, Save, Copy
extern "C" GUEST_FUNC(sub_82102DE8) {
  SBX_SNAPSHOTS_FALLBACK(sub_82102DE8)
  TransferMember(g, *At<Member1136>(ctx.r4.u32), *At<Member1136Snapshot>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82103638) {
  SBX_SNAPSHOTS_FALLBACK(sub_82103638)
  TransferMember(g, *At<Member1136Snapshot>(ctx.r3.u32), *At<Member1136>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82103E30) {
  SBX_SNAPSHOTS_FALLBACK(sub_82103E30)
  const uint32_t to = ctx.r3.u32;
  TransferMember(g, *At<Member1136Snapshot>(to), *At<Member1136Snapshot>(ctx.r4.u32));
  ctx.r3.u64 = to;
}

// Part464::Restore, Save, Copy
extern "C" GUEST_FUNC(sub_82102C30) {
  SBX_SNAPSHOTS_FALLBACK(sub_82102C30)
  TransferPart(*At<Part464>(ctx.r4.u32), *At<PartSnapshot>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82103480) {
  SBX_SNAPSHOTS_FALLBACK(sub_82103480)
  TransferPart(*At<PartSnapshot>(ctx.r3.u32), *At<Part464>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82104330) {
  SBX_SNAPSHOTS_FALLBACK(sub_82104330)
  CopyPartSnapshot(*At<PartSnapshot>(ctx.r3.u32), *At<PartSnapshot>(ctx.r4.u32));
}

// Member4080::CopyShapes, Copy
extern "C" GUEST_FUNC(sub_821045D0) {
  SBX_SNAPSHOTS_FALLBACK(sub_821045D0)
  CopyShapes(*At<PartShapes>(ctx.r3.u32), *At<PartShapes>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82104708) {
  SBX_SNAPSHOTS_FALLBACK(sub_82104708)
  CopyMember4080(*At<Member4080>(ctx.r3.u32), *At<Member4080>(ctx.r4.u32));
}

// Member4080::Restore, Save: r4 collision object or 0.
extern "C" GUEST_FUNC(sub_82102D20) {
  SBX_SNAPSHOTS_FALLBACK(sub_82102D20)
  RestoreMember4080(g, *At<Member4080>(ctx.r3.u32), At<CollisionObject>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82103570) {
  SBX_SNAPSHOTS_FALLBACK(sub_82103570)
  SaveMember4080(g, *At<Member4080>(ctx.r3.u32), At<CollisionObject>(ctx.r4.u32));
}

// Record5232::Restore, Save: r4 vehicle. Copy.
extern "C" GUEST_FUNC(sub_82104648) {
  SBX_SNAPSHOTS_FALLBACK(sub_82104648)
  RestoreRecord(g, *At<Record5232>(ctx.r3.u32), *At<Vehicle>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_821046A8) {
  SBX_SNAPSHOTS_FALLBACK(sub_821046A8)
  SaveRecord(g, *At<Record5232>(ctx.r3.u32), *At<Vehicle>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82104D30) {
  SBX_SNAPSHOTS_FALLBACK(sub_82104D30)
  const uint32_t to = ctx.r3.u32;
  CopyRecord(g, *At<Record5232>(to), *At<Record5232>(ctx.r4.u32));
  ctx.r3.u64 = to;
}

// RaceSnapshot::Save, Destroy, Copy
extern "C" GUEST_FUNC(sub_82104C28) {
  SBX_SNAPSHOTS_FALLBACK(sub_82104C28)
  SaveSnapshot(g, *At<RaceSnapshot>(ctx.r3.u32));
}

void game::RaceSnapshotDestroy(Guest& g, RaceSnapshot* snapshot) { DestroySnapshot(g, *snapshot); }

game::RaceSnapshot* game::RaceSnapshotCopy(Guest& g, RaceSnapshot* to, const RaceSnapshot* from) {
  CopySnapshot(g, *to, *from);
  return to;
}

extern "C" GUEST_FUNC(sub_821047A0) {
  SBX_SNAPSHOTS_FALLBACK(sub_821047A0)
  game::RaceSnapshotDestroy(g, At<RaceSnapshot>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82105018) {
  SBX_SNAPSHOTS_FALLBACK(sub_82105018)
  ctx.r3.u64 = guest::AddressOf(game::RaceSnapshotCopy(g, At<RaceSnapshot>(ctx.r3.u32),
                                                       At<RaceSnapshot>(ctx.r4.u32)));
}

// Replay::Keep: r3 replay, r4 race data, r5 recordings, r6 save or 0,
// r7 previous stage.
extern "C" GUEST_FUNC(sub_821050D8) {
  SBX_SNAPSHOTS_FALLBACK(sub_821050D8)
  game::KeepReplay(g, *At<game::Replay>(ctx.r3.u32), *At<game::RaceData>(ctx.r4.u32),
                   *At<InputRecordings>(ctx.r5.u32), ctx.r6.u32 != 0 ? At<game::SaveData>(ctx.r6.u32) : nullptr,
                   ctx.r7.u32 != 0);
}

// RaceReplay::SaveStart, SaveEnd, RestoreStart, RestoreEnd
extern "C" GUEST_FUNC(sub_82104EB0) {
  SBX_SNAPSHOTS_FALLBACK(sub_82104EB0)
  RaceReplaySaveStart(g);
}

extern "C" GUEST_FUNC(sub_82104FD8) {
  SBX_SNAPSHOTS_FALLBACK(sub_82104FD8)
  RaceReplaySaveEnd(g);
}

extern "C" GUEST_FUNC(sub_82104868) {
  SBX_SNAPSHOTS_FALLBACK(sub_82104868)
  RaceReplayRestoreSnapshot(g, &InputRecordings::start, false);
}

extern "C" GUEST_FUNC(sub_82104A08) {
  SBX_SNAPSHOTS_FALLBACK(sub_82104A08)
  RaceReplayRestoreSnapshot(g, &InputRecordings::end, true);
}

// InputRecordings::~InputRecordings: r4 bit 0 frees. Returns r3.
extern "C" GUEST_FUNC(sub_82104E50) {
  SBX_SNAPSHOTS_FALLBACK(sub_82104E50)
  const uint32_t address = ctx.r3.u32;
  DestroyRecordings(g, *At<InputRecordings>(address), (ctx.r4.u32 & 1) != 0);
  ctx.r3.u64 = address;
}

// InputRecordings::Destroy
extern "C" GUEST_FUNC(sub_82105070) {
  SBX_SNAPSHOTS_FALLBACK(sub_82105070)
  game::InputRecordingsDestroy(g);
}

// An empty function (no caller found).
extern "C" GUEST_FUNC(sub_82105088) {
  SBX_SNAPSHOTS_FALLBACK(sub_82105088)
}

// Replay::Destroy
extern "C" GUEST_FUNC(sub_82105090) {
  SBX_SNAPSHOTS_FALLBACK(sub_82105090)
  game::ReplayDestroy(g);
}
