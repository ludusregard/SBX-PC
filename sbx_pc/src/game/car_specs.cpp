// Native car parameter tables: assets 72 to 83, loaded
// once at boot into one block, byte-swapped by the load callbacks and read
// by the getters; and Car::Refresh with Tire::InchUp.

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/archive.h"
#include "game/car_registry.h"
#include "game/car_spec.h"
#include "game/garage_stage.h"
#include "game/memory.h"
#include "game/part_catalog.h"
#include "game/race_setup.h"
#include "game/tuning_data.h"
#include "renderer/buffers.h"

#include <bit>
#include <climits>
#include <cmath>
#include <source_location>


namespace {
using game::ParamsGetWheel;

using game::AeroPart;
using game::AeroPart36;
using game::ArchiveAssetSize;
using game::Car;
using game::CarParams;
using game::CarSetup;
using game::CarSpec;
using game::EngineStage;
using game::Paint;
using game::Record83;
using game::SpecBlock1;
using game::SpecBlock2;
using game::SpecBlock264;
using game::SpecBlock2At132;
using game::SpecBlock2At8;
using game::SpecPaints;
using game::SpecVector;
using game::SpecWheel;
using game::SwapBytes;
using game::Tire;
using game::WheelColor;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kParams = 0x826B2B28;  // Holds the parameter object (writable).

// Load callbacks (Params::On...Loaded), by asset.
constexpr uint32_t kOnCarSpecsLoaded = 0x820CBFE8;  // 72
constexpr uint32_t kOnWheelsLoaded = 0x820CBE48;    // 73
constexpr uint32_t kOnLoaded = 0x820C9B90;          // 74 to 82
constexpr uint32_t kOnTable83Loaded = 0x820CBB30;   // 83

constexpr uint32_t kCarSpecsAsset = 72;
constexpr uint32_t kWheelsAsset = 73;
constexpr uint32_t kFirstPartsAsset = 74;  // To 82, one per parts table.
constexpr uint32_t kAsset83 = 83;

CarParams* Params() { return At<CarParams>(*At<u32_be>(kParams)); }

// A run of words swapped together (CarSpec::Swap3, Swap4, Swap5).
template <int N>
struct SpecWords {
  u32_be words[N];
};

// --- Swaps ---
//
// The originals move each word as a float, which keeps the bits on the 360.
// The recompiled round trip makes a signaling NaN quiet, so with the flag off
// such a word differs from the 360's; swapping bytes here matches the 360.
// The originals leave an address in r3; all callers are here, so these return
// nothing.

// CarSpec::SwapVector (sub_820C94F0)
void SwapVector(SpecVector& v) {
  SwapBytes(v.xyz);
  v.w = 1.0f;
}

// CarSpec::Swap3, Swap4, Swap5 and SwapMatrix
template <int N>
void SwapWords(SpecWords<N>& run) {
  SwapBytes(run.words);
}

// Wheel::SwapColor (sub_820CB2D0).
void SwapColor(WheelColor& color) {
  SwapBytes(color.unknown_0);
  SwapBytes(color.unknown_4);
  SwapBytes(color.unknown_8);
}

// Wheel::Swap (sub_820CB328)
void SwapWheel(SpecWheel& wheel) {
  SwapColor(wheel.colors[0]);
  SwapColor(wheel.colors[1]);
  SwapBytes(wheel.unknown_32);
  SwapBytes(wheel.model);
  SwapBytes(wheel.unknown_44);
}

// Paint::Swap (sub_820CB1F8): also sets the second shade by type; other
// types keep theirs.
void SwapPaints(SpecPaints& paints) {
  for (Paint& paint : paints.paints) {
    SwapBytes(paint.type);
    SwapBytes(paint.hue);
    SwapBytes(paint.unknown_8);
    SwapBytes(paint.shade2_hue);
    SwapBytes(paint.unknown_16);
    if (paint.type == Paint::kSolid) {
      paint.shade2_hue = 0;
      paint.shade2_saturation = 0;
      paint.shade2_value = 25;
    } else if (paint.type == Paint::kTwoShade) {
      paint.shade2_hue = uint16_t(paint.hue);
      paint.shade2_saturation = uint8_t(int32_t(paint.saturation) * 60 / 100);
      paint.shade2_value = 204;
    }
  }
  SwapBytes(paints.unknown_268);
}

// CarSpec::SwapBlock1At264 (sub_820CA098)
void SwapBlock1At264(SpecBlock264& block) {
  SwapBytes(block.words_0);
  SwapBytes(block.words_16);
  SwapBytes(block.words_32);
}

// CarSpec::SwapBlock1 (sub_820CA2A0); +368 is CarSpec::SwapBlock1At368
// (sub_820C9F38).
void SwapBlock1(SpecBlock1& block) {
  for (SpecVector& v : block.vectors) {
    SwapVector(v);
  }
  SwapBytes(block.matrices[0]);  // SwapMatrix
  SwapBytes(block.matrices[1]);
  SwapBytes(block.words_224);  // Swap5
  SwapBytes(block.words_244);
  SwapBlock1At264(block.block_264);
  SwapBytes(block.words_356);  // Swap3
  SwapBytes(block.words_368);
  SwapBytes(block.words_528);
}

// CarSpec::SwapBlock2At8 (sub_820CACC0)
void SwapBlock2At8(SpecBlock2At8& block) {
  SwapBytes(block.words_0);
  for (auto& v : block.zeros) {
    v = 0.0f;
  }
  SwapBytes(block.word_56);
}

// CarSpec::SwapBlock2At132 (sub_820CAE60)
void SwapBlock2At132(SpecBlock2At132& block) {
  SwapBytes(block.words_0);
  for (auto& group : block.groups) {
    SwapBytes(group);  // Swap5
  }
  SwapBytes(block.words_100);
}

// CarSpec::SwapBlock2 (sub_820CBC10): the bytes at +68 and +128 and the
// model name aren't swapped.
void SwapBlock2(SpecBlock2& block) {
  SwapBlock2At8(block.block_8);
  SwapBytes(block.words_72);
  SwapBlock2At132(block.block_132);
  SwapBytes(block.words_300);  // Swap4
}

// EngineStage::Swap (sub_820CA780)
void SwapEngineStage(EngineStage& stage) { SwapBytes(stage.words); }

// Tire::Swap (sub_820CAA48)
void SwapTire(Tire& tire) {
  SwapBytes(tire.unknown_8);
  SwapBytes(tire.radius);
  SwapBytes(tire.width);
  SwapBytes(tire.unknown_52);
  SwapBytes(tire.grip_forward);
  SwapBytes(tire.grip_lateral);
  SwapBytes(tire.unknown_72);
  SwapBytes(tire.rim_diameter);
  SwapBytes(tire.aspect_ratio);
  SwapBytes(tire.rim_width);
}

// CarSpec::Swap (sub_820CBF08)
void SwapCarSpec(CarSpec& spec) {
  SwapBlock1(spec.block1);
  SwapBlock2(spec.block2);
  for (EngineStage& stage : spec.stages) {
    SwapEngineStage(stage);
  }
  for (int i = 0; i < 21; i++) {
    SwapTire(spec.front_tires[i]);
    SwapTire(spec.rear_tires[i]);
  }
  SwapPaints(spec.paints);
  SwapWheel(spec.stock_wheel);
}

// Params::SwapCarSpecs (sub_820CBF90): rereads the count and table each time.
void SwapCarSpecs() {
  for (int32_t i = 0; i < int32_t(Params()->spec_count); i++) {
    SwapCarSpec(*Element<CarSpec>(Params()->specs, uint32_t(i)));
  }
}

// Params::SwapWheels (sub_820CBBB0): skips a record at address 0.
void SwapWheels() {
  for (int32_t i = 0; i < int32_t(Params()->wheel_count); i++) {
    if (SpecWheel* wheel = Element<SpecWheel>(Params()->wheels, uint32_t(i))) {
      SwapWheel(*wheel);
    }
  }
}

// Params::SwapTable83Record (sub_820CB3F8).
void SwapRecord83(Record83& record) { SwapBytes(record.words); }

// AeroPart::Swap (sub_820CB468) and AeroPart::Swap36 (sub_820CB588), on a
// copy.
void SwapAeroPart(AeroPart& part) {
  SwapBytes(part.values);
  SwapBytes(part.scales);
  SwapBytes(part.unknown_24);
}

void SwapAeroPart36(AeroPart36& part) {
  SwapAeroPart(part.part);
  SwapBytes(part.unknown_28);
  SwapBytes(part.unknown_32);
}

// Archive::Load (sub_8209DF80): `callback` gets r6 = `context`. Returns the
// serial.
uint32_t Load(Guest& g, uint32_t id, uint32_t to, uint32_t callback, uint32_t context) {
  return game::ArchiveLoad(g, id, to, callback, context, 0u, 0u);
}

// --- Getters ---

// An addon car's spec is the registry's; a stock id the table's (unchecked,
// as the original: an id past the records is logged).
CarSpec* GetCarSpec(uint32_t id, std::source_location where = std::source_location::current()) {
  if (int32_t(id) >= game::kStockCarIds) {
    if (CarSpec* addon = game::car_registry::AddonSpec(int32_t(id))) {
      return addon;
    }
    game::LogRawCarRead("car specs", int32_t(id), where);
  }
  return Element<CarSpec>(Params()->specs, id);
}


Tire* GetTire(CarSpec* spec, int32_t type, uint32_t grade, bool rear) {
  const uint32_t index = type == 0 ? 0 : uint32_t(type) * 5 + grade - 5;
  return Element<Tire>(AddressOf(rear ? spec->rear_tires : spec->front_tires), index);
}

// --- Aero parts ---

// The 9 words from Params::GetCarParts.
void ReadParts(uint32_t address, uint32_t parts[CarParams::kPartTables]) {
  const u32_be* words = At<u32_be>(address);
  for (int i = 0; i < CarParams::kPartTables; i++) {
    parts[i] = words[i];
  }
}

void Memcpy(Guest& g, void* to, uint32_t from, uint32_t size) {
  renderer::Memcpy(g, AddressOf(to), from, size);
}

// AeroParts::Get74 to Get82: `level` counts from 1; with no level, the
// defaults.
struct AeroGetter {
  int table;
  bool wide;           // AeroPart36 (tables 81 and 82).
  bool positive_only;  // Get77 tests level > 0, the others level != 0.
};
constexpr AeroGetter kGet74{0, false, false}, kGet75{1, false, false}, kGet76{2, false, false},
    kGet77{3, false, true}, kGet78{4, false, false}, kGet79{5, false, false},
    kGet80{6, false, false}, kGet81{7, true, false}, kGet82{8, true, false};

// `out` is an AeroPart36; only the wide getters write its last two words.
void GetAeroPart(Guest& g, const AeroGetter& getter, AeroPart36& out,
                 const uint32_t parts[CarParams::kPartTables], int32_t level) {
  const uint32_t size = getter.wide ? sizeof(AeroPart36) : sizeof(AeroPart);
  const bool use = getter.positive_only ? level > 0 : level != 0;
  if (use) {
    Memcpy(g, &out, parts[getter.table] + size * uint32_t(level) - size, size);
    if (getter.wide) {
      SwapAeroPart36(out);
    } else {
      SwapAeroPart(out.part);
    }
    return;
  }
  for (auto& v : out.part.values) {
    v = 0.0f;
  }
  out.part.scales[0] = 1.0f;
  out.part.scales[1] = 1.0f;
  out.part.unknown_24 = 0;
  if (getter.wide) {
    out.unknown_28 = 0;
    out.unknown_32 = 0;
  }
}

void GetAeroPart(Guest& g, const AeroGetter& getter, AeroPart& out,
                 const uint32_t parts[CarParams::kPartTables], int32_t level) {
  GetAeroPart(g, getter, *At<AeroPart36>(AddressOf(&out)), parts, level);
}

// --- Car::Refresh ---

// Fused multiply-add as the generated code does it: double, rounded once.
float Fma(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }

// Meters, from the rim in inches and the width in meters.
float RadiusOf(float rim_diameter, float width, float aspect_ratio) {
  return Fma(width * aspect_ratio, 2000.0f, rim_diameter * 25.4f) * 0.0005f;
}

float GripFactor(float radius, float width) {
  return Fma(std::sqrt(radius * width), 3.67f, 1.0f);
}

// Tire::InchUp (sub_820C44C8): the tire on rims `inches` bigger; the aspect
// ratio keeps the radius. Single-precision steps in the original's order.
void InchUp(Tire& tire, int32_t inches) {
  if (inches == 0) {
    return;
  }
  const float width = tire.width;
  const float rim = tire.rim_diameter;
  const float radius = tire.radius;
  const float grip = tire.grip_forward;
  const float old_radius = RadiusOf(rim, width, float(tire.aspect_ratio));

  const float new_rim = float(inches) + rim;
  tire.rim_diameter = new_rim;
  // TuningConstants' width_per_inch: 0.05 in the stock row.
  const float new_width = Fma(float(inches), float(game::tuning_data::Constants().width_per_inch), 1.0f) * width;
  const float old_factor = GripFactor(old_radius, width);
  const int32_t width_mm = base::TruncateToInt32(new_width * 1000.0f);
  const float sidewalls = Fma(radius, 2.0f, -(new_rim * 0.0254f));
  const float grip_per_factor = grip / (old_factor * 0.5f * 1.05f);

  const float rounded_width = float(width_mm / 5 * 5) * 0.001f;
  tire.width = rounded_width;
  tire.aspect_ratio = sidewalls * 0.5f / rounded_width;

  double rim_width = std::fma(double(Fma(rounded_width, 1000.0f, -135.0f) * 0.1f), 0.5, 3.5);
  if (!(rounded_width < 0.175f)) {
    rim_width -= 0.5;
  }
  const int32_t half_inches = base::TruncateToInt32(float(rim_width) * 2.0f);
  tire.rim_width = float(int32_t(uint32_t(half_inches) * 5) / 10);

  const float new_radius = RadiusOf(new_rim, rounded_width, float(tire.aspect_ratio));
  const float grip_new = GripFactor(new_radius, rounded_width) * 0.5f * grip_per_factor * 1.05f;
  tire.grip_forward = grip_new;
  tire.grip_lateral = grip_new;
}

// Car::CopySpec (sub_820C4698)
void CopySpec(Guest& g, CarSetup& car, CarSpec* spec) {
  car.front_width_change = 0.0f;
  car.rear_width_change = 0.0f;
  Memcpy(g, &car.block1, AddressOf(&spec->block1), sizeof(SpecBlock1));
  Memcpy(g, &car.block2, AddressOf(&spec->block2), sizeof(SpecBlock2));
  Memcpy(g, &car.engine,
         AddressOf(spec->stages) + uint32_t(sizeof(EngineStage)) * uint32_t(car.engine_stage),
         sizeof(EngineStage));
  Memcpy(g, &car.paints, AddressOf(&spec->paints), sizeof(SpecPaints));
  Memcpy(g, &car.front_tire,
         AddressOf(GetTire(spec, car.front_tire_type, car.front_tire_grade, false)), sizeof(Tire));
  Memcpy(g, &car.rear_tire,
         AddressOf(GetTire(spec, car.rear_tire_type, car.rear_tire_grade, true)), sizeof(Tire));
  const float front = car.front_tire.width;
  const float rear = car.rear_tire.width;
  InchUp(car.front_tire, car.front_inch_up);
  InchUp(car.rear_tire, car.rear_inch_up);
  car.front_width_change = car.front_tire.width - front;
  car.rear_width_change = car.rear_tire.width - rear;
}

// Car::CopyAeroParts (sub_820C4378): the rear spoiler's -1 reads as 0; the
// bonnet is table 78, or 79 by aero level 5. The original builds each part in
// its frame and copies it; the result is the same.
void CopyAeroParts(Guest& g, CarSetup& car, const uint32_t parts[CarParams::kPartTables]) {
  const auto& level = car.aero_levels;
  const int32_t level_77 = level[3] == -1 ? 0 : int32_t(level[3]);
  GetAeroPart(g, kGet74, car.aero_parts[0], parts, level[0]);
  GetAeroPart(g, kGet75, car.aero_parts[1], parts, level[1]);
  GetAeroPart(g, kGet76, car.aero_parts[2], parts, level[2]);
  GetAeroPart(g, kGet77, car.aero_parts[3], parts, level_77);
  GetAeroPart(g, kGet80, car.aero_parts[5], parts, level[6]);
  GetAeroPart(g, kGet81, car.body_kits[0], parts, level[9]);
  GetAeroPart(g, kGet82, car.body_kits[1], parts, level[10]);
  GetAeroPart(g, level[5] == 0 ? kGet78 : kGet79, car.aero_parts[4], parts, level[4]);
}

// 0 is the spec's stock wheel; an addon wheel reads its From wheel's record
// (game/part_catalog.h gives it its own model after).
uint32_t WheelOf(int32_t n, CarSpec* spec) {
  if (const std::optional<int32_t> from = game::part_catalog::WheelFrom(n)) {
    n = *from;
  }
  return n == 0 ? AddressOf(&spec->stock_wheel) : AddressOf(ParamsGetWheel(n));
}

}  // namespace

