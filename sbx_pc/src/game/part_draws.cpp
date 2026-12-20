// The car scene's part draws: Model::Draw and
// CarPart::Draw, and the point tables' draws: the body's parts, the cockpit,
// the interior and the light kits (neon, LEDs and spots, with their blink
// and chase levels).
//
// Each part's record names the shape found for it in its part model
// (PointRecord); a draw hands the shape's material groups to the renderer
// with the camera pass's view-projection and the scene model's transform.
// Also here: the car lighting (the course lights near the car), the lamps'
// projector and glows, the shadows, the opening doors, bonnet and pop-up
// headlights, the interior's draws, the traffic cars' draws, the wheels'
// draws (tires, rims and brakes, with their mesh morphs and ground shadows),
// the needles (through subtick's wrappers), the light kits' blink frames and
// the scene wheels' draw (through the parking area's wrapper), and the car's
// per-view draw update (Car::DrawUpdate, through subtick's wrapper) with the
// traffic cars', light kits', cockpit's and parts' draws it calls.
// Still recompiled: the command list's chunks, Recorder::RecordObject (its
// wrapper must run), Model::IsShapeVisible and Model::RecordMaterials (native,
// with no declared function), the library's LookAt (sub_8257D8F8) and the C
// runtime's cos.

#include "game/part_draws.h"
#include "game/command_list.h"
#include "game/model.h"

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/accessories.h"
#include "game/c_runtime.h"
#include "game/car_models.h"
#include "game/course_scenery.h"
#include "game/lights.h"
#include "game/load_poll.h"
#include "game/material_passes.h"
#include "game/race_camera.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/scene.h"
#include "game/scene_models.h"
#include "game/matrix_math.h"
#include "game/physics.h"
#include "game/scene_points.h"
#include "game/second_set.h"
#include "game/table_refs.h"
#include "game/track_zones.h"
#include "game/vector_ops.h"
#include "game/vector_unit.h"
#include "game/vehicle.h"
#include "game/wheel_setups.h"
#include "hooks/parking_area_wheels.h"
#include "renderer/buffers.h"
#include "subtick/car_transforms.h"
#include "subtick/per_frame_logic.h"
#include "subtick/tick_tags.h"

#include <cmath>
#include <initializer_list>


namespace {

using game::CameraPass;
using game::CarScene;
using game::DoorPoints;
using game::CommandChunkHeader;
using game::Matrix;
using game::Model;
using game::PartModel;
using game::PartsPoints;
using game::PointGroup;
using game::PointRecord;
using game::SceneModelBlock;
using game::Vector;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::f32_be;
using guest::u32_be;


constexpr uint32_t kCommandList = 0x8296DD78;  // Holds the scene's command list.
constexpr uint32_t kRenderQueue = 0x8296DD7C;  // Holds the render queue.
// The sort keys: group 0's, group 1's and the depth pass's.
constexpr uint32_t kGroup0Key = 0x8296DD6C;
constexpr uint32_t kGroup1Key = 0x8296DD60;
constexpr uint32_t kDepthPassKey = 0x8296DD68;
// Where the original's Recorder::RecordObject call returns (its wrapper logs it).
constexpr uint32_t kModelDrawRecordReturn = 0x820D0324;

constexpr uint32_t kCarScene = 0x826B2B24;  // Holds the car scene.

// The scene model's draw flags (SceneModelBlock::draw_flags) the parts test.
constexpr uint64_t kFlagSpotLights = 0x1;
constexpr uint64_t kFlagLeftOpen = 0x2;   // Probably: the left door's and fender's extras.
constexpr uint64_t kFlagRightOpen = 0x4;  // Probably: the right door's and fender's extras.
constexpr uint64_t kFlagCabinExtra = 0x8;
constexpr uint64_t kFlagRearExtra = 0x10;
constexpr uint64_t kFlagHeadlightExtra = 0x40;

bool HasFlag(const SceneModelBlock* block, uint64_t flag) {
  return (uint64_t(block->draw_flags) & flag) != 0;
}

uint32_t Commands() { return *At<u32_be>(kCommandList); }

void Submit(Guest& g, CommandChunkHeader* entry, uint32_t key, float depth) {
  g.ctx.f1.f64 = double(depth);
  g.CallVirtual(At<u32_be>(*At<u32_be>(kRenderQueue)), game::RenderQueueSlots::kSubmit,
                entry, uint32_t(*At<u32_be>(key)));  // RenderQueue::Add
}

PartModel* RecordModel(const PointRecord& record) { return At<PartModel>(record.unknown_4); }
uint32_t RecordShape(const PointRecord& record) { return uint32_t(int32_t(record.unknown_228)); }

Matrix* Transform(SceneModelBlock* block) { return &block->transform; }
Matrix* ViewProjection(CameraPass* pass) { return &pass->view_projection; }

// One of a points table's records drawn as it is.
void Draw(Guest& g, PointRecord& record, Matrix* view_projection, Matrix* world) {
  game::CarPartDraw(g, &record, view_projection, world, 0, 0);
}

// The record's glass with an alpha (only its materials of the texture and
// vinyl pair).
void SetGlassAlpha(const PointRecord& record, float alpha) {
  game::PartModelSetPair1002Alpha(RecordModel(record), RecordShape(record), alpha);
}
void SetAlpha(const PointRecord& record, float alpha) {
  game::PartModelSetAlpha(RecordModel(record), RecordShape(record), alpha);
}

}  // namespace

namespace game {

// --- Model::Draw and CarPart::Draw ---

void ModelDraw(Guest& g, Model* model, Matrix* view_projection, Matrix* world, uint32_t shape,
               uint32_t depth_pass) {
  guest::StackFrame frame(g.ctx, 176);  // The original's, so its callees' frames sit where they did.
  if (model->header == 0) {
    return;
  }
  // Model::IsShapeVisible
  if ((ModelIsShapeVisible(g, model, view_projection, world, shape) & 0xFF) == 0) {
    return;
  }
  game::CommandListOpenChunk(g, At<game::CommandList>(Commands()));  // CommandList::OpenChunk
  CommandChunkHeader* entries[2];
  entries[0] = At<CommandChunkHeader>(game::CommandListTake(g, At<game::CommandList>(Commands()), 3u));  // AllocateSlots
  entries[1] = At<CommandChunkHeader>(game::CommandListTake(g, At<game::CommandList>(Commands()), 3u));
  game::CommandListCloseChunk(At<game::CommandList>(Commands()));  // CommandList::CloseChunk
  uint32_t object;
  {
    guest::ReturnAddress from(g, kModelDrawRecordReturn);
    object = subtick::RecordObject(g, AddressOf(model), AddressOf(view_projection),
                                   AddressOf(world));  // Recorder::RecordObject
  }
  const uint32_t lights = RecordSceneLights(g);
  auto depth = [object] {
    return float(At<RecordedObject>(object)->world_view_projection.position.z);
  };
  const uint32_t keys[2] = {kGroup0Key, kGroup1Key};
  for (int32_t group = 0; group < 2; group++) {
    if (MaterialCount(model, shape, group) == 0) {
      continue;
    }
    CommandChunkHeader* entry = entries[group];
    entry[0].kind = CommandChunkHeader::kConstants;
    entry[0].link = object;
    entry[1].kind = CommandChunkHeader::kConstants;
    entry[1].link = lights;
    entry[2].kind = CommandChunkHeader::kDraw;
    entry[2].link = game::ModelRecordMaterials(g, reinterpret_cast<game::PartModel*>(model), shape, group,
                                               1u);  // Model::RecordMaterials (the model is the part's first)
    Submit(g, entry, keys[group], depth());
  }
  if (depth_pass == 0) {
    return;
  }
  game::CommandListOpenChunk(g, At<game::CommandList>(Commands()));  // CommandList::OpenChunk
  CommandChunkHeader* entry = At<CommandChunkHeader>(game::CommandListTake(g, At<game::CommandList>(Commands()), 2u));
  game::CommandListCloseChunk(At<game::CommandList>(Commands()));  // CommandList::CloseChunk
  if (MaterialCount(model, shape, 0) == 0) {
    return;
  }
  entry[0].kind = CommandChunkHeader::kConstants;
  entry[0].link = object;
  entry[1].kind = CommandChunkHeader::kDraw;
  entry[1].link = RecordShapeDepth(g, model, shape, 0, 0, 0);
  Submit(g, entry, kDepthPassKey, depth());
}

void CarPartDraw(Guest& g, PointRecord* record, Matrix* view_projection, Matrix* world,
                 uint32_t depth_pass, uint32_t depth_only) {
  PartModel* part = RecordModel(*record);
  if (part == nullptr) {
    return;
  }
  if (depth_only != 0) {
    ModelDrawShapeDepth(g, &part->model, view_projection, world, RecordShape(*record), 0, 0, 0);
    return;
  }
  ModelDraw(g, &part->model, view_projection, world, RecordShape(*record), depth_pass);
}

}  // namespace game

// --- The light kits (LightPoints) ---

namespace {

constexpr uint32_t kRaceData = 0x826B580C;  // Holds the race data.

// The kit's brightness: dimmer in a race on the course's variant 2.
float KitLevel() {
  const CarScene* scene = At<CarScene>(*At<u32_be>(kCarScene));
  float level = 0.7f;
  if (scene->model_set == 1 &&
      At<game::RaceData>(*At<u32_be>(kRaceData))->course_variant == 2) {
    level = 0.4f;
  }
  return level;
}

using base::TruncateToInt32;

// Where `time` is in its period: time mod period, as a 64-bit division with
// the game's guards (a zero period divides to 0).
int64_t PeriodRemainder(int64_t time, int32_t period) {
  const int64_t divisor = period;
  int64_t quotient = 0;
  if (divisor != 0 && !(time == INT64_MIN && divisor == -1)) {
    quotient = time / divisor;
  }
  return int64_t(uint64_t(time) - uint64_t(quotient) * uint64_t(divisor));
}

// The 64-bit integer to double, then rounded to float.
float ToFloat(int64_t value) { return float(double(value)); }

}  // namespace

namespace game {

// LightKit::BlinkLevel (sub_820DC120): on from `start` through the period,
// fading in over `fade` of the rest; the period from `rate`.
float LightKitBlinkLevel(int64_t time, float start, float fade, float rate) {
  const float period_float = float(std::fma(double(rate), 120.0, 30.0));
  const int32_t period = TruncateToInt32(double(period_float));
  const int64_t remainder = PeriodRemainder(time, period);
  const float phase = ToFloat(remainder) / ToFloat(period);
  const float level = KitLevel();
  if (start > phase) {
    return level;
  }
  if (fade == 0.0f) {
    return 0.0f;
  }
  const float scale = 1.0f / ((1.0f - start) * fade);
  const float in = -float(std::fma(double(phase - start), double(scale), -1.0));
  float out = -float(std::fma(double(1.0f - phase), double(scale), -1.0));
  if (!(in < out)) {
    out = in;
  }
  if (out > 1.0f) {
    return level;
  }
  if (out < 0.0f) {
    return 0.0f;
  }
  return out * level;
}

// LightKit::ChaseLevel (sub_820DC238): light `index` of `count` lit when the
// chase passes it, rising over the first fifth of its window.
float LightKitChaseLevel(int64_t time, float rate, int32_t count, int32_t index) {
  const int32_t period = TruncateToInt32(std::fma(double(rate), 60.0, 15.0));
  const int64_t remainder = PeriodRemainder(time, period);
  const float first = ToFloat(index);
  const float last = ToFloat(int64_t(index + 5));
  const float lights = ToFloat(int64_t(count + 5));
  const float phase = ToFloat(remainder) / ToFloat(period);
  const float start = first / lights;
  const float end = last / lights;
  const float width = end - start;
  const float level = KitLevel();
  if (start > phase || end < phase) {
    return 0.0f;
  }
  float at = (phase - start) / width;
  if (at < 0.2f) {
    at = at * 5.0f;
  } else {
    at = -float(std::fma(double(at - 0.2f), double(1.25f), -1.0));
  }
  if (at > 1.0f) {
    return level;
  }
  if (at < 0.0f) {
    return 0.0f;
  }
  return level * at;
}

}  // namespace game

namespace {

using LightGroup = PointGroup<18>;

// The kit's settings for group `which` (0 front, 1 sides, 2 rear): the
// pattern, then the blink's start and fade and the rate.
const game::Pool4Record::Color& KitEntry(LightGroup* group, int which) {
  return At<game::Pool4Record>(group->record)->colors[which];
}

constexpr int kLeds = 11;     // Records 1 to 11.
constexpr int kFirstSpot = 12;  // Records 12 to 17.
constexpr int kSpots = 6;

// LightPoints::DrawNeon (front, sides, rear): record 0 at the blink's level.
void DrawNeon(Guest& g, LightGroup* group, int which, int64_t time, SceneModelBlock* block,
              Matrix* view_projection) {
  const auto& kit = KitEntry(group, which);
  const float level = game::LightKitBlinkLevel(time, kit.rgb[0], kit.rgb[1], kit.rgb[2]);
  SetAlpha(group->records[0], level);
  Draw(g, group->records[0], view_projection, Transform(block));
}

// LightPoints::DrawLeds: patterns 2 (all on), 3 (all pulsing), 4 (a chase
// one way then back), 5 (a chase up) and 6 (a chase down).
void DrawLeds(Guest& g, LightGroup* group, int which, int64_t time, SceneModelBlock* block,
              Matrix* view_projection) {
  const auto& kit = KitEntry(group, which);
  const int64_t period = TruncateToInt32(double(float(std::fma(double(float(kit.rgb[2])), 120.0, 30.0))));
  const float phase = ToFloat(PeriodRemainder(time, int32_t(period))) / ToFloat(period);
  Matrix* world = Transform(block);
  auto chase = [&](int first_index, int step) {
    int index = first_index;
    for (int i = 1; i <= kLeds; i++, index += step) {
      const float level = game::LightKitChaseLevel(time, kit.rgb[2], kLeds, index);
      SetAlpha(group->records[i], level);
      Draw(g, group->records[i], view_projection, world);
    }
  };
  auto all = [&](float level) {
    for (int i = 1; i <= kLeds; i++) {
      SetAlpha(group->records[i], level);
      Draw(g, group->records[i], view_projection, world);
    }
  };
  switch (uint32_t(kit.unknown_0)) {
    case 2:
      all(1.0f);
      break;
    case 3:
      if (phase < 0.5f) {
        all(phase * 2.0f);
      } else {
        all(-float(std::fma(double(phase - 0.5f), 2.0, -1.0)));
      }
      break;
    case 4:
      if (phase < 0.5f) {
        chase(1, 1);
      } else {
        chase(10, -1);
      }
      break;
    case 5:
      chase(1, 1);
      break;
    case 6:
      chase(10, -1);
      break;
    default:
      break;
  }
}

// LightPoints::DrawSpots: all six spots at full; which are drawn by the
// pattern (the sides have two more).
void DrawSpots(Guest& g, LightGroup* group, int which, SceneModelBlock* block,
               Matrix* view_projection) {
  for (int i = 0; i < kSpots; i++) {
    SetAlpha(group->records[kFirstSpot + i], 1.0f);
  }
  Matrix* world = Transform(block);
  auto spots = [&](std::initializer_list<int> numbers) {
    for (int n : numbers) {
      Draw(g, group->records[kFirstSpot + n], view_projection, world);
    }
  };
  const uint32_t pattern = KitEntry(group, which).unknown_0;
  switch (pattern) {
    case 7:
      spots({0, 1, 2, 3, 4, 5});
      break;
    case 8:
      spots({0, 1, 4, 5});
      break;
    case 9:
      spots({0, 5});
      break;
    case 10:
      if (which == 1) {
        spots({0, 1});
      }
      break;
    case 11:
      if (which == 1) {
        spots({0, 1, 2});
      }
      break;
    default:
      break;
  }
}

// LightPoints::DrawFront, DrawSides, DrawRear: the group's pattern picks its
// kind (1 neon, 2-6 LEDs, 7 on spots; the sides have spots to 11, the others
// to 9). The view-projection is copied onto the original's frame first.
void DrawGroup(Guest& g, LightGroup* group, int which, int64_t time, SceneModelBlock* block,
               Matrix* view_projection) {
  guest::StackFrame frame(g.ctx, 304);
  const uint32_t pattern = KitEntry(group, which).unknown_0;
  const uint32_t spots_end = which == 1 ? 12 : 10;
  if (pattern < 1 || pattern >= spots_end) {
    return;
  }
  // memcpy (wrapped): the copy at the original's place for each kind.
  auto copy = [&](uint32_t offset) {
    Matrix* local = At<Matrix>(frame.Local(offset));
    renderer::Memcpy(g, AddressOf(local), AddressOf(view_projection), uint32_t(sizeof(Matrix)));
    return local;
  };
  if (pattern == 1) {
    DrawNeon(g, group, which, time, block, copy(208));
  } else if (pattern < 7) {
    DrawLeds(g, group, which, time, block, copy(80));
  } else {
    DrawSpots(g, group, which, block, copy(144));
  }
}

}  // namespace

// --- The cockpit (CockpitPoints) ---

