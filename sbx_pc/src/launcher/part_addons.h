// Addon parts and the stock parts' effects: what a mod package's parts are and
// the rules for their levels, plain data with no guest memory, shared by the
// engine (game/part_catalog.h), the launcher's mod checks and the tests.
// docs/parts.md has the research and the design; docs/modding.md, "Adding
// parts", the modder's side.
//
// A part is a level of a kind in the car's set-up (CarSetup). Packages name
// parts by key; the loader gives each a level past its kind's stock room (the
// larger of its records and its owned bits), so a level tells by itself
// whether it's stock or an addon part, and no stock bit ever aliases an addon
// part. Nothing persisted or sent relies on an addon level: the stock save
// gets level 0 (the stock part) and the sidecar save the key.
//
// MOD.xml names a parts file per car (a stock car's label or an addon car's
// key):
//
//   <Parts Car="Z33" Path="CARS/Z33/PARTS.xml"/>
//
// PARTS.xml:
//
//   <Parts>
//     <Part Key="RS_BRAKES" Kind="brakes" Gameplay="true" From="6" Price="0.5" Value="0.4">
//       <Effect strength="1.8" heat="+20"/>     the kind's effect row: From's, these fields changed
//     </Part>
//     <Part Key="STAGE_X" Kind="engine" Gameplay="true" From="9" Price="flat:90000">
//       <Effect stage_factor="1.5"/>
//       <Stage rev_limit="8400" torque="x1.08"/>  the engine stage record (From's), fields changed
//       <Point Rpm="5600" Power="+30"/>          a data point: +30 PS at 5,600 rpm on the curve
//     </Part>
//     <Part Key="VOLTEX_FB" Kind="front_bumper" Gameplay="true" From="2">
//       <Aero front_lift="-0.2" drag="x0.98"/>   the aero record (From's), fields changed
//       <Model Set="A" Path="MODELS/fb_a.bin"/>  its model in set a (garage) and b (race)
//       <Model Set="B" Path="MODELS/fb_b.bin"/>
//     </Part>
//     <Part Key="CARBON_LIP" Kind="front_bumper" Gameplay="false">   cosmetic: plays as From
//       <Model Set="A" Path="..."/>
//     </Part>
//     <Part Key="WIDE_KIT" Kind="body_kit" Gameplay="true" From="1" Doors="1"> doors and mirrors
//       <Aero .../>                                                    as stock kit 1's
//     </Part>
//     <Stock Kind="brakes" Level="3"><Effect strength="1.3"/></Stock>  this car's stock part changed
//     <Stock Kind="front_bumper" Level="4" Hidden="true"/>             taken off the shop's list
//   </Parts>
//
// The effect tables the stock levels use, the same for every car, are SBX's
// own tables (engine tables, launcher/engine_tables.h: PartEngine, PartIntake
// ... PartWeight; rows level x 2 + engine, 0 NA, 1 turbo; the kind's effect
// fields, then a data point: point_rpm, point_power, point_width). Their stock
// values are the native code's; a package patches them like any table
// (TABLES/<Table>.xml), and they're in the gameplay fingerprint.
//
// Values: "1.8" sets a field, "+0.1" or "-0.1" adds, "x1.05" multiplies. A
// data point adds Power (PS) or Torque (kgf m) at an rpm to the engine's
// curve, spread over Width rpm on each side (default 800), the curve's peak
// kept at 1.0 (the stage's torque grows instead).
//
// Gameplay="true" or "false" is required on every part: gameplay parts are in
// the part's content hash, block an online peer who lacks them and keep the
// run off the leaderboards; a cosmetic part plays as its From level (default
// 0). Prices: a share of the car's value ("0.5") or a flat amount
// ("flat:90000"); default the From level's. Addon parts are owned-to-buy from
// the start (no unlock).

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace launcher::parts {

// Stable numbers: the sidecar save and online messages carry them.
enum class Kind : uint8_t {
  kEngine,
  kIntake,
  kExhaust,
  kNitrous,
  kTransmission,
  kDrivetrain,
  kSuspension,
  kBrakes,
  kWeight,
  kFrontBumper,
  kSideSkirts,
  kRearBumper,
  kRearSpoiler,
  kBonnet,
  kMirrors,
  kHeadlights,
  kTailLights,
  kFenders,
  kBodyKit,
  kFrontWheel,  // the wheels: every car's (WHEELS.xml), numbered past the stock 0-178
  kRearWheel,   // the same numbers; a wheel part is filed under kFrontWheel
  kCount,
};
inline constexpr size_t kKinds = size_t(Kind::kCount);

inline constexpr int kMaxEffectFields = 4;

struct KindInfo {
  const char* name;
  uint32_t setup_offset;  // its level's word in CarSetup (car +1644)
  int32_t first_addon;    // the stock room: addon levels start here
  int32_t menu;           // the shop's stock choices (levels 0 to menu - 1)
  int32_t aero;           // its aero record: CarSetup::aero_parts index, 6 body_kits[0], 7 body_kits[1]; -1 none
  int32_t word;           // its parts record word (SetParts); -1 none
  int32_t run;            // model places in the word's run
  int32_t set_a, set_b;   // the run's first place in the block's set a and b files; -1 none
  std::array<const char*, kMaxEffectFields> effects;  // its effect row's fields (nullptr past them)
};
const KindInfo& Info(Kind kind);
// By name ("front_bumper"); false for none.
bool KindByName(std::string_view name, Kind& kind);
bool IsAero(Kind kind);
// Kinds with an effect row (the performance parts).
bool HasEffects(Kind kind);
// The kind's effect fields (0 for the aero kinds).
constexpr uint32_t EffectFieldCount(Kind kind) {
  switch (kind) {
    case Kind::kIntake:
    case Kind::kTransmission: return 2;
    case Kind::kDrivetrain: return 4;
    case Kind::kEngine:
    case Kind::kExhaust:
    case Kind::kNitrous:
    case Kind::kSuspension:
    case Kind::kBrakes:
    case Kind::kWeight: return 3;
    default: return 0;
  }
}
// The kind's shared effect table (an engine table in TABLES.xml), or null.
const char* EffectTable(Kind kind);
// The field's index in the kind's row, or -1.
int EffectField(Kind kind, std::string_view field);

// --- The effect rows ---

// A kind's row at a level, the fields in KindInfo::effects order.
using EffectRow = std::array<float, kMaxEffectFields>;

// The stock row (the native code's tables, vehicle_setup.cpp and vehicle.cpp)
// of `kind` at a stock `level` (0 to menu - 1) for a turbo or NA engine.
EffectRow StockEffect(Kind kind, int32_t level, bool turbo);

// A field change: set, add or multiply.
struct Change {
  enum class Op : uint8_t { kSet, kAdd, kMul };
  std::string field;
  Op op = Op::kSet;
  double value = 0;
};
// "1.8", "+0.1", "-0.1" or "x1.05". False if it doesn't read.
bool ReadChange(std::string_view field, std::string_view text, Change& change);
double Apply(const Change& change, double value);
// Changes to the row's fields (names not in the kind skipped).
void ApplyEffects(Kind kind, EffectRow& row, const std::vector<Change>& changes);

// A data point on the engine's torque curve.
struct CurvePoint {
  float rpm = 0;
  float newton_meters = 0;  // added at rpm (Power and Torque converted)
  float width = 800;        // rpm on each side the change spreads over
};
// The game's curve: 32 points 400 rpm apart (point i at (i + 1) x 400 rpm),
// each a share of the stage's torque (N m); the peak is the point at 1.0.
inline constexpr int kCurvePoints = 32;
inline constexpr float kCurveRpmStep = 400.0f;
// kgf m per N m and PS per (kgf m x rpm), the power graph's units.
inline constexpr float kKgfmPerNewtonMeter = 0.101971619f;
inline constexpr float kPsPerKgfmRpm = 0.00139626348f;
// A point of `power` PS at `rpm` (as a <Point Power>).
CurvePoint PowerPoint(float rpm, float power, float width);
// Adds the points to `curve` (shares of `torque`): each point's change falls
// off linearly to 0 at width rpm. When a point goes past 1.0 the curve is
// scaled so its highest point is 1.0 again and `torque` grows by as much.
void ApplyCurvePoints(std::span<float, kCurvePoints> curve, float& torque, const std::vector<CurvePoint>& points);

// The engine stage record's fields a <Stage> may change, as offsets in the
// 204-byte record (big-endian floats or words).
struct StageField {
  const char* name;
  uint32_t offset;
  bool word;  // u32, not f32
};
std::span<const StageField> StageFields();
struct StageChange {
  uint32_t offset = 0;
  bool word = false;
  Change change;
};
// On the record's bytes (big-endian, as in guest memory).
void ApplyStage(std::span<uint8_t, 204> stage, const std::vector<StageChange>& changes);

// The aero record's fields (AeroPart: four floats, two scales, a flag word;
// the body kits' two more words).
inline constexpr std::array<const char*, 9> kAeroFields = {
    "front_weight", "rear_weight", "front_lift", "rear_lift", "drag", "side_drag", "flags", "word_28", "word_32"};
struct AeroRecord {
  float values[4] = {0, 0, 0, 0};
  float scales[2] = {1, 1};
  uint32_t flags = 0;
  uint32_t words[2] = {0, 0};
};
void ApplyAero(AeroRecord& record, const std::vector<Change>& changes);

// --- Prices ---

struct Price {
  bool set = false;   // false: the From level's
  bool flat = false;  // an amount, else a share of the car's value
  double value = 0;
};
bool ReadPrice(std::string_view text, Price& price);

// --- A part ---

struct ModelLine {
  char set = 'A';  // 'A' garage, 'B' race; a wheel's 'T' texture too
  std::string path;
};

struct PartDef {
  std::string key, car, package;  // car: a stock car's label or an addon car's key
  Kind kind = Kind::kEngine;
  bool gameplay = true;
  int32_t from = 0;  // the stock level its rows start from (and a cosmetic part plays as)
  int32_t doors = -1;  // a body kit's door and mirror place (a stock kit, 0-2); -1 its From's
  int32_t brand = -1;  // a wheel's brand in the shop's list (1-16; an addon brand's number once assigned)
  std::string brand_key;  // a wheel's addon brand (WHEELS.xml <Brand>), else ""
  Price price;
  double value = 0;  // added to the car's value, a share of it
  std::vector<Change> effects, aero;
  std::vector<StageChange> stage;
  std::vector<CurvePoint> points;
  std::vector<ModelLine> models;
  uint64_t hash = 0;     // its gameplay content (kind, rows, points); 0 for a cosmetic part's
  int32_t level = -1;    // assigned
};

// A stock part's change for one car (<Stock> in its PARTS.xml).
struct StockEdit {
  std::string car;
  Kind kind = Kind::kEngine;
  int32_t level = 0;
  bool hidden = false;
  std::vector<Change> effects, aero;
  std::vector<StageChange> stage;
  std::vector<CurvePoint> points;
  bool gameplay() const { return !effects.empty() || !aero.empty() || !stage.empty() || !points.empty(); }
};

// --- Wheels ---
//
// A package's wheels, every car's, in WHEELS.xml (MOD.xml <Wheels Path>):
//
//   <Wheels>
//     <Brand Key="MYBRAND" Logo="LOGOS/mybrand.dds"/> an addon brand (Logo: its own logo, a DDS in the
//                                                     package; or a stock brand 1-16 whose logo it shows)
//     <Wheel Key="TE37_18" Brand="3" From="12" Gameplay="false" Price="flat:1200">
//       <Model Set="T" Path="WHEELS/te37_tex.bin"/>   its texture, garage and race files
//       <Model Set="A" Path="WHEELS/te37_a.bin"/>     (a stock wheel model's three files)
//       <Model Set="B" Path="WHEELS/te37_b.bin"/>
//     </Wheel>
//     <Wheel Key="MY_ONE" Brand="MYBRAND" From="40" Gameplay="false">...</Wheel>
//   </Wheels>
//
// A wheel is a number in the set-up's front and rear wheel words: stock 0
// (the car's own) to 178 (table 73's records), addon wheels from 179 by
// package then key. Its record is its From wheel's (table 73), its model one
// of SBX's past the stock 64 (wheel models 64 on: its three new files
// "WHEELS/<key>/T|A|B"). Brand: the shop's brand list it's shown in (1-16;
// 0 is the car's own wheel), or an addon brand's key (any loading package's).
// A brand lists up to kBrandWheels wheels, its stock ones first.
// Addon brands follow the stock 17 in the brand list (17 on, by package then
// key; a brand no loading wheel names isn't listed). Its name is the string
// "wheel_brand.<key>.name", else its Logo brand's name (a stock Logo's; else
// brand 0's). Its logo: its own DDS (added to the tuning movie's textures,
// told the game at the DDS's size), else its Logo brand's, else none.
// Physics: a wheel off stock takes 3 kg off its axle and adds the inch-up, as
// any stock wheel; its record adds nothing else known (docs/wheels.md), so a
// wheel is normally cosmetic; Gameplay is still declared.
inline constexpr int32_t kStockWheels = 179;      // numbers 0-178
inline constexpr int32_t kStockWheelModels = 64;  // the aftermarket models (files 586 + 3 x (36 + model))
inline constexpr int32_t kWheelBrands = 17;
inline constexpr int32_t kBrandWheels = 512;  // a brand's wheels in the shop, stock and addon
struct WheelBrandDef {
  std::string key, package;
  int32_t logo = -1;  // the stock brand (1-16) whose logo and fallback name it takes, -1 none
  std::string logo_path;            // its own logo: a DDS in the package (Logo not a number)
  std::filesystem::path logo_file;  // logo_path found in the package (mods.cpp)
};
bool ParseWheelsFile(const std::string& text, std::vector<PartDef>& wheels, std::vector<std::string>& errors);
bool ParseWheelsFile(const std::string& text, std::vector<PartDef>& wheels, std::vector<WheelBrandDef>& brands,
                     std::vector<std::string>& errors);

// MOD.xml's <Parts>.
struct PartsLine {
  std::string car, path;
};
bool ParsePartsLines(const std::string& mod_xml, std::vector<PartsLine>& parts, std::vector<std::string>& errors);
// MOD.xml's <Wheels> paths.
std::vector<std::string> WheelsLines(const std::string& mod_xml);
// PARTS.xml's text for `car`. False with `errors`.
bool ParsePartsFile(const std::string& text, const std::string& car, std::vector<PartDef>& parts,
                    std::vector<StockEdit>& stock, std::vector<std::string>& errors);

// Levels for one car's parts of one kind, in package then key order: the
// kind's first addon level on. Parts are sorted by (car, kind, package, key)
// first.
void AssignLevels(std::vector<PartDef>& parts);

// A hash of the per-car stock edits' gameplay content (the gameplay
// fingerprint adds it; the shared tables are in it as tables): 0 for none.
uint64_t StockEditsHash(const std::vector<StockEdit>& edits);

// --- Parked parts ---

// A part the sidecar save holds that couldn't go back on its car, listed for
// the player (the game's notice, the launcher's Mods tab): parked, never
// deleted, until its package is back or the player takes it off.
struct ParkedPart {
  std::string car;   // the car's label or key
  uint32_t slot = 0;  // garage slot (kSaveWideSlot: the save's shared parts)
  std::string kind, part, why;
  std::string save;  // the sidecar save it's in (its path), when known
};
// The slot the sidecar files the save's shared parts under (owned addon
// wheels: the stock owned wheel bits are the whole save's, not a car's).
inline constexpr uint32_t kSaveWideSlot = 1000;
// "Z33 (garage slot 4)", or "the save's shared parts".
std::string ParkedWhere(const ParkedPart& p);
// parked_parts.xml beside the mod list (the engine writes it at each load).
inline constexpr char kParkedFile[] = "parked_parts.xml";
std::string WriteParkedList(const std::vector<ParkedPart>& parked);
bool ReadParkedList(const std::string& text, std::vector<ParkedPart>& parked);
// Whether the game's load notice lists it: a part of the save's shared parts
// (an owned addon wheel, on no car) is listed in the Mods tab only.
bool NoticeLists(const ParkedPart& p);

// The player's Forget in the Mods tab: forget_parked.xml beside the mod list
// (the launcher writes it, the same entries as parked_parts.xml). At its next
// load of that save the game drops each entry from the sidecar save (the
// parked car or part only; the stock save is untouched) and takes it off the
// list once the sidecar is written without it.
inline constexpr char kForgetFile[] = "forget_parked.xml";
std::string WriteForgetList(const std::vector<ParkedPart>& forget);
bool ReadForgetList(const std::string& text, std::vector<ParkedPart>& forget);
// The same parked entry (car, slot, kind, key; and save, when both name one).
bool SameParked(const ParkedPart& a, const ParkedPart& b);

}  // namespace launcher::parts