// --- Set-up and loads (once, at boot) ---

// Params::Init: two passes over the twelve assets; the first sizes the block,
// the second sets each table's address. A total of 0 loops forever, as in
// the original.
void game::InitCarParams(Guest& g) {
  const uint32_t object = memory::OperatorNew(g, uint32_t(sizeof(CarParams)));  // operator new
  *At<u32_be>(kParams) = object;
  At<CarParams>(object)->block = 0;
  Params()->spec_count = 0;
  Params()->spec_count = 0;
  Params()->wheel_count = 0;
  for (auto& first : Params()->first_wheel_of_model) {
    first = uint32_t(-1);
  }
  Params()->loads_pending = 0;
  if (Params()->block != 0) {
    return;
  }
  // 0 while there's no block.
  auto after = [](uint32_t at, uint32_t size) { return at != 0 ? Params()->block + size : 0; };
  uint32_t total = 0;
  for (;;) {
    if (total != 0) {
      Params()->block = memory::OperatorNewArray(g, total);  // operator new[]
    }
    uint32_t table = Params()->block;
    Params()->loads_pending = 0;
    Params()->loads_pending += 1;
    Params()->specs = table;
    uint32_t size = ArchiveAssetSize(kCarSpecsAsset);
    table = after(table, size);

    Params()->loads_pending += 1;
    Params()->wheels = table;
    size += ArchiveAssetSize(kWheelsAsset);
    table = after(table, size);

    for (uint32_t k = 0; k < CarParams::kPartTables; k++) {
      Params()->loads_pending += 1;
      Params()->parts[k] = table;
      size += ArchiveAssetSize(kFirstPartsAsset + k);
      table = after(table, size);
    }

    Params()->loads_pending += 1;
    Params()->table_83 = table;
    total = ArchiveAssetSize(kAsset83) + size;
    if (Params()->block != 0) {
      return;
    }
  }
}

