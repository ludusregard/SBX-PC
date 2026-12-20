// Scene part point records: for each car part, the model node or shape it's found under.
// The group defaults name the shapes.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"
#include "game/scene_loads.h"

namespace game {

using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// One part's lookup (node or shape name), its matrix and points.
struct PointRecord {
  u32_be unknown_0;  // The skeleton a find by node used.
  u32_be unknown_4;  // The part model the point was found in.
  u32_be unknown_8;  // The shape (mesh) a find by shape matched.
  uint8_t unknown_12[4];
  Vector points[9];  // Matrix (identity after a clear), then five points.
  char node[32];
  char shape[32];
  i32_be unknown_224;  // The node a find by node matched.
  i32_be unknown_228;  // The matched shape's index.
  uint8_t unknown_232[8];
};
GUEST_SIZE(PointRecord, 240);
GUEST_OFFSET(PointRecord, points, 16);
GUEST_OFFSET(PointRecord, node, 160);
GUEST_OFFSET(PointRecord, shape, 192);
GUEST_OFFSET(PointRecord, unknown_228, 228);

// A model's shape node (the header's +24 section): its shape's index, or -1.
struct ModelShapeNode {
  uint8_t unknown_0[40];
  i32_be shape_index;
  uint8_t unknown_44[148];
};
GUEST_OFFSET(ModelShapeNode, shape_index, 40);
GUEST_SIZE(ModelShapeNode, 192);

// Header, then records. The first word points at the scene object's record once it's reset.
template <int N>
struct PointGroup {
  u32_be record;
  i32_be unknown_4;  // The dials' and meters' block (-1 after a reset).
  u32_be unknown_8;  // An interior's +9656 (SceneInterior::Apply).
  uint8_t unknown_12[4];
  PointRecord records[N];
};
static_assert(sizeof(PointGroup<1>) == 256);

struct DoorPoints {
  PointRecord records[25];
  u32_be unknown_6000;  // PartsPoints::Find: the scene parts' +37268.
  uint8_t unknown_6004[12];
  Vector points[4];
  u32_be unknown_6080;  // PartsPoints::Find: the scene parts' +37252.
  u32_be unknown_6084;  // PartsPoints::Find: the scene parts' +37256.
  uint8_t unknown_6088[8];
};
GUEST_SIZE(DoorPoints, 6096);
GUEST_OFFSET(DoorPoints, points, 6016);

struct HeadlightPoints {
  PointRecord records[13];
  Vector points[4];
};
GUEST_SIZE(HeadlightPoints, 3184);

struct MufflerPoints {
  Vector points[16];
  PointRecord records[5];
};
GUEST_SIZE(MufflerPoints, 1456);

// The car body's parts.
struct PartsPoints {
  PointRecord front_bumper[11];
  u32_be unknown_2640;  // 1 after a reset.
  u32_be number_plate;  // The car model's plate texture header (PartsPoints::Find).
  u32_be unknown_2648;  // PartsPoints::Find: the scene parts' +37252.
  uint8_t unknown_2652[4];
  PointRecord cooler;
  PointRecord rear_bumper[7];
  u32_be unknown_4576;       // 1 after a reset.
  u32_be rear_number_plate;  // The plate's second texture header.
  uint8_t unknown_4584[8];
  PointRecord side_skirts;
  PointRecord rear_spoiler[3];
  PointRecord bonnet[2];
  DoorPoints left_door;
  DoorPoints right_door;
  PointRecord doors[23];
  u32_be unknown_23744;  // PartsPoints::Find (model set b): the scene parts' +37256.
  uint8_t unknown_23748[12];
  PointRecord unknown_23760;
  PointRecord unknown_24000;
  PointRecord unknown_24240;
  HeadlightPoints headlights;
  union {
    uint8_t unknown_27664[4];  // Old view (stand_models.cpp's).
    // SceneParts::LightValue: the first headlight record's node angle x, once found.
    f32_be light_value;
  };
  uint8_t unknown_27668[12];
  PointRecord tail_lights[15];
  PointRecord fenders[7];
  PointRecord cabin[5];
  PointRecord engine[2];
  MufflerPoints mufflers;
  PointRecord shadows[4];
};
GUEST_OFFSET(PartsPoints, cooler, 2656);
GUEST_OFFSET(PartsPoints, rear_bumper, 2896);
GUEST_OFFSET(PartsPoints, side_skirts, 4592);
GUEST_OFFSET(PartsPoints, rear_spoiler, 4832);
GUEST_OFFSET(PartsPoints, bonnet, 5552);
GUEST_OFFSET(PartsPoints, left_door, 6032);
GUEST_OFFSET(PartsPoints, right_door, 12128);
GUEST_OFFSET(PartsPoints, doors, 18224);
GUEST_OFFSET(PartsPoints, unknown_23760, 23760);
GUEST_OFFSET(PartsPoints, headlights, 24480);
GUEST_OFFSET(PartsPoints, tail_lights, 27680);
GUEST_OFFSET(PartsPoints, fenders, 31280);
GUEST_OFFSET(PartsPoints, cabin, 32960);
GUEST_OFFSET(PartsPoints, engine, 34160);
GUEST_OFFSET(PartsPoints, mufflers, 34640);
GUEST_OFFSET(PartsPoints, shadows, 36096);
GUEST_SIZE(PartsPoints, 37056);

struct CockpitPoints {
  PointRecord records_0[3];
  PointRecord records_720[2];
  PointRecord record_1200;
  PointRecord records_1440[2];
  PointRecord record_1920;
  PointRecord records_2160[8];
};
GUEST_SIZE(CockpitPoints, 4080);
GUEST_OFFSET(CockpitPoints, records_2160, 2160);

// InteriorPoints from +240: the dials' group (its +4 the block, +8 the
// lights: one of the car scene's texture providers, by the block's set).
struct InteriorDials {
  PointGroup<12> group;
  u32_be block_record;  // InteriorDials::BlockRecord
  uint8_t unknown_2900[12];
};
GUEST_OFFSET(InteriorDials, block_record, 2896);
GUEST_SIZE(InteriorDials, 2912);

// A gauge table entry (0x820035E0, two a gauge image): the needle's angle
// goes from `start_angle` at `from` to `end_angle` at `to`.
struct DialRange {
  f32_be from;
  f32_be to;
  f32_be start_angle;
  f32_be end_angle;
};
GUEST_SIZE(DialRange, 16);

// InteriorPoints from +3152: the meters' group (its +0 the interior's
// record, +4 the block), then the gauges.
struct InteriorMeters {
  static constexpr int kGauges = InteriorRecord::kGauges;

