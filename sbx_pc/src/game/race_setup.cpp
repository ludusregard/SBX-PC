// Race set-up: car records, racer records, stages,
// routes and start positions, the race data reset, the course routes table,
// and Race::SetUp / SetUpRival.

#include "base/float_convert.h"
#include "game/c_runtime.h"
#include "game/physics.h"
#include "game/race_overlays.h"
#include "game/race_setup.h"

#include <climits>
#include <cmath>
#include <cstddef>
#include <cstring>

#include "base/settings.h"
#include "game/data_tables.h"
#include "game/garage_stage.h"
#include "game/race_event.h"
#include "game/race_states.h"
#include "game/save_data.h"
#include "renderer/buffers.h"


namespace game::race_setup {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;

// RaceEntryPart::RaceEntryPart
constexpr uint32_t kRaceEntryPartConstructor = 0x82101EA8;
// Route::Set: route 48 is the course's own, course + 20.
constexpr int32_t kOwnRoute = 48;
constexpr int32_t kOwnRouteOffset = 20;
constexpr uint32_t kNoStage = 4;
constexpr int16_t kCountCap = 9999;

void Memset(Guest& g, void* to, uint32_t value, uint32_t size) {
  game::crt::FillMemory(guest::AddressOf(to), value, size);  // memset
}

void Memcpy(Guest& g, uint32_t to, uint32_t from, uint32_t size) {
  renderer::Memcpy(g, to, from, size);  // memcpy (wrapped by the renderer)
}

RaceData* Data() { return At<RaceData>(*At<u32_be>(kRaceDataPointer)); }

Stages* StagesOf(RaceData* data) { return &data->stages; }

constexpr float kOne = 1.0f;  // 0x82000A20

void ResetDecal(Decal& decal) {
  decal.scale[0] = 1.0f;
  decal.scale[1] = 1.0f;
  for (auto& v : decal.unknown_8) {
    v = 0.0f;
  }
  decal.unknown_20 = 0;
  decal.unknown_22 = 0;
  decal.unknown_23 = 0;
  decal.image = -1;
  decal.unknown_28 = 0;
}

// The game's CourseRoutes::Get builds this whole table on its stack each call.
struct CourseRouteData {
  int16_t places[5][2];  // Section, slice
  int16_t sections[CourseRouteEntry::kSections];
  float unknown_180;
};

// Routes 8 to 10 are laps of section 0.
constexpr CourseRouteData kCourseRoutes[] = {
    // 0
    {{{248, 0}, {258, 79}, {269, 132}, {278, 171}, {247, 0}},
     {135, 258, 269, 278, 247, -1},
     5400.0f},
    // 1
    {{{182, 0}, {216, 67}, {204, 244}, {187, 4}, {181, 88}},
     {132, 216, 204, 187, 181, -1},
     5400.0f},
    // 2
    {{{114, 0}, {216, 8}, {4, 70}, {139, 6}, {112, 296}},
     {130, 216, 4, 139, 112, -1},
     8000.0f},
    // 3
    {{{107, 0}, {92, 169}, {13, 46}, {278, 109}, {105, 152}},
     {129, 92, 13, 278, 105, -1},
     8000.0f},
    // 4
    {{{199, 0}, {30, 170}, {31, 16}, {45, 368}, {193, 22}},
     {134, 30, 31, 45, 193, -1},
     4000.0f},
    // 5
    {{{187, 0}, {55, 490}, {66, 62}, {75, 320}, {186, 32}},
     {133, 55, 66, 75, 186, -1},
     4000.0f},
    // 6
    {{{153, 0}, {251, 76}, {75, 144}, {45, 156}, {151, 16}},
     {131, 251, 75, 45, 151, -1},
     12000.0f},
    // 7
    {{{13, 0}, {45, 142}, {61, 14}, {224, 58}, {12, 194}},
     {128, 45, 61, 224, 12, -1},
     12000.0f},
    // 8
    {{{0, 10}, {0, 90}, {0, 210}, {2, 244}, {0, 10}},
     {-1},
     2000.0f},
    // 9
    {{{0, 10}, {0, 30}, {0, 50}, {0, 70}, {0, 90}},
     {-1},
     2000.0f},
    // 10
    {{{0, 10}, {0, 50}, {0, 90}, {0, 150}, {0, 210}},
     {-1},
     2000.0f},
    // 11
    {{{294, 10}, {250, 3}, {-1, -1}, {-1, -1}, {-1, -1}},
     {294, 286, 287, 288, 289, 290, 291, 246, 247, 248, 249, 250, -1},
     2000.0f},
    // 12
    {{{294, 10}, {108, 263}, {-1, -1}, {-1, -1}, {-1, -1}},
     {294, 286, 287, 243, 244, 245, 94, 95, 97, 99, 101, 102, 103, 104, 105, 106, 107, 108,
      -1},
     2000.0f},
    // 13
    {{{231, 48}, {193, 43}, {-1, -1}, {-1, -1}, {-1, -1}},
     {231, 211, 206, 207, 208, 209, 204, 205, 199, 200, 201, 202, 203, 195, 196, 197, 198, 193,
      -1},
     2000.0f},
    // 14
    {{{231, 48}, {154, 1}, {-1, -1}, {-1, -1}, {-1, -1}},
     {231, 211, 206, 207, 169, 170, 1, 166, 3, 4, 5, 0, 7, 8, 151, 152, 153, 154, -1},
     2000.0f},
    // 15
    {{{157, 2}, {246, 120}, {-1, -1}, {-1, -1}, {-1, -1}},
     {157, 144, 145, 146, 110, 111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 125, 126, 127,
      291, 246, -1},
     2000.0f},
    // 16
    {{{157, 2}, {216, 29}, {-1, -1}, {-1, -1}, {-1, -1}},
     {157, 144, 145, 146, 110, 111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 122, 123, 124,
      228, 219, 220, 221, 223, 212, 213, 215, 216, -1},
     2000.0f},
    // 17
    {{{21, 18}, {276, 71}, {-1, -1}, {-1, -1}, {-1, -1}},
     {21, 18, 19, 25, 26, 27, 28, 275, 276, -1},
     2000.0f},
    // 18
    {{{21, 18}, {193, 43}, {-1, -1}, {-1, -1}, {-1, -1}},
     {21, 18, 19, 25, 26, 23, 24, 204, 205, 199, 200, 201, 202, 203, 195, 196, 197, 198, 193,
      -1},
     2000.0f},
    // 19
    {{{40, 10}, {187, 0}, {-1, -1}, {-1, -1}, {-1, -1}},
     {40, 38, 42, 44, 45, 46, 50, 48, 49, 198, 193, 194, 187, -1},
     2000.0f},
    // 20
    {{{40, 10}, {154, 1}, {-1, -1}, {-1, -1}, {-1, -1}},
     {40, 38, 42, 44, 45, 46, 50, 51, 52, 264, 265, 266, 267, 268, 269, 270, 271, 232, 233,
      234, 1, 2, 3, 4, 5, 0, 7, 8, 151, 152, 153, 154, -1},
     2000.0f},
    // 21
    {{{78, 12}, {107, 10}, {-1, -1}, {-1, -1}, {-1, -1}},
     {78, 75, 76, 83, 80, 81, 82, 192, 186, 183, 184, 185, 181, 182, 224, 225, 179, 180, 94,
      95, 97, 99, 101, 102, 103, 104, 105, 106, 107, -1},
     2000.0f},
    // 22
    {{{78, 12}, {276, 14}, {-1, -1}, {-1, -1}, {-1, -1}},
     {78, 75, 76, 83, 84, 85, 86, 257, 258, 259, 260, 235, 262, 263, 264, 265, 266, 267, 268,
      269, 270, 271, 232, 273, 274, 275, 276, -1},
     2000.0f},
};
static_assert(std::size(kCourseRoutes) == kCourseRouteCount);

}  // namespace

bool On() { return true; }

// --- Car records ---

void ResetDecals(Decal* decals, int count) {
  for (int i = 0; i < count; i++) {
    ResetDecal(decals[i]);
  }
}

// Car::Reset1568
void ResetOptions(CarOptions* options) {
  static constexpr uint8_t kDefaults[11] = {0, 0, 5, 0, 0, 0, 1, 2, 1, 2, 0};
  for (int i = 0; i < 11; i++) {
    options->bytes[i] = kDefaults[i];
  }
  options->unknown_12 = 0;
}

