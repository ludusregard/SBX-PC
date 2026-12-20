// The garage cars and stage: garage car resets, the stage's car
// and its scene model record (SceneModelRecord::FromCar), the tuning screen's car data
// and the stand's busy marker. Scene pools, model applies and loads, car physics set-up
// and UI movies stay recompiled or in their own subsystems.

#include "debug/frame_state_diff.h"
#include "game/car_makers.h"
#include "base/float_convert.h"
#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/car_spec.h"
#include "game/front_end_movies.h"
#include "game/garage_stage.h"
#include "game/load_poll.h"
#include "game/part_catalog.h"
#include "game/physics.h"
#include "game/race_setup.h"
#include "game/scene.h"
#include "game/scene_models.h"
#include "game/table_refs.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "hooks/unlock_cut_cars.h"
#include "renderer/buffers.h"
#include "subtick/per_frame_logic.h"

#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>

SBX_SETTING_BOOL(rival_list_decals, true, "Game", "Cars",
                 "Rival cars on the rival list's stand show their vinyls and stickers (the "
                 "original never draws them).");

namespace {

using game::Car;
using game::CarData;
using game::CarDealerEntry;
using game::CarDealerList;
using game::CarOptions;
using game::CarSetupWords;
using game::GarageCar;
using game::GarageStage;
using game::GarageStageHolder;
using game::Paint;
using game::SaveGarage;
using game::SavedCar;
using game::SceneCarRecord;
using game::SceneModel;
using game::SceneModelRecord;
using game::SpecWheel;
using game::Tire;
using game::TuningScreen;
using game::Vector;
using game::WheelColor;
using game::kGarageCars;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::f32_be;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kDefaultSettings = 0x826B2D24;

constexpr uint32_t kCarScene = 0x826B2B24;    // [it] the car scene (writable)
constexpr uint32_t kStand = 0x826C7E88;       // [it]'s +0: the stage's holder (writable)
constexpr uint32_t kReloadCount = 0x826C7E8C; // ReloadModel's frame count (writable)
constexpr uint32_t kCarDealer = 0x826C7E9C;   // [it] the car dealer's list (writable)
constexpr uint32_t kMovieTable = 0x826B59AC;  // The UI movies (writable)

constexpr uint32_t kStagePool = 7;  // The car scene's pool the stage's model is in.
constexpr uint32_t kGarageMovie = 6;

// A car record's part slots (SceneCarRecord::part_order).
struct PartOrder {
  u32_be slots[11];
};
constexpr uint32_t kDefaultPartOrder[11] = {0, 0, 0, 1, 2, 3, 4, 5, 0, 6, 7};

constexpr float kByteToUnit = 1.0f / 255.0f;  // A color byte as 0 to 1.
static_assert(std::bit_cast<uint32_t>(kByteToUnit) == 0x3B808081);
constexpr float kDarkGray = 25.0f / 255.0f;
static_assert(std::bit_cast<uint32_t>(kDarkGray) == 0x3DC8C8C9);
constexpr float kDegreesToRadians = std::bit_cast<float>(0x3C8EFA35u);  // At 0x82002920.


// --- The garage cars ---------------------------------------------------------

void ResetGarageCar(Guest& g, GarageCar* car) {
  game::race_setup::ClearCar(g, reinterpret_cast<Car*>(car->car));
  car->unknown_1880 = 0;
  car->unknown_1884[0] = 0.0f;
  car->unknown_1884[1] = 0.0f;
  car->unknown_1892[0] = 0;
  car->unknown_1892[1] = 0;
  car->unknown_1960 = 1;
  car->settings = *At<GarageCar::Settings>(kDefaultSettings);
}

// --- A scene model record from a car -----------------------------------------

// CarModels::BlockOf (sub_82158AD0): the car models' order isn't the car specs'.
uint32_t BlockOf(uint32_t car_id) {
  static constexpr uint8_t kBlocks[71] = {
      1,  18, 19, 2,  4,  3,  10, 9,  21, 5,  8,  7,  6,  12, 11, 13, 14, 20,
      15, 22, 17, 16, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 35,
      35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 41, 42, 43, 44, 36, 37, 38, 39,
      11, 12, 15, 13, 10, 5,  4,  6,  9,  1,  2,  3,  0,  14, 8,  7,  40};
  return car_id - 1 < 71 ? kBlocks[car_id - 1] : 0;
}

// CarRecord::ResetBytes (sub_820D06C0)
void ResetPartOrder(PartOrder& order) {
  for (int i = 0; i < 11; i++) {
    order.slots[i] = kDefaultPartOrder[i];
  }
}

// CarRecord::SetBytes (sub_821590E0): the part order from the car's signed option bytes.
void SetPartOrder(SceneCarRecord& record, const CarOptions& options) {
  auto option = [&](int i) { return int32_t(int8_t(options.bytes[i])); };
  ResetPartOrder(*At<PartOrder>(AddressOf(record.part_order)));
  record.part_order[0] = option(10) != 0 ? 2 : 0;
  record.part_order[1] = option(1);
  record.part_order[2] = option(5);
  record.part_order[3] = option(2);
  record.part_order[4] = option(3);
  record.part_order[5] = option(4) == 10 ? 12 : option(4);
  record.part_order[6] = option(6);
  record.part_order[7] = option(7);
  record.part_order[9] = option(8);
  record.part_order[10] = option(9);
  record.part_order[8] = options.bytes[6] == 10 ? 12 : 11;
  record.unknown_3676[1] = option(0);
}

// SceneModelRecord::SetChoice (sub_821591C8)
struct InteriorChoice {
  u32_be chosen;
  u32_be index;
  u32_be variant;
};

void SetChoice(InteriorChoice& out, int32_t a, uint32_t b, uint32_t c) {
  if (c == 0) {
    out.chosen = 0;
    return;
  }
  out.index = c - 1;
  out.chosen = 1;
  int32_t step = 0;
  if (a == 1) {
    step = b == 0 ? 1 : b == 1 ? 2 : 0;
  } else if (a == 2) {
    step = b == 1 ? 1 : 0;
  }
  out.variant = uint32_t(a * 3 + step - 3);
}

// SceneModelRecord::SetWheels (sub_82159260): wheel numbers count from 0, -1 the stock
// wheel; rim in inches, width in mm, aspect ratio in percent.
void SetWheels(SceneModelRecord& record, Car& car) {
  game::WheelsRecord& wheels = record.wheels;
  wheels.unknown_16.unknown_0 = car.setup.front_wheel_record.model - 1;
  wheels.unknown_32.unknown_0 = car.setup.rear_wheel_record.model - 1;
  const CarSetupWords& words = *At<CarSetupWords>(AddressOf(&car.setup));
  wheels.unknown_68[0] = uint32_t(words.unknown_48);
  wheels.caliper_texture = uint32_t(words.caliper);
  const game::SpecBlock2& sheet = car.setup.block2;  // Car::GetSpecSheet
  if (sheet.block_132.words_100[1] != 0) {
    wheels.caliper_texture = uint32_t(sheet.block_132.words_100[1]);
  }
  for (int rear = 0; rear < 2; rear++) {
    const Tire& tire = rear ? car.setup.rear_tire : car.setup.front_tire;
    game::Record12& size = rear ? wheels.unknown_56 : wheels.unknown_44;
    size.unknown_0 = base::TruncateToInt32(float(tire.rim_diameter));
    size.unknown_4 = float(tire.width) * 1000.0f;
    size.unknown_8 = float(tire.aspect_ratio) * 100.0f;
  }
}

// A color (a hue, then saturation and value bytes) as the record keeps it.
void SetColor(Vector& to, uint16_t hue, uint8_t saturation, uint8_t value) {
  to.x = float(hue);
  to.y = float(saturation) * kByteToUnit;
  to.z = float(value) * kByteToUnit;
}

// A paint's three colors: its color, its second color, its second shade.
void SetPaintColors(SceneCarRecord& record, const Paint& paint) {
  SetColor(record.unknown_16[0], paint.hue, paint.saturation, paint.unknown_7);
  SetColor(record.unknown_16[1], paint.unknown_8, paint.unknown_10[0], paint.unknown_10[1]);
  SetColor(record.unknown_16[2], paint.shade2_hue, paint.shade2_saturation, paint.shade2_value);
}

// A wheel's three colors.
void SetWheelColors(Vector* to, const SpecWheel& wheel) {
  const WheelColor& a = wheel.colors[0];
  const WheelColor& b = wheel.colors[1];
  SetColor(to[0], a.unknown_0, a.unknown_2[0], a.unknown_2[1]);
  SetColor(to[1], b.unknown_0, b.unknown_2[0], b.unknown_2[1]);
  SetColor(to[2], b.unknown_4, b.unknown_6[0], b.unknown_6[1]);
}

// SceneModelRecord::SetPaint (sub_82158C70): `pick` -1 is the car's own pick, -2 its
// custom color over its first paint. Traffic keeps only the pick.
void SetPaint(SceneModelRecord& record, const Car& car, int32_t pick) {
  static constexpr uint32_t kTraffic = 3;
  static constexpr int32_t kCustom = -2;
  if (pick == -1) {
    pick = int16_t(uint16_t(car.unknown_0));
  }
  SceneCarRecord& paint = record.car;
  const game::SpecPaints& paints = car.setup.paints;
  if (record.kind == kTraffic) {
    paint.unknown_160[0] = uint32_t(pick);
  } else if (pick == kCustom) {
    SetPaintColors(paint, paints.paints[0]);
    // The custom color in both; the second shade by paint type.
    SetColor(paint.unknown_16[0], car.unknown_8, car.unknown_10, car.unknown_11);
    SetColor(paint.unknown_16[1], car.unknown_8, car.unknown_10, car.unknown_11);
    if (car.unknown_6 == Paint::kSolid) {
      paint.unknown_16[2].x = 0.0f;
      paint.unknown_16[2].y = 0.0f;
      paint.unknown_16[2].z = kDarkGray;
    } else if (car.unknown_6 == Paint::kTwoShade) {
      paint.unknown_16[2].x = float(uint16_t(car.unknown_8));
      paint.unknown_16[2].z = 0.8f;
      paint.unknown_16[2].y = float(car.unknown_10) * 0.6f * kByteToUnit;
    }
  } else {
    SetPaintColors(paint, *Element<Paint>(AddressOf(paints.paints), uint32_t(pick)));
  }

  game::WheelsRecord& wheels = record.wheels;
  const SpecWheel& front = car.setup.front_wheel_record;
  const SpecWheel& rear = car.setup.rear_wheel_record;
  wheels.unknown_4[0] = 1;
  SetWheelColors(&paint.unknown_16[3], front);
  SetWheelColors(&paint.unknown_16[6], rear);
  wheels.unknown_16.unknown_8.raw = front.colors[0].unknown_8.raw;
  wheels.unknown_32.unknown_8.raw = rear.colors[0].unknown_8.raw;
  wheels.unknown_16.unknown_4.raw = front.colors[1].unknown_8.raw;
  wheels.unknown_32.unknown_4.raw = rear.colors[1].unknown_8.raw;
}

// --- SceneModelRecord::FromCar -------------------------------------------------


// The record's kinds: the players' cars (flags 0x81, Race::AddRacer), the
// other cars (flag 0x2) and traffic, which keeps none of the car's parts.
constexpr uint32_t kPlayerCar = 2;
constexpr uint32_t kOtherCar = 1;
constexpr uint32_t kTrafficCar = 3;

// FromCar's frame, as memcpy sees it: +80 a scratch area (the parts'
// pointers copied, then the body kit's entry, then the tire grades'
// table), +128 the parts' pointers (Params::GetCarParts), then the body
// kit's part over them (AeroParts::Get82).
struct FromCarFrame {
  uint8_t linkage[80];
  union {
    u32_be parts_copy[9];
    game::BodyKitEntry body_kit_entry;
    u32_be grade_classes[5];
    u32_be scratch[12];
  };
  union {
    u32_be parts[9];
    game::AeroPart36 body_kit;
  };
  uint8_t unknown_164[92];
};
GUEST_SIZE(FromCarFrame, 256);
GUEST_OFFSET(FromCarFrame, parts, 128);
GUEST_OFFSET(FromCarFrame, body_kit, 128);

// A car decal as a record layer. The floats are copied as bits.
void SetLayer(game::RecordLayer& layer, const game::Decal& decal) {
  layer.unknown_0 = decal.image;
  layer.unknown_4 = decal.unknown_28;
  layer.unknown_16.x = decal.unknown_8[0];
  layer.unknown_16.y = decal.unknown_8[1];
  layer.unknown_32 = decal.unknown_8[2];
  layer.unknown_48.x = decal.scale[0];
  layer.unknown_48.y = decal.scale[1];
}

// The car's decals into the record's layers, in the original's order.
void SetDecals(SceneCarRecord& record, const Car& car) {
  for (int i = 0; i < 3; i++) {
    SetLayer(record.layers[i], car.decals_96[2 - i]);
    SetLayer(record.layers[i + 3], car.decals_96[5 - i]);
  }
  struct Run {
    int first_layer;
    int first_decal;
  };
  static constexpr Run kRuns[8] = {{6, 0},   {18, 5},  {12, 10}, {24, 15},
                                   {30, 20}, {36, 25}, {48, 30}, {42, 35}};
  for (const Run& run : kRuns) {
    for (int i = 0; i < 5; i++) {
      SetLayer(record.layers[run.first_layer + i], car.decals_288[run.first_decal + i]);
    }
  }
}

// An interior choice of the car into the record (SetChoice).
void SetChoice(u32_be& out, const game::CarInteriorChoice& choice) {
  SetChoice(*At<InteriorChoice>(AddressOf(&out)), choice.a, choice.b, choice.c);
}

// The player's cockpit and interior. Two choices go in the second set's slots with a
// second light kit or when the spec sheet asks for it.
void SetInterior(Guest& g, SceneModelRecord& record, const Car& car) {
  const CarSetupWords& words = *At<CarSetupWords>(AddressOf(&car.setup));
  // Set c has no addon models: an addon part shows its From (game/part_catalog.h).
  using launcher::parts::Kind;
  const int32_t car_id = int32_t(uint32_t(car.car_id));
  const auto& aero = car.setup.aero_levels;
  int32_t level[11];
  for (int i = 0; i < 11; i++) {
    level[i] = aero[i];
  }
  level[4] = game::part_catalog::ShownLevel(car_id, Kind::kBonnet, level[4]);
  level[6] = game::part_catalog::ShownLevel(car_id, Kind::kMirrors, level[6]);
  level[7] = game::part_catalog::ShownLevel(car_id, Kind::kHeadlights, level[7]);
  level[9] = game::part_catalog::ShownLevel(car_id, Kind::kFenders, level[9]);
  game::CockpitRecord& cockpit = record.cockpit;
  game::InteriorRecord& interior = record.interior;
  game::CockpitRecordReset(*(&cockpit));
  cockpit.unknown_0[0] = uint32_t(int32_t(level[4]));
  cockpit.unknown_0[1] = uint32_t(int32_t(level[4]));
  cockpit.unknown_0[4] = uint32_t(int32_t(level[9]));
  cockpit.unknown_0[3] = uint32_t(int32_t(level[7]));
  cockpit.unknown_0[2] = uint32_t(int32_t(level[6]));
  interior.unknown_100 = int32_t(words.unknown_152[0]);
  interior.unknown_0[24] = words.unknown_152[1];
  interior.unknown_0[23] = words.unknown_152[2];
  record.car.unknown_3676[0] = words.unknown_152[3];

  bool second_set = false;
  const int32_t kits = words.light_kit;
  if (kits <= 0 || kits > 6) {
    interior.unknown_104[1] = 0;
    interior.unknown_104[0] = 0;
  } else if (kits <= 2) {
    interior.unknown_104[1] = 1;
    interior.unknown_104[0] = 0;
  } else {
    second_set = true;
    interior.unknown_104[1] = 1;
    interior.unknown_104[0] = kits == 6 ? 2 : 1;
  }
  if (car.setup.block2.block_132.words_100[0] == 1) {  // Car::GetSpecSheet's +232
    interior.unknown_104[0] = 1;
    second_set = true;
  }
  if (second_set) {
    SetChoice(interior.unknown_0[8], words.choices[3]);
    SetChoice(interior.unknown_0[11], words.choices[4]);
  } else {
    SetChoice(interior.unknown_0[2], words.choices[3]);
    SetChoice(interior.unknown_0[5], words.choices[4]);
  }
  SetChoice(interior.unknown_0[20], words.choices[0]);
  SetChoice(interior.unknown_0[17], words.choices[1]);
  SetChoice(interior.unknown_0[14], words.choices[2]);
  if (words.accessory != 3) {
    interior.accessory = words.accessory;
    interior.unknown_116 = words.unknown_172;
  }
}

// The car's parts into the record. A body kit (aero level 10) overrides the aero levels
// with its entry for the model block; its flags (AeroParts::Get82's +24) pick what stays.
void SetParts(Guest& g, SceneModelRecord& record, const Car& car, FromCarFrame& frame) {
  using launcher::parts::Kind;
  const CarSetupWords& words = *At<CarSetupWords>(AddressOf(&car.setup));
  // The aero levels as the model words read them: an addon part's model place
  // or its From (game/part_catalog.h); the stock levels themselves.
  const int32_t car_id = int32_t(uint32_t(car.car_id));
  int32_t level[11];
  game::part_catalog::PartWords(car_id, uint32_t(int32_t(record.car.unknown_0)), car.setup, level);
  auto& part = record.parts.unknown_0;
  const int32_t stage = game::part_catalog::ShownLevel(car_id, Kind::kEngine, car.setup.engine_stage);
  part[11] = uint32_t(stage);
  record.interior.unknown_0[1] = stage >= 7 ? 2 : stage >= 3 ? 1 : 0;
  part[1] = uint32_t(game::part_catalog::ShownLevel(car_id, Kind::kIntake, int32_t(uint32_t(words.unknown_16))));
  part[12] = words.unknown_20;
  part[7] = uint32_t(int32_t(level[6]));
  part[8] = uint32_t(int32_t(level[7]));
  part[9] = uint32_t(int32_t(level[8]));
  // The body kit table ends after block 17: the cut cars get no kit.
  const int32_t block = int32_t(record.car.unknown_0);
  const int32_t kit = hooks::CutCars_IsCutCarBlock(block) ? 0 : int32_t(level[10]);
  if (kit == 0) {
    part[0] = uint32_t(int32_t(level[0]));
    part[2] = uint32_t(int32_t(level[2]));
    part[3] = uint32_t(int32_t(level[1]));
    part[4] = level[3] == -1 ? 13u : uint32_t(int32_t(level[3]));
    part[5] = uint32_t(int32_t(level[4]));
    record.car.unknown_3676[3] = level[5] == 1 ? 1 : 0;
    part[6] = 0;
    part[10] = uint32_t(int32_t(level[9]));
    return;
  }
  static constexpr uint32_t kKeepsBonnet = 0x1;   // The car's bonnet level and kind.
  static constexpr uint32_t kKeepsSpoiler = 0x2;  // The car's rear spoiler level.
  static constexpr uint32_t kShowsKit = 0x8;      // The kit's level in part 6.
  uint32_t parts[game::CarParams::kPartTables];
  game::GetCarParts(car.car_id, parts);
  for (int i = 0; i < game::CarParams::kPartTables; i++) {
    frame.parts[i] = parts[i];
  }
  renderer::Memcpy(g, AddressOf(frame.parts_copy), AddressOf(frame.parts), 36u);  // memcpy
  for (int i = 0; i < game::CarParams::kPartTables; i++) {
    parts[i] = frame.parts_copy[i];
  }
  game::GetBodyKitPart(g, frame.body_kit, parts, kit);
  uint32_t flags = frame.body_kit.part.unknown_24;
  // An addon kit: its From kit's models with its own flags and door place.
  const std::optional<game::part_catalog::KitWords> addon_kit =
      game::part_catalog::AddonKit(car_id, car.setup, flags);
  if (addon_kit) {
    flags = addon_kit->flags;
  }
  const uint32_t index = uint32_t(int32_t(record.car.unknown_0)) * 2 + uint32_t(kit - 1);
  renderer::Memcpy(g, AddressOf(&frame.body_kit_entry), game::tables::kBodyKits.Address(index),
                   uint32_t(sizeof(game::BodyKitEntry)));  // memcpy
  const game::BodyKitEntry& entry = frame.body_kit_entry;
  if (entry.part_0 != -1) {
    part[0] = uint32_t(int32_t(entry.part_0));
  }
  if (entry.part_2 != -1) {
    part[2] = uint32_t(int32_t(entry.part_2));
  }
  if (entry.part_3 != -1) {
    part[3] = uint32_t(int32_t(entry.part_3));
  }
  if (flags & kKeepsSpoiler) {
    part[4] = level[3] == -1 ? 13u : uint32_t(int32_t(level[3]));
  } else if (entry.part_4 != -1) {
    part[4] = uint32_t(int32_t(entry.part_4));
  }
  if (flags & kKeepsBonnet) {
    part[5] = uint32_t(int32_t(level[4]));
    record.car.unknown_3676[3] = level[5] == 1 ? 1 : 0;
  } else if (entry.part_5 != -1) {
    part[5] = uint32_t(int32_t(entry.part_5));
  }
  part[6] = (flags & kShowsKit) ? uint32_t(kit) : 0u;
  if (addon_kit) {
    part[6] = uint32_t(addon_kit->doors);
  }
  if (entry.part_10 != -1) {
    part[10] = uint32_t(int32_t(entry.part_10));
  }
}

// SceneModelRecord::FromCar (sub_82159880). The tire grade class lookup in the frame's
// five-word table is unchecked, as in the original: grade 5 reads the frame's next word.
void FromCar(Guest& g, SceneModelRecord& record, Car& car, uint32_t pick) {
  guest::StackFrame stack(g.ctx, sizeof(FromCarFrame));
  FromCarFrame& frame = *At<FromCarFrame>(stack.Local(0));
  game::SceneModelRecordReset(*(&record));
  const uint32_t flags = car.unknown_3888;
  const bool is_car = (flags & 0x81) != 0 || (flags & 0x2) != 0;
  record.kind = (flags & 0x81) != 0 ? kPlayerCar : (flags & 0x2) != 0 ? kOtherCar : kTrafficCar;
  record.car.unknown_0 = int32_t(BlockOf(car.car_id));
  SetWheels(record, car);
  SetPaint(record, car, int32_t(pick));
  const CarSetupWords& words = *At<CarSetupWords>(AddressOf(&car.setup));
  if (record.kind == kPlayerCar) {
    SetInterior(g, record, car);
  }
  if (is_car) {
    SetParts(g, record, car, frame);
  }
  record.car.unknown_3676[2] = words.unknown_144;
  if (is_car) {
    SetDecals(record.car, car);
  }
  const int32_t car_class = car.unknown_4;
  record.parts.unknown_56 = car_class == 1 || car_class == 2 || car_class == 4 ? 1 : 0;
  if (is_car) {
    static constexpr uint32_t kGradeClasses[5] = {0, 1, 1, 2, 2};
    for (int i = 0; i < 5; i++) {
      frame.grade_classes[i] = kGradeClasses[i];
    }
    game::Pool4Record& pool4 = record.pool4;
    for (int i = 0; i < 3; i++) {
      pool4.colors[i].unknown_0 = car.slots[i].unknown_0;
      for (int k = 0; k < 3; k++) {
        pool4.colors[i].rgb[k] = car.slots[i].values[k];
      }
    }
    pool4.texture = car.slots[0].unknown_4;
    const uint32_t table = AddressOf(frame.grade_classes);
    record.wheels.unknown_4[2] = *Element<u32_be>(table, car.setup.front_tire_grade);
    record.wheels.unknown_28 = *Element<u32_be>(table, car.setup.rear_tire_grade);
  }
  SetPartOrder(record.car, car.options);
}

// --- The garage stage ----------------------------------------------------------

uint32_t CarScene() { return *At<u32_be>(kCarScene); }

GarageStageHolder* StandHolder() { return At<GarageStageHolder>(*At<u32_be>(*At<u32_be>(kStand))); }

// The stage's scene model (ScenePools::GetB, sub_820C59D8).
SceneModel* StageModel(Guest& g, GarageStageHolder* holder) {
  const uint32_t scene = CarScene();
  return At<SceneModel>((AddressOf(game::CarScenePoolObject(At<game::CarScene>(scene), kStagePool, holder->stage->model_index))));
}

// GarageStage::CopyRecord (sub_8217DB48). Returns Copy's r3.
uint32_t CopyRecord(Guest& g, GarageStageHolder* holder, uint32_t record) {
  SceneModel* model = StageModel(g, holder);
  game::SceneModelRecordCopy(g, model->record, *At<SceneModelRecord>(record));
  return guest::AddressOf(&model->record);
}

// GarageStage::ReapplyRecord (sub_82176E48) and ReapplyRecordNoDecals (sub_82176EB0).
// Returns the last call's r3.
uint32_t ReapplyRecord(Guest& g, GarageStageHolder* holder, bool decals) {
  SceneModel* model = StageModel(g, holder);
  game::SceneModelApplyPaint(g, model);
  game::SceneModelApplyWheelPaint(g, model);
  game::SceneModelApplyRecord(g, model);
  const uint32_t r3 = game::SceneModelApplyLightKit(g, model);
  if (!decals) {
    return r3;
  }
  SceneModelReloadDecals(g, model);
  return g.ctx.r3.u32;  // As the call left it.
}

// GarageStage::FitCar (sub_82176C90): f1 is left as the second sin's, as in the original.
void FitCar(Guest& g, GarageStageHolder* holder, uint32_t car) {
  guest::StackFrame frame(g.ctx, 1968);
  CarData* data = At<CarData>(frame.Local(80));
  game::CarDataConstruct(g, data);
  game::SetUpCarData(g, data, At<Car>(car));   // Vehicle::SetupFromCar
  const game::CarAxle* axles = data->axles;
  GarageStage* stage = holder->stage;
  stage->heights[0] = data->unknown_1736[0];
  stage->heights[1] = data->unknown_1756;
  stage->axle_heights[0] = axles[0].radius;
  stage->axle_heights[1] = axles[1].radius;
  for (int i = 0; i < 2; i++) {
    stage->height_differences[i] = float(stage->axle_heights[i]) - float(stage->heights[i]);
  }
  stage->dimensions[0] = data->unknown_0.y;
  stage->dimensions[1] = data->unknown_0.z;
  stage->dimensions[2] = data->unknown_0.w;
  stage->axle_angles[0] = axles[0].camber_angle;
  stage->axle_angles[1] = axles[1].camber_angle;
  stage->axle_values_212[0] = axles[0].toe;
  stage->axle_values_212[1] = axles[1].toe;
  for (int i = 0; i < 2; i++) {
    g.ctx.f1.f64 = double(float(axles[i].camber_angle) * kDegreesToRadians);
    g.ctx.f1.f64 = game::crt::Sin(g, g.ctx.f1.f64);  // sin
    holder->stage->angle_offsets[i] = float(g.ctx.f1.f64) * float(axles[i].radius);
  }
  for (int i = 0; i < 2; i++) {
    Vector& position = holder->stage->axle_positions[i];
    position.x = axles[i].position.x;
    position.y = axles[i].position.y;
    position.z = axles[i].position.z;
    position.w = 1.0f;
  }
}

// GarageStage::SetCar (sub_8217DC40) and SetCarClass (sub_8217DCB0). SetCarClass takes
// the class flag from `pick` instead of fitting the stage. Returns the re-apply's r3.
uint32_t SetCar(Guest& g, GarageStageHolder* holder, uint32_t car, uint32_t pick) {
  SceneModel* model = StageModel(g, holder);
  FromCar(g, model->record, *At<Car>(car), pick);
  CopyRecord(g, holder, AddressOf(&model->record));
  FitCar(g, holder, car);
  return ReapplyRecord(g, holder, true);
}

uint32_t SetCarClass(Guest& g, GarageStageHolder* holder, uint32_t car, uint32_t pick) {
  SceneModel* model = StageModel(g, holder);
  FromCar(g, model->record, *At<Car>(car), pick);
  const int32_t kind = int32_t(pick);
  model->record.parts.unknown_56 = kind == 1 || kind == 2 || kind == 4 ? 1 : 0;
  CopyRecord(g, holder, AddressOf(&model->record));
  return ReapplyRecord(g, holder, false);
}

// GarageStage::ShowCarById (sub_82180B40) and ShowCarByIdWithClass (sub_82180BE0): the
// car dealer's shown car set on the stage.
void ShowCarById(Guest& g, uint32_t pick, bool with_class) {
  guest::StackFrame frame(g.ctx, 4016);
  StageModel(g, StandHolder());  // Its answer isn't used.
  const CarDealerList* list = At<CarDealerList>(*At<u32_be>(kCarDealer));
  const u32_be* entries = At<u32_be>(list->entries);
  const uint32_t car_id = At<CarDealerEntry>(entries[list->first + list->offset])->car_id;
  Car* car = At<Car>(frame.Local(80));
  game::race_setup::InitCar(g, car);
  game::race_setup::SetModel(g, car, car_id);
  car->unknown_3888 |= 1;
  game::RefreshCar(g, *car);
  GarageStageHolder* holder = StandHolder();
  if (with_class) {
    SetCarClass(g, holder, AddressOf(car), pick);
  } else {
    SetCar(g, holder, AddressOf(car), pick);
  }
}

// GarageStage::ReloadModel (sub_8217D768): from the fourth frame since the last reload,
// once loading is done, a new model replaces the old one. Returns 1 then, else 0.
uint32_t ReloadModel(Guest& g, GarageStageHolder* holder, int32_t block) {
  guest::StackFrame frame(g.ctx, 4400);
  const uint32_t scene = CarScene();
  SceneModel* model = At<SceneModel>((AddressOf(game::CarScenePoolObject(At<game::CarScene>(scene), kStagePool, holder->stage->model_index))));
  u32_be* count = At<u32_be>(kReloadCount);
  model->unknown_4296 = 0;
  *count += 1;
  if (block != -1) {
    holder->stage->next_model_block = block;
  }
  const auto loaded = [&] { return int32_t(game::SceneModelPollLoad(g, model)) != 0; };
  if (!(*count >= 4 && loaded())) {
    debug::FrameStateDiff_UpdateCarScene(g);
  }
  if (*count < 4) {
    return 0;
  }
  *count = 4;
  if (!loaded()) {
    return 0;
  }
  if (holder->stage->has_model != 0) {
    ScenePoolsReleaseB(g, At<game::CarScene>(scene), kStagePool,
                       holder->stage->model_index);  // ScenePools::ReleaseB
    holder->stage->has_model = 0;
  }
  debug::FrameStateDiff_UpdateCarScene(g);
  SceneModelRecord* record = At<SceneModelRecord>(frame.Local(80));
  game::SceneModelRecordInit(*record);
  game::SceneModelRecordReset(*record);
  record->car.unknown_0 = holder->stage->next_model_block;
  holder->stage->model_index = (game::CarScenePoolClaim(At<game::CarScene>(scene), kStagePool));  // ScenePools::ClaimB
  game::ScenePoolsSetUpB(g, At<game::CarScene>(scene), kStagePool, holder->stage->model_index,
                         guest::AddressOf(record));
  model->unknown_4296 = 1;
  *count = 0;
  holder->stage->draw_word = 1;
  holder->stage->has_model = 1;
  holder->stage->next_model_block = -1;
  return 1;
}

// --- The tuning screen's car ---------------------------------------------------

// CarData::FromGarageCar (sub_82177AB0): Race::AddRacer sets the car's flags. r3 and f1
// as the last call leaves them.
void FromGarageCar(Guest& g, uint32_t garage_car, uint32_t data) {
  guest::StackFrame frame(g.ctx, 4016);
  Car* car = At<Car>(frame.Local(80));
  game::race_setup::InitCar(g, car);
  renderer::Memcpy(g, AddressOf(car), garage_car, SavedCar::kCarBytes);  // memcpy
  game::RefreshCar(g, *car);
  game::race_setup::RaceAddRacer(g, car, 0u, 0.0f, 0u);  // Race::AddRacer
  game::SetUpCarData(g, At<game::CarData>(data), car);                       // Car::SetupVehicle
  game::SetUpCarData(g, At<CarData>(data), car); // Vehicle::SetupFromCar
}

// TuningScreen::SetUpCarData (sub_821DD738)
void TuningScreenSetUpCarData(Guest& g, TuningScreen& screen) {
  const SavedCar& car = screen.save->garage.Selected();
  FromGarageCar(g, AddressOf(&car), AddressOf(&screen.car_data));
}

// --- The stand's busy marker -------------------------------------------------

// The garage's UI movie (UiMovies::Find, its key in the caller's frame).
uint32_t GarageMovie(Guest& g, const guest::StackFrame& frame) {
  u32_be* key = At<u32_be>(frame.Local(80));
  *key = kGarageMovie;
  return *At<u32_be>(game::FindPair(At<game::MoviePairs>(kMovieTable), *key));
}

// The marker's named animations.
constexpr uint32_t kMarkerLoop = 85;
constexpr uint32_t kMarkerShow = 86;
constexpr uint32_t kMarkerHide = 87;

void Finish(Guest& g, uint32_t movie, uint32_t animation) {
  game::UiMovieFinishNamed(g, At<game::UiMovie>(movie), int32_t(animation));  // UiMovie::FinishNamed
}

void Play(Guest& g, uint32_t movie, uint32_t animation) {
  game::UiMoviePlayNamed(g, At<game::UiMovie>(movie), int32_t(animation), 0, 0, 0, 0);
}

// GarageScreen::ShowBusyMarker (sub_8219D230): shown, then looped.
void ShowBusyMarker(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t movie = GarageMovie(g, frame);
  Finish(g, movie, kMarkerShow);
  Finish(g, movie, kMarkerHide);
  Play(g, movie, kMarkerShow);
  Play(g, movie, kMarkerLoop);
  game::UiMovieMoveNamedAnimation(At<game::UiMovie>(movie), int32_t(kMarkerLoop), true);  // UiMovie::LoopNamed
}

// GarageScreen::HideBusyMarker (sub_8219D2D0) and sub_8219D350, which also finishes the hide.
void HideBusyMarker(Guest& g, bool finish_hide) {
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t movie = GarageMovie(g, frame);
  Finish(g, movie, kMarkerShow);
  Finish(g, movie, kMarkerHide);
  Finish(g, movie, kMarkerLoop);
  Play(g, movie, kMarkerHide);
  if (finish_hide) {
    Finish(g, movie, kMarkerHide);
  }
}

// --- The rival list screen ---------------------------------------------------

constexpr uint32_t kRivalListPages = 0x826C7EE4;  // [it]: its ScreenPages (writable)
constexpr uint32_t kRivalListScreen = 0x826C7EF0;   // [it] (writable)

// The screen's 21 transitions; each takes the step word and returns nonzero when done.
Guest::Function* const kTransitions[21] = {
    sub_8219EDF8, sub_8219AA48, sub_8219ABF0, sub_8219E028, sub_8219E180, sub_8219AD70,
    sub_8219F658, sub_8219AE18, sub_8219D8C0, sub_8219F370, sub_8219EF58, sub_8219E330,
    sub_8219AF28, sub_8219B038, sub_8219DA40, sub_8219F058, sub_8219F778, sub_8219E3E8,
    sub_8219B0F8, sub_8219DBB0, sub_8219E498};

using game::FinishTransition;

// The rival list screen's update (sub_8219F8A0, through its vtable). The original
// builds its transition table in its frame (+96); a number past 20 would call whatever
// followed it there, so nothing runs then.
void RivalListUpdate(Guest& g) {
  guest::StackFrame frame(g.ctx, 4224);
  u32_be* key = At<u32_be>(frame.Local(80));
  *key = kGarageMovie;
  const uint32_t movie = *At<u32_be>(game::FindPair(At<game::MoviePairs>(kMovieTable), *key));  // UiMovies::Find
  game::ScreenPages& pages = *At<game::ScreenPages>(*At<u32_be>(kRivalListPages));
  const int32_t running = pages.pending;
  if (running == game::kNoPage) {
    if (pages.page != 4) {
      game::UiMovieRun(g, At<game::UiMovie>(movie), 0u);
    }
  } else if (running < 0) {
    FinishTransition(&pages);
  } else if (running < 21) {
    const uint32_t done = g.Call(kTransitions[running], &pages.unknown_24);
    if (int32_t(done) != 0) {
      FinishTransition(At<game::ScreenPages>(*At<u32_be>(kRivalListPages)));
    }
  }

  auto screen = [] { return At<game::RivalListScreen>(*At<u32_be>(kRivalListScreen)); };
  // The shown car's decals, once its model has loaded (--rival_list_decals).
  // The car is set on the stand right after the reload starts the model's
  // load, so SetCar's ReloadDecals finds it still loading and does nothing.
  static bool decals_pending = false;
  if (screen()->shows_car == 0) {
    decals_pending = false;
    if (screen()->busy_shown != 0) {
      HideBusyMarker(g, true);  // sub_8219D350
      screen()->busy_shown = 0;
    }
    return;
  }
  const bool busy = int32_t(game::GarageStageIsBusy(g, StandHolder())) != 0;  // GarageStage::IsBusy
  if (busy && screen()->busy_shown == 0) {
    ShowBusyMarker(g);
    screen()->busy_shown = 1;
  } else if (!busy && screen()->busy_shown != 0) {
    HideBusyMarker(g, false);
    screen()->busy_shown = 0;
  }
  if (screen()->car_shown != 0) {
    subtick::PerFrameLogic_GarageStageStep(g, AddressOf(StandHolder()), 0u,
                                           1u);  // GarageStage::Step
    if (decals_pending) {
      SceneModel* model = StageModel(g, StandHolder());
      if (model->ready != 0) {
        decals_pending = false;
        SceneModelReloadDecals(g, model);  // SceneModel::ReloadDecals
      }
    }
    return;
  }
  decals_pending = false;
  screen()->car_shown = ReloadModel(g, StandHolder(), -1);
  if (screen()->car_shown == 0) {
    return;
  }
  const game::RivalListEntry* entry =
      Element<game::RivalListEntry>(AddressOf(screen()->entries), screen()->selected);
  Car* car = At<Car>(frame.Local(192));
  game::race_setup::InitCar(g, car);
  game::race_setup::FromBuild(g, car, At<game::CarBuild>(entry->build));
  car->unknown_3888 |= 1;
  game::RefreshCar(g, *car);
  SetCar(g, StandHolder(), AddressOf(car), uint32_t(-1));
  game::GarageStageCommand(g, StandHolder(), 54u);  // GarageStage::Command
  decals_pending = SBX_GET(rival_list_decals) && StageModel(g, StandHolder())->ready == 0;
}

}  // namespace