  PointGroup<22> group;
  u32_be gauge_providers[kGauges];  // 0 after a reset.
  u32_be texture_provider;          // 0 after a reset.
  u32_be gauge_entries[kGauges];    // GaugeTableEntry
  uint8_t unknown_5356[4];
};
GUEST_OFFSET(InteriorMeters, gauge_providers, 5296);
GUEST_OFFSET(InteriorMeters, texture_provider, 5324);
GUEST_OFFSET(InteriorMeters, gauge_entries, 5328);
GUEST_SIZE(InteriorMeters, 5360);

struct InteriorPoints {
  PointRecord record_0;
  InteriorDials dials;
  InteriorMeters meters;
  PointGroup<4> group_8512;
  PointGroup<4> group_9488;  // +8: the car scene's part model the record's index picks.
  PointGroup<4> group_10464;
};
GUEST_OFFSET(InteriorPoints, dials, 240);
GUEST_OFFSET(InteriorPoints, meters, 3152);
GUEST_OFFSET(InteriorPoints, group_8512, 8512);
GUEST_OFFSET(InteriorPoints, group_10464, 10464);
GUEST_SIZE(InteriorPoints, 11440);

struct LightPoints {
  u32_be record;  // Pool4Record: the kit's pattern and rate for each group.
  uint8_t unknown_4[4];
  union {
    u32_be unknown_8[8];
    // Frames counted; the front's, sides' and rear's restart each blink
    // period (LightPoints::AdvanceBlinks).
    guest::be<int64_t> blink_frames[4];
  };
  uint8_t unknown_40[8];
  PointGroup<18> groups[3];
};
GUEST_OFFSET(LightPoints, groups, 48);
GUEST_SIZE(LightPoints, 13056);

struct TrafficPoints {
  u32_be unknown_0;
  uint8_t unknown_4[12];
  PointRecord body[6];
  u32_be plate_header;    // The two plate textures' headers.
  u32_be plate_header_b;
  uint8_t unknown_1464[8];
  PointRecord headlights[7];
  PointRecord tail_lights[12];
};
GUEST_OFFSET(TrafficPoints, plate_header, 1456);
GUEST_OFFSET(TrafficPoints, headlights, 1472);
GUEST_OFFSET(TrafficPoints, tail_lights, 3152);
GUEST_SIZE(TrafficPoints, 6032);

// A tire's size on one rim (WheelPoints::SetUpTire's table, rims of 12 to 23
// inches): lengths in millimeters.
struct TireSize {
  f32_be width;
  f32_be aspect_ratio;  // The sidewall's height as a percentage of the width.
  f32_be sidewall;
  f32_be rim_diameter;
  f32_be diameter;  // The whole tire's: the rim and both sidewalls.
  uint8_t unknown_20[4];
};
GUEST_SIZE(TireSize, 24);

// A tire's points (WheelPoints::SetUpTire): its six records (the tire's mesh,
// then the five meshes it morphs toward), its sizes on every rim and the morph.
struct TirePoints {
  static constexpr int kSmallestRim = 12;  // Inches.
  static constexpr int kRimSizes = 12;
  static constexpr int kMorphTargets = 5;

