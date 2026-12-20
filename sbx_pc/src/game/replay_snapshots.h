// Replay race snapshots: copies of live object fields. Fields are named by the
// live offset (field_<offset>) so save and restore are one copy list run both
// ways. Field meanings aren't worked out.

#pragma once

#include "game/guest_types.h"
#include "game/input.h"
#include "game/math.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/vehicle.h"

namespace game {

using guest::u32_be;

// A vehicle's track state.
struct TrackSnapshot {
  u32_be owner_flags;
  u32_be contact_flags;
  uint8_t unknown_8[8];
  VehicleTrackState track_state;
  RoutePosition routes[5];  // Body, then the four wheels.
};
GUEST_OFFSET(TrackSnapshot, track_state, 16);
GUEST_OFFSET(TrackSnapshot, routes, 128);
GUEST_SIZE(TrackSnapshot, 608);

// The live state and its snapshot share the layout.
struct BodyState {
  uint8_t field_0;
  uint8_t unknown_1[3];
  uint8_t field_4[8];
  uint8_t unknown_12[4];
  uint8_t field_16[36];
  uint8_t unknown_52[12];
  uint8_t field_64[52];
  uint8_t unknown_116[12];
  uint8_t field_128[40];
  uint8_t unknown_168[8];
  uint8_t field_176[212];
  uint8_t unknown_388[12];
  uint8_t field_400[116];
};
GUEST_OFFSET(BodyState, field_176, 176);
GUEST_OFFSET(BodyState, field_400, 400);

// One of a member's four wheel blocks; same layout live and in the snapshot.
struct MemberWheelState {
  uint8_t field_0[2];
  uint8_t unknown_2[2];
  uint8_t field_4[20];
  uint8_t unknown_24[8];
  uint8_t field_32[52];
  uint8_t unknown_84[12];
  uint8_t field_96[128];
  uint8_t field_224[4];
  uint8_t field_228[116];
  uint8_t unknown_344[8];
  uint8_t field_352[16];
};
GUEST_SIZE(MemberWheelState, 368);
GUEST_OFFSET(MemberWheelState, field_228, 228);

// Car member at +1136 (3,242 bytes copied) and its snapshot (2,938).
struct Member1136 {
  uint8_t field_0[56];
  uint8_t unknown_56[8];
  uint8_t field_64[208];
  uint8_t unknown_272[4];
  uint8_t field_276[1];
  uint8_t unknown_277[3];
  uint8_t field_280[56];
  uint8_t unknown_336[12];
  uint8_t field_348[84];
  MemberWheelState wheels[4];
  uint8_t field_1904[104];
  uint8_t unknown_2008[8];
  uint8_t field_2016[120];
  uint8_t unknown_2136[40];
  uint8_t field_2176[28];
  uint8_t field_2204[144];  // Copied with memcpy.
  uint8_t field_2348[32];
  uint8_t field_2380[8];
  uint8_t field_2388[12];
  uint8_t field_2400[2];
  uint8_t unknown_2402[2];
  uint8_t field_2404[12];
  uint8_t field_2416[8];
  uint8_t field_2424[1];
  uint8_t unknown_2425[3];
  uint8_t field_2428[12];
  uint8_t field_2440[4];
  uint8_t field_2444[2];
  uint8_t unknown_2446[2];
  uint8_t field_2448[8];
  uint8_t field_2456[1];
  uint8_t unknown_2457[7];
  uint8_t field_2464[40];
  uint8_t field_2504[1];
  uint8_t unknown_2505[3];
  uint8_t field_2508[4];
  uint8_t field_2512[1];
  uint8_t unknown_2513[3];
  uint8_t field_2516[108];
  uint8_t field_2624[2];
  uint8_t unknown_2626[2];
  uint8_t field_2628[36];
  uint8_t field_2664[1];
  uint8_t unknown_2665[259];
  uint8_t field_2924[4];
  uint8_t field_2928[1];
  uint8_t unknown_2929[3];
  uint8_t field_2932[16];
  uint8_t field_2948[1];
  uint8_t unknown_2949[3];
  uint8_t field_2952[8];
  uint8_t field_2960[1];
  uint8_t unknown_2961[3];
  uint8_t field_2964[20];
  uint8_t field_2984[60];  // Copied with memcpy.
  uint8_t field_3044[60];  // Copied with memcpy.
  uint8_t field_3104[24];
  uint8_t field_3128[1];
  uint8_t unknown_3129[3];
  uint8_t field_3132[24];
  uint8_t unknown_3156[12];
  uint8_t field_3168[72];
  uint8_t field_3240[2];
};
GUEST_OFFSET(Member1136, field_0, 0);
GUEST_OFFSET(Member1136, field_64, 64);
GUEST_OFFSET(Member1136, field_276, 276);
GUEST_OFFSET(Member1136, field_280, 280);
GUEST_OFFSET(Member1136, field_348, 348);
GUEST_OFFSET(Member1136, wheels, 432);
GUEST_OFFSET(Member1136, field_1904, 1904);
GUEST_OFFSET(Member1136, field_2016, 2016);
GUEST_OFFSET(Member1136, field_2176, 2176);
GUEST_OFFSET(Member1136, field_2204, 2204);
GUEST_OFFSET(Member1136, field_2348, 2348);
GUEST_OFFSET(Member1136, field_2380, 2380);
GUEST_OFFSET(Member1136, field_2388, 2388);
GUEST_OFFSET(Member1136, field_2400, 2400);
GUEST_OFFSET(Member1136, field_2404, 2404);
GUEST_OFFSET(Member1136, field_2416, 2416);
GUEST_OFFSET(Member1136, field_2424, 2424);
GUEST_OFFSET(Member1136, field_2428, 2428);
GUEST_OFFSET(Member1136, field_2440, 2440);
GUEST_OFFSET(Member1136, field_2444, 2444);
GUEST_OFFSET(Member1136, field_2448, 2448);
GUEST_OFFSET(Member1136, field_2456, 2456);
GUEST_OFFSET(Member1136, field_2464, 2464);
GUEST_OFFSET(Member1136, field_2504, 2504);
GUEST_OFFSET(Member1136, field_2508, 2508);
GUEST_OFFSET(Member1136, field_2512, 2512);
GUEST_OFFSET(Member1136, field_2516, 2516);
GUEST_OFFSET(Member1136, field_2624, 2624);
GUEST_OFFSET(Member1136, field_2628, 2628);
GUEST_OFFSET(Member1136, field_2664, 2664);
GUEST_OFFSET(Member1136, field_2924, 2924);
GUEST_OFFSET(Member1136, field_2928, 2928);
GUEST_OFFSET(Member1136, field_2932, 2932);
GUEST_OFFSET(Member1136, field_2948, 2948);
GUEST_OFFSET(Member1136, field_2952, 2952);
GUEST_OFFSET(Member1136, field_2960, 2960);
GUEST_OFFSET(Member1136, field_2964, 2964);
GUEST_OFFSET(Member1136, field_2984, 2984);
GUEST_OFFSET(Member1136, field_3044, 3044);
GUEST_OFFSET(Member1136, field_3104, 3104);
GUEST_OFFSET(Member1136, field_3128, 3128);
GUEST_OFFSET(Member1136, field_3132, 3132);
GUEST_OFFSET(Member1136, field_3168, 3168);
GUEST_OFFSET(Member1136, field_3240, 3240);

struct Member1136Snapshot {
  uint8_t field_0[56];
  uint8_t unknown_56[8];
  uint8_t field_64[208];
  uint8_t field_276[1];
  uint8_t unknown_273[3];
  uint8_t field_280[56];
  uint8_t field_348[84];
  MemberWheelState wheels[4];
  uint8_t field_1904[104];
  uint8_t unknown_1992[8];
  uint8_t field_2016[120];
  uint8_t unknown_2120[8];
  uint8_t field_2176[28];
  uint8_t field_2204[144];  // Copied with memcpy.
  uint8_t field_2348[32];
  uint8_t field_2380[8];
  uint8_t field_2388[12];
  uint8_t field_2400[2];
  uint8_t unknown_2354[2];
  uint8_t field_2404[12];
  uint8_t field_2428[12];
  uint8_t field_2416[8];
  uint8_t field_2424[1];
  uint8_t unknown_2389[3];
  uint8_t field_2440[4];
  uint8_t field_2444[2];
  uint8_t unknown_2398[2];
  uint8_t field_2448[8];
  uint8_t field_2456[1];
  uint8_t unknown_2409[7];
  uint8_t field_2464[40];
  uint8_t field_2504[1];
  uint8_t unknown_2457[3];
  uint8_t field_2508[4];
  uint8_t field_2512[1];
  uint8_t unknown_2465[3];
  uint8_t field_2516[108];
  uint8_t field_2624[2];
  uint8_t unknown_2578[2];
  uint8_t field_2628[36];
  uint8_t field_2664[1];
  uint8_t unknown_2617[3];
  uint8_t field_2924[4];
  uint8_t field_2928[1];
  uint8_t unknown_2625[3];
  uint8_t field_2932[16];
  uint8_t field_2948[1];
  uint8_t unknown_2645[3];
  uint8_t field_2952[8];
  uint8_t field_2960[1];
  uint8_t unknown_2657[3];
  uint8_t field_2964[20];
  uint8_t field_2984[60];  // Copied with memcpy.
  uint8_t field_3044[60];  // Copied with memcpy.
  uint8_t field_3104[24];
  uint8_t field_3128[1];
  uint8_t unknown_2825[3];
  uint8_t field_3132[24];
  uint8_t unknown_2852[12];
  uint8_t field_3168[72];
  uint8_t field_3240[2];
};
GUEST_OFFSET(Member1136Snapshot, field_0, 0);
GUEST_OFFSET(Member1136Snapshot, field_64, 64);
GUEST_OFFSET(Member1136Snapshot, field_276, 272);
GUEST_OFFSET(Member1136Snapshot, field_280, 276);
GUEST_OFFSET(Member1136Snapshot, field_348, 332);
GUEST_OFFSET(Member1136Snapshot, wheels, 416);
GUEST_OFFSET(Member1136Snapshot, field_1904, 1888);
GUEST_OFFSET(Member1136Snapshot, field_2016, 2000);
GUEST_OFFSET(Member1136Snapshot, field_2176, 2128);
GUEST_OFFSET(Member1136Snapshot, field_2204, 2156);
GUEST_OFFSET(Member1136Snapshot, field_2348, 2300);
GUEST_OFFSET(Member1136Snapshot, field_2380, 2332);
GUEST_OFFSET(Member1136Snapshot, field_2388, 2340);
GUEST_OFFSET(Member1136Snapshot, field_2400, 2352);
GUEST_OFFSET(Member1136Snapshot, field_2404, 2356);
GUEST_OFFSET(Member1136Snapshot, field_2428, 2368);
GUEST_OFFSET(Member1136Snapshot, field_2416, 2380);
GUEST_OFFSET(Member1136Snapshot, field_2424, 2388);
GUEST_OFFSET(Member1136Snapshot, field_2440, 2392);
GUEST_OFFSET(Member1136Snapshot, field_2444, 2396);
GUEST_OFFSET(Member1136Snapshot, field_2448, 2400);
GUEST_OFFSET(Member1136Snapshot, field_2456, 2408);
GUEST_OFFSET(Member1136Snapshot, field_2464, 2416);
GUEST_OFFSET(Member1136Snapshot, field_2504, 2456);
GUEST_OFFSET(Member1136Snapshot, field_2508, 2460);
GUEST_OFFSET(Member1136Snapshot, field_2512, 2464);
GUEST_OFFSET(Member1136Snapshot, field_2516, 2468);
GUEST_OFFSET(Member1136Snapshot, field_2624, 2576);
GUEST_OFFSET(Member1136Snapshot, field_2628, 2580);
GUEST_OFFSET(Member1136Snapshot, field_2664, 2616);
GUEST_OFFSET(Member1136Snapshot, field_2924, 2620);
GUEST_OFFSET(Member1136Snapshot, field_2928, 2624);
GUEST_OFFSET(Member1136Snapshot, field_2932, 2628);
GUEST_OFFSET(Member1136Snapshot, field_2948, 2644);
GUEST_OFFSET(Member1136Snapshot, field_2952, 2648);
GUEST_OFFSET(Member1136Snapshot, field_2960, 2656);
GUEST_OFFSET(Member1136Snapshot, field_2964, 2660);
GUEST_OFFSET(Member1136Snapshot, field_2984, 2680);
GUEST_OFFSET(Member1136Snapshot, field_3044, 2740);
GUEST_OFFSET(Member1136Snapshot, field_3104, 2800);
GUEST_OFFSET(Member1136Snapshot, field_3128, 2824);
GUEST_OFFSET(Member1136Snapshot, field_3132, 2828);
GUEST_OFFSET(Member1136Snapshot, field_3168, 2864);
GUEST_OFFSET(Member1136Snapshot, field_3240, 2936);

// 32 bytes apart in the live part.
struct PartPoint {
  uint8_t field_0[20];
  uint8_t unknown_20[12];
};
GUEST_SIZE(PartPoint, 32);

struct Part464 {
  uint8_t unknown_0[16];
  uint8_t field_16[20];
  uint8_t unknown_36[12];
  uint8_t field_48[68];
  uint8_t unknown_116[12];
  uint8_t field_128[32];
  uint8_t unknown_160[16];
  uint8_t field_176[132];
  uint8_t unknown_308[12];
  PartPoint points[5];
  uint8_t field_480[16];
};
GUEST_OFFSET(Part464, field_128, 128);
GUEST_OFFSET(Part464, points, 320);
GUEST_OFFSET(Part464, field_480, 480);

struct PartSnapshot {
  uint8_t field_128[32];
  uint8_t field_176[132];
  uint8_t unknown_164[12];
  PartPoint points[5];  // Packed: each point's 20 bytes, then its 12.
  uint8_t field_480[16];
  uint8_t field_16[20];
  uint8_t unknown_372[12];
  uint8_t field_48[68];
  uint8_t unknown_452[12];
};
GUEST_OFFSET(PartSnapshot, points, 176);
GUEST_OFFSET(PartSnapshot, field_480, 336);
GUEST_OFFSET(PartSnapshot, field_16, 352);
GUEST_OFFSET(PartSnapshot, field_48, 384);
GUEST_SIZE(PartSnapshot, 464);

// Box is CollisionShape::bounds_low/bounds_high.
struct ShapeBoxSnapshot {
  Vector bounds_low;
  Vector bounds_high;
  Matrix motion;
  f32_be bottom_lowering;
};
GUEST_SIZE(ShapeBoxSnapshot, 100);

struct PartShapes {
  PartSnapshot parts[2];  // Previous and current placed copies.
  union {
    uint8_t field_928[100];
    ShapeBoxSnapshot box;
  };
};
GUEST_OFFSET(PartShapes, field_928, 928);

// CollisionObject::unknown_160 and push_count.
struct PushesSnapshot {
  Vector largest_push;
  Vector torque_sum;
  u32_be push_count;
};
GUEST_SIZE(PushesSnapshot, 36);

// CollisionObject::size, torque_scale and moved.
struct SizeSnapshot {
  Vector size;
  f32_be torque_scale;
  u32_be moved;
};
GUEST_SIZE(SizeSnapshot, 24);

struct Member4080 {
  u32_be has_object;  // 0: none, nothing else kept.
  uint8_t unknown_4[12];
  PartShapes shapes;
  uint8_t unknown_1044[12];
  union {
    uint8_t field_1056[36];
    PushesSnapshot pushes;
  };
  uint8_t unknown_1092[12];
  union {
    uint8_t field_1104[24];
    SizeSnapshot sizes;
  };
  uint8_t unknown_1128[8];
  union {
    uint8_t field_1136[16];
    Vector push_out;  // CollisionObject::unknown_304
  };
};
GUEST_OFFSET(Member4080, shapes, 16);
GUEST_OFFSET(Member4080, field_1056, 1056);
GUEST_OFFSET(Member4080, field_1104, 1104);
GUEST_OFFSET(Member4080, field_1136, 1136);
GUEST_SIZE(Member4080, 1152);

// One vehicle in a race snapshot (Record5232::Record5232).
struct Record5232 {
  TrackSnapshot track;  // owner_flags 0: vehicle not in use.
  BodyState body;
  uint8_t unknown_1124[12];
  union {
    uint8_t member_1136[2944];  // Vectors constructed as Member1136's.
    Member1136Snapshot member;
  };
  Member4080 member_4080;
};
GUEST_OFFSET(Record5232, body, 608);
GUEST_OFFSET(Record5232, member, 1136);
GUEST_OFFSET(Record5232, member_4080, 4080);
GUEST_SIZE(Record5232, 5232);

// RaceSnapshot::Save: manager entries and counts, then each vehicle.
struct RaceSnapshot {
  static constexpr int kVehicles = 7;