namespace {

using game::CockpitPoints;

// The glass drawn with the window alpha, its model flagged as glass while drawn.
void DrawGlass(Guest& g, PointRecord& record, float alpha, Matrix* view_projection,
               Matrix* world) {
  PartModel* part = RecordModel(record);
  if (part == nullptr) {
    return;
  }
  SetGlassAlpha(record, alpha);
  part->unknown_440 = 1;  // While drawn as glass.
  Draw(g, record, view_projection, world);
  RecordModel(record)->unknown_440 = 0;
}

// CockpitPoints::DrawFenders: records 1, 2, then 0.
void CockpitDrawFenders(Guest& g, PointRecord* records, SceneModelBlock* block,
                        CameraPass* pass) {
  for (int i : {1, 2, 0}) {
    Draw(g, records[i], ViewProjection(pass), Transform(block));
  }
}

// CockpitPoints::DrawCabinWindow: the second record, as glass.
void CockpitDrawCabinWindow(Guest& g, PointRecord* records, SceneModelBlock* block,
                            CameraPass* pass) {
  DrawGlass(g, records[1], block->unknown_628[0], ViewProjection(pass), Transform(block));
}

// CockpitPoints::DrawDoorWindow: the first record, as glass.
void CockpitDrawDoorWindow(Guest& g, PointRecord* records, SceneModelBlock* block,
                           CameraPass* pass) {
  DrawGlass(g, records[0], block->unknown_628[0], ViewProjection(pass), Transform(block));
}

// CockpitPoints::DrawHeadlights: records 5 and 6 by the flags, then 7.
void CockpitDrawHeadlights(Guest& g, PointRecord* records, SceneModelBlock* block,
                           CameraPass* pass) {
  if (HasFlag(block, kFlagSpotLights)) {
    Draw(g, records[5], ViewProjection(pass), Transform(block));
  }
  if (HasFlag(block, kFlagHeadlightExtra)) {
    Draw(g, records[6], ViewProjection(pass), Transform(block));
  }
  Draw(g, records[7], ViewProjection(pass), Transform(block));
}

// CockpitPoints::Draw: in camera pass 0.
void CockpitDraw(Guest& g, CockpitPoints* points, SceneModelBlock* block) {
  CameraPass* pass = At<CameraPass>(game::kCameraPasses);
  Matrix* world = Transform(block);
  Draw(g, points->records_2160[4], ViewProjection(pass), world);
  Draw(g, points->record_1200, ViewProjection(pass), world);
  CockpitDrawFenders(g, points->records_0, block, pass);
  Draw(g, points->records_720[0], ViewProjection(pass), world);
  Draw(g, points->records_1440[1], ViewProjection(pass), world);
  Draw(g, points->record_1920, ViewProjection(pass), world);
  CockpitDrawHeadlights(g, points->records_2160, block, pass);
  CockpitDrawCabinWindow(g, points->records_720, block, pass);
  CockpitDrawDoorWindow(g, points->records_1440, block, pass);
}

// --- The body's parts (PartsPoints) ---

// PartsPoints::DrawFrontBumper: record 7, then the bumper's lights (record 8
// plus the record's light variant), flagged while drawn when there's a plate.
void PartsDrawFrontBumper(Guest& g, PartsPoints* parts, SceneModelBlock* block,
                          CameraPass* pass) {
  Matrix* world = Transform(block);
  Draw(g, parts->front_bumper[7], ViewProjection(pass), world);
  auto variant = [parts]() -> PointRecord& {
    const auto* record = At<game::SceneModelRecord>(parts->unknown_2648);
    return *guest::Element<PointRecord>(AddressOf(parts->front_bumper),
                                        record->car.part_order[8] + 8);
  };
  PartModel* lights = RecordModel(parts->front_bumper[8]);
  if (parts->unknown_2640 != 0 && lights != nullptr) {
    lights->unknown_432 = 1;
    Draw(g, variant(), ViewProjection(pass), world);
    RecordModel(parts->front_bumper[8])->unknown_432 = 0;
  } else {
    Draw(g, variant(), ViewProjection(pass), world);
  }
}

// PartsPoints::DrawFrontBumperLights: records 0, 1 or 2 (`second`), 3 to 5 by
// the flags, then 6 with the lights' alpha.
void PartsDrawFrontBumperLights(Guest& g, PointRecord* records, SceneModelBlock* block,
                                CameraPass* pass, uint32_t second) {
  Matrix* world = Transform(block);
  Draw(g, records[0], ViewProjection(pass), world);
  Draw(g, records[second != 0 ? 2 : 1], ViewProjection(pass), world);
  if (HasFlag(block, kFlagSpotLights)) {
    Draw(g, records[3], ViewProjection(pass), world);
  }
  if (HasFlag(block, kFlagLeftOpen)) {
    Draw(g, records[4], ViewProjection(pass), world);
  }
  if (HasFlag(block, kFlagRightOpen)) {
    Draw(g, records[5], ViewProjection(pass), world);
  }
  SetGlassAlpha(records[6], block->unknown_628[2]);
  Draw(g, records[6], ViewProjection(pass), world);
}

// PartsPoints::DrawRearBumper: record 5, then 6 (flagged while drawn when
// there's a rear plate).
void PartsDrawRearBumper(Guest& g, PartsPoints* parts, SceneModelBlock* block,
                         CameraPass* pass) {
  Matrix* world = Transform(block);
  PointRecord* records = parts->rear_bumper;
  Draw(g, records[5], ViewProjection(pass), world);
  PartModel* lights = RecordModel(records[6]);
  if (parts->unknown_4576 != 0 && lights != nullptr) {
    lights->unknown_432 = 1;
    Draw(g, records[6], ViewProjection(pass), world);
    RecordModel(records[6])->unknown_432 = 0;
  } else {
    Draw(g, records[6], ViewProjection(pass), world);
  }
}

// PartsPoints::DrawRearBumperLights: record 0, then 1 to 4 by the flags.
void PartsDrawRearBumperLights(Guest& g, PointRecord* records, SceneModelBlock* block,
                               CameraPass* pass) {
  Matrix* world = Transform(block);
  Draw(g, records[0], ViewProjection(pass), world);
  const uint64_t flags[4] = {kFlagSpotLights, kFlagRearExtra, kFlagLeftOpen, kFlagRightOpen};
  for (int i = 0; i < 4; i++) {
    if (HasFlag(block, flags[i])) {
      Draw(g, records[1 + i], ViewProjection(pass), world);
    }
  }
}

// The door's chosen panel: record 7 plus the parts record's door pick.
PointRecord& DoorPanel(DoorPoints* door) {
  const auto* record = At<game::PartsRecord>(door->unknown_6084);
  return *guest::Element<PointRecord>(AddressOf(door->records), record->unknown_0[7] + 7);
}

Matrix* DoorMatrix(DoorPoints* door) { return At<Matrix>(AddressOf(door->points)); }

// PartsPoints::DrawLeftDoorPanel: record 6, and with flag 0x2 the panel.
void PartsDrawLeftDoorPanel(Guest& g, DoorPoints* door, SceneModelBlock* block,
                            CameraPass* pass) {
  if (door->records[0].unknown_4 == 0) {
    return;
  }
  Draw(g, door->records[6], ViewProjection(pass), DoorMatrix(door));
  if (HasFlag(block, kFlagLeftOpen)) {
    Draw(g, DoorPanel(door), ViewProjection(pass), DoorMatrix(door));
  }
}

// PartsPoints::DrawRightDoorPanel: record 6, and with flag 0x4 the panel.
void PartsDrawRightDoorPanel(Guest& g, DoorPoints* door, SceneModelBlock* block,
                             CameraPass* pass) {
  if (door->records[0].unknown_4 == 0) {
    return;
  }
  Draw(g, door->records[6], ViewProjection(pass), DoorMatrix(door));
  if (HasFlag(block, kFlagRightOpen)) {
    Draw(g, DoorPanel(door), ViewProjection(pass), DoorMatrix(door));
  }
}

// PartsPoints::DrawDoorWindows02 and 01: records 2 and 3, or 4 and 5, as glass
// (the first and second window alphas).
void PartsDrawDoorWindows(Guest& g, DoorPoints* door, SceneModelBlock* block, CameraPass* pass,
                          int first, float alpha) {
  if (door->records[0].unknown_4 == 0) {
    return;
  }
  SetGlassAlpha(door->records[first], alpha);
  SetGlassAlpha(door->records[first + 1], alpha);
  Draw(g, door->records[first], ViewProjection(pass), DoorMatrix(door));
  Draw(g, door->records[first + 1], ViewProjection(pass), DoorMatrix(door));
}

// The race's doors' parts record (PartsPoints::Find's).
const game::PartsRecord* DoorsRecord(PartsPoints* parts) {
  return At<game::PartsRecord>(parts->unknown_23744);
}

// PartsPoints::DrawDoorsBody: record 11, and 12 plus the record's pick 3
// when it's below 11.
void PartsDrawDoorsBody(Guest& g, PartsPoints* parts, SceneModelBlock* block, CameraPass* pass) {
  Matrix* world = Transform(block);
  Draw(g, parts->doors[11], ViewProjection(pass), world);
  const int32_t pick = int32_t(DoorsRecord(parts)->unknown_0[3]);
  if (pick < 11) {
    Draw(g, *guest::Element<PointRecord>(AddressOf(parts->doors), uint32_t(pick + 12)),
         ViewProjection(pass), world);
  }
}

// PartsPoints::DrawDoorsWindows: records 0 and 1 as glass, 0 to 2, then the
// picked panels by the flags.
void PartsDrawDoorsWindows(Guest& g, PartsPoints* parts, SceneModelBlock* block,
                           CameraPass* pass) {
  PointRecord* records = parts->doors;
  SetGlassAlpha(records[0], block->unknown_628[1]);
  SetGlassAlpha(records[1], block->unknown_628[1]);
  Matrix* world = Transform(block);
  for (int i = 0; i < 3; i++) {
    Draw(g, records[i], ViewProjection(pass), world);
  }
  auto picked = [&](uint32_t base) -> PointRecord& {
    return *guest::Element<PointRecord>(AddressOf(records), DoorsRecord(parts)->unknown_0[7] + base);
  };
  if (HasFlag(block, kFlagLeftOpen)) {
    Draw(g, picked(3), ViewProjection(pass), world);
  }
  if (HasFlag(block, kFlagRightOpen)) {
    Draw(g, picked(7), ViewProjection(pass), world);
  }
}

// PartsPoints::DrawFendersBody: records 5 and 6.
void PartsDrawFendersBody(Guest& g, PointRecord* records, SceneModelBlock* block,
                          CameraPass* pass) {
  Draw(g, records[5], ViewProjection(pass), Transform(block));
  Draw(g, records[6], ViewProjection(pass), Transform(block));
}

// PartsPoints::DrawFenderLights: record 0, 1 or 2 (`second`), then 3 and 4 by
// the flags.
void PartsDrawFenderLights(Guest& g, PointRecord* records, SceneModelBlock* block,
                           CameraPass* pass, uint32_t second) {
  Matrix* world = Transform(block);
  Draw(g, records[0], ViewProjection(pass), world);
  Draw(g, records[second != 0 ? 2 : 1], ViewProjection(pass), world);
  if (HasFlag(block, kFlagLeftOpen)) {
    Draw(g, records[3], ViewProjection(pass), world);
  }
  if (HasFlag(block, kFlagRightOpen)) {
    Draw(g, records[4], ViewProjection(pass), world);
  }
}

// PartsPoints::DrawCabinWindow02: record 0 with flag 0x8, then 3 as glass.
void PartsDrawCabinWindow02(Guest& g, PointRecord* records, SceneModelBlock* block,
                            CameraPass* pass) {
  if (HasFlag(block, kFlagCabinExtra)) {
    Draw(g, records[0], ViewProjection(pass), Transform(block));
  }
  SetGlassAlpha(records[3], block->unknown_628[0]);
  Draw(g, records[3], ViewProjection(pass), Transform(block));
}

// PartsPoints::DrawCabinWindow01: record 2 as glass, then 1 with flag 0x8.
void PartsDrawCabinWindow01(Guest& g, PointRecord* records, SceneModelBlock* block,
                            CameraPass* pass) {
  SetGlassAlpha(records[2], block->unknown_628[1]);
  Draw(g, records[2], ViewProjection(pass), Transform(block));
  if (HasFlag(block, kFlagCabinExtra)) {
    Draw(g, records[1], ViewProjection(pass), Transform(block));
  }
}

// PartsPoints::DrawEngine: records 0 and 1.
void PartsDrawEngine(Guest& g, PointRecord* records, SceneModelBlock* block, CameraPass* pass) {
  Draw(g, records[0], ViewProjection(pass), Transform(block));
  Draw(g, records[1], ViewProjection(pass), Transform(block));
}

// --- The interior (InteriorPoints) ---

// InteriorDials::DrawFaces: the dials' face (record 4, or 5 with the interior
// record's first word set), then by its second word record 6, 7 or 8.
void InteriorDrawDialFaces(Guest& g, game::InteriorDials* dials, SceneModelBlock* block,
                           CameraPass* pass) {
  const auto* record = At<game::InteriorRecord>(dials->group.record);
  PointRecord* records = dials->group.records;
  Matrix* world = Transform(block);
  Draw(g, records[int32_t(record->unknown_0[0]) != 0 ? 5 : 4], ViewProjection(pass), world);
  const uint32_t kind = record->unknown_0[1];
  if (kind < 3) {
    Draw(g, records[6 + kind], ViewProjection(pass), world);
  }
}

// InteriorPoints::DrawRollCage: by the interior record's cage kind record 0 or
// 1, then record 2, or 3 with the record's next word set.
void InteriorDrawRollCage(Guest& g, PointGroup<4>* group, SceneModelBlock* block,
                          CameraPass* pass) {
  const auto* record = At<game::InteriorRecord>(group->record);
  const int32_t cage = int32_t(record->unknown_104[0]);
  if (cage == 1) {
    Draw(g, group->records[0], ViewProjection(pass), Transform(block));
  } else if (cage == 2) {
    Draw(g, group->records[1], ViewProjection(pass), Transform(block));
  }
  Draw(g, group->records[int32_t(record->unknown_104[1]) != 0 ? 3 : 2], ViewProjection(pass),
       Transform(block));
}

}  // namespace

// --- The headlight beams (SceneModel) ---

namespace game {

// SceneModel::BeamColor (sub_820DA700): the paint table's beam color for
// the car and its lights' pick, brightened by 1.2 with the extra headlights.
Vector* SceneModelBeamColor(Vector* out, SceneModel* model) {
  const uint32_t row = uint32_t(model->record.car.unknown_0);
  const uint32_t column = model->record.parts.unknown_0[8];
  if ((uint64_t(model->draw_flags) & kFlagHeadlightExtra) == 0) {
    PaintTableVector(out, row, column);
    return out;
  }
  Vector color;
  PaintTableVector(&color, row, column);
  out->x = color.x * 1.2f;
  out->y = color.y * 1.2f;
  out->z = color.z * 1.2f;
  out->w = 1.0f;
  return out;
}

// SceneModel::Beam and BeamShape (sub_820DA790, sub_820DA7D8): the car
// scene's beam direction and shape, the extra headlights' or the plain ones.
Vector* SceneModelBeam(Vector* out, SceneModel* model) {
  const CarScene* scene = At<CarScene>(*At<u32_be>(kCarScene));
  const bool extra = (uint64_t(model->draw_flags) & kFlagHeadlightExtra) != 0;
  *out = scene->lighting.unknown_0[extra ? 10 : 9];
  return out;
}
Vector* SceneModelBeamShape(Vector* out, SceneModel* model) {
  const CarScene* scene = At<CarScene>(*At<u32_be>(kCarScene));
  const bool extra = (uint64_t(model->draw_flags) & kFlagHeadlightExtra) != 0;
  *out = scene->lighting.unknown_208[extra ? 1 : 0];
  return out;
}

}  // namespace game

namespace {

// InteriorDials::DrawDigitalSpeed: the speed's three digits as textures of
// records 9 to 11 (the lights' textures while drawn).
void InteriorDrawDigitalSpeed(Guest& g, game::InteriorDials* dials, SceneModelBlock* block,
                              CameraPass* pass) {
  PointRecord* records = dials->group.records;
  const int32_t speed = TruncateToInt32(double(float(block->unknown_692[1])));  // Toward zero.
  PartModel* model = RecordModel(records[9]);
  const uint32_t provider = model->model.texture_provider.address;
  model->model.texture_provider.address = dials->group.unknown_8;
  int32_t rest = speed;
  game::PartModelSetTexture(model, uint32_t(rest % 10), int32_t(RecordShape(records[9])));
  rest = rest / 10;
  game::PartModelSetTexture(model, uint32_t(rest % 10), int32_t(RecordShape(records[10])));
  game::PartModelSetTexture(model, uint32_t(rest / 10), int32_t(RecordShape(records[11])));
  for (int i = 9; i <= 11; i++) {
    Draw(g, records[i], ViewProjection(pass), Transform(block));
  }
  model->model.texture_provider.address = provider;
}

// InteriorDials::DrawReadouts: the dials' needles (its record 0 found), then
// the digital speed (record 9 found).
void InteriorDrawReadouts(Guest& g, game::InteriorDials* dials, SceneModelBlock* block,
                          CameraPass* pass) {
  if (dials->group.records[0].unknown_4 != 0) {
    subtick::PerFrameLogic_DrawDialNeedles(
        g, AddressOf(dials), AddressOf(block),
        AddressOf(pass));  // InteriorDials::DrawNeedles (wrapped)
  }
  if (dials->group.records[9].unknown_4 != 0) {
    InteriorDrawDigitalSpeed(g, dials, block, pass);
  }
}

}  // namespace

// --- Car lighting, shadows, the interior and the traffic cars ---

namespace {

using game::CarLighting;
using game::InteriorPoints;
using game::SceneCockpit;
using game::SceneInterior;
using game::TrafficPoints;
using guest::StackFrame;
namespace v4 = game::v4;
namespace vu = game::vu;

constexpr uint32_t kLightSets = 0x826B51FC;  // Holds the course's light sets (Lights::FindNearest's).
// The depth keys a shadow draw swaps for the car scene's shadow key.
constexpr uint32_t kDepthKey = 0x8296DD5C;
constexpr uint32_t kDepthKey2 = 0x8296DD58;
// The two nearest lights' shading for the car shader: their positions,
// colors, cones and the rest, 16 bytes each.
constexpr uint32_t kLightPositions = 0x8296DE40;
constexpr uint32_t kLightDiffuse = 0x8296DF40;
constexpr uint32_t kLightAmbient = 0x8296DFC0;
constexpr uint32_t kLightCones = 0x8296E0C0;
constexpr uint32_t kLightCones2 = 0x8296DEC0;
constexpr uint32_t kLightUps = 0x8296E040;
// The ambient and the first three lights' weights, for the car shader.
constexpr uint32_t kLightWeights = 0x8264EA70;

CarScene* Scene() { return At<CarScene>(*At<u32_be>(kCarScene)); }

// The car scene's camera pass `index` if it is recorded this frame; else the
// original goes on with a pass at guest address 0.
CameraPass* ScenePass(uint32_t index) {
  CameraPass* pass = guest::Element<CameraPass>(game::kCameraPasses, index);
  return pass->enabled != 0 ? pass : reinterpret_cast<CameraPass*>(guest::Host(0));
}
bool IsPass(const CameraPass* pass) { return AddressOf(pass) != 0; }

using game::Identity;

// A light's record as Lights::FindNearest writes it.
struct NearLight {
  Vector position;
  f32_be color[3];
  f32_be unknown_28;
};
GUEST_SIZE(NearLight, 32);

void CopyVector(uint32_t to, const Vector& from) { *At<Vector>(to) = from; }

}  // namespace

namespace game {

// CarLighting::Gather (sub_820C8F10): up to ten course lights nearest the
// car (within 4 units, ahead of it by the scene's light angle). With
// `projected`, a light above the car by more than the angle's cosine gets
// its projection (marked lit; the first three's strength kept for the
// weights). The first two also set the car shader's light constants, unless
// the scene turns them off (+5004).
void CarLightingGather(Guest& g, CarLighting* lighting, const Matrix* world, uint32_t projected) {
  struct Locals {
    uint8_t unknown_0[96];
    Vector direction;      // +96
    Vector position;       // +112
    uint8_t unknown_128[16];
    Vector up;             // +144
    Vector weights;        // +160
    Vector projection_up;  // +176
    Vector diffuse;        // +192
    Vector ambient;        // +208
    uint8_t unknown_224[64];
    NearLight lights[10];  // +288
  };
  StackFrame frame(g.ctx, 864);
  Locals* t = At<Locals>(frame.Local(0));
  CarScene* scene = Scene();
  const game::CarSceneLighting& scene_lighting = scene->lighting;
  const float strength = scene_lighting.unknown_272;
  const Vector diffuse = scene_lighting.vectors[6];
  const Vector ambient = scene_lighting.vectors[7];
  const Vector cone = scene_lighting.vectors[15];
  const Vector cone2 = scene_lighting.vectors[16];
  t->up = Vector{0.0f, 1.0f, 0.0f, 0.0f};
  for (u32_be& lit : lighting->lit) {
    lit = 0;
  }
  t->position = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  for (NearLight& light : t->lights) {
    light.position.w = 1.0f;
    light.unknown_28 = 1.0f;
  }
  constexpr float kAmbient = 4.0f;  // [0x820021B8]
  t->weights.x = kAmbient;
  VectorTransform(g, &t->position, world, &t->position);

  vu::ScalarFloats(g);
  g.ctx.f1.f64 = double(scene_lighting.cone_240.angle * 0.7f);
  g.ctx.f1.f64 = crt::Cos(g, g.ctx.f1.f64);  // cos
  const double least_dot = double(float(g.ctx.f1.f64));
  const uint32_t found = uint32_t(game::LightsFindNearest(  // Lights::FindNearest
      g, At<game::LightSetOwner>(*At<u32_be>(kLightSets)), At<game::FoundLight>(AddressOf(t->lights)),
      &t->position, 10, &t->up, double(kAmbient), double(10000.0f), least_dot));
  float weights[3] = {0.0f, 0.0f, 0.0f};
  for (uint32_t k = 0; k < found; k++) {
    // Element: the count is FindNearest's, at most the 10 asked for.
    NearLight& light = *guest::Element<NearLight>(AddressOf(t->lights), k);
    vu::ScalarFloats(g);
    t->direction.y = light.position.y - t->position.y;
    t->direction.z = light.position.z - t->position.z;
    t->direction.x = light.position.x - t->position.x;
    t->direction.w = 1.0f;
    light.position.w = 1.0f;
    g.ctx.f1.f64 = double(float(Scene()->lighting.cone_240.angle));
    vu::VectorFloats(g);
    v4::Store(t->direction, v4::Normalize(v4::Load(t->direction)));
    g.ctx.f1.f64 = crt::Cos(g, g.ctx.f1.f64);  // cos
    vu::ScalarFloats(g);
    const float above = float(g.ctx.f1.f64);
    if (projected != 0 && !(float(t->direction.y) <= above)) {
      // How far inside the cone, 0 at its edge.
      const float inside = std::sqrt(t->direction.y - above) / (1.0f - above);
      *guest::Element<u32_be>(AddressOf(lighting->lit), k) = 1;
      if (k < 3) {
        weights[k] = inside;
      }
      t->projection_up = Vector{0.0f, 1.0f, 0.0f, 0.0f};
      // Matrix::Shadow: the light's planar projection onto the plane through the
      // point with the up normal.
      MatrixShadow(g, guest::Element<Matrix>(AddressOf(lighting->projections), k), &light.position, &t->position,
                   &t->projection_up);
    }
    if (Scene()->unknown_5004 == 0 && int32_t(k) <= 1) {
      constexpr float kByteToUnit = 1.0f / 255.0f;  // [0x820021C0]
      const float r = light.color[0] * kByteToUnit;
      const float gr = light.color[1] * kByteToUnit;
      const float b = light.color[2] * kByteToUnit;
      t->diffuse.w = 1.0f;
      t->ambient.w = 1.0f;
      t->diffuse.x = diffuse.x * r;
      t->diffuse.y = diffuse.y * gr;
      t->diffuse.z = diffuse.z * b;
      t->ambient.x = ambient.x * r;
      t->ambient.y = ambient.y * gr;
      t->ambient.z = ambient.z * b;
      const uint32_t slot = 16 * k;
      CopyVector(kLightUps + slot, t->up);
      CopyVector(kLightPositions + slot, light.position);
      CopyVector(kLightDiffuse + slot, t->diffuse);
      CopyVector(kLightCones + slot, cone);
      CopyVector(kLightAmbient + slot, t->ambient);
      CopyVector(kLightCones2 + slot, cone2);
    }
  }
  if (projected != 0) {
    const float first = weights[0], second = weights[1], third = weights[2];
    t->weights.z = second * strength;
    t->weights.w = third * strength;
    t->weights.y = first * strength;
    const float lit = (third + second) + first;
    t->weights.x = (kAmbient - lit) * strength;
    CopyVector(kLightWeights, t->weights);
  }
}

}  // namespace game