  // [0] the car's tire positions (the front pair, then the rear pair); [1] the
  // car's number (a word holding it); [2] the WheelsRecord.
  u32_be unknown_0[3];
  TireSize sizes[kRimSizes];  // Cleared by a reset.
  u32_be unknown_300;       // 1 after a reset: the front tires (0: the rear).
  i32_be unknown_304[6];    // -1 after a reset; [0..4] the morph's target meshes.
  f32_be unknown_328[6];    // [0..4] the morph's weights (sub_820E6C00 sets [0..3]).
  f32_be unknown_352[2];    // The rim weight and the half width offset (sub_820E6C00).
  uint8_t unknown_360[8];
  PointRecord records[6];
  Vector points[2];  // The car's two tire positions for this end.
};
GUEST_OFFSET(TirePoints, sizes, 12);
GUEST_OFFSET(TirePoints, unknown_304, 304);
GUEST_OFFSET(TirePoints, unknown_328, 328);
GUEST_OFFSET(TirePoints, unknown_352, 352);
GUEST_OFFSET(TirePoints, records, 368);
GUEST_OFFSET(TirePoints, points, 1808);
GUEST_SIZE(TirePoints, 1840);

// A rim's points (WheelPoints::SetUpRimA and SetUpRimB): records in pairs, a
// mesh and the mesh it morphs toward by the tire's rim weight.
struct RimPoints {
  u32_be unknown_0;   // The car's tire positions (the front pair, then the rear pair).
  uint8_t unknown_4[4];
  u32_be unknown_8;   // The WheelsRecord.
  u32_be unknown_12;  // 1 after a reset: the front rims (0: the rear).
  f32_be morph_weight;       // The tire's rim weight (WheelPoints::SetUp copies it).
  f32_be half_width_offset;  // The tire's (WheelPoints::SetUp copies it).
  uint8_t unknown_24[8];
  PointRecord records[7];
  Vector points[2];  // The car's two tire positions for this end.
};
GUEST_SIZE(RimPoints, 1744);
GUEST_OFFSET(RimPoints, morph_weight, 16);
GUEST_OFFSET(RimPoints, records, 32);
GUEST_OFFSET(RimPoints, points, 1712);

// The brakes' points (WheelPoints::SetUpBrakes): records in pairs, a mesh and
// the mesh it morphs toward by the calipers' weight.
struct BrakePoints {
  u32_be unknown_0;  // The car's tire positions (the front pair, then the rear pair).
  u32_be unknown_4;  // The car's number (a word holding it), as the tires' [1].
  u32_be unknown_8;   // The WheelsRecord.
  u32_be unknown_12;  // 1 after a reset: the front brakes (0: the rear).
  f32_be morph_weight;  // Set by SetUpBrakes from the calipers' size.
  uint8_t unknown_20[12];
  PointRecord records[12];
  Vector points[2];  // The car's two tire positions for this end.
};
GUEST_SIZE(BrakePoints, 2944);
GUEST_OFFSET(BrakePoints, morph_weight, 16);
GUEST_OFFSET(BrakePoints, records, 32);
GUEST_OFFSET(BrakePoints, points, 2912);

struct WheelPointLinks {
  u32_be car_model;
  u32_be traffic_record;
  u32_be tire_positions;
  u32_be record;
  u32_be tires;
  u32_be rims;
  u32_be calipers;
};
GUEST_SIZE(WheelPointLinks, 28);

struct WheelPoints {
  WheelPointLinks links;
  uint8_t unknown_28[4];
  TirePoints tires[2];
  RimPoints rims_a[2];
  RimPoints rims_b[2];
  BrakePoints brakes[2];
};
GUEST_OFFSET(WheelPoints, tires, 32);
GUEST_OFFSET(WheelPoints, rims_a, 3712);
GUEST_OFFSET(WheelPoints, rims_b, 7200);
GUEST_OFFSET(WheelPoints, brakes, 10688);
GUEST_SIZE(WheelPoints, 16576);

struct CarScene;       // scene.h
struct SceneCarModel;  // load_poll.h

// The car scene's ([0x826B2B24]) second pool set: the objects that own the
// point tables. Each is reset from a copy of [0x826B2B24] (`scene`).

// Pool 1 of the second set.
struct SceneParts {
  static constexpr int kParts = 17;