  RaceRacer entries[RaceRacers::kEntries];
  u32_be vehicle_slots[kVehicles];  // Manager words after its first 7 racers.
  i32_be racer_count;
  i32_be entry_count;
  i32_be opponents_with_vehicle;
  i32_be traffic_with_vehicle;
  i32_be traffic_allowed;
  i32_be traffic_ticks;
  u32_be unknown_2852;  // Cleared by each save.
  uint8_t unknown_2856[8];
  Record5232 records[kVehicles];
};
GUEST_OFFSET(RaceSnapshot, vehicle_slots, 2800);
GUEST_OFFSET(RaceSnapshot, racer_count, 2828);
GUEST_OFFSET(RaceSnapshot, traffic_ticks, 2848);
GUEST_OFFSET(RaceSnapshot, records, 2864);
GUEST_SIZE(RaceSnapshot, 39488);

// At [0x826B582C]: two players' recordings (InputRecording, game/input.h),
// then the race snapshots at its start (A) and end (B).
struct InputRecordings {
  InputRecording players[2];
  uint8_t unknown_2160008[8];
  union {
    RaceSnapshot start;
    struct {
      uint8_t unknown_start_head[2864];
      Record5232 records_a[7];
    };
  };
  union {
    RaceSnapshot end;
    struct {
      uint8_t unknown_end_head[2864];
      Record5232 records_b[7];
    };
  };
  u32_be unknown_2238992;  // 0 once made, 1 after a snapshot is put back.
  uint8_t unknown_2238996[12];
};
GUEST_OFFSET(InputRecordings, start, 2160016);
GUEST_OFFSET(InputRecordings, end, 2199504);
GUEST_OFFSET(InputRecordings, records_a, 2162880);
GUEST_OFFSET(InputRecordings, records_b, 2202368);
GUEST_OFFSET(InputRecordings, unknown_2238992, 2238992);
GUEST_SIZE(InputRecordings, 2239008);
constexpr uint32_t kInputRecordings = kInputRecordingsHolder;  // 0x826B582C

// Racer record as Replay::Keep keeps it.
struct ReplayRacer {
  struct CarHead {
    uint8_t unknown_0[12];
    u32_be car_id;
    uint8_t unknown_16[1864];
  };