namespace {

// SceneCockpit::DrawBody (sub_820DBFC0): in a race the car lighting (its
// result unused here), then the interior and the cockpit's parts.
void CockpitDrawBody(Guest& g, SceneCockpit* cockpit, SceneModelBlock* block) {
  StackFrame frame(g.ctx, 800);
  if (cockpit->scene->model_set == 1) {
    CarLighting* lighting = At<CarLighting>(frame.Local(80));
    for (Matrix& m : lighting->projections) {
      m.right.w = 1.0f;
      m.up.w = 1.0f;
      m.forward.w = 1.0f;
      m.position.w = 1.0f;
    }
    game::CarLightingGather(g, lighting, Transform(block), 0);
  }
  game::SceneInteriorDraw(g, cockpit->interior, block);
  CockpitDraw(g, &cockpit->points, block);
}

// Tick replay: a car's depth draw into a projector's pass begins, recorded
// through `view_projection` (subtick::TickTags_CasterBegin).
void CasterBegin(const Matrix* view_projection) {
  const Vector* rows[4] = {&view_projection->right, &view_projection->up,
                           &view_projection->forward, &view_projection->position};
  float values[16];
  for (int r = 0; r < 4; r++) {
    values[4 * r] = rows[r]->x;
    values[4 * r + 1] = rows[r]->y;
    values[4 * r + 2] = rows[r]->z;
    values[4 * r + 3] = rows[r]->w;
  }
  subtick::TickTags_CasterBegin(values);
}

// A record drawn, then once more into the cars' shadow map when the shadow
// pass is on: through the shadow view, depth only, under the shadow key.
// (PartsPoints::DrawWithShadow, sub_820E0540, and the same with a world
// matrix, sub_820E0E20.)
void DrawWithShadow(Guest& g, PointRecord* record, CameraPass* pass, Matrix* world) {
  StackFrame frame(g.ctx, 256);
  Draw(g, *record, ViewProjection(pass), world);
  CarScene* scene = Scene();
  CameraPass* shadow = ScenePass(scene->shadow_pass);
  if (!IsPass(shadow) || (scene->draw_options & 0x100u) == 0) {
    return;
  }
  Matrix* product = At<Matrix>(frame.Local(80));
  Matrix* view_projection = At<Matrix>(frame.Local(144));
  renderer::Memcpy(g, AddressOf(view_projection), AddressOf(&shadow->view_projection), 64);  // memcpy
  MatrixMultiply(g, product, &scene->shadow_view, view_projection);
  MatrixCopy(g, view_projection, product);
  u32_be* depth_key = At<u32_be>(kDepthKey);
  u32_be* depth_key2 = At<u32_be>(kDepthKey2);
  scene->saved_depth_key = uint32_t(*depth_key);
  scene->saved_depth_key2 = uint32_t(*depth_key2);
  *depth_key = uint32_t(scene->shadow_key);
  *depth_key2 = uint32_t(scene->shadow_key);
  CasterBegin(view_projection);
  game::CarPartDraw(g, record, view_projection, world, 0, 1);
  subtick::TickTags_CasterEnd();
  *depth_key2 = uint32_t(scene->saved_depth_key2);
  *depth_key = uint32_t(scene->saved_depth_key);
}

// The meters' gauges: a gauge's face record (each with its texture
// provider) when the interior record turns it on; any of the last three
// also draws the shared bezel (record 21).
void MetersDrawFaces(Guest& g, game::InteriorMeters* meters, SceneModelBlock* block,
                     CameraPass* pass) {
  StackFrame frame(g.ctx, 128);  // The original's, so its callees' frames sit where they did.
  auto* record = At<game::InteriorRecord>(meters->group.record);
  PointRecord* records = meters->group.records;
  auto draw_face = [&](PointRecord& face, uint32_t provider) {
    if (PartModel* model = RecordModel(face)) {
      model->model.texture_provider.address = provider;
    }
    Draw(g, face, ViewProjection(pass), Transform(block));
  };
  if (record->Gauge(0).enabled != 0 && RecordModel(records[7]) != nullptr) {
    draw_face(records[7], meters->gauge_providers[0]);
  }
  const int32_t kind = meters->group.unknown_4;
  if (kind == 5) {
    draw_face(records[8], meters->texture_provider);
  } else if (record->Gauge(1).enabled != 0 && RecordModel(records[8]) != nullptr) {
    draw_face(records[8], meters->gauge_providers[1]);
  }
  if (record->Gauge(2).enabled != 0 && RecordModel(records[11]) != nullptr) {
    draw_face(records[11], meters->gauge_providers[2]);
  }
  if (record->Gauge(3).enabled != 0 && RecordModel(records[12]) != nullptr) {
    draw_face(records[12], meters->gauge_providers[3]);
  }
  bool bezel = false;
  if (record->Gauge(4).enabled != 0 && RecordModel(records[15]) != nullptr) {
    draw_face(records[15], meters->gauge_providers[4]);
    bezel = true;
  }
  if (record->Gauge(5).enabled != 0 && RecordModel(records[16]) != nullptr) {
    draw_face(records[16], meters->gauge_providers[5]);
    bezel = true;
  }
  if (record->Gauge(6).enabled != 0 && RecordModel(records[17]) != nullptr) {
    draw_face(records[17], meters->gauge_providers[6]);
    bezel = true;
  }
  if (bezel) {
    Draw(g, records[21], ViewProjection(pass), Transform(block));
  }
}

// InteriorPoints::DrawSeats (sub_820E38B8): with a seat chosen, the seat
// model's shapes at both seat positions (the group's +4 points at them),
// textured by the record's pick; else the stock seats (records 2 and 3).
void InteriorDrawSeats(Guest& g, PointGroup<4>* seats, SceneModelBlock* block, CameraPass* pass) {
  StackFrame frame(g.ctx, 592);
  Matrix* left = At<Matrix>(frame.Local(208));
  Matrix* right = At<Matrix>(frame.Local(144));
  // A seat's world matrix: its position (as a move) through the car's.
  auto seat_world = [&](Matrix* out, uint32_t position, uint32_t product_offset) {
    Matrix* product = At<Matrix>(frame.Local(product_offset));
    *out = Identity();
    vu::VectorFloats(g);
    const v4::Vec4 at = v4::Add(v4::Load(out->position), v4::Load(*At<Vector>(position & ~0xFu)));
    v4::Store(out->position, at);
    game::MatrixMultiply(g, product, out, Transform(block));
    game::MatrixCopy(g, out, product);
  };
  const uint32_t positions = uint32_t(seats->unknown_4);
  seat_world(left, positions, 272);
  seat_world(right, positions + 16, 400);
  auto* record = At<game::InteriorRecord>(seats->record);
  if (record->unknown_100 == 0) {
    Draw(g, seats->records[2], ViewProjection(pass), Transform(block));
    Draw(g, seats->records[3], ViewProjection(pass), Transform(block));
    return;
  }
  seat_world(left, positions, 336);
  seat_world(right, positions + 16, 464);
  record = At<game::InteriorRecord>(seats->record);
  const int32_t pick = int32_t(record->unknown_0[24]);
  const uint32_t texture = record->unknown_100 == 3 && pick == 3 ? 0 : uint32_t(pick);
  game::PartModelSetTexture(At<PartModel>(seats->unknown_8), texture, -1);
  PartModel* seat = At<PartModel>(seats->unknown_8);
  const int32_t shapes = int32_t(seat->model.shape_count);
  for (int32_t shape = 0; shape < shapes; shape++) {
    game::ModelDraw(g, &At<PartModel>(seats->unknown_8)->model, ViewProjection(pass), left,
                    uint32_t(shape), 0);
    game::ModelDraw(g, &At<PartModel>(seats->unknown_8)->model, ViewProjection(pass), right,
                    uint32_t(shape), 0);
  }
}

// The interior's base record, with its depth pass when the scene asks (the
// block's +12).
void DrawInteriorBase(Guest& g, InteriorPoints* points, SceneModelBlock* block, CameraPass* pass) {
  const uint32_t depth_pass = (Scene()->draw_options & 0x2u) != 0 ? uint32_t(block->unknown_0[3]) : 0;
  game::CarPartDraw(g, &points->record_0, ViewProjection(pass), Transform(block), depth_pass, 0);
}

// The steering wheel (group_8512's record by the interior record's pick).
void DrawSteeringWheel(Guest& g, InteriorPoints* points, SceneModelBlock* block, CameraPass* pass) {
  PointGroup<4>* group = &points->group_8512;
  const auto* record = At<game::InteriorRecord>(group->record);
  PointRecord* wheel = guest::Element<PointRecord>(AddressOf(group->records), record->unknown_0[23]);
  Draw(g, *wheel, ViewProjection(pass), Transform(block));
}

// InteriorPoints::DrawFrontEnd (sub_820E3C40): in camera pass 0.
void InteriorDrawFrontEnd(Guest& g, InteriorPoints* points, SceneModelBlock* block) {
  StackFrame frame(g.ctx, 128);  // The original's, so its callees' frames sit where they did.
  CameraPass* pass = At<CameraPass>(game::kCameraPasses);
  DrawInteriorBase(g, points, block, pass);
  InteriorDrawDialFaces(g, &points->dials, block, pass);
  MetersDrawFaces(g, &points->meters, block, pass);
  DrawSteeringWheel(g, points, block, pass);
  InteriorDrawSeats(g, &points->group_9488, block, pass);
  InteriorDrawRollCage(g, &points->group_10464, block, pass);
}

// InteriorPoints::DrawRace (sub_820E4E10): in the scene's pass, with the
// readouts and needles; the steering wheel unless the interior hides it.
void InteriorDrawRace(Guest& g, SceneInterior* interior, SceneModelBlock* block) {
  StackFrame frame(g.ctx, 144);  // The original's, so its callees' frames sit where they did.
  InteriorPoints* points = &interior->points;
  CameraPass* pass = ScenePass(Scene()->current_pass);
  DrawInteriorBase(g, points, block, pass);
  InteriorDrawDialFaces(g, &points->dials, block, pass);
  MetersDrawFaces(g, &points->meters, block, pass);
  InteriorDrawReadouts(g, &points->dials, block, pass);
  subtick::PerFrameLogic_DrawMeterNeedles(g, AddressOf(&points->meters), AddressOf(block),
                                          AddressOf(pass));  // InteriorMeters::DrawNeedles
  if (interior->cockpit_points == 0) {
    DrawSteeringWheel(g, points, block, pass);
  }
  InteriorDrawSeats(g, &points->group_9488, block, pass);
  InteriorDrawRollCage(g, &points->group_10464, block, pass);
}

// TrafficPoints::DrawBody (sub_820E5190): the body records 0 to 3; 2 and 3
// carry the plate textures (flagged as plates while drawn).
void TrafficDrawBody(Guest& g, PointRecord* body, SceneModelBlock* block, CameraPass* pass) {
  StackFrame frame(g.ctx, 144);  // The original's, so its callees' frames sit where they did.
  auto* points = reinterpret_cast<TrafficPoints*>(reinterpret_cast<uint8_t*>(body) - offsetof(TrafficPoints, body));
  for (int i = 0; i < 4; i++) {
    PointRecord& record = body[i];
    if (i == 2 || i == 3) {
      if (RecordModel(record) == nullptr) {
        continue;
      }
      const uint32_t plate = i == 2 ? uint32_t(points->plate_header) : uint32_t(points->plate_header_b);
      RecordModel(record)->unknown_452[1] = plate;  // The texture drawn while flagged as a plate.
      RecordModel(record)->unknown_432 = 1;
      Draw(g, record, ViewProjection(pass), Transform(block));
      RecordModel(record)->unknown_432 = 0;
      continue;
    }
    Draw(g, record, ViewProjection(pass), Transform(block));
  }
}

// TrafficPoints::DrawWindow (sub_820E5258): the windows' glass alpha, then
// body records 4 and 5.
void TrafficDrawWindow(Guest& g, PointRecord* body, SceneModelBlock* block, CameraPass* pass) {
  StackFrame frame(g.ctx, 128);  // The original's, so its callees' frames sit where they did.
  game::PartModelSetPair1002Alpha(RecordModel(body[5]), RecordShape(body[5]), block->unknown_628[1]);
  Draw(g, body[4], ViewProjection(pass), Transform(block));
  Draw(g, body[5], ViewProjection(pass), Transform(block));
}

// A door's kind: 0 swings, else lifts (the car record's +3684, as
// PartsPoints::Find links it).
uint32_t DoorKind(const DoorPoints* door) {
  return At<game::SceneCarRecord>(door->unknown_6080)->unknown_3676[2];
}

// A record's points as matrices: its first four rows (the hinge) and the
// next four (the pivot).
Matrix* HingeMatrix(PointRecord& record) { return At<Matrix>(AddressOf(&record.points[0])); }
Matrix* PivotMatrix(PointRecord& record) { return At<Matrix>(AddressOf(&record.points[4])); }

// An angle held to 0..limit, a NaN taken as 0.
float ClampAngle(float angle, float limit) {
  if (!(angle >= 0.0f)) {
    angle = 0.0f;
  }
  if (!(angle <= limit)) {
    angle = limit;
  }
  return angle;
}
constexpr float kPi = 3.14159274f;  // [0x82002200]

// A part turned about its pivot: identity times the turn (at `turned`),
// then pivot * turn * hinge into `out` (memcpy copies of the record's
// matrices at `hinge_at` and `pivot_at`; the products at `product_at`).
// Offsets are in the caller's frame, as the original's.
void Pivot(Guest& g, StackFrame& frame, PointRecord& record, Matrix* turn, uint32_t turned,
           uint32_t hinge_at, uint32_t pivot_at, uint32_t product_at, Matrix* out) {
  Matrix* turned_matrix = At<Matrix>(frame.Local(turned));
  *turned_matrix = Identity();
  game::MatrixMultiply(g, turned_matrix, turned_matrix, turn);
  Matrix* hinge = At<Matrix>(frame.Local(hinge_at));
  Matrix* pivot = At<Matrix>(frame.Local(pivot_at));
  renderer::Memcpy(g, AddressOf(hinge), AddressOf(HingeMatrix(record)), 64);  // memcpy
  renderer::Memcpy(g, AddressOf(pivot), AddressOf(PivotMatrix(record)), 64);  // memcpy
  Matrix* product = At<Matrix>(frame.Local(product_at));
  game::MatrixMultiply(g, product, pivot, turned_matrix);
  game::MatrixMultiply(g, out, product, hinge);
}

// PartsPoints::DrawBonnet (sub_820E0668): in the front end the bonnet
// opened by the block's angle (about x, 0 to pi), else as it sits.
void PartsDrawBonnet(Guest& g, PointRecord* bonnet, SceneModelBlock* block, CameraPass* pass) {
  StackFrame frame(g.ctx, 512);
  if (bonnet[0].unknown_4 == 0) {
    return;
  }
  if (Scene()->model_set != 0) {
    Draw(g, bonnet[1], ViewProjection(pass), Transform(block));
    return;
  }
  vu::ScalarFloats(g);
  const float angle = ClampAngle(block->unknown_628[3], kPi);
  Matrix* turn = At<Matrix>(frame.Local(336));
  game::MatrixRotationX(turn, double(angle));
  Matrix* world = At<Matrix>(frame.Local(144));
  Matrix* opened = At<Matrix>(frame.Local(208));
  Pivot(g, frame, bonnet[0], turn, 144, 400, 336, 80, opened);
  game::MatrixCopy(g, world, opened);
  Matrix* product = At<Matrix>(frame.Local(272));
  game::MatrixMultiply(g, product, world, Transform(block));
  game::MatrixCopy(g, world, product);
  Draw(g, bonnet[1], ViewProjection(pass), world);
}

// The doors' open draws (sub_820E0810 left, sub_820E0B18 right): a swing
// door turns about y by its angle (the block's door angles, 0 to pi); any
// other kind (the car record's +3684) lifts about x first, then turns, about
// record 1. The panel (record 11), the door's inside (12, or 13 for a lifted
// door) and the window (record 14 plus the door record's pick, under 11)
// drawn with it; the matrix is kept in the door's points.
void DoorDrawOpened(Guest& g, DoorPoints* door, SceneModelBlock* block, CameraPass* pass,
                    bool right) {
  StackFrame frame(g.ctx, 704);
  if (door->records[0].unknown_4 == 0) {
    return;
  }
  vu::ScalarFloats(g);
  const Vector& angles = block->points_656[right ? 1 : 0];
  const float swing = ClampAngle(angles.y, kPi);
  const float lift = ClampAngle(angles.z, kPi);
  const double turn_angle = right ? -double(swing) : double(swing);
  const bool swings = DoorKind(door) == 0;
  Matrix* opened;
  if (swings) {
    Matrix* turn = At<Matrix>(frame.Local(528));
    game::MatrixRotationY(turn, turn_angle);
    opened = At<Matrix>(frame.Local(400));
    Pivot(g, frame, door->records[0], turn, 592, 144, 528, 80, opened);
  } else {
    Matrix* turned = At<Matrix>(frame.Local(464));
    Matrix* turn = At<Matrix>(frame.Local(144));
    *turned = Identity();
    game::MatrixRotationX(turn, -double(lift));
    game::MatrixMultiply(g, turned, turned, turn);
    game::MatrixRotationY(turn, turn_angle);
    game::MatrixMultiply(g, turned, turned, turn);
    Matrix* hinge = At<Matrix>(frame.Local(528));
    Matrix* pivot = At<Matrix>(frame.Local(144));
    renderer::Memcpy(g, AddressOf(hinge), AddressOf(HingeMatrix(door->records[1])), 64);  // memcpy
    renderer::Memcpy(g, AddressOf(pivot), AddressOf(PivotMatrix(door->records[1])), 64);  // memcpy
    Matrix* product = At<Matrix>(frame.Local(336));
    game::MatrixMultiply(g, product, pivot, turned);
    opened = At<Matrix>(frame.Local(208));
    game::MatrixMultiply(g, opened, product, hinge);
  }
  Matrix* world = At<Matrix>(AddressOf(door->points));
  game::MatrixCopy(g, world, opened);
  Matrix* product = At<Matrix>(frame.Local(272));
  game::MatrixMultiply(g, product, world, Transform(block));
  game::MatrixCopy(g, world, product);
  Draw(g, door->records[11], ViewProjection(pass), world);
  const bool lifted = DoorKind(door) != 0;
  Draw(g, door->records[lifted ? 13 : 12], ViewProjection(pass), world);
  const int32_t window = int32_t(At<game::PartsRecord>(door->unknown_6084)->unknown_0[3]);
  if (window < 11) {
    Draw(g, *guest::Element<PointRecord>(AddressOf(door->records), uint32_t(window + 14)),
         ViewProjection(pass), world);
  }
}

// PartsPoints::DrawHeadlightBody (sub_820E0FA0): the pop-up headlights
// turned down about x by their angle: with the block's lights on (+688) its
// light value, at least 0 and at most the parts' own; else the parts' value,
// or 0 with the spot lights or the extra headlights on. The matrix is kept
// in the headlights' points; record 12 drawn with it.
void PartsDrawHeadlightBody(Guest& g, game::HeadlightPoints* lights, SceneModelBlock* block,
                            CameraPass* pass) {
  StackFrame frame(g.ctx, 768);
  if (lights->records[0].unknown_4 == 0) {
    return;
  }
  auto* parts = reinterpret_cast<PartsPoints*>(reinterpret_cast<uint8_t*>(lights) -
                                                offsetof(PartsPoints, headlights));
  Matrix* world = At<Matrix>(AddressOf(lights->points));
  vu::ScalarFloats(g);
  Matrix* opened;
  Matrix* product;
  if (block->unknown_688 != 0) {
    float angle = block->unknown_692[0];
    if (!(angle >= 0.0f)) {
      angle = 0.0f;
    }
    const float most = parts->light_value;
    if (!(most >= angle)) {
      angle = most;
    }
    Matrix* turn = At<Matrix>(frame.Local(528));
    game::MatrixRotationX(turn, -double(angle));
    opened = At<Matrix>(frame.Local(464));
    Pivot(g, frame, lights->records[0], turn, 592, 336, 528, 80, opened);
    product = At<Matrix>(frame.Local(272));
  } else {
    float angle = parts->light_value;
    if (HasFlag(block, kFlagSpotLights) || HasFlag(block, kFlagHeadlightExtra)) {
      angle = 0.0f;
    }
    Matrix* turn = At<Matrix>(frame.Local(336));
    game::MatrixRotationX(turn, -double(angle));
    opened = At<Matrix>(frame.Local(144));
    Pivot(g, frame, lights->records[0], turn, 656, 528, 336, 400, opened);
    product = At<Matrix>(frame.Local(208));
  }
  game::MatrixCopy(g, world, opened);
  game::MatrixMultiply(g, product, world, Transform(block));
  game::MatrixCopy(g, world, product);
  Draw(g, lights->records[12], ViewProjection(pass), world);
}

// a * b + c rounded once from double.
float MulAddRounded(float a, float b, float c) {
  return float(std::fma(double(a), double(b), double(c)));
}
constexpr uint64_t kFlagNoGlow = 0x20;

// The car scene's lamp glow model (its assets' part model at +416).
Model* LampModel() { return &Scene()->assets.part_416.model; }

}  // namespace

namespace game {

// Projector::Matrices (sub_820D1B00): whether a lamp at `point` (in view
// space through `lamp`) faces the camera, and if so its glow's matrices: the
// scale (its size by the lamp's depth, in -3 to 1.5, times how squarely it
// faces) and the projection (a look along the lamp's axis from the point,
// moved back half a unit, through the view's inverse). `headlights` turns
// the axis forward and picks their size curve.
bool LampProjection(Guest& g, CameraPass* camera, Matrix* lamp, Matrix* scale,
                    Matrix* projection, Vector* point, uint32_t headlights) {
  StackFrame frame(g.ctx, 544);
  auto matrix = [&](uint32_t at) { return At<Matrix>(frame.Local(at)); };
  auto vector = [&](uint32_t at) { return At<Vector>(frame.Local(at)); };
  constexpr float kBackward = -1.0f;  // [0x82001BD8]
  vu::ScalarFloats(g);
  Vector* axis = vector(80);
  axis->y = 0.0f;
  axis->z = 0.0f;
  axis->w = 1.0f;
  axis->x = headlights != 0 ? kBackward : 1.0f;
  Matrix* flat = matrix(112);
  game::MatrixCopy(g, flat, lamp);
  flat->forward.z = 0.0f;
  flat->forward.y = 0.0f;
  flat->forward.x = 0.0f;
  Vector* facing_axis = vector(224);
  game::VectorTransform(g, facing_axis, flat, axis);
  vu::VectorFloats(g);
  const float facing = v4::Dot3(v4::Load(*facing_axis), v4::Load(camera->forward));
  *axis = Vector{facing, facing, facing, facing};
  if (facing <= 0.0f) {
    return false;
  }
  Matrix* lamp_view = matrix(304);
  game::MatrixMultiply(g, lamp_view, &camera->view, lamp);
  Vector* at = vector(96);
  game::VectorTransform(g, at, lamp_view, point);
  vu::ScalarFloats(g);
  const float depth = at->z;
  float size = headlights != 0 ? MulAddRounded(depth, 10.0f, 5000.0f)
                               : MulAddRounded(depth, 500.0f, 5000.0f);
  size = size * 0.0002f;
  size = float(double(size) * 1.2);  // [0x82003568], a double
  size = size * (headlights != 0 ? 0.6f : 0.4f);
  if (std::fabs(size) < 0.8f) {
    size = size * 0.8f;
  }
  if (size < -3.0f) {
    size = -3.0f;
  } else if (!(size <= 1.5f)) {
    size = 1.5f;
  }
  Matrix* identity = matrix(112);
  *identity = Identity();
  vu::VectorFloats(g);
  const v4::Vec4 toward = v4::Normalize(v4::Load(*at));
  v4::Store(*axis, toward);
  vu::ScalarFloats(g);
  const float back_x = axis->x * 0.5f;
  const float back_y = axis->y * 0.5f;
  const float back_z = axis->z * 0.5f;
  at->x = at->x - back_x;
  at->y = at->y - back_y;
  at->z = depth - back_z;
  Vector* eye = vector(176);
  Vector* ahead = vector(192);
  Vector* behind = vector(208);
  *eye = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  *ahead = Vector{1.0f, 0.0f, 0.0f, 1.0f};
  *behind = Vector{kBackward, 0.0f, 0.0f, 1.0f};
  Matrix* look = matrix(240);
  game::MatrixLookTo(g, look, eye, headlights != 0 ? ahead : behind, at);
  MatrixMultiplyTranslation(g, look, look, at);
  Matrix* inverse_view = matrix(368);
  game::MatrixInverse(g, inverse_view, &camera->view);
  game::MatrixMultiply(g, projection, inverse_view, look);
  *identity = Identity();
  renderer::Memcpy(g, AddressOf(scale), AddressOf(identity), 64u);  // memcpy
  vu::ScalarFloats(g);
  const float scaled = size * facing;
  scale->forward.z = facing;
  scale->right.x = scaled;
  scale->up.y = scaled;
  return true;
}

}  // namespace game

