#include "launcher/profiles.h"

#include "launcher/paths.h"
#include "launcher/settings_files.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstdint>
#include <fstream>
#include <set>
#include <sstream>
#include <system_error>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#else
#include <pwd.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace launcher::profiles {

namespace {

namespace fs = std::filesystem;

constexpr char kDataFolderName[] = "SBX PC";
constexpr char kEngineSaveFolderName[] = "Shutokou Battle X";
constexpr char kPortableSaveFolderName[] = "Saves";
constexpr char kSettingsFile[] = "sbx.toml";
constexpr char kSaves[] = "saves";
constexpr char kAchievements[] = "achievements";
// The engine's unlocks file: system/achievements.h's title id.
constexpr char kUnlocksFile[] = "474507D1.toml";

const char* kLauncherHeader[] = {"# The launcher's own settings."};
const char* kProfileHeader[] = {
    "# Shutoko Battle X settings of this profile, read over the PC's at every start.",
    "# Written by the Save button in the F4 menu and by the launcher.",
};

#ifndef _WIN32
fs::path XdgDataHome() {
  if (const char* data = std::getenv("XDG_DATA_HOME"); data && *data) {
    return data;
  }
  if (const char* home = std::getenv("HOME"); home && *home) {
    return fs::path(home) / ".local" / "share";
  }
  const passwd* user = getpwuid(getuid());
  return fs::path(user ? user->pw_dir : ".") / ".local" / "share";
}
#else
fs::path KnownFolder(const KNOWNFOLDERID& id) {
  fs::path folder;
  PWSTR path = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path))) {
    folder = path;
  }
  CoTaskMemFree(path);
  return folder;
}
#endif

bool Inside(const fs::path& path, const fs::path& folder) {
  const fs::path relative = path.lexically_normal().lexically_relative(folder.lexically_normal());
  return !relative.empty() && *relative.begin() != "..";
}

bool CheckNew(const fs::path& location, const std::string& name, std::string& error) {
  if (!ValidName(name) || EngineEntry(name)) {
    error = "\"" + name + "\" can't be a profile name";
    return false;
  }
  std::error_code ec;
  if (fs::exists(location / PathFromUtf8(name), ec)) {
    error = "\"" + name + "\" already exists in " + Utf8(location);
    return false;
  }
  return true;
}

bool SameFile(const fs::path& a, const fs::path& b) {
  std::error_code ec;
  if (fs::file_size(a, ec) != fs::file_size(b, ec) || ec) {
    return false;
  }
  std::ifstream in_a(a, std::ios::binary), in_b(b, std::ios::binary);
  char buffer_a[65536], buffer_b[65536];
  while (in_a && in_b) {
    in_a.read(buffer_a, sizeof(buffer_a));
    in_b.read(buffer_b, sizeof(buffer_b));
    if (in_a.gcount() != in_b.gcount() ||
        !std::equal(buffer_a, buffer_a + in_a.gcount(), buffer_b)) {
      return false;
    }
  }
  return in_a.eof() && in_b.eof();
}

// Every file and folder in `source` is in `copy` with the same bytes, and
// `copy` has nothing more.
bool SameTree(const fs::path& source, const fs::path& copy) {
  std::error_code ec;
  size_t count = 0;
  for (auto it = fs::recursive_directory_iterator(source, ec); it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    if (ec) {
      return false;
    }
    ++count;
    const fs::path other = copy / it->path().lexically_relative(source);
    if (it->is_directory(ec) ? !fs::is_directory(other, ec) : !SameFile(it->path(), other)) {
      return false;
    }
  }
  size_t copied = 0;
  for (auto it = fs::recursive_directory_iterator(copy, ec); it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    if (ec) {
      return false;
    }
    ++copied;
  }
  return !ec && copied == count;
}

// The engine's entries at the top of `location` (EngineEntry folders), in
// name order.
std::vector<fs::path> EngineEntries(const fs::path& location) {
  std::vector<fs::path> entries;
  std::error_code ec;
  for (auto it = fs::directory_iterator(location, ec); !ec && it != fs::directory_iterator();
       it.increment(ec)) {
    std::error_code item_ec;
    if (it->is_directory(item_ec) && EngineEntry(Utf8(it->path().filename()))) {
      entries.push_back(it->path());
    }
  }
  std::sort(entries.begin(), entries.end());
  return entries;
}

