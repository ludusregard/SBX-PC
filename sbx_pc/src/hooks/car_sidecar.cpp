// The sidecar save for addon cars (see car_sidecar.h).

#include "hooks/car_sidecar.h"

#include "base/log.h"
#include "game/car_registry.h"
#include "game/files.h"
#include "game/part_catalog.h"
#include "game/guest_types.h"
#include "game/save_data.h"
#include "hooks/packages.h"
#include "launcher/car_saves.h"
#include "launcher/part_addons.h"
#include "launcher/xml.h"
#include "launcher/paths.h"
#include "system/system_ui.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <span>
#include <string>
#include <system_error>

namespace {

namespace saves = launcher::car_saves;

// The save offsets the sidecar works with, checked against the save's structs.
static_assert(offsetof(game::SaveData, stats) + offsetof(game::SaveStats, records) == saves::kResultCount);
static_assert(offsetof(game::SaveData, stats) + offsetof(game::SaveStats, records) + offsetof(game::StatRecords, results) +
                  offsetof(game::ResultRecord, car_id) == saves::kResultCarIds);
static_assert(offsetof(game::SaveData, garage) == saves::kGarageList);
static_assert(offsetof(game::SaveData, garage) + offsetof(game::SaveGarage, cars) == saves::kGarageCars);
static_assert(offsetof(game::SaveData, garage) + offsetof(game::SaveGarage, selected) == saves::kGarageSelected);
static_assert(sizeof(game::SavedCar) == saves::kSavedCarBytes);
static_assert(offsetof(game::SaveData, course_records) + offsetof(game::CourseRecords, records) + 52 ==
              saves::kRecordCarIds);
static_assert(game::SaveData::kBytes == saves::kSaveBytes);

std::mutex g_mutex;
saves::Sidecar g_parked;  // what the last read couldn't put back
bool g_remind = false;    // the parked list's notice is due at the garage
// The player's Forget entries the last read dropped: taken off the forget list
// once the sidecar is written without them.
std::vector<launcher::parts::ParkedPart> g_forgotten;

saves::Resolver MakeResolver() {
  saves::Resolver r;
  r.addon_of = [](int32_t id, std::string& key, uint64_t& hash, int32_t& base_id) {
    const game::car_registry::AddonCar* car = game::car_registry::Find(id);
    if (!car) {
      return false;
    }
    key = car->key;
    hash = car->content_hash;
    base_id = car->base_id;
    return true;
  };
  r.id_of = [](const std::string& key) {
    const game::car_registry::AddonCar* car = game::car_registry::FindKey(key);
    return car ? car->id : int32_t(-1);
  };
  r.hash_of = [](const std::string& key) {
    const game::car_registry::AddonCar* car = game::car_registry::FindKey(key);
    return car ? car->content_hash : uint64_t(0);
  };
  namespace part_catalog = game::part_catalog;
  using launcher::parts::Kind;
  r.part_at = [](int32_t car_id, uint8_t kind, int32_t level, std::string& key, uint64_t& hash) {
    const launcher::parts::PartDef* part = part_catalog::PartAt(car_id, Kind(kind), level);
    if (!part) {
      return false;
    }
    key = part->key;
    hash = part->hash;
    return true;
  };
  r.level_of = [](int32_t car_id, uint8_t kind, const std::string& key, uint64_t hash, std::string& why) {
    const int32_t level = part_catalog::LevelOf(car_id, Kind(kind), key);
    if (level < 0) {
      why = "its package isn't installed; the car has the stock part until it is";
      return int32_t(-1);
    }
    const launcher::parts::PartDef* part = part_catalog::PartAt(car_id, Kind(kind), level);
    if (part && hash != 0 && part->hash != hash) {  // 0: a cosmetic part or an owned one (any version)
      why = "the installed package has another version of it; the car has the stock part until it's the same";
      return int32_t(-1);
    }
    return level;
  };
  r.owned_of = [](uint32_t slot) {
    std::vector<saves::OwnedPart> out;
    for (const auto& [kind, key] : part_catalog::OwnedOf(slot)) {
      out.push_back({uint8_t(kind), key, 0});
    }
    return out;
  };
  return r;
}

// "TXR360:\TXR_DATA_1" -> the mounted package's folder / "TXR_DATA_1.SBX".
std::filesystem::path SidecarFile(const char* path) {
  const std::string text(path);
  const size_t colon = text.find(':');
  if (colon == std::string::npos) {
    return {};
  }
  const std::filesystem::path folder = game::files::RootFolder(text.substr(0, colon));
  std::string name = text.substr(colon + 1);
  while (!name.empty() && (name[0] == '\\' || name[0] == '/')) {
    name.erase(0, 1);
  }
  if (folder.empty() || name.empty()) {
    return {};
  }
  return folder / launcher::PathFromUtf8(name + saves::kSidecarSuffix);
}

bool HaveAddonState() {
  return !game::car_registry::Cars().empty() || !g_parked.empty() || !game::car_registry::UnlockStates().empty() ||
         !game::part_catalog::Empty();
}

// The parked list for the launcher's Mods tab, beside the mod list; logged.
void PublishParked(const std::vector<launcher::parts::ParkedPart>& parked) {
  game::part_catalog::Parked() = parked;
  for (const launcher::parts::ParkedPart& p : parked) {
    SBX_LOG_WARN("parts: parked (kept in the sidecar save, not deleted): {}: {} {}: {}",
                 launcher::parts::ParkedWhere(p), p.kind, p.part, p.why);
  }
  const std::filesystem::path file = packages::ParkedListFile();
  std::error_code ec;
  if (file.empty() || (parked.empty() && !std::filesystem::exists(file, ec))) {
    return;
  }
  std::string error;
  if (!launcher::xml::WriteFile(file, launcher::parts::WriteParkedList(parked), error)) {
    SBX_LOG_ERROR("parts: couldn't write {}: {}", launcher::Utf8(file), error);
  }
}

// The player's Forget entries (the launcher's Mods tab).
std::vector<launcher::parts::ParkedPart> ReadForgetList() {
  std::vector<launcher::parts::ParkedPart> forget;
  const std::filesystem::path file = packages::ForgetListFile();
  std::error_code ec;
  if (file.empty() || !std::filesystem::exists(file, ec)) {
    return forget;
  }
  std::string text;
  if (!launcher::xml::ReadFile(file, text) || !launcher::parts::ReadForgetList(text, forget)) {
    SBX_LOG_ERROR("parts: couldn't read {}", launcher::Utf8(file));
    forget.clear();
  }
  return forget;
}

// After the sidecar is written without them: the applied Forget entries off the list.
void FinishForget() {
  if (g_forgotten.empty()) {
    return;
  }
  std::vector<launcher::parts::ParkedPart> forget = ReadForgetList();
  std::erase_if(forget, [](const launcher::parts::ParkedPart& f) {
    for (const launcher::parts::ParkedPart& done : g_forgotten) {
      if (launcher::parts::SameParked(f, done)) {
        return true;
      }
    }
    return false;
  });
  for (const launcher::parts::ParkedPart& done : g_forgotten) {
    SBX_LOG_INFO("parts: deleted from the save (the player's Delete from Save): {}: {} {}", launcher::parts::ParkedWhere(done), done.kind,
                 done.part);
  }
  g_forgotten.clear();
  const std::filesystem::path file = packages::ForgetListFile();
  std::string error;
  if (!launcher::xml::WriteFile(file, launcher::parts::WriteForgetList(forget), error)) {
    SBX_LOG_ERROR("parts: couldn't write {}: {}", launcher::Utf8(file), error);
  }
}

void ShowParkedNotice(const std::vector<launcher::parts::ParkedPart>& all) {
  // The save's shared parts (owned addon wheels, on no car) are listed in the Mods tab only.
  std::vector<launcher::parts::ParkedPart> parked;
  for (const launcher::parts::ParkedPart& p : all) {
    if (launcher::parts::NoticeLists(p)) {
      parked.push_back(p);
    }
  }
  if (parked.empty()) {
    return;
  }
  std::string text = "Kept in the save, not deleted; install the packages again or change the cars:";
  size_t shown = 0;
  for (const launcher::parts::ParkedPart& p : parked) {
    if (++shown > 4) {
      text += "\n... and " + std::to_string(parked.size() - 4) +
              " more (the launcher's Mods tab lists them all under Missing Mods Referenced By Save File)";
      break;
    }
    text += "\n" + launcher::parts::ParkedWhere(p) + ": " +
            (p.kind == "car" ? std::string("the car") : p.kind + " " + p.part) + ": " + p.why;
  }
  sbx::system_ui::ShowNotice("Missing Mods Referenced By Save File", text);
}

}  // namespace

