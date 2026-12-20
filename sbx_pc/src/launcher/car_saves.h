// Addon cars and parts in saves and replays, as plain bytes (no guest memory):
// the engine's hooks (hooks/car_sidecar.h) and the tests use them.
//
// The rule: the stock save (TXR_DATA_1, 129,200 bytes) stays a save the
// original game reads on the console or Xenia at all times. Only stock car
// ids, stock part levels and the stock layout go in it; everything SBX adds
// goes to a sidecar file beside it in the same content package
// (TXR_DATA_1.SBX), by key (CheckStockSave checks a stock file):
//   - addon garage cars: their 1,964-byte record, list place and whether
//     selected; the stock file keeps the slot with a stand-in, the game's
//     default car (kStandInCar: id 0, the RX-7, the id Car::Clear gives) on
//     the record's set-up, so the garage list, its count and the selection
//     are the live ones;
//   - addon parts: a fitted addon part is level 0 (the stock part) in the
//     stock file, its key in the sidecar by garage slot and car; owned addon
//     parts the same (the stock owned bits never name one);
//   - the last results' and course records' entries with an addon car: the
//     stock file has the base car's id there, the sidecar the key;
//   - addon unlocks by key (the stock unlock bits 72-95 stay 0).
// Reading puts back what it can: an addon car whose key is installed goes
// back in its stand-in's slot while that slot still holds the stand-in as
// written (else a free slot, else parked); a part only while its slot still
// holds the same car with the stock part of that kind fitted. What can't go
// back is parked: kept in the sidecar, never deleted, and listed for the
// player (MergeReport::parked_parts) until the package is back or the player
// changes the car. The results and records only while the stock file is the
// one the sidecar was written with (its hash).
//
// Replays: the replay file keeps the base car's id and stock levels; a small
// key file beside it (the replay's file name + ".SBX") lists the racers with
// addon cars and addon parts. A replay whose addon car or gameplay part isn't
// installed (or isn't the same) doesn't load.

#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "launcher/part_addons.h"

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
inline constexpr uint32_t kSavedCarSetup = 1644;    // the car's set-up (CarSetup) in the record
inline constexpr uint32_t kSavedCarOwned = 1900;    // 15 words of owned bits
inline constexpr uint32_t kOwnedBitsUsed = 454;     // the stock bit map's groups end here
inline constexpr int32_t kStandInCar = 0;           // the stock file's stand-in for an addon car

// A part on this PC: its level for a car, and the reverse.
struct OwnedPart {
  uint8_t kind = 0;
  std::string key;
  uint64_t hash = 0;
};

// What an id is to the installed addon cars.
struct Resolver {
  // An addon id's key, content hash and base car id; false for any other id.
  std::function<bool(int32_t id, std::string& key, uint64_t& hash, int32_t& base_id)> addon_of;
  // An installed key's id, or -1.
  std::function<int32_t(const std::string& key)> id_of;
  // An installed key's content hash (replays need the same car).
  std::function<uint64_t(const std::string& key)> hash_of;
  // Addon parts (may be empty: no parts). The part at an addon `level` of
  // `kind` on `car_id` (this PC's id): its key and content hash; false for a
  // stock level.
  std::function<bool(int32_t car_id, uint8_t kind, int32_t level, std::string& key, uint64_t& hash)> part_at;
  // A part key's level on `car_id`, or -1 with `why` (not installed, another
  // version of a gameplay part). `hash` 0: any version (a cosmetic part, an
  // owned one).
  std::function<int32_t(int32_t car_id, uint8_t kind, const std::string& key, uint64_t hash, std::string& why)> level_of;
  // The addon parts the garage car in `slot` owns (parts::kSaveWideSlot: the
  // save's shared ones, the addon wheels).
  std::function<std::vector<OwnedPart>(uint32_t slot)> owned_of;
};

struct SidecarCar {
  std::string key;
  uint64_t hash = 0;
  uint32_t place = 0;  // in the garage list
  bool selected = false;
  std::vector<uint8_t> record;  // the 1,964 bytes, its id word as the live save had it
  bool stand_in = false;        // the stock file has the stand-in in its slot
  uint32_t stand_in_slot = 0;
  uint64_t stand_in_hash = 0;   // the stand-in's record as written
};