// Car::ResetSettings
void ResetSettings(CarSettings* settings) {
  static constexpr uint8_t kLevels[23] = {2, 2, 2, 2, 3, 7, 0, 0, 0, 0, 0, 0,
                                          0, 0, 0, 0, 0, 0, 0, 0, 0, 10, 0};
  for (int i = 0; i < 23; i++) {
    settings->levels[i] = kLevels[i];
  }
  for (auto& v : settings->unknown_0) {
    v = 0;
  }
}

// CarTuning::Reset
void ResetTuning(CarSetup* setup, bool flag) {
  setup->unknown_0 = 0;
  setup->has_flag = flag ? 1 : 0;
  setup->engine_stage = 0;
  setup->has_flag_copy = setup->has_flag == 1 ? 1 : 0;
  setup->intake_level = 0;
  setup->unknown_20 = 0;
  setup->computer_level = 0;
  setup->nitrous_level = 0;
  setup->transmission_level = 0;
  setup->drivetrain_level = 0;
  setup->suspension_level = 0;
  setup->unknown_44 = 0;
  setup->brake_level = 0;
  setup->differential_type = 0;
  setup->differential_level = 0;
  setup->weight_level = 0;
  setup->front_tire_type = 0;
  setup->front_tire_grade = 0;
  setup->rear_tire_type = 0;
  setup->rear_tire_grade = 0;
  setup->front_wheel = 0;
  setup->front_inch_up = 0;
  setup->rear_wheel = 0;
  setup->rear_inch_up = 0;
  for (auto& v : setup->aero_levels) {
    v = 0;
  }
  for (auto& v : setup->unknown_140) {
    v = 0;
  }
  setup->unknown_152 = 0;
  for (auto& v : setup->unknown_156) {
    v = 0;
  }
  setup->unknown_168 = 3;
  setup->unknown_172 = 0;
  for (TuningSlot& slot : setup->slots_176) {
    slot.unknown_8 = 0;
    slot.unknown_4 = 0;
    slot.unknown_0 = 1;
  }
}

// Car::Clear
void ClearCar(Guest& g, Car* car) {
  car->car_id = 0;
  ResetTuning(&car->setup, false);
  car->unknown_2 = 0;
  car->unknown_0 = 0;
  car->unknown_6 = 0;
  car->unknown_8 = 0;
  car->unknown_10 = 0;
  car->unknown_4 = -1;
  car->unknown_11 = 0;
  ResetSettings(&car->settings);
  ResetDecals(car->decals_288, 40);
  ResetDecals(car->decals_96, 6);
  ResetOptions(&car->options);
  for (CarSlot& slot : car->slots) {
    slot.unknown_0 = 0;
    slot.unknown_4 = 0;
    for (auto& v : slot.values) {
      v = 0.0f;
    }
  }
  (void)g;
}

int32_t Random(Guest& g) { return game::Random(); }  // rand

// 1 to 9, or 0 to 9 after a 10; a 0 is stored as 10.
uint8_t PlateDigit(Guest& g, uint8_t before) {
  constexpr int32_t kTen = 10;
  const int32_t digit = before == kTen ? Random(g) % kTen : Random(g) % 9 + 1;
  return uint8_t(digit == 0 ? kTen : digit);
}

// Car::SetModel (sub_820CD648): only the id without the spec tables. Plate
// class 5 within the small-car limits, else 33.
void SetModel(Guest& g, Car* car, uint32_t car_id) {
  constexpr float kRatioScale = 100.0f;         // 0x82002A10
  constexpr float kLevelScale = 20.0f;          // 0x82002520
  constexpr float kHundredth = 0.00999999978f;  // 0x820021EC
  constexpr uint32_t kSmallDisplacement = 2000, kSmallLength = 4700, kSmallHeight = 2000,
                     kSmallWidth = 1700;
  car->car_id = car_id;
  if (!game::CarParamsLoaded()) {
    return;
  }
  const CarSpec* spec = game::CarSpecOf(car->car_id);
  const SpecBlock1& b1 = spec->block1;
  const SpecBlock2& b2 = spec->block2;
  const SpecBlock2At132& stock = b2.block_132;
  ResetTuning(&car->setup, b2.turbo != 0);
  CarSettings& settings = car->settings;
  settings.final_drive = b1.final_drive;
  for (int i = 0; i < 8; i++) {
    settings.gear_ratios[i] = b1.gear_ratios[i + 1];
  }
  settings.levels[4] = uint8_t(b1.unknown_632);
  settings.levels[5] = uint8_t(b1.unknown_636);
  settings.levels[2] = uint8_t(stock.words_0[7]);
  settings.levels[3] = uint8_t(stock.words_0[9]);
  settings.levels[0] = uint8_t(stock.words_0[6]);
  settings.levels[0] = uint8_t(stock.words_0[8]);
  // Drive types 0 and 1 have no torque split.
  if (b1.drive_type != 0 && b1.drive_type != 1) {
    settings.levels[20] = 1;
    const float rear = ((kOne - b1.front_torque_share) * kRatioScale) * kLevelScale * kHundredth;
    settings.levels[21] = uint8_t(base::TruncateToInt32(double(rear)));
  } else {
    settings.levels[20] = 0;
  }
  CarSetup& setup = car->setup;
  setup.nitrous_level = int32_t(stock.words_0[0]);
  setup.unknown_140[2] = stock.words_0[1];
  setup.drivetrain_level = int32_t(stock.words_0[3]);
  setup.transmission_level = int32_t(stock.words_0[2]);
  setup.differential_type = int32_t(stock.words_0[4]);
  setup.differential_level = int32_t(stock.words_0[5]);
  for (int i = 0; i < 3; i++) {
    CarSlot& slot = car->slots[i];
    slot.unknown_0 = stock.groups[i][0];
    slot.unknown_4 = stock.groups[i][1];
    for (int v = 0; v < 3; v++) {
      slot.values[v] = float(int32_t(stock.groups[i][2 + v]));
    }
  }
  setup.front_tire_grade = stock.words_100[4];
  setup.front_tire_type = int32_t(stock.words_100[3]);
  setup.rear_tire_grade = stock.words_100[6];
  setup.rear_tire_type = int32_t(stock.words_100[5]);
  for (int i = 0; i < 5; i++) {
    TuningSlot& slot = setup.slots_176[i];
    const int32_t part = int32_t(stock.words_100[8 + 2 * i]);
    slot.unknown_8 = stock.words_100[7 + 2 * i];
    slot.unknown_0 = uint32_t(part / 3 + 1);
    slot.unknown_4 = uint32_t(part % 3);
  }
  // License plate: class, region, letter, four digits.
  uint8_t* plate = car->options.bytes;
  if (b2.displacement <= kSmallDisplacement && b2.words_72[1] <= kSmallLength &&
      b2.words_72[2] <= kSmallHeight && b2.words_72[3] <= kSmallWidth) {
    plate[2] = 5;
    plate[3] = 0;
  } else {
    plate[2] = 3;
    plate[3] = 3;
  }
  plate[4] = 0;
  plate[5] = uint8_t(Random(g) % 30);
  plate[1] = uint8_t(Random(g) % 105);
  const int32_t first = Random(g) % 10;
  plate[6] = uint8_t(first == 0 ? 10 : first);
  plate[7] = PlateDigit(g, plate[6]);
  plate[8] = PlateDigit(g, plate[7]);
  plate[9] = uint8_t(Random(g) % 9 + 1);
  const int32_t id = int32_t(car_id);
  if (id == 56 || (id > 63 && id <= 68) || id == 70) {
    plate[10] = 1;
  }
}

void DecalFromBuild(Guest& g, Decal* decal, const DecalBuild* build);