namespace hooks::car_sidecar {

uint32_t BeforeWrite(guest::Guest& g, uint32_t data, uint32_t size, const char* path) {
  std::lock_guard lock(g_mutex);
  const std::filesystem::path file = SidecarFile(path);
  std::error_code ec;
  if (size != saves::kSaveBytes || file.empty() || (!HaveAddonState() && !std::filesystem::exists(file, ec))) {
    return data;
  }
  const std::span<const uint8_t> live(guest::At<uint8_t>(data), size);
  std::vector<uint8_t> stock;
  saves::Sidecar sidecar;
  saves::SplitSave(live, MakeResolver(), g_parked, stock, sidecar);
  for (const auto& [key, unlocked] : game::car_registry::UnlockStates()) {
    sidecar.unlocks.push_back({key, unlocked});
  }
  const std::vector<uint8_t> bytes = saves::WriteSidecar(sidecar);
  {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    if (!out) {
      SBX_LOG_ERROR("cars: couldn't write the sidecar save {}", launcher::Utf8(file));
    }
  }
  SBX_LOG_INFO("cars: sidecar save {}: {} garage cars, {} results, {} records, {} unlocks", launcher::Utf8(file),
               sidecar.cars.size(), sidecar.results.size(), sidecar.records.size(), sidecar.unlocks.size());
  FinishForget();
  if (stock == std::vector<uint8_t>(live.begin(), live.end())) {
    return data;  // no addon content in the save itself
  }
  const uint32_t copy = game::car_registry::SaveCopyAddress();
  if (copy == 0) {
    SBX_LOG_ERROR("cars: no buffer for the stock save's copy; the save is written with its addon cars");
    return data;
  }
  std::memcpy(guest::At<uint8_t>(copy), stock.data(), stock.size());
  return copy;
}

void AfterRead(guest::Guest& g, uint32_t data, uint32_t size, uint32_t read, const char* path) {
  std::lock_guard lock(g_mutex);
  if (size != saves::kSaveBytes || read != size) {
    return;
  }
  g_parked = {};
  game::car_registry::ResetUnlocks();
  const std::filesystem::path file = SidecarFile(path);
  std::ifstream in(file, std::ios::binary);
  if (file.empty() || !in) {
    return;
  }
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  saves::Sidecar sidecar;
  std::string error;
  if (!saves::ReadSidecar(bytes, sidecar, error)) {
    SBX_LOG_ERROR("cars: the sidecar save {}: {}; its addon content isn't loaded", launcher::Utf8(file), error);
    return;
  }
  saves::MergeReport report;
  saves::MergeSave(std::span<uint8_t>(guest::At<uint8_t>(data), size), sidecar, MakeResolver(), g_parked, report);
  std::vector<std::pair<std::string, bool>> unlocks;
  for (const saves::SidecarUnlock& u : sidecar.unlocks) {
    unlocks.emplace_back(u.key, u.unlocked);
  }
  game::car_registry::SetUnlockStates(unlocks);
  g_parked.unlocks.clear();  // the registry keeps them
  game::part_catalog::ClearOwned();
  for (const auto& [slot, owned] : report.owned) {
    game::part_catalog::SetOwned(slot, launcher::parts::Kind(owned.kind), owned.key, true);
  }
  for (launcher::parts::ParkedPart& p : report.parked_parts) {
    p.save = launcher::Utf8(file);
  }
  g_forgotten.clear();
  saves::ForgetParked(g_parked, report.parked_parts, ReadForgetList(), g_forgotten);
  PublishParked(report.parked_parts);
  ShowParkedNotice(report.parked_parts);
  g_remind = std::any_of(report.parked_parts.begin(), report.parked_parts.end(), launcher::parts::NoticeLists);
  SBX_LOG_INFO("cars: sidecar save {}: {} garage cars, {} results, {} records, {} parts back; {} parked (addon not "
               "installed), {} parked (garage full), {} parts parked{}",
               launcher::Utf8(file), report.cars, report.results, report.records, report.parts, report.parked,
               report.no_room, report.parked_parts.size() - report.parked - report.no_room,
               report.stock_changed ? "; the stock save changed since, so its results and records stay the base cars'"
                                    : "");
}

uint32_t BeforeReplayWrite(guest::Guest& g, uint32_t data, uint32_t size, const char* path) {
  const std::filesystem::path file = SidecarFile(path);
  std::error_code ec;
  if (size != saves::kReplayBytes || file.empty()) {
    return data;
  }
  std::vector<uint8_t> stock;
  std::vector<saves::ReplayKey> keys;
  saves::SplitReplay(std::span<const uint8_t>(guest::At<uint8_t>(data), size), MakeResolver(), stock, keys);
  // An older key file for this name is written over (empty) when the replay has no addon car.
  if (keys.empty() && !std::filesystem::exists(file, ec)) {
    return data;
  }
  const std::vector<uint8_t> bytes = saves::WriteReplayKeys(keys);
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
  if (!out) {
    SBX_LOG_ERROR("cars: couldn't write the replay's key file {}", launcher::Utf8(file));
  }
  if (keys.empty()) {
    return data;
  }
  const uint32_t copy = game::car_registry::ReplayCopyAddress();
  if (copy == 0) {
    SBX_LOG_ERROR("cars: no buffer for the replay's copy; it's written with its addon cars' ids");
    return data;
  }
  std::memcpy(guest::At<uint8_t>(copy), stock.data(), stock.size());
  SBX_LOG_INFO("cars: replay {}: {} addon car words written as their base cars", launcher::Utf8(file), keys.size());
  return copy;
}

bool AfterReplayRead(guest::Guest& g, uint32_t data, uint32_t size, uint32_t read, const char* path) {
  if (size != saves::kReplayBytes || read != size) {
    return true;
  }
  const std::filesystem::path file = SidecarFile(path);
  std::ifstream in(file, std::ios::binary);
  if (file.empty() || !in) {
    return true;
  }
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::vector<saves::ReplayKey> keys;
  std::string error, missing;
  if (!saves::ReadReplayKeys(bytes, keys, error)) {
    SBX_LOG_ERROR("cars: the replay's key file {}: {}", launcher::Utf8(file), error);
    sbx::system_ui::ShowNotice("Replay not loaded", "Its addon car list is damaged (" + error + ").");
    return false;
  }
  if (!saves::MergeReplay(std::span<uint8_t>(guest::At<uint8_t>(data), size), keys, MakeResolver(), missing)) {
    const bool installed = game::car_registry::FindKey(missing) != nullptr;
    SBX_LOG_WARN("cars: replay {} not loaded: addon car {} {}", launcher::Utf8(file), missing,
                 installed ? "is a different version" : "isn't installed");
    sbx::system_ui::ShowNotice("Replay not loaded", "It needs the addon car " + missing +
                                                        (installed ? ", as it was when the replay was recorded (this one "
                                                                     "is a different version)."
                                                                   : ", which isn't installed."));
    return false;
  }
  return true;
}

void RemindParked() {
  std::lock_guard lock(g_mutex);
  if (!g_remind) {
    return;
  }
  g_remind = false;
  ShowParkedNotice(game::part_catalog::Parked());
}

}  // namespace hooks::car_sidecar
