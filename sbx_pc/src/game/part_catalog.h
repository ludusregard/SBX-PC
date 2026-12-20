// The parts catalog: the addon parts and stock part changes mod packages add
// (launcher/part_addons.h has the format and rules; docs/parts.md the
// research and design). Built once at packages::Prepare, after the car
// registry. Per car (a stock id or an addon car's id) and kind: the addon
// parts, each at a level past the kind's stock room, in package then key
// order.
//
// Every accessor below gives the stock answer when the catalog is empty or
// the level is a stock one with no change: the native code takes the
// original's path then, so stock play is unchanged bit for bit.

#pragma once

#include "launcher/part_addons.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace guest {
struct Guest;
}
namespace launcher::mods {
struct ModSet;
}

namespace game {

struct Car;
struct CarSetup;

namespace part_catalog {

using launcher::parts::EffectRow;
using launcher::parts::Kind;
using launcher::parts::PartDef;

// The active packages' parts and changes (once).
void Build(const launcher::mods::ModSet& set);
// No addon part and no stock change: every hook is the original's.
bool Empty();

// The addon part at `level` of `kind` on `car_id`; null for a stock level.
const PartDef* PartAt(int32_t car_id, Kind kind, int32_t level);
// A part key's level on `car_id`, or -1.
int32_t LevelOf(int32_t car_id, Kind kind, std::string_view key);
// The car's addon parts of a kind, in level order (the shop's rows after the stock ones).
std::vector<const PartDef*> PartsOf(int32_t car_id, Kind kind);
// The level of `kind` on the car's set-up word.
int32_t LevelIn(const CarSetup& setup, Kind kind);

// The stock level the code that reads a level by itself (engine heat,
// blow-off, backfire, the engine bay and cooler models, sounds) sees: an
// addon part's From, else `level`.
int32_t ShownLevel(int32_t car_id, Kind kind, int32_t level);

// Vehicle::ApplyTuning's rows: for each kind fitted with an addon part or a
// changed stock level, its row; nullptr when there's none (the original's
// tables are read).
struct TuningRows {
  std::optional<EffectRow> rows[launcher::parts::kKinds];
};
const TuningRows* RowsFor(const Car& car, bool turbo);

// Car::Refresh after the spec and aero records are copied: an addon engine
// part's stage record, the curve's data points, the aero records of addon
// parts and changed stock parts.
void AfterRefresh(guest::Guest& g, Car& car);

// SceneModelRecord::FromCar: the levels SetParts reads for each aero level
// (CarSetup::aero_levels): a stock level itself, an addon part's model place
// (one of the kind's free places, served by ModelAsset) or its From.
// `block`: the car's model block.
void PartWords(int32_t car_id, uint32_t block, const CarSetup& setup, int32_t levels[11]);
// An addon body kit: the stock kit its models, doors and mirrors come from,
// and its door place; nullopt for a stock kit.
struct KitWords {
  int32_t kit = 0;    // the stock kit (1 or 2) for the tables
  int32_t doors = 0;  // parts word 6
  uint32_t flags = 0; // its record's flags
};
std::optional<KitWords> AddonKit(int32_t car_id, const CarSetup& setup, uint32_t stock_flags);

// CarModelAsset for a stock or addon block: an addon part's model file at
// its place (set a's or b's run), else nullopt.
std::optional<uint32_t> ModelAsset(uint32_t first, uint32_t per_block, uint32_t block, uint32_t index);

// The per-car stock changes' hash for the gameplay fingerprint (0 for none;
// the shared effect tables are in it as tables).
uint64_t StockChangesHash();
// A gameplay addon part is fitted (the run isn't ranked).
bool HasGameplayPart(int32_t car_id, const CarSetup& setup);
// Player 0's selected garage car (the one time attacks and online races
// run) has a gameplay addon part fitted.
bool SelectedCarHasGameplayPart();

// --- Wheels (every car's; launcher/part_addons.h, "Wheels") ---

// An addon wheel number's From wheel (its record), or nullopt for a stock one.
std::optional<int32_t> WheelFrom(int32_t number);
// An addon wheel number's model (64 on), or nullopt.
std::optional<int32_t> WheelModel(int32_t number);
// An addon wheel model's three files (texture, set a, set b), or false.
bool WheelFiles(int32_t model, uint32_t& texture, uint32_t& set_a, uint32_t& set_b);

// The addon wheel brands with a loading wheel, in the brand list after the
// stock 17 (number 17 on), by package then key. A wheel's brand key is its
// brand's number in the catalog's wheels (PartDef::brand).
struct AddonBrand {
  std::string key, package;
  int32_t logo = -1;  // the stock brand whose logo (and fallback name) it shows, -1 none
  uint32_t number = 0;
  std::filesystem::path logo_file;   // its own logo (a DDS in the package), or empty
  std::optional<size_t> logo_added;  // texture_library::Append's handle for it
};
const std::vector<AddonBrand>& WheelBrands();

// The tuning screen's UI movie file, whose textures the brand logos are.
inline constexpr uint32_t kTuningMovieFile = 22546;
// After the texture library's Scan: the brands' own logos added to the tuning
// movie's textures (shown once its pack is prepared).
void AddBrandLogos();
// An addon brand's own logo's texture entry, or nothing (none, or it couldn't
// be added: the Logo brand's or none is shown).
std::optional<int32_t> OwnLogoEntry(const AddonBrand& brand);

// --- The shop and saves ---

// A part's price: flat, or a share of `car_value`; the From level's share
// when it gives none (`stock_share`).
int32_t PriceOf(const PartDef& part, int32_t car_value, double stock_share);
// The addon parts each garage slot owns (the stock owned bits never name one).
bool Owns(uint32_t slot, Kind kind, std::string_view key);
void SetOwned(uint32_t slot, Kind kind, std::string_view key, bool owned);
std::vector<launcher::parts::ParkedPart>& Parked();
void ClearOwned();
// Every owned addon part of `slot` as the sidecar save keeps them.
std::vector<std::pair<Kind, std::string>> OwnedOf(uint32_t slot);

}  // namespace part_catalog

}  // namespace game