// Car::FromBuild (sub_820CDA98)
void FromBuild(Guest& g, Car* car, const CarBuild* build) {
  constexpr float kRatioStep = 0.0500000007f;  // 0x820021C4
  constexpr int kDecalGroups[8] = {0, 2, 4, 6, 7, 8, 10, 11};
  constexpr int kLevelOf[23] = {0, 1, 2, 3, 8, 9, 6, 7, 10, 11, 12, 13, 14, 15, 16, 17, 22, 20, 21, 18, 19, 4, 5};
  constexpr int32_t kWheelsPerModel = 10;
  ClearCar(g, car);
  car->car_id = build->car_id;
  SetModel(g, car, car->car_id);
  const int16_t first = int16_t(build->unknown_2788);
  car->unknown_0 = uint16_t(first);
  car->unknown_2 = uint16_t(first);
  car->unknown_8 = uint16_t(build->unknown_2796);
  car->unknown_10 = uint8_t(build->unknown_2800);
  car->unknown_11 = uint8_t(build->unknown_2804);
  car->unknown_6 = uint16_t(build->unknown_2792);
  for (int i = 0; i < 3; i++) {
    DecalFromBuild(g, &car->decals_96[i], &build->decals[i]);
    DecalFromBuild(g, &car->decals_96[i + 3], &build->decals[i + 3]);
  }
  for (int group = 0; group < 8; group++) {
    for (int i = 0; i < 5; i++) {
      DecalFromBuild(g, &car->decals_288[5 * group + i], &build->decal_groups[kDecalGroups[group]][i]);
    }
  }
  f32_be* ratios = &car->settings.final_drive;
  for (int i = 0; i < 7; i++) {
    const float step = build->ratio_steps[i];
    if (step != 0.0f) {
      ratios[i] = float(std::fma(double(step), double(kRatioStep), double(kOne))) * ratios[i];
    }
  }
  for (int i = 0; i < 23; i++) {
    car->settings.levels[kLevelOf[i]] = uint8_t(build->levels[i]);
  }
  u32_be* options = reinterpret_cast<u32_be*>(&car->options);
  for (int i = 0; i < 4; i++) {
    options[i] = build->options[i];
  }
  for (int i = 0; i < 3; i++) {
    CarSlot& slot = car->slots[i];
    slot.unknown_0 = build->slots[i].unknown_0;
    slot.unknown_4 = build->slots[i].unknown_4;
    slot.values[0] = float(int32_t(build->slots[i].values[0]));
    slot.values[2] = float(int32_t(build->slots[i].values[2]));
    slot.values[1] = float(int32_t(build->slots[i].values[1]));
  }
  CarSetup& setup = car->setup;
  setup.engine_stage = int32_t(build->engine_stage);
  setup.intake_level = int32_t(build->intake_level);
  setup.computer_level = int32_t(build->computer_level);
  setup.unknown_20 = build->unknown_132;
  setup.nitrous_level = int32_t(build->nitrous_level);
  setup.drivetrain_level = int32_t(build->drivetrain_level);
  setup.transmission_level = int32_t(build->transmission_level);
  setup.suspension_level = int32_t(build->suspension_level);
  setup.brake_level = int32_t(build->brake_level);
  setup.unknown_44 = build->unknown_156;
  setup.differential_level = int32_t(build->differential_level);
  setup.differential_type = int32_t(build->differential_type);
  setup.weight_level = int32_t(build->weight_level);
  setup.front_tire_grade = build->front_tire_grade;
  setup.front_tire_type = int32_t(build->front_tire_type);
  setup.rear_tire_grade = build->rear_tire_grade;
  setup.rear_tire_type = int32_t(build->rear_tire_type);
  for (int i = 0; i < 11; i++) {
    const int from = i == 4 ? 5 : i == 5 ? 4 : i;
    setup.aero_levels[i] = int32_t(build->aero_levels[from]);
  }
  setup.front_wheel = build->front_wheel;
  setup.front_inch_up = int32_t(build->front_inch_up);
  setup.rear_wheel = build->rear_wheel;
  setup.rear_inch_up = int32_t(build->rear_inch_up);
  setup.unknown_140[0] = build->unknown_248;
  setup.unknown_140[2] = build->unknown_252;
  setup.unknown_152 = build->unknown_256;
  for (int i = 0; i < 3; i++) {
    setup.unknown_156[i] = build->unknown_260[i];
  }
  const int32_t front = build->front_wheel;
  setup.front_wheel = int32_t(game::FirstWheelOfModel(front / kWheelsPerModel)) + front % kWheelsPerModel;
  setup.front_inch_up = int32_t(build->front_inch_up);
  const int32_t rear = build->rear_wheel;
  setup.rear_wheel = int32_t(game::FirstWheelOfModel(rear / kWheelsPerModel)) + rear % kWheelsPerModel;
  setup.rear_inch_up = int32_t(build->rear_inch_up);
}

// Car::Init
void InitCar(Guest& g, Car* car) {
  ClearCar(g, car);
  car->unknown_3888 = 0;
  car->unknown_3892 = 1;
}

// RacerRecord::Init
void InitRecord(Guest& g, RacerRecord* record) {
  InitCar(g, &record->car);
  record->unknown_3920 = 0.0f;
  record->unknown_3912 = -1;
  record->unknown_3916 = -1;
  record->start.section = -1;
  record->start.slice = -1;
  record->unknown_3924 = 0;
}

// Decal::SetScaleX
void SetDecalScaleX(Decal* decal, float scale) { decal->scale[0] = scale; }

// CarDecal::FromBuild
void DecalFromBuild(Guest& g, Decal* decal, const DecalBuild* build) {
  decal->unknown_20 = uint16_t(uint32_t(build->unknown_20));
  decal->unknown_22 = uint8_t(uint32_t(build->unknown_24));
  decal->unknown_23 = uint8_t(uint32_t(build->unknown_28));
  decal->unknown_8[0] = build->unknown_8[0];
  decal->unknown_8[1] = build->unknown_8[1];
  g.ctx.fpscr.disableFlushMode();
  const float x = build->scale_x;
  if (x < 0.0f) {
    SetDecalScaleX(decal, -x);
    decal->unknown_28 = 1;
  } else {
    decal->unknown_28 = 0;
  }
  decal->scale[1] = build->scale_y;
  // Decal::SetScaleZ and SetImage: the shapes' and scene objects' setters of
  // the same words (vehicle_accessors.cpp, scene_models.cpp).
  g.ctx.fpscr.disableFlushMode();
  decal->unknown_8[2] = float(build->unknown_8[2]);
  decal->image = build->image;
}

// --- Racers and stages ---

// Racers::Add: returns the index, else -1.
int32_t AddRecord(Guest& g, Racers* racers, const Car* car, float f, uint32_t word) {
  if (!IsCarId(int32_t(uint32_t(car->car_id)))) {
    return -1;
  }
  u32_be& count = racers->unknown_444768[0];
  RacerRecord* record = &racers->records[uint32_t(count)];
  InitRecord(g, record);
  Memcpy(g, AddressOf(&racers->records[uint32_t(count)]), AddressOf(car), 3904);
  racers->records[uint32_t(count)].unknown_3920 = f;
  racers->records[uint32_t(count)].unknown_3924 = word;
  count = count + 1;
  return int32_t(uint32_t(count) - 1);
}

// Race::AddRacer: the first gets flag 0x1, the second 0x80.
int32_t AddRacer(Guest& g, Car* car, uint32_t extra, float f, uint32_t word) {
  Racers* racers = &Data()->racers;
  u32_be& added = racers->unknown_444768[1];
  if (added == 0u) {
    car->unknown_3888 |= 0x1;
  } else if (added == 1u) {
    car->unknown_3888 |= 0x80;
  }
  if (extra != 0) {
    car->unknown_3888 |= 0x400;
  }
  added = added + 1;
  return AddRecord(g, racers, car, f, word);
}

// Stages::AddRacer: stage -1 is the one being built. The stage and pair count
// are reread per word as the original: a fifth pair's racer overwrites the
// count (+76), and its word lands at the pair that count names.
void StagesAddRacer(Stages* stages, int32_t racer, uint32_t word, int32_t stage) {
  auto current = [&] {
    const uint32_t index = stage == -1 ? uint32_t(stages->unknown_800) : uint32_t(stage);
    return guest::Element<Stage>(AddressOf(stages->stages), index);
  };
  auto pair = [&] { return guest::Element<StagePair>(AddressOf(current()->pairs), uint32_t(current()->unknown_76)); };
  pair()->unknown_0 = racer;
  pair()->unknown_4 = word;
  current()->unknown_76 = current()->unknown_76 + 1;
}

// Stages::SetWord4
void StagesSetWord4(Stages* stages, uint32_t value, int32_t stage) {
  const uint32_t index = stage == -1 ? uint32_t(stages->unknown_800) : uint32_t(stage);
  guest::Element<Stage>(guest::AddressOf(stages->stages), index)->unknown_4 = value;
}

// Race::AddStage
void AddStage(uint32_t type) {
  if (type == kNoStage) {
    return;
  }
  Stages* stages = StagesOf(Data());
  stages->stages[uint32_t(stages->unknown_800)].unknown_0 = type;
  stages->unknown_800 = stages->unknown_800 + 1;
}

// LapRecord::Clear
void ClearLapRecord(Guest& g, LapRecord* record) {
  Memset(g, record, 0, 64);
  record->count = 0;
  record->unknown_64 = 0;
  record->car_hits = 0;
  record->track_hits = 0;
}