// Where an engine entry goes in a profile.
fs::path EntryInProfile(const fs::path& profile, const fs::path& entry) {
  return entry.filename() == kAchievements ? profile / kAchievements : profile / kSaves / entry.filename();
}

// A copied profile isn't in use: the source's .in_use stays behind.
void DropInUse(const fs::path& profile) {
  std::error_code ec;
  fs::remove(profile / kInUseFile, ec);
}

bool CheckFree(const fs::path& location, const std::string& name, std::string& error) {
  if (InUse(location / PathFromUtf8(name))) {
    error = "the game is running with the profile " + name;
    return false;
  }
  return true;
}

// Copies `source` to `target` (not there yet) and checks the copy; a copy
// that fails or differs is removed.
bool CopyChecked(const fs::path& source, const fs::path& target, std::string& error) {
  std::error_code ec;
  fs::copy(source, target, fs::copy_options::recursive, ec);
  if (!ec && SameTree(source, target)) {
    return true;
  }
  error = "can't copy " + Utf8(source) + " to " + Utf8(target) + (ec ? ": " + ec.message() : ": the copy differs");
  std::error_code gone;
  fs::remove_all(target, gone);
  return false;
}

}  // namespace

bool Portable(const fs::path& launcher_folder) {
  std::error_code ec;
  return fs::is_regular_file(launcher_folder / kPortableMarker, ec);
}

bool SetPortable(const fs::path& launcher_folder, bool portable, std::string& error) {
  const fs::path marker = launcher_folder / kPortableMarker;
  std::error_code ec;
  if (portable) {
    std::ofstream out(marker, std::ios::binary | std::ios::app);
    if (!out) {
      error = "can't write " + Utf8(marker);
      return false;
    }
    return true;
  }
  fs::remove(marker, ec);
  if (ec) {
    error = "can't remove " + Utf8(marker) + ": " + ec.message();
    return false;
  }
  return true;
}

fs::path UserDataFolder() {
#ifdef _WIN32
  return KnownFolder(FOLDERID_RoamingAppData) / kDataFolderName;
#else
  return XdgDataHome() / kDataFolderName;
#endif
}

fs::path DataFolder(const fs::path& launcher_folder) {
  return Portable(launcher_folder) ? launcher_folder : UserDataFolder();
}

fs::path EngineDefaultSaveFolder() {
#ifdef _WIN32
  return KnownFolder(FOLDERID_Documents) / kEngineSaveFolderName;
#else
  return XdgDataHome() / kEngineSaveFolderName;
#endif
}

fs::path DefaultSaveLocation(const fs::path& launcher_folder) {
  return Portable(launcher_folder) ? launcher_folder / kPortableSaveFolderName : EngineDefaultSaveFolder();
}

fs::path SaveLocation(const fs::path& data_folder, const fs::path& launcher_folder) {
  const auto values = settings_files::Read(data_folder / "launcher.toml");
  const auto it = values.find("save_location");
  if (it == values.end() || it->second.empty()) {
    return DefaultSaveLocation(launcher_folder);
  }
  const fs::path location = PathFromUtf8(it->second);
  return location.is_absolute() ? location : (data_folder / location).lexically_normal();
}

bool SetSaveLocation(const fs::path& data_folder, const fs::path& location, std::string& error) {
  settings_files::Change change;
  change.name = "save_location";
  change.section = "Launcher";
  if (location.empty()) {
    change.remove = true;
  } else {
    // Inside the data folder (a portable one): relative, so it moves with it.
    const fs::path stored = Inside(location, data_folder)
                                ? location.lexically_normal().lexically_relative(data_folder.lexically_normal())
                                : location;
    change.value = settings_files::TomlValue("string", GenericUtf8(stored));
  }
  return settings_files::Write(data_folder / "launcher.toml", {change}, kLauncherHeader, error);
}

bool ValidName(std::string_view name) {
  if (name.empty() || name.size() > 64 || name == "." || name == ".." || name.front() == ' ' ||
      name.back() == ' ' || name.back() == '.') {
    return false;
  }
  for (char c : name) {
    if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) {
      return false;
    }
  }
  return true;
}

bool EngineEntry(std::string_view name) {
  if (name == kAchievements) {
    return true;
  }
  return name.size() == 16 && std::all_of(name.begin(), name.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
         });
}