// Params::Load
void game::LoadCarParams(Guest& g) {
  Load(g, kCarSpecsAsset, Params()->specs, kOnCarSpecsLoaded, AddressOf(Params()));
  Load(g, kWheelsAsset, Params()->wheels, kOnWheelsLoaded, AddressOf(Params()));
  for (uint32_t k = 0; k < CarParams::kPartTables; k++) {
    Load(g, kFirstPartsAsset + k, Params()->parts[k], kOnLoaded, AddressOf(Params()));
  }
  Load(g, kAsset83, Params()->table_83, kOnTable83Loaded, AddressOf(Params()));
}

// Params::Free
void game::FreeCarParams(Guest& g) {
  memory::OperatorDeleteArray(g, Params()->block);  // operator delete[]
  memory::OperatorDelete(g, Params());              // operator delete
  *At<u32_be>(kParams) = 0;
}

// Params::GetCarParts
void game::GetCarParts(uint32_t car, uint32_t parts[CarParams::kPartTables]) {
  static constexpr uint32_t kRecordBytes[CarParams::kPartTables] = {280, 280, 280, 280, 168,
                                                                    168, 84,  108, 72};
  CarParams* params = Params();
  // An addon car's: its base car's records (or the car its CAR.xml names).
  if (int32_t(car) >= game::kStockCarIds) {
    if (const game::car_registry::AddonCar* addon = game::car_registry::Find(int32_t(car))) {
      car = uint32_t(addon->aero_id);
    } else {
      game::LogRawCarRead("aero parts", int32_t(car));
    }
  }
  for (int i = 0; i < CarParams::kPartTables; i++) {
    parts[i] = params->parts[i] + kRecordBytes[i] * car;
  }
}

