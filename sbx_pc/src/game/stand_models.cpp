// The garage stand's car: the setters the tuning
// screens change it through, the second wheels' steps, the stage's scene
// model, its animations and its step (the lights, the car's pose, the draws).

#include "base/float_convert.h"
#include "debug/frame_state_diff.h"
#include "game/part_catalog.h"
#include "game/scene.h"
#include "game/accessories.h"
#include "game/material_passes.h"
#include "game/stand_models.h"

#include "base/settings.h"
#include "game/car_makers.h"
#include "game/c_runtime.h"
#include "game/car_spec.h"
#include "game/front_end_movies.h"
#include "game/garage_stage.h"
#include "game/load_poll.h"
#include "game/matrix_math.h"
#include "game/physics.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/table_refs.h"
#include "game/vector_unit.h"
#include "hooks/unlock_cut_cars.h"
#include "game/camera_modes.h"
#include "game/front_end_car_draw.h"
#include "renderer/buffers.h"

#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <cstring>


namespace {

using game::CarData;
using game::CarScene;
using game::GarageStage;
using game::GarageStageHolder;
using game::GaugeChoice;
using game::InteriorRecord;
using game::PartsPoints;
using game::SceneInterior;
using game::SceneWheels;
using game::RecordLayer;
using game::SceneModel;
using game::SceneModelRecord;
using game::StandScreens;
using game::TuningScreen;
using game::Vector;
using game::Wheels;
using game::WheelsRecord;
using guest::AddressOf;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;


constexpr uint32_t kCarScene = 0x826B2B24;  // Holds the car scene (the second set).
constexpr uint32_t kStageModelPool = 7;

constexpr float kOne = 1.0f;            // 0x82000A20
constexpr float kLightsOnValue = 0.0f;  // 0x82000A24
constexpr float kFlipScale = -1.0f;     // 0x82001BD8

GarageStageHolder* CurrentHolder() {
  return At<StandScreens>(*At<u32_be>(game::kStandScreens))->holder;
}

// ScenePools::GetB
SceneModel* StageModel(Guest& g, GarageStageHolder* holder) {
  const uint32_t scene = *At<u32_be>(kCarScene);
  return At<SceneModel>((AddressOf(game::CarScenePoolObject(At<CarScene>(scene), kStageModelPool, uint32_t(holder->stage->model_index)))));
}

// SceneModel::ApplyRecord: 0 while the model is still loading.
uint32_t ApplyRecord(Guest& g, SceneModel* model) { return game::SceneModelApplyRecord(g, model); }

InteriorRecord& Interior(SceneModel* model) { return model->record.interior; }

// Not range-checked, as in the original.
GaugeChoice& Choice(SceneModel* model, uint32_t choice) { return Interior(model).Gauge(choice); }

// The first six layers are the decals, then eight groups of six stickers.
RecordLayer& Layer(SceneModel* model, uint32_t index) {
  // Not range-checked, as in the original (the address wraps in guest memory).
  return *guest::Element<RecordLayer>(AddressOf(model->record.car.layers), index);
}

// --- The stage's model ---

// GarageStage::MakeModel's frame. The record stays in guest memory because
// the model's set-up copies it with memcpy.
struct MakeModelFrame {
  uint8_t unknown_0[80];
  SceneModelRecord record;
  uint8_t unknown_4324[60];
};
GUEST_OFFSET(MakeModelFrame, record, 80);
GUEST_SIZE(MakeModelFrame, 4384);

// GarageStage::MakeModel
//
// The record's constructor and reset leave a few bytes unwritten (among
// them the cockpit record's interior variant, +20): they hold what the frame
// held and are copied as the original copies them. Nothing reads the variant
// before SceneModel::Build or ApplyRecord fills it in.
void MakeModel(Guest& g, GarageStageHolder* holder, uint32_t block, uint32_t draw_word) {
  guest::StackFrame frame(g.ctx, uint32_t(sizeof(MakeModelFrame)));
  const uint32_t scene = *At<u32_be>(kCarScene);
  if (holder->stage->has_model != 0) {
    return;
  }
  SceneModelRecord* record = &At<MakeModelFrame>(frame.Local(0))->record;
  game::SceneModelRecordInit(*record);
  game::SceneModelRecordReset(*record);
  record->car.unknown_0 = int32_t(block);
  holder->stage->model_index = (game::CarScenePoolClaim(At<CarScene>(scene), kStageModelPool));  // ScenePools::ClaimB
  SceneModel* model = At<SceneModel>(game::ScenePoolsSetUpB(
      g, At<CarScene>(scene), kStageModelPool, holder->stage->model_index, AddressOf(record)));
  model->unknown_4296 = draw_word;
  holder->stage->draw_word = draw_word;
  holder->stage->has_model = 1;
  At<StandScreens>(*At<u32_be>(game::kStandScreens))->unknown_20 = 1;
}

// --- The parts and the interior ---

// GarageStage::SetPart: slots 6 and 7, and 8 and 9, share a word; 13 has
// none.
constexpr int kPartWord[16] = {0, 1, 2, 3, 4, 5, 6, 6, 7, 7, 8, 9, 10, -1, 11, 12};

uint32_t SetPart(Guest& g, GarageStageHolder* holder, uint32_t slot, uint32_t word) {
  SceneModel* model = StageModel(g, holder);
  if (slot < 16 && kPartWord[slot] >= 0) {
    model->record.parts.unknown_0[kPartWord[slot]] = word;
  }
  return ApplyRecord(g, model);
}

// GarageStage::SetParts: parts[6] is the aero set's word.
uint32_t SetParts(Guest& g, GarageStageHolder* holder, const uint32_t (&words)[6]) {
  SceneModel* model = StageModel(g, holder);
  u32_be* parts = model->record.parts.unknown_0;
  parts[0] = words[0];
  parts[2] = words[1];
  parts[3] = words[2];
  parts[10] = words[3];
  parts[5] = words[4];
  parts[4] = words[5];
  parts[6] = 0;
  return ApplyRecord(g, model);
}

// GarageStage::SetInteriorClass: not re-applied.
SceneModel* SetInteriorClass(Guest& g, GarageStageHolder* holder, int32_t value) {
  SceneModel* model = StageModel(g, holder);
  Interior(model).unknown_0[1] = value >= 7 ? 2 : value >= 3 ? 1 : 0;
  return model;
}

// GarageStage::SetInteriorWord
uint32_t SetInteriorWord(Guest& g, GarageStageHolder* holder, int32_t kind, uint32_t word) {
  SceneModel* model = StageModel(g, holder);
  InteriorRecord& interior = Interior(model);
  if (kind == 1) {
    interior.unknown_104[0] = word;
  } else if (kind == 4) {
    interior.unknown_0[24] = word;
  } else if (kind == 5) {
    interior.unknown_0[23] = word;
  }
  return ApplyRecord(g, model);
}

// GarageStage::SetInteriorLevel
uint32_t SetInteriorLevel(Guest& g, GarageStageHolder* holder, int32_t level) {
  SceneModel* model = StageModel(g, holder);
  InteriorRecord& interior = Interior(model);
  interior.unknown_104[0] = level < 3 ? 0 : level < 6 ? 1 : 2;
  interior.unknown_104[1] = level < 1 ? 0 : 1;
  return ApplyRecord(g, model);
}

// GarageStage::SetInteriorPair
uint32_t SetInteriorPair(Guest& g, GarageStageHolder* holder, uint32_t index, uint32_t word) {
  SceneModel* model = StageModel(g, holder);
  Interior(model).unknown_100 = int32_t(index);
  Interior(model).unknown_0[24] = word;
  return ApplyRecord(g, model);
}

// GarageStage::SetChoice and ClearChoice
uint32_t SetChoice(Guest& g, GarageStageHolder* holder, uint32_t choice, uint32_t image,
                   uint32_t texture) {
  SceneModel* model = StageModel(g, holder);
  GaugeChoice& entry = Choice(model, choice);
  entry.enabled = 1;
  entry.image = image;
  entry.texture = int32_t(texture);
  return ApplyRecord(g, model);
}

uint32_t ClearChoice(Guest& g, GarageStageHolder* holder, uint32_t choice) {
  SceneModel* model = StageModel(g, holder);
  Choice(model, choice).enabled = 0;
  return ApplyRecord(g, model);
}

// GarageStage::SetAero and SetAero2
uint32_t SetCarWord(Guest& g, GarageStageHolder* holder, int index, uint32_t word) {
  SceneModel* model = StageModel(g, holder);
  model->record.car.unknown_3676[index] = word;
  return ApplyRecord(g, model);
}

// SceneInterior::SetRecord: also copies into the first set's interior.
// Returns the second memcpy's result.
uint32_t SceneInteriorSetRecord(Guest& g, SceneInterior* interior, const InteriorRecord* record) {
  const uint32_t bytes = uint32_t(sizeof(InteriorRecord));
  renderer::Memcpy(g, AddressOf(&interior->record), AddressOf(record), bytes);  // memcpy
  return renderer::Memcpy(g, AddressOf(&interior->interior->record), AddressOf(record), bytes);  // memcpy
}

// SceneModel::ApplyInterior
uint32_t ApplyInterior(Guest& g, SceneModel* model) {
  return SceneInteriorSetRecord(g, model->interior, &model->record.interior);
}

// GarageStage::SetAccessory: accessory 3 is none.
uint32_t SetAccessory(Guest& g, GarageStageHolder* holder, int32_t accessory, uint32_t word) {
  SceneModel* model = StageModel(g, holder);
  Interior(model).accessory = accessory;
  Interior(model).unknown_116 = word;
  return ApplyInterior(g, model);
}

// --- Paint, decals, stickers, lights ---

// GarageStage::SetColor0 to SetColor5: pieces 3 to 5 set the same colors
// as 0 to 2 but apply the wheels' paint, which reads the wheels' own colors,
// so the change shows only at the next body paint. The game never passes
// 3 to 5.
void SetColor(Guest& g, GarageStageHolder* holder, uint32_t piece, float h, float s, float v) {
  SceneModel* model = StageModel(g, holder);
  Vector& color = model->record.car.unknown_16[piece % 3];
  color.x = h;
  color.y = s;
  color.z = v;
  color.w = kOne;
  if (piece < 3) {
    game::SceneModelApplyPaint(g, model);
  } else {
    game::SceneModelApplyWheelPaint(g, model);
  }
}

// GarageStage::SetDecalA and SetDecalB: entries 0 to 2 are layers 2, 1, 0
// for A and 5, 4, 3 for B. Not re-applied.
SceneModel* SetDecal(Guest& g, GarageStageHolder* holder, uint32_t first_layer, uint32_t entry,
                     uint32_t word, uint32_t flip, float x, float y, float angle, float size) {
  SceneModel* model = StageModel(g, holder);
  if (entry > 2) {
    return model;  // The original reads past its three-entry table.
  }
  RecordLayer& layer = Layer(model, first_layer + 2 - entry);
  layer.unknown_16.x = x;
  layer.unknown_0 = int32_t(word);
  layer.unknown_16.y = y;
  layer.unknown_4 = flip;
  layer.unknown_32 = angle;
  layer.unknown_48.y = size;
  layer.unknown_48.x = flip != 0 ? size * kFlipScale : size;
  return model;
}

// GarageStage::SetSticker: an area outside 0 to 6 uses the last group. Not
// re-applied; the caller reloads the decals after its five.
constexpr uint32_t kStickerKinds[7] = {8, 2, 1, 3, 4, 7, 6};
constexpr uint32_t kLastStickerKind = 5;

using Sticker = game::GarageSticker;

SceneModel* SetSticker(Guest& g, GarageStageHolder* holder, const Sticker& sticker) {
  SceneModel* model = StageModel(g, holder);
  const bool known = sticker.area >= 0 && sticker.area <= 6;
  const uint32_t group = known ? uint32_t(sticker.area) + 1 : 8;
  RecordLayer& layer = Layer(model, 6 * group + sticker.slot);
  layer.kind = known ? kStickerKinds[sticker.area] : kLastStickerKind;
  layer.unknown_0 = int32_t(sticker.id);
  layer.unknown_4 = sticker.flag;
  layer.unknown_16 = sticker.position;
  layer.unknown_32 = sticker.angle;
  layer.unknown_48 = sticker.size;
  return model;
}

// GarageStage::SetDecalWord: the model is fetched again for the reload.
void SetDecalWord(Guest& g, GarageStageHolder* holder, uint32_t word) {
  StageModel(g, holder)->record.car.unknown_3676[3] = word;
  game::SceneModelReloadDecals(g, StageModel(g, holder));
}

// SceneParts::LightValue
float LightValue(const PartsPoints& points) {
  return reinterpret_cast<const f32_be&>(points.unknown_27664[0]);
}

// GarageStage::SetLightsOn
SceneModel* SetLightsOn(Guest& g, GarageStageHolder* holder, uint32_t on) {
  SceneModel* model = StageModel(g, holder);
  if (on != 0) {
    model->lights_on = 1;
    model->light_value = kLightsOnValue;
  } else {
    model->lights_on = 0;
    model->light_value = LightValue(model->parts->points);
  }
  return model;
}

// GarageStage::ClearLightKit: group 3 clears all three.
uint32_t ClearLightKit(Guest& g, GarageStageHolder* holder, int32_t group) {
  SceneModel* model = StageModel(g, holder);
  auto& colors = model->record.pool4.colors;
  if (group >= 0 && group <= 2) {
    colors[group].unknown_0 = 0;
  } else if (group == 3) {
    colors[1].unknown_0 = 0;
    colors[2].unknown_0 = 0;
    colors[0].unknown_0 = 0;
  }
  return game::SceneModelApplyLightKit(g, model);
}

// --- The wheels ---

// Wheels::SetRecord: returns memcpy's result.
uint32_t WheelsSetRecord(Guest& g, SceneWheels* wheels) {
  return game::WheelsSetRecord(g, wheels->wheels, AddressOf(&wheels->record));
}

// Wheels::SetTireTextures: PartModel::SetTexture with -1 for every pass.
uint32_t WheelsSetTireTextures(Guest& g, Wheels* models) {
  game::PartModelSetTexture(&models->loads.parts_48[0], models->record.unknown_4[2], -1);
  return game::PartModelSetTexture(&models->loads.parts_48[1], models->record.unknown_28, -1);
}

// SceneWheels::SetTireGrades
uint32_t SceneWheelsSetTireGrades(Guest& g, SceneWheels* wheels, uint32_t front,
                                  uint32_t rear) {
  wheels->record.unknown_4[2] = front;
  wheels->record.unknown_28 = rear;
  WheelsSetRecord(g, wheels);
  return WheelsSetTireTextures(g, wheels->wheels);
}

// GarageStage::SetTireGrade: `which` 1 front, 2 rear, 0 both.
uint32_t SetTireGrade(Guest& g, GarageStageHolder* holder, int32_t which, uint32_t grade) {
  SceneModel* model = StageModel(g, holder);
  WheelsRecord& record = model->record.wheels;
  if (which == 0 || which == 1) {
    record.unknown_4[2] = grade;
  }
  if (which == 0 || which == 2) {
    record.unknown_28 = grade;
  }
  return SceneWheelsSetTireGrades(g, model->wheels, record.unknown_4[2], record.unknown_28);
}

// TuningScreen::SetTireGrade
constexpr uint32_t kTireGrades[5] = {0, 1, 1, 2, 2};

void TuningScreenSetTireGrade(Guest& g, int32_t which, uint32_t choice) {
  if (which != 0 && which != 1 && which != 2) {
    return;
  }
  if (choice >= 5) {
    return;  // The original reads past its five-entry table.
  }
  SetTireGrade(g, CurrentHolder(), which, kTireGrades[choice]);
}

// SceneWheels::SetWord68 and SetCaliperTexture
uint32_t SceneWheelsSetWord68(Guest& g, SceneWheels* wheels, uint32_t word) {
  wheels->record.unknown_68[0] = word;
  return WheelsSetRecord(g, wheels);
}

uint32_t SceneWheelsSetCaliperTexture(Guest& g, SceneWheels* wheels, uint32_t texture) {
  wheels->record.caliper_texture = texture;
  WheelsSetRecord(g, wheels);
  return game::WheelsSetCaliperTexture(g, wheels->wheels);
}

// GarageStage::SetWheelExtras
uint32_t SetWheelExtras(Guest& g, GarageStageHolder* holder, uint32_t word, uint32_t texture) {
  SceneModel* model = StageModel(g, holder);
  model->record.wheels.unknown_68[0] = word;
  model->record.wheels.caliper_texture = texture;
  SceneWheelsSetWord68(g, model->wheels, word);
  return SceneWheelsSetCaliperTexture(g, model->wheels, model->record.wheels.caliper_texture);
}

// SceneWheels::SetSizes
void SceneWheelsSetSizes(Guest& g, SceneWheels* wheels, uint32_t a, uint32_t b,
                         const game::Record12& front, const game::Record12& rear) {
  wheels->record.unknown_68[2] = b;
  wheels->record.unknown_68[1] = a;
  wheels->record.unknown_44 = front;
  wheels->record.unknown_56 = rear;
  WheelsSetRecord(g, wheels);
}

// GarageStage::FitAxles
void FitAxles(Guest& g, GarageStageHolder* holder, uint32_t car) {
  guest::StackFrame frame(g.ctx, 1968);
  CarData* data = At<CarData>(frame.Local(80));
  game::CarDataConstruct(g, data);
  game::SetUpCarData(g, data, At<game::Car>(car));  // Car::SetupVehicle
  GarageStage* stage = holder->stage;
  Vector& front = stage->axle_positions[0];
  front.x = data->axles[0].position.x;
  front.y = data->axles[0].position.y;
  front.z = data->axles[0].position.z;
  front.w = kOne;
  Vector& rear = stage->axle_positions[1];
  rear.x = data->axles[1].position.x;
  rear.y = data->axles[1].position.y;
  rear.z = data->axles[1].position.z;
  rear.w = kOne;
}

// --- The selected garage car ---

// The saved car's first 1,880 bytes are a Car.
uint32_t SelectedCarId(const game::SaveData* save) {
  return At<game::Car>(AddressOf(save->garage.Selected().car))->car_id;
}

// --- The aero set ---

// Two entries per model block; -1 keeps the part.
constexpr uint32_t kAeroSetFlag = 8;  // In the body kit's word: the set is kept.

// GarageStage::SetAeroSet: `fifth` and `sixth` are used where the set has
// none.
uint32_t SetAeroSet(Guest& g, GarageStageHolder* holder, uint32_t set, uint32_t fifth, uint32_t sixth) {
  SceneModel* model = StageModel(g, holder);
  // The aero set table ends after block 17: a cut car keeps its own parts.
  if (hooks::CutCars_IsCutCarBlock(int32_t(model->record.car.unknown_0))) {
    model->record.parts.unknown_0[6] = 0;
    return ApplyRecord(g, model);
  }
  auto* save = game::SaveDataOf(0);
  const uint32_t car_id = SelectedCarId(save);
  const uint32_t level = set + 1;
  uint32_t kit_flags = 0;
  {
    guest::StackFrame frame(g.ctx, 224);
    const uint32_t parts = frame.Local(80), copy = frame.Local(128);
    const uint32_t found = guest::AddressOf(game::GetCarPartsInto(At<u32_be>(parts), car_id));  // Params::GetCarParts
    renderer::Memcpy(g, copy, found, 36u);                       // memcpy
    const uint32_t kit = guest::AddressOf(game::GetAeroPartOf(g, 82, At<game::AeroPart36>(parts), At<u32_be>(copy), level));  // AeroParts::Get82
    kit_flags = At<game::AeroPart>(kit)->unknown_24;
  }
  const uint32_t index = 2 * uint32_t(int32_t(model->record.car.unknown_0)) + set;
  const game::AeroSetEntry& entry = game::tables::kAeroSets[index];
  u32_be* words = model->record.parts.unknown_0;
  constexpr int kKept[4] = {0, 2, 3, 10};  // The parts record words of the first four.
  for (int i = 0; i < 4; i++) {
    if (entry.words[i] != -1) {
      words[kKept[i]] = uint32_t(int32_t(entry.words[i]));
    }
  }
  words[5] = entry.words[4] != -1 ? uint32_t(int32_t(entry.words[4])) : fifth;
  words[4] = entry.words[5] != -1 ? uint32_t(int32_t(entry.words[5])) : sixth;
  words[6] = (kit_flags & kAeroSetFlag) != 0 ? level : 0;
  return ApplyRecord(g, model);
}

// --- The wheel fitting ---

constexpr float kByteScale = 1.0f / 255.0f;  // 0x820021C0
constexpr float kWidthScale = 1000.0f;       // 0x82001BD4
constexpr float kHundred = 100.0f;           // 0x82002A10
constexpr int32_t kLastWheel = 178;

// Each wheel number's model, -1 for the stock wheel: the third word of
// the table GarageStage::SetWheel builds on its frame.
constexpr int8_t kWheelModels[kLastWheel + 1] = {
    -1, 0,  0,  0,  0,  1,  1,  1,  1,  2,  2,  2,  2,  3,  3,  3,  4,  4,  4,  4,  5,  5,  5,
    5,  5,  5,  6,  6,  6,  6,  7,  7,  7,  7,  8,  8,  8,  8,  8,  9,  9,  10, 11, 12, 12, 13,
    14, 15, 16, 17, 17, 17, 18, 18, 19, 19, 19, 19, 20, 20, 20, 21, 21, 22, 22, 23, 23, 23, 24,
    24, 24, 24, 25, 25, 26, 26, 26, 26, 27, 27, 27, 27, 27, 28, 28, 28, 29, 29, 29, 29, 30, 30,
    30, 30, 31, 32, 32, 32, 32, 33, 33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38,
    38, 39, 39, 39, 40, 40, 40, 40, 41, 42, 43, 44, 44, 44, 44, 44, 44, 45, 45, 45, 46, 46, 46,
    47, 47, 47, 47, 48, 48, 49, 49, 49, 50, 50, 50, 50, 51, 51, 52, 52, 52, 52, 53, 53, 54, 54,
    54, 55, 56, 56, 57, 58, 59, 59, 60, 61, 61, 61, 62, 62, 62, 63, 63, 63,
};

float FloatBits(uint32_t bits) { return std::bit_cast<float>(bits); }

void SetWheelColor(Vector& color, uint16_t hue, uint8_t saturation, uint8_t value) {
  color.x = float(hue);
  color.y = float(saturation) * kByteScale;
  color.z = float(value) * kByteScale;
}

void SetSideWheel(const game::SpecWheel& wheel, int32_t model, Vector* colors,
                  game::Record12& record) {
  record.unknown_0 = model;
  SetWheelColor(colors[0], wheel.colors[0].unknown_0, wheel.colors[0].unknown_2[0],
                wheel.colors[0].unknown_2[1]);
  SetWheelColor(colors[1], wheel.colors[1].unknown_0, wheel.colors[1].unknown_2[0],
                wheel.colors[1].unknown_2[1]);
  SetWheelColor(colors[2], wheel.colors[1].unknown_4, wheel.colors[1].unknown_6[0],
                wheel.colors[1].unknown_6[1]);
  record.unknown_8 = FloatBits(wheel.colors[0].unknown_8);
  record.unknown_4 = FloatBits(wheel.colors[1].unknown_8);
}

// Probably rim, width in mm and profile in percent.
void SetSideTire(const game::Tire& tire, game::Record12& size) {
  size.unknown_0 = base::TruncateToInt32(float(tire.rim_diameter));
  size.unknown_4 = float(tire.width) * kWidthScale;
  size.unknown_8 = float(tire.aspect_ratio) * kHundred;
}

// GarageStage::SetWheel's table, built on its frame from +96: each wheel
// number's 16-byte entry, the model its third word (kWheelModels).
struct WheelTableEntry {
  uint8_t unknown_0[8];
  i32_be model;
  uint8_t unknown_12[4];
};
GUEST_SIZE(WheelTableEntry, 16);

// GarageStage::SetWheel: number 0 is the stock wheel. `which` 1 front, 0
// both, anything else rear. A negative number (never passed) takes its model
// from the frame below the table, which the game leaves unwritten, and has no
// wheel: the game reads it through address 0, as here.
void SetWheel(Guest& g, GarageStageHolder* holder, int32_t number, int32_t which, game::Car* car) {
  constexpr uint32_t kFrameBytes = 3120;
  constexpr uint32_t kTableAt = 96;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  g.ctx.fpscr.disableFlushMode();  // Float math as the recompiled code's.
  SceneModel* model = StageModel(g, holder);
  auto* save = game::SaveDataOf(0);
  const uint32_t car_id = SelectedCarId(save);
  auto* spec = game::CarSpecOf(car_id);  // Params::GetCarSpec
  // An addon wheel: its From wheel's record, its own model (game/part_catalog.h).
  const std::optional<int32_t> addon_model = game::part_catalog::WheelModel(number);
  if (addon_model) {
    number = *game::part_catalog::WheelFrom(number);
  }
  number = std::min(number, kLastWheel);
  const game::SpecWheel* wheel = &spec->stock_wheel;
  if (number != 0) {
    wheel = game::ParamsGetWheel(number);
    if (wheel == nullptr) {
      wheel = reinterpret_cast<const game::SpecWheel*>(guest::Host(0));
    }
  }
  const int32_t wheel_model =
      addon_model ? *addon_model
      : number >= 0 ? kWheelModels[number]
                  : int32_t(guest::Element<WheelTableEntry>(frame.Local(kTableAt), uint32_t(number))->model);
  WheelsRecord& wheels = model->record.wheels;
  Vector* colors = model->record.car.unknown_16;
  const bool front = which == 0 || which == 1;
  const bool rear = which != 1;
  if (front) {
    SetSideWheel(*wheel, wheel_model, &colors[3], wheels.unknown_16);
    SetSideTire(car->setup.front_tire, wheels.unknown_44);
  }
  if (rear) {
    SetSideWheel(*wheel, wheel_model, &colors[6], wheels.unknown_32);
    SetSideTire(car->setup.rear_tire, wheels.unknown_56);
  }
  FitAxles(g, holder, AddressOf(car));
  SceneWheelsSetSizes(g, model->wheels, wheels.unknown_68[1], wheels.unknown_68[2],
                      wheels.unknown_44, wheels.unknown_56);
}

// TuningScreen::PreviewWheel
void PreviewWheel(Guest& g, TuningScreen* screen, int32_t number, int32_t which) {
  game::SavedCar& entry = screen->save->garage.Selected();
  guest::StackFrame frame(g.ctx, 4016);
  game::Car* car = At<game::Car>(frame.Local(80));
  game::race_setup::InitCar(g, car);                                       // Car::Init
  renderer::Memcpy(g, AddressOf(car), AddressOf(entry.car), uint32_t(sizeof(entry.car)));  // memcpy
  car->unknown_3888 |= 1;
  game::RefreshCar(g, *car);  // Car::Refresh
  SetWheel(g, CurrentHolder(), number, which, car);
}

// --- The second wheels ---

uint32_t SecondWheelsPending(Guest& g, GarageStageHolder* holder) {
  return StageModel(g, holder)->second_wheels_added;
}

// TuningScreen::StepSecondWheels
void StepSecondWheels(Guest& g, TuningScreen* screen) {
  if (SecondWheelsPending(g, CurrentHolder()) == 0 && screen->second_wheels_step == 1) {
    game::SceneModelAddSecondWheels(g, StageModel(g, CurrentHolder()));
    screen->second_wheels_step = 2;
    return;
  }
  if (SecondWheelsPending(g, CurrentHolder()) == 0 && screen->second_wheels_step == 2) {
    game::SceneModelApplyWheelPaint(g, StageModel(g, CurrentHolder()));
    screen->second_wheels_step = 0;
  }
}

// A 12-byte wheel size passed in two registers: the first's two words and
// the second's high word.
game::Record12 SizeOf(uint64_t first, uint64_t second) {
  game::Record12 size;
  size.unknown_0 = int32_t(uint32_t(first >> 32));
  size.unknown_4 = std::bit_cast<float>(uint32_t(first));
  size.unknown_8 = std::bit_cast<float>(uint32_t(second >> 32));
  return size;
}

// A 16-byte vector passed in two registers, high word first.
Vector VectorOf(uint64_t first, uint64_t second) {
  Vector v;
  v.x = std::bit_cast<float>(uint32_t(first >> 32));
  v.y = std::bit_cast<float>(uint32_t(first));
  v.z = std::bit_cast<float>(uint32_t(second >> 32));
  v.w = std::bit_cast<float>(uint32_t(second));
  return v;
}

}  // namespace