std::vector<std::string> List(const fs::path& location) {
  std::vector<std::string> names;
  std::error_code ec;
  for (auto it = fs::directory_iterator(location, ec); !ec && it != fs::directory_iterator();
       it.increment(ec)) {
    const std::string name = Utf8(it->path().filename());
    std::error_code item_ec;
    if (it->is_directory(item_ec) && !EngineEntry(name) &&
        (fs::is_regular_file(it->path() / kSettingsFile, item_ec) || fs::is_directory(it->path() / kSaves, item_ec))) {
      names.push_back(name);
    }
  }
  std::sort(names.begin(), names.end());
  return names;
}

bool EnsureDefault(const fs::path& location, const Log& log, std::string& error) {
  error.clear();
  if (!List(location).empty()) {
    return false;
  }
  const fs::path profile = location / kDefaultName;
  // What the engine wrote here without a profile, and where each goes.
  std::vector<std::pair<fs::path, fs::path>> moves;
  for (const fs::path& entry : EngineEntries(location)) {
    moves.emplace_back(entry, EntryInProfile(profile, entry));
  }
  std::error_code ec;
  if (!Create(location, kDefaultName, error)) {
    return false;
  }
  for (size_t i = 0; i < moves.size(); ++i) {
    fs::rename(moves[i].first, moves[i].second, ec);
    if (!ec) {
      log("Moved " + Utf8(moves[i].first) + " to " + Utf8(moves[i].second) + ".");
      continue;
    }
    error = "can't move " + Utf8(moves[i].first) + " into the profile " + kDefaultName + ": " + ec.message();
    // Back as it was; the new profile goes only when everything is back.
    bool undone = true;
    while (i-- > 0) {
      std::error_code back;
      fs::rename(moves[i].second, moves[i].first, back);
      if (back) {
        undone = false;
        error += "; " + Utf8(moves[i].second) + " couldn't be moved back: " + back.message();
      } else {
        log("Moved " + Utf8(moves[i].second) + " back to " + Utf8(moves[i].first) + ".");
      }
    }
    if (undone) {
      fs::remove(profile / kSettingsFile, ec);
      fs::remove(profile / kSaves, ec);
      fs::remove(profile, ec);
    }
    return false;
  }
  return true;
}

bool Create(const fs::path& location, const std::string& name, std::string& error) {
  if (!CheckNew(location, name, error)) {
    return false;
  }
  const fs::path profile = location / PathFromUtf8(name);
  std::error_code ec;
  fs::create_directories(profile / kSaves, ec);
  if (ec) {
    error = "can't make " + Utf8(profile) + ": " + ec.message();
    return false;
  }
  return settings_files::Write(profile / kSettingsFile, {}, kProfileHeader, error);
}

bool Rename(const fs::path& location, const std::string& from, const std::string& to, std::string& error) {
  if (from == to) {
    return true;
  }
  if (!CheckFree(location, from, error) || !CheckNew(location, to, error)) {
    return false;
  }
  std::error_code ec;
  fs::rename(location / PathFromUtf8(from), location / PathFromUtf8(to), ec);
  if (ec) {
    error = "can't rename " + from + ": " + ec.message();
    return false;
  }
  return true;
}

bool Copy(const fs::path& location, const std::string& from, const std::string& to, std::string& error) {
  if (!CheckNew(location, to, error)) {
    return false;
  }
  const fs::path copy = location / PathFromUtf8(to);
  std::error_code ec;
  fs::copy(location / PathFromUtf8(from), copy, fs::copy_options::recursive, ec);
  if (ec) {
    error = "can't copy " + from + ": " + ec.message();
    fs::remove_all(copy, ec);
    return false;
  }
  DropInUse(copy);
  return true;
}

bool Delete(const fs::path& location, const std::string& name, std::string& error) {
  const std::vector<std::string> names = List(location);
  if (!ValidName(name) || std::find(names.begin(), names.end(), name) == names.end()) {
    error = "\"" + name + "\" isn't a profile";
    return false;
  }
  if (!CheckFree(location, name, error)) {
    return false;
  }
  std::error_code ec;
  fs::remove_all(location / PathFromUtf8(name), ec);
  if (ec) {
    error = "can't delete " + name + ": " + ec.message();
    return false;
  }
  return true;
}