void game::GetBodyKitPart(Guest& g, AeroPart36& out, const uint32_t parts[CarParams::kPartTables],
                          int32_t level) {
  g.ctx.fpscr.disableFlushMode();  // As the original's float loads leave it.
  GetAeroPart(g, kGet82, out, parts, level);
}

u32_be* game::GetCarPartsInto(u32_be* out, uint32_t car) {
  uint32_t parts[CarParams::kPartTables];
  GetCarParts(car, parts);
  for (int i = 0; i < CarParams::kPartTables; i++) {
    out[i] = parts[i];
  }
  return out;
}

AeroPart36* game::GetAeroPartOf(Guest& g, uint32_t table, AeroPart36* out, const u32_be* parts,
                                int32_t level) {
  static constexpr const AeroGetter* kGetters[] = {&kGet74, &kGet75, &kGet76, &kGet77, &kGet78,
                                                   &kGet79, &kGet80, &kGet81, &kGet82};
  uint32_t words[CarParams::kPartTables];
  ReadParts(AddressOf(parts), words);
  g.ctx.fpscr.disableFlushMode();
  GetAeroPart(g, *kGetters[table - 74], *out, words, level);
  return out;
}

uint32_t game::CountBodyKits(Guest& g, const u32_be* parts) {
  g.ctx.fpscr.disableFlushMode();
  const AeroPart36* kits = At<AeroPart36>(parts[kGet82.table]);
  uint32_t count = 0;
  for (int i = 0; i < 2; i++) {
    const uint32_t raw = kits[i].part.values[0].raw;  // Little-endian in the table.
    if (std::bit_cast<float>(raw) != 0.0f) {
      count++;
    }
  }
  return count;
}