// CourseRecord::Reset
void ResetCourse(Guest& g, CourseRecord* course) {
  ClearLapRecord(g, &course->block);
  for (int i = 0; i < 10; i++) {
    course->slots[i].index = uint16_t(i);
    course->slots[i].next = int16_t(i + 1);
  }
  course->unknown_40 = 0;
  course->unknown_48 = 0;
  course->slots[9].next = -1;
  course->unknown_44 = -1;
  course->unknown_46 = -1;
  course->unknown_42 = -1;
}

// Stages::Reset
void ResetStages(Guest& g, Stages* stages) {
  Memset(g, stages, 0, sizeof(Stages));
  for (Stage& stage : stages->stages) {
    stage.unknown_4 = 0;
    stage.unknown_0 = 4;
    stage.unknown_8 = 0;
    for (StagePair& pair : stage.pairs) {
      pair.unknown_0 = -1;
      pair.unknown_4 = 2;
    }
    stage.unknown_76 = 0;
  }
  stages->unknown_800 = 0;
  stages->unknown_804 = 0;
  stages->camera_flags = 0;
  stages->unknown_808 = 0;
  ResetCourse(g, &stages->course);
}

// Stages::Clear: keeps camera_flags.
void ClearStages(Guest& g, Stages* stages) {
  const uint32_t kept = stages->camera_flags;
  ResetStages(g, stages);
  stages->camera_flags = kept;
}

// --- Routes ---

// Goes through the guest CourseRoutes::Get and Pairs::Last on the stack.
void SetRouteEnds(Guest& g, CourseRoute* route, int32_t course) {
  guest::StackFrame frame(g.ctx, 496);
  const uint32_t table_entry = frame.Local(288), copy = frame.Local(96), last_out = frame.Local(80);
  const uint32_t entry = AddressOf(CourseRoutesGet(g, table_entry, course));  // CourseRoutes::Get
  Memcpy(g, copy, entry, 184);
  route->first = *At<track_route::Place>(copy);
  RoutePlacesLast(At<track_route::Place>(last_out), At<track_route::Place>(copy));  // Pairs::Last
  route->last = *At<track_route::Place>(last_out);
}

// --- Start positions ---

CourseRoute* RouteOf(RaceData* data) { return reinterpret_cast<CourseRoute*>(&data->course); }

// Race::StartPosition: routes 14 to 42 use their course route entry.
track_route::Place StartPosition(Guest& g, int32_t route) {
  // Routes 1 to 13, then 43 to 46.
  static constexpr int16_t kFixed[][2] = {
      {132, 0}, {292, 0}, {229, 0}, {130, 0}, {129, 0}, {131, 0}, {128, 0},
      {137, 0}, {134, 0}, {136, 0}, {133, 0}, {42, 30}, {68, 50}};
  static constexpr int16_t kFixedLate[][2] = {{0, 10}, {0, 0}, {40, 40}, {40, 400}};
  static constexpr int16_t kOther[2] = {135, 0};  // Any other route.
  const int16_t* fixed = kOther;
  int32_t entry = -1;
  if (route >= 1 && route <= 13) {
    fixed = kFixed[route - 1];
  } else if (route >= 14 && route <= 19) {
    entry = 2 * route - 17;  // 11, 13, ... 21.
  } else if (route >= 20 && route <= 42) {
    entry = route - 20;
  } else if (route >= 43 && route <= 46) {
    fixed = kFixedLate[route - 43];
  }
  if (entry >= 0) {
    return CourseRouteOf(entry).places[0];
  }
  track_route::Place place;
  place.section = fixed[0];
  place.slice = fixed[1];
  return place;
}

// Racers::SetStart: with traffic, adds the 16 traffic records. Stage types 2
// and 3 start at 0 km/h.
void SetStart(Guest& g, Racers* racers, int32_t route, int32_t stage_type) {
  constexpr int kTrafficCars = 16;
  constexpr uint32_t kFirstTrafficModel = 55;
  constexpr float kStartSpeed = 70.0f;
  constexpr uint32_t kTrafficFlag = 0x4;
  constexpr uint32_t kFirstPlayer = 0x1, kSecondPlayer = 0x80, kStartsMoving = 0x2;
  // Made on the original's 4096-byte frame (+80), then copied in; the bytes
  // the inits leave are the frame's.
  guest::StackFrame frame(g.ctx, 4096);
  const track_route::Place start = StartPosition(g, route);
  u32_be& count = racers->unknown_444768[0];
  if (racers->unknown_444768[2] != 0) {
    RacerRecord* made = At<RacerRecord>(frame.Local(80));
    for (uint32_t i = 0; i < kTrafficCars; i++) {
      InitRecord(g, made);
      SetModel(g, &made->car, kFirstTrafficModel + i);
      made->car.unknown_3888 |= kTrafficFlag;
      game::RefreshCar(g, made->car);
      made->start_speed = kStartSpeed;
      made->start.section = 0;
      made->start.slice = 0;
      Memcpy(g, AddressOf(&racers->records[uint32_t(count)]), AddressOf(made), sizeof(RacerRecord));
      count = count + 1;
    }
  }
  const float speed = stage_type >= 2 && stage_type <= 3 ? 0.0f : kStartSpeed;
  for (int32_t i = 0; i < int32_t(uint32_t(count)); i++) {
    RacerRecord& record = racers->records[i];
    const uint32_t flags = record.car.unknown_3888;
    if (flags & (kFirstPlayer | kSecondPlayer)) {
      record.start = start;
      record.start_speed = speed;
    } else if (flags & kStartsMoving) {
      record.start_speed = speed;
    }
  }
}

// Race::PlaceRacers: race modes 0 and 4 copy in the save's course record.
void PlaceRacers(Guest& g) {
  RaceData* data = Data();
  Stages* stages = StagesOf(data);
  if (data->race_mode == 0 || data->race_mode == 4) {
    const SaveData* save = game::SaveDataOf(0);
    const CourseKey key = {data->course, data->racers.unknown_444768[2] == 0 ? 1 : 0};
    Memcpy(g, AddressOf(&stages->course), AddressOf(CourseRecordOf(save->course_records, key)),
           sizeof(stages->course));
  }
  const int32_t stage_type = stages->stages[uint32_t(stages->unknown_804)].unknown_0;
  SetStart(g, &data->racers, RouteOf(data)->route, stage_type);
}

// Route::Set
void SetRoute(Guest& g, CourseRoute* route, int32_t course, int32_t number) {
  route->course = course;
  route->route = number == kOwnRoute ? course + kOwnRouteOffset : number;
  SetRouteEnds(g, route, course);
}

// Route::Reset
void ResetRoute(Guest& g, CourseRoute* route) {
  route->course = 0;
  route->route = 20;
  SetRouteEnds(g, route, 0);
}

// Race::SetRoute
void RaceSetRoute(Guest& g, int32_t course, int32_t number) { SetRoute(g, RouteOf(Data()), course, number); }

// Stages::SetRoute: stage -1 is the current one.
void StagesSetRoute(Guest& g, Stages* stages, int32_t course, int32_t number, int32_t stage) {
  if (stage == -1) {
    stage = int32_t(stages->unknown_804);
  }
  SetRoute(g, reinterpret_cast<CourseRoute*>(stages->stages[stage].unknown_24), course, number);
}

// --- Small helpers ---

// RunningMean::Add
void RunningMeanAdd(Guest& g, RunningMean* mean, double value, int32_t weight) {
  const int32_t old_count = mean->count;
  const int32_t count = old_count + weight;
  if (count == 0) {
    return;
  }
  g.ctx.fpscr.disableFlushMode();
  const float old_mean = mean->mean;
  mean->count = count;
  const float w = float(double(weight));
  const float n0 = float(double(old_count));
  const float n1 = float(double(count));
  const float added = float(double(w) * value);
  const float sum = float(std::fma(double(n0), double(old_mean), double(added)));
  mean->mean = float(double(sum) / double(n1));
}

// Time::Pack: sign bit 31, minutes 16-30, seconds 10-15, milliseconds 0-9.
uint32_t PackTime(int32_t ms) {
  const uint32_t negative = ms < 0 ? 1u : 0u;
  const int32_t magnitude = ms < 0 ? int32_t(0u - uint32_t(ms)) : ms;
  const uint32_t minutes = uint32_t(magnitude / 60000) & 0x7FFF;
  const int32_t rest = int32_t(uint32_t(magnitude) - minutes * 60000u);
  const uint32_t seconds = uint32_t(rest / 1000) & 63;
  const uint32_t low = (seconds * 24u + uint32_t(rest)) & 0x3FF;
  return negative << 31 | minutes << 16 | seconds << 10 | low;
}