namespace game {

void GarageCarReset(Guest& g, GarageCar* car) { ::ResetGarageCar(g, car); }

void InitGarageCars(Guest& g) {
  for (int i = 0; i < 2; i++) {
    GarageCar* car = Element<GarageCar>(kGarageCars, i);
    ::ResetGarageCar(g, car);
    car->from_garage = 0;
  }
}

uint32_t CarModelBlock(uint32_t car_id) {
  if (int32_t(car_id) >= kStockCarIds) {
    if (IsAddonCar(int32_t(car_id))) {
      return car_id;
    }
    LogRawCarRead("model block", int32_t(car_id));
  }
  return ::BlockOf(car_id);
}

uint32_t ModelBlockCount() {
  uint32_t count = tables::kCarModelNameList.Count();
  for (const TableRefBase* table : {static_cast<const TableRefBase*>(&tables::kPaintRecords),
                                    static_cast<const TableRefBase*>(&tables::kCockpitPoints),
                                    static_cast<const TableRefBase*>(&tables::kPaintVectors),
                                    static_cast<const TableRefBase*>(&tables::kCarTires),
                                    static_cast<const TableRefBase*>(&tables::kCarWheels)}) {
    count = std::min(count, table->Count());
  }
  return count;
}

// Ids below 35 show their own (2 shows 35's), 43 shows 35's, 47 to 56 show 36
// to 45, 71 shows 44; the rest none.
int32_t CarPictureFrame(int32_t car_id) {
  if (const car_registry::AddonCar* car = car_registry::Find(car_id)) {
    return car->picture_frame;
  }
  if (car_id < 35) {
    return car_id == 2 ? 35 : car_id;
  }
  if (car_id == 43) {
    return 35;
  }
  if (uint32_t(car_id - 47) <= 9) {
    return car_id - 11;
  }
  return car_id == 71 ? 44 : -1;
}

void SceneModelRecordFromCar(Guest& g, SceneModelRecord* record, Car* car, uint32_t pick) {
  g.ctx.fpscr.disableFlushMode();
  ::FromCar(g, *record, *car, pick);
}

void GarageStageFitCar(Guest& g, GarageStageHolder* holder, uint32_t car) {
  g.ctx.fpscr.disableFlushMode();
  ::FitCar(g, holder, car);
}

uint32_t GarageStageSetCar(Guest& g, GarageStageHolder* holder, uint32_t car, uint32_t pick) {
  g.ctx.fpscr.disableFlushMode();
  return ::SetCar(g, holder, car, pick);
}

uint32_t GarageStageSetCarClass(Guest& g, GarageStageHolder* holder, uint32_t car,
                                uint32_t pick) {
  return ::SetCarClass(g, holder, car, pick);
}

uint32_t GarageStageReloadModel(Guest& g, GarageStageHolder* holder, int32_t block) {
  return ::ReloadModel(g, holder, block);
}

void GarageStageShowCarById(Guest& g, uint32_t pick) {
  g.ctx.fpscr.disableFlushMode();
  ::ShowCarById(g, pick, false);
}

void GarageStageShowCarByIdWithClass(Guest& g, uint32_t pick) { ::ShowCarById(g, pick, true); }

void CarDataFromGarageCar(Guest& g, uint32_t garage_car, uint32_t data) {
  ::FromGarageCar(g, garage_car, data);
}

void SetUpTuningCarData(Guest& g, TuningScreen* screen) { ::TuningScreenSetUpCarData(g, *screen); }

}  // namespace game

