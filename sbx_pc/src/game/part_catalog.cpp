// The parts catalog (see part_catalog.h).

#include "game/part_catalog.h"

#include "base/log.h"
#include "game/archive.h"
#include "game/car_registry.h"
#include "game/car_spec.h"
#include "game/guest_types.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/table_refs.h"
#include "hooks/new_content.h"
#include "hooks/texture_library.h"
#include "launcher/car_saves.h"
#include "launcher/mods.h"
#include "system/tables.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <span>
#include <tuple>

namespace game::part_catalog {

namespace {

namespace parts = launcher::parts;

struct Catalog {
  std::vector<PartDef> parts;  // sorted by car, kind, package, key; levels assigned
  std::map<std::tuple<int32_t, Kind, int32_t>, size_t> by_level;
  std::map<std::tuple<int32_t, Kind, std::string>, size_t> by_key;
  std::vector<int32_t> car_ids;  // parts[i]'s car id
  std::vector<parts::StockEdit> edits;
  std::vector<int32_t> edit_cars;  // edits[i]'s car id, -1 every car
  uint64_t edits_hash = 0;
};

Catalog g_catalog;
std::vector<AddonBrand> g_brands;
bool g_empty = true;  // no addon part and no per-car change (the shared tables: SharedChanged)

// The shared effect tables (engine tables; launcher/part_addons.h): a kind's
// effect fields, then a data point.
template <int N>
struct PartEffectRow {
  f32_be effects[N];
  f32_be point_rpm, point_power, point_width;
};
const TableRef<PartEffectRow<3>> kPartEngine{"PartEngine", 0, 20};
const TableRef<PartEffectRow<2>> kPartIntake{"PartIntake", 0, 14};
const TableRef<PartEffectRow<3>> kPartExhaust{"PartExhaust", 0, 14};
const TableRef<PartEffectRow<3>> kPartNitrous{"PartNitrous", 0, 14};
const TableRef<PartEffectRow<2>> kPartTransmission{"PartTransmission", 0, 14};
const TableRef<PartEffectRow<4>> kPartDrivetrain{"PartDrivetrain", 0, 14};
const TableRef<PartEffectRow<3>> kPartSuspension{"PartSuspension", 0, 14};
const TableRef<PartEffectRow<3>> kPartBrakes{"PartBrakes", 0, 14};
const TableRef<PartEffectRow<3>> kPartWeight{"PartWeight", 0, 14};

struct SharedRow {
  EffectRow row{0, 0, 0, 0};
  std::optional<parts::CurvePoint> point;
};

template <int N>
SharedRow ReadShared(const TableRef<PartEffectRow<N>>& ref, int32_t level, bool turbo) {
  SharedRow out;
  const uint32_t index = uint32_t(level) * 2 + (turbo ? 1 : 0);
  if (level < 0 || index >= ref.Count()) {
    return out;
  }
  const PartEffectRow<N>& r = ref[index];
  for (int i = 0; i < N; ++i) {
    out.row[size_t(i)] = r.effects[i];
  }
  const float rpm = r.point_rpm, power = r.point_power;
  if (rpm > 0.0f && power != 0.0f) {
    out.point = parts::PowerPoint(rpm, power, r.point_width);
  }
  return out;
}

// A stock level's row in the shared table (the stock row when the kind has none).
SharedRow Shared(Kind kind, int32_t level, bool turbo) {
  switch (kind) {
    case Kind::kEngine: return ReadShared(kPartEngine, level, turbo);
    case Kind::kIntake: return ReadShared(kPartIntake, level, turbo);
    case Kind::kExhaust: return ReadShared(kPartExhaust, level, turbo);
    case Kind::kNitrous: return ReadShared(kPartNitrous, level, turbo);
    case Kind::kTransmission: return ReadShared(kPartTransmission, level, turbo);
    case Kind::kDrivetrain: return ReadShared(kPartDrivetrain, level, turbo);
    case Kind::kSuspension: return ReadShared(kPartSuspension, level, turbo);
    case Kind::kBrakes: return ReadShared(kPartBrakes, level, turbo);
    case Kind::kWeight: return ReadShared(kPartWeight, level, turbo);
    default: return {};
  }
}

// Whether a package changed the shared tables (any row not the stock one, or a
// point): checked once, after the tables are in.
bool SharedChanged() {
  // Not before the tables have their places (a ref binds once).
  if (sbx::tables::FindPlace("PartWeight") == nullptr) {
    return false;
  }
  static const bool changed = [] {
    for (size_t k = 0; k < parts::kKinds; ++k) {
      const Kind kind = Kind(k);
      if (!parts::HasEffects(kind)) {
        continue;
      }
      for (int32_t level = 0; level < parts::Info(kind).menu; ++level) {
        for (bool turbo : {false, true}) {
          const SharedRow shared = Shared(kind, level, turbo);
          if (shared.point || shared.row != parts::StockEffect(kind, level, turbo)) {
            SBX_LOG_INFO("parts: the shared effect table {} is changed (level {}, {})", parts::EffectTable(kind),
                         level, turbo ? "turbo" : "NA");
            return true;
          }
        }
      }
    }
    return false;
  }();
  return changed;
}

bool Nothing() { return g_empty && !SharedChanged(); }

std::mutex g_mutex;  // places, models, owned
// Places: (car, kind, level) -> place; models: (set, block, n) -> asset id.
std::map<std::tuple<int32_t, Kind, int32_t>, int32_t> g_places;
std::set<std::pair<int32_t, uint32_t>> g_placed_cars;  // (car, block) done
std::map<std::tuple<char, uint32_t, uint32_t>, uint32_t> g_models;
std::map<uint32_t, std::set<std::pair<Kind, std::string>>> g_owned;
std::vector<parts::ParkedPart> g_parked;
thread_local bool t_raw_models = false;

// Wheels are every car's, filed as front wheels.
bool IsWheel(Kind kind) { return kind == Kind::kFrontWheel || kind == Kind::kRearWheel; }

int32_t CarIdOf(const std::string& car) {
  if (car.empty()) {
    return -1;  // a wheel: every car's
  }
  const int32_t stock = launcher::cars::StockCarByLabel(car);
  if (stock != launcher::cars::kNoCar) {
    return stock;
  }
  const car_registry::AddonCar* addon = car_registry::FindKey(car);
  return addon ? addon->id : launcher::cars::kNoCar;
}

// The aero table a kind's record comes from (74-82), by the bonnet's kind.
uint32_t AeroTable(Kind kind, const CarSetup& setup) {
  switch (kind) {
    case Kind::kFrontBumper: return 74;
    case Kind::kSideSkirts: return 75;
    case Kind::kRearBumper: return 76;
    case Kind::kRearSpoiler: return 77;
    case Kind::kBonnet: return setup.aero_levels[5] == 0 ? 78 : 79;
    case Kind::kMirrors: return 80;
    case Kind::kFenders: return 81;
    case Kind::kBodyKit: return 82;
    default: return 0;
  }
}

AeroPart36* AeroOut(CarSetup& setup, int index) {
  if (index < 6) {
    return reinterpret_cast<AeroPart36*>(&setup.aero_parts[index]);
  }
  return &setup.body_kits[index - 6];
}

parts::AeroRecord ToRecord(const AeroPart36& p, bool wide) {
  parts::AeroRecord r;
  for (int i = 0; i < 4; ++i) r.values[i] = p.part.values[i];
  for (int i = 0; i < 2; ++i) r.scales[i] = p.part.scales[i];
  r.flags = p.part.unknown_24;
  if (wide) {
    r.words[0] = p.unknown_28;
    r.words[1] = p.unknown_32;
  }
  return r;
}

void FromRecord(AeroPart36& p, const parts::AeroRecord& r, bool wide) {
  for (int i = 0; i < 4; ++i) p.part.values[i] = r.values[i];
  for (int i = 0; i < 2; ++i) p.part.scales[i] = r.scales[i];
  p.part.unknown_24 = r.flags;
  if (wide) {
    p.unknown_28 = r.words[0];
    p.unknown_32 = r.words[1];
  }
}

// The car's stock changes (<Stock>) of `kind` at a stock `level`.
template <typename F>
void ForEachEdit(int32_t car_id, Kind kind, int32_t level, bool turbo, F&& f) {
  (void)turbo;
  for (size_t i = 0; i < g_catalog.edits.size(); ++i) {
    const parts::StockEdit& e = g_catalog.edits[i];
    if (e.kind == kind && e.level == level && g_catalog.edit_cars[i] == car_id) {
      f(e);
    }
  }
}

// A stock level's effect row: the shared table's, then the car's changes.
EffectRow StockRow(int32_t car_id, Kind kind, int32_t level, bool turbo, bool& changed) {
  EffectRow row = parts::StockEffect(kind, level, turbo);
  if (parts::HasEffects(kind) && SharedChanged()) {
    const SharedRow shared = Shared(kind, level, turbo);
    changed = changed || shared.row != row;
    row = shared.row;
  }
  ForEachEdit(car_id, kind, level, turbo, [&](const parts::StockEdit& e) {
    if (!e.effects.empty()) {
      parts::ApplyEffects(kind, row, e.effects);
      changed = true;
    }
  });
  return row;
}

// The car's free places of a kind (set a's stock file empty, past the shop's
// stock choices), in order.
std::vector<int32_t> FreePlaces(uint32_t block, const parts::KindInfo& info) {
  std::vector<int32_t> out;
  if (info.set_a < 0) {
    return out;
  }
  t_raw_models = true;
  for (int32_t p = info.menu; p < info.run; ++p) {
    const uint32_t asset = CarModelAsset(890, 226, block, uint32_t(info.set_a + p));
    if (ArchiveAssetSize(asset) == 0) {
      out.push_back(p);
    }
  }
  t_raw_models = false;
  return out;
}

// Places for the car's addon parts with models (once per car and block).
void PlaceParts(int32_t car_id, uint32_t block) {
  if (!g_placed_cars.insert({car_id, block}).second) {
    return;
  }
  for (size_t k = 0; k < parts::kKinds; ++k) {
    const Kind kind = Kind(k);
    const parts::KindInfo& info = parts::Info(kind);
    std::vector<int32_t> free;
    bool listed = false;
    for (size_t i = 0; i < g_catalog.parts.size(); ++i) {
      const PartDef& part = g_catalog.parts[i];
      if (g_catalog.car_ids[i] != car_id || part.kind != kind || part.models.empty() || IsWheel(kind)) {
        continue;
      }
      if (!listed) {
        free = FreePlaces(block, info);
        listed = true;
      }
      if (free.empty()) {
        SBX_LOG_WARN("parts: {}/{}: no free {} place left on the car's model block {}; it shows its From's model",
                     part.car, part.key, info.name, block);
        continue;
      }
      const int32_t place = free.front();
      free.erase(free.begin());
      g_places[{car_id, kind, part.level}] = place;
      for (const parts::ModelLine& m : part.models) {
        const std::string key = "PARTS/" + part.car + "/" + part.key + "/" + m.set;
        if (const std::optional<uint32_t> id = new_content::Assets().IdOf(key)) {
          const int32_t first = m.set == 'A' ? info.set_a : info.set_b;
          g_models[{m.set, block, uint32_t(first + place)}] = *id;
        }
      }
      SBX_LOG_INFO("parts: {}/{} ({}, level {}) at place {} of block {}", part.car, part.key, info.name, part.level,
                   place, block);
    }
  }
}

}  // namespace

void Build(const launcher::mods::ModSet& set) {
  g_catalog = {};
  g_brands = {};
  std::vector<PartDef> all;
  std::vector<parts::WheelBrandDef> brands;
  for (size_t index : set.order) {
    const launcher::mods::Package& p = set.packages[index];
    for (const parts::WheelBrandDef& brand : p.wheel_brands) {
      // The later package's brand of the same key wins.
      const auto same = std::find_if(brands.begin(), brands.end(),
                                     [&](const parts::WheelBrandDef& o) { return o.key == brand.key; });
      if (same != brands.end()) {
        SBX_LOG_WARN("wheels: brand {}: package {} replaces package {}'s", brand.key, brand.package, same->package);
        brands.erase(same);
      }
      brands.push_back(brand);
    }
    for (const PartDef& part : p.parts) {
      // The later package's part of the same car and key wins.
      const auto same = std::find_if(all.begin(), all.end(),
                                     [&](const PartDef& o) { return o.car == part.car && o.key == part.key; });
      if (same != all.end()) {
        SBX_LOG_WARN("parts: {}/{}: package {} replaces package {}'s", part.car, part.key, part.package, same->package);
        all.erase(same);
      }
      all.push_back(part);
    }
    for (const parts::StockEdit& e : p.part_edits) {
      const int32_t id = CarIdOf(e.car);
      if (id == launcher::cars::kNoCar) {
        SBX_LOG_WARN("parts: package {}: stock part changes for {}: no such car loaded", p.manifest.id, e.car);
        continue;
      }
      g_catalog.edits.push_back(e);
      g_catalog.edit_cars.push_back(id);
    }
  }
  std::erase_if(all, [](const PartDef& part) {
    if (!part.car.empty() && CarIdOf(part.car) == launcher::cars::kNoCar) {
      SBX_LOG_WARN("parts: {}/{}: the car {} isn't loaded; the part isn't either", part.car, part.key, part.car);
      return true;
    }
    return false;
  });
  // Addon wheel brands: those a loading wheel names, after the stock 17 by package then key.
  std::sort(brands.begin(), brands.end(), [](const parts::WheelBrandDef& a, const parts::WheelBrandDef& b) {
    return std::tie(a.package, a.key) < std::tie(b.package, b.key);
  });
  for (const parts::WheelBrandDef& brand : brands) {
    const bool named = std::any_of(all.begin(), all.end(), [&](const PartDef& w) { return w.brand_key == brand.key; });
    if (!named) {
      SBX_LOG_INFO("wheels: brand {} (package {}) has no wheels; it isn't listed", brand.key, brand.package);
      continue;
    }
    g_brands.push_back(
        {brand.key, brand.package, brand.logo, uint32_t(parts::kWheelBrands) + uint32_t(g_brands.size()), brand.logo_file,
         std::nullopt});
    SBX_LOG_INFO("wheels: brand {} (package {}) is brand {}", brand.key, brand.package, g_brands.back().number);
  }
  std::erase_if(all, [](PartDef& wheel) {
    if (wheel.brand_key.empty()) {
      return false;
    }
    for (const AddonBrand& brand : g_brands) {
      if (brand.key == wheel.brand_key) {
        wheel.brand = int32_t(brand.number);
        return false;
      }
    }
    SBX_LOG_WARN("wheels: {}: brand {} isn't in a loading package; the wheel isn't loaded", wheel.key, wheel.brand_key);
    return true;
  });
  parts::AssignLevels(all);
  g_catalog.parts = std::move(all);
  for (size_t i = 0; i < g_catalog.parts.size(); ++i) {
    const PartDef& part = g_catalog.parts[i];
    const int32_t id = CarIdOf(part.car);
    g_catalog.car_ids.push_back(id);
    g_catalog.by_level[{id, part.kind, part.level}] = i;
    g_catalog.by_key[{id, part.kind, part.key}] = i;
    SBX_LOG_INFO("parts: {}/{}: {} level {} ({}, from package {})", part.car, part.key, parts::Info(part.kind).name,
                 part.level, part.gameplay ? "gameplay" : "cosmetic", part.package);
  }
  g_catalog.edits_hash = parts::StockEditsHash(g_catalog.edits);
  g_empty = g_catalog.parts.empty() && g_catalog.edits.empty();
  if (!g_catalog.edits.empty()) {
    SBX_LOG_INFO("parts: {} stock part changes (gameplay fingerprint part {:016X})", g_catalog.edits.size(),
                 g_catalog.edits_hash);
  }
}

bool Empty() { return Nothing(); }

const PartDef* PartAt(int32_t car_id, Kind kind, int32_t level) {
  if (g_empty || level < parts::Info(kind).first_addon) {
    return nullptr;
  }
  if (IsWheel(kind)) {
    car_id = -1;
    kind = Kind::kFrontWheel;
  }
  const auto found = g_catalog.by_level.find({car_id, kind, level});
  return found == g_catalog.by_level.end() ? nullptr : &g_catalog.parts[found->second];
}

int32_t LevelOf(int32_t car_id, Kind kind, std::string_view key) {
  if (IsWheel(kind)) {
    car_id = -1;
    kind = Kind::kFrontWheel;
  }
  const auto found = g_catalog.by_key.find({car_id, kind, std::string(key)});
  return found == g_catalog.by_key.end() ? -1 : g_catalog.parts[found->second].level;
}

std::vector<const PartDef*> PartsOf(int32_t car_id, Kind kind) {
  if (IsWheel(kind)) {
    car_id = -1;
    kind = Kind::kFrontWheel;
  }
  std::vector<const PartDef*> out;
  for (size_t i = 0; i < g_catalog.parts.size(); ++i) {
    if (g_catalog.car_ids[i] == car_id && g_catalog.parts[i].kind == kind) {
      out.push_back(&g_catalog.parts[i]);
    }
  }
  return out;
}

int32_t LevelIn(const CarSetup& setup, Kind kind) {
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(&setup);
  const uint8_t* at = bytes + parts::Info(kind).setup_offset;
  return int32_t(uint32_t(at[0]) << 24 | uint32_t(at[1]) << 16 | uint32_t(at[2]) << 8 | at[3]);
}

int32_t ShownLevel(int32_t car_id, Kind kind, int32_t level) {
  const PartDef* part = PartAt(car_id, kind, level);
  return part ? part->from : level;
}

const TuningRows* RowsFor(const Car& car, bool turbo) {
  if (Nothing()) {
    return nullptr;
  }
  thread_local TuningRows rows;
  bool any = false;
  const int32_t id = int32_t(uint32_t(car.car_id));
  for (size_t k = 0; k < parts::kKinds; ++k) {
    const Kind kind = Kind(k);
    rows.rows[k].reset();
    if (!parts::HasEffects(kind)) {
      continue;
    }
    const int32_t level = LevelIn(car.setup, kind);
    bool changed = false;
    if (const PartDef* part = PartAt(id, kind, level)) {
      EffectRow row = StockRow(id, kind, part->from, turbo, changed);
      if (part->gameplay) {
        parts::ApplyEffects(kind, row, part->effects);
      }
      rows.rows[k] = row;
      any = true;
    } else if (level > 0) {
      const EffectRow row = StockRow(id, kind, level, turbo, changed);
      if (changed) {
        rows.rows[k] = row;
        any = true;
      }
    }
  }
  return any ? &rows : nullptr;
}

void AfterRefresh(guest::Guest& g, Car& car) {
  if (Nothing()) {
    return;
  }
  CarSetup& setup = car.setup;
  const int32_t id = int32_t(uint32_t(car.car_id));
  const bool turbo = setup.block2.turbo != 0;
  // An addon engine part's stage record: its From stage's, changed.
  const int32_t stage = setup.engine_stage;
  if (const PartDef* part = PartAt(id, Kind::kEngine, stage)) {
    CarSpec* spec = CarSpecOf(uint32_t(id));
    std::memcpy(&setup.engine, &spec->stages[part->from], sizeof(EngineStage));
    if (part->gameplay) {
      parts::ApplyStage(std::span<uint8_t, 204>(reinterpret_cast<uint8_t*>(&setup.engine), 204), part->stage);
    }
  }
  // Addon wheels: the From wheel's record (Car::Refresh copied it), their own model.
  for (Kind kind : {Kind::kFrontWheel, Kind::kRearWheel}) {
    if (const std::optional<int32_t> model = WheelModel(LevelIn(setup, kind))) {
      (kind == Kind::kFrontWheel ? setup.front_wheel_record : setup.rear_wheel_record).model = *model + 1;
    }
  }
  // Data points on the curve, from every fitted part and changed stock level.
  std::vector<parts::CurvePoint> points;
  for (size_t k = 0; k < parts::kKinds; ++k) {
    const Kind kind = Kind(k);
    const int32_t level = LevelIn(setup, kind);
    if (const PartDef* part = PartAt(id, kind, level)) {
      if (part->gameplay) {
        points.insert(points.end(), part->points.begin(), part->points.end());
      }
    } else {
      if (parts::HasEffects(kind) && level > 0 && SharedChanged()) {
        if (const SharedRow shared = Shared(kind, level, turbo); shared.point) {
          points.push_back(*shared.point);
        }
      }
      ForEachEdit(id, kind, level, turbo, [&](const parts::StockEdit& e) {
        points.insert(points.end(), e.points.begin(), e.points.end());
      });
    }
  }
  if (!points.empty()) {
    float curve[parts::kCurvePoints];
    for (int i = 0; i < parts::kCurvePoints; ++i) {
      curve[i] = setup.engine.torque_curve[i];
    }
    float torque = setup.engine.torque;
    parts::ApplyCurvePoints(curve, torque, points);
    for (int i = 0; i < parts::kCurvePoints; ++i) {
      setup.engine.torque_curve[i] = curve[i];
    }
    setup.engine.torque = torque;
  }
  // Aero records: an addon part's From record, changed; a changed stock record.
  if (setup.block2.uses_car0_parts != 0) {
    return;
  }
  u32_be words[CarParams::kPartTables];
  GetCarPartsInto(words, uint32_t(id));
  for (size_t k = 0; k < parts::kKinds; ++k) {
    const Kind kind = Kind(k);
    const parts::KindInfo& info = parts::Info(kind);
    if (info.aero < 0) {
      continue;
    }
    const int32_t level = LevelIn(setup, kind);
    const PartDef* part = PartAt(id, kind, level);
    std::vector<parts::Change> changes;
    if (part) {
      if (part->gameplay) {
        changes = part->aero;
      }
    } else {
      ForEachEdit(id, kind, level, turbo, [&](const parts::StockEdit& e) {
        changes.insert(changes.end(), e.aero.begin(), e.aero.end());
      });
      if (changes.empty()) {
        continue;
      }
    }
    const int32_t from = part ? part->from : (kind == Kind::kRearSpoiler && level == -1 ? 0 : level);
    AeroPart36* out = AeroOut(setup, info.aero);
    const bool wide = info.aero >= 6;
    GetAeroPartOf(g, AeroTable(kind, setup), out, words, from);
    parts::AeroRecord record = ToRecord(*out, wide);
    parts::ApplyAero(record, changes);
    FromRecord(*out, record, wide);
  }
}

void PartWords(int32_t car_id, uint32_t block, const CarSetup& setup, int32_t levels[11]) {
  for (int i = 0; i < 11; ++i) {
    levels[i] = setup.aero_levels[i];
  }
  if (g_empty) {
    return;
  }
  std::lock_guard lock(g_mutex);
  PlaceParts(car_id, block);
  for (size_t k = 0; k < parts::kKinds; ++k) {
    const Kind kind = Kind(k);
    if (!parts::IsAero(kind)) {
      continue;
    }
    const int index = int(parts::Info(kind).setup_offset - 96) / 4;
    const PartDef* part = PartAt(car_id, kind, levels[index]);
    if (!part) {
      continue;
    }
    const auto place = g_places.find({car_id, kind, part->level});
    levels[index] = place != g_places.end() ? place->second : part->from;
  }
}

std::optional<KitWords> AddonKit(int32_t car_id, const CarSetup& setup, uint32_t stock_flags) {
  const PartDef* part = PartAt(car_id, Kind::kBodyKit, setup.aero_levels[10]);
  if (!part) {
    return std::nullopt;
  }
  constexpr uint32_t kShowsKit = 0x8;
  KitWords kit;
  kit.kit = part->from;
  parts::AeroRecord record;
  record.flags = stock_flags;
  if (part->gameplay) {
    parts::ApplyAero(record, part->aero);
  }
  kit.flags = record.flags;
  kit.doors = part->doors >= 0 ? part->doors : ((kit.flags & kShowsKit) ? part->from : 0);
  return kit;
}

std::optional<uint32_t> ModelAsset(uint32_t first, uint32_t per_block, uint32_t block, uint32_t index) {
  if (g_empty || t_raw_models) {
    return std::nullopt;
  }
  char set = 0;
  uint32_t n = 0;
  if (per_block == 226 && first >= 890) {
    set = 'A';
    n = first - 890 + index;
  } else if (per_block == 197 && first >= 11060) {
    set = 'B';
    n = first - 11060 + index;
  } else {
    return std::nullopt;
  }
  std::lock_guard lock(g_mutex);
  const auto found = g_models.find({set, block, n});
  if (found == g_models.end()) {
    return std::nullopt;
  }
  return found->second;
}

const std::vector<AddonBrand>& WheelBrands() { return g_brands; }

void AddBrandLogos() {
  for (AddonBrand& brand : g_brands) {
    brand.logo_added.reset();
    if (brand.logo_file.empty()) {
      continue;
    }
    brand.logo_added = texture_library::Append(kTuningMovieFile, 0, brand.logo_file,
                                               "wheel brand " + brand.key + " logo (package " + brand.package + ")");
    if (!brand.logo_added) {
      SBX_LOG_WARN("wheels: brand {}: its logo can't be used; {}", brand.key,
                   brand.logo > 0 ? "its Logo brand's is shown" : "no logo is shown");
    }
  }
}

std::optional<int32_t> OwnLogoEntry(const AddonBrand& brand) {
  if (!brand.logo_added) {
    return std::nullopt;
  }
  const std::optional<uint32_t> number = texture_library::AppendedIndex(*brand.logo_added);
  if (!number) {
    return std::nullopt;
  }
  return int32_t(*number);
}

std::optional<int32_t> WheelFrom(int32_t number) {
  const PartDef* wheel = number >= launcher::parts::kStockWheels ? PartAt(-1, Kind::kFrontWheel, number) : nullptr;
  return wheel ? std::optional<int32_t>(wheel->from) : std::nullopt;
}

std::optional<int32_t> WheelModel(int32_t number) {
  const PartDef* wheel = number >= launcher::parts::kStockWheels ? PartAt(-1, Kind::kFrontWheel, number) : nullptr;
  if (!wheel) {
    return std::nullopt;
  }
  return launcher::parts::kStockWheelModels + (wheel->level - launcher::parts::kStockWheels);
}

bool WheelFiles(int32_t model, uint32_t& texture, uint32_t& set_a, uint32_t& set_b) {
  if (g_empty || model < launcher::parts::kStockWheelModels) {
    return false;
  }
  const PartDef* wheel =
      PartAt(-1, Kind::kFrontWheel, launcher::parts::kStockWheels + model - launcher::parts::kStockWheelModels);
  if (!wheel) {
    return false;
  }
  const auto id = [&](char set) {
    return new_content::Assets().IdOf("WHEELS/" + wheel->key + "/" + set);
  };
  const std::optional<uint32_t> t = id('T'), a = id('A'), b = id('B');
  if (!t || !a || !b) {
    return false;
  }
  texture = *t;
  set_a = *a;
  set_b = *b;
  return true;
}

uint64_t StockChangesHash() { return g_catalog.edits_hash; }

bool HasGameplayPart(int32_t car_id, const CarSetup& setup) {
  if (g_empty) {
    return false;
  }
  for (size_t k = 0; k < parts::kKinds; ++k) {
    const PartDef* part = PartAt(car_id, Kind(k), LevelIn(setup, Kind(k)));
    if (part && part->gameplay) {
      return true;
    }
  }
  return false;
}

bool SelectedCarHasGameplayPart() {
  if (g_empty) {
    return false;
  }
  namespace saves = launcher::car_saves;
  const uint8_t* save = reinterpret_cast<const uint8_t*>(SaveDataOf(0));
  if (!save) {
    return false;
  }
  auto be16 = [&](uint32_t at) { return int16_t(uint16_t(save[at] << 8 | save[at + 1])); };
  auto be32 = [&](uint32_t at) {
    return uint32_t(save[at]) << 24 | uint32_t(save[at + 1]) << 16 | uint32_t(save[at + 2]) << 8 | save[at + 3];
  };
  // The selected place in the garage list, then its slot.
  const uint32_t selected = be32(saves::kGarageSelected);
  int32_t node = be16(saves::kGarageHead);
  for (uint32_t place = 0; node >= 0 && node < int32_t(saves::kGarageSlots) && place <= selected; ++place) {
    if (place == selected) {
      const int16_t slot = be16(saves::kGarageList + 4 * uint32_t(node) + 2);
      if (slot < 0 || slot >= int16_t(saves::kGarageSlots)) {
        return false;
      }
      const uint32_t car = saves::kGarageCars + saves::kSavedCarBytes * uint32_t(slot);
      const int32_t id = int32_t(be32(car + saves::kSavedCarId));
      return HasGameplayPart(id, *reinterpret_cast<const CarSetup*>(save + car + saves::kSavedCarSetup));
    }
    node = be16(saves::kGarageList + 4 * uint32_t(node));
  }
  return false;
}

int32_t PriceOf(const PartDef& part, int32_t car_value, double stock_share) {
  if (part.price.set && part.price.flat) {
    return int32_t(part.price.value);
  }
  const double share = part.price.set ? part.price.value : stock_share;
  return int32_t(double(car_value) * share);
}

bool Owns(uint32_t slot, Kind kind, std::string_view key) {
  std::lock_guard lock(g_mutex);
  const auto found = g_owned.find(slot);
  return found != g_owned.end() && found->second.count({kind, std::string(key)}) != 0;
}

void SetOwned(uint32_t slot, Kind kind, std::string_view key, bool owned) {
  std::lock_guard lock(g_mutex);
  if (owned) {
    g_owned[slot].insert({kind, std::string(key)});
  } else {
    g_owned[slot].erase({kind, std::string(key)});
  }
}

std::vector<launcher::parts::ParkedPart>& Parked() { return g_parked; }

void ClearOwned() {
  std::lock_guard lock(g_mutex);
  g_owned.clear();
}

std::vector<std::pair<Kind, std::string>> OwnedOf(uint32_t slot) {
  std::lock_guard lock(g_mutex);
  std::vector<std::pair<Kind, std::string>> out;
  const auto found = g_owned.find(slot);
  if (found != g_owned.end()) {
    out.assign(found->second.begin(), found->second.end());
  }
  return out;
}

}  // namespace game::part_catalog