// --- The stage's draw word, light kit and load ---

namespace {

SceneModel* PoolModel(uint32_t index) {
  const uint32_t scene = *At<u32_be>(kCarScene);
  return At<SceneModel>(AddressOf(game::CarScenePoolObject(At<CarScene>(scene), kStageModelPool, index)));
}

}  // namespace

namespace game {

// GarageStage::SetDrawWord (sub_82176B90): the stage's and its model's.
void GarageStageSetDrawWord(Guest& g, GarageStageHolder* holder, uint32_t word) {
  SceneModel* model = StageModel(g, holder);
  holder->stage->draw_word = word;
  model->unknown_4296 = word;
}

// GarageStage::SetLightKit (sub_821776C8): one of the model's three light
// colors (`which` 3: the second and third, and the first) set to `value` and
// a color, and for 0 to 3 its kit texture picked (kits 0 to 7 in the game's
// order); the kit applied.
void GarageStageSetLightKit(Guest& g, GarageStageHolder* holder, int32_t which, uint32_t value,
                            uint32_t kit, float red, float green, float blue) {
  static constexpr uint32_t kKitTextures[] = {0, 4, 3, 5, 2, 7, 1, 6};
  SceneModel* model = StageModel(g, holder);
  Pool4Record& lights = model->record.pool4;
  const auto set = [&](int color) {
    lights.colors[color].unknown_0 = value;
    lights.colors[color].rgb[0] = red;
    lights.colors[color].rgb[1] = green;
    lights.colors[color].rgb[2] = blue;
  };
  if (which >= 0 && which <= 3) {
    if (which == 1 || which == 3) {
      set(1);
    }
    if (which == 2 || which == 3) {
      set(2);
    }
    if (which == 0 || which == 3) {
      set(0);
    }
    lights.texture = kKitTextures[kit];
  }
  SceneModelApplyLightKit(g, model);
}

// GarageStage::IsBusy (sub_82177C30): the model still loading, or a model
// block waiting to load.
bool GarageStageIsBusy(Guest& g, GarageStageHolder* holder) {
  SceneModel* model = StageModel(g, holder);
  if (SceneModelPollLoad(g, model) == 0) {
    return true;
  }
  return holder->stage->next_model_block != -1;
}

}  // namespace game