#define SBX_CAR_MAKERS_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();                \
  Guest g(ctx, base);

// GarageCar::Reset: r3 the garage car.
extern "C" GUEST_FUNC(sub_82110370) {
  SBX_CAR_MAKERS_FALLBACK(sub_82110370)
  game::GarageCarReset(g, At<GarageCar>(ctx.r3.u32));
}

// GarageCars::StaticInit
extern "C" GUEST_FUNC(sub_825BF2C8) {
  SBX_CAR_MAKERS_FALLBACK(sub_825BF2C8)
  game::InitGarageCars(g);
}

// --- A scene model record from a car

// CarRecord::ResetBytes: r3 the record's part order. Returns it.
extern "C" GUEST_FUNC(sub_820D06C0) {
  SBX_CAR_MAKERS_FALLBACK(sub_820D06C0)
  ResetPartOrder(*At<PartOrder>(ctx.r3.u32));
}

// CarRecord::SetBytes: r3 the car record, r4 the car's options.
extern "C" GUEST_FUNC(sub_821590E0) {
  SBX_CAR_MAKERS_FALLBACK(sub_821590E0)
  SetPartOrder(*At<SceneCarRecord>(ctx.r3.u32), *At<CarOptions>(ctx.r4.u32));
}

// CarModels::BlockOf: r3 a car id.
extern "C" GUEST_FUNC(sub_82158AD0) {
  SBX_CAR_MAKERS_FALLBACK(sub_82158AD0)
  ctx.r3.u64 = game::CarModelBlock(ctx.r3.u32);
}