// Race::RivalLocation: for race kinds 4 and 5.
int32_t RivalLocation(int32_t location, int32_t offset) {
  static constexpr int32_t kBase[6] = {11, 13, 15, 17, 19, 21};
  if (location >= 14 && location <= 19) {
    return offset + kBase[location - 14];
  }
  return 8;
}

// SaveStats::CountMode
void CountMode(SaveStats* stats, int32_t mode) {
  i16_be& races = stats->modes[mode].races;
  if (races < kCountCap) {
    races = int16_t(races + 1);
  }
  if (int32_t(stats->unknown_6008) != mode) {
    stats->unknown_6008 = uint32_t(mode);
    stats->mode_streak = 1;
  } else if (int16_t(stats->mode_streak) < kCountCap) {
    stats->mode_streak = uint16_t(stats->mode_streak + 1);
  }
}

// --- Race entries and the race data ---

// RaceEntryPart::Reset (sub_82102038)
void ResetEntryPart(Guest& g, RaceEntryPart* part) {
  part->unknown_0 = 0xFFFFFFFFu;
  part->unknown_4 = 0xFFFFFFFFu;
  part->place = -1;
  part->time_count = 0;
  part->time = 0;
  for (LapRecord& lap : part->laps) {
    ClearLapRecord(g, &lap);
  }
  part->nitrous_ticks = 0;
  part->unknown_784 = 0;
  RunningMean mean;
  mean.mean = 0.0f;
  mean.count = 0;
  RunningMeanAdd(g, &mean, 0.0, 1);
  part->top_speed = 0.0f;
  part->hit_hard = 0;
  part->distance = 0.0f;
  part->unknown_820 = 0.0f;
  part->route_distance = 0.0f;
  part->unknown_828 = 0.0f;
  part->car_hits = 0;
  part->track_hits = 0;
  part->braked = 0;
  part->unknown_792 = mean.mean;
  part->unknown_796 = uint32_t(int32_t(mean.count));
  part->unknown_964 = 0;
  part->lap = 0;
}

// RaceEntry::Reset
void ResetEntry(Guest& g, RaceEntry* entry) {
  entry->unknown_3912 = 0;
  entry->unknown_3908 = 1;
  entry->unknown_0 = 0;
  entry->unknown_3924 = 0;
  entry->unknown_3920 = 0;
  for (RaceEntryPart& part : entry->parts) {
    ResetEntryPart(g, &part);
    part.unknown_784 = 12000;
    part.unknown_788 = 12000;
  }
  entry->clock_ticks = 0;
  ResetRoute(g, reinterpret_cast<CourseRoute*>(entry->unknown_3892));
}

// RaceEntries::Reset
void ResetEntries(Guest& g, RaceEntries* entries) {
  Memset(g, entries, 0, sizeof(RaceEntries));
  entries->unknown_381792 = 0;
  entries->unknown_381796 = 0;
  for (RaceEntry& entry : entries->entries) {
    ResetEntry(g, &entry);
  }
}

// Racers::Reset
void ResetRacers(Guest& g, Racers* racers) {
  for (auto& v : racers->unknown_444768) {
    v = 0;
  }
  for (RacerRecord& record : racers->records) {
    InitRecord(g, &record);
  }
}

// RaceData::Reset
void ResetRaceData(Guest& g) {
  RaceData* data = Data();
  ResetRoute(g, RouteOf(data));
  data->unknown_28[0] = 0;
  data->unknown_28[1] = 0;
  data->unknown_28[2] = 0;
  data->unknown_28[3] = 0;
  data->course_variant = 0;
  data->course_flags = 0;
  data->route_bits = 0;
  ResetRacers(g, &Data()->racers);
  ResetStages(g, StagesOf(Data()));
  ResetEntries(g, &Data()->entries);
  data = Data();
  data->free_run_ticks = 1;
  data->free_run_slow_ticks = 0;
  data->unknown_827864[0] = 0;
  data->unknown_827864[1] = 0;
  data->unknown_827864[2] = 0;
  data = Data();
  data->unknown_827876[0] = 0;
  data->unknown_827876[1] = 0;
  data->unknown_827876[2] = 0;
  data->play_mode = 7;
  data->race_mode = 2;
}

// CourseRoutes::Get
CourseRouteEntry CourseRouteOf(int32_t index) {
  const CourseRouteData& data = kCourseRoutes[index];
  CourseRouteEntry entry;
  for (int k = 0; k < 5; k++) {
    entry.places[k].section = data.places[k][0];
    entry.places[k].slice = data.places[k][1];
  }
  bool ended = false;
  for (int k = 0; k < CourseRouteEntry::kSections; k++) {
    ended = ended || data.sections[k] == -1;
    entry.sections[k] = ended ? -1 : int32_t(data.sections[k]);
  }
  entry.unknown_180 = data.unknown_180;
  return entry;
}

// --- The race's set-up ---

// Car::unknown_3888 flags.
constexpr uint32_t kStartsMoving = 0x2;       // Gets the start speed.
constexpr uint32_t kRivalsRival = 0x202;
constexpr uint32_t kChainedRival = 0x302;     // Race kinds 1 and 3.
constexpr uint32_t kNotFound = 0x300;         // An event list item not found yet.
constexpr uint32_t kAlreadyThere = 0x800;
// By the rival's location.
constexpr int32_t kCourseByLocation = 48;
constexpr int32_t kLocationCourses[10] = {20, 22, 24, 25, 31, 33, 35, 37, 39, 41};  // 0x820080E0's jumps
// Race kinds 4 and 5.
constexpr uint32_t kRivalRaceMode = 3;
// DayRouteBits (.rdata): the route bits a weekday sets, two a day, -1 for
// none.
struct DayRouteBits {
  i16_be bits[2];
};
GUEST_SIZE(DayRouteBits, 4);
constexpr uint32_t kDayRouteBits = 0x820080B4;
constexpr int32_t kWeekdays = 7;
// Day 1.
constexpr uint32_t kRollingStartModel = 11;

// Built in the caller's frame: the words the init leaves are the frame's.
void MakeItemRecord(Guest& g, RacerRecord* record, const ItemRecord* item, uint32_t flags) {
  InitRecord(g, record);
  record->unknown_3912 = int32_t(item->id);
  record->unknown_3924 = uint32_t(int32_t(item->sort_key));
  FromBuild(g, &record->car, &item->build);
  record->car.unknown_3888 |= flags;
}

int32_t AppendRecord(Guest& g, Racers* racers, RacerRecord* record) {
  game::RefreshCar(g, record->car);
  u32_be& count = racers->unknown_444768[0];
  Memcpy(g, AddressOf(&racers->records[uint32_t(count)]), AddressOf(record), sizeof(RacerRecord));
  count = count + 1;
  return int32_t(uint32_t(count)) - 1;
}