// Car::Refresh: uses car 0's parts when the spec has none of its own.
void game::RefreshCar(Guest& g, Car& car) {
  g.ctx.fpscr.disableFlushMode();  // As the original's float loads leave it.
  CarSetup& setup = car.setup;
  CarSpec* spec = GetCarSpec(car.car_id);
  CopySpec(g, setup, spec);
  uint32_t parts[CarParams::kPartTables];
  GetCarParts(spec->block2.uses_car0_parts != 0 ? 0 : uint32_t(car.car_id), parts);
  CopyAeroParts(g, setup, parts);
  Memcpy(g, &setup.front_wheel_record, WheelOf(setup.front_wheel, spec), sizeof(SpecWheel));
  Memcpy(g, &setup.rear_wheel_record, WheelOf(setup.rear_wheel, spec), sizeof(SpecWheel));
  // Addon parts' and changed stock parts' records (nothing for the stock game).
  game::part_catalog::AfterRefresh(g, car);
}

bool game::CarParamsLoaded() { return Params() != nullptr; }

uint32_t game::FirstWheelOfModel(int32_t model) {
  if (model < 1) {
    return 0;
  }
  const u32_be* first = Element<u32_be>(AddressOf(Params()->first_wheel_of_model), uint32_t(model));
  return uint32_t(*first + 1);
}

