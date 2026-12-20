// Addon cars: what a mod package's cars are and the rules for their ids, plain
// data with no guest memory, shared by the engine (game/car_registry.h), the
// launcher's mod checks and the tests. docs/car_ids.md is the research;
// docs/modding.md, "Adding a car", the modder's side.
//
// Car ids:
//   -1          none
//   0-71        stock: the car specs' records, the stock tables and save
//   72          reserved: online's "peer's car not received yet"
//   73-1023     guard band, never assigned: an id here is a bug (logged)
//   1024-32767  addon cars, by key: 1024 + FNV-1a-32(key) % 31744, keys in
//               sorted order, linear probing on a clash
// Nothing persisted or sent relies on an addon's id: saves, replays and online
// carry the key. An addon car's model block is its id.
//
// A package names its cars in MOD.xml, one CAR.xml each:
//
//   <Car Key="ECLI_GSX" Base="ECLI" Path="CARS/ECLI_GSX/CAR.xml"/>
//
//   <Car Unlocked="true">                       Unlocked: at the dealer from the start (default true)
//     <Spec>                                    the base car's spec with these fields changed
//       <Field Name="mass" Value="1290"/>
//       <Field Name="stages[0].max_rpm" Value="7800"/>
//       <Bytes Offset="640">00000001</Bytes>    raw big-endian bytes at a spec offset
//     </Spec>
//     <Aero Car="Z33"/>                         another stock car's aero part records (default the base's)
//     <Picture Frame="12"/>                     the car lists' picture (default the base's)
//     <Names Maker="k" Name="k" Class="k" Help="k"/>   its text's new string keys (default
//                                               car.<KEY>.maker, .name, .class, .help; else the base's)
//     <Row Table="TachFaces" From="7" curve="1"/>      its row in a growable table: a copy of From
//     <Row Table="AreaLayouts" Index="3" .../>         (default the base car's row), these fields set;
//   </Car>                                             Index: which of the car's rows (tables with
//                                                      several rows a car or block)

#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace launcher {
struct TablePatch;
struct TableSchema;
}  // namespace launcher

namespace launcher::cars {

inline constexpr int32_t kNoCar = -1;
inline constexpr int32_t kStockCars = 72;
inline constexpr int32_t kNoCarYet = 72;
inline constexpr int32_t kFirstAddonId = 1024;
inline constexpr int32_t kAddonIdCount = 31744;
inline constexpr int32_t kLastAddonId = kFirstAddonId + kAddonIdCount - 1;  // 32767
inline constexpr uint32_t kSpecBytes = 8432;

enum class IdRange { kNone, kStock, kNoCarYet, kGuard, kAddon, kInvalid };
IdRange RangeOf(int64_t id);
inline bool IsStockId(int64_t id) { return id >= 0 && id < kStockCars; }
inline bool IsAddonRange(int64_t id) { return id >= kFirstAddonId && id <= kLastAddonId; }

uint32_t Fnv1a32(std::string_view text);

// Each key's id (see above). Duplicate keys count once; past 31,744 keys the
// rest get none.
std::map<std::string, int32_t> AssignIds(std::vector<std::string> keys);

// 1-32 letters, digits, '_', '-' or '.'.
bool ValidKey(std::string_view key);

// A stock car by its label (data/KEYS.xml's: "ECLI") or its number; -1 none.
int32_t StockCarByLabel(std::string_view label);
// "" past the stock ids.
std::string_view StockCarLabel(int32_t id);

// The ids the leaderboards rank: stock cars, the cut cars (ECLI 3, S30 9, L86
// 18, T86 20) only while unlock_cut_cars enables them; never addon cars.
inline constexpr int32_t kCutCarIds[4] = {3, 9, 18, 20};
bool IsCutCar(int32_t id);

enum class Ranked { kYes, kAddonCar, kCutCarOff, kNotACar, kGameplayMods, kAddonPart };
// Whether a time on `car_id` goes to the leaderboards (and its ghost up):
// `gameplay_baseline` is the gameplay fingerprint equal to the stock +
// PATCH_DATA one (no package changes how a race plays); `gameplay_part`: the
// car has a gameplay addon part fitted (launcher/part_addons.h).
Ranked RankedRun(int32_t car_id, bool cut_cars_on, bool gameplay_baseline, bool gameplay_part = false);
// Why not, for the notice ("" for kYes).
std::string RankedReason(Ranked ranked);

// --- The spec patch ---

// Bytes to write at a spec offset, big-endian (the record as it is in memory).
struct SpecEdit {
  uint32_t offset = 0;
  std::vector<uint8_t> bytes;
  std::string what;  // the field's name, for messages
};
// `name` as in the spec's structs (game/car_spec.h): "mass", "gear_ratios[2]",
// "stages[3].torque_curve[10]", "front_tires[5].grip_forward". False with
// `error` for a name the spec doesn't have or a value that doesn't read.
bool SpecField(std::string_view name, std::string_view value, SpecEdit& edit, std::string& error);
// Every field name (arrays as name[N]), for the docs and checks.
std::vector<std::string> SpecFieldNames();
void ApplySpecEdits(std::span<uint8_t> spec, const std::vector<SpecEdit>& edits);

// --- A car ---

// A row the car gives a growable table.
struct CarRow {
  std::string table;
  uint32_t index = 0;  // which of the car's rows
  std::string from;    // a stock row to copy ("" the base car's)
  std::vector<std::pair<std::string, std::string>> fields;
};

struct CarDef {
  std::string key, base, path;  // MOD.xml's <Car>
  std::string package;          // its package's Id
  int32_t base_id = kNoCar;
  bool unlocked = true;
  int32_t aero_id = kNoCar;        // another stock car's aero records; -1 the base's
  int32_t picture_frame = -2;      // -2 the base's
  std::vector<SpecEdit> spec;
  std::vector<CarRow> rows;
  std::string name_keys[4];   // <Names>: its text's string keys (maker, name, class, help); "" the convention
  uint64_t content_hash = 0;  // its manifest line and CAR.xml (line ends ignored)
};

// MOD.xml's <Car> entries. False with `errors` for a bad key or a base that
// isn't a stock car.
bool ParseCarEntries(const std::string& mod_xml, std::vector<CarDef>& cars, std::vector<std::string>& errors);
// CAR.xml's text into `car` (its key and base already set). False with
// `errors`.
bool ParseCarFile(const std::string& text, CarDef& car, std::vector<std::string>& errors);

// --- Its rows in the growable tables ---

// The growable tables a car has rows in: by car id or by model block, `per`
// rows each (row = id x per + k), as data/KEYS.xml's <Rows>.
struct CarTable {
  const char* name;
  uint32_t per;
  bool by_block;
};
std::span<const CarTable> CarTables();
const CarTable* FindCarTable(std::string_view name);

// An addon car for its rows: its definition and its base car's id and block.
struct CarRowsSource {
  const CarDef* car = nullptr;
  int32_t base_id = 0;
  uint32_t base_block = 0;
};
// One patch per table of CarTables() the schema has as growable: each car's
// rows appended in `cars`' order (a copy of its base's row, or the table's
// fallback row when the base has none; then the car's own fields), `per` rows
// a car. Merged after every package's patches, so a car's rows are the
// table's last ones (the registry reads them from the end). Problems in
// `errors` (a row naming a table or field the schema doesn't have).
std::vector<TablePatch> CarTablePatches(const std::vector<TableSchema>& schema, const std::vector<CarRowsSource>& cars,
                                        std::vector<std::string>& errors);

}  // namespace launcher::cars