int32_t SetUpRival(Guest& g, int32_t course, int32_t id, bool make_records) {
  RaceData* data = Data();
  Racers* racers = &data->racers;
  Stages* stages = StagesOf(data);
  guest::StackFrame frame(g.ctx, 4112);  // The original's; the record at +80.
  RacerRecord* made = At<RacerRecord>(frame.Local(80));
  auto rival_index = [&](int32_t rival, uint32_t flags) {
    if (make_records) {
      MakeItemRecord(g, made, game::DataItem(rival), flags);
      return AppendRecord(g, racers, made);
    }
    const int32_t index = racers->IndexOf(rival);
    guest::Element<RacerRecord>(AddressOf(racers->records), uint32_t(index))->car.unknown_3888 |= kAlreadyThere;
    return index;
  };
  // RaceSetRoute only for made records.
  auto set_route = [&](int32_t route_course, int32_t number) {
    if (make_records) {
      RaceSetRoute(g, route_course, number);
    }
    StagesSetRoute(g, stages, route_course, number, -1);
  };

  const ItemRecord* item = game::DataItem(id);
  if (course == kCourseByLocation && uint32_t(int32_t(item->location)) <= 9) {
    course = kLocationCourses[item->location];
  }
  int32_t index;
  if (make_records) {
    MakeItemRecord(g, made, item, kStartsMoving);
    index = AppendRecord(g, racers, made);
  } else {
    index = racers->IndexOf(id);
  }
  StagesAddRacer(stages, 0, 2, -1);
  StagesAddRacer(stages, index, 2, -1);

  const int32_t kind = item->race_kind;  // Negative kinds: none of the cases.
  switch (uint32_t(kind)) {
    case 0:
      set_route(0, course);
      stages->SetType(0, -1);
      break;
    case 1: {
      // A chain of rivals, each the next's item; records only.
      set_route(0, course);
      if (make_records) {
        const ItemRecord* chained = item;
        for (int i = 0; i < 3; i++) {
          const int32_t next = chained->rivals[i];
          if (next == -1) {
            break;
          }
          chained = game::DataItem(next);
          MakeItemRecord(g, made, chained, kChainedRival);
          AppendRecord(g, racers, made);
        }
      }
      StagesSetWord4(stages, 1, -1);
      stages->SetType(0, -1);
      break;
    }
    case 2:
    case 5:
      for (int i = 0; i < 3; i++) {
        const int32_t rival = item->rivals[i];
        if (rival == -1) {
          break;
        }
        StagesAddRacer(stages, rival_index(rival, kRivalsRival), 2, -1);
      }
      if (kind == 2) {
        set_route(0, course);
        stages->SetType(0, -1);
      } else {
        data->race_mode = kRivalRaceMode;
        set_route(RivalLocation(course, item->location_offset), kOwnRoute);
        if (make_records) {
          stages->SetType(1, -1);
        }
      }
      break;
    case 3: {
      // A stage per rival's rivals, on through the last rival's own.
      set_route(0, course);
      stages->SetType(0, -1);
      const i16_be* rivals = game::DataItem(id)->rivals;
      while (rivals[0] != -1) {
        StagesAddRacer(stages, 0, 2, -1);
        int32_t last = -1;
        for (int i = 0; i < 3; i++) {
          const int32_t rival = rivals[i];
          if (rival == -1) {
            break;
          }
          StagesAddRacer(stages, rival_index(rival, kChainedRival), 2, -1);
          last = rival;
        }
        if (last == -1) {
          break;
        }
        stages->SetType(0, -1);
        rivals = game::DataItem(last)->rivals;
      }
      break;
    }
    case 4:
      data->race_mode = kRivalRaceMode;
      set_route(RivalLocation(course, item->location_offset), kOwnRoute);
      stages->SetType(1, -1);
      break;
    default:
      break;
  }
  return 1;
}

void SetUp(Guest& g, SaveData* save, int32_t rival) {
  // The original's 11984-byte frame: the player's car at +7952 (Racers::Add
  // also copies the 8 bytes after it), the rolling start's record at +80, the
  // event's records at +4016. The bytes their inits leave are the frame's.
  guest::StackFrame frame(g.ctx, 11984);
  save->unknown_6112 = kCourseByLocation;
  ResetRaceData(g);
  const int32_t random = game::Random();  // rand
  RaceData* data = Data();
  data->unknown_827864[2] = uint32_t(random % 10);
  data->play_mode = 1;
  data->race_mode = 2;
  data->course_variant = int32_t(uint32_t(save->mode));
  Racers* racers = &data->racers;
  Stages* stages = StagesOf(data);

  {
    Car* car = At<Car>(frame.Local(7952));
    InitCar(g, car);
    game::SavedCar& saved = save->garage.Selected();
    Memcpy(g, AddressOf(car), AddressOf(saved.car), game::SavedCar::kCarBytes);
    car->unknown_3892 = game::SaveDataOf(0)->options.unknown_0[5];
    game::RefreshCar(g, *car);
    AddRacer(g, car, 0, saved.distance, uint32_t(int32_t(int8_t(save->unknown_8))));
  }
  const uint32_t mode = save->mode;
  racers->unknown_444768[2] = mode == 1 ? 2u : mode == 2 ? 1u : 3u;
  racers->unknown_444768[3] = 5;
  RaceSetRoute(g, 0, int32_t(uint32_t(save->unknown_6108)));

  if (save->day == 1) {
    // The rolling start.
    StagesAddRacer(stages, 0, 2, -1);
    RacerRecord* made = At<RacerRecord>(frame.Local(80));
    InitRecord(g, made);
    SetModel(g, &made->car, kRollingStartModel);
    Car& car = made->car;
    car.unknown_0 = 0xFFFE;
    car.unknown_6 = 1;
    car.unknown_8 = 234;
    car.unknown_10 = 92;
    car.unknown_11 = 64;
    static constexpr uint8_t kOptions[9] = {18, 3, 3, 0, 6, 10, 7, 2, 7};  // Bytes 1 to 9.
    std::memcpy(&car.options.bytes[1], kOptions, sizeof(kOptions));
    car.options.unknown_12 = 0;
    car.unknown_3888 |= kStartsMoving;
    const int32_t index = AppendRecord(g, racers, made);
    StagesAddRacer(stages, index, 2, -1);
    stages->unknown_808 = 1;
    data->camera_flags |= 0x8;
    AddStage(0);
  } else if (rival != -1) {
    SetUpRival(g, int32_t(uint32_t(save->unknown_6108)), rival, true);
    stages->unknown_808 = 1;
    data->camera_flags |= 0x10;
  } else {
    // The event's list; the first owned item is the rival, its records
    // already added.
    const int32_t first_owned = game::race_event::CurrentFirstOwned(g);
    RaceSetRoute(g, 0, int32_t(uint32_t(save->unknown_6108)));
    data->camera_flags |= 0x8;
    const game::RaceEvent* event = game::race_event::Current();
    const int32_t count = int16_t(game::race_event::Count());
    RacerRecord* made = At<RacerRecord>(frame.Local(4016));
    for (int32_t i = 0; i < count; i++) {
      const game::RaceEventEntry* entry = guest::Element<game::RaceEventEntry>(event->list.address, uint32_t(i));
      MakeItemRecord(g, made, game::DataItem(entry->item_id), kStartsMoving);
      made->unknown_3916 = i;
      made->start = entry->start;
      if (entry->found == 0) {
        made->car.unknown_3888 |= kNotFound;
      }
      AppendRecord(g, racers, made);
    }
    if (first_owned != -1) {
      SetUpRival(g, int32_t(uint32_t(save->unknown_6108)), first_owned, false);
    }
  }

  // Routes 14 to 19 count on 0 to 5's count.
  data->course_flags = save->unknown_104728;
  data->route_bits = 0;
  const DayRouteBits* today = guest::Element<DayRouteBits>(kDayRouteBits, uint32_t(save->day % kWeekdays));
  for (const int16_t bit : today->bits) {
    if (bit >= 0) {
      // A bit array from route_bits on: a bit past 31 sets a word after it.
      *guest::Element<u32_be>(AddressOf(&data->route_bits), uint32_t(bit) >> 5) |= 1u << (bit & 31);
    }
  }
  PlaceRacers(g);
  const uint32_t route = save->unknown_6108;
  int32_t counted = -1;
  if (route - 14 <= 5) {
    counted = int32_t(route - 14);
  } else if (route <= 13) {
    counted = int32_t(route);
  }
  if (counted >= 0) {
    i16_be& races = save->stats.route_races[counted];
    if (races < kCountCap) {
      races = int16_t(races + 1);
    }
  }
  CountMode(&save->stats, int32_t(uint32_t(save->mode)));
}

}  // namespace game::race_setup

namespace {

using game::Car;
using game::CourseRoute;
using game::Decal;
using game::Stages;
using guest::At;
using guest::Guest;
namespace rs = game::race_setup;

}  // namespace

#define SBX_RACE_SETUP_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();              \
  Guest g(ctx, base);

namespace game {

// RaceData::RaceData
uint32_t RaceDataConstruct(Guest& g, game::RaceData* data) {
  for (game::RaceEntry& entry : data->entries.entries) {
    game::ArrayConstruct(g, entry.parts, uint32_t(sizeof(game::RaceEntryPart)), 4,
                         rs::kRaceEntryPartConstructor);
  }
  return guest::AddressOf(data);
}

}  // namespace game

// Car::ResetDecals40: r3 the car +288.
extern "C" GUEST_FUNC(sub_820CC248) {
  SBX_RACE_SETUP_FALLBACK(sub_820CC248)
  rs::ResetDecals(At<Decal>(ctx.r3.u32), 40);
}

// Car::ResetDecals6: r3 the car +96.
extern "C" GUEST_FUNC(sub_820CC998) {
  SBX_RACE_SETUP_FALLBACK(sub_820CC998)
  rs::ResetDecals(At<Decal>(ctx.r3.u32), 6);
}