CarSpec* game::CarSpecOf(uint32_t id) { return GetCarSpec(id); }

#define SBX_CAR_SPECS_FALLBACK(name)     \
  GUEST_FUNC_PROLOGUE();                 \
  Guest g(ctx, base);

// --- Set-up and loads (from BootData::Load) ---

namespace game {

// n counts from 1.
SpecWheel* ParamsGetWheel(int32_t n) {
  if (n < 1) {
    return nullptr;
  }
  return Element<SpecWheel>(Params()->wheels, uint32_t(n) - 1);
}

}  // namespace game

extern "C" GUEST_FUNC(sub_820C9700) {
  SBX_CAR_SPECS_FALLBACK(sub_820C9700)
  game::InitCarParams(g);
}

extern "C" GUEST_FUNC(sub_820CC048) {
  SBX_CAR_SPECS_FALLBACK(sub_820CC048)
  game::LoadCarParams(g);
}

extern "C" GUEST_FUNC(sub_820C9B30) {
  SBX_CAR_SPECS_FALLBACK(sub_820C9B30)
  game::FreeCarParams(g);
}

// --- Load callbacks: r6 = the parameter object. Flush-to-zero is turned
// off, as the originals' float loads leave it.

// Table 72
extern "C" GUEST_FUNC(sub_820CBFE8) {
  SBX_CAR_SPECS_FALLBACK(sub_820CBFE8)
  CarParams* object = At<CarParams>(ctx.r6.u32);
  ctx.fpscr.disableFlushMode();
  object->spec_count = ArchiveAssetSize(kCarSpecsAsset) / uint32_t(sizeof(CarSpec));
  SwapCarSpecs();
  // Ids past 71 are the registry's: its addon specs are made from the stock ones.
  object->spec_count = game::car_registry::StockSpecCount(object->spec_count);
  game::car_registry::BuildSpecs(object->spec_count);
  object->loads_pending -= 1;
}

// Table 73: models count from 1 once loaded.
extern "C" GUEST_FUNC(sub_820CBE48) {
  SBX_CAR_SPECS_FALLBACK(sub_820CBE48)
  CarParams* object = At<CarParams>(ctx.r6.u32);
  ctx.fpscr.disableFlushMode();
  object->wheel_count = ArchiveAssetSize(kWheelsAsset) / uint32_t(sizeof(SpecWheel));
  SwapWheels();
  int32_t model = 1;
  object->first_wheel_of_model[1] = 0;
  for (int32_t i = 0; i < int32_t(object->wheel_count); i++) {
    SpecWheel* wheel = Element<SpecWheel>(object->wheels, uint32_t(i));
    wheel->model += 1;
    if (wheel->model != model) {
      model = wheel->model;
      *Element<u32_be>(AddressOf(object->first_wheel_of_model), uint32_t(model)) = uint32_t(i);
    }
  }
  object->model_count = uint32_t(model + 1);
  object->loads_pending -= 1;
}

// Tables 74 to 82: their getters swap a copy.
extern "C" GUEST_FUNC(sub_820C9B90) {
  SBX_CAR_SPECS_FALLBACK(sub_820C9B90)
  At<CarParams>(ctx.r6.u32)->loads_pending -= 1;
}