// CarModels::BlockOf's case for car id 1, a function of its own.
extern "C" GUEST_FUNC(sub_82158B04) {
  SBX_CAR_MAKERS_FALLBACK(sub_82158B04)
  ctx.r3.u64 = BlockOf(1);
}

// SceneModelRecord::SetChoice: r3 the choice out (left in r3), r4:r5 the
// 12-byte value {a, b, c} in two doublewords (a and b in r4, c the high
// word of r5).
extern "C" GUEST_FUNC(sub_821591C8) {
  SBX_CAR_MAKERS_FALLBACK(sub_821591C8)
  SetChoice(*At<InteriorChoice>(ctx.r3.u32), int32_t(ctx.r4.u64 >> 32), ctx.r4.u32,
            uint32_t(ctx.r5.u64 >> 32));
}

// SceneModelRecord::SetWheels: r3 the record, r4 the car.
extern "C" GUEST_FUNC(sub_82159260) {
  SBX_CAR_MAKERS_FALLBACK(sub_82159260)
  ctx.fpscr.disableFlushMode();
  SetWheels(*At<SceneModelRecord>(ctx.r3.u32), *At<Car>(ctx.r4.u32));
}

// SceneModelRecord::FromCar: r3 the record, r4 the car, r5 the paint pick.
extern "C" GUEST_FUNC(sub_82159880) {
  SBX_CAR_MAKERS_FALLBACK(sub_82159880)
  game::SceneModelRecordFromCar(g, At<SceneModelRecord>(ctx.r3.u32), At<Car>(ctx.r4.u32),
                                ctx.r5.u32);
}