  ScenePoolObjectHeader header;
  ptr<SceneCarModel> car_model;  // SceneParts::Link's,
  u32_be skeleton;               // and its model's skeleton.
  u32_be part_models[kParts];  // By kind; 0 for none.
  u32_be loaded;
  ptr<CarParts> parts;  // The first set's (pool 1).
  PartsRecord record;   // The part picked for each kind.
  uint8_t unknown_168[8];
  PartsPoints points;
  u32_be unknown_37232;  // 0 after a reset (PartsPoints::ResetShadows); set by a find.
  uint8_t unknown_37236[12];
  u32_be model_record;  // SceneParts::SetRecord
  // Set by SceneParts::Build; PartsPoints::Find copies them into the groups
  // (reset with the points).
  u32_be car_record;
  u32_be record_address;
  u32_be points_car_model;  // PartsPoints::Find reads its plates' headers.
  u32_be points_scene;      // [0x826B2B24] at a points reset; +4 is its model set.
  u32_be points_skeleton;
  uint8_t unknown_37272[8];
  u32_be unknown_37280;
  ptr<CarScene> scene;  // Its model set 0 or 1 builds the parts.
  uint8_t unknown_37288[8];
};
GUEST_OFFSET(SceneParts, skeleton, 28);
GUEST_OFFSET(SceneParts, part_models, 32);
GUEST_OFFSET(SceneParts, loaded, 100);
GUEST_OFFSET(SceneParts, record, 108);
GUEST_OFFSET(SceneParts, points, 176);
GUEST_OFFSET(SceneParts, model_record, 37248);
GUEST_OFFSET(SceneParts, car_record, 37252);
GUEST_OFFSET(SceneParts, points_scene, 37264);
GUEST_OFFSET(SceneParts, points_skeleton, 37268);
GUEST_OFFSET(SceneParts, scene, 37284);
GUEST_SIZE(SceneParts, 37296);

// Pool 3 of the second set.
struct SceneInterior {
  ScenePoolObjectHeader header;
  // SceneInterior::Link's. A cockpit's interior gets the cockpit body's
  // texture providers.
  ptr<SceneCarModel> car_model;
  u32_be skeleton;
  u32_be texture_provider;
  ptr<InteriorObject> interior;  // The first set's (pool 3); its record is also copied there.
  InteriorRecord record;
  InteriorPoints points;
  u32_be seat;            // Found into the seats' group (+4).
  u32_be record_address;  // The interior's record (InteriorPoints::Find copies it).
  u32_be skeleton_points;
  u32_be cockpit_points;  // 1 for a cockpit's interior (InteriorPoints::SetCockpit).
  u32_be accessory_word;  // CarScene::SetInteriorWord; 1 after a points reset.
  uint8_t unknown_11620[12];
  u32_be part_models[6];
  u32_be in_cockpit;
  u32_be finished;
  u32_be cockpit_texture;  // Set by SceneCockpit::Finish.
  ptr<CarScene> scene;
  uint8_t unknown_11672[8];
};
GUEST_OFFSET(SceneInterior, texture_provider, 32);
GUEST_OFFSET(SceneInterior, interior, 36);
GUEST_OFFSET(SceneInterior, record, 40);
GUEST_OFFSET(SceneInterior, points, 160);
GUEST_OFFSET(SceneInterior, seat, 11600);
GUEST_OFFSET(SceneInterior, cockpit_points, 11612);
GUEST_OFFSET(SceneInterior, part_models, 11632);
GUEST_OFFSET(SceneInterior, in_cockpit, 11656);
GUEST_OFFSET(SceneInterior, finished, 11660);
GUEST_OFFSET(SceneInterior, scene, 11668);
GUEST_SIZE(SceneInterior, 11680);

// Pool 2 of the second set.
struct SceneCockpit {
  ScenePoolObjectHeader header;
  ptr<SceneCarModel> car_model;
  ptr<SceneInterior> interior;  // Pool 3 of the second set.
  ptr<CockpitObject> body;      // The first set's (pool 2).
  CockpitRecord record;
  uint8_t unknown_180[12];
  CockpitPoints points;
  u32_be record_address;  // 0 after a points reset.
  uint8_t unknown_4276[12];
  u32_be part_models[6];
  u32_be finished;
  ptr<CarScene> scene;
};
GUEST_OFFSET(SceneCockpit, interior, 28);
GUEST_OFFSET(SceneCockpit, body, 32);
GUEST_OFFSET(SceneCockpit, record, 36);
GUEST_OFFSET(SceneCockpit, points, 192);
GUEST_OFFSET(SceneCockpit, record_address, 4272);
GUEST_OFFSET(SceneCockpit, part_models, 4288);
GUEST_OFFSET(SceneCockpit, finished, 4312);
GUEST_OFFSET(SceneCockpit, scene, 4316);
GUEST_SIZE(SceneCockpit, 4320);

// Pool 4 of the second set.
struct SceneLights {
  ScenePoolObjectHeader header;
  ptr<SceneCarModel> car_model;
  ptr<Pool4Object> object;  // The first set's (pool 4).
  Pool4Record record;
  uint8_t unknown_84[12];
  LightPoints points;
  ptr<PartModel> model;  // The object's model, once finished.
  u32_be finished;
  ptr<CarScene> scene;
  uint8_t unknown_13164[4];
};
GUEST_OFFSET(SceneLights, object, 28);
GUEST_OFFSET(SceneLights, record, 32);
GUEST_OFFSET(SceneLights, points, 96);
GUEST_OFFSET(SceneLights, model, 13152);
GUEST_OFFSET(SceneLights, scene, 13160);
GUEST_SIZE(SceneLights, 13168);

// A traffic car's body: pool 6 of the second set.
struct SceneTraffic {
  ScenePoolObjectHeader header;
  uint8_t unknown_24[8];
  SceneCarRecord record;
  TrafficPoints points;
  ptr<TrafficCarObject> body;  // The first set's (pool 6).
  u32_be skeleton;
  u32_be part_models[6];
  u32_be finished;  // Never set.
  ptr<CarScene> scene;
  uint8_t unknown_9800[8];
};
GUEST_OFFSET(SceneTraffic, record, 32);
GUEST_OFFSET(SceneTraffic, points, 3728);
GUEST_OFFSET(SceneTraffic, body, 9760);
GUEST_OFFSET(SceneTraffic, part_models, 9768);
GUEST_OFFSET(SceneTraffic, finished, 9792);
GUEST_OFFSET(SceneTraffic, scene, 9796);
GUEST_SIZE(SceneTraffic, 9808);

// Pool 5 of the second set.
struct SceneWheels {
  ScenePoolObjectHeader header;
  ptr<SceneCarModel> car_model;  // 0 for traffic.
  ptr<Wheels> wheels;            // The first set's (pool 5).
  WheelsRecord record;
  uint8_t unknown_188[4];
  WheelPoints points;
  u32_be finished;
  u32_be points_set;
  u32_be traffic_record;  // SceneWheels::SetRecord
  u32_be tire_positions;  // The traffic body's, set by the poll.
  ptr<CarScene> scene;
  uint8_t unknown_16788[12];
};
GUEST_OFFSET(SceneWheels, wheels, 28);
GUEST_OFFSET(SceneWheels, record, 32);
GUEST_OFFSET(SceneWheels, points, 192);
GUEST_OFFSET(SceneWheels, finished, 16768);
GUEST_OFFSET(SceneWheels, traffic_record, 16776);
GUEST_OFFSET(SceneWheels, tire_positions, 16780);
GUEST_OFFSET(SceneWheels, scene, 16784);
GUEST_SIZE(SceneWheels, 16800);

// A scene model's pose and gauges: SceneModel's +4288 to +5024 (draw_flags on).
struct SceneModelBlock {
  union {
    u32_be unknown_0[4];
    struct {
      guest::be<uint64_t> draw_flags;  // SceneModel::draw_flags: the part draws test its bits.
      uint8_t unknown_8[8];
    };
  };
  union {
    Vector points_16[4];
    Matrix transform;  // The parts' world matrix.
  };
  Vector points_80[16];  // Four wheel mounts.
  Vector points_336[16];  // Four wheel spins.
  u32_be unknown_592;
  i32_be unknown_596[4];  // Wheel blur: 2 after a reset.
  f32_be unknown_612[4];
  f32_be unknown_628[4];
  uint8_t unknown_644[12];
  Vector points_656[2];
  u32_be unknown_688;
  f32_be unknown_692[3];  // Light value, speed and revs.
  f32_be boost;            // The first gauge's value (Dial::Angle's image 0).
  uint8_t unknown_708[4];
  f32_be gauge_values[3];  // The other gauges' values (images 1 to 3).
  u32_be unknown_724[3];
};
GUEST_OFFSET(SceneModelBlock, transform, 16);
GUEST_OFFSET(SceneModelBlock, unknown_592, 592);
GUEST_OFFSET(SceneModelBlock, boost, 704);
GUEST_OFFSET(SceneModelBlock, gauge_values, 712);
GUEST_OFFSET(SceneModelBlock, unknown_724, 724);
GUEST_SIZE(SceneModelBlock, 736);
GUEST_OFFSET(SceneModelBlock, points_80, 80);
GUEST_OFFSET(SceneModelBlock, points_336, 336);
GUEST_OFFSET(SceneModelBlock, points_656, 656);

// A mesh's morph stream (the mesh's +400 and +404): a header, then the
// vertices from +16.
struct MorphStream {
  u32_be vertex_count;  // Read from the first stream.
  u32_be format;        // Read from the second: 6, 7 or 8 (Morph::Blend's kinds).
  u32_be unknown_8;
  u32_be bytes;  // The vertices' bytes (0: no second stream).
};
GUEST_SIZE(MorphStream, 16);
GUEST_OFFSET(MorphStream, bytes, 12);

// Morph (Morph::SetUp, Morph::Run, Morph::Blend): a base mesh's two vertex
// streams blended toward up to seven target meshes' by their weights.
struct Morph {
  static constexpr int kTargets = 8;