// Car::Reset1568
extern "C" GUEST_FUNC(sub_820CCA18) {
  SBX_RACE_SETUP_FALLBACK(sub_820CCA18)
  rs::ResetOptions(At<game::CarOptions>(ctx.r3.u32));
}

// Car::ResetSettings
extern "C" GUEST_FUNC(sub_820CD500) {
  SBX_RACE_SETUP_FALLBACK(sub_820CD500)
  rs::ResetSettings(At<game::CarSettings>(ctx.r3.u32));
}

// Decal setters
extern "C" GUEST_FUNC(sub_820CC1F0) {  // Decal::SetScaleX
  SBX_RACE_SETUP_FALLBACK(sub_820CC1F0)
  ctx.fpscr.disableFlushMode();
  rs::SetDecalScaleX(At<Decal>(ctx.r3.u32), float(ctx.f1.f64));
}
extern "C" GUEST_FUNC(sub_820CC1F8) {  // Decal::SetScaleY
  SBX_RACE_SETUP_FALLBACK(sub_820CC1F8)
  ctx.fpscr.disableFlushMode();
  At<Decal>(ctx.r3.u32)->scale[1] = float(ctx.f1.f64);
}
extern "C" GUEST_FUNC(sub_820CC200) {  // Decal::Set8
  SBX_RACE_SETUP_FALLBACK(sub_820CC200)
  ctx.fpscr.disableFlushMode();
  At<Decal>(ctx.r3.u32)->unknown_8[0] = float(ctx.f1.f64);
}
extern "C" GUEST_FUNC(sub_820CC208) {  // Decal::Set12
  SBX_RACE_SETUP_FALLBACK(sub_820CC208)
  ctx.fpscr.disableFlushMode();
  At<Decal>(ctx.r3.u32)->unknown_8[1] = float(ctx.f1.f64);
}
extern "C" GUEST_FUNC(sub_820CC218) {  // Decal::Set20
  SBX_RACE_SETUP_FALLBACK(sub_820CC218)
  Decal* decal = At<Decal>(ctx.r3.u32);
  decal->unknown_20 = uint16_t(ctx.r4.u32 >> 16);
  decal->unknown_22 = uint8_t(ctx.r4.u32 >> 8);
  decal->unknown_23 = uint8_t(ctx.r4.u32);
}
extern "C" GUEST_FUNC(sub_820CC220) {  // Decal::SetFlipped
  SBX_RACE_SETUP_FALLBACK(sub_820CC220)
  At<Decal>(ctx.r3.u32)->unknown_28 = ctx.r4.u32;
}

// CarDecal::FromBuild
extern "C" GUEST_FUNC(sub_820CD9D0) {
  SBX_RACE_SETUP_FALLBACK(sub_820CD9D0)
  rs::DecalFromBuild(g, At<Decal>(ctx.r3.u32), At<game::DecalBuild>(ctx.r4.u32));
}

// Car::SetModel
extern "C" GUEST_FUNC(sub_820CD648) {
  SBX_RACE_SETUP_FALLBACK(sub_820CD648)
  rs::SetModel(g, At<Car>(ctx.r3.u32), ctx.r4.u32);
}

// Car::FromBuild
extern "C" GUEST_FUNC(sub_820CDA98) {
  SBX_RACE_SETUP_FALLBACK(sub_820CDA98)
  rs::FromBuild(g, At<Car>(ctx.r3.u32), At<game::CarBuild>(ctx.r4.u32));
}

// CarTuning::Reset
extern "C" GUEST_FUNC(sub_820CD3B8) {
  SBX_RACE_SETUP_FALLBACK(sub_820CD3B8)
  rs::ResetTuning(At<game::CarSetup>(ctx.r3.u32), ctx.r4.u32 != 0);
}

// Car::SetupVehicle
extern "C" GUEST_FUNC(sub_820CD368) {
  SBX_RACE_SETUP_FALLBACK(sub_820CD368)
  const uint32_t car = ctx.r3.u32;
  const uint32_t vehicle = ctx.r4.u32;
  game::SetUpCarData(g, At<game::CarData>(vehicle), At<game::Car>(car));  // Vehicle::SetupFromCar
}