// Table 83
extern "C" GUEST_FUNC(sub_820CBB30) {
  SBX_CAR_SPECS_FALLBACK(sub_820CBB30)
  CarParams* object = At<CarParams>(ctx.r6.u32);
  ctx.fpscr.disableFlushMode();
  const uint32_t count = ArchiveAssetSize(kAsset83) / uint32_t(sizeof(Record83));
  for (uint32_t i = 0; int32_t(count) > 0 && i < count; i++) {
    SwapRecord83(*Element<Record83>(object->table_83, i));
  }
  object->loads_pending -= 1;
}

// --- Swaps: r3 the record. Some callers keep r4 or r7 across the call,
// which these don't touch.

#define SBX_CAR_SPECS_SWAP(name, Type, swap)  \
  extern "C" GUEST_FUNC(name) {               \
    SBX_CAR_SPECS_FALLBACK(name)              \
    ctx.fpscr.disableFlushMode();             \
    swap(*At<Type>(ctx.r3.u32));              \
  }

SBX_CAR_SPECS_SWAP(sub_820C94F0, SpecVector, SwapVector)
SBX_CAR_SPECS_SWAP(sub_820C9CB0, SpecWords<16>, SwapWords)  // SwapMatrix
SBX_CAR_SPECS_SWAP(sub_820CAD90, SpecWords<5>, SwapWords)   // Swap5
SBX_CAR_SPECS_SWAP(sub_820CA220, SpecWords<3>, SwapWords)   // Swap3
SBX_CAR_SPECS_SWAP(sub_820CB150, SpecWords<4>, SwapWords)   // Swap4
SBX_CAR_SPECS_SWAP(sub_820C9F38, SpecWords<40>, SwapWords)  // SwapBlock1At368
SBX_CAR_SPECS_SWAP(sub_820CA098, SpecBlock264, SwapBlock1At264)
SBX_CAR_SPECS_SWAP(sub_820CA2A0, SpecBlock1, SwapBlock1)
SBX_CAR_SPECS_SWAP(sub_820CACC0, SpecBlock2At8, SwapBlock2At8)
SBX_CAR_SPECS_SWAP(sub_820CAE60, SpecBlock2At132, SwapBlock2At132)
SBX_CAR_SPECS_SWAP(sub_820CBC10, SpecBlock2, SwapBlock2)
SBX_CAR_SPECS_SWAP(sub_820CA780, EngineStage, SwapEngineStage)
SBX_CAR_SPECS_SWAP(sub_820CAA48, Tire, SwapTire)
SBX_CAR_SPECS_SWAP(sub_820CB1F8, SpecPaints, SwapPaints)
SBX_CAR_SPECS_SWAP(sub_820CB328, SpecWheel, SwapWheel)
SBX_CAR_SPECS_SWAP(sub_820CB2D0, WheelColor, SwapColor)
SBX_CAR_SPECS_SWAP(sub_820CB3F8, Record83, SwapRecord83)
SBX_CAR_SPECS_SWAP(sub_820CB468, AeroPart, SwapAeroPart)
SBX_CAR_SPECS_SWAP(sub_820CB588, AeroPart36, SwapAeroPart36)
SBX_CAR_SPECS_SWAP(sub_820CBF08, CarSpec, SwapCarSpec)

#undef SBX_CAR_SPECS_SWAP

// Params::SwapCarSpecs and Params::SwapWheels
extern "C" GUEST_FUNC(sub_820CBF90) {
  SBX_CAR_SPECS_FALLBACK(sub_820CBF90)
  ctx.fpscr.disableFlushMode();
  SwapCarSpecs();
}

extern "C" GUEST_FUNC(sub_820CBBB0) {
  SBX_CAR_SPECS_FALLBACK(sub_820CBBB0)
  ctx.fpscr.disableFlushMode();
  SwapWheels();
}

// --- Getters

// Params::GetCarSpec: r3 the car id.
extern "C" GUEST_FUNC(sub_820C9C38) {
  SBX_CAR_SPECS_FALLBACK(sub_820C9C38)
  ctx.r3.u64 = AddressOf(game::CarSpecOf(ctx.r3.u32));
}

// Params::GetWheel: 0 below 1.
extern "C" GUEST_FUNC(sub_820C9C50) {
  SBX_CAR_SPECS_FALLBACK(sub_820C9C50)
  ctx.r3.u64 = AddressOf(ParamsGetWheel(ctx.r3.s32));
}