std::vector<std::string> Clashes(const fs::path& from, const fs::path& to) {
  std::vector<std::string> clashes;
  for (const std::string& name : List(from)) {
    std::error_code ec;
    if (fs::exists(to / PathFromUtf8(name), ec)) {
      clashes.push_back(name);
    }
  }
  return clashes;
}

bool MoveProfiles(const fs::path& from, const fs::path& to, const Log& log, std::string& error) {
  error.clear();
  std::error_code ec;
  if (fs::equivalent(from, to, ec)) {
    return true;
  }
  const std::vector<std::string> names = List(from);
  for (const std::string& name : names) {
    if (Inside(to, from / PathFromUtf8(name)) || to.lexically_normal() == (from / PathFromUtf8(name)).lexically_normal()) {
      error = Utf8(to) + " is inside the profile " + name;
      return false;
    }
    if (!CheckFree(from, name, error)) {
      return false;
    }
  }
  if (const std::vector<std::string> clashes = Clashes(from, to); !clashes.empty()) {
    error = Utf8(to) + " already has a folder named " + clashes.front();
    return false;
  }
  fs::create_directories(to, ec);
  if (ec) {
    error = "can't make " + Utf8(to) + ": " + ec.message();
    return false;
  }
  std::vector<std::string> renamed, copied;
  auto undo = [&] {
    for (const std::string& name : renamed) {
      std::error_code back;
      fs::rename(to / PathFromUtf8(name), from / PathFromUtf8(name), back);
      if (back) {
        error += "; " + name + " couldn't be moved back from " + Utf8(to) + ": " + back.message();
      }
    }
    for (const std::string& name : copied) {
      std::error_code gone;
      fs::remove_all(to / PathFromUtf8(name), gone);
    }
  };
  for (const std::string& name : names) {
    const fs::path source = from / PathFromUtf8(name);
    const fs::path target = to / PathFromUtf8(name);
    fs::rename(source, target, ec);
    if (!ec) {
      renamed.push_back(name);
      continue;
    }
    // Another drive: a copy, checked against its source.
    log("Copying the profile " + name + " to " + Utf8(to) + "...");
    fs::copy(source, target, fs::copy_options::recursive, ec);
    const bool same = !ec && SameTree(source, target);
    if (ec || !same) {
      error = "can't copy the profile " + name + " to " + Utf8(to) + (ec ? ": " + ec.message() : ": the copy differs");
      std::error_code gone;
      fs::remove_all(target, gone);
      undo();
      return false;
    }
    copied.push_back(name);
  }
  // Everything is in place: the copies' sources go.
  for (const std::string& name : copied) {
    fs::remove_all(from / PathFromUtf8(name), ec);
    if (ec) {
      log("The profile " + name + " is moved, but " + Utf8(from / PathFromUtf8(name)) +
          " couldn't be deleted: " + ec.message());
    }
  }
  for (const std::string& name : names) {
    log("Moved the profile " + name + " to " + Utf8(to / PathFromUtf8(name)) + ".");
  }
  return true;
}

ImportPlan PlanImport(const fs::path& from, const fs::path& to) {
  ImportPlan plan;
  std::error_code ec;
  if (!fs::is_directory(from, ec) || fs::equivalent(from, to, ec) ||
      from.lexically_normal() == to.lexically_normal()) {
    return plan;
  }
  for (const std::string& name : List(from)) {
    const fs::path source = from / PathFromUtf8(name);
    const bool taken = fs::exists(to / PathFromUtf8(name), ec) || Inside(to, source);
    (taken ? plan.skipped : plan.profiles).push_back(name);
  }
  if (!EngineEntries(from).empty()) {
    const bool taken = fs::exists(to / kDefaultName, ec) ||
                       std::find(plan.profiles.begin(), plan.profiles.end(), kDefaultName) != plan.profiles.end();
    if (taken) {
      plan.skipped.push_back(std::string(kDefaultName) + " (the saves without a profile)");
    } else {
      plan.loose = kDefaultName;
    }
  }
  return plan;
}