namespace {

// --- The lamps' glows (tail lights and headlights, the player's and the traffic's) ---

// Flipped before and after the glows are recorded.
constexpr uint32_t kGlowPassWord = 0x826B4DE4;
void FlipGlowPass() {
  u32_be* word = At<u32_be>(kGlowPassWord);
  *word = *word == 0 ? 1u : 0u;
}

// Where each lamp draw keeps its matrices in its frame (the originals'
// offsets; the tail lights' and the headlights' frames differ).
struct GlowLayout {
  uint32_t frame;      // The frame's size.
  uint32_t flags_at;   // SetMaterials' six flags.
  uint32_t scale_at;   // The projector's scale.
  uint32_t world_at;   // The car's rotation, its position cleared.
  uint32_t zero_at;    // The (0, 0, 0, 1) handed to that position.
  uint32_t view_at;    // The light's view-facing matrix's first product.
  uint32_t facing_at;  // The glow's matrix, two products: scale * light * eye offset,
  uint32_t moved_at;
  uint32_t turned_at;  // then scale * view * light.
  bool fades;          // Smaller than 0.5 scale fades the glow (the tail lights).
  uint32_t headlights;  // The projector's direction: 1 ahead, 0 behind.
};
constexpr GlowLayout kTailGlow = {1568, 176, 848, 1168, 176, 976, 912, 1104, 1040, true, 0};
constexpr GlowLayout kHeadGlow = {1552, 160, 1168, 1104, 256, 1040, 976, 848, 912, false, 1};

// The frame's matrices and vectors common to every lamp draw.
constexpr uint32_t kArgsAt = 0;            // MaterialsArgs (stack tail at +96).
constexpr uint32_t kToEyeAt = 160;         // The light to the eye, normalized (w 1).
constexpr uint32_t kColorAt = 272;         // The glow's color (SetMaterials' first vector).
constexpr uint32_t kLightAt = 336;         // The light's matrix.
constexpr uint32_t kMoveAt = 400;          // A move to the light (its position row at +448).
constexpr uint32_t kViewRotationAt = 656;  // The view's rotation transposed.
constexpr uint32_t kLightWorldAt = 720;
constexpr uint32_t kProjectionAt = 1296;   // The projector's other matrix (unused here).
constexpr uint32_t kEyeMoveAt = 1232;      // A move by the eye direction.
constexpr uint32_t kProjectorWorldAt = 1360;

// The lamp model's materials take the glow's color (flag 0 only; the
// change's other words are the frame's, unread).
void SetGlowColor(Guest& g, StackFrame& frame, const GlowLayout& layout, Model* lamp) {
  auto* args = At<game::MaterialsArgs>(frame.Local(kArgsAt));
  args->shared_pair = -1;
  args->category = -1;
  args->guard = -1;
  renderer::Memcpy(g, AddressOf(args->stack_tail), frame.Local(304), 32u);  // memcpy
  const auto* flags = At<guest::be<uint64_t>>(frame.Local(layout.flags_at));
  const auto* color = At<guest::be<uint64_t>>(frame.Local(kColorAt));
  const uint64_t words[7] = {flags[0], flags[1], flags[2], color[0], color[1], color[2], color[3]};
  game::PartModelSetMaterials(g, reinterpret_cast<PartModel*>(lamp), words, args);
}

// One light's glow: the lamp model drawn facing the camera at the light,
// nudged toward the eye, scaled by how much the light faces it (the
// projector says whether it does at all).
void DrawGlow(Guest& g, StackFrame& frame, const GlowLayout& layout, PointRecord& light,
              SceneModelBlock* block, CameraPass* pass, Model* lamp, int32_t shapes) {
  auto matrix = [&](uint32_t at) { return At<Matrix>(frame.Local(at)); };
  auto vector = [&](uint32_t at) { return At<Vector>(frame.Local(at)); };
  Matrix* light_matrix = matrix(kLightAt);
  Matrix* move = matrix(kMoveAt);
  *light_matrix = Identity();
  light_matrix->position = light.points[8];
  game::MatrixMultiply(g, matrix(kLightWorldAt), light_matrix, Transform(block));
  game::MatrixCopy(g, light_matrix, matrix(kLightWorldAt));
  move->position = light_matrix->position;
  game::MatrixMultiply(g, matrix(layout.view_at), matrix(kViewRotationAt), move);
  game::MatrixCopy(g, light_matrix, matrix(layout.view_at));
  Matrix* scale = matrix(layout.scale_at);
  Matrix* world = matrix(layout.world_at);
  *scale = Identity();
  *matrix(kProjectionAt) = Identity();
  *world = Identity();
  game::MatrixCopy(g, world, Transform(block));
  *vector(layout.zero_at) = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  world->position = *vector(layout.zero_at);
  renderer::Memcpy(g, AddressOf(matrix(kProjectorWorldAt)), AddressOf(world), 64u);  // memcpy
  if (!game::LampProjection(g, pass, matrix(kProjectorWorldAt), scale, matrix(kProjectionAt),
                            &move->position, layout.headlights)) {
    return;
  }
  vu::ScalarFloats(g);
  const Vector& at = light_matrix->position;
  const float dz = pass->eye.z - at.z;
  const float dy = pass->eye.y - at.y;
  const float dx = pass->eye.x - at.x;
  Matrix* eye_move = matrix(kEyeMoveAt);
  *eye_move = Identity();
  Vector* to_eye = vector(kToEyeAt);
  to_eye->w = 1.0f;
  const float squared = MulAddRounded(dx, dx, MulAddRounded(dy, dy, dz * dz));
  const float inverse = 1.0f / std::sqrt(squared);
  to_eye->x = dx * inverse;
  to_eye->y = dy * inverse;
  to_eye->z = dz * inverse;
  vu::VectorFloats(g);
  v4::Store(move->position, v4::Add(v4::Load(move->position), v4::Load(*to_eye)));
  eye_move->position = *to_eye;
  move->position.w = 1.0f;
  game::MatrixMultiply(g, matrix(layout.facing_at), scale, light_matrix);
  game::MatrixMultiply(g, matrix(layout.moved_at), matrix(layout.facing_at), eye_move);
  game::MatrixCopy(g, light_matrix, matrix(layout.moved_at));
  game::MatrixMultiply(g, matrix(layout.turned_at), scale, matrix(kViewRotationAt));
  game::MatrixMultiply(g, matrix(784), matrix(layout.turned_at), move);
  game::MatrixCopy(g, light_matrix, matrix(784));
  vu::ScalarFloats(g);
  const bool fade = layout.fades && !(std::fabs(float(scale->right.x)) >= 0.5f);
  for (int32_t shape = 0; shape < shapes; shape++) {
    if (fade) {
      game::PartModelSetAlpha(reinterpret_cast<PartModel*>(lamp), uint32_t(shape),
                              std::fabs(float(matrix(layout.scale_at)->right.x)) * 2.0f);
    }
    game::ModelDraw(g, lamp, ViewProjection(pass), light_matrix, uint32_t(shape), 0);
  }
}

// The glows' set-up and loop: the lamp model (the car scene's +480)
// recolored, then each listed light with a part found. Returns at once
// unless `lit`.
void DrawGlows(Guest& g, StackFrame& frame, const GlowLayout& layout, PointRecord* lights,
               int first, int last, int extra_from, SceneModelBlock* block, CameraPass* pass,
               bool lit) {
  game::MatrixTransposeRotation(g, At<Matrix>(frame.Local(kViewRotationAt)), &pass->view);
  *At<Matrix>(frame.Local(kMoveAt)) = Identity();
  if (!lit) {
    return;
  }
  Model* lamp = LampModel();
  SetGlowColor(g, frame, layout, lamp);
  const int32_t shapes = int32_t(lamp->shape_count);
  for (int k = first; k <= last; k++) {
    if (lights[k].unknown_4 == 0) {
      continue;
    }
    if (k >= extra_from && !HasFlag(block, kFlagHeadlightExtra)) {
      continue;
    }
    DrawGlow(g, frame, layout, lights[k], block, pass, lamp, shapes);
  }
}

// The glows' common words before the loop: the flags (only the color set)
// and the w's the originals write.
void SetGlowWords(StackFrame& frame, const GlowLayout& layout, const Vector& color) {
  u32_be* flags = At<u32_be>(frame.Local(layout.flags_at));
  for (int i = 0; i < 6; i++) {
    flags[i] = i == 0 ? 1u : 0u;
  }
  At<f32_be>(frame.Local(284))[0] = 1.0f;
  At<f32_be>(frame.Local(300))[0] = 1.0f;
  At<f32_be>(frame.Local(316))[0] = 1.0f;
  *At<Vector>(frame.Local(kColorAt)) = color;
}

bool GlowsLit(const SceneModelBlock* block) {
  return HasFlag(block, kFlagHeadlightExtra) ||
         (HasFlag(block, kFlagSpotLights) && !HasFlag(block, kFlagNoGlow));
}

// PartsPoints::DrawTailLights (sub_820DF458): the flagged lamp variants
// (records 8 to 12), the lens (13) with its alpha, then the four lights' red
// glows.
void PartsDrawTailLights(Guest& g, PointRecord* tail, SceneModelBlock* block, CameraPass* pass) {
  StackFrame frame(g.ctx, kTailGlow.frame);
  const uint64_t variant_flags[5] = {kFlagSpotLights, kFlagCabinExtra, kFlagRearExtra,
                                     kFlagLeftOpen, kFlagRightOpen};
  for (int i = 0; i < 5; i++) {
    if (HasFlag(block, variant_flags[i])) {
      Draw(g, tail[8 + i], ViewProjection(pass), Transform(block));
    }
  }
  game::PartModelSetPair1002Alpha(RecordModel(tail[13]), RecordShape(tail[13]), block->unknown_628[2]);
  Draw(g, tail[13], ViewProjection(pass), Transform(block));
  FlipGlowPass();
  *At<Vector>(frame.Local(kToEyeAt)) = Vector{1.0f, 0.0f, 0.0f, 1.0f};
  SetGlowWords(frame, kTailGlow, *At<Vector>(frame.Local(kToEyeAt)));
  DrawGlows(g, frame, kTailGlow, tail, 0, 3, 4, block, pass, GlowsLit(block));
  FlipGlowPass();
}

// TrafficPoints::DrawTailLights (sub_820E56F8): records 9 and 10 by the
// flags, the lens (11), then the red glows with the lights on.
void TrafficDrawTailLights(Guest& g, PointRecord* tail, SceneModelBlock* block, CameraPass* pass) {
  StackFrame frame(g.ctx, kTailGlow.frame);
  if (HasFlag(block, kFlagSpotLights)) {
    Draw(g, tail[9], ViewProjection(pass), Transform(block));
  }
  if (HasFlag(block, kFlagCabinExtra)) {
    Draw(g, tail[10], ViewProjection(pass), Transform(block));
  }
  Draw(g, tail[11], ViewProjection(pass), Transform(block));
  FlipGlowPass();
  *At<Vector>(frame.Local(kToEyeAt)) = Vector{1.0f, 0.0f, 0.0f, 1.0f};
  SetGlowWords(frame, kTailGlow, *At<Vector>(frame.Local(kToEyeAt)));
  const bool lit = HasFlag(block, kFlagSpotLights) && !HasFlag(block, kFlagNoGlow);
  DrawGlows(g, frame, kTailGlow, tail, 0, 3, 4, block, pass, lit);
  FlipGlowPass();
}

// PartsPoints::DrawHeadlights (sub_820E1258): with the headlights found,
// their flagged variants (records 7 to 10) and the lens (11) through the
// pop-up matrix, then the glows of lights 1 to 6 (5 and 6 with the extra
// headlights) in the paint table's beam color (`row`, `column`).
void PartsDrawHeadlights(Guest& g, game::HeadlightPoints* lights, SceneModelBlock* block,
                         CameraPass* pass, uint32_t row, uint32_t column) {
  StackFrame frame(g.ctx, kHeadGlow.frame);
  PointRecord* records = lights->records;
  if (records[0].unknown_4 == 0) {
    return;
  }
  Matrix* world = At<Matrix>(AddressOf(lights->points));
  const uint64_t variant_flags[4] = {kFlagSpotLights, kFlagHeadlightExtra, kFlagLeftOpen,
                                     kFlagRightOpen};
  for (int i = 0; i < 4; i++) {
    if (HasFlag(block, variant_flags[i])) {
      Draw(g, records[7 + i], ViewProjection(pass), world);
    }
  }
  game::PartModelSetPair1002Alpha(RecordModel(records[11]), RecordShape(records[11]),
                                  block->unknown_628[2]);
  Draw(g, records[11], ViewProjection(pass), world);
  FlipGlowPass();
  Vector* color = At<Vector>(frame.Local(256));
  At<f32_be>(frame.Local(284))[0] = 1.0f;
  At<f32_be>(frame.Local(300))[0] = 1.0f;
  At<f32_be>(frame.Local(316))[0] = 1.0f;
  u32_be* flags = At<u32_be>(frame.Local(kHeadGlow.flags_at));
  for (int i = 1; i < 6; i++) {
    flags[i] = 0;
  }
  game::PaintTableVector(color, row, column);
  flags[0] = 1;
  *At<Vector>(frame.Local(kColorAt)) = *color;
  DrawGlows(g, frame, kHeadGlow, records, 1, 6, 5, block, pass, GlowsLit(block));
  FlipGlowPass();
}

// TrafficPoints::DrawHeadlights (sub_820E5DC8): record 5 with the lights on,
// the lens (6) with its alpha, then white glows of lights 0 to 3.
void TrafficDrawHeadlights(Guest& g, PointRecord* lights, SceneModelBlock* block, CameraPass* pass) {
  StackFrame frame(g.ctx, kHeadGlow.frame);
  if (HasFlag(block, kFlagSpotLights)) {
    Draw(g, lights[5], ViewProjection(pass), Transform(block));
  }
  game::PartModelSetPair1002Alpha(RecordModel(lights[6]), RecordShape(lights[6]), block->unknown_628[2]);
  Draw(g, lights[6], ViewProjection(pass), Transform(block));
  FlipGlowPass();
  constexpr GlowLayout kTrafficHeadGlow = {1552, 176, 1168, 1104, 176, 1040, 976, 848, 912, false, 1};
  *At<Vector>(frame.Local(kToEyeAt)) = Vector{1.0f, 1.0f, 1.0f, 1.0f};
  SetGlowWords(frame, kTrafficHeadGlow, *At<Vector>(frame.Local(kToEyeAt)));
  const bool lit = HasFlag(block, kFlagSpotLights) && !HasFlag(block, kFlagNoGlow);
  DrawGlows(g, frame, kTrafficHeadGlow, lights, 0, 3, 4, block, pass, lit);
  FlipGlowPass();
}

// TrafficPoints::Draw (sub_820E6410): in the scene's pass, the body, two
// lights' fixed records (headlight 4, tail light 8), the windows, then the
// lamps.
void TrafficDraw(Guest& g, TrafficPoints* points, SceneModelBlock* block) {
  StackFrame frame(g.ctx, 144);
  CameraPass* pass = ScenePass(Scene()->current_pass);
  TrafficDrawBody(g, points->body, block, pass);
  Draw(g, points->headlights[4], ViewProjection(pass), Transform(block));
  Draw(g, points->tail_lights[8], ViewProjection(pass), Transform(block));
  TrafficDrawWindow(g, points->body, block, pass);
  TrafficDrawHeadlights(g, points->headlights, block, pass);
  TrafficDrawTailLights(g, points->tail_lights, block, pass);
}

// --- The body's shadows and the body draws ---


// PartsPoints::DrawShadows (sub_820E1950): the shadow shapes (records 0 and
// 3, both alpha kinds) into the shadow passes' depth: the ground pass's,
// the body pass's, and in a race once per lit light (the first three, by
// options 0x20, 0x40, 0x80) through that light's projection. Each swaps the
// depth keys for the pass's key.
void PartsDrawShadows(Guest& g, PointRecord* shadows, SceneModelBlock* block) {
  StackFrame frame(g.ctx, 1808);
  auto matrix = [&](uint32_t at) { return At<Matrix>(frame.Local(at)); };
  CarLighting* lighting = At<CarLighting>(frame.Local(1040));
  for (Matrix& m : lighting->projections) {
    m.right.w = 1.0f;
    m.up.w = 1.0f;
    m.forward.w = 1.0f;
    m.position.w = 1.0f;
  }
  CarScene* scene = Scene();
  if (scene->model_set == 1) {
    game::CarLightingGather(g, lighting, Transform(block), 1);
    scene = Scene();
  }
  if (shadows[0].unknown_4 == 0 || shadows[3].unknown_4 == 0) {
    return;
  }
  Model* model = &At<PartModel>(shadows[0].unknown_4)->model;
  Matrix* world = matrix(80);
  renderer::Memcpy(g, AddressOf(world), AddressOf(Transform(block)), 64u);  // memcpy
  // The scene's pass and key words from +5024 (the current pass) on.
  auto words = [scene](uint32_t i) -> uint32_t {
    return *guest::Element<u32_be>(AddressOf(&scene->current_pass), i);
  };
  const uint32_t options = scene->draw_options;
  u32_be* depth_key = At<u32_be>(kDepthKey);
  u32_be* depth_key2 = At<u32_be>(kDepthKey2);
  // Both shadow shapes, both alpha kinds, through `view_projection` at `world`s.
  auto draw = [&](Matrix* view_projection, Matrix* const worlds[4]) {
    const uint32_t shapes[2] = {RecordShape(shadows[0]), RecordShape(shadows[3])};
    for (int i = 0; i < 4; i++) {
      game::ModelDrawShapeDepth(g, model, view_projection, worlds[i], shapes[i / 2], uint8_t(i % 2),
                                0, 0);
    }
  };
  auto with_key = [&](uint32_t key, auto&& body) {
    scene->saved_depth_key2 = uint32_t(*depth_key2);
    *depth_key = key;
    *depth_key2 = key;
    body();
    *depth_key2 = uint32_t(scene->saved_depth_key2);
    *depth_key = uint32_t(scene->saved_depth_key);
  };
  uint32_t saved;
  CameraPass* ground = ScenePass(words(1));
  if (IsPass(ground) && (options & 0x4u) != 0) {
    Matrix* view_projection = matrix(976);
    renderer::Memcpy(g, AddressOf(view_projection), AddressOf(&ground->view_projection), 64u);  // memcpy
    scene->saved_depth_key = uint32_t(*depth_key);
    Matrix* const worlds[4] = {world, world, world, world};
    with_key(words(8), [&] { draw(view_projection, worlds); });
    saved = scene->saved_depth_key;
  } else {
    saved = *depth_key;
  }
  CameraPass* body = ScenePass(words(2));
  if (!IsPass(body)) {
    return;
  }
  Matrix* view_projection = matrix(144);
  renderer::Memcpy(g, AddressOf(view_projection), AddressOf(&body->view_projection), 64u);  // memcpy
  if ((options & 0x10u) != 0) {
    scene->saved_depth_key = saved;
    Matrix* const worlds[4] = {world, world, world, world};
    with_key(words(9), [&] { draw(view_projection, worlds); });
    saved = scene->saved_depth_key;
  }
  // Each lit light: its option, its key, and where its four products go.
  struct LightShadow {
    uint32_t option;
    uint32_t products[4];
  };
  static constexpr LightShadow kLights[3] = {{0x20, {592, 336, 720, 464}},
                                             {0x40, {912, 208, 848, 272}},
                                             {0x80, {400, 528, 656, 784}}};
  for (int k = 0; k < 3; k++) {
    if (lighting->lit[k] == 0 || (options & kLights[k].option) == 0) {
      continue;
    }
    scene->saved_depth_key = saved;
    with_key(words(10 + k), [&] {
      const uint32_t shapes[2] = {RecordShape(shadows[0]), RecordShape(shadows[3])};
      for (int i = 0; i < 4; i++) {
        Matrix* product = matrix(kLights[k].products[i]);
        game::MatrixMultiply(g, product, world, &lighting->projections[k]);
        game::ModelDrawShapeDepth(g, model, view_projection, product, shapes[i / 2],
                                  uint8_t(i % 2), 0, 0);
      }
    });
    saved = scene->saved_depth_key;
  }
}

// The SceneParts the parts' points belong to.
game::SceneParts* PartsOwner(PartsPoints* parts) {
  return reinterpret_cast<game::SceneParts*>(reinterpret_cast<uint8_t*>(parts) -
                                             offsetof(game::SceneParts, points));
}
// The parts' record words the body draws pass on (its +56 the lights'
// variant, +32 the headlights' paint column) and the car record's paint row.
uint32_t LightsVariant(const game::SceneParts* owner) {
  return At<game::PartsRecord>(owner->record_address)->unknown_56;
}
uint32_t HeadlightColumn(const game::SceneParts* owner) {
  return At<game::PartsRecord>(owner->record_address)->unknown_0[8];
}
uint32_t HeadlightRow(const game::SceneParts* owner) {
  return uint32_t(At<game::SceneCarRecord>(owner->car_record)->unknown_0);
}

// PartsPoints::DrawFrontEnd (sub_820E2010): every body part in camera pass
// 0, the doors and bonnet opened by their angles.
void PartsDrawFrontEnd(Guest& g, PartsPoints* parts, SceneModelBlock* block) {
  StackFrame frame(g.ctx, 240);
  CameraPass* pass = At<CameraPass>(game::kCameraPasses);
  game::SceneParts* owner = PartsOwner(parts);
  Matrix* world = Transform(block);
  auto draw = [&](PointRecord& record) { Draw(g, record, ViewProjection(pass), world); };
  draw(parts->cooler);
  PartsDrawEngine(g, parts->engine, block, pass);
  draw(parts->mufflers.records[4]);
  PartsDrawFrontBumper(g, parts, block, pass);
  PartsDrawBonnet(g, parts->bonnet, block, pass);
  PartsDrawFendersBody(g, parts->fenders, block, pass);
  draw(parts->cabin[4]);
  DoorDrawOpened(g, &parts->left_door, block, pass, false);
  DoorDrawOpened(g, &parts->right_door, block, pass, true);
  draw(parts->side_skirts);
  // The doors' mirrors with the doors' matrices.
  Matrix* door = At<Matrix>(frame.Local(80));
  renderer::Memcpy(g, AddressOf(door), AddressOf(parts->left_door.points), 64u);  // memcpy
  DrawWithShadow(g, &parts->unknown_23760, pass, door);
  renderer::Memcpy(g, AddressOf(door), AddressOf(parts->right_door.points), 64u);  // memcpy
  DrawWithShadow(g, &parts->unknown_24000, pass, door);
  PartsDrawRearBumper(g, parts, block, pass);
  DrawWithShadow(g, &parts->rear_spoiler[0], pass, world);
  PartsDrawHeadlightBody(g, &parts->headlights, block, pass);
  draw(parts->tail_lights[14]);
  const bool doors_closed = block->unknown_724[1] == 0;
  if (doors_closed) {
    PartsDrawDoorWindows(g, &parts->left_door, block, pass, 2, block->unknown_628[0]);
    PartsDrawDoorWindows(g, &parts->right_door, block, pass, 2, block->unknown_628[0]);
  }
  if (HasFlag(block, kFlagCabinExtra)) {
    draw(parts->rear_spoiler[2]);
  }
  PartsDrawCabinWindow02(g, parts->cabin, block, pass);
  if (block->unknown_724[1] == 0) {
    PartsDrawDoorWindows(g, &parts->left_door, block, pass, 4, block->unknown_628[1]);
    PartsDrawDoorWindows(g, &parts->right_door, block, pass, 4, block->unknown_628[1]);
  }
  PartsDrawCabinWindow01(g, parts->cabin, block, pass);
  PartsDrawFenderLights(g, parts->fenders, block, pass, LightsVariant(owner));
  if (HasFlag(block, kFlagCabinExtra)) {
    draw(parts->rear_spoiler[1]);
  }
  PartsDrawLeftDoorPanel(g, &parts->left_door, block, pass);
  PartsDrawRightDoorPanel(g, &parts->right_door, block, pass);
  PartsDrawFrontBumperLights(g, parts->front_bumper, block, pass,
                             LightsVariant(owner));
  PartsDrawTailLights(g, parts->tail_lights, block, pass);
  PartsDrawRearBumperLights(g, parts->rear_bumper, block, pass);
  PartsDrawHeadlights(g, &parts->headlights, block, pass, HeadlightRow(owner),
                      HeadlightColumn(owner));
}

// PartsPoints::DrawRace (sub_820E2328): the shadows, then the body in the
// scene's pass (the doors and bonnet as they sit).
void PartsDrawRace(Guest& g, PartsPoints* parts, SceneModelBlock* block) {
  StackFrame frame(g.ctx, 176);
  CameraPass* pass = ScenePass(Scene()->current_pass);
  game::SceneParts* owner = PartsOwner(parts);
  Matrix* world = Transform(block);
  auto draw = [&](PointRecord& record) { Draw(g, record, ViewProjection(pass), world); };
  PartsDrawShadows(g, parts->shadows, block);
  draw(parts->cooler);
  PartsDrawEngine(g, parts->engine, block, pass);
  draw(parts->mufflers.records[4]);
  PartsDrawFrontBumper(g, parts, block, pass);
  PartsDrawBonnet(g, parts->bonnet, block, pass);
  PartsDrawFendersBody(g, parts->fenders, block, pass);
  draw(parts->cabin[4]);
  draw(parts->side_skirts);
  PartsDrawDoorsBody(g, parts, block, pass);
  DrawWithShadow(g, &parts->unknown_24240, pass, world);
  PartsDrawRearBumper(g, parts, block, pass);
  DrawWithShadow(g, &parts->rear_spoiler[0], pass, world);
  PartsDrawHeadlightBody(g, &parts->headlights, block, pass);
  draw(parts->tail_lights[14]);
  if (HasFlag(block, kFlagCabinExtra)) {
    draw(parts->rear_spoiler[2]);
  }
  PartsDrawCabinWindow02(g, parts->cabin, block, pass);
  PartsDrawCabinWindow01(g, parts->cabin, block, pass);
  PartsDrawDoorsWindows(g, parts, block, pass);
  PartsDrawFenderLights(g, parts->fenders, block, pass, LightsVariant(owner));
  if (HasFlag(block, kFlagCabinExtra)) {
    draw(parts->rear_spoiler[1]);
  }
  PartsDrawHeadlights(g, &parts->headlights, block, pass, HeadlightRow(owner),
                      HeadlightColumn(owner));
  PartsDrawFrontBumperLights(g, parts->front_bumper, block, pass,
                             LightsVariant(owner));
  PartsDrawTailLights(g, parts->tail_lights, block, pass);
  PartsDrawRearBumperLights(g, parts->rear_bumper, block, pass);
}

}  // namespace