// --- The stand's animations ---

namespace {

using game::GarageAnim;
using game::GarageAnims;
using game::GaragePose;

constexpr float kTurnStep = std::bit_cast<float>(0x3C0EFA35u);  // 0x82009DE8: pi / 360
constexpr float kPi = std::bit_cast<float>(0x40490FDBu);         // 0x82002200
constexpr float kMinusPi = std::bit_cast<float>(0xC0490FDBu);    // 0x8200299C
constexpr float kZero = 0.0f;                                    // 0x82000A24
constexpr float kFullTurn = 360.0f;                              // 0x82002204
constexpr float kLidPasses = 60.0f;                              // 0x82000F0C
constexpr float kCameraPasses = 20.0f;                           // 0x82002520
constexpr float kFoldFirstScale = 0.25f;   // 0x82002940
constexpr float kFoldSecondScale = 0.75f;  // 0x82002934

constexpr uint32_t kSoundOpen = 12;
constexpr uint32_t kSoundClose = 13;
constexpr uint32_t kSoundLid = 15;

// The opening limits by the car's model block (CarOpenings: blocks 0-17; the
// original reads past the rows for the others, and so does the ref).
const game::CarOpenings& OpeningsOf(int32_t car) { return game::tables::kCarOpenings[uint32_t(car)]; }

// The car an animation's model shows (its record's first word).
int32_t AnimCar(const GarageAnim* anim) { return PoolModel(anim->model_index)->record.car.unknown_0; }

GaragePose* PoseOf(const GarageAnim* anim) { return At<GaragePose>(anim->target); }

void PlaySound(Guest& g, uint32_t sound) { game::PlayMenuSound(g, sound); }

// An angle stepped and kept within -pi and pi (past an end to the other; NaN
// kept, as the branches read).
float WrapAngle(float angle) {
  if (angle < kMinusPi) {
    return kPi;
  }
  if (angle > kPi) {
    return kMinusPi;
  }
  return angle;
}

// A value raised toward `most`: below 0 to 0, past `most` (or NaN) to `most`.
float RaiseWithin(float value, float most) {
  if (value < kZero) {
    return kZero;
  }
  return value <= most ? value : most;
}

// A value lowered toward 0: below 0 to 0, past `most` to `most` (NaN kept).
float LowerWithin(float value, float most) {
  if (value < kZero) {
    return kZero;
  }
  return value > most ? most : value;
}

}  // namespace