// SceneModelRecord::SetPaint: r3 the record (left in r3), r4 the car, r5
// the paint pick.
extern "C" GUEST_FUNC(sub_82158C70) {
  SBX_CAR_MAKERS_FALLBACK(sub_82158C70)
  ctx.fpscr.disableFlushMode();
  SetPaint(*At<SceneModelRecord>(ctx.r3.u32), *At<Car>(ctx.r4.u32), ctx.r5.s32);
}

// --- The garage stage: r3 the stage's holder

// GarageStage::CopyRecord: r4 the record.
extern "C" GUEST_FUNC(sub_8217DB48) {
  SBX_CAR_MAKERS_FALLBACK(sub_8217DB48)
  ctx.r3.u64 = CopyRecord(g, At<GarageStageHolder>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82176E48) {
  SBX_CAR_MAKERS_FALLBACK(sub_82176E48)
  ctx.r3.u64 = ReapplyRecord(g, At<GarageStageHolder>(ctx.r3.u32), true);
}

extern "C" GUEST_FUNC(sub_82176EB0) {
  SBX_CAR_MAKERS_FALLBACK(sub_82176EB0)
  ctx.r3.u64 = ReapplyRecord(g, At<GarageStageHolder>(ctx.r3.u32), false);
}

// GarageStage::FitCar: r4 the car. r3 and f1 as its calls leave them.
extern "C" GUEST_FUNC(sub_82176C90) {
  SBX_CAR_MAKERS_FALLBACK(sub_82176C90)
  game::GarageStageFitCar(g, At<GarageStageHolder>(ctx.r3.u32), ctx.r4.u32);
}

// GarageStage::SetCar and SetCarClass: r4 the car, r5 the paint pick.
extern "C" GUEST_FUNC(sub_8217DC40) {
  SBX_CAR_MAKERS_FALLBACK(sub_8217DC40)
  ctx.r3.u64 = game::GarageStageSetCar(g, At<GarageStageHolder>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_8217DCB0) {
  SBX_CAR_MAKERS_FALLBACK(sub_8217DCB0)
  ctx.r3.u64 =
      game::GarageStageSetCarClass(g, At<GarageStageHolder>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// GarageStage::ReloadModel: r4 the model block, or -1.
extern "C" GUEST_FUNC(sub_8217D768) {
  SBX_CAR_MAKERS_FALLBACK(sub_8217D768)
  ctx.r3.u64 = game::GarageStageReloadModel(g, At<GarageStageHolder>(ctx.r3.u32), ctx.r4.s32);
}

// GarageStage::ShowCarById and ShowCarByIdWithClass: r3 the paint pick.
// r3 (and f1) as their last call leaves them.
extern "C" GUEST_FUNC(sub_82180B40) {
  SBX_CAR_MAKERS_FALLBACK(sub_82180B40)
  game::GarageStageShowCarById(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_82180BE0) {
  SBX_CAR_MAKERS_FALLBACK(sub_82180BE0)
  game::GarageStageShowCarByIdWithClass(g, ctx.r3.u32);
}

// --- The tuning screen's car

// CarData::FromGarageCar: r3 not read, r4 the garage car, r5 the car data.
extern "C" GUEST_FUNC(sub_82177AB0) {
  SBX_CAR_MAKERS_FALLBACK(sub_82177AB0)
  game::CarDataFromGarageCar(g, ctx.r4.u32, ctx.r5.u32);
}

// TuningScreen::SetUpCarData: r3 the tuning screen.
extern "C" GUEST_FUNC(sub_821DD738) {
  SBX_CAR_MAKERS_FALLBACK(sub_821DD738)
  game::SetUpTuningCarData(g, At<TuningScreen>(ctx.r3.u32));
}

// --- The stand's busy marker (no arguments; r3 as the last call leaves it)

extern "C" GUEST_FUNC(sub_8219D230) {
  SBX_CAR_MAKERS_FALLBACK(sub_8219D230)
  ShowBusyMarker(g);
}

extern "C" GUEST_FUNC(sub_8219D2D0) {
  SBX_CAR_MAKERS_FALLBACK(sub_8219D2D0)
  HideBusyMarker(g, false);
}

extern "C" GUEST_FUNC(sub_8219D350) {
  SBX_CAR_MAKERS_FALLBACK(sub_8219D350)
  HideBusyMarker(g, true);
}

// The rival list screen's update (no arguments).
extern "C" GUEST_FUNC(sub_8219F8A0) {
  SBX_CAR_MAKERS_FALLBACK(sub_8219F8A0)
  ctx.fpscr.disableFlushMode();
  RivalListUpdate(g);
}