  u32_be base_a;   // The base mesh's first stream's vertices.
  u32_be base_b;   // Its second stream's.
  u32_be input_a;  // Morph::Run's first buffer: the blended first stream is written here.
  u32_be input_b;  // Its second buffer: the blended second stream.
  u32_be targets_a[kTargets];  // Each target mesh's first stream's vertices.
  u32_be targets_b[kTargets];  // Set to the base's second stream (SetUp does so).
  f32_be weights[kTargets];
  u32_be target_count;
  u32_be vertex_count;
  u32_be format;  // 6: one stream; 7: two; 8: two, the second 32 bytes a vertex.
};
GUEST_OFFSET(Morph, input_a, 8);
GUEST_OFFSET(Morph, targets_a, 16);
GUEST_OFFSET(Morph, targets_b, 48);
GUEST_OFFSET(Morph, weights, 80);
GUEST_OFFSET(Morph, target_count, 112);
GUEST_OFFSET(Morph, format, 120);

void MorphBlend(Guest& g, Morph* morph);  // sub_825718A8
// Morph::SetUp (sub_8257A518): the base mesh's streams and up to seven
// targets (eight or more count as seven), each with its weight.
void MorphSetUp(Guest& g, Model* model, Morph* morph, uint32_t mesh, const guest::i32_be* target_meshes,
                const guest::f32_be* weights, uint32_t count);

uint32_t PointRecordConstruct(Guest& g, PointRecord* record);  // sub_820D0030
void PointRecordClear(Guest& g, PointRecord* record);                          // sub_820CE7C8
void PointRecordSetNode(PointRecord* record, const char* name);                 // sub_820CE698
void PointRecordSetShape(PointRecord* record, const char* name);                // sub_820CE6C0
bool ModelPointFindShape(Guest& g, PointRecord* record, uint32_t model);        // sub_820CE8F0
void LightPointsReset(Guest& g, LightPoints* lights);  // sub_820DC518
uint32_t PartsPointsInitLeftDoor(Guest& g, DoorPoints* door);  // sub_820DF160
uint32_t PartsPointsInitMufflers(Guest& g, MufflerPoints* mufflers);  // sub_820DFBB8
uint32_t PartsPointsInitHeadlights(Guest& g, HeadlightPoints* lights);  // sub_820E0F48
void TrafficPointsReset(Guest& g, TrafficPoints* traffic);  // sub_820E5470
void WheelPointsReset(Guest& g, WheelPoints* wheels);  // sub_820E81B0
uint32_t WheelPointsInitTire(Guest& g, TirePoints* tire);  // sub_820E8668
uint32_t PartsPointsInitRightDoor(Guest& g, DoorPoints* door);  // sub_820DF1B8
void LightPointsFindGroup(Guest& g, PointGroup<18>* group, uint32_t model);  // sub_820DC468
void LightPointsFind(Guest& g, LightPoints* lights, uint32_t model);  // sub_820DC570
uint32_t WheelPointsInitRimA(Guest& g, RimPoints* rim);  // sub_820E95A8
uint32_t WheelPointsInitRimB(Guest& g, RimPoints* rim);  // sub_820EA4D8
uint32_t WheelPointsInitBrakes(Guest& g, BrakePoints* brakes);  // sub_820EAF18
bool FindPointByNode(guest::Guest& g, game::PointRecord* record, game::PartModel* model);

}  // namespace game