namespace game {

// GarageStage::StepAngles (sub_82177CD8): the stand's commands 9 to 13 on the
// pose's angles: 9 and 10 turn y one step up or down, 11 and 12 z; 13 puts
// x, y and z back to 0.
void GarageStepAngles(GaragePose* pose, int32_t command) {
  Vector& angles = pose->angles;
  switch (command) {
    case 9:
      angles.y = WrapAngle(float(angles.y) + kTurnStep);
      break;
    case 10:
      angles.y = WrapAngle(float(angles.y) - kTurnStep);
      break;
    case 11:
      angles.z = WrapAngle(float(angles.z) + kTurnStep);
      break;
    case 12:
      angles.z = WrapAngle(float(angles.z) - kTurnStep);
      break;
    case 13:
      angles.x = kZero;
      angles.z = kZero;
      angles.y = kZero;
      break;
    default:
      break;
  }
}

// GarageAnims::Turn (sub_82177DC8): the pose's angles.y a step down; unless
// kept, done once it reaches 0.
bool GarageAnimTurn(GarageAnim* anim) {
  Vector& angles = PoseOf(anim)->angles;
  const float y = WrapAngle(float(angles.y) - kTurnStep);
  angles.y = y;
  if (anim->keep != 0 || y != kZero) {
    return false;
  }
  anim->done = 1;
  return true;
}

// GarageAnims::OpenLid (sub_82177E40): the bonnet a step open (the car's
// most over the animation's passes), the sound on its first step; done
// once fully open.
bool GarageAnimOpenLid(Guest& g, GarageAnim* anim) {
  const float most = OpeningsOf(AnimCar(anim)).lid;
  GaragePose* pose = PoseOf(anim);
  const float step = most / float(anim->passes);
  const float lid = RaiseWithin(float(pose->lid) + step, most);
  pose->lid = lid;
  if (!(lid > step)) {
    PlaySound(g, kSoundLid);
  }
  if (!(float(pose->lid) < most)) {
    anim->done = 1;
    pose->lid = most;
    return true;
  }
  return false;
}

// GarageAnims::CloseLid (sub_82177EF8): a step shut; done, with the sound,
// once shut.
bool GarageAnimCloseLid(Guest& g, GarageAnim* anim) {
  const float most = OpeningsOf(AnimCar(anim)).lid;
  GaragePose* pose = PoseOf(anim);
  const float lid = LowerWithin(float(pose->lid) - most / float(anim->passes), most);
  pose->lid = lid;
  if (lid > kZero) {
    return false;
  }
  anim->done = 1;
  pose->lid = kZero;
  PlaySound(g, kSoundLid);
  return true;
}

// GarageAnims::OpenDoor (sub_82177FB0): a hinged door a step open.
bool GarageAnimOpenDoor(Guest& g, GarageAnim* anim, int32_t car) {
  GaragePose* pose = PoseOf(anim);
  const float most = OpeningsOf(car).door;
  const float step = most / float(anim->passes);
  const float door = RaiseWithin(step + float(pose->doors.y), most);
  pose->doors.y = door;
  pose->doors.z = kZero;
  if (!(float(pose->doors.y) > step)) {
    PlaySound(g, kSoundOpen);
  }
  if (!(float(pose->doors.y) < most)) {
    anim->done = 1;
    pose->doors.y = most;
    return true;
  }
  return false;
}

// GarageAnims::CloseDoor (sub_82178058): a hinged door a step shut.
bool GarageAnimCloseDoor(Guest& g, GarageAnim* anim, int32_t car) {
  GaragePose* pose = PoseOf(anim);
  const float most = OpeningsOf(car).door;
  const float door = LowerWithin(float(pose->doors.y) - most / float(anim->passes), most);
  pose->doors.y = door;
  pose->doors.z = kZero;
  if (float(pose->doors.y) > kZero) {
    return false;
  }
  anim->done = 1;
  pose->doors.y = kZero;
  PlaySound(g, kSoundClose);
  return true;
}

// GarageAnims::OpenFoldingDoor (sub_821780F8): the first stage a step open
// (over a quarter of the passes); once it's fully open the second stage
// opens too (over three quarters).
bool GarageAnimOpenFoldingDoor(Guest& g, GarageAnim* anim, int32_t car) {
  GaragePose* pose = PoseOf(anim);
  const float first_most = OpeningsOf(car).fold_first;
  const float second_most = OpeningsOf(car).fold_second;
  const float step = first_most / (float(anim->passes) * kFoldFirstScale);
  const float door = RaiseWithin(float(pose->doors.y) + step, first_most);
  pose->doors.y = door;
  if (!(door > step)) {
    PlaySound(g, kSoundOpen);
  }
  if (!(float(pose->doors.y) < first_most)) {
    pose->doors.y = first_most;
    pose->doors_folding = 1;
  }
  if (pose->doors_folding == 0) {
    return false;
  }
  const float second = RaiseWithin(
      float(pose->doors.z) + second_most / (float(anim->passes) * kFoldSecondScale), second_most);
  pose->doors.z = second;
  if (second < second_most) {
    return false;
  }
  pose->doors.z = second_most;
  anim->done = 1;
  return true;
}

// GarageAnims::CloseFoldingDoor (sub_82178220): the second stage a step
// shut; the first stage only once the second is shut.
bool GarageAnimCloseFoldingDoor(Guest& g, GarageAnim* anim, int32_t car) {
  GaragePose* pose = PoseOf(anim);
  const float passes = anim->passes;
  const float second_most = OpeningsOf(car).fold_second;
  const float first_most = OpeningsOf(car).fold_first;
  const float second_step = second_most / (passes * kFoldSecondScale);
  float first_step = kZero;
  if (pose->doors_folding == 0) {
    first_step = first_most / (passes * kFoldFirstScale);
  }
  const float first = LowerWithin(float(pose->doors.y) - first_step, first_most);
  const float second_moved = float(pose->doors.z) - second_step;
  pose->doors.y = first;
  const float second = RaiseWithin(second_moved, second_most);
  pose->doors.z = second;
  if (!(second > kZero)) {
    pose->doors.z = kZero;
    pose->doors_folding = 0;
  }
  if (first > kZero) {
    return false;
  }
  pose->doors.y = kZero;
  anim->done = 1;
  PlaySound(g, kSoundClose);
  return true;
}

// GarageAnims::OpenDoors and CloseDoors (sub_82179708, sub_82179790): by the
// car's door kind (its record's +3684): 0 hinged, 1 folding, others none.
bool GarageAnimDoors(Guest& g, GarageAnim* anim, bool open) {
  const SceneModel* model = PoolModel(anim->model_index);
  const uint32_t kind = model->record.car.unknown_3676[2];
  const int32_t car = model->record.car.unknown_0;
  if (kind == 0) {
    return open ? GarageAnimOpenDoor(g, anim, car) : GarageAnimCloseDoor(g, anim, car);
  }
  if (kind == 1) {
    return open ? GarageAnimOpenFoldingDoor(g, anim, car)
                : GarageAnimCloseFoldingDoor(g, anim, car);
  }
  return false;
}

// GarageAnims::Add (sub_8217D8C8): kind 1 keeps only the first animation
// that isn't a turn. Otherwise an animation of the same kind already
// running is left; one of the opposite kind (open lid and close lid, open
// and close doors) is turned round in its place (its model and step kept);
// else it's added (kind 6's step: from the camera's yaw to a full turn).
// The list's slots are written with memcpy, as the original writes them.
void GarageAnimsAdd(Guest& g, GarageAnims* anims, int32_t kind, uint32_t target,
                    uint32_t model_index, uint32_t keep, float passes) {
  constexpr uint32_t kFrameBytes = 656;
  constexpr uint32_t kAnimBytes = sizeof(GarageAnim);
  guest::StackFrame frame(g.ctx, kFrameBytes);
  const uint32_t count = anims->count;
  if (kind == GarageAnim::kKeepOne) {
    uint32_t first = count;
    for (uint32_t i = count; i > 0; i--) {
      anims->count = i - 1;
      if (anims->anims[i - 1].kind != GarageAnim::kTurn) {
        first = i - 1;
      }
    }
    anims->count = 0;
    if (first != count) {
      anims->count = 1;
      renderer::Memcpy(g, AddressOf(&anims->anims[0]), AddressOf(&anims->anims[first]), kAnimBytes);  // memcpy
    }
    return;
  }
  for (uint32_t i = 0; i < count; i++) {
    if (anims->anims[i].kind == kind) {
      return;
    }
  }
  for (uint32_t i = 0; i < uint32_t(anims->count); i++) {
    GarageAnim& anim = anims->anims[i];
    const int32_t running = anim.kind;
    const bool opposite = (running == GarageAnim::kOpenLid && kind == GarageAnim::kCloseLid) ||
                          (running == GarageAnim::kCloseLid && kind == GarageAnim::kOpenLid) ||
                          (running == GarageAnim::kOpenDoors && kind == GarageAnim::kCloseDoors) ||
                          (running == GarageAnim::kCloseDoors && kind == GarageAnim::kOpenDoors);
    if (opposite) {
      anim.passes = passes;
      anim.kind = kind;
      anim.target = target;
      anim.keep = keep;
      anim.done = 0;
      return;
    }
  }
  GarageAnim* added = At<GarageAnim>(frame.Local(80));
  added->passes = passes;
  added->kind = kind;
  added->target = target;
  added->keep = keep;
  added->done = 0;
  added->step = kZero;
  added->model_index = model_index;
  if (kind == GarageAnim::kCameraTurn) {
    added->step = (kFullTurn - float(At<GarageCamera>(target)->yaw)) / passes;
  }
  anims->count = count + 1;
  renderer::Memcpy(g, AddressOf(&anims->anims[count]), AddressOf(added), kAnimBytes);  // memcpy
}

// GarageStage::Command (sub_8217DFF0): the stand's commands: 0 turn back
// (kept), 1 keep one animation then turn back, 2 to 5 the lid and the doors
// (60 passes), 6 and 7 the camera's turns (20 passes; 8 both, the list
// cleared first), 9 to 13 the angles, 14 to 64 the camera presets.
void GarageStageCommand(Guest& g, GarageStageHolder* holder, int32_t command) {
  GarageStage* stage = holder->stage;
  GarageAnims* anims = &stage->anims;
  const auto add = [&](int32_t kind, uint32_t target, uint32_t keep, float passes) {
    GarageStage* s = holder->stage;
    GarageAnimsAdd(g, &s->anims, kind, target, s->model_index, keep, passes);
  };
  const auto pose = [&] { return AddressOf(&holder->stage->pose); };
  const auto camera = [&] { return AddressOf(&holder->stage->camera); };
  switch (command) {
    case 0:
      add(GarageAnim::kTurn, pose(), 1, kLidPasses);
      break;
    case 1:
      add(GarageAnim::kKeepOne, 0, 1, kLidPasses);
      add(GarageAnim::kKeepOne, pose(), 0, kLidPasses);
      break;
    case 2:
    case 3:
    case 4:
    case 5:
      add(command, pose(), 0, kLidPasses);
      break;
    case 6:
      add(GarageAnim::kCameraTurn, camera(), 0, kCameraPasses);
      break;
    case 7:
      add(GarageAnim::kCameraTurn7, camera(), 0, kCameraPasses);
      break;
    case 8:
      for (uint32_t n = anims->count; n != 0; n = anims->count) {
        anims->count = n - 1;
      }
      anims->count = 0;
      add(GarageAnim::kCameraTurn, camera(), 0, kCameraPasses);
      add(GarageAnim::kCameraTurn7, pose(), 0, kCameraPasses);
      break;
    default:
      if (command >= 9 && command <= 13) {
        GarageStepAngles(&holder->stage->pose, command);
      } else if (command >= 14 && command <= 64) {
        GarageStage* s = holder->stage;
        SetGarageCameraPreset(g, s, command - 14,
                              uint32_t(s->model_index));  // GarageStage::SetCameraPreset
      }
      break;
  }
}

}  // namespace game

// --- GarageStage::Step: the animations, the lights, the car's pose and the draws ---