// An addon part of a garage car: fitted or owned.
struct SidecarPart {
  uint32_t slot = 0;       // the garage slot when written
  int32_t car_id = 0;      // a stock car's id (an addon car's parts go by car_key)
  std::string car_key;     // an addon car's key, else ""
  uint8_t kind = 0;        // launcher::parts::Kind
  std::string key;
  uint64_t hash = 0;
  bool owned = false;      // owned, else fitted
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
  std::vector<SidecarPart> parts;
  bool empty() const {
    return cars.empty() && results.empty() && records.empty() && unlocks.empty() && parts.empty();
  }
};

uint64_t StockHash(std::span<const uint8_t> save);

std::vector<uint8_t> WriteSidecar(const Sidecar& sidecar);
bool ReadSidecar(std::span<const uint8_t> bytes, Sidecar& sidecar, std::string& error);

// The stock file for the live save: `stock` a copy of `live` with the addon
// content taken out (addon parts to level 0, addon cars to stand-ins),
// `sidecar` that content (and the cars and parts in `parked`, kept as they
// are), its stock_hash the stock file's. `sidecar.unlocks` is left to the
// caller.
void SplitSave(std::span<const uint8_t> live, const Resolver& resolver, const Sidecar& parked,
               std::vector<uint8_t>& stock, Sidecar& sidecar);

struct MergeReport {
  uint32_t cars = 0, results = 0, records = 0;  // put back
  uint32_t parked = 0;                           // cars kept for a missing addon
  uint32_t no_room = 0;                          // cars parked: the garage was full
  uint32_t parts = 0;                            // parts put back (fitted and owned)
  bool stock_changed = false;                    // results and records dropped
  std::vector<parts::ParkedPart> parked_parts;   // every car and part parked, for the notice
  std::vector<std::pair<uint32_t, OwnedPart>> owned;  // owned addon parts by garage slot
};
// `save` (the stock file as read) with the sidecar's content put back; what
// can't come back in `parked`.
void MergeSave(std::span<uint8_t> save, const Sidecar& sidecar, const Resolver& resolver, Sidecar& parked,
               MergeReport& report);

// The player's Forget (parts::kForgetFile): each entry of `forget` dropped
// from `parked` (a parked car by its key and stand-in slot, a parked part by
// slot, kind and key) and from `listed` (the report's list); the entries
// dropped go to `applied`. Only parked content: nothing that went back.
void ForgetParked(Sidecar& parked, std::vector<parts::ParkedPart>& listed,
                  const std::vector<parts::ParkedPart>& forget, std::vector<parts::ParkedPart>& applied);

// Problems that would keep the original game from reading `save` as its own:
// a car id outside the stock ids, a part level past its kind's stock room, an
// owned bit past the stock map, a broken garage list. Empty: a stock save.
std::vector<std::string> CheckStockSave(std::span<const uint8_t> save);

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
  bool part = false;   // an addon part of the racer's car (kind, key, hash), else its car
  uint8_t kind = 0;
};
// The racer's car record (its car head, 1,880 bytes) in the replay.
inline constexpr uint32_t kReplayRacerHead = kReplayRacerCars - kSavedCarId;
std::vector<uint8_t> WriteReplayKeys(const std::vector<ReplayKey>& keys);
bool ReadReplayKeys(std::span<const uint8_t> bytes, std::vector<ReplayKey>& keys, std::string& error);

// The replay file for a live replay: addon cars as their base car, addon parts
// as level 0, and their keys.
void SplitReplay(std::span<const uint8_t> live, const Resolver& resolver, std::vector<uint8_t>& stock,
                 std::vector<ReplayKey>& keys);
// The keys' cars put back as this PC's ids and parts as this PC's levels.
// False (nothing changed) when a car or gameplay part isn't installed or its
// content hash differs (it would play the inputs differently): `missing`
// names it. A cosmetic part that's missing stays the stock part.
bool MergeReplay(std::span<uint8_t> replay, const std::vector<ReplayKey>& keys, const Resolver& resolver,
                 std::string& missing);

}  // namespace launcher::car_saves
