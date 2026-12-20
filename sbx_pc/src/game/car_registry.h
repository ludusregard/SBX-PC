// The car registry: the addon cars mod packages add (launcher/car_addons.h
// has the id layout and the package format; docs/car_ids.md the research).
// An addon car has an id from 1024 up, given by its key; its model block is
// its id. Per car the registry keeps its key, package, base stock car,
// content hash, spec record (8,432 bytes in the content arena: its package's
// spec patch over the base car's), aero records (the base's or another stock
// car's), its rows in the growable tables (game/table_refs.h: copies of the
// base car's or base block's rows unless the package gives its own), picture
// frame and unlock state.
//
// The accessors below are what native code reads a car id or model block
// through: a stock id gives what the game always gave; an addon id the
// registry's; anything else (the guard band 72-1023, a raw read past the
// stock tables) is logged once per call site.
//
// Names and models: an addon car's own text and model files are its
// package's new strings and new files by key (hooks/new_content.h; the key
// conventions at CarString and CarModelAsset); what it doesn't give is its
// base car's.

#pragma once

#include "launcher/car_addons.h"

#include <cstdint>
#include <optional>
#include <source_location>
#include <string>
#include <string_view>
#include <vector>

namespace launcher::mods {
struct ModSet;
}

namespace game {

struct CarSpec;
struct SaveData;

// --- Car ids ---

// A car id the game has a car for: stock (0-71) or a registered addon.
bool IsCarId(int32_t car_id);
bool IsAddonCar(int32_t car_id);
// A stock id itself; an addon's base car; anything else as given.
int32_t CarBaseId(int32_t car_id);
// The registered addon ids, in id order.
const std::vector<int32_t>& AddonCarIds();
// Every car id the game offers (0-71, then the addon ids), in order.
template <typename F>
void ForEachCarId(F&& f) {
  for (int32_t id = 0; id < launcher::cars::kStockCars; id++) {
    f(id);
  }
  for (int32_t id : AddonCarIds()) {
    f(id);
  }
}

// The car's unlock: a stock car's bit in the save; an addon's by key (the
// sidecar save keeps it).
bool CarUnlocked(const SaveData* save, int32_t car_id);
void UnlockCar(SaveData* save, int32_t car_id);

// A list the game fills with one entry per car has room for `room`: true
// while `count` is below it, else logs once (`list`: its name) and the car is
// left out.
bool CarListHasRoom(const char* list, uint32_t count, uint32_t room);

// --- Strings ---

// The four runs of 72 car strings: maker line, name, class, help.
enum class CarText : uint32_t { kMaker = 1647, kName = 1719, kClass = 1791, kHelp = 1863 };
// The string id of the car's text: stock `kind` + id. An addon car's: the
// new string its CAR.xml's <Names> gives, else the new string
// "car.<KEY>.maker" ("name", "class", "help"), else its base car's.
uint32_t CarString(CarText kind, int32_t car_id,
                   std::source_location where = std::source_location::current());

// --- Model blocks ---

// The block whose per-block code (wheels, emblems, sounds' variants, dial
// lights, the cut-car fixes) an addon block uses: its base car's. Any other
// block is its own (one past the stock blocks logged once per call site).
uint32_t ModelAssetBlock(uint32_t block, std::source_location where = std::source_location::current());
// A model file of the block: `first` (an id in block 0's run of set a, b or
// c: 890/11060/19925 on, `per_block` 226/197/55) + `index`, in the block's
// run. A stock block's is first + per_block x block + index. An addon block's
// is its package's new file "CARS/<KEY>/<A|B|C>/<n>" (n: the file's place in
// the block's run, 0 the body), else its base block's.
uint32_t CarModelAsset(uint32_t first, uint32_t per_block, uint32_t block, uint32_t index = 0,
                       std::source_location where = std::source_location::current());

// Logs once per call site a raw read by car id or model block past the stock
// rows that no accessor took (`what`: the table).
void LogRawCarRead(const char* what, int64_t id, std::source_location where = std::source_location::current());

namespace car_registry {

// One addon car.
struct AddonCar {
  int32_t id = 0;
  std::string key, package;
  int32_t base_id = 0;
  uint32_t base_block = 0;
  uint64_t content_hash = 0;
  bool unlocked_by_default = true;
  int32_t aero_id = 0;         // whose aero records it uses
  int32_t picture_frame = -1;  // the car lists' picture
  std::vector<launcher::cars::SpecEdit> spec;
  std::vector<launcher::cars::CarRow> rows;  // its own rows in the growable tables
  std::string name_keys[4];                  // its text's string keys: maker, name, class, help
  uint32_t spec_address = 0;  // in the content arena once the specs are built
};

// The active packages' cars get their ids (packages::Prepare, once).
void Build(const launcher::mods::ModSet& set);
const std::vector<AddonCar>& Cars();
const AddonCar* Find(int32_t id);
const AddonCar* FindKey(std::string_view key);

// The cars' rows in the growable tables, as patches merged after every
// package's (packages::PatchTables).
std::vector<launcher::TablePatch> TablePatches(const std::vector<launcher::TableSchema>& schema);
// How many of a table's last rows are the registry's (the gameplay
// fingerprint leaves them out: they only change addon cars).
uint32_t RowsIn(std::string_view table);
// A growable table's row for an index from 1024 on (an addon id or block x
// the table's rows a car + k), given the table's stock and added rows (the
// registry's are the last): nullopt when it isn't a registered car's.
std::optional<uint32_t> AddonRow(std::string_view table, uint32_t index, uint32_t stock_rows, uint32_t added_rows);

// The registry's block in the content arena (the specs, the stock save's and
// a replay's copies): its size, and where it is once placed (system/tables.cpp).
uint32_t ArenaBytes();
void SetArenaAddress(uint32_t address);
// Guest buffers for the files written without their addon cars
// (hooks/car_sidecar.h): the save's and a replay's; 0 without the arena.
uint32_t SaveCopyAddress();
uint32_t ReplayCopyAddress();

// Table 72 loaded (Params' load callback): a car spec file with more than 72
// records is cut to 72 (logged), then each addon's spec is made from its base
// car's.
uint32_t StockSpecCount(uint32_t loaded);
void BuildSpecs(uint32_t stock_specs);
// The addon's spec record; null for any other id.
CarSpec* AddonSpec(int32_t id);

// Unlocks by key (player 0's save, as the sidecar keeps them): a new game
// sets each car's default; a sidecar's entries replace them (keys not
// installed are kept for writing back).
void ResetUnlocks();
std::vector<std::pair<std::string, bool>> UnlockStates();
void SetUnlockStates(const std::vector<std::pair<std::string, bool>>& states);

}  // namespace car_registry

}  // namespace game