namespace {

using game::GarageLights;
using game::Matrix;

constexpr float kHalf = 0.5f;                     // 0x82001BDC
constexpr float kDegreesToRadians = 0.0174532924f;  // 0x82002920
constexpr float kConeFalloff = std::bit_cast<float>(0x3F860A92u);  // 0x82009DF4: pi / 3

// The stand's 11 lights, six vectors each: lights 0 to 2 directional, 3 to 6
// spot lights (their cone angles, degrees across, in the fifth vector).
constexpr int kDirectionalLights = 3;
constexpr int kFirstSpotLight = 3;
constexpr int kSpotLights = 4;
constexpr int kSpotSlots = 8;
constexpr uint32_t kAmbientColor = 0x8264EA60;
// The scene's light tables (models.cpp's names): the directional lights'
// second to fourth vectors, three slots each; the spot lights' eight slots.
constexpr uint32_t kDirectionalTables[3] = {0x8296DDB0, 0x8296DDE0, 0x8296DE10};
constexpr uint32_t kSpotPositions = 0x8296DE40;
constexpr uint32_t kSpotShapes = 0x8296DEC0;
constexpr uint32_t kSpotDiffuse = 0x8296DF40;
constexpr uint32_t kSpotAmbient = 0x8296DFC0;
constexpr uint32_t kSpotDirections = 0x8296E040;
constexpr uint32_t kSpotCones = 0x8296E0C0;

// Set while the floor's reflection is drawn: cull modes 2 and 6 swap (models.cpp).
constexpr uint32_t kSwapCullModes = 0x826B4DE0;

Vector& LightPart(GarageLights* lights, int light, int part) {
  return *reinterpret_cast<Vector*>(lights->colors[light * 6 + part]);
}

Vector* TableSlot(uint32_t table, int slot) { return guest::Element<Vector>(table, uint32_t(slot)); }

void ScalarFloats(Guest& g) { game::vu::ScalarFloats(g); }

const Matrix kIdentity{{1.0f, 0.0f, 0.0f, 0.0f},
                       {0.0f, 1.0f, 0.0f, 0.0f},
                       {0.0f, 0.0f, 1.0f, 0.0f},
                       {0.0f, 0.0f, 0.0f, 1.0f}};

void Memcpy(Guest& g, void* to, const void* from, uint32_t bytes) {
  renderer::Memcpy(g, AddressOf(to), AddressOf(from), bytes);  // memcpy (wrapped)
}

// GarageStage::PoseCar's frame (784 bytes), at the original's offsets: what
// memcpy and Matrix::FromScaleRotationTranslation are handed sits there, and
// the matrices the native matrix steps take by guest address.
struct PoseCarFrame {
  uint8_t linkage[80];
  Matrix identity;   // Copied into the model's matrices.
  Vector mirror_angles;
  Vector mirror_position;
  Vector mirror_scale;
  Matrix turn;       // Each rotation in turn.
  Matrix lift;       // Up by the axles' mid height; then the identity for the tilt.
  Matrix identity_2;  // Copied into the wheel mounts.
  Matrix identity_3;
  Matrix wheel_offset;  // The car's turn about z, then a wheel's place.
  Vector angles;     // The pose's angles.
  Matrix rotation;
  Matrix tilt;
  uint8_t unknown_656[128];
};
GUEST_OFFSET(PoseCarFrame, identity, 80);
GUEST_OFFSET(PoseCarFrame, mirror_angles, 144);
GUEST_OFFSET(PoseCarFrame, turn, 192);
GUEST_OFFSET(PoseCarFrame, lift, 256);
GUEST_OFFSET(PoseCarFrame, identity_2, 320);
GUEST_OFFSET(PoseCarFrame, identity_3, 384);
GUEST_OFFSET(PoseCarFrame, wheel_offset, 448);
GUEST_OFFSET(PoseCarFrame, angles, 512);
GUEST_OFFSET(PoseCarFrame, rotation, 528);
GUEST_OFFSET(PoseCarFrame, tilt, 592);
GUEST_SIZE(PoseCarFrame, 784);

}  // namespace

namespace game {

// GarageAnims::Step (sub_8217B008): each animation a pass (turn, lid, doors;
// the camera's kinds are run elsewhere). When one finished, the list is
// rebuilt without the finished ones, in order: taken from its end onto the
// frame, then put back from there. Returns whether one finished.
bool GarageAnimsStep(Guest& g, GarageAnims* anims) {
  constexpr uint32_t kFrameBytes = 624;
  constexpr uint32_t kAnimBytes = sizeof(GarageAnim);
  guest::StackFrame frame(g.ctx, kFrameBytes);
  const uint32_t list = AddressOf(anims->anims);
  bool finished = false;
  for (uint32_t i = 0; i < uint32_t(anims->count); i++) {
    GarageAnim* anim = guest::Element<GarageAnim>(list, i);
    ScalarFloats(g);
    bool done = false;
    switch (int32_t(anim->kind)) {
      case GarageAnim::kTurn:
        done = GarageAnimTurn(anim);
        break;
      case GarageAnim::kOpenLid:
        done = GarageAnimOpenLid(g, anim);
        break;
      case GarageAnim::kCloseLid:
        done = GarageAnimCloseLid(g, anim);
        break;
      case GarageAnim::kOpenDoors:
        done = GarageAnimDoors(g, anim, true);
        break;
      case GarageAnim::kCloseDoors:
        done = GarageAnimDoors(g, anim, false);
        break;
      default:
        break;
    }
    if (done) {
      finished = true;
    }
  }
  if (!finished) {
    return false;
  }
  GarageAnim* taken = At<GarageAnim>(frame.Local(80));
  const uint32_t kept_list = frame.Local(112);
  uint32_t kept = 0;
  while (uint32_t(anims->count) != 0) {
    const uint32_t index = uint32_t(anims->count) - 1;
    anims->count = index;
    GarageAnim* anim = guest::Element<GarageAnim>(list, index);
    Memcpy(g, taken, anim, kAnimBytes);
    if (taken->done == 0) {
      Memcpy(g, guest::Element<GarageAnim>(kept_list, kept), anim, kAnimBytes);
      kept++;
    }
  }
  anims->count = 0;
  while (kept != 0) {
    kept--;
    const uint32_t count = anims->count;
    anims->count = count + 1;
    Memcpy(g, guest::Element<GarageAnim>(list, count), guest::Element<GarageAnim>(kept_list, kept),
           kAnimBytes);
  }
  return true;
}

// GarageStage::UpdatePlates (sub_82179038): once the model is loaded, its
// plates shown or hidden to match the stage's word (1 shown) when they
// differ (the parts' points' +2640: the front plate shown).
void GarageStageUpdatePlates(Guest& g, GarageStageHolder* holder) {
  SceneModel* model = StageModel(g, holder);
  if (GarageStageIsBusy(g, holder)) {
    return;
  }
  game::SceneParts* parts = model->parts;
  const uint32_t plates = holder->stage->plates;
  if (plates == uint32_t(parts->points.unknown_2640)) {
    return;
  }
  if (plates == 1) {
    PlatesShow(AddressOf(&parts->points));
  } else {
    PlatesHide(AddressOf(&parts->points));
  }
}

// GarageLights::Apply (sub_82179A70): the stand's lights into the scene's
// light tables. The ambient color; the directional lights' second to fourth
// vectors (the second's y negated when mirrored); the spot lights' eight
// slots of the third and fourth vectors cleared, then each spot light's
// position (its first vector), its direction (from its second vector, which
// it points at, to the first, normalized; both y negated when mirrored), its
// third, fourth and sixth vectors and its cone: the cosines of its outer and
// inner half angles, 1 / their difference and pi / 3.
void GarageLightsApply(Guest& g, GarageLights* lights, bool mirrored) {
  std::memcpy(At<uint8_t>(kAmbientColor), lights->ambient, sizeof(lights->ambient));
  ScalarFloats(g);
  for (int light = 0; light < kDirectionalLights; light++) {
    Vector direction = LightPart(lights, light, 1);
    if (mirrored) {
      direction.y = float(direction.y) * kFlipScale;
    }
    *TableSlot(kDirectionalTables[0], light) = direction;
    *TableSlot(kDirectionalTables[1], light) = LightPart(lights, light, 2);
    *TableSlot(kDirectionalTables[2], light) = LightPart(lights, light, 3);
  }
  const Vector zero = {kZero, kZero, kZero, kZero};
  for (int slot = 0; slot < kSpotSlots; slot++) {
    *TableSlot(kSpotDiffuse, slot) = zero;
    *TableSlot(kSpotAmbient, slot) = zero;
  }
  for (int spot = 0; spot < kSpotLights; spot++) {
    const int light = kFirstSpotLight + spot;
    const Vector& cone = LightPart(lights, light, 4);
    ScalarFloats(g);
    // The game takes each cosine twice: outer, inner, inner, outer.
    const float outer = float(crt::Cos(g, double(float(float(cone.x) * kHalf) * kDegreesToRadians)));
    const float inner = float(crt::Cos(g, double(float(float(cone.y) * kHalf) * kDegreesToRadians)));
    const double inner_again = crt::Cos(g, double(float(float(cone.y) * kHalf) * kDegreesToRadians));
    const double outer_again = crt::Cos(g, double(float(float(cone.x) * kHalf) * kDegreesToRadians));
    ScalarFloats(g);
    const Vector& position = LightPart(lights, light, 0);
    const Vector& target = LightPart(lights, light, 1);
    const Vector cone_record = {float(outer_again), float(inner_again), kOne / (outer - inner),
                                kConeFalloff};
    const float to_x = float(target.x) - float(position.x);
    const float to_y = float(target.y) - float(position.y);
    const float to_z = float(target.z) - float(position.z);
    const Vector away = {to_x * kFlipScale, to_y * kFlipScale, to_z * kFlipScale, kOne};
    Vector light_position = position;
    vu::VectorFloats(g);
    Vector direction;
    vu::Store(direction, vu::Normalize(vu::Load(away)));
    ScalarFloats(g);
    if (mirrored) {
      light_position.y = float(light_position.y) * kFlipScale;
      direction.y = float(direction.y) * kFlipScale;
    }
    *TableSlot(kSpotPositions, spot) = light_position;
    *TableSlot(kSpotDirections, spot) = direction;
    *TableSlot(kSpotDiffuse, spot) = LightPart(lights, light, 2);
    *TableSlot(kSpotAmbient, spot) = LightPart(lights, light, 3);
    *TableSlot(kSpotCones, spot) = cone_record;
    *TableSlot(kSpotShapes, spot) = LightPart(lights, light, 5);
  }
}

// GarageStage::PoseCar (sub_8217A9D0): the stage's model posed on the stand
// (marked posed, +5020). Its matrix: up by the axles' mid height (stage
// +6144, worked out here, as is the pitch +6148 from the height difference
// over the wheelbase), then turned about z by the pitch and about y by the
// pose's angle. Each wheel's spin matrix turned by its axle's angles (x, then
// y; the second side's the other way) and its mount at its place (half the
// wheelbase ahead or behind, its side's height less the mid height, the
// axle's half track out) under the pitch. `mirror` is set to the floor's
// reflection: a scale of 1, -1, 1.
void GarageStagePoseCar(Guest& g, GarageStageHolder* holder, SceneModel* model, Matrix* mirror) {
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(PoseCarFrame)));
  PoseCarFrame* f = At<PoseCarFrame>(stack.Local(0));
  model->unknown_5020 = 1;
  f->identity = kIdentity;
  Memcpy(g, &model->transform, &f->identity, sizeof(Matrix));
  f->identity = kIdentity;
  Memcpy(g, mirror, &f->identity, sizeof(Matrix));
  ScalarFloats(g);
  {
    GarageStage* stage = holder->stage;
    stage->mid_height_pitch[0] =
        (float(stage->height_differences[1]) + float(stage->height_differences[0])) * kHalf;
  }
  {
    GarageStage* stage = holder->stage;
    const float rise = float(stage->height_differences[0]) - float(stage->height_differences[1]);
    stage->mid_height_pitch[1] = float(crt::ArcTan2(g, double(rise), double(float(stage->dimensions[0]))));
  }
  GarageStage* stage = holder->stage;
  f->angles = stage->pose.angles;
  const float mid_height = stage->mid_height_pitch[0];
  const float pitch = stage->mid_height_pitch[1];

  f->identity = kIdentity;
  f->lift = f->identity;
  f->lift.position.x = kZero;
  f->lift.position.y = mid_height;
  f->lift.position.z = kZero;
  MatrixMultiply(g, &model->transform, &f->lift, &model->transform);
  f->identity = kIdentity;
  f->rotation = f->identity;
  ScalarFloats(g);
  MatrixRotationZ(&f->wheel_offset, double(pitch));
  MatrixMultiply(g, &f->rotation, &f->rotation, &f->wheel_offset);
  ScalarFloats(g);
  MatrixRotationY(&f->wheel_offset, double(float(f->angles.y)));
  MatrixMultiply(g, &f->rotation, &f->rotation, &f->wheel_offset);
  MatrixMultiply(g, &model->transform, &f->rotation, &model->transform);
  // The original inverts the matrix into `turn` here; the result is
  // overwritten before it's read.

  for (int axle = 0; axle < 2; axle++) {
    for (int side = 0; side < 2; side++) {
      const int wheel = axle * 2 + side;
      Matrix* spin = &model->wheel_spins[wheel];
      Matrix* mount = &model->wheel_mounts[wheel];
      f->identity = kIdentity;
      Memcpy(g, spin, &f->identity, sizeof(Matrix));
      f->identity_2 = kIdentity;
      Memcpy(g, mount, &f->identity_2, sizeof(Matrix));
      // The axle's angles: x then y, the second side's the other way.
      const float turn_x = holder->stage->axle_angles[axle];
      ScalarFloats(g);
      MatrixRotationX(&f->turn, side == 0 ? double(turn_x) : -double(turn_x));
      MatrixMultiply(g, spin, spin, &f->turn);
      const float turn_y = holder->stage->axle_values_212[axle];
      ScalarFloats(g);
      MatrixRotationY(&f->turn, side == 0 ? -double(turn_y) : double(turn_y));
      MatrixMultiply(g, spin, spin, &f->turn);

      ScalarFloats(g);
      GarageStage* s = holder->stage;
      const float half_wheelbase = float(s->dimensions[0]) * kHalf;
      const float x = axle == 0 ? half_wheelbase : -half_wheelbase;
      const float track = s->axle_positions[axle].z;
      const float z = side == 0 ? -track : track;
      // The height by side, as the original indexes it.
      const float y = float(s->axle_heights[side]) - float(s->mid_height_pitch[0]);
      f->identity_3 = kIdentity;
      f->wheel_offset = f->identity_3;
      f->lift = kIdentity;
      f->tilt = f->lift;
      ScalarFloats(g);
      MatrixRotationZ(&f->turn, -double(float(s->mid_height_pitch[1])));
      MatrixMultiply(g, &f->tilt, &f->tilt, &f->turn);
      f->wheel_offset.position.x = x;
      f->wheel_offset.position.y = y;
      f->wheel_offset.position.z = z;
      MatrixMultiply(g, mount, mount, &f->wheel_offset);
      MatrixMultiply(g, mount, mount, &f->tilt);
    }
  }

  ScalarFloats(g);
  f->mirror_angles = Vector{kZero, kZero, kZero, kZero};
  f->mirror_position = Vector{kZero, kZero, kZero, kZero};
  f->mirror_scale = Vector{kOne, kFlipScale, kOne, kZero};
  game::MatrixFromScaleRotationTranslation(g, mirror, &f->mirror_angles, &f->mirror_position,
                                           &f->mirror_scale);  // Matrix::FromScaleRotationTranslation
}