namespace game {

// SceneInterior::Draw (sub_820E4FE0): the interior by the scene's model set,
// then its accessory (re-textured in the front end when the pick changed).
void SceneInteriorDraw(Guest& g, SceneInterior* interior, SceneModelBlock* block) {
  StackFrame frame(g.ctx, 112);  // The original's, so its callees' frames sit where they did.
  uint32_t accessory = 0;
  if (interior->accessory_word != 0) {
    const auto* set = At<game::Accessories>(AccessoriesGet());
    const int32_t pick = interior->record.accessory;
    if (pick != 3) {
      const uint32_t entry = *guest::Element<u32_be>(AddressOf(set->entries), uint32_t(pick));
      accessory = entry != 0 ? AddressOf(&At<game::AccessoryEntry>(entry)->accessory) : 0;
    }
  }
  const uint32_t model_set = interior->scene->model_set;
  if (model_set == 0) {
    InteriorDrawFrontEnd(g, &interior->points, block);
    if (accessory == 0) {
      return;
    }
    if (At<game::Accessory>(accessory)->unknown_1040 != interior->record.unknown_116) {
      game::AccessorySetTexture(g, guest::At<game::Accessory>(accessory),
                                uint32_t(interior->record.unknown_116), -1);  // Accessory::SetTexture
    }
  } else if (model_set == 1) {
    InteriorDrawRace(g, interior, block);
    if (accessory == 0) {
      return;
    }
  } else {
    return;
  }
  CameraPass* pass = ScenePass(Scene()->current_pass);
  game::AccessoryDraw(g, guest::At<game::Accessory>(accessory), AddressOf(pass));  // Accessory::Draw
}

}  // namespace game

// --- The wheels' draws (WheelPoints) ---

namespace {

using game::BrakePoints;
using game::RimPoints;
using game::TirePoints;
using game::WheelsRecord;
using guest::i32_be;

constexpr float kOne = 1.0f;          // 0x82000A20
constexpr float kZero = 0.0f;         // 0x82000A24
constexpr float kMirrorZ = -1.0f;     // 0x82001BD8
constexpr float kDegrees = 0.0174532924f;  // 0x82002920: radians in a degree
constexpr float kHalfTurn = 180.0f;   // 0x82002C14
constexpr float kInch = 25.4f;        // 0x82002CEC: millimeters
constexpr float kTwinSpacing = 3.0f;  // 0x820021A4
constexpr float kMillimeter = 0.001f;  // 0x820029B0: meters
constexpr float kCaliperStep = 1.0f / 9.0f;  // 0x82006614

// The wheels record's kinds: 2 draws no ground shadow, 3 has no tire sizes
// (probably the traffic cars' records).
constexpr uint32_t kNoGroundShadow = 2;
constexpr uint32_t kNoTireSizes = 3;

// A whole number as the game converts it (to 64 bits, then to float).
float ToFloat(int32_t value) { return float(double(int64_t(value))); }

const WheelsRecord& RecordOf(uint32_t address) { return *At<WheelsRecord>(address); }
// Nonzero: the wheels' meshes weren't morphed at the set-up, so the draws
// morph them (Model::MorphShape) each frame.
bool MorphsOff(const WheelsRecord& record) { return record.unknown_4[1] != 0; }
// The car's brake level (the record's +68): 4 and up draw the big discs.
int32_t BrakeLevel(const WheelsRecord& record) { return int32_t(record.unknown_68[0]); }

// The matrices of a wheel draw: each at the original's offset in its frame
// (the native multiply takes them by guest address, the part draws hand them
// on).
class WheelFrame {
 public:
  WheelFrame(Guest& g, uint32_t bytes) : g_(g), frame_(g.ctx, bytes) {}
  Matrix* operator()(uint32_t offset) const { return At<Matrix>(frame_.Local(offset)); }
  uint32_t Local(uint32_t offset) const { return frame_.Local(offset); }

  // The factors multiplied left to right, each product into the next of
  // `products`; the last product copied to `out`.
  void Product(Matrix* out, std::initializer_list<const Matrix*> factors,
               std::initializer_list<uint32_t> products) const {
    const Matrix* left = *factors.begin();
    auto at = products.begin();
    for (auto right = factors.begin() + 1; right != factors.end(); ++right, ++at) {
      Matrix* product = (*this)(*at);
      game::MatrixMultiply(g_, product, left, *right);
      left = product;
    }
    game::MatrixCopy(g_, out, left);
  }

