// The sidecar save for addon cars (see car_sidecar.h).

#include "hooks/car_sidecar.h"

#include "base/log.h"
#include "game/car_registry.h"
#include "game/files.h"
#include "game/guest_types.h"
#include "game/save_data.h"
#include "launcher/car_saves.h"
#include "launcher/paths.h"
#include "system/system_ui.h"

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
  return !game::car_registry::Cars().empty() || !g_parked.empty() || !game::car_registry::UnlockStates().empty();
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
  SBX_LOG_INFO("cars: sidecar save {}: {} garage cars, {} results, {} records back; {} parked (addon not installed), "
               "{} parked (garage full){}",
               launcher::Utf8(file), report.cars, report.results, report.records, report.parked, report.no_room,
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

}  // namespace hooks::car_sidecar