// GarageStage::Step (sub_8217DD48), once a tick while the stage's camera
// shows: a held camera preset taken; with `turn` the car turned a step; the
// animations and the camera stepped; the light kit set dark when dark; the
// plates matched; the model given the stage's draw word and its pose's lid
// and doors. Then the lights applied, the car posed and drawn: with the
// floor's reflection on (stage +6052), first mirrored (cull modes swapped,
// the interior word 0) with the stage's floor drawn at the car's matrix,
// then posed again for the car itself (the interior word 1).
void GarageStageStep(Guest& g, GarageStageHolder* holder, bool turn) {
  constexpr uint32_t kFrameBytes = 256;
  constexpr uint32_t kMirrorOffset = 80;
  constexpr uint32_t kFloorWorldOffset = 144;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  // Subtick's wrapper also passes a holder without a stage; the original then
  // reads its camera word from low guest memory (0 there).
  if (holder->stage == nullptr || holder->stage->camera.shown == 0) {
    return;
  }
  {
    GarageStage* stage = holder->stage;
    const int32_t preset = stage->pending_camera_preset;
    if (preset != -1) {
      SetGarageCameraPreset(g, stage, preset,
                            uint32_t(stage->model_index));  // GarageStage::SetCameraPreset
    }
  }
  if (turn) {
    ScalarFloats(g);
    Vector& angles = holder->stage->pose.angles;
    angles.y = WrapAngle(float(angles.y) - kTurnStep);
  }
  GarageAnimsStep(g, &holder->stage->anims);
  UpdateGarageCamera(g, &holder->stage->camera);  // GarageCamera::Update
  if (holder->stage->dark != 0) {
    ScalarFloats(g);
    GarageStageSetLightKit(g, holder, 3, 0, 0, kZero, kZero, kZero);
  }
  GarageStageUpdatePlates(g, holder);

  CarScene* scene = At<CarScene>(*At<u32_be>(kCarScene));
  SceneModel* model = At<SceneModel>(
      AddressOf(CarScenePoolObject(scene, kStageModelPool, uint32_t(holder->stage->model_index))));
  model->unknown_4296 = holder->stage->draw_word;
  ScalarFloats(g);
  model->lid = float(holder->stage->pose.lid);
  model->doors = holder->stage->pose.doors;
  model->unknown_4960 = holder->stage->pose.doors;
  Matrix* mirror = At<Matrix>(frame.Local(kMirrorOffset));
  mirror->right.w = kOne;
  mirror->up.w = kOne;
  mirror->forward.w = kOne;
  mirror->position.w = kOne;
  GarageLights* lights = &holder->stage->lights;
  u32_be* swap_cull_modes = At<u32_be>(kSwapCullModes);
  if (holder->stage->reflection != 0) {
    GarageLightsApply(g, lights, false);
    GarageStagePoseCar(g, holder, model, mirror);
    *swap_cull_modes = *swap_cull_modes == 0 ? 1u : 0u;
    CarSceneSetInteriorWord(scene, 0u);
    debug::FrameStateDiff_UpdateCarScene(g);
    debug::FrameStateDiff_DrawCarScene(
        g, AddressOf(scene), AddressOf(mirror));  // CarScene::DrawObjects (wrapped), mirrored
    const uint32_t floor_world = frame.Local(kFloorWorldOffset);
    Memcpy(g, At<Matrix>(floor_world), &model->transform, sizeof(Matrix));
    CarSceneDrawStage(g, scene, At<Matrix>(floor_world), uint32_t(model->unknown_4296));
    GarageLightsApply(g, &holder->stage->lights, false);
    GarageStagePoseCar(g, holder, model, mirror);
    *swap_cull_modes = *swap_cull_modes == 0 ? 1u : 0u;
    CarSceneSetInteriorWord(scene, 1u);
  } else {
    GarageLightsApply(g, lights, false);
    GarageStagePoseCar(g, holder, model, mirror);
    debug::FrameStateDiff_UpdateCarScene(g);
  }
  debug::FrameStateDiff_DrawCarScene(g, AddressOf(scene), 0u);  // CarScene::DrawObjects (wrapped)
}

}  // namespace game


#define SBX_STAND_MODELS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                \
  Guest g(ctx, base);

namespace {

GarageStageHolder* HolderArg(PPCContext& ctx) { return At<GarageStageHolder>(ctx.r3.u32); }

}  // namespace

namespace game {

void GarageStageMakeModel(Guest& g, GarageStageHolder* holder, uint32_t block, uint32_t draw_word) {
  ::MakeModel(g, holder, block, draw_word);
}
uint32_t GarageStageSetPart(Guest& g, GarageStageHolder* holder, uint32_t slot, uint32_t word) {
  return ::SetPart(g, holder, slot, word);
}
uint32_t GarageStageSetParts(Guest& g, GarageStageHolder* holder, const uint32_t (&words)[6]) {
  return ::SetParts(g, holder, words);
}
SceneModel* GarageStageSetInteriorClass(Guest& g, GarageStageHolder* holder, int32_t value) {
  return ::SetInteriorClass(g, holder, value);
}
uint32_t GarageStageSetInteriorWord(Guest& g, GarageStageHolder* holder, int32_t kind,
                                    uint32_t word) {
  return ::SetInteriorWord(g, holder, kind, word);
}
uint32_t GarageStageSetInteriorLevel(Guest& g, GarageStageHolder* holder, int32_t level) {
  return ::SetInteriorLevel(g, holder, level);
}
uint32_t GarageStageSetInteriorPair(Guest& g, GarageStageHolder* holder, uint32_t index,
                                    uint32_t word) {
  return ::SetInteriorPair(g, holder, index, word);
}
uint32_t GarageStageSetChoice(Guest& g, GarageStageHolder* holder, uint32_t choice, uint32_t image,
                              uint32_t word) {
  return ::SetChoice(g, holder, choice, image, word);
}
uint32_t GarageStageClearChoice(Guest& g, GarageStageHolder* holder, uint32_t choice) {
  return ::ClearChoice(g, holder, choice);
}
uint32_t GarageStageSetAero(Guest& g, GarageStageHolder* holder, uint32_t word) {
  return ::SetCarWord(g, holder, 1, word);
}
uint32_t GarageStageSetAero2(Guest& g, GarageStageHolder* holder, uint32_t word) {
  return ::SetCarWord(g, holder, 2, word);
}
SceneModel* GarageStageSetWord5016(Guest& g, GarageStageHolder* holder, uint32_t word) {
  SceneModel* model = StageModel(g, holder);
  model->unknown_5016 = word;
  return model;
}
SceneModel* GarageStageSetWheelWord(Guest& g, GarageStageHolder* holder, uint32_t word) {
  SceneModel* model = StageModel(g, holder);
  model->record.wheels.unknown_4[1] = word;
  return model;
}
uint32_t GarageStageSetAccessory(Guest& g, GarageStageHolder* holder, int32_t accessory,
                                 uint32_t word) {
  return ::SetAccessory(g, holder, accessory, word);
}
SceneModel* GarageStageSetSticker(Guest& g, GarageStageHolder* holder,
                                  const GarageSticker& sticker) {
  g.ctx.fpscr.disableFlushMode();
  return ::SetSticker(g, holder, sticker);
}
void GarageStageSetDecalWord(Guest& g, GarageStageHolder* holder, uint32_t word) {
  ::SetDecalWord(g, holder, word);
}
void GarageStageReloadDecals(Guest& g, GarageStageHolder* holder) {
  SceneModelReloadDecals(g, StageModel(g, holder));
}
SceneModel* GarageStageSetLightsOn(Guest& g, GarageStageHolder* holder, uint32_t on) {
  return ::SetLightsOn(g, holder, on);
}
uint32_t GarageStageClearLightKit(Guest& g, GarageStageHolder* holder, int32_t group) {
  return ::ClearLightKit(g, holder, group);
}
uint32_t GarageStageSetTireGrade(Guest& g, GarageStageHolder* holder, int32_t which,
                                 uint32_t grade) {
  return ::SetTireGrade(g, holder, which, grade);
}
void SetTuningTireGrade(Guest& g, int32_t which, uint32_t choice) {
  ::TuningScreenSetTireGrade(g, which, choice);
}
uint32_t GarageStageSetWheelExtras(Guest& g, GarageStageHolder* holder, uint32_t word,
                                   uint32_t texture) {
  return ::SetWheelExtras(g, holder, word, texture);
}
void GarageStageFitAxles(Guest& g, GarageStageHolder* holder, uint32_t car) {
  ::FitAxles(g, holder, car);
}
void TuningScreenStepSecondWheels(Guest& g, TuningScreen* screen) {
  ::StepSecondWheels(g, screen);
}
uint32_t GarageStageSetAeroSet(Guest& g, GarageStageHolder* holder, uint32_t set, uint32_t fifth,
                               uint32_t sixth) {
  return ::SetAeroSet(g, holder, set, fifth, sixth);
}
void TuningScreenPreviewWheel(Guest& g, TuningScreen* screen, int32_t number, int32_t which) {
  ::PreviewWheel(g, screen, number, which);
}

}  // namespace game