 private:
  Guest& g_;
  StackFrame frame_;
};

// The pose block's wheel matrices, by wheel (0 front left, 1 front right, 2
// rear left, 3 rear right): where it's mounted and its spin.
const Matrix* Mount(const SceneModelBlock* block, int wheel) {
  return At<Matrix>(AddressOf(&block->points_80[4 * wheel]));
}
const Matrix* Spin(const SceneModelBlock* block, int wheel) {
  return At<Matrix>(AddressOf(&block->points_336[4 * wheel]));
}
// The block's +732 clear: the parts sit at the car's tire positions.
bool AtTirePositions(const SceneModelBlock* block) { return block->unknown_724[2] == 0; }
// The block's +592 set: a twin wheel beside each rear one (probably a
// truck's), out by the record's offset.
bool HasTwins(const SceneModelBlock* block) { return block->unknown_592 != 0; }

// A matrix's position (0, 0, 0, 1), moved to the tire position when the block
// asks for it.
void PlaceAt(Guest& g, Matrix* m, const SceneModelBlock* block, const Vector& point) {
  vu::ScalarFloats(g);
  m->position = Vector{kZero, kZero, kZero, kOne};
  if (AtTirePositions(block)) {
    vu::VectorFloats(g);
    v4::Store(m->position, v4::Add(v4::Load(m->position), v4::Load(point)));
  }
}
// The same for a matrix still the identity (its position already 0, 0, 0, 1).
void MoveTo(Guest& g, Matrix* m, const SceneModelBlock* block, const Vector& point) {
  if (AtTirePositions(block)) {
    vu::VectorFloats(g);
    v4::Store(m->position, v4::Add(v4::Load(m->position), v4::Load(point)));
  }
}

// The twin's place: x out by the record's rear offset (whole inches, three
// times over, in meters).
void MoveToTwin(Guest& g, Matrix* m, const WheelsRecord& record) {
  vu::ScalarFloats(g);
  const float inches = ToFloat(record.unknown_56.unknown_0);
  const float offset = (inches * kInch) * kTwinSpacing;
  m->position.x = float(std::fma(double(offset), double(kMillimeter), double(float(m->position.x))));
}

// The other side's turn: the identity turned half a turn about y.
void HalfTurn(Guest& g, const WheelFrame& m, Matrix* turn, uint32_t scratch) {
  *turn = Identity();
  game::MatrixRotationY(m(scratch), double(kPi));
  game::MatrixMultiply(g, turn, turn, m(scratch));
}

// The other side's mirror: the identity with z flipped.
void Mirror(Matrix* m) {
  *m = Identity();
  m->forward.z = kMirrorZ;
}

// The record once more into the ground shadow pass's depth (not for kind 2
// records): through a copy of the pass's view-projection at `copy_at`, under
// the pass's key. A twin's goes through the camera's view-projection (the
// game's slip, kept).
void DrawGroundShadow(Guest& g, const WheelFrame& m, CarScene* scene, PointRecord& record,
                      uint32_t wheels_record, Matrix* world, Matrix* twin, Matrix* camera,
                      uint32_t copy_at) {
  if (RecordOf(wheels_record).unknown_0 == kNoGroundShadow) {
    return;
  }
  CameraPass* pass = guest::Element<CameraPass>(game::kCameraPasses, scene->ground_shadow_pass);
  if (pass->enabled == 0 || (scene->draw_options & 0x4u) == 0) {
    return;
  }
  Matrix* view_projection = m(copy_at);
  renderer::Memcpy(g, AddressOf(view_projection), AddressOf(&pass->view_projection), 64u);  // memcpy
  u32_be* depth_key = At<u32_be>(kDepthKey);
  u32_be* depth_key2 = At<u32_be>(kDepthKey2);
  const uint32_t key = scene->ground_shadow_key;
  scene->saved_depth_key = uint32_t(*depth_key);
  scene->saved_depth_key2 = uint32_t(*depth_key2);
  *depth_key = key;
  *depth_key2 = key;
  CasterBegin(view_projection);
  game::CarPartDraw(g, &record, view_projection, world, 0, 1);
  if (twin != nullptr) {
    CasterBegin(camera);
    game::CarPartDraw(g, &record, camera, twin, 0, 1);
  }
  subtick::TickTags_CasterEnd();
  *depth_key2 = uint32_t(scene->saved_depth_key2);
  *depth_key = uint32_t(scene->saved_depth_key);
}

// --- Tires ---

// WheelPoints::DrawTire (sub_820E86D0): the end's two tires (record 0), each
// through its spin, mount, tire position and the car's transform (the second
// turned half a turn about y), with their twins and ground shadows.
void TireDraw(Guest& g, TirePoints* tire, CameraPass* pass, SceneModelBlock* block) {
  WheelFrame m(g, 2032);
  Matrix* offset = m(160);
  Matrix* world = m(224);
  Matrix* twin = m(288);
  *offset = Identity();
  *world = Identity();
  *twin = Identity();
  MoveTo(g, offset, block, tire->points[0]);
  const bool front = tire->unknown_300 != 0;
  const Matrix* transform = Transform(block);
  const WheelsRecord& record = RecordOf(tire->unknown_0[2]);
  if (front) {
    m.Product(world, {Spin(block, 0), Mount(block, 0), offset, transform}, {992, 480, 1504});
  } else {
    m.Product(world, {Spin(block, 2), Mount(block, 2), offset, transform}, {608, 1248, 736});
    if (HasTwins(block)) {
      MoveToTwin(g, offset, record);
      m.Product(twin, {Spin(block, 2), Mount(block, 2), offset, transform}, {1696, 864, 1376});
    }
  }
  Matrix* view_projection = ViewProjection(pass);
  PointRecord& part = tire->records[0];
  auto draw = [&] {
    game::CarPartDraw(g, &part, view_projection, world, 0, 0);
    if (HasTwins(block)) {
      game::CarPartDraw(g, &part, view_projection, twin, 0, 0);
    }
  };
  draw();
  CarScene* scene = Scene();
  auto shadow = [&](uint32_t copy_at) {
    DrawGroundShadow(g, m, scene, part, tire->unknown_0[2], world, HasTwins(block) ? twin : nullptr,
                     view_projection, copy_at);
  };
  shadow(1760);

  Matrix* turn = m(1056);
  HalfTurn(g, m, turn, 80);
  PlaceAt(g, offset, block, tire->points[1]);
  if (front) {
    m.Product(world, {turn, Spin(block, 1), Mount(block, 1), offset, transform}, {352, 1632, 1120, 416});
  } else {
    m.Product(world, {turn, Spin(block, 3), Mount(block, 3), offset, transform}, {544, 672, 800, 928});
    if (HasTwins(block)) {
      MoveToTwin(g, offset, record);
      m.Product(twin, {turn, Spin(block, 3), Mount(block, 3), offset, transform},
                {1184, 1312, 1440, 1568});
    }
  }
  draw();
  shadow(1824);
}

// The tire's sizes on every rim and its morph weights for the record's rim
// (or the car's stock rim plus the record's step for the end).
void TireMorphFor(Guest& g, TirePoints* tire, const WheelsRecord& record) {
  const bool front = tire->unknown_300 != 0;
  const game::Record12& spec = front ? record.unknown_44 : record.unknown_56;
  int32_t rim;
  if (spec.unknown_0 != -1) {
    game::FillTireSizes(g, tire->sizes, int32_t(spec.unknown_0), &spec.unknown_4,
                        double(float(spec.unknown_8)));
    rim = spec.unknown_0;
  } else {
    const uint32_t step = front ? record.unknown_68[1] : record.unknown_68[2];
    const uint32_t car = *At<u32_be>(tire->unknown_0[1]);  // CarWheels by car number: its rim
    rim = int32_t(uint32_t(game::tables::kCarWheels[car].rim) + step);
  }
  game::TireMorphWeights(g, rim, tire->sizes, tire->unknown_328, &tire->unknown_352[0],
                         &tire->unknown_352[1]);
}

// A mesh morphed for this draw (Morph::SetUp, then Model::MorphShape) with the
// morph at the frame's `morph_at`.
void MorphShape(Guest& g, const WheelFrame& m, uint32_t model, int32_t mesh, uint32_t morph_at,
                uint32_t targets, uint32_t weights, uint32_t count) {
  game::MorphSetUp(g, guest::At<game::Model>(model), guest::At<game::Morph>(m.Local(morph_at)), mesh,
                   At<guest::i32_be>(targets), At<guest::f32_be>(weights), count);  // Morph::SetUp
  game::ModelMorphShape(g, At<game::Model>(model), At<game::Morph>(m.Local(morph_at)), mesh);                          // Model::MorphShape
}

// WheelPoints::DrawTireMorphed (sub_820E8F00): the tire morphed toward its
// five targets for the rim (its sizes and weights worked out again, kind 3
// records aside), then the end's two tires as DrawTire draws them, without
// twins.
void TireDrawMorphed(Guest& g, TirePoints* tire, CameraPass* pass, SceneModelBlock* block) {
  WheelFrame m(g, 1632);
  Matrix* offset = m(160);
  Matrix* world = m(224);
  *offset = Identity();
  *world = Identity();
  const WheelsRecord& record = RecordOf(tire->unknown_0[2]);
  if (record.unknown_0 != kNoTireSizes) {
    TireMorphFor(g, tire, record);
  }
  PointRecord& part = tire->records[0];
  MorphShape(g, m, part.unknown_4, part.unknown_228, 1376, AddressOf(tire->unknown_304),
             AddressOf(tire->unknown_328), TirePoints::kMorphTargets);
  MoveTo(g, offset, block, tire->points[0]);
  const bool front = tire->unknown_300 != 0;
  const Matrix* transform = Transform(block);
  if (front) {
    m.Product(world, {Spin(block, 0), Mount(block, 0), offset, transform}, {1056, 416, 928});
  } else {
    m.Product(world, {Spin(block, 2), Mount(block, 2), offset, transform}, {544, 1120, 672});
  }
  Matrix* view_projection = ViewProjection(pass);
  game::CarPartDraw(g, &part, view_projection, world, 0, 0);
  CarScene* scene = Scene();
  DrawGroundShadow(g, m, scene, part, tire->unknown_0[2], world, nullptr, view_projection, 1312);

  Matrix* turn = m(1184);
  HalfTurn(g, m, turn, 80);
  PlaceAt(g, offset, block, tire->points[1]);
  if (front) {
    m.Product(world, {turn, Spin(block, 1), Mount(block, 1), offset, transform}, {288, 800, 992, 352});
  } else {
    m.Product(world, {turn, Spin(block, 3), Mount(block, 3), offset, transform}, {480, 608, 736, 864});
  }
  game::CarPartDraw(g, &part, view_projection, world, 0, 0);
  DrawGroundShadow(g, m, scene, part, tire->unknown_0[2], world, nullptr, view_projection, 1248);
}

// --- Rims ---

// The rim's offset matrix for one side: at the tire position, z moved out
// (first side) or in (second) by the tire's half width offset.
void RimOffset(Guest& g, Matrix* offset, const RimPoints* rim, const SceneModelBlock* block, int side) {
  if (side == 0) {
    MoveTo(g, offset, block, rim->points[0]);
    vu::ScalarFloats(g);
    offset->position.z = float(offset->position.z) + float(rim->half_width_offset);
  } else {
    PlaceAt(g, offset, block, rim->points[1]);
    vu::ScalarFloats(g);
    offset->position.z = float(offset->position.z) - float(rim->half_width_offset);
  }
}

// Rim A's records 2, 4, 5 and 6 (the spokes and the rest) drawn at `world`;
// record 0 (the face) drawn by the caller.
void RimADrawParts(Guest& g, RimPoints* rim, Matrix* view_projection, Matrix* world) {
  for (int i : {2, 4, 5, 6}) {
    game::CarPartDraw(g, &rim->records[i], view_projection, world, 0, 0);
  }
}

// The second side of rim A: its parts mirrored in z (culling flipped for
// them), its face (record 0) turned half a turn instead.
void RimADrawSecondSide(Guest& g, RimPoints* rim, Matrix* view_projection, Matrix* mirrored,
                        Matrix* turned) {
  PartModel* model = RecordModel(rim->records[0]);
  game::PartModelFlipCulling(model);
  RimADrawParts(g, rim, view_projection, mirrored);
  game::PartModelFlipCulling(RecordModel(rim->records[0]));
  game::CarPartDraw(g, &rim->records[0], view_projection, turned, 0, 0);
}

// WheelPoints::DrawRimA (sub_820E9610): the end's two rims; the first at the
// tire position out by the half width, the second mirrored (its face turned).
void RimADraw(Guest& g, RimPoints* rim, CameraPass* pass, SceneModelBlock* block) {
  WheelFrame m(g, 2016);
  Matrix* world = m(160);
  Matrix* offset = m(224);
  *offset = Identity();
  const Matrix* transform = Transform(block);
  game::MatrixCopy(g, world, transform);
  RimOffset(g, offset, rim, block, 0);
  const bool front = rim->unknown_12 != 0;
  if (front) {
    m.Product(world, {Spin(block, 0), Mount(block, 0), offset, transform}, {992, 1120, 480});
  } else {
    m.Product(world, {Spin(block, 2), Mount(block, 2), offset, transform}, {1504, 608, 1248});
  }
  Matrix* view_projection = ViewProjection(pass);
  RimADrawParts(g, rim, view_projection, world);
  game::CarPartDraw(g, &rim->records[0], view_projection, world, 0, 0);

  Matrix* turned = m(1824);
  Matrix* mirror = m(1760);
  Matrix* turn = m(1696);
  *turned = Identity();
  Mirror(mirror);
  HalfTurn(g, m, turn, 80);
  RimOffset(g, offset, rim, block, 1);
  if (front) {
    m.Product(world, {mirror, Spin(block, 1), Mount(block, 1), offset, transform}, {736, 1632, 864, 1376});
    m.Product(turned, {turn, Spin(block, 1), Mount(block, 1), offset, transform}, {288, 1568, 352, 416});
  } else {
    m.Product(world, {mirror, Spin(block, 3), Mount(block, 3), offset, transform}, {544, 672, 800, 928});
    m.Product(turned, {turn, Spin(block, 3), Mount(block, 3), offset, transform},
              {1056, 1184, 1312, 1440});
  }
  RimADrawSecondSide(g, rim, view_projection, world, turned);
}

// One of a rim's pairs morphed toward its second mesh by the tire's rim weight
// (the target and weight words on the frame).
void RimMorphPair(Guest& g, const WheelFrame& m, uint32_t model, const RimPoints* rim, int pair,
                  uint32_t target_at, uint32_t weight_at, uint32_t morph_at) {
  vu::ScalarFloats(g);
  *At<f32_be>(m.Local(weight_at)) = float(rim->morph_weight);
  *At<i32_be>(m.Local(target_at)) = rim->records[2 * pair + 1].unknown_228;
  MorphShape(g, m, model, rim->records[2 * pair].unknown_228, morph_at, m.Local(target_at),
             m.Local(weight_at), 1);
}

// WheelPoints::DrawRimAMorphed (sub_820E9D30): the rim's two pairs morphed (the
// first only when record 0 has a model; both with record 0's model), then the
// rims as DrawRimA draws them.
void RimADrawMorphed(Guest& g, RimPoints* rim, CameraPass* pass, SceneModelBlock* block) {
  WheelFrame m(g, 2240);
  Matrix* world = m(160);
  Matrix* offset = m(224);
  *offset = Identity();
  *world = Identity();
  const uint32_t model = rim->records[0].unknown_4;
  if (model != 0) {
    RimMorphPair(g, m, model, rim, 0, 288, 352, 1984);
  }
  RimMorphPair(g, m, model, rim, 1, 288, 352, 1984);
  const Matrix* transform = Transform(block);
  game::MatrixCopy(g, world, transform);
  RimOffset(g, offset, rim, block, 0);
  const bool front = rim->unknown_12 != 0;
  if (front) {
    m.Product(world, {Spin(block, 0), Mount(block, 0), offset, transform}, {1024, 512, 1280});
  } else {
    m.Product(world, {Spin(block, 2), Mount(block, 2), offset, transform}, {640, 1664, 768});
  }
  Matrix* view_projection = ViewProjection(pass);
  RimADrawParts(g, rim, view_projection, world);
  game::CarPartDraw(g, &rim->records[0], view_projection, world, 0, 0);

  Matrix* turned = m(1856);
  Matrix* mirror = m(1920);
  Matrix* turn = m(1792);
  *turned = Identity();
  Mirror(mirror);
  HalfTurn(g, m, turn, 80);
  RimOffset(g, offset, rim, block, 1);
  if (front) {
    m.Product(world, {mirror, Spin(block, 1), Mount(block, 1), offset, transform}, {1408, 896, 1600, 384});
    m.Product(turned, {turn, Spin(block, 1), Mount(block, 1), offset, transform}, {1536, 1152, 1728, 448});
  } else {
    m.Product(world, {mirror, Spin(block, 3), Mount(block, 3), offset, transform}, {576, 704, 832, 960});
    m.Product(turned, {turn, Spin(block, 3), Mount(block, 3), offset, transform},
              {1088, 1216, 1344, 1472});
  }
  RimADrawSecondSide(g, rim, view_projection, world, turned);
}

// Rim B's wheel blur for a wheel (the block's +596, by wheel): 1 and 2 pick
// records 2 and 4, anything else record 0.
PointRecord& RimBBlurRecord(RimPoints* rim, const SceneModelBlock* block, int wheel) {
  switch (int32_t(block->unknown_596[wheel])) {
    case 1:
      return rim->records[2];
    case 2:
      return rim->records[4];
    default:
      return rim->records[0];
  }
}

// Rim B's record 6 and its blur record at `world`, then at the twin's.
void RimBDrawWheel(Guest& g, RimPoints* rim, const SceneModelBlock* block, int wheel,
                   Matrix* view_projection, Matrix* world, Matrix* twin) {
  PointRecord& blur = RimBBlurRecord(rim, block, wheel);
  game::CarPartDraw(g, &rim->records[6], view_projection, world, 0, 0);
  game::CarPartDraw(g, &blur, view_projection, world, 0, 0);
  if (HasTwins(block)) {
    game::CarPartDraw(g, &rim->records[6], view_projection, twin, 0, 0);
    game::CarPartDraw(g, &blur, view_projection, twin, 0, 0);
  }
}

// WheelPoints::DrawRimB (sub_820EA540): the end's two rims (record 6 and the
// wheel's blur record), the second turned half a turn, with their twins. (The
// original also works out the second side's mirrored matrix, unused.)
void RimBDraw(Guest& g, RimPoints* rim, CameraPass* pass, SceneModelBlock* block) {
  WheelFrame m(g, 2528);
  Matrix* offset = m(224);
  Matrix* world = m(288);
  Matrix* twin = m(352);
  *offset = Identity();
  *world = Identity();
  *twin = Identity();
  RimOffset(g, offset, rim, block, 0);
  const bool front = rim->unknown_12 != 0;
  const Matrix* transform = Transform(block);
  const WheelsRecord& record = RecordOf(rim->unknown_8);
  if (front) {
    m.Product(world, {Spin(block, 0), Mount(block, 0), offset, transform}, {1248, 1888, 608});
  } else {
    m.Product(world, {Spin(block, 2), Mount(block, 2), offset, transform}, {1504, 736, 2144});
    if (HasTwins(block)) {
      MoveToTwin(g, offset, record);
      m.Product(twin, {Spin(block, 2), Mount(block, 2), offset, transform}, {864, 1632, 992});
    }
  }
  const int first_wheel = front ? 0 : 2;
  Matrix* view_projection = ViewProjection(pass);
  RimBDrawWheel(g, rim, block, first_wheel, view_projection, world, twin);

  Matrix* turned = m(96);
  Matrix* turn = m(1696);
  HalfTurn(g, m, turn, 160);
  RimOffset(g, offset, rim, block, 1);
  if (front) {
    m.Product(turned, {turn, Spin(block, 1), Mount(block, 1), offset, transform}, {2272, 1376, 480, 544});
  } else {
    m.Product(turned, {turn, Spin(block, 3), Mount(block, 3), offset, transform},
              {1184, 1312, 1440, 1568});
    if (HasTwins(block)) {
      MoveToTwin(g, offset, record);
      m.Product(twin, {turn, Spin(block, 3), Mount(block, 3), offset, transform},
                {1824, 1952, 2080, 2208});
    }
  }
  RimBDrawWheel(g, rim, block, first_wheel + 1, view_projection, turned, twin);
}

// --- Brakes ---

// The brakes' turn for one side: the caliper's angle (the record's, for the
// end; degrees) about z, the second side turned half a turn about y first and
// its angle less 180. Built at +80 with +144 as scratch, as the original.
Matrix* CaliperTurn(Guest& g, const WheelFrame& m, const BrakePoints* brakes, bool front, int side) {
  Matrix* turn = m(80);
  Matrix* scratch = m(144);
  auto angle = [&] {
    vu::ScalarFloats(g);
    const WheelsRecord& record = RecordOf(brakes->unknown_8);
    return float(front ? record.unknown_100[0] : record.unknown_100[1]);
  };
  if (side == 0) {
    game::MatrixRotationZ(scratch, double(angle() * kDegrees));
    game::MatrixMultiply(g, turn, turn, scratch);
    return turn;
  }
  *scratch = Identity();
  *turn = Identity();
  game::MatrixRotationY(scratch, double(kPi));
  game::MatrixMultiply(g, turn, turn, scratch);
  const float degrees = angle() - kHalfTurn;
  game::MatrixRotationZ(scratch, double(degrees * kDegrees));
  game::MatrixMultiply(g, turn, turn, scratch);
  return turn;
}

// Where one brake's products go in its draw's frame: the disc's chain (turn,
// spin, mount, offset, transform), then the caliper's (turn, mount, offset,
// transform).
struct BrakeProducts {
  uint32_t disc[4];
  uint32_t caliper[3];
};

// One brake's two matrices: the disc spun with the wheel, the caliper not.
void BrakeWorlds(const WheelFrame& m, const SceneModelBlock* block, int wheel, const Matrix* turn,
                 const Matrix* offset, const BrakeProducts& at, Matrix* disc, Matrix* caliper) {
  const Matrix* transform = Transform(const_cast<SceneModelBlock*>(block));
  m.Product(disc, {turn, Spin(block, wheel), Mount(block, wheel), offset, transform},
            {at.disc[0], at.disc[1], at.disc[2], at.disc[3]});
  m.Product(caliper, {turn, Mount(block, wheel), offset, transform},
            {at.caliper[0], at.caliper[1], at.caliper[2]});
}

// The brakes' four matrices: both sides' discs and calipers, in the frame
// order `products` gives (front, then rear).
void BrakeMatrices(Guest& g, const WheelFrame& m, const BrakePoints* brakes, const SceneModelBlock* block,
                   const Matrix* offsets[2], Matrix* discs[2], Matrix* calipers[2],
                   const BrakeProducts products[2][2]) {
  const bool front = brakes->unknown_12 != 0;
  const int end = front ? 0 : 1;
  for (int side = 0; side < 2; side++) {
    const Matrix* turn = CaliperTurn(g, m, brakes, front, side);
    BrakeWorlds(m, block, 2 * end + side, turn, offsets[side], products[end][side], discs[side],
                calipers[side]);
  }
}

// The disc (record 6 from brake level 4, else record 4), the caliper (record 2
// with a brake level or the record's +84, else record 0) and, with no level
// and the record's +88 other than 1, record 8.
void BrakeDrawParts(Guest& g, BrakePoints* brakes, Matrix* view_projection, Matrix* disc, Matrix* caliper) {
  auto record = [brakes] { return RecordOf(brakes->unknown_8); };
  PointRecord& disc_record = BrakeLevel(record()) >= 4 ? brakes->records[6] : brakes->records[4];
  game::CarPartDraw(g, &disc_record, view_projection, disc, 0, 0);
  const bool custom = BrakeLevel(record()) != 0 || record().unknown_68[4] != 0;
  game::CarPartDraw(g, &brakes->records[custom ? 2 : 0], view_projection, caliper, 0, 0);
  if (BrakeLevel(record()) == 0 && record().caliper_texture != 1) {
    game::CarPartDraw(g, &brakes->records[8], view_projection, caliper, 0, 0);
  }
}

// One of the brakes' pairs morphed toward its second mesh by the weight on the
// frame.
void BrakeMorphPair(Guest& g, const WheelFrame& m, uint32_t model, const BrakePoints* brakes, int pair,
                    uint32_t target_at, uint32_t weight_at, uint32_t morph_at) {
  *At<i32_be>(m.Local(target_at)) = brakes->records[2 * pair + 1].unknown_228;
  MorphShape(g, m, model, brakes->records[2 * pair].unknown_228, morph_at, m.Local(target_at),
             m.Local(weight_at), 1);
}

// The brakes' offsets: each side's matrix at its tire position.
void BrakeOffsets(Guest& g, Matrix* first, Matrix* second, const BrakePoints* brakes,
                  const SceneModelBlock* block) {
  *first = Identity();
  *second = Identity();
  MoveTo(g, first, block, brakes->points[0]);
  MoveTo(g, second, block, brakes->points[1]);
}

// WheelPoints::DrawBrakes (sub_820EAF80): the end's two brakes, each turned by
// the caliper angle (the second side half a turn about y), the meshes morphed
// by the set-up's weight when the set-up didn't (pairs 0, 1, 4, 2, 3), and the
// glow (record 10) at the block's level for the wheel.
void BrakesDraw(Guest& g, BrakePoints* brakes, CameraPass* pass, SceneModelBlock* block) {
  WheelFrame m(g, 2544);
  Matrix* discs[2] = {m(2128), m(2384)};
  Matrix* calipers[2] = {m(2000), m(2256)};
  for (int i = 0; i < 2; i++) {
    *discs[i] = Identity();
    *calipers[i] = Identity();
  }
  BrakeOffsets(g, m(208), m(272), brakes, block);
  *m(144) = Identity();
  *m(80) = Identity();
  static constexpr BrakeProducts kProducts[2][2] = {
      {{{1296, 528, 1936, 656}, {1552, 784, 2192}}, {{912, 1680, 1040, 2064}, {1168, 1808, 400}}},
      {{{2320, 1424, 464, 592}, {720, 848, 976}}, {{1104, 1232, 1360, 1488}, {1616, 1744, 1872}}}};
  const Matrix* offsets[2] = {m(208), m(272)};
  BrakeMatrices(g, m, brakes, block, offsets, discs, calipers, kProducts);
  if (MorphsOff(RecordOf(brakes->unknown_8))) {
    const uint32_t model = brakes->records[0].unknown_4;
    vu::ScalarFloats(g);
    *At<f32_be>(m.Local(144)) = float(brakes->morph_weight);
    for (int pair : {0, 1, 4, 2, 3}) {
      BrakeMorphPair(g, m, model, brakes, pair, 208, 144, 272);
    }
  }
  Matrix* view_projection = ViewProjection(pass);
  const int wheel = brakes->unknown_12 != 0 ? 0 : 2;
  PointRecord& glow = brakes->records[10];
  for (int side = 0; side < 2; side++) {
    BrakeDrawParts(g, brakes, view_projection, discs[side], calipers[side]);
    vu::ScalarFloats(g);
    game::PartModelSetAlpha(RecordModel(glow), RecordShape(glow), float(block->unknown_612[wheel + side]));
    game::CarPartDraw(g, &glow, view_projection, discs[side], 0, 0);
  }
}

// WheelPoints::DrawBrakesMorphed (sub_820EBAD0): the end's two brakes as
// DrawBrakes draws them, without the glow; the end's tire positions copied in
// and, when the set-up didn't morph, the meshes morphed by the calipers' weight
// (worked out again, as WheelPoints::SetUpBrakes does: (size - 9) / 9) in pair
// order.
void BrakesDrawMorphed(Guest& g, BrakePoints* brakes, CameraPass* pass, SceneModelBlock* block) {
  WheelFrame m(g, 2544);
  Matrix* discs[2] = {m(2336), m(2400)};
  Matrix* calipers[2] = {m(2016), m(2144)};
  for (int i = 0; i < 2; i++) {
    *discs[i] = Identity();
    *calipers[i] = Identity();
  }
  BrakeOffsets(g, m(208), m(288), brakes, block);
  *m(144) = Identity();
  *m(80) = Identity();
  static constexpr BrakeProducts kProducts[2][2] = {
      {{{1312, 544, 1952, 672}, {1568, 800, 2208}}, {{928, 1696, 1056, 2080}, {1184, 1824, 416}}},
      {{{2272, 1440, 480, 608}, {736, 864, 992}}, {{1120, 1248, 1376, 1504}, {1632, 1760, 1888}}}};
  const Matrix* offsets[2] = {m(208), m(288)};
  BrakeMatrices(g, m, brakes, block, offsets, discs, calipers, kProducts);

  const bool front = brakes->unknown_12 != 0;
  const Vector* positions = At<Vector>(brakes->unknown_0) + (front ? 0 : 2);
  brakes->points[0] = positions[0];
  brakes->points[1] = positions[1];
  const WheelsRecord& record = RecordOf(brakes->unknown_8);
  uint32_t size = front ? record.unknown_108[0] : record.unknown_108[1];
  if (MorphsOff(record)) {
    const int32_t level = BrakeLevel(record);
    if (level >= 3 && level < 6) {
      size += 1;
    }
    if (level == 6) {
      size += 2;
    }
    vu::ScalarFloats(g);
    const float weight = ToFloat(int32_t(size - 9)) * kCaliperStep;
    *At<f32_be>(m.Local(144)) = weight;
    brakes->morph_weight = weight;
    const uint32_t model = brakes->records[0].unknown_4;
    for (int pair = 0; pair < 5; pair++) {
      BrakeMorphPair(g, m, model, brakes, pair, 208, 144, 288);
    }
  }
  Matrix* view_projection = ViewProjection(pass);
  for (int side = 0; side < 2; side++) {
    BrakeDrawParts(g, brakes, view_projection, discs[side], calipers[side]);
  }
}

}  // namespace


#define SBX_PART_DRAWS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();              \
  Guest g(ctx, base);

#define R3(Type) At<Type>(ctx.r3.u32)
#define R3_IN(Type, member) At<Type>(ctx.r3.u32 - uint32_t(offsetof(Type, member)))
#define BLOCK At<SceneModelBlock>(ctx.r4.u32)
#define PASS At<CameraPass>(ctx.r5.u32)

// Model::Draw: r3 the model, r4 the view-projection, r5 the world matrix, r6
// the shape, r7 the depth pass.
extern "C" GUEST_FUNC(sub_820D02A8) {
  SBX_PART_DRAWS_FALLBACK(sub_820D02A8)
  game::ModelDraw(g, R3(Model), At<Matrix>(ctx.r4.u32), At<Matrix>(ctx.r5.u32), ctx.r6.u32,
                  ctx.r7.u32);
}

// CarPart::Draw: r3 the record, r4 the view-projection, r5 the world matrix,
// r6 the depth pass, r7 depth only.
extern "C" GUEST_FUNC(sub_820D04B0) {
  SBX_PART_DRAWS_FALLBACK(sub_820D04B0)
  game::CarPartDraw(g, R3(PointRecord), At<Matrix>(ctx.r4.u32), At<Matrix>(ctx.r5.u32),
                    ctx.r6.u32, ctx.r7.u32);
}

// LightKit::BlinkLevel: r3 the time, f1 the start, f2 the fade, f3 the rate.
extern "C" GUEST_FUNC(sub_820DC120) {
  SBX_PART_DRAWS_FALLBACK(sub_820DC120)
  ctx.fpscr.disableFlushMode();
  ctx.f1.f64 = double(game::LightKitBlinkLevel(ctx.r3.s64, float(ctx.f1.f64), float(ctx.f2.f64),
                                               float(ctx.f3.f64)));
}

// LightKit::ChaseLevel: r3 the time, f3 the rate, r7 the count, r8 the light.
extern "C" GUEST_FUNC(sub_820DC238) {
  SBX_PART_DRAWS_FALLBACK(sub_820DC238)
  ctx.fpscr.disableFlushMode();
  ctx.f1.f64 = double(game::LightKitChaseLevel(ctx.r3.s64, float(ctx.f3.f64), ctx.r7.s32,
                                               ctx.r8.s32));
}

// The light kits' draws: r3 the group, r4 the time, r5 the pose block, r6 the
// view-projection.
#define SBX_LIGHT_DRAW(name, call)                                       \
  extern "C" GUEST_FUNC(name) {                                          \
    SBX_PART_DRAWS_FALLBACK(name)                                        \
    ctx.fpscr.disableFlushMode();                                        \
    LightGroup* group = R3(LightGroup);                                  \
    [[maybe_unused]] const int64_t time = ctx.r4.s64;                    \
    SceneModelBlock* block = BLOCK_R5;                                   \
    Matrix* view_projection = At<Matrix>(ctx.r6.u32);                    \
    call;                                                                \
  }
#define BLOCK_R5 At<SceneModelBlock>(ctx.r5.u32)

SBX_LIGHT_DRAW(sub_820DC888, DrawNeon(g, group, 0, time, block, view_projection))
SBX_LIGHT_DRAW(sub_820DCD28, DrawNeon(g, group, 1, time, block, view_projection))
SBX_LIGHT_DRAW(sub_820DD238, DrawNeon(g, group, 2, time, block, view_projection))
SBX_LIGHT_DRAW(sub_820DC8E8, DrawLeds(g, group, 0, time, block, view_projection))
SBX_LIGHT_DRAW(sub_820DCD88, DrawLeds(g, group, 1, time, block, view_projection))
SBX_LIGHT_DRAW(sub_820DD298, DrawLeds(g, group, 2, time, block, view_projection))
SBX_LIGHT_DRAW(sub_820DCC10, DrawSpots(g, group, 0, block, view_projection))
SBX_LIGHT_DRAW(sub_820DD0B0, DrawSpots(g, group, 1, block, view_projection))
SBX_LIGHT_DRAW(sub_820DD5C0, DrawSpots(g, group, 2, block, view_projection))
SBX_LIGHT_DRAW(sub_820DD760, DrawGroup(g, group, 0, time, block, view_projection))
SBX_LIGHT_DRAW(sub_820DD810, DrawGroup(g, group, 1, time, block, view_projection))
SBX_LIGHT_DRAW(sub_820DD8C0, DrawGroup(g, group, 2, time, block, view_projection))

#undef SBX_LIGHT_DRAW
#undef BLOCK_R5

// The points tables' draws: r3 the records (or their group), r4 the pose
// block, r5 the camera pass.
#define SBX_POINTS_DRAW(name, call) \
  extern "C" GUEST_FUNC(name) {   \
    SBX_PART_DRAWS_FALLBACK(name) \
    call;                         \
  }