// Params::FirstWheelOfModel
extern "C" GUEST_FUNC(sub_820C9C80) {
  SBX_CAR_SPECS_FALLBACK(sub_820C9C80)
  ctx.r3.u64 = game::FirstWheelOfModel(ctx.r3.s32);
}

// Params::Exists
extern "C" GUEST_FUNC(sub_820C9B78) {
  SBX_CAR_SPECS_FALLBACK(sub_820C9B78)
  ctx.r3.u64 = game::CarParamsLoaded() ? 1 : 0;
}

// CarSpec::GetTire: r3 spec, r4 type, r5 grade, r6 rear. The spec isn't
// read.
extern "C" GUEST_FUNC(sub_820C96C8) {
  SBX_CAR_SPECS_FALLBACK(sub_820C96C8)
  const uint32_t spec = ctx.r3.u32;
  const int32_t type = ctx.r4.s32;
  const uint32_t index = type == 0 ? 0 : uint32_t(type) * 5 + ctx.r5.u32 - 5;
  const uint32_t tires = ctx.r6.s32 == 0 ? offsetof(CarSpec, front_tires) : offsetof(CarSpec, rear_tires);
  ctx.r3.u64 = uint32_t(index * sizeof(Tire) + spec + tires);
}

// Params::GetCarParts: r3 the 9 words out, left in r3 for the callers; r4
// the car id.
extern "C" GUEST_FUNC(sub_820C9BA0) {
  SBX_CAR_SPECS_FALLBACK(sub_820C9BA0)
  game::GetCarPartsInto(At<u32_be>(ctx.r3.u32), ctx.r4.u32);
}

// Aero part getters: r3 out (returned), r4 the 9 part pointers, r5 level.
#define SBX_AERO_GETTER(name, getter)                                                  \
  extern "C" GUEST_FUNC(name) {                                                        \
    SBX_CAR_SPECS_FALLBACK(name)                                                       \
    ctx.r3.u64 = AddressOf(game::GetAeroPartOf(g, 74 + getter.table,                   \
                                               At<AeroPart36>(ctx.r3.u32),             \
                                               At<u32_be>(ctx.r4.u32), ctx.r5.s32));   \
  }

SBX_AERO_GETTER(sub_820CB5E8, kGet74)
SBX_AERO_GETTER(sub_820CB670, kGet75)
SBX_AERO_GETTER(sub_820CB6F8, kGet76)
SBX_AERO_GETTER(sub_820CB780, kGet77)
SBX_AERO_GETTER(sub_820CB808, kGet78)
SBX_AERO_GETTER(sub_820CB890, kGet79)
SBX_AERO_GETTER(sub_820CB918, kGet80)
SBX_AERO_GETTER(sub_820CB9A0, kGet81)
SBX_AERO_GETTER(sub_820CBA30, kGet82)

#undef SBX_AERO_GETTER

// sub_820CBAC0: counts the body kits (table 82's first two records) whose
// first float isn't 0.0. The original swaps a copy; only that float is read.
extern "C" GUEST_FUNC(sub_820CBAC0) {
  SBX_CAR_SPECS_FALLBACK(sub_820CBAC0)
  ctx.r3.u64 = game::CountBodyKits(g, At<u32_be>(ctx.r3.u32));
}

// --- Car::Refresh

// Tire::InchUp: r4 the inches.
extern "C" GUEST_FUNC(sub_820C44C8) {
  SBX_CAR_SPECS_FALLBACK(sub_820C44C8)
  ctx.fpscr.disableFlushMode();
  InchUp(*At<Tire>(ctx.r3.u32), ctx.r4.s32);
}

// Car::CopySpec: r4 the spec.
extern "C" GUEST_FUNC(sub_820C4698) {
  SBX_CAR_SPECS_FALLBACK(sub_820C4698)
  ctx.fpscr.disableFlushMode();
  CopySpec(g, At<Car>(ctx.r3.u32)->setup, At<CarSpec>(ctx.r4.u32));
}

// Car::CopyAeroParts: r4 the parts from Params::GetCarParts.
extern "C" GUEST_FUNC(sub_820C4378) {
  SBX_CAR_SPECS_FALLBACK(sub_820C4378)
  ctx.fpscr.disableFlushMode();
  uint32_t parts[CarParams::kPartTables];
  ReadParts(ctx.r4.u32, parts);
  CopyAeroParts(g, At<Car>(ctx.r3.u32)->setup, parts);
}

// Car::Refresh
extern "C" GUEST_FUNC(sub_820C47A8) {
  SBX_CAR_SPECS_FALLBACK(sub_820C47A8)
  game::RefreshCar(g, *At<Car>(ctx.r3.u32));
}