// GarageStage::MakeModel: r3 the holder, r4 the model's block, r5 its draw
// word.
extern "C" GUEST_FUNC(sub_8217DB98) {
  SBX_STAND_MODELS_FALLBACK(sub_8217DB98)
  game::GarageStageMakeModel(g, HolderArg(ctx), ctx.r4.u32, ctx.r5.u32);
}

// GarageStage::SetPart: r4 the slot, r5 the word.
extern "C" GUEST_FUNC(sub_82176F50) {
  SBX_STAND_MODELS_FALLBACK(sub_82176F50)
  ctx.r3.u64 = game::GarageStageSetPart(g, HolderArg(ctx), ctx.r4.u32, ctx.r5.u32);
}

// GarageStage::SetParts: r4 to r9 the six words.
extern "C" GUEST_FUNC(sub_821777F8) {
  SBX_STAND_MODELS_FALLBACK(sub_821777F8)
  const uint32_t words[6] = {ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                             ctx.r7.u32, ctx.r8.u32, ctx.r9.u32};
  ctx.r3.u64 = game::GarageStageSetParts(g, HolderArg(ctx), words);
}

// GarageStage::SetInteriorClass: r4 the value. Returns the model.
extern "C" GUEST_FUNC(sub_82177038) {
  SBX_STAND_MODELS_FALLBACK(sub_82177038)
  ctx.r3.u64 = AddressOf(game::GarageStageSetInteriorClass(g, HolderArg(ctx), ctx.r4.s32));
}

// GarageStage::SetInteriorWord: r4 the kind, r5 the word.
extern "C" GUEST_FUNC(sub_821770A0) {
  SBX_STAND_MODELS_FALLBACK(sub_821770A0)
  ctx.r3.u64 = game::GarageStageSetInteriorWord(g, HolderArg(ctx), ctx.r4.s32, ctx.r5.u32);
}

// GarageStage::SetInteriorLevel: r4 the level.
extern "C" GUEST_FUNC(sub_82177210) {
  SBX_STAND_MODELS_FALLBACK(sub_82177210)
  ctx.r3.u64 = game::GarageStageSetInteriorLevel(g, HolderArg(ctx), ctx.r4.s32);
}

// GarageStage::SetInteriorPair: r4 the part index, r5 the word.
extern "C" GUEST_FUNC(sub_821772A0) {
  SBX_STAND_MODELS_FALLBACK(sub_821772A0)
  ctx.r3.u64 = game::GarageStageSetInteriorPair(g, HolderArg(ctx), ctx.r4.u32, ctx.r5.u32);
}

