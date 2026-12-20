// The car registry (see car_registry.h).

#include "game/car_registry.h"

#include "base/log.h"
#include "game/car_spec.h"
#include "game/garage_stage.h"
#include "game/guest_types.h"
#include "game/save_data.h"
#include "hooks/new_content.h"
#include "launcher/mods.h"
#include "launcher/table_patch.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <span>
#include <tuple>

namespace game {

namespace {

using launcher::cars::kFirstAddonId;
using launcher::cars::kSpecBytes;
using launcher::cars::kStockCars;

constexpr uint32_t kReplayBytes = 1334880;  // a replay file (SaveBuffers::kReplayBytes)

std::vector<car_registry::AddonCar> g_cars;  // in id order
std::vector<int32_t> g_ids;
std::map<std::string, uint32_t, std::less<>> g_rows_in;  // table -> the registry's rows
uint32_t g_arena = 0;

std::mutex g_unlock_mutex;
std::map<std::string, bool> g_unlocks;  // by key; keys not installed kept as read

std::mutex g_log_mutex;
std::set<std::tuple<std::string, const char*, uint32_t>> g_logged;  // what, file, line

bool FirstTime(const std::string& what, const std::source_location& where) {
  std::lock_guard lock(g_log_mutex);
  return g_logged.emplace(what, where.file_name(), where.line()).second;
}

// The sorted place of an addon id, or -1.
int32_t SlotOf(int32_t id) {
  const auto it = std::lower_bound(g_ids.begin(), g_ids.end(), id);
  return it != g_ids.end() && *it == id ? int32_t(it - g_ids.begin()) : -1;
}

// The stock save copy after the specs, 16-byte aligned.
uint32_t SpecBytes() { return uint32_t(g_cars.size()) * kSpecBytes; }
uint32_t SaveCopyOffset() { return (SpecBytes() + 15) / 16 * 16; }

}  // namespace

// --- Car ids ---

bool IsAddonCar(int32_t car_id) { return car_id >= kFirstAddonId && SlotOf(car_id) >= 0; }

bool IsCarId(int32_t car_id) { return (car_id >= 0 && car_id < kStockCars) || IsAddonCar(car_id); }

int32_t CarBaseId(int32_t car_id) {
  const car_registry::AddonCar* car = car_registry::Find(car_id);
  return car ? car->base_id : car_id;
}

const std::vector<int32_t>& AddonCarIds() { return g_ids; }

bool CarUnlocked(const SaveData* save, int32_t car_id) {
  if (car_id >= 0 && car_id < kStockCars) {
    const guest::u32_be& word = *guest::Element<guest::u32_be>(guest::AddressOf(&save->car_unlocks), uint32_t(car_id >> 5));
    return (word & (1u << (car_id & 31))) != 0;
  }
  const car_registry::AddonCar* car = car_registry::Find(car_id);
  if (!car) {
    return false;
  }
  std::lock_guard lock(g_unlock_mutex);
  const auto it = g_unlocks.find(car->key);
  return it != g_unlocks.end() ? it->second : car->unlocked_by_default;
}

void UnlockCar(SaveData* save, int32_t car_id) {
  if (car_id >= 0 && car_id < kStockCars) {
    guest::u32_be& word = *guest::Element<guest::u32_be>(guest::AddressOf(&save->car_unlocks), uint32_t(car_id >> 5));
    word = uint32_t(word) | (1u << (car_id & 31));
    return;
  }
  if (const car_registry::AddonCar* car = car_registry::Find(car_id)) {
    std::lock_guard lock(g_unlock_mutex);
    g_unlocks[car->key] = true;
    return;
  }
  SBX_LOG_WARN("cars: unlock of car {}: not a car (left alone)", car_id);
}

bool CarListHasRoom(const char* list, uint32_t count, uint32_t room) {
  if (count < room) {
    return true;
  }
  static std::mutex mutex;
  static std::set<std::string> logged;
  std::lock_guard lock(mutex);
  if (logged.insert(list).second) {
    SBX_LOG_WARN("cars: {} holds {} cars; the rest aren't listed (more addon cars than it has room for)", list, room);
  }
  return false;
}

// --- Strings ---

uint32_t CarString(CarText kind, int32_t car_id, std::source_location where) {
  int32_t id = car_id;
  if (const car_registry::AddonCar* car = car_registry::Find(car_id)) {
    const size_t k = kind == CarText::kMaker ? 0 : kind == CarText::kName ? 1 : kind == CarText::kClass ? 2 : 3;
    if (const std::optional<uint32_t> own = new_content::Strings().IdOf(car->name_keys[k])) {
      return *own;
    }
    id = car->base_id;
  } else if (car_id >= kStockCars) {
    LogRawCarRead("car strings", car_id, where);
  }
  return uint32_t(kind) + uint32_t(id);
}

// --- Model blocks ---

uint32_t ModelAssetBlock(uint32_t block, std::source_location where) {
  if (block < uint32_t(kFirstAddonId)) {
    if (block >= 45) {
      LogRawCarRead("model files", block, where);
    }
    return block;
  }
  if (const car_registry::AddonCar* car = car_registry::Find(int32_t(block))) {
    return car->base_block;
  }
  if (block != 0xFFFFFFFF) {  // -1: no block
    LogRawCarRead("model files", block, where);
  }
  return block;  // as the original read it
}

uint32_t CarModelAsset(uint32_t first, uint32_t per_block, uint32_t block, uint32_t index,
                       std::source_location where) {
  if (block >= uint32_t(kFirstAddonId)) {
    if (const car_registry::AddonCar* car = car_registry::Find(int32_t(block))) {
      // Its own file: the set by its run, the place in the block's run.
      struct Set {
        char name;
        uint32_t first, per_block;
      };
      static constexpr Set kSets[] = {{'A', 890, 226}, {'B', 11060, 197}, {'C', 19925, 55}};
      for (const Set& set : kSets) {
        if (per_block == set.per_block && first >= set.first && first - set.first + index < per_block) {
          const std::string key =
              "CARS/" + car->key + "/" + set.name + "/" + std::to_string(first - set.first + index);
          if (const std::optional<uint32_t> own = new_content::Assets().IdOf(key)) {
            return *own;
          }
        }
      }
    }
  }
  return first + per_block * ModelAssetBlock(block, where) + index;
}

void LogRawCarRead(const char* what, int64_t id, std::source_location where) {
  if (FirstTime(what, where)) {
    SBX_LOG_WARN("cars: {} read for car or block {} ({}:{}): not a stock or addon car's{}", what, id,
                 where.file_name(), where.line(),
                 id > launcher::cars::kNoCarYet && id < kFirstAddonId ? " (an id in the guard band 73-1023 is a bug)" : "");
  }
}

namespace car_registry {

void Build(const launcher::mods::ModSet& set) {
  g_cars.clear();
  g_ids.clear();
  std::vector<const launcher::cars::CarDef*> defs;
  std::vector<std::string> keys;
  for (size_t index : set.order) {
    for (const launcher::cars::CarDef& def : set.packages[index].cars) {
      defs.push_back(&def);
      keys.push_back(def.key);
    }
  }
  if (defs.empty()) {
    return;
  }
  const std::map<std::string, int32_t> ids = launcher::cars::AssignIds(keys);
  for (const launcher::cars::CarDef* def : defs) {
    const auto it = ids.find(def->key);
    if (it == ids.end()) {
      SBX_LOG_ERROR("cars: {} ({}) got no id (more addon cars than ids)", def->key, def->package);
      continue;
    }
    AddonCar car;
    car.id = it->second;
    car.key = def->key;
    car.package = def->package;
    car.base_id = def->base_id;
    car.base_block = CarModelBlock(uint32_t(def->base_id));
    car.content_hash = def->content_hash;
    car.unlocked_by_default = def->unlocked;
    // Road cars (0-22) have aero records; the others use car 0's.
    car.aero_id = def->aero_id >= 0 ? def->aero_id : def->base_id <= 22 ? def->base_id : 0;
    car.picture_frame = def->picture_frame >= -1 ? def->picture_frame : CarPictureFrame(def->base_id);
    car.spec = def->spec;
    car.rows = def->rows;
    static constexpr const char* kTexts[4] = {"maker", "name", "class", "help"};
    for (int k = 0; k < 4; k++) {
      car.name_keys[k] = !def->name_keys[k].empty() ? def->name_keys[k] : "car." + def->key + "." + kTexts[k];
    }
    g_cars.push_back(std::move(car));
  }
  std::sort(g_cars.begin(), g_cars.end(), [](const AddonCar& a, const AddonCar& b) { return a.id < b.id; });
  for (const AddonCar& car : g_cars) {
    g_ids.push_back(car.id);
    SBX_LOG_INFO("cars: {} from {}: id {}, base {} (block {}), {} spec values, content {:016X}", car.key, car.package,
                 car.id, launcher::cars::StockCarLabel(car.base_id), car.base_block, car.spec.size(), car.content_hash);
  }
  ResetUnlocks();
}

const std::vector<AddonCar>& Cars() { return g_cars; }

const AddonCar* Find(int32_t id) {
  const int32_t slot = id >= kFirstAddonId ? SlotOf(id) : -1;
  return slot >= 0 ? &g_cars[size_t(slot)] : nullptr;
}

const AddonCar* FindKey(std::string_view key) {
  for (const AddonCar& car : g_cars) {
    if (car.key == key) {
      return &car;
    }
  }
  return nullptr;
}

std::vector<launcher::TablePatch> TablePatches(const std::vector<launcher::TableSchema>& schema) {
  g_rows_in.clear();
  if (g_cars.empty()) {
    return {};
  }
  std::vector<launcher::cars::CarDef> defs(g_cars.size());
  std::vector<launcher::cars::CarRowsSource> sources;
  for (size_t i = 0; i < g_cars.size(); i++) {
    defs[i].key = g_cars[i].key;
    defs[i].rows = g_cars[i].rows;
    sources.push_back({&defs[i], g_cars[i].base_id, g_cars[i].base_block});
  }
  std::vector<std::string> errors;
  std::vector<launcher::TablePatch> patches = launcher::cars::CarTablePatches(schema, sources, errors);
  for (const std::string& e : errors) {
    SBX_LOG_ERROR("cars: {}", e);
  }
  for (const launcher::TablePatch& patch : patches) {
    if (const launcher::cars::CarTable* t = launcher::cars::FindCarTable(patch.table)) {
      g_rows_in[patch.table] = uint32_t(g_cars.size()) * t->per;
    }
  }
  return patches;
}

uint32_t RowsIn(std::string_view table) {
  const auto it = g_rows_in.find(table);
  return it == g_rows_in.end() ? 0 : it->second;
}

std::optional<uint32_t> AddonRow(std::string_view table, uint32_t index, uint32_t stock_rows, uint32_t added_rows) {
  const launcher::cars::CarTable* t = launcher::cars::FindCarTable(table);
  const uint32_t mine = RowsIn(table);
  const uint32_t rows = stock_rows + added_rows;
  if (!t || mine == 0 || added_rows < mine) {
    return std::nullopt;
  }
  const int32_t slot = SlotOf(int32_t(index / t->per));
  if (slot < 0) {
    return std::nullopt;
  }
  return rows - mine + uint32_t(slot) * t->per + index % t->per;
}

uint32_t ArenaBytes() {
  return g_cars.empty() ? 0 : SaveCopyOffset() + SaveData::kBytes + kReplayBytes;
}

void SetArenaAddress(uint32_t address) { g_arena = address; }

uint32_t SaveCopyAddress() { return g_arena != 0 ? g_arena + SaveCopyOffset() : 0; }

uint32_t ReplayCopyAddress() { return g_arena != 0 ? g_arena + SaveCopyOffset() + SaveData::kBytes : 0; }

uint32_t StockSpecCount(uint32_t loaded) {
  if (loaded > uint32_t(kStockCars)) {
    SBX_LOG_WARN("cars: the car spec file has {} records; ids past 71 are the registry's, so 72 are used", loaded);
    return uint32_t(kStockCars);
  }
  return loaded;
}

void BuildSpecs(uint32_t stock_specs) {
  if (g_cars.empty()) {
    return;
  }
  if (g_arena == 0) {
    SBX_LOG_ERROR("cars: no room for the addon cars' specs in the content arena; addon cars use their base's");
    return;
  }
  for (size_t i = 0; i < g_cars.size(); i++) {
    AddonCar& car = g_cars[i];
    if (uint32_t(car.base_id) >= stock_specs) {
      SBX_LOG_ERROR("cars: {}: its base car {} has no spec record", car.key, car.base_id);
      continue;
    }
    car.spec_address = g_arena + uint32_t(i) * kSpecBytes;
    uint8_t* record = guest::At<uint8_t>(car.spec_address);
    const uint8_t* base = reinterpret_cast<const uint8_t*>(CarSpecOf(uint32_t(car.base_id)));
    std::copy(base, base + kSpecBytes, record);
    launcher::cars::ApplySpecEdits(std::span<uint8_t>(record, kSpecBytes), car.spec);
  }
  SBX_LOG_INFO("cars: {} addon specs made at {:08X}", g_cars.size(), g_arena);
}

CarSpec* AddonSpec(int32_t id) {
  const AddonCar* car = Find(id);
  return car && car->spec_address != 0 ? guest::At<CarSpec>(car->spec_address) : nullptr;
}

void ResetUnlocks() {
  std::lock_guard lock(g_unlock_mutex);
  g_unlocks.clear();
  for (const AddonCar& car : g_cars) {
    g_unlocks[car.key] = car.unlocked_by_default;
  }
}

std::vector<std::pair<std::string, bool>> UnlockStates() {
  std::lock_guard lock(g_unlock_mutex);
  return {g_unlocks.begin(), g_unlocks.end()};
}

void SetUnlockStates(const std::vector<std::pair<std::string, bool>>& states) {
  std::lock_guard lock(g_unlock_mutex);
  for (const auto& [key, unlocked] : states) {
    g_unlocks[key] = unlocked;
  }
}

}  // namespace car_registry

}  // namespace game
