// Addon cars in saves and replays, as plain bytes (no guest memory): the
// engine's hooks (hooks/car_sidecar.h) and the tests use them.
//
// The sidecar save: the stock save (TXR_DATA_1, 129,200 bytes) is written
// with no addon content, so the original game and the other disc's build read
// it as a stock save; the addon content goes to a sidecar file beside it in
// the same content package (TXR_DATA_1.SBX), keyed by car key:
//   - addon garage cars: their 1,964-byte record, list place and whether
//     selected; the stock file's list leaves them out (slot freed and zeroed,
//     the selection moved to a stock car);
//   - the last results' and course records' entries with an addon car: the
//     stock file has the base car's id there, the sidecar the key;
//   - addon unlocks by key (the stock unlock bits 72-95 stay 0).
// Reading puts back what it can: garage cars whose key is installed (where
// the garage has room), the results and records only while the stock file is
// the one the sidecar was written with (its hash). Cars whose key isn't
// installed are parked: kept in the sidecar, untouched, until the addon is.
//
// Replays: the replay file keeps the base car's id; a small key file beside it
// (the replay's file name + ".SBX") lists the racers with addon cars. A replay
// whose addon car isn't installed (or isn't the same car) doesn't load.

#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace launcher::car_saves {

inline constexpr uint32_t kSaveBytes = 129200;
inline constexpr char kSidecarSuffix[] = ".SBX";

// Save offsets (game/save_data.h; the engine checks them against its structs).
inline constexpr uint32_t kResultCount = 4996;   // i32: the last results' count
inline constexpr uint32_t kResultCarIds = 5040;  // + 48 x k (k 0-14): ResultRecord::car_id
inline constexpr uint32_t kResultBytes = 48;
inline constexpr uint32_t kResults = 15;
inline constexpr uint32_t kGarageList = 6120;    // 50 nodes (next, slot: i16 each)
inline constexpr uint32_t kGarageFreeHead = 6320;
inline constexpr uint32_t kGarageHead = 6324;
inline constexpr uint32_t kGarageCount = 6328;
inline constexpr uint32_t kGarageCars = 6332;    // 50 x 1,964
inline constexpr uint32_t kSavedCarBytes = 1964;
inline constexpr uint32_t kSavedCarId = 12;      // the car object's id, in the record
inline constexpr uint32_t kGarageSlots = 50;
inline constexpr uint32_t kGarageSelected = 104536;
inline constexpr uint32_t kRecordCarIds = 119980;  // + 408 x r + 28 x e (r 0-21, e 0-9)
inline constexpr uint32_t kRecordBytes = 408, kRecordEntryBytes = 28, kRecordGroups = 22, kRecordEntries = 10;

// What an id is to the installed addon cars.
struct Resolver {
  // An addon id's key, content hash and base car id; false for any other id.
  std::function<bool(int32_t id, std::string& key, uint64_t& hash, int32_t& base_id)> addon_of;
  // An installed key's id, or -1.
  std::function<int32_t(const std::string& key)> id_of;
  // An installed key's content hash (replays need the same car).
  std::function<uint64_t(const std::string& key)> hash_of;
};

struct SidecarCar {
  std::string key;
  uint64_t hash = 0;
  uint32_t place = 0;  // in the garage list
  bool selected = false;
  std::vector<uint8_t> record;  // the 1,964 bytes, its id word as the live save had it
};

// An entry of the last results (index k) or course records (r x 10 + e).
struct SidecarRef {
  uint32_t index = 0;
  std::string key;
  uint64_t hash = 0;
};

struct SidecarUnlock {
  std::string key;
  bool unlocked = false;
};

struct Sidecar {
  uint64_t stock_hash = 0;  // the stock file written with it
  std::vector<SidecarCar> cars;
  std::vector<SidecarRef> results, records;
  std::vector<SidecarUnlock> unlocks;
  bool empty() const { return cars.empty() && results.empty() && records.empty() && unlocks.empty(); }
};

uint64_t StockHash(std::span<const uint8_t> save);

std::vector<uint8_t> WriteSidecar(const Sidecar& sidecar);
bool ReadSidecar(std::span<const uint8_t> bytes, Sidecar& sidecar, std::string& error);

// The stock file for the live save: `stock` a copy of `live` with the addon
// content taken out, `sidecar` that content (and the cars in `parked`, kept
// as they are), its stock_hash the stock file's. `sidecar.unlocks` is left to
// the caller.
void SplitSave(std::span<const uint8_t> live, const Resolver& resolver, const Sidecar& parked,
               std::vector<uint8_t>& stock, Sidecar& sidecar);

struct MergeReport {
  uint32_t cars = 0, results = 0, records = 0;  // put back
  uint32_t parked = 0;                           // cars kept for a missing addon
  uint32_t no_room = 0;                          // cars parked: the garage was full
  bool stock_changed = false;                    // results and records dropped
};
// `save` (the stock file as read) with the sidecar's content put back; what
// can't come back in `parked`.
void MergeSave(std::span<uint8_t> save, const Sidecar& sidecar, const Resolver& resolver, Sidecar& parked,
               MergeReport& report);

// --- Replays ---

// Replay offsets (game/replay_snapshots.h): the header's four racers' cars and
// each of the 113 racers' car id.
inline constexpr uint32_t kReplayBytes = 1334880;
inline constexpr uint32_t kReplayHeaderCars = 12;
inline constexpr uint32_t kReplayRacerCars = 120;  // + 1,904 x n
inline constexpr uint32_t kReplayRacerBytes = 1904;
inline constexpr uint32_t kReplayRacers = 113;
inline constexpr uint32_t kReplayHeaderKey = 1000;  // a key's racer for the header's car k: 1000 + k

struct ReplayKey {
  uint32_t racer = 0;  // the replay's racer index (1000 + k: the header's k-th car)
  std::string key;
  uint64_t hash = 0;
};
std::vector<uint8_t> WriteReplayKeys(const std::vector<ReplayKey>& keys);
bool ReadReplayKeys(std::span<const uint8_t> bytes, std::vector<ReplayKey>& keys, std::string& error);

// The replay file for a live replay: addon cars as their base car, and their keys.
void SplitReplay(std::span<const uint8_t> live, const Resolver& resolver, std::vector<uint8_t>& stock,
                 std::vector<ReplayKey>& keys);
// The keys' cars put back as this PC's ids. False (nothing changed) when a
// key isn't installed or its content hash differs (a different car would
// play the inputs differently): `missing` names it.
bool MergeReplay(std::span<uint8_t> replay, const std::vector<ReplayKey>& keys, const Resolver& resolver,
                 std::string& missing);

}  // namespace launcher::car_saves