// GarageStage::SetChoice: r4 the choice, r5 and r6 its words.
extern "C" GUEST_FUNC(sub_82177360) {
  SBX_STAND_MODELS_FALLBACK(sub_82177360)
  ctx.r3.u64 =
      game::GarageStageSetChoice(g, HolderArg(ctx), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// GarageStage::ClearChoice: r4 the choice.
extern "C" GUEST_FUNC(sub_821773C8) {
  SBX_STAND_MODELS_FALLBACK(sub_821773C8)
  ctx.r3.u64 = game::GarageStageClearChoice(g, HolderArg(ctx), ctx.r4.u32);
}

// GarageStage::SetAero: r4 the word.
extern "C" GUEST_FUNC(sub_821774F8) {
  SBX_STAND_MODELS_FALLBACK(sub_821774F8)
  ctx.r3.u64 = game::GarageStageSetAero(g, HolderArg(ctx), ctx.r4.u32);
}

// GarageStage::SetAero2: r4 the word.
extern "C" GUEST_FUNC(sub_82177548) {
  SBX_STAND_MODELS_FALLBACK(sub_82177548)
  ctx.r3.u64 = game::GarageStageSetAero2(g, HolderArg(ctx), ctx.r4.u32);
}

// GarageStage::SetWord5016: r4 the word. Returns the model.
extern "C" GUEST_FUNC(sub_821775E8) {
  SBX_STAND_MODELS_FALLBACK(sub_821775E8)
  ctx.r3.u64 = AddressOf(game::GarageStageSetWord5016(g, HolderArg(ctx), ctx.r4.u32));
}

// GarageStage::SetWheelWord: r4 the word. Returns the model.
extern "C" GUEST_FUNC(sub_82177A68) {
  SBX_STAND_MODELS_FALLBACK(sub_82177A68)
  ctx.r3.u64 = AddressOf(game::GarageStageSetWheelWord(g, HolderArg(ctx), ctx.r4.u32));
}

// SceneInterior::SetRecord: r3 the interior, r4 the record.
extern "C" GUEST_FUNC(sub_820E34A8) {
  SBX_STAND_MODELS_FALLBACK(sub_820E34A8)
  ctx.r3.u64 = SceneInteriorSetRecord(g, At<SceneInterior>(ctx.r3.u32),
                                      At<InteriorRecord>(ctx.r4.u32));
}

// SceneModel::ApplyInterior: r3 the scene model.
extern "C" GUEST_FUNC(sub_820D9C08) {
  SBX_STAND_MODELS_FALLBACK(sub_820D9C08)
  ctx.r3.u64 = ApplyInterior(g, At<SceneModel>(ctx.r3.u32));
}

// GarageStage::SetAccessory: r4 the accessory, r5 the word.
extern "C" GUEST_FUNC(sub_82177300) {
  SBX_STAND_MODELS_FALLBACK(sub_82177300)
  ctx.r3.u64 = game::GarageStageSetAccessory(g, HolderArg(ctx), ctx.r4.s32, ctx.r5.u32);
}

// GarageStage::SetColor0 to SetColor5: f1 to f3 the color.
#define SBX_STAND_SET_COLOR(name, piece)                                                   \
  extern "C" GUEST_FUNC(name) {                                                            \
    SBX_STAND_MODELS_FALLBACK(name)                                                        \
    ctx.fpscr.disableFlushMode();                                                          \
    SetColor(g, HolderArg(ctx), piece, float(ctx.f1.f64), float(ctx.f2.f64), float(ctx.f3.f64)); \
  }

SBX_STAND_SET_COLOR(sub_821790C8, 0)
SBX_STAND_SET_COLOR(sub_82179158, 1)
SBX_STAND_SET_COLOR(sub_821791E8, 2)
SBX_STAND_SET_COLOR(sub_82179278, 3)
SBX_STAND_SET_COLOR(sub_82179308, 4)
SBX_STAND_SET_COLOR(sub_82179398, 5)

// GarageStage::SetDecalA and SetDecalB: r4 the entry, r5 and r6 the words,
// f1 to f4 the position, angle and size. Return the model.
extern "C" GUEST_FUNC(sub_82177868) {
  SBX_STAND_MODELS_FALLBACK(sub_82177868)
  ctx.fpscr.disableFlushMode();
  ctx.r3.u64 = AddressOf(SetDecal(g, HolderArg(ctx), 0, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                  float(ctx.f1.f64), float(ctx.f2.f64), float(ctx.f3.f64),
                                  float(ctx.f4.f64)));
}

extern "C" GUEST_FUNC(sub_82177928) {
  SBX_STAND_MODELS_FALLBACK(sub_82177928)
  ctx.fpscr.disableFlushMode();
  ctx.r3.u64 = AddressOf(SetDecal(g, HolderArg(ctx), 3, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                  float(ctx.f1.f64), float(ctx.f2.f64), float(ctx.f3.f64),
                                  float(ctx.f4.f64)));
}

namespace {

// The caller's frame as SetSticker reads it: the size is passed on the
// stack, in the caller's parameter area.
struct StickerStackArguments {
  uint8_t unknown_0[96];
  Vector size;
};
GUEST_OFFSET(StickerStackArguments, size, 96);

}  // namespace

// GarageStage::SetSticker: r4 the area, r5 the slot, r6 the id, r7 the
// flag, r8 and r9 the position, f1 the angle, the size (16 bytes) on the
// caller's stack at +96. Returns the model.
extern "C" GUEST_FUNC(sub_82179428) {
  SBX_STAND_MODELS_FALLBACK(sub_82179428)
  ctx.fpscr.disableFlushMode();
  Sticker sticker;
  sticker.area = ctx.r4.s32;
  sticker.slot = ctx.r5.u32;
  sticker.id = ctx.r6.u32;
  sticker.flag = ctx.r7.u32;
  sticker.position = VectorOf(ctx.r8.u64, ctx.r9.u64);
  sticker.angle = float(ctx.f1.f64);
  sticker.size = At<StickerStackArguments>(ctx.r1.u32)->size;
  ctx.r3.u64 = AddressOf(game::GarageStageSetSticker(g, HolderArg(ctx), sticker));
}

// GarageStage::SetDecalWord: r4 the word.
extern "C" GUEST_FUNC(sub_82177420) {
  SBX_STAND_MODELS_FALLBACK(sub_82177420)
  game::GarageStageSetDecalWord(g, HolderArg(ctx), ctx.r4.u32);
}

// GarageStage::ReloadDecals
extern "C" GUEST_FUNC(sub_82176F10) {
  SBX_STAND_MODELS_FALLBACK(sub_82176F10)
  game::GarageStageReloadDecals(g, HolderArg(ctx));
}

// GarageStage::SetLightsOn: r4 the flag. Returns the model.
extern "C" GUEST_FUNC(sub_82177470) {
  SBX_STAND_MODELS_FALLBACK(sub_82177470)
  ctx.r3.u64 = AddressOf(game::GarageStageSetLightsOn(g, HolderArg(ctx), ctx.r4.u32));
}

// SceneParts::LightValue: r3 the parts' points; the value in f1.
extern "C" GUEST_FUNC(sub_820DEF68) {
  SBX_STAND_MODELS_FALLBACK(sub_820DEF68)
  ctx.fpscr.disableFlushMode();
  ctx.f1.f64 = double(LightValue(*At<PartsPoints>(ctx.r3.u32)));
}

// GarageStage::ClearLightKit: r4 the group.
extern "C" GUEST_FUNC(sub_82177630) {
  SBX_STAND_MODELS_FALLBACK(sub_82177630)
  ctx.r3.u64 = game::GarageStageClearLightKit(g, HolderArg(ctx), ctx.r4.s32);
}

// Wheels::SetTireTextures: r3 the wheel models.
extern "C" GUEST_FUNC(sub_820D8BE0) {
  SBX_STAND_MODELS_FALLBACK(sub_820D8BE0)
  ctx.r3.u64 = WheelsSetTireTextures(g, At<Wheels>(ctx.r3.u32));
}

// SceneWheels::SetTireGrades: r3 the scene's wheels, r4 and r5 the front
// and rear grades.
extern "C" GUEST_FUNC(sub_820E7058) {
  SBX_STAND_MODELS_FALLBACK(sub_820E7058)
  ctx.r3.u64 = SceneWheelsSetTireGrades(g, At<SceneWheels>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// GarageStage::SetTireGrade: r4 which tires, r5 the grade.
extern "C" GUEST_FUNC(sub_82177180) {
  SBX_STAND_MODELS_FALLBACK(sub_82177180)
  ctx.r3.u64 = game::GarageStageSetTireGrade(g, HolderArg(ctx), ctx.r4.s32, ctx.r5.u32);
}

// TuningScreen::SetTireGrade: r4 which tires, r5 the tire choice (r3 not
// read).
extern "C" GUEST_FUNC(sub_821CAF70) {
  SBX_STAND_MODELS_FALLBACK(sub_821CAF70)
  game::SetTuningTireGrade(g, ctx.r4.s32, ctx.r5.u32);
}

// SceneWheels::SetWord68: r4 the word.
extern "C" GUEST_FUNC(sub_820E6FF8) {
  SBX_STAND_MODELS_FALLBACK(sub_820E6FF8)
  ctx.r3.u64 = SceneWheelsSetWord68(g, At<SceneWheels>(ctx.r3.u32), ctx.r4.u32);
}

// SceneWheels::SetCaliperTexture: r4 the texture.
extern "C" GUEST_FUNC(sub_820E7010) {
  SBX_STAND_MODELS_FALLBACK(sub_820E7010)
  ctx.r3.u64 = SceneWheelsSetCaliperTexture(g, At<SceneWheels>(ctx.r3.u32), ctx.r4.u32);
}

// GarageStage::SetWheelExtras: r4 the word, r5 the caliper texture.
extern "C" GUEST_FUNC(sub_82177120) {
  SBX_STAND_MODELS_FALLBACK(sub_82177120)
  ctx.r3.u64 = game::GarageStageSetWheelExtras(g, HolderArg(ctx), ctx.r4.u32, ctx.r5.u32);
}

// SceneWheels::SetSizes: r4 and r5 two words; r6, r7 the front size and r8,
// r9 the rear (each 12 bytes: the first register's two words and the
// second's high word).
extern "C" GUEST_FUNC(sub_820E6F68) {
  SBX_STAND_MODELS_FALLBACK(sub_820E6F68)
  const game::Record12 front = SizeOf(ctx.r6.u64, ctx.r7.u64);
  const game::Record12 rear = SizeOf(ctx.r8.u64, ctx.r9.u64);
  SceneWheelsSetSizes(g, At<SceneWheels>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, front, rear);
}

// GarageStage::FitAxles: r4 the car.
extern "C" GUEST_FUNC(sub_82176BE8) {
  SBX_STAND_MODELS_FALLBACK(sub_82176BE8)
  game::GarageStageFitAxles(g, HolderArg(ctx), ctx.r4.u32);
}

// GarageStage::SecondWheelsPending
extern "C" GUEST_FUNC(sub_82177C98) {
  SBX_STAND_MODELS_FALLBACK(sub_82177C98)
  ctx.r3.u64 = SecondWheelsPending(g, HolderArg(ctx));
}

// GarageStage::AddSecondWheels
extern "C" GUEST_FUNC(sub_821779E8) {
  SBX_STAND_MODELS_FALLBACK(sub_821779E8)
  ctx.r3.u64 = game::SceneModelAddSecondWheels(g, StageModel(g, HolderArg(ctx)));
}

// GarageStage::ApplyWheelPaint
extern "C" GUEST_FUNC(sub_82177A28) {
  SBX_STAND_MODELS_FALLBACK(sub_82177A28)
  game::SceneModelApplyWheelPaint(g, StageModel(g, HolderArg(ctx)));
}

// TuningScreen::StepSecondWheels: r3 the tuning screen.
extern "C" GUEST_FUNC(sub_821CADC8) {
  SBX_STAND_MODELS_FALLBACK(sub_821CADC8)
  game::TuningScreenStepSecondWheels(g, At<TuningScreen>(ctx.r3.u32));
}

// GarageStage::SetAeroSet: r4 the set, r5 and r6 the fifth and sixth words
// where the set has none.
extern "C" GUEST_FUNC(sub_8217BAA8) {
  SBX_STAND_MODELS_FALLBACK(sub_8217BAA8)
  ctx.r3.u64 =
      game::GarageStageSetAeroSet(g, HolderArg(ctx), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// GarageStage::SetWheel: r4 the wheel number, r5 which wheels, r6 the car.
extern "C" GUEST_FUNC(sub_8217BC20) {
  SBX_STAND_MODELS_FALLBACK(sub_8217BC20)
  SetWheel(g, HolderArg(ctx), ctx.r4.s32, ctx.r5.s32, At<game::Car>(ctx.r6.u32));
}

// TuningScreen::PreviewWheel: r3 the tuning screen, r4 the wheel number, r5
// which wheels.
extern "C" GUEST_FUNC(sub_821DDE78) {
  SBX_STAND_MODELS_FALLBACK(sub_821DDE78)
  game::TuningScreenPreviewWheel(g, At<TuningScreen>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32);
}

// GarageStage::SetDrawWord: r3 the holder, r4 the word.
extern "C" GUEST_FUNC(sub_82176B90) {
  SBX_STAND_MODELS_FALLBACK(sub_82176B90)
  game::GarageStageSetDrawWord(g, HolderArg(ctx), ctx.r4.u32);
}

// GarageStage::SetLightKit: r4 which color, r5 its word, r6 the kit, f1 to
// f3 the color.
extern "C" GUEST_FUNC(sub_821776C8) {
  SBX_STAND_MODELS_FALLBACK(sub_821776C8)
  game::GarageStageSetLightKit(g, HolderArg(ctx), ctx.r4.s32, ctx.r5.u32, ctx.r6.u32,
                               float(ctx.f1.f64), float(ctx.f2.f64), float(ctx.f3.f64));
}

// GarageStage::IsBusy
extern "C" GUEST_FUNC(sub_82177C30) {
  SBX_STAND_MODELS_FALLBACK(sub_82177C30)
  ctx.r3.u64 = game::GarageStageIsBusy(g, HolderArg(ctx)) ? 1 : 0;
}

// GarageStage::Command: r4 the command.
extern "C" GUEST_FUNC(sub_8217DFF0) {
  SBX_STAND_MODELS_FALLBACK(sub_8217DFF0)
  game::GarageStageCommand(g, HolderArg(ctx), ctx.r4.s32);
}

// GarageStage::StepAngles: r3 the animations (unused), r4 the command, r5
// the pose.
extern "C" GUEST_FUNC(sub_82177CD8) {
  SBX_STAND_MODELS_FALLBACK(sub_82177CD8)
  game::GarageStepAngles(At<GaragePose>(ctx.r5.u32), ctx.r4.s32);
}

// GarageAnims::Add: r3 the list, r4 the kind, r5 the target, r6 the model,
// r7 keep, f1 the passes.
extern "C" GUEST_FUNC(sub_8217D8C8) {
  SBX_STAND_MODELS_FALLBACK(sub_8217D8C8)
  game::GarageAnimsAdd(g, At<GarageAnims>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32, ctx.r6.u32,
                       ctx.r7.u32, float(ctx.f1.f64));
}

// The animations' passes: r3 the list (unused), r4 the animation, r5 the
// car (the doors' own); r3 done.
#define SBX_GARAGE_ANIM(name, call)                   \
  extern "C" GUEST_FUNC(name) {                       \
    SBX_STAND_MODELS_FALLBACK(name)                   \
    GarageAnim* anim = At<GarageAnim>(ctx.r4.u32);    \
    ctx.r3.u64 = (call) ? 1 : 0;                      \
  }
SBX_GARAGE_ANIM(sub_82177DC8, game::GarageAnimTurn(anim))
SBX_GARAGE_ANIM(sub_82177E40, game::GarageAnimOpenLid(g, anim))
SBX_GARAGE_ANIM(sub_82177EF8, game::GarageAnimCloseLid(g, anim))
SBX_GARAGE_ANIM(sub_82177FB0, game::GarageAnimOpenDoor(g, anim, ctx.r5.s32))
SBX_GARAGE_ANIM(sub_82178058, game::GarageAnimCloseDoor(g, anim, ctx.r5.s32))
SBX_GARAGE_ANIM(sub_821780F8, game::GarageAnimOpenFoldingDoor(g, anim, ctx.r5.s32))
SBX_GARAGE_ANIM(sub_82178220, game::GarageAnimCloseFoldingDoor(g, anim, ctx.r5.s32))
SBX_GARAGE_ANIM(sub_82179708, game::GarageAnimDoors(g, anim, true))
SBX_GARAGE_ANIM(sub_82179790, game::GarageAnimDoors(g, anim, false))
#undef SBX_GARAGE_ANIM

// GarageAnims::Step: r3 the list. Returns whether one finished.
extern "C" GUEST_FUNC(sub_8217B008) {
  SBX_STAND_MODELS_FALLBACK(sub_8217B008)
  ctx.r3.u64 = game::GarageAnimsStep(g, At<GarageAnims>(ctx.r3.u32)) ? 1 : 0;
}

// GarageStage::UpdatePlates: r3 the holder.
extern "C" GUEST_FUNC(sub_82179038) {
  SBX_STAND_MODELS_FALLBACK(sub_82179038)
  game::GarageStageUpdatePlates(g, HolderArg(ctx));
}

// GarageLights::Apply: r3 the lights, r4 nonzero mirrored.
extern "C" GUEST_FUNC(sub_82179A70) {
  SBX_STAND_MODELS_FALLBACK(sub_82179A70)
  game::GarageLightsApply(g, At<game::GarageLights>(ctx.r3.u32), ctx.r4.u32 != 0);
}

// GarageStage::PoseCar: r3 the holder, r4 the model's draw_flags (+4288), r5
// the mirror matrix out (r6, 1 or 2 from Step, isn't read).
extern "C" GUEST_FUNC(sub_8217A9D0) {
  SBX_STAND_MODELS_FALLBACK(sub_8217A9D0)
  const uint32_t model = ctx.r4.u32 - uint32_t(offsetof(SceneModel, draw_flags));
  game::GarageStagePoseCar(g, HolderArg(ctx), At<SceneModel>(model), At<game::Matrix>(ctx.r5.u32));
}