SBX_POINTS_DRAW(sub_820DB538, CockpitDrawFenders(g, R3(PointRecord), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820DB5F0, CockpitDrawCabinWindow(g, R3(PointRecord), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820DB6A8, CockpitDrawDoorWindow(g, R3(PointRecord), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820DB7F8, CockpitDrawHeadlights(g, R3(PointRecord), BLOCK, PASS))
// CockpitPoints::Draw: r4 the pose block (camera pass 0).
SBX_POINTS_DRAW(sub_820DB9A8, CockpitDraw(g, R3(CockpitPoints), BLOCK))
SBX_POINTS_DRAW(sub_820DDE40, PartsDrawFrontBumper(g, R3(PartsPoints), BLOCK, PASS))
// r6: the second of records 1 and 2.
SBX_POINTS_DRAW(sub_820DDEF8, PartsDrawFrontBumperLights(g, R3(PointRecord), BLOCK, PASS, ctx.r6.u32))
SBX_POINTS_DRAW(sub_820DE0F0, PartsDrawRearBumper(g, R3_IN(PartsPoints, rear_bumper), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820DE188, PartsDrawRearBumperLights(g, R3(PointRecord), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820DE4A8, PartsDrawLeftDoorPanel(g, R3(DoorPoints), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820DE718, PartsDrawRightDoorPanel(g, R3(DoorPoints), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820DE528, PartsDrawDoorWindows(g, R3(DoorPoints), BLOCK, PASS, 2, BLOCK->unknown_628[0]))
SBX_POINTS_DRAW(sub_820DE5B0, PartsDrawDoorWindows(g, R3(DoorPoints), BLOCK, PASS, 4, BLOCK->unknown_628[1]))
SBX_POINTS_DRAW(sub_820DE850, PartsDrawDoorsBody(g, R3_IN(PartsPoints, doors), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820DE8B8, PartsDrawDoorsWindows(g, R3_IN(PartsPoints, doors), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820DEB50, PartsDrawFendersBody(g, R3(PointRecord), BLOCK, PASS))
// r6: the second of records 1 and 2.
SBX_POINTS_DRAW(sub_820DEBA0, PartsDrawFenderLights(g, R3(PointRecord), BLOCK, PASS, ctx.r6.u32))
SBX_POINTS_DRAW(sub_820DED00, PartsDrawCabinWindow02(g, R3(PointRecord), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820DED70, PartsDrawCabinWindow01(g, R3(PointRecord), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820DEE38, PartsDrawEngine(g, R3(PointRecord), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820E2D38, InteriorDrawDialFaces(g, R3(game::InteriorDials), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820E3110, InteriorDrawRollCage(g, R3(PointGroup<4>), BLOCK, PASS))

SBX_POINTS_DRAW(sub_820E35C0, InteriorDrawDigitalSpeed(g, R3(game::InteriorDials), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820E4DC0, InteriorDrawReadouts(g, R3(game::InteriorDials), BLOCK, PASS))

// SceneModel::BeamColor, Beam, BeamShape: r3 the vector, r4 the scene model;
// r3 the vector.
extern "C" GUEST_FUNC(sub_820DA700) {
  SBX_PART_DRAWS_FALLBACK(sub_820DA700)
  ctx.r3.u64 = AddressOf(game::SceneModelBeamColor(R3(Vector), At<game::SceneModel>(ctx.r4.u32)));
}
extern "C" GUEST_FUNC(sub_820DA790) {
  SBX_PART_DRAWS_FALLBACK(sub_820DA790)
  game::SceneModelBeam(R3(Vector), At<game::SceneModel>(ctx.r4.u32));
}
extern "C" GUEST_FUNC(sub_820DA7D8) {
  SBX_PART_DRAWS_FALLBACK(sub_820DA7D8)
  game::SceneModelBeamShape(R3(Vector), At<game::SceneModel>(ctx.r4.u32));
}

// Empty functions with no caller in the image.
SBX_POINTS_DRAW(sub_820D04E8, (void)g)
SBX_POINTS_DRAW(sub_820DC11C, (void)g)
SBX_POINTS_DRAW(sub_820E2ADC, (void)g)
SBX_POINTS_DRAW(sub_820D9A08, (void)g)

// CarLighting::Gather: r3 the result, r4 the world matrix, r5 projected.
extern "C" GUEST_FUNC(sub_820C8F10) {
  SBX_PART_DRAWS_FALLBACK(sub_820C8F10)
  game::CarLightingGather(g, R3(CarLighting), At<Matrix>(ctx.r4.u32), ctx.r5.u32);
}

// SceneInterior::Draw and SceneCockpit::DrawBody: r3 the object, r4 the pose block.
SBX_POINTS_DRAW(sub_820E4FE0, game::SceneInteriorDraw(g, R3(SceneInterior), BLOCK))
SBX_POINTS_DRAW(sub_820DBFC0, CockpitDrawBody(g, R3(SceneCockpit), BLOCK))
SBX_POINTS_DRAW(sub_820E0540, DrawWithShadow(g, R3(PointRecord), PASS, Transform(BLOCK)))
// r5 the camera pass, r6 the world matrix.
SBX_POINTS_DRAW(sub_820E0E20, DrawWithShadow(g, R3(PointRecord), PASS, At<Matrix>(ctx.r6.u32)))
SBX_POINTS_DRAW(sub_820E36A0, MetersDrawFaces(g, R3(game::InteriorMeters), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820E38B8, InteriorDrawSeats(g, R3(PointGroup<4>), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820E3C40, InteriorDrawFrontEnd(g, R3(InteriorPoints), BLOCK))
SBX_POINTS_DRAW(sub_820E4E10, InteriorDrawRace(g, R3_IN(SceneInterior, points), BLOCK))
SBX_POINTS_DRAW(sub_820E5190, TrafficDrawBody(g, R3(PointRecord), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820E5258, TrafficDrawWindow(g, R3(PointRecord), BLOCK, PASS))

SBX_POINTS_DRAW(sub_820E0668, PartsDrawBonnet(g, R3(PointRecord), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820E0810, DoorDrawOpened(g, R3(DoorPoints), BLOCK, PASS, false))
SBX_POINTS_DRAW(sub_820E0B18, DoorDrawOpened(g, R3(DoorPoints), BLOCK, PASS, true))
SBX_POINTS_DRAW(sub_820E0FA0, PartsDrawHeadlightBody(g, R3(game::HeadlightPoints), BLOCK, PASS))

SBX_POINTS_DRAW(sub_820DF458, PartsDrawTailLights(g, R3(PointRecord), BLOCK, PASS))
SBX_POINTS_DRAW(sub_820E56F8, TrafficDrawTailLights(g, R3(PointRecord), BLOCK, PASS))
// r6 and r7: the paint table's row and column of the beam color.
SBX_POINTS_DRAW(sub_820E1258, PartsDrawHeadlights(g, R3(game::HeadlightPoints), BLOCK, PASS, ctx.r6.u32, ctx.r7.u32))
SBX_POINTS_DRAW(sub_820E5DC8, TrafficDrawHeadlights(g, R3(PointRecord), BLOCK, PASS))
// TrafficPoints::Draw: r4 the pose block.
SBX_POINTS_DRAW(sub_820E6410, TrafficDraw(g, R3(TrafficPoints), BLOCK))

// Projector::Matrices: r3 the camera pass, r4 the lamp, r5 the scale, r6 the
// projection, r7 the point, r9 headlights. r3 1 when it faces the camera.
extern "C" GUEST_FUNC(sub_820D1B00) {
  SBX_PART_DRAWS_FALLBACK(sub_820D1B00)
  ctx.r3.u64 = game::LampProjection(g, At<CameraPass>(ctx.r3.u32), At<Matrix>(ctx.r4.u32), At<Matrix>(ctx.r5.u32),
                                    At<Matrix>(ctx.r6.u32), At<Vector>(ctx.r7.u32), ctx.r9.u32) ? 1 : 0;
}

// PartsPoints::DrawShadows: r3 the shadow records, r4 the pose block (r5, r6 unread).
SBX_POINTS_DRAW(sub_820E1950, PartsDrawShadows(g, R3(PointRecord), BLOCK))
// PartsPoints::DrawFrontEnd and DrawRace: r3 the parts, r4 the pose block.
SBX_POINTS_DRAW(sub_820E2010, PartsDrawFrontEnd(g, R3(PartsPoints), BLOCK))
SBX_POINTS_DRAW(sub_820E2328, PartsDrawRace(g, R3(PartsPoints), BLOCK))

// The wheels' draws: r3 the tire, rim or brake points, r4 the camera pass, r5
// the pose block.
#define WHEEL_ARGS(Type) R3(game::Type), At<CameraPass>(ctx.r4.u32), At<SceneModelBlock>(ctx.r5.u32)
SBX_POINTS_DRAW(sub_820E86D0, TireDraw(g, WHEEL_ARGS(TirePoints)))
SBX_POINTS_DRAW(sub_820E8F00, TireDrawMorphed(g, WHEEL_ARGS(TirePoints)))
SBX_POINTS_DRAW(sub_820E9610, RimADraw(g, WHEEL_ARGS(RimPoints)))
SBX_POINTS_DRAW(sub_820E9D30, RimADrawMorphed(g, WHEEL_ARGS(RimPoints)))
SBX_POINTS_DRAW(sub_820EA540, RimBDraw(g, WHEEL_ARGS(RimPoints)))
SBX_POINTS_DRAW(sub_820EAF80, BrakesDraw(g, WHEEL_ARGS(BrakePoints)))
SBX_POINTS_DRAW(sub_820EBAD0, BrakesDrawMorphed(g, WHEEL_ARGS(BrakePoints)))
#undef WHEEL_ARGS

#undef SBX_POINTS_DRAW

// --- The light kits' blink frames (wrapped: src/subtick/per_frame_logic.cpp) ---

namespace {

// LightPoints::AdvanceBlinks (BlinkTimers::Advance, sub_820DC5C8, once a
// tick from the car's draw): every frame count goes up by one; a blinking
// group's (pattern 2 or more) restarts once it reaches the blink period,
// 2 * (60 * rate + 15) frames.
void LightPointsAdvanceBlinks(Guest& g, game::LightPoints* lights) {
  game::vu::ScalarFloats(g);
  for (auto& frames : lights->blink_frames) {
    frames += 1;
  }
  const auto* kit = At<game::Pool4Record>(lights->record);
  for (int which = 0; which < 3; which++) {
    const game::Pool4Record::Color& entry = kit->colors[which];
    if (int32_t(entry.unknown_0) < 2) {
      continue;
    }
    guest::be<int64_t>& frames = lights->blink_frames[which + 1];
    const double period = std::fma(double(float(entry.rgb[2])), 60.0, 15.0) * 2.0;
    if (!(period > double(int64_t(frames)))) {
      frames = 0;
    }
  }
}

}  // namespace

void game::LightPointsAdvanceBlinks(Guest& g, LightPoints* lights) {
  ::LightPointsAdvanceBlinks(g, lights);
}

// --- The cockpit's needles (wrapped: src/subtick/per_frame_logic.cpp) ---

namespace {

using game::DialRange;
using game::InteriorDials;
using game::InteriorMeters;
using game::PaintRecord;

// Dial::Angle (sub_820D32D0): a needle's angle (radians) from one of the
// block's gauge values: `image` 0 the boost, 1 to 3 the other gauges, others
// 0. Below the range the start angle, above it the end; inside it the
// fraction of the range times the angles' span (the start isn't added back,
// as in the game). No range gives 0.
float DialAngle(const DialRange* range, uint32_t image, const SceneModelBlock* block) {
  constexpr float kDegreesToRadians = 0.0174532924f;  // 0x82002920
  if (range == nullptr) {
    return 0.0f;
  }
  float value = 0.0f;
  if (image == 0) {
    value = block->boost;
  } else if (image <= 3) {
    value = block->gauge_values[image - 1];
  }
  float angle;
  if (range->from > value) {
    angle = range->start_angle;
  } else if (range->to < value) {
    angle = range->end_angle;
  } else {
    const float fraction = (value - range->from) / (range->to - range->from);
    angle = fraction * (range->end_angle - range->start_angle);
  }
  return angle * kDegreesToRadians;
}

// Dial::TachometerAngles (sub_820D3388): the speedometer's and the
// tachometer's needle angles from the block's speed and revs, by the block's
// marks. `range_choice` (the interior record's first word) picks the speed
// range. The speed rises from 0 to the range's start, then across it; the
// revs run through the three marks.
void DialTachometerAngles(const PaintRecord* marks, const SceneModelBlock* block,
                          uint32_t range_choice, float* speed_angle, float* revs_angle) {
  const float speed = block->unknown_692[1];
  const float revs = block->unknown_692[2];
  const guest::f32_be* range = marks->speed_ranges[range_choice == 0 ? 0 : 1];
  const float from = range[0];
  const float to = range[1];
  const float start = marks->speed_angles[0];
  const float end = marks->speed_angles[1];
  if (speed < 0.0f) {
    *speed_angle = 0.0f;
  } else if (to < speed) {
    *speed_angle = end;
  } else if (speed < from) {
    *speed_angle = (speed / from) * start;
  } else {
    const float fraction = (speed - from) / (to - from);
    *speed_angle = float(std::fma(double(fraction), double(end - start), double(start)));
  }
  const PaintRecord::Mark* mark = marks->revs_marks;
  if (mark[0].value > revs) {
    *revs_angle = mark[0].angle;
  } else if (mark[2].value < revs) {
    *revs_angle = mark[2].angle;
  } else if (mark[1].value > revs) {
    const float fraction = (revs - mark[0].value) / (mark[1].value - mark[0].value);
    *revs_angle = float(std::fma(double(fraction), double(mark[1].angle - mark[0].angle),
                                 double(mark[0].angle)));
  } else {
    const float fraction = (revs - mark[1].value) / (mark[2].value - mark[1].value);
    *revs_angle = float(std::fma(double(fraction), double(mark[2].angle - mark[1].angle),
                                 double(mark[1].angle)));
  }
}

// Where one needle's matrices sit on its draw's frame (the original's
// offsets): the identity, the rotation, the pivot's two matrices' copies and
// the three products. The world is always at `kNeedleWorld`.
struct NeedleSlots {
  uint32_t identity;
  uint32_t rotation;
  uint32_t pivot_a;
  uint32_t pivot_b;
  uint32_t turned;    // pivot_b * rotation
  uint32_t pivoted;   // turned * pivot_a
  uint32_t placed;    // world * the block's transform
};

// One needle: the pivot record's second matrix, the rotation by `angle`
// about z, then its first matrix, into the block's transform; the needle
// record drawn with it in the pass.
void DrawNeedle(Guest& g, const guest::StackFrame& frame, uint32_t world_at,
                const NeedleSlots& slots, double angle, PointRecord* pivot, PointRecord* needle,
                SceneModelBlock* block, CameraPass* pass) {
  auto local = [&](uint32_t offset) { return At<Matrix>(frame.Local(offset)); };
  Matrix* world = local(world_at);
  *local(slots.identity) = Identity();
  *world = *local(slots.identity);
  game::vu::ScalarFloats(g);
  game::MatrixRotationZ(local(slots.rotation), angle);
  game::MatrixMultiply(g, world, world, local(slots.rotation));
  // memcpy (wrapped): the pivot's matrices onto the frame.
  renderer::Memcpy(g, AddressOf(local(slots.pivot_a)), AddressOf(&pivot->points[0]),
                   uint32_t(sizeof(Matrix)));
  renderer::Memcpy(g, AddressOf(local(slots.pivot_b)), AddressOf(&pivot->points[4]),
                   uint32_t(sizeof(Matrix)));
  game::MatrixMultiply(g, local(slots.turned), local(slots.pivot_b), world);
  game::MatrixMultiply(g, local(slots.pivoted), local(slots.turned), local(slots.pivot_a));
  game::MatrixCopy(g, world, local(slots.pivoted));
  game::MatrixMultiply(g, local(slots.placed), world, Transform(block));
  game::MatrixCopy(g, world, local(slots.placed));
  Draw(g, *needle, ViewProjection(pass), world);
}

// InteriorDials::DrawNeedles (Dash::PoseTachometer, sub_820E3EB0): the
// speedometer's needle (record 2, about record 0) and the tachometer's
// (record 3, about record 1).
void InteriorDrawDialNeedles(Guest& g, InteriorDials* dials, SceneModelBlock* block,
                             CameraPass* pass) {
  constexpr uint32_t kWorld = 160;
  static constexpr NeedleSlots kSpeed = {96, 96, 608, 96, 544, 224, 416};
  static constexpr NeedleSlots kRevs = {96, 608, 96, 608, 288, 352, 480};
  guest::StackFrame frame(g.ctx, 736);
  game::vu::ScalarFloats(g);
  float speed_angle = 0.0f;
  float revs_angle = 0.0f;
  const uint32_t range_choice = At<game::InteriorRecord>(dials->group.record)->unknown_0[0];
  DialTachometerAngles(At<PaintRecord>(dials->block_record), block, range_choice, &speed_angle,
                       &revs_angle);
  PointRecord* records = dials->group.records;
  DrawNeedle(g, frame, kWorld, kSpeed, speed_angle, &records[0], &records[2], block, pass);
  DrawNeedle(g, frame, kWorld, kRevs, revs_angle, &records[1], &records[3], block, pass);
}

// The boost needle's angle on block 5's dash (the meters' second gauge):
// 0 to 2.14 radians for boost 0 to 1 (2.14 past it), and for a vacuum
// -2.14 times -1.43 * boost down to -0.7 (below it, -2.14).
float BoostNeedleAngle(float boost) {
  constexpr float kBoostSpan = 2.14000010f;           // 0x820062C0
  constexpr float kVacuumSpan = -2.14000010f;         // 0x820062B0
  constexpr float kVacuumScale = -1.42857146f;        // 0x820062AC
  constexpr double kVacuumEnd = -0.69999999999999996;  // 0x820062B8
  if (boost > 0.0f) {
    if (boost > 1.0f) {
      return kBoostSpan;
    }
    return boost * kBoostSpan;
  }
  if (!(double(boost) < kVacuumEnd)) {
    return (boost * kVacuumScale) * kVacuumSpan;
  }
  return kVacuumSpan;
}

// InteriorMeters::DrawNeedles (Dash::PoseDials, sub_820E4178): each of the
// seven gauges the interior record turns on, if its face's record was found:
// the face's texture set to the gauge's, the needle turned by its gauge
// value. On block 5 the second gauge is the boost gauge, on the meters' own
// texture.
void MetersDrawNeedles(Guest& g, InteriorMeters* meters, SceneModelBlock* block,
                       CameraPass* pass) {
  constexpr int kBoostGauge = 1;
  constexpr int32_t kBoostDashBlock = 5;
  constexpr uint32_t kWorld = 144;
  static constexpr int kFaceRecords[InteriorMeters::kGauges] = {7, 8, 11, 12, 15, 16, 17};
  static constexpr int kNeedleRecords[InteriorMeters::kGauges] = {9, 10, 13, 14, 18, 19, 20};
  static constexpr NeedleSlots kSlots[InteriorMeters::kGauges] = {
      {80, 80, 208, 80, 848, 1552, 976},    {80, 208, 80, 208, 464, 1488, 592},
      {80, 208, 80, 208, 1104, 720, 1360},  {80, 208, 80, 208, 272, 1232, 336},
      {80, 208, 80, 208, 400, 528, 656},    {80, 208, 80, 208, 784, 912, 1040},
      {80, 208, 80, 208, 1168, 1296, 1424},
  };
  guest::StackFrame frame(g.ctx, 1664);
  PointRecord* records = meters->group.records;
  for (int gauge = 0; gauge < InteriorMeters::kGauges; gauge++) {
    game::InteriorRecord* record = At<game::InteriorRecord>(meters->group.record);
    if (record->Gauge(uint32_t(gauge)).enabled == 0) {
      continue;
    }
    PartModel* face = RecordModel(records[kFaceRecords[gauge]]);
    if (face == nullptr) {
      continue;
    }
    game::vu::ScalarFloats(g);
    float angle;
    if (gauge == kBoostGauge && meters->group.unknown_4 == kBoostDashBlock) {
      face->model.texture_provider.address = meters->texture_provider;
      angle = BoostNeedleAngle(block->boost);
    } else {
      face->model.texture_provider.address = meters->gauge_providers[gauge];
      record = At<game::InteriorRecord>(meters->group.record);
      angle = DialAngle(At<DialRange>(meters->gauge_entries[gauge]),
                        record->Gauge(uint32_t(gauge)).image, block);
    }
    DrawNeedle(g, frame, kWorld, kSlots[gauge], angle, &records[gauge],
               &records[kNeedleRecords[gauge]], block, pass);
  }
}

}  // namespace

void game::InteriorDialsDrawNeedles(Guest& g, InteriorDials* dials, SceneModelBlock* block,
                                    CameraPass* pass) {
  InteriorDrawDialNeedles(g, dials, block, pass);
}

void game::InteriorMetersDrawNeedles(Guest& g, InteriorMeters* meters, SceneModelBlock* block,
                                     CameraPass* pass) {
  MetersDrawNeedles(g, meters, block, pass);
}

// --- The scene wheels' draw (wrapped: src/hooks/parking_area_wheels.cpp) ---

namespace {

using game::WheelPoints;

// The tires' rim weights copied to the rims (the morph's target).
void CopyRimWeights(WheelPoints* points, game::RimPoints* rims) {
  for (int end = 0; end < 2; end++) {
    rims[end].morph_weight = points->tires[end].unknown_352[0];
    rims[end].half_width_offset = points->tires[end].unknown_352[1];
  }
}

// WheelPoints::Draw (sub_820EC668): both ends' brakes, set a's rims (in the
// front end) or set b's, then the tires, in the scene's current pass (each
// wheel draw takes the points, the pass and the block). A wheels record whose morph word is set has its rim weights
// copied first.
void WheelPointsDraw(Guest& g, WheelPoints* points, SceneModelBlock* block) {
  guest::StackFrame frame(g.ctx, 128);
  CameraPass* pass = ScenePass(Scene()->current_pass);
  for (game::BrakePoints& brakes : points->brakes) {
    BrakesDraw(g, &brakes, pass, block);  // BrakePoints::Draw
  }
  const bool morphs = At<game::WheelsRecord>(points->links.record)->unknown_4[1] != 0;
  if (Scene()->model_set == 0) {
    if (morphs) {
      CopyRimWeights(points, points->rims_a);
    }
    for (game::RimPoints& rim : points->rims_a) {
      RimADraw(g, &rim, pass, block);  // RimPoints::DrawA
    }
  } else {
    if (morphs) {
      CopyRimWeights(points, points->rims_b);
    }
    for (game::RimPoints& rim : points->rims_b) {
      RimBDraw(g, &rim, pass, block);  // RimPoints::DrawB
    }
  }
  for (game::TirePoints& tire : points->tires) {
    TireDraw(g, &tire, pass, block);  // TirePoints::Draw
  }
}

// WheelPoints::DrawMorphed (sub_820EC7A0): the same with the draws that run
// the meshes' morphs; set b's rims aren't drawn.
void WheelPointsDrawMorphed(Guest& g, WheelPoints* points, SceneModelBlock* block) {
  guest::StackFrame frame(g.ctx, 128);
  CameraPass* pass = ScenePass(Scene()->current_pass);
  for (game::BrakePoints& brakes : points->brakes) {
    BrakesDrawMorphed(g, &brakes, pass, block);  // BrakePoints::DrawMorphed
  }
  if (Scene()->model_set == 0) {
    CopyRimWeights(points, points->rims_a);
    for (game::RimPoints& rim : points->rims_a) {
      RimADrawMorphed(g, &rim, pass, block);  // RimPoints::DrawAMorphed
    }
  }
  for (game::TirePoints& tire : points->tires) {
    TireDrawMorphed(g, &tire, pass, block);  // TirePoints::DrawMorphed
  }
}

// SceneWheels::Draw (sub_820ECA60): the morphing draws when the wheels
// record's morph word is set.
void SceneWheelsDraw(Guest& g, game::SceneWheels* wheels, SceneModelBlock* block) {
  if (wheels->record.unknown_4[1] != 0) {
    WheelPointsDrawMorphed(g, &wheels->points, block);
  } else {
    WheelPointsDraw(g, &wheels->points, block);
  }
}

}  // namespace

void game::SceneWheelsDraw(Guest& g, SceneWheels* wheels, SceneModelBlock* block) {
  ::SceneWheelsDraw(g, wheels, block);
}

// The needles' and wheels' steps on their own (their callers above are native):
// Dial::Angle (r3 the range, r4 the image, r5 the block; f1),
// Dial::TachometerAngles (r3 the marks, r4 the block, r5 the interior record,
// r6 and r7 the angles' addresses), WheelPoints::Draw and DrawMorphed (r3 the
// points, r4 the block).
extern "C" GUEST_FUNC(sub_820D32D0) {
  SBX_PART_DRAWS_FALLBACK(sub_820D32D0)
  ctx.fpscr.disableFlushMode();
  ctx.f1.f64 = double(DialAngle(At<DialRange>(ctx.r3.u32), ctx.r4.u32,
                                At<SceneModelBlock>(ctx.r5.u32)));
}

extern "C" GUEST_FUNC(sub_820D3388) {
  SBX_PART_DRAWS_FALLBACK(sub_820D3388)
  float speed_angle = 0.0f;
  float revs_angle = 0.0f;
  ctx.fpscr.disableFlushMode();
  DialTachometerAngles(At<PaintRecord>(ctx.r3.u32), At<SceneModelBlock>(ctx.r4.u32),
                       *At<u32_be>(ctx.r5.u32), &speed_angle, &revs_angle);
  *At<f32_be>(ctx.r6.u32) = speed_angle;
  *At<f32_be>(ctx.r7.u32) = revs_angle;
}

extern "C" GUEST_FUNC(sub_820EC668) {
  SBX_PART_DRAWS_FALLBACK(sub_820EC668)
  WheelPointsDraw(g, At<WheelPoints>(ctx.r3.u32), At<SceneModelBlock>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820EC7A0) {
  SBX_PART_DRAWS_FALLBACK(sub_820EC7A0)
  WheelPointsDrawMorphed(g, At<WheelPoints>(ctx.r3.u32), At<SceneModelBlock>(ctx.r4.u32));
}

// --- The car's draw update (SceneModel::DrawUpdate, wrapped: src/subtick/per_frame_logic.cpp) ---

namespace {

using game::SceneLights;
using game::SceneModel;
using game::SceneParts;
using game::SceneTraffic;

// SceneModelRecord::kind of this console's players' cars.
constexpr uint32_t kPlayerCarKind = 2;
// The car shader's lights 2 to 5 the draw update clears after the body.
constexpr int kFirstClearedLight = 2;
constexpr int kLastClearedLight = 5;
// The values the draw update clears the car shader's lights 2 to 5 to.
struct ClearedLight {
  Vector diffuse;
  Vector ambient;
  Vector direction;
  Vector shape;
};
GUEST_SIZE(ClearedLight, 64);

// The draw options the shadows use: 0x8 the light kits, 0x10 the body
// pass's shadow, 0x20 to 0x80 the lights' shadows.
constexpr uint32_t kShadowOptions = 0xF8;
constexpr uint32_t kLightKitOption = 0x8;
// A car this far behind the camera (its clip w) isn't drawn.
constexpr float kBehindCamera = -12.0f;  // [0x820029FC]
// A car this far above or below the viewer's car casts no shadows.
constexpr float kShadowHeight = 5.0f;  // [0x82002DD4]
// The light kits' height off the ground in the front end.
constexpr float kFrontEndKitHeight = 0.001f;  // [0x820029B0]

// The car scene's pose block of a scene model (the draw flags onward).
SceneModelBlock* PoseBlock(SceneModel* model) {
  return At<SceneModelBlock>(AddressOf(&model->draw_flags));
}

// The racer whose view camera pass `pass` is: in a system link race with the
// second car model, 1 while the link list isn't in use, else 0 (as
// CarDrawModelSet picks); pass 2 is the second player's view.
uint32_t RacerOfView(uint32_t pass) {
  if (pass == 2) {
    return 1;
  }
  const auto* race = At<game::RaceData>(*At<u32_be>(game::kRaceDataPointer));
  if (race->play_mode != game::RaceData::kPlaySystemLink || race->racers.unknown_444768[1] != 2) {
    return 0;
  }
  return At<game::SystemLinkMode>(game::kSystemLinkMode)->list_in_use == 0 ? 1 : 0;
}

}  // namespace

namespace game {

// sub_820DA820: whether a car at `position` (world) casts its shadows in the
// view of camera pass `pass`: false when the viewing racer's car is more than
// 5 units above or below it. Passes 4 on, no vehicles or no viewing racer:
// true.
bool CarShadowsInView(Guest& g, uint32_t pass, const Vector* position) {
  StackFrame frame(g.ctx, 192);
  if (VehicleGet(0) == nullptr || pass >= 4) {
    return true;
  }
  const uint32_t vehicle = RacerVehicle(g, RacerOfView(pass));
  if (vehicle == 0) {
    return true;
  }
  Vector* viewer = At<Vector>(frame.Local(80));
  Matrix* matrix = At<Matrix>(frame.Local(96));
  vu::ScalarFloats(g);
  *viewer = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  renderer::Memcpy(g, AddressOf(matrix), AddressOf(&At<Vehicle>(vehicle)->dynamics.matrix_3312),
                   64u);  // memcpy
  VectorTransform(g, viewer, matrix, viewer);
  vu::ScalarFloats(g);
  const float height = std::fabs(viewer->y - position->y);
  return !(height > kShadowHeight);
}

}  // namespace game

namespace {

// SceneTraffic::Draw (sub_820E6630): the traffic car in the scene's pass,
// then its six part models' shapes into the shadow passes' depth: the
// ground pass's (option 0x4, both alpha kinds), the body pass's (option
// 0x10), and in a race once per lit light (the first three, options 0x20,
// 0x40, 0x80) through that light's projection. Each swaps the depth keys for
// the pass's key (the scene's words from +5024 on, as PartsDrawShadows).
void SceneTrafficDraw(Guest& g, SceneTraffic* traffic, SceneModelBlock* block) {
  StackFrame frame(g.ctx, 1248);
  auto matrix = [&](uint32_t at) { return At<Matrix>(frame.Local(at)); };
  *matrix(80) = Identity();
  Matrix* world = matrix(144);
  *world = *matrix(80);
  CarLighting* lighting = At<CarLighting>(frame.Local(464));
  vu::ScalarFloats(g);
  for (Matrix& m : lighting->projections) {
    m.right.w = 1.0f;
    m.up.w = 1.0f;
    m.forward.w = 1.0f;
    m.position.w = 1.0f;
  }
  if (traffic->scene->model_set == 1) {
    game::CarLightingGather(g, lighting, Transform(block), 1);
  }
  TrafficDraw(g, &traffic->points, block);
  game::MatrixMultiply(g, world, world, Transform(block));
  CarScene* scene = Scene();
  auto words = [scene](uint32_t i) -> uint32_t {
    return *guest::Element<u32_be>(AddressOf(&scene->current_pass), i);
  };
  u32_be* depth_key = At<u32_be>(kDepthKey);
  u32_be* depth_key2 = At<u32_be>(kDepthKey2);
  uint32_t saved = *depth_key;
  // The depth keys set to `key` around `body`, then put back.
  auto with_key = [&](uint32_t key, auto&& body) {
    scene->saved_depth_key = saved;
    scene->saved_depth_key2 = uint32_t(*depth_key2);
    *depth_key = key;
    *depth_key2 = key;
    body();
    *depth_key2 = uint32_t(scene->saved_depth_key2);
    saved = scene->saved_depth_key;
    *depth_key = saved;
  };
  // Each lit light: its option, its key's word, and where its product goes.
  struct LightShadow {
    uint32_t option;
    uint32_t product;
  };
  static constexpr LightShadow kLights[3] = {{0x20, 80}, {0x40, 272}, {0x80, 208}};
  for (int i = 0; i < 6; i++) {
    const u32_be& part = traffic->part_models[i];
    auto model = [&] { return At<Model>(part); };
    const int32_t shapes = int32_t(model()->shape_count);
    for (int32_t shape = 0; shape < shapes; shape++) {
      CameraPass* ground = ScenePass(words(1));
      if (IsPass(ground) && (scene->draw_options & 0x4u) != 0) {
        Matrix* view_projection = matrix(400);
        renderer::Memcpy(g, AddressOf(view_projection), AddressOf(ViewProjection(ground)), 64u);  // memcpy
        with_key(words(8), [&] {
          game::ModelDrawShapeDepth(g, model(), view_projection, world, uint32_t(shape), 0, 0, 0);
          game::ModelDrawShapeDepth(g, model(), view_projection, world, uint32_t(shape), 1, 0, 0);
        });
      }
      CameraPass* body = ScenePass(words(2));
      if (!IsPass(body)) {
        continue;
      }
      Matrix* view_projection = matrix(336);
      renderer::Memcpy(g, AddressOf(view_projection), AddressOf(ViewProjection(body)), 64u);  // memcpy
      if ((scene->draw_options & 0x10u) != 0) {
        with_key(words(9), [&] {
          game::ModelDrawShapeDepth(g, model(), view_projection, world, uint32_t(shape), 0, 0, 0);
        });
      }
      for (int k = 0; k < 3; k++) {
        if (lighting->lit[k] == 0 || (scene->draw_options & kLights[k].option) == 0) {
          continue;
        }
        with_key(words(10 + k), [&] {
          Matrix* product = matrix(kLights[k].product);
          vu::ScalarFloats(g);
          product->right.w = 1.0f;
          product->up.w = 1.0f;
          product->forward.w = 1.0f;
          product->position.w = 1.0f;
          game::MatrixMultiply(g, product, world, &lighting->projections[k]);
          game::ModelDrawShapeDepth(g, model(), view_projection, product, uint32_t(shape), 0, 0, 0);
        });
      }
    }
  }
}

// SceneLights::Draw (sub_820DDAD0): with the scene's light kit option, the
// kit's front, side and rear groups through a copy of the pose block, in
// camera pass 0 in the front end (the kit lifted 0.001 off the ground, and
// placed at the origin when the block's +724 asks) or the scene's light kit
// pass in a race. The blink frames advance unless the scene holds them, and
// the glow pass word is flipped around the draws.
void SceneLightsDraw(Guest& g, SceneLights* lights, SceneModelBlock* block) {
  StackFrame frame(g.ctx, 976);
  CarScene* scene = Scene();
  SceneModelBlock* pose = At<SceneModelBlock>(frame.Local(208));
  game::SceneModelBlockConstruct(pose);  // SceneModelBlock::SceneModelBlock
  Matrix* view_projection = At<Matrix>(frame.Local(144));
  vu::ScalarFloats(g);
  view_projection->right.w = 1.0f;
  view_projection->up.w = 1.0f;
  view_projection->forward.w = 1.0f;
  view_projection->position.w = 1.0f;
  if ((scene->draw_options & kLightKitOption) == 0) {
    return;
  }
  renderer::Memcpy(g, AddressOf(pose), AddressOf(block), uint32_t(sizeof(SceneModelBlock)));  // memcpy
  if (lights->scene->model_set == 0) {
    game::MatrixCopy(g, view_projection, ViewProjection(At<CameraPass>(game::kCameraPasses)));
    vu::ScalarFloats(g);
    pose->transform.position.y = kFrontEndKitHeight;
    if (pose->unknown_724[0] != 0) {
      Matrix* identity = At<Matrix>(frame.Local(80));
      *identity = Identity();
      pose->transform = *identity;
      pose->transform.position.y = kFrontEndKitHeight;
    }
  } else {
    game::MatrixCopy(g, view_projection, ViewProjection(ScenePass(scene->light_kit_pass)));
  }
  if (lights->scene->unknown_5000 == 0) {
    subtick::PerFrameLogic_AdvanceBlinks(
        g, AddressOf(&lights->points));  // LightPoints::AdvanceBlinks (wrapped)
  }
  FlipGlowPass();
  Matrix* copy = At<Matrix>(frame.Local(80));
  for (int which = 0; which < 3; which++) {
    renderer::Memcpy(g, AddressOf(copy), AddressOf(view_projection), 64u);  // memcpy
    DrawGroup(g, &lights->points.groups[which], which,
              int64_t(lights->points.blink_frames[which + 1]), pose, copy);
  }
  FlipGlowPass();
}

// SceneCockpit::Draw (sub_820DC108): the cockpit's body for sets a and b.
void SceneCockpitDraw(Guest& g, SceneCockpit* cockpit, SceneModelBlock* block) {
  if (cockpit->scene->model_set >= 2) {
    return;
  }
  CockpitDrawBody(g, cockpit, block);
}

// SceneParts::Draw (sub_820E2AB0): the front end's draw for set a, the
// race's for set b.
void ScenePartsDraw(Guest& g, SceneParts* parts, SceneModelBlock* block) {
  const uint32_t set = parts->scene->model_set;
  if (set == 0) {
    PartsDrawFrontEnd(g, &parts->points, block);
  } else if (set == 1) {
    PartsDrawRace(g, &parts->points, block);
  }
}

// A traffic car not yet ready: its body and wheels finished (the wheels
// then take the body's tire positions), then the wheels' points and the
// palettes. False while either is loading.
bool FinishTrafficModel(Guest& g, SceneModel* model) {
  if (model->traffic_ready == 0) {
    model->traffic_ready = SceneTrafficFinish(g, model->traffic);  // SceneTraffic::Finish
    if (model->traffic_ready != 0) {
      model->wheels->tire_positions = AddressOf(model->traffic->body->tire_positions);
    }
  }
  if (model->wheels_ready == 0) {
    model->wheels_ready = SceneWheelsFinish(g, model->wheels);  // SceneWheels::Finish
  }
  if (model->traffic_ready != 0 && model->wheels_ready != 0) {
    model->ready = 1;
  }
  if (model->ready == 0) {
    return false;
  }
  if (model->wheels_ready != 0) {
    SceneWheelsSetUpPoints(g, model->wheels);  // SceneWheels::SetUpPoints
  }
  SceneModelApplyPalettes(g, model);  // SceneModel::ApplyPalettes
  return true;
}

// A car not yet ready: each part finished in turn (the decals once the car
// model's are drawn); ready when all are (the cockpit only in a race), then
// the palettes, the wheels' points, the vinyls, the paint, the light kit's
// record and the wheels' paint. False while any is loading.
bool FinishCarModel(Guest& g, SceneModel* model) {
  if (model->car_model_ready == 0) {
    model->car_model_ready = game::CarModelReady(model->car_model->model);
  }
  if (model->car_model->model->loads.decals_state == 3) {
    model->decals_ready = 1;
  }
  if (model->parts_ready == 0) {
    model->parts_ready = ScenePartsFinish(g, model->parts);  // SceneParts::Finish
  }
  if (model->interior_ready == 0) {
    model->interior_ready = SceneInteriorFinish(g, model->interior);  // SceneInterior::Finish
  }
  if (model->cockpit_ready == 0) {
    model->cockpit_ready = SceneCockpitFinish(g, model->cockpit);  // SceneCockpit::Finish
  }
  if (model->lights_ready == 0) {
    model->lights_ready = SceneLightsFinish(g, model->lights);  // SceneLights::Finish
  }
  if (model->wheels_ready == 0) {
    model->wheels_ready = SceneWheelsFinish(g, model->wheels);  // SceneWheels::Finish
  }
  const bool cockpit_needed = model->scene->model_set != 0;
  if (model->car_model_ready != 0 && model->parts_ready != 0 && model->interior_ready != 0 &&
      model->decals_ready != 0 && (!cockpit_needed || model->cockpit_ready != 0) &&
      model->wheels_ready != 0 && model->lights_ready != 0) {
    model->ready = 1;
  }
  if (model->ready == 0) {
    return false;
  }
  SceneModelApplyPalettes(g, model);  // SceneModel::ApplyPalettes
  if (model->wheels_ready != 0) {
    SceneWheelsSetUpPoints(g, model->wheels);  // SceneWheels::SetUpPoints
  }
  CarPartsSetVinylTextures(g, model->parts->parts);  // CarParts::SetVinylTextures
  game::SceneModelApplyPaint(g, model);
  if (model->ready != 0 && model->record.kind != SceneModel::kTraffic && model->lights != nullptr) {
    SceneLightsApplyRecord(g, model->lights,
                           AddressOf(&model->record.pool4));  // SceneLights::ApplyRecord
  }
  game::SceneModelApplyWheelPaint(g, model);
  return true;
}

// The second wheels (a wheel change) once loaded take the first's place:
// the first go back to their pool, and the new ones get their points, their
// palette and the wheels' paint.
void SwapInSecondWheels(Guest& g, SceneModel* model) {
  model->unknown_5112 = SceneWheelsFinish(g, model->second_wheels);  // SceneWheels::Finish
  if (model->unknown_5112 == 0) {
    return;
  }
  game::ScenePoolsReleaseB(g, model->scene, 5, model->wheels->header.index);
  model->second_wheels_added = 0;
  game::SceneWheels* wheels = model->second_wheels;
  model->unknown_5112 = 0;
  model->second_wheels = nullptr;
  model->wheels = wheels;
  SceneWheelsSetUpPoints(g, wheels);             // SceneWheels::SetUpPoints
  WheelsApplyPalette(g, model->wheels->wheels);  // Wheels::ApplyPalette
  game::SceneModelApplyWheelPaint(g, model);
}

// The light kits in the scene's light kit pass, under its render queue key.
void DrawLightKits(Guest& g, SceneModel* model, SceneModelBlock* block) {
  CarScene* scene = Scene();
  if (!IsPass(ScenePass(scene->light_kit_pass))) {
    return;
  }
  u32_be* group0_key = At<u32_be>(kGroup0Key);
  u32_be* group1_key = At<u32_be>(kGroup1Key);
  const uint32_t key = scene->light_kit_key;
  scene->saved_group0_key = uint32_t(*group0_key);
  scene->saved_group1_key = uint32_t(*group1_key);
  *group0_key = key;
  *group1_key = key;
  SceneLightsDraw(g, model->lights, block);
  scene = Scene();
  *group1_key = uint32_t(scene->saved_group1_key);
  *group0_key = uint32_t(scene->saved_group0_key);
}

}  // namespace

namespace game {

// SceneModel::DrawUpdate (Car::DrawUpdate, sub_820DA930): once per view,
// the boost gauge lowered by 1.0 (the tick sets it again). A car shown and
// not being released is then culled in a race when it is more than 12
// units behind the camera, and loses its shadows when the viewing car is
// far above or below it. Until ready its parts are finished and set up
// (FinishTrafficModel, FinishCarModel); a waiting wheel change swaps in.
// Drawn: a traffic car's body and wheels; the cockpit alone in a cockpit
// view; else the light kits, the body, the wheels and the interior, with
// the car shader's lights 2 to 5 cleared after the body.
void SceneModelDrawUpdate(Guest& g, SceneModel* model) {
  StackFrame frame(g.ctx, 304);
  vu::ScalarFloats(g);
  model->boost = model->boost - 1.0f;
  if (model->unknown_4296 == 0 || model->release_pending != 0) {
    return;
  }
  SceneModelBlock* block = PoseBlock(model);
  if (model->scene->model_set != 0) {
    CarScene* scene = Scene();
    Vector* position = At<Vector>(frame.Local(80));
    Vector* clip = At<Vector>(frame.Local(160));
    *position = Vector{0.0f, 0.0f, 0.0f, 1.0f};
    clip->w = 1.0f;
    VectorTransform(g, position, &model->transform, position);
    VectorTransform(g, clip, ViewProjection(ScenePass(scene->current_pass)), position);
    vu::ScalarFloats(g);
    if (clip->w < kBehindCamera) {
      return;
    }
    if (!CarShadowsInView(g, scene->current_pass, position)) {
      scene->draw_options = scene->draw_options & ~kShadowOptions;
    }
  }
  if (model->record.kind == SceneModel::kTraffic) {
    if (model->ready == 0 && !FinishTrafficModel(g, model)) {
      return;
    }
    SceneTrafficDraw(g, model->traffic, block);
    hooks::SceneWheelsDraw(g, model->wheels, block);  // SceneWheels::Draw (wrapped)
    return;
  }
  if (model->ready == 0 && !FinishCarModel(g, model)) {
    return;
  }
  if (model->second_wheels_added != 0) {
    SwapInSecondWheels(g, model);
  }
  if (model->record.kind == kPlayerCarKind && model->unknown_4300 != 0) {
    // The cockpit view: only the cockpit.
    SceneCockpit* cockpit = model->cockpit;
    if (cockpit == nullptr) {
      return;
    }
    if (model->cockpit_ready == 0) {
      model->cockpit_ready = SceneCockpitFinish(g, cockpit);  // SceneCockpit::Finish
    }
    if (model->cockpit_ready != 0) {
      SceneCockpitDraw(g, model->cockpit, block);
    }
    return;
  }
  DrawLightKits(g, model, block);
  ScenePartsDraw(g, model->parts, block);
  // The cleared lights' values, made in the frame and copied to each.
  CarScene* scene = Scene();
  ClearedLight* cleared = At<ClearedLight>(frame.Local(96));
  vu::ScalarFloats(g);
  cleared->diffuse = Vector{0.0f, 0.0f, 0.0f, 0.0f};
  cleared->ambient = Vector{0.0f, 0.0f, 0.0f, 0.0f};
  cleared->direction = Vector{0.0f, 0.0f, 0.0f, 0.0f};
  cleared->shape = Vector{0.0f, 0.0f, 1.0f, 0.0f};
  for (int light = kFirstClearedLight; light <= kLastClearedLight; light++) {
    const uint32_t slot = 16 * uint32_t(light);
    CopyVector(kLightDiffuse + slot, cleared->diffuse);
    CopyVector(kLightAmbient + slot, cleared->ambient);
    CopyVector(kLightUps + slot, cleared->direction);
    *At<game::LightCone>(kLightCones + slot) = scene->lighting.cone_176;
    CopyVector(kLightCones2 + slot, cleared->shape);
  }
  hooks::SceneWheelsDraw(g, model->wheels, block);  // SceneWheels::Draw (wrapped)
  SceneInteriorDraw(g, model->interior, block);
}

}  // namespace game

// sub_820DA820: r3 the car scene's +5024 (its current pass), r4 the car's
// position.
extern "C" GUEST_FUNC(sub_820DA820) {
  SBX_PART_DRAWS_FALLBACK(sub_820DA820)
  ctx.r3.u64 = game::CarShadowsInView(g, *At<u32_be>(ctx.r3.u32), At<Vector>(ctx.r4.u32)) ? 1 : 0;
}

// The car's draws: r3 the object, r4 the pose block.
extern "C" GUEST_FUNC(sub_820E6630) {
  SBX_PART_DRAWS_FALLBACK(sub_820E6630)
  SceneTrafficDraw(g, At<SceneTraffic>(ctx.r3.u32), At<SceneModelBlock>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820DDAD0) {
  SBX_PART_DRAWS_FALLBACK(sub_820DDAD0)
  SceneLightsDraw(g, At<SceneLights>(ctx.r3.u32), At<SceneModelBlock>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820DC108) {
  SBX_PART_DRAWS_FALLBACK(sub_820DC108)
  SceneCockpitDraw(g, At<SceneCockpit>(ctx.r3.u32), At<SceneModelBlock>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820E2AB0) {
  SBX_PART_DRAWS_FALLBACK(sub_820E2AB0)
  ScenePartsDraw(g, At<SceneParts>(ctx.r3.u32), At<SceneModelBlock>(ctx.r4.u32));
}