  u32_be car_flags;     // car unknown_3888
  u32_be unknown_4;     // car unknown_3892
  CarHead car;
  track_route::Place start;
  f32_be start_speed;
  i32_be unknown_1896;  // record unknown_3912
  f32_be unknown_1900;  // record unknown_3920
};
GUEST_OFFSET(ReplayRacer, car, 8);
GUEST_OFFSET(ReplayRacer, start, 1888);
GUEST_SIZE(ReplayRacer, 1904);

// The replay at [0x826B5830], filled by Replay::Keep when a race ends.
struct Replay {
  i32_be course;
  u32_be unknown_4;  // race data unknown_28
  i32_be course_variant;
  u32_be car_ids[4];  // Racers of the stage's first four pairs.
  u32_be stage_type;  // stage unknown_0
  // Save unknown_8 and two entries, cleared without a save.
  uint8_t save_unknown_8;
  uint8_t unknown_33[3];
  SaveEntry save_entries[2];
  uint8_t race_head[32];  // race data bytes 4-35
  u32_be racers_counts[4];  // racers unknown_444768
  ReplayRacer racers[Racers::kRecords];
  Stage stage;
  u32_be entry_words[4];  // last race entry wall_mode..unknown_3928
  u32_be unknown_215348;  // race data unknown_827864[2]
  u32_be race_tail[5];    // race data unknown_827876, play_mode, race_mode
  u32_be unknown_215372;  // 1 once made, 0 after a Keep
  union {
    RaceSnapshot snapshot;
    struct {
      uint8_t unknown_snapshot_head[2864];
      Record5232 records[7];
    };
  };
  InputRecording inputs;  // First player.
  uint8_t unknown_1334868[12];
};
GUEST_OFFSET(Replay, car_ids, 12);
GUEST_OFFSET(Replay, stage_type, 28);
GUEST_OFFSET(Replay, save_entries, 36);
GUEST_OFFSET(Replay, race_head, 52);
GUEST_OFFSET(Replay, racers_counts, 84);
GUEST_OFFSET(Replay, racers, 100);
GUEST_OFFSET(Replay, stage, 215252);
GUEST_OFFSET(Replay, entry_words, 215332);
GUEST_OFFSET(Replay, race_tail, 215352);
GUEST_OFFSET(Replay, unknown_215372, 215372);
GUEST_OFFSET(Replay, inputs, 254864);
GUEST_OFFSET(Replay, snapshot, 215376);
GUEST_OFFSET(Replay, records, 218240);
GUEST_SIZE(Replay, 1334880);
constexpr uint32_t kReplay = 0x826B5830;  // -> Replay

// Replay::SetUpRace (sub_82105398, replay_theater.cpp): the race data built
// from the kept replay unless it was made already; true when set up.
bool ReplaySetUpRace(guest::Guest& g, Replay* replay, RaceData* race, InputRecordings* recordings);

// Replay::Keep (sub_821050D8): save may be null; `previous_stage` keeps the
// stage before the current one.
void KeepReplay(guest::Guest& g, Replay& replay, RaceData& race, const InputRecordings& recordings,
                const SaveData* save, bool previous_stage);

void InputRecordingsDestroy(guest::Guest& g);  // sub_82105070
void ReplayDestroy(guest::Guest& g);  // sub_82105090
void RaceReplayRestoreSnapshot(guest::Guest& g, RaceSnapshot InputRecordings::*which, bool place_on_route);
void RaceReplaySaveEnd(guest::Guest& g);
void RaceReplaySaveStart(guest::Guest& g);

// RaceSnapshot::~RaceSnapshot (sub_821047A0) and Copy (sub_82105018: returns `to`).
void RaceSnapshotDestroy(guest::Guest& g, RaceSnapshot* snapshot);
RaceSnapshot* RaceSnapshotCopy(guest::Guest& g, RaceSnapshot* to, const RaceSnapshot* from);

}  // namespace game