bool ImportSaves(const fs::path& from, const fs::path& to, const ImportPlan& plan, const Log& log,
                 std::string& error) {
  error.clear();
  std::error_code ec;
  fs::create_directories(to, ec);
  if (ec) {
    error = "can't make " + Utf8(to) + ": " + ec.message();
    return false;
  }
  for (const std::string& name : plan.profiles) {
    const fs::path target = to / PathFromUtf8(name);
    if (fs::exists(target, ec)) {
      log("Not copied: " + Utf8(target) + " is there already.");
      continue;
    }
    log("Copying the profile " + name + " to " + Utf8(to) + "...");
    if (!CopyChecked(from / PathFromUtf8(name), target, error)) {
      return false;
    }
    DropInUse(target);
    log("Copied the profile " + name + " to " + Utf8(target) + ".");
  }
  if (plan.loose.empty()) {
    return true;
  }
  if (!Create(to, plan.loose, error)) {
    return false;
  }
  const fs::path profile = to / PathFromUtf8(plan.loose);
  for (const fs::path& entry : EngineEntries(from)) {
    if (!CopyChecked(entry, EntryInProfile(profile, entry), error)) {
      fs::remove_all(profile, ec);
      return false;
    }
  }
  log("Copied the saves without a profile in " + Utf8(from) + " to the profile " + plan.loose + ".");
  return true;
}

bool ProcessRunning(long long pid) {
  if (pid <= 0) {
    return false;
  }
#ifdef _WIN32
  if (pid > MAXDWORD) {
    return false;
  }
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
  if (!process) {
    // There, but not ours to look at.
    return GetLastError() == ERROR_ACCESS_DENIED;
  }
  DWORD code = 0;
  const bool running = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
  CloseHandle(process);
  return running;
#else
  if (pid > INT_MAX) {
    return false;
  }
  return kill(pid_t(pid), 0) == 0 || errno == EPERM;
#endif
}

bool InUse(const fs::path& profile) {
  std::ifstream in(profile / kInUseFile, std::ios::binary);
  std::string text;
  if (!in || !std::getline(in, text)) {
    return false;
  }
  char* end = nullptr;
  const long long pid = std::strtoll(text.c_str(), &end, 10);
  return end != text.c_str() && ProcessRunning(pid);
}

std::vector<std::string> InUseList(const fs::path& location) {
  std::vector<std::string> names;
  for (const std::string& name : List(location)) {
    if (InUse(location / PathFromUtf8(name))) {
      names.push_back(name);
    }
  }
  return names;
}

int UnlockCount(const fs::path& profile) {
  // system/achievements.cpp's ParseUnlocks: [unlocked.<id>] tables, or the
  // older unlocked = [ids] list, perhaps over several lines.
  std::ifstream in(profile / kAchievements / kUnlocksFile, std::ios::binary);
  std::set<uint32_t> ids;
  std::string line;
  bool in_list = false;
  while (std::getline(in, line)) {
    line = line.substr(0, line.find('#'));
    const size_t start = line.find_first_not_of(" \t\r");
    if (start == std::string::npos) {
      continue;
    }
    line.erase(0, start);
    if (in_list || (line.rfind("unlocked", 0) == 0 && line.find('=') != std::string::npos &&
                    line.find('[') != std::string::npos)) {
      std::string values = in_list ? line : line.substr(line.find('[') + 1);
      in_list = values.find(']') == std::string::npos;
      std::replace(values.begin(), values.end(), ',', ' ');
      std::replace(values.begin(), values.end(), ']', ' ');
      std::istringstream numbers(values);
      std::string number;
      while (numbers >> number) {
        if (const uint32_t id = uint32_t(std::strtoul(number.c_str(), nullptr, 0))) {
          ids.insert(id);
        }
      }
    } else if (line.rfind("[unlocked.", 0) == 0) {
      ids.insert(uint32_t(std::strtoul(line.c_str() + 10, nullptr, 10)));
    }
  }
  return int(ids.size());
}

std::string Selected(const fs::path& data_folder) {
  const auto values = settings_files::Read(data_folder / "launcher.toml");
  const auto it = values.find("profile");
  return it != values.end() ? it->second : std::string();
}

bool SetSelected(const fs::path& data_folder, const std::string& name, std::string& error) {
  settings_files::Change change;
  change.name = "profile";
  change.value = settings_files::TomlValue("string", name);
  change.section = "Launcher";
  return settings_files::Write(data_folder / "launcher.toml", {change}, kLauncherHeader, error);
}

}  // namespace launcher::profiles