// Car::Clear, Car::Init
extern "C" GUEST_FUNC(sub_820CD590) {
  SBX_RACE_SETUP_FALLBACK(sub_820CD590)
  rs::ClearCar(g, At<Car>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_820CD378) {
  SBX_RACE_SETUP_FALLBACK(sub_820CD378)
  rs::InitCar(g, At<Car>(ctx.r3.u32));
}

// Race::StartPosition: returns the place as one word.
extern "C" GUEST_FUNC(sub_82101C20) {
  SBX_RACE_SETUP_FALLBACK(sub_82101C20)
  const game::track_route::Place place = rs::StartPosition(g, ctx.r3.s32);
  ctx.r3.u64 = uint32_t(uint16_t(int16_t(place.section))) << 16 | uint16_t(int16_t(place.slice));
}

// Racers::SetStart
extern "C" GUEST_FUNC(sub_82101ED8) {
  SBX_RACE_SETUP_FALLBACK(sub_82101ED8)
  rs::SetStart(g, At<game::Racers>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32);
  ctx.r3.u64 = 1;
}

// Race::PlaceRacers
extern "C" GUEST_FUNC(sub_821021D0) {
  SBX_RACE_SETUP_FALLBACK(sub_821021D0)
  rs::PlaceRacers(g);
}

// RacerRecord::Init
extern "C" GUEST_FUNC(sub_820FF958) {
  SBX_RACE_SETUP_FALLBACK(sub_820FF958)
  rs::InitRecord(g, At<game::RacerRecord>(ctx.r3.u32));
}

// Racers::Reset
extern "C" GUEST_FUNC(sub_820FFAC8) {
  SBX_RACE_SETUP_FALLBACK(sub_820FFAC8)
  rs::ResetRacers(g, At<game::Racers>(ctx.r3.u32));
}

// Racers::Add: f1 and r6 the record's +3920 and +3924.
extern "C" GUEST_FUNC(sub_820FF9B0) {
  SBX_RACE_SETUP_FALLBACK(sub_820FF9B0)
  ctx.fpscr.disableFlushMode();
  ctx.r3.s64 = rs::AddRecord(g, At<game::Racers>(ctx.r3.u32), At<Car>(ctx.r4.u32), float(ctx.f1.f64),
                             ctx.r6.u32);
}

// Race::SetUpRival
extern "C" GUEST_FUNC(sub_82112F00) {
  SBX_RACE_SETUP_FALLBACK(sub_82112F00)
  ctx.r3.s64 = rs::SetUpRival(g, ctx.r3.s32, ctx.r4.s32, ctx.r5.s32 != 0);
}

// Race::SetUp
extern "C" GUEST_FUNC(sub_82115F18) {
  SBX_RACE_SETUP_FALLBACK(sub_82115F18)
  rs::SetUp(g, At<game::SaveData>(ctx.r3.u32), ctx.r4.s32);
}

// Race::AddRacer: f1 and r6 as Racers::Add.
int32_t rs::RaceAddRacer(Guest& g, Car* car, uint32_t extra, float distance, uint32_t word) {
  g.ctx.fpscr.disableFlushMode();
  return AddRacer(g, car, extra, distance, word);
}
extern "C" GUEST_FUNC(sub_82101910) {
  SBX_RACE_SETUP_FALLBACK(sub_82101910)
  ctx.r3.s64 = rs::RaceAddRacer(g, At<Car>(ctx.r3.u32), ctx.r5.u32, float(ctx.f1.f64), ctx.r6.u32);
}

// Stages::SetWord4
extern "C" GUEST_FUNC(sub_820FFBD8) {
  SBX_RACE_SETUP_FALLBACK(sub_820FFBD8)
  rs::StagesSetWord4(At<Stages>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32);
}

// RaceData::RivalCourse
extern "C" GUEST_FUNC(sub_820FFAA8) {
  SBX_RACE_SETUP_FALLBACK(sub_820FFAA8)
  ctx.r3.u64 = uint32_t(rs::Data()->rival_course);
}

// Stages::AddRacer
extern "C" GUEST_FUNC(sub_820FFC08) {
  SBX_RACE_SETUP_FALLBACK(sub_820FFC08)
  rs::StagesAddRacer(At<Stages>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32, ctx.r6.s32);
}

// Race::AddStage
extern "C" GUEST_FUNC(sub_82101978) {
  SBX_RACE_SETUP_FALLBACK(sub_82101978)
  rs::AddStage(ctx.r3.u32);
}

// LapRecord::Clear
extern "C" GUEST_FUNC(sub_820FF6A8) {
  SBX_RACE_SETUP_FALLBACK(sub_820FF6A8)
  rs::ClearLapRecord(g, At<game::LapRecord>(ctx.r3.u32));
}

// CourseRecord::Reset
extern "C" GUEST_FUNC(sub_82105E20) {
  SBX_RACE_SETUP_FALLBACK(sub_82105E20)
  rs::ResetCourse(g, At<game::CourseRecord>(ctx.r3.u32));
}

// Stages::Reset, Stages::Clear
extern "C" GUEST_FUNC(sub_821019B0) {
  SBX_RACE_SETUP_FALLBACK(sub_821019B0)
  rs::ResetStages(g, At<Stages>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82101A50) {
  SBX_RACE_SETUP_FALLBACK(sub_82101A50)
  rs::ClearStages(g, At<Stages>(ctx.r3.u32));
}

// Stages::Next: on to the next stage (true), or past the last the stages
// reset (false). unknown_800 is the count, unknown_804 the current one.
bool rs::StagesNext(Guest& g, Stages* stages) {
  if (int32_t(stages->unknown_804) < int32_t(stages->unknown_800) - 1) {
    stages->unknown_804 = stages->unknown_804 + 1;
    return true;
  }
  ResetStages(g, stages);
  return false;
}
extern "C" GUEST_FUNC(sub_82101A90) {
  SBX_RACE_SETUP_FALLBACK(sub_82101A90)
  ctx.r3.u64 = rs::StagesNext(g, At<Stages>(ctx.r3.u32)) ? 1 : 0;
}

// Route::Reset, Route::Set
extern "C" GUEST_FUNC(sub_82101B18) {
  SBX_RACE_SETUP_FALLBACK(sub_82101B18)
  rs::ResetRoute(g, At<CourseRoute>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82101B98) {
  SBX_RACE_SETUP_FALLBACK(sub_82101B98)
  const uint32_t route = ctx.r3.u32;
  const int32_t course = ctx.r4.s32, number = ctx.r5.s32;
  rs::SetRoute(g, At<CourseRoute>(route), course, number);
}

// Race::SetRoute
extern "C" GUEST_FUNC(sub_82101EC0) {
  SBX_RACE_SETUP_FALLBACK(sub_82101EC0)
  const int32_t course = ctx.r3.s32, number = ctx.r4.s32;
  rs::RaceSetRoute(g, course, number);
}

// Stages::SetRoute
extern "C" GUEST_FUNC(sub_82102018) {
  SBX_RACE_SETUP_FALLBACK(sub_82102018)
  const uint32_t stages = ctx.r3.u32;
  const int32_t course = ctx.r4.s32, number = ctx.r5.s32, stage = ctx.r6.s32;
  rs::StagesSetRoute(g, At<Stages>(stages), course, number, stage);
}

// RunningMean::Add
extern "C" GUEST_FUNC(sub_821017E8) {
  SBX_RACE_SETUP_FALLBACK(sub_821017E8)
  rs::RunningMeanAdd(g, At<game::RunningMean>(ctx.r3.u32), ctx.f1.f64, ctx.r5.s32);
}

// Time::Pack
extern "C" GUEST_FUNC(sub_82101850) {
  SBX_RACE_SETUP_FALLBACK(sub_82101850)
  ctx.r3.u64 = rs::PackTime(ctx.r3.s32);
}

// Race::RivalLocation
extern "C" GUEST_FUNC(sub_82101780) {
  SBX_RACE_SETUP_FALLBACK(sub_82101780)
  ctx.r3.s64 = rs::RivalLocation(ctx.r3.s32, ctx.r4.s32);
}

// SaveStats::CountMode
extern "C" GUEST_FUNC(sub_82110A30) {
  SBX_RACE_SETUP_FALLBACK(sub_82110A30)
  rs::CountMode(At<game::SaveStats>(ctx.r3.u32), ctx.r4.s32);
}

// RaceEntryPart::RaceEntryPart
extern "C" GUEST_FUNC(sub_82101EA8) {
  SBX_RACE_SETUP_FALLBACK(sub_82101EA8)
  game::RaceEntryPart* part = At<game::RaceEntryPart>(ctx.r3.u32);
  part->unknown_792 = 0.0f;
  part->unknown_796 = 0;
}

// RaceEntryPart::Reset
extern "C" GUEST_FUNC(sub_82102038) {
  SBX_RACE_SETUP_FALLBACK(sub_82102038)
  rs::ResetEntryPart(g, At<game::RaceEntryPart>(ctx.r3.u32));
}

// RaceEntry::Reset
extern "C" GUEST_FUNC(sub_821020F0) {
  SBX_RACE_SETUP_FALLBACK(sub_821020F0)
  rs::ResetEntry(g, At<game::RaceEntry>(ctx.r3.u32));
}

// RaceEntries::Reset
extern "C" GUEST_FUNC(sub_82102158) {
  SBX_RACE_SETUP_FALLBACK(sub_82102158)
  rs::ResetEntries(g, At<game::RaceEntries>(ctx.r3.u32));
}

// RaceData::Reset, RaceData::ResetGlobal
extern "C" GUEST_FUNC(sub_82102278) {
  SBX_RACE_SETUP_FALLBACK(sub_82102278)
  rs::ResetRaceData(g);
}
extern "C" GUEST_FUNC(sub_82102330) {
  SBX_RACE_SETUP_FALLBACK(sub_82102330)
  rs::ResetRaceData(g);
}

// RaceData::RaceData
extern "C" GUEST_FUNC(sub_82102340) {
  SBX_RACE_SETUP_FALLBACK(sub_82102340)
  ctx.r3.u64 = game::RaceDataConstruct(g, At<game::RaceData>(ctx.r3.u32));
}

// CourseRoutes::Get: r3 the entry out, r4 the index. Returns r3. The game
// builds the whole table on its frame (+80) and copies the entry out with
// memcpy, unchecked: here only the asked entry is built in its place. An index
// past the table copies what the frame holds there: the back chain, its spill
// of the out address (+4312), the caller's r14-r31 and return address it saves
// at the frame's top, the index it stores in the caller's frame, the stack
// around them. Those are stored as it does.
game::CourseRouteEntry* rs::CourseRoutesGet(Guest& g, uint32_t out, int32_t index) {
  constexpr uint32_t kFrameBytes = 4480;
  constexpr uint32_t kTableAt = 80;
  constexpr uint32_t kOutSpill = 4312;
  constexpr uint32_t kIndexSpill = 28;  // In the caller's frame.
  PPCContext& ctx = g.ctx;
  const uint32_t caller = ctx.r1.u32;
  const PPCRegister* saved[] = {&ctx.r14, &ctx.r15, &ctx.r16, &ctx.r17, &ctx.r18, &ctx.r19,
                                &ctx.r20, &ctx.r21, &ctx.r22, &ctx.r23, &ctx.r24, &ctx.r25,
                                &ctx.r26, &ctx.r27, &ctx.r28, &ctx.r29, &ctx.r30, &ctx.r31};
  for (uint32_t i = 0; i < 18; i++) {
    *At<guest::be<uint64_t>>(caller - 152 + 8 * i) = saved[i]->u64;
  }
  *At<guest::u32_be>(caller - 8) = uint32_t(ctx.lr);
  guest::StackFrame frame(ctx, kFrameBytes);
  *At<guest::u32_be>(frame.Local(0)) = caller;
  *At<guest::u32_be>(caller + kIndexSpill) = uint32_t(index);
  *At<guest::be<uint64_t>>(frame.Local(kOutSpill)) = uint64_t(out);
  const uint32_t entry = frame.Local(kTableAt) + uint32_t(index) * uint32_t(sizeof(game::CourseRouteEntry));
  if (index >= 0 && index < game::kCourseRouteCount) {
    *At<game::CourseRouteEntry>(entry) = rs::CourseRouteOf(index);
  }
  renderer::Memcpy(g, out, entry, uint32_t(sizeof(game::CourseRouteEntry)));  // memcpy
  return At<game::CourseRouteEntry>(out);
}
extern "C" GUEST_FUNC(sub_821000A0) {
  SBX_RACE_SETUP_FALLBACK(sub_821000A0)
  ctx.r3.u64 = guest::AddressOf(rs::CourseRoutesGet(g, ctx.r3.u32, ctx.r4.s32));
}
