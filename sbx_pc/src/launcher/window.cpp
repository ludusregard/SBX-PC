// SDL3 with Dear ImGui on SDL's GPU API: a plain window in the mod
// tools' style. Tabs: Home (the games on the left, the selected one on the
// right: its discs, then language, the profile area and Play), the F4 menu's settings tabs
// (settings_page.h) and Mods; a
// log with a progress bar at the bottom. Long work runs on a worker thread.
// The text goes through text.h (LAUNCHER/LANGUAGE).

#include "launcher/window.h"

#include "launcher/achievements_page.h"
#include "launcher/engine_info.h"
#include "launcher/games.h"
#include "launcher/generated_launcher_icon.h"
#include "launcher/identify.h"
#include "launcher/install.h"
#include "launcher/loose_data.h"
#include "launcher/mods.h"
#include "launcher/part_addons.h"
#include "launcher/paths.h"
#include "launcher/profiles.h"
#include "launcher/settings_files.h"
#include "launcher/settings_page.h"
#include "launcher/table_dump.h"
#include "launcher/text.h"
#include "launcher/xml.h"

#include "base/imgui_style.h"
#include "renderer/generated_overlay_font.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace launcher {

using text::F;
using text::L;
using text::T;

namespace {

struct Shared {
  std::mutex mutex;
  std::vector<std::string> log;
  std::string current_file;
  uint64_t done = 0, total = 0;
  bool busy = false;
  bool refresh = false;  // the game list changed
  bool reload_profiles = false;  // the save location or its profiles changed
  std::map<std::string, int> running;  // engines this launcher started, by profile folder ("" none)
  std::atomic<bool> cancel{false};

  void Log(std::string line) {
    std::lock_guard lock(mutex);
    log.push_back(std::move(line));
  }
};

constexpr ImVec4 kWarning(1.0f, 0.75f, 0.3f, 1.0f);
constexpr char kGameRunning[] = "The game is running: change this when it closes.";
constexpr char kProfileRunning[] = "The game is running with this profile.";

// A button's size: `width`, or wider when its text needs it (a longer language).
ImVec2 Fit(const char* label, float width) {
  const float text = ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
  return ImVec2(std::max(width, text), 0.0f);
}

// What a file or folder picked in a dialog is for.
enum class PickFor { kInstall, kReplacement, kSaveLocation };

// The profile name dialog's job.
enum class NameFor { kNew, kRename, kCopy };

struct App {
  std::filesystem::path root;
  std::vector<GameFolder> games;
  int selected = 0;
  bool unpack_courses = false;  // Unpack takes the course archive too
  bool keep_packed = false;  // the unpacked archives' .DAT kept (loose_data.h, RemovePacked)
  Shared shared;
  std::thread worker;
  std::string picked;  // a file or folder chosen in a dialog, taken on the UI thread
  PickFor pick_for = PickFor::kInstall;
  std::mutex picked_mutex;
  std::string uninstall_disc;  // the disc the uninstall dialog is for

  // Profiles: folders in the save location.
  std::filesystem::path data_folder, location;
  std::vector<std::string> profiles;
  std::map<std::string, int> unlocks;  // achievements unlocked, by profile
  std::string profile;  // the one in use
  std::string profile_error;  // why the first start's profile wasn't made
  NameFor name_for = NameFor::kNew;
  char name[65] = "";
  // A new save location, asked about in the location dialog.
  std::filesystem::path new_location;
  bool ask_location = false;
  // Copies of the saves in another folder, offered when portable.
  std::filesystem::path import_from;
  profiles::ImportPlan import_plan;
  bool ask_import = false, import_asked = false;
  // The profiles an engine is running with (their .in_use files), read every second.
  std::vector<std::string> in_use;
  uint64_t in_use_read = 0;

  // The selected game's engine info, loaded on its own thread.
  std::thread info_worker;
  std::mutex info_mutex;
  std::filesystem::path info_folder;  // the game it's for (being) loaded
  std::optional<EngineInfo> info;
  bool info_ready = false;
  SettingsPage page;

  // The profile's achievements (Home), read again when the game,
  // profile or language changes, else every two seconds while shown.
  AchievementList achievements;
  std::string achievements_key;
  uint64_t achievements_read = 0;

  void LoadAchievements() {
    if (games.empty()) {
      achievements = {};
      return;
    }
    const GameFolder& game = games[size_t(selected)];
    const std::string language = AchievementLanguage(Language());
    const std::string key = Utf8(game.folder) + "|" + profile + "|" + language;
    const uint64_t now = SDL_GetTicks();
    if (key == achievements_key && now - achievements_read < 2000) {
      return;
    }
    achievements_key = key;
    achievements_read = now;
    const std::filesystem::path content = game.folder / PathFromUtf8(game.game.content);
    std::error_code ec;
    const std::filesystem::path addon = std::filesystem::is_directory(game.folder / "ADDON_DATA", ec)
                                            ? game.folder / "ADDON_DATA"
                                            : content / "ADDON_DATA";
    const std::filesystem::path profile_folder = ProfileFolder();
    achievements = ReadAchievements(
        content, addon,
        profile_folder.empty() ? std::filesystem::path() : profile_folder / "achievements" / "474507D1.toml",
        language);
  }
  std::string page_key;  // the game and profile the page has open

  // The game's `language` setting, which the launcher's text follows too:
  // the settings page's value, else the PC's sbx.toml (one for every
  // profile), else (no game) the launcher's own pick for this run.
  std::string language_for, file_language, own_language;
  bool own_language_picked = false;

  static std::filesystem::path PcSettingsFile(const GameFolder& game) {
    return (game.folder / PathFromUtf8(game.game.engine)).parent_path() / "sbx.toml";
  }

  bool PageOpen() const {
    return page.IsOpen() && !games.empty() && page_key == Utf8(games[size_t(selected)].folder) + "|" + profile;
  }

  std::string Language() {
    if (PageOpen()) {
      return page.SettingValue("language");
    }
    if (own_language_picked || games.empty()) {
      return own_language;
    }
    const GameFolder& game = games[size_t(selected)];
    const std::string key = Utf8(game.folder);
    if (language_for != key) {
      language_for = key;
      const std::map<std::string, std::string> values = settings_files::Read(PcSettingsFile(game));
      const auto it = values.find("language");
      file_language = it != values.end() ? it->second : std::string();
    }
    return file_language;
  }

  // Through the settings page when it's open (the setting's row shows it),
  // else straight to the PC's file; with no game only the launcher's text, for this run.
  void SetLanguage(const std::string& code) {
    if (PageOpen()) {
      page.SetValue("language", code);
      if (!page.Error().empty()) {
        shared.Log(F("Not saved: {}", page.Error()));
      }
      language_for.clear();
      return;
    }
    if (!games.empty()) {
      std::string error;
      if (!settings_files::SavePcString("language", code, PcSettingsFile(games[size_t(selected)]), error)) {
        shared.Log(F("Not saved: {}", error));
      }
      language_for.clear();
      return;
    }
    own_language = code;
    own_language_picked = true;
  }

  // The selected game's mod packages, as the engine would load them.
  mods::ModSet mod_set;
  mods::NewContent mod_content;  // the new files' and text's ids
  std::vector<TableSchema> mod_schema;
  std::string mod_error;    // the mod list didn't read
  std::string mods_folder;  // the game they're for
  int mod_selected = -1;

  // Reads the packages and the mod list again when the game changed (or `force`).
  void LoadMods(bool force) {
    if (games.empty()) {
      mod_set = {};
      mod_content = {};
      mods_folder.clear();
      return;
    }
    const GameFolder& game = games[size_t(selected)];
    if (!force && mods_folder == Utf8(game.folder)) {
      return;
    }
    mods_folder = Utf8(game.folder);
    mod_error.clear();
    mod_set = mods::Load(ModPaths(game), mod_schema, mod_error);
    mod_content = mods::AssignNewContent(mod_set);
    if (mod_selected >= int(mod_set.packages.size())) {
      mod_selected = -1;
    }
  }

  // Writes the mod list and checks the packages again.
  void SaveMods(const std::vector<mods::ListEntry>& list) {
    if (games.empty()) {
      return;
    }
    std::string error;
    const std::filesystem::path file = ModListFile(games[size_t(selected)]);
    if (!xml::WriteFile(file, mods::WriteModList(list), error)) {
      shared.Log(F("Mod list not saved: {}", error));
    }
    LoadMods(true);
  }

  void Refresh() {
    games = ListGames(root);
    if (selected >= int(games.size())) {
      selected = 0;
    }
  }

  std::filesystem::path ProfileFolder() const {
    return profile.empty() ? std::filesystem::path() : location / PathFromUtf8(profile);
  }

  // The profiles in the save location, the default one made (with the saves
  // already there moved into it) when it has none.
  void LoadProfiles() {
    data_folder = profiles::DataFolder(root);
    location = profiles::SaveLocation(data_folder, root);
    profile_error.clear();
    // Portable with no profiles yet: first the saves in the engine's own folder.
    if (!import_asked && profiles::Portable(root) && profiles::List(location).empty() &&
        AskImport(profiles::EngineDefaultSaveFolder())) {
      return;
    }
    if (profiles::EnsureDefault(location, [this](const std::string& line) { shared.Log(line); },
                                profile_error)) {
      shared.Log(F("Made the profile {} in {}.", profiles::kDefaultName, Utf8(location)));
    } else if (!profile_error.empty()) {
      shared.Log(F("No profile made: {}. Nothing was moved; the game runs without a profile.", profile_error));
    }
    ListProfiles();
    profile = profiles::Selected(data_folder);
    if (std::find(profiles.begin(), profiles.end(), profile) == profiles.end()) {
      profile = profiles.empty() ? std::string() : profiles.front();
    }
    page_key.clear();
  }

  void ListProfiles() {
    profiles = profiles::List(location);
    unlocks.clear();
    for (const std::string& name : profiles) {
      unlocks[name] = profiles::UnlockCount(location / PathFromUtf8(name));
    }
  }

  // The dialog that offers copies of what `from` has in the save location.
  // False when there's nothing to copy.
  bool AskImport(const std::filesystem::path& from) {
    import_asked = true;
    import_plan = profiles::PlanImport(from, location);
    if (import_plan.profiles.empty() && import_plan.loose.empty()) {
      return false;
    }
    import_from = from;
    ask_import = true;
    // None in use until the question is answered.
    profiles.clear();
    unlocks.clear();
    profile.clear();
    page_key.clear();
    return true;
  }

  void Import() {
    const std::filesystem::path from = import_from, to = location;
    const profiles::ImportPlan plan = import_plan;
    Run([this, from, to, plan] {
      std::string error;
      if (!profiles::ImportSaves(from, to, plan, [this](const std::string& line) { shared.Log(line); }, error)) {
        shared.Log(F("Not copied: {}", error));
      }
      std::lock_guard lock(shared.mutex);
      shared.reload_profiles = true;
    });
  }

  // Reads the .in_use files again, once a second.
  void CheckInUse() {
    const uint64_t now = SDL_GetTicks();
    if (now - in_use_read >= 1000 || in_use_read == 0) {
      in_use = profiles::InUseList(location);
      in_use_read = now ? now : 1;
    }
  }

  // The game is running with the profile: started here, or its .in_use says so.
  bool ProfileRunning(const std::string& name) {
    if (name.empty()) {
      return false;
    }
    if (std::find(in_use.begin(), in_use.end(), name) != in_use.end()) {
      return true;
    }
    std::lock_guard lock(shared.mutex);
    const auto it = shared.running.find(Utf8(location / PathFromUtf8(name)));
    return it != shared.running.end() && it->second > 0;
  }

  // The game is running at all.
  bool GameRunning() {
    if (!in_use.empty()) {
      return true;
    }
    std::lock_guard lock(shared.mutex);
    return std::any_of(shared.running.begin(), shared.running.end(), [](const auto& r) { return r.second > 0; });
  }

  // The dialog that changes the save location to `folder`.
  void AskLocation(const std::filesystem::path& folder) {
    new_location = folder;
    ask_location = true;
  }

  // Moves the profiles to `to` on the worker thread; the location changes
  // only when they're all there.
  void MoveTo(const std::filesystem::path& to) {
    const std::filesystem::path from = location;
    Run([this, from, to] {
      std::string error;
      if (!profiles::MoveProfiles(from, to, [this](const std::string& line) { shared.Log(line); }, error)) {
        shared.Log(F("Not moved: {}", error));
        return;
      }
      UseLocation(to);
    });
  }

  // Any thread: the profiles are read again on the UI thread.
  void UseLocation(const std::filesystem::path& to) {
    std::string error;
    const bool is_default = to.lexically_normal() == profiles::DefaultSaveLocation(root).lexically_normal();
    if (!profiles::SetSaveLocation(data_folder, is_default ? std::filesystem::path() : to, error)) {
      shared.Log(F("Save location not saved: {}", error));
    } else {
      shared.Log(F("The save location is {}.", Utf8(to)));
    }
    std::lock_guard lock(shared.mutex);
    shared.reload_profiles = true;
  }

  void SelectProfile(const std::string& name_in_use) {
    profile = name_in_use;
    std::string error;
    if (!profiles::SetSelected(data_folder, profile, error)) {
      shared.Log(F("Not saved: {}", error));
    }
    page_key.clear();
  }

  // Starts loading the selected game's engine info when it isn't loaded.
  void LoadInfo() {
    if (games.empty()) {
      return;
    }
    const GameFolder& game = games[size_t(selected)];
    {
      std::lock_guard lock(info_mutex);
      if (info_folder == game.folder || !game.error.empty()) {
        return;
      }
      info_folder = game.folder;
      info.reset();
      info_ready = false;
    }
    page_key.clear();
    if (info_worker.joinable()) {
      info_worker.join();
    }
    info_worker = std::thread([this, game] {
      EngineInfo loaded;
      std::string error;
      const bool ok = LoadEngineInfo(game, loaded, error);
      if (!ok) {
        shared.Log(F("No settings tabs: {}", error));
      }
      std::lock_guard lock(info_mutex);
      if (info_folder == game.folder) {
        info = ok ? std::optional<EngineInfo>(std::move(loaded)) : std::nullopt;
        info_ready = true;
      }
    });
  }

  // Opens the settings page on the selected game and profile.
  void OpenPage() {
    if (games.empty()) {
      return;
    }
    const GameFolder& game = games[size_t(selected)];
    const std::string key = Utf8(game.folder) + "|" + profile;
    std::lock_guard lock(info_mutex);
    if (!info_ready || !info || key == page_key) {
      return;
    }
    const std::filesystem::path profile_folder = ProfileFolder();
    page.Open(*info, game.folder, PcSettingsFile(game),
              profile_folder.empty() ? std::filesystem::path() : profile_folder / "sbx.toml",
              game.folder / PathFromUtf8(game.game.content));
    page_key = key;
  }

  Progress MakeProgress() {
    Progress p;
    p.update = [this](std::string_view file, uint64_t done, uint64_t total) {
      std::lock_guard lock(shared.mutex);
      shared.current_file = std::string(file);
      shared.done = done;
      shared.total = total;
    };
    p.cancelled = [this] { return shared.cancel.load(); };
    return p;
  }

  void Run(std::function<void()> work) {
    if (worker.joinable()) {
      worker.join();
    }
    {
      std::lock_guard lock(shared.mutex);
      shared.busy = true;
      shared.done = shared.total = 0;
      shared.current_file.clear();
    }
    shared.cancel = false;
    worker = std::thread([this, work = std::move(work)] {
      work();
      std::lock_guard lock(shared.mutex);
      shared.busy = false;
      shared.refresh = true;
    });
  }

  void InstallFrom(const std::filesystem::path& location, const std::filesystem::path& game) {
    Run([this, location, game, keep = keep_packed] {
      std::string error;
      shared.Log(F("Reading {}...", Utf8(location)));
      auto source = OpenSource(location, error);
      Identified identified;
      if (!source || !Identify(*source, KnownBuilds(), identified, error)) {
        shared.Log(F("Not set up: {}", error));
        return;
      }
      shared.Log(F("Found {} ({}).", identified.build->name, source->Kind()));
      if (!LoadTableSchema(game, error)) {
        shared.Log(F("Not set up: {}", error));
        return;
      }
      if (!Install(*source, identified, game, KnownBuilds(), {}, MakeProgress(), error)) {
        shared.Log(F("Not set up: {}", error));
        return;
      }
      shared.Log(F("{} is set up.", identified.build->name));
      // The main archive unpacked loose by default (John, 2026-12-12); only SBX's unpacks.
      const std::filesystem::path assets = game / PathFromUtf8(InstallOptions{}.content);
      loose::Packed packed;
      std::error_code ec;
      if (std::filesystem::is_regular_file(game / PathFromUtf8(loose::kLayoutFile), ec) &&
          loose::FindPacked(assets, false, packed, error)) {
        UnpackWork(game, assets, false, keep);
      }
    });
  }

  // On the worker: unpack, then (unless Keep packed archives) remove the
  // unpacked archives' .DAT once their folder checks out.
  void UnpackWork(const std::filesystem::path& folder, const std::filesystem::path& assets, bool courses, bool keep) {
    std::vector<loose::LayoutEntry> layout;
    std::string error;
    loose::Report report;
    shared.Log(L(courses ? "Unpacking the game data and the courses..." : "Unpacking the game data..."));
    if (!loose::ReadLayout(folder / PathFromUtf8(loose::kLayoutFile), layout, error) ||
        !loose::Unpack(assets, layout, {courses}, MakeProgress(), report, error)) {
      shared.Log(F("Not unpacked: {}", error));
      return;
    }
    shared.Log(courses ? F("Unpacked {} files ({} MB) into DATA/BUILD and DATA/BUILD_CRS.", report.files, report.bytes >> 20)
                       : F("Unpacked {} files ({} MB) into DATA/BUILD.", report.files, report.bytes >> 20));
    if (keep) {
      for (const bool crs : {false, true}) {
        std::error_code ec;  // an archive that's back is no longer removed
        const std::filesystem::path dat = loose::RemovedDat(assets, crs);
        if (!dat.empty() && std::filesystem::is_regular_file(dat, ec)) {
          std::filesystem::remove(loose::LooseFolder(assets, crs) / PathFromUtf8(loose::kRemovedFile), ec);
        }
      }
      return;
    }
    for (const bool crs : {false, true}) {
      if (crs && !courses) {
        continue;
      }
      if (!loose::RemovePacked(assets, crs, MakeProgress(), error)) {
        shared.Log(F("Packed archive kept: {}", error));
      } else {
        shared.Log(L(crs ? "Removed the packed course archive: the unpacked files have it all."
                         : "Removed the packed main archive: the unpacked files have it all."));
      }
    }
  }

  // `location`: the disc that supplies the shared files next, when needed.
  void UninstallDisc(const GameFolder& game, const std::string& disc, const std::filesystem::path& location) {
    const std::filesystem::path folder = game.folder;
    const std::string content = game.game.content;
    Run([this, folder, content, disc, location] {
      std::string error;
      std::unique_ptr<Source> source;
      Replacement replacement;
      if (!location.empty()) {
        shared.Log(F("Reading {}...", Utf8(location)));
        source = OpenSource(location, error);
        if (!source || !Identify(*source, KnownBuilds(), replacement.identified, error) ||
            !LoadTableSchema(folder, error)) {
          shared.Log(F("Not uninstalled: {}", error));
          return;
        }
        replacement.source = source.get();
      }
      if (!Uninstall(folder, disc, KnownBuilds(), content, location.empty() ? nullptr : &replacement,
                     MakeProgress(), error)) {
        shared.Log(F("Not uninstalled: {}", error));
        return;
      }
      shared.Log(F("{} is uninstalled.", DiscLabel(disc)));
    });
  }

  void VerifyGame(const GameFolder& game) {
    const std::filesystem::path folder = game.folder;
    const std::string content = game.game.content;
    Run([this, folder, content] {
      std::vector<Problem> problems;
      std::string error;
      DumpMissingTables(folder, content);
      shared.Log(F("Checking {}...", Utf8(folder)));
      if (!Verify(folder, content, MakeProgress(), problems, error)) {
        shared.Log(F("Check stopped: {}", error));
        return;
      }
      for (const Problem& p : problems) {
        shared.Log("  " + p.file.path + ": " + L(std::string(ProblemText(p.kind))));
      }
      shared.Log(problems.empty() ? std::string(L("Every file checks out."))
                                  : F("{} file(s) need a repair: Set up again from the same disc.", problems.size()));
      std::vector<loose::Problem> changed;
      if (!loose::Verify(folder / PathFromUtf8(content), MakeProgress(), changed, error)) {
        shared.Log(F("Unpacked files not checked: {}", error));
        return;
      }
      for (const loose::Problem& p : changed) {
        shared.Log("  DATA/" + std::string(p.crs ? "BUILD_CRS/" : "BUILD/") + p.file.path + ": " +
                   L(p.kind == loose::Problem::kMissing ? "missing" : "changed"));
      }
      if (!changed.empty()) {
        shared.Log(F("{} unpacked file(s) changed: Restore unpacks them again.", changed.size()));
      }
    });
  }

  // The game data as loose files (loose_data.h).
  void UnpackData(const GameFolder& game, bool courses) {
    const std::filesystem::path folder = game.folder;
    const std::string content = game.game.content;
    Run([this, folder, content, courses, keep = keep_packed] {
      UnpackWork(folder, folder / PathFromUtf8(content), courses, keep);
    });
  }

  // The changed unpacked files unpacked again from the packed archives.
  void RestoreData(const GameFolder& game) {
    const std::filesystem::path folder = game.folder;
    const std::string content = game.game.content;
    Run([this, folder, content] {
      const std::filesystem::path assets = folder / PathFromUtf8(content);
      std::vector<loose::Problem> changed;
      std::string error;
      if (!loose::Verify(assets, MakeProgress(), changed, error)) {
        shared.Log(F("Not restored: {}", error));
        return;
      }
      if (changed.empty()) {
        shared.Log(L("The unpacked files check out."));
        return;
      }
      if (!loose::Restore(assets, changed, MakeProgress(), error)) {
        shared.Log(F("Not restored: {}", error));
        if (error.find("was removed after the unpack") != std::string::npos) {
          shared.Log(L("Set up again from the same disc: it puts the archive back, unpacks and removes it again."));
        }
        return;
      }
      shared.Log(F("Unpacked {} file(s) again.", changed.size()));
    });
  }

  // Tables TABLES.xml names that the install lacks (an install made before
  // they were added), made from the installed image map; edited ones are kept.
  void DumpMissingTables(const std::filesystem::path& folder, const std::string& content) {
    if (UndumpedTables(folder).empty()) {
      return;
    }
    TableRedump result;
    std::string error;
    if (!RedumpTables(folder, content, false, result, error)) {
      shared.Log(F("Tables not dumped: {}", error));
      return;
    }
    for (const std::string& path : result.kept) {
      shared.Log(F("  kept (edited): {}", path));
    }
    shared.Log(F("Dumped {} tables.", result.written.size()));
  }

  void Pick(SDL_Window* window, PickFor what, bool folder);
};

void FileChosen(void* userdata, const char* const* files, int) {
  auto* app = static_cast<App*>(userdata);
  if (files && files[0]) {
    std::lock_guard lock(app->picked_mutex);
    app->picked = files[0];
  }
}

void App::Pick(SDL_Window* window, PickFor what, bool folder) {
  // The dialog may read the filters after this returns: kept for good.
  static std::string names[2];
  static SDL_DialogFileFilter filters[2];
  names[0] = L("Disc images and archives");
  names[1] = L("All files");
  filters[0] = {names[0].c_str(), "iso;xiso;zar;hash"};
  filters[1] = {names[1].c_str(), "*"};
  {
    std::lock_guard lock(picked_mutex);
    pick_for = what;
  }
  if (folder) {
    SDL_ShowOpenFolderDialog(FileChosen, this, window, nullptr, false);
  } else {
    SDL_ShowOpenFileDialog(FileChosen, this, window, filters, 2, nullptr, false);
  }
}

void UninstallDialog(App& app, SDL_Window* window, const GameFolder& game) {
  if (!ImGui::BeginPopupModal(T("Uninstall"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }
  const std::string& disc = app.uninstall_disc;
  const UninstallPlan plan = PlanUninstall(game.install, disc, KnownBuilds());
  ImGui::Text(L("Uninstall %s?"), DiscLabel(disc).c_str());
  if (plan.next_supplier.empty()) {
    if (game.install.sources.size() <= 1) {
      ImGui::TextUnformatted(L("The game won't start until a disc is installed again."));
    }
    if (ImGui::Button(L("Uninstall"), Fit(L("Uninstall"), 120))) {
      app.UninstallDisc(game, disc, {});
      ImGui::CloseCurrentPopup();
    }
  } else {
    ImGui::Text(L("The shared files are %s's. Pick the %s disc to copy them from."), DiscLabel(disc).c_str(),
                DiscLabel(plan.next_supplier).c_str());
    if (ImGui::Button(L("File..."), Fit(L("File..."), 120))) {
      app.Pick(window, PickFor::kReplacement, false);
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(L("Folder..."), Fit(L("Folder..."), 120))) {
      app.Pick(window, PickFor::kReplacement, true);
      ImGui::CloseCurrentPopup();
    }
  }
  ImGui::SameLine();
  if (ImGui::Button(L("Cancel"), Fit(L("Cancel"), 120))) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void LanguageRow(App& app);
void ProfileArea(App& app, SDL_Window* window, bool busy);

// A Home row's label (empty: none); the rows' lists line up after the
// longest label.
void RowLabel(const char* key) {
  float width = 0;
  for (const char* label : {"Language", "Profile", "Region", "Save location"}) {
    width = std::max(width, ImGui::CalcTextSize(L(label)).x);
  }
  const float x = ImGui::GetCursorPosX();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(*key ? L(key) : "");
  ImGui::SameLine(x + width + ImGui::GetStyle().ItemSpacing.x * 2.0f);
}

void DrawGame(App& app, SDL_Window* window, bool busy) {
  if (app.games.empty()) {
    ImGui::TextWrapped("%s", L("No game folders next to the launcher (a folder with a game.xml)."));
    ImGui::Spacing();
    LanguageRow(app);
    ProfileArea(app, window, busy);
    return;
  }
  const GameFolder& game = app.games[size_t(app.selected)];
  ImGui::TextUnformatted(game.game.name.empty() ? Utf8(game.folder.filename()).c_str() : game.game.name.c_str());
  ImGui::Separator();
  if (!game.error.empty()) {
    ImGui::TextWrapped(L("game.xml doesn't read: %s"), game.error.c_str());
    ImGui::Spacing();
    LanguageRow(app);
    ProfileArea(app, window, busy);
    return;
  }
  if (game.Installed()) {
    for (const InstalledSource& s : game.install.sources) {
      ImGui::PushID(s.id.c_str());
      ImGui::AlignTextToFramePadding();
      ImGui::BulletText(L("%s installed"), DiscLabel(s.id).c_str());
      ImGui::SameLine();
      ImGui::BeginDisabled(busy);
      if (ImGui::SmallButton(L("Uninstall"))) {
        app.uninstall_disc = s.id;
        ImGui::OpenPopup(T("Uninstall"));
      }
      ImGui::EndDisabled();
      UninstallDialog(app, window, game);
      ImGui::PopID();
    }
  } else {
    ImGui::TextWrapped("%s", L("Not set up. Pick your own copy of Shutokou Battle X or Import Tuner Challenge: "
                       "a disc image, a ZArchive, a .hash list or an extracted folder."));
  }
  ImGui::Spacing();
  ImGui::BeginDisabled(busy);
  if (ImGui::Button(L("File..."))) {
    app.Pick(window, PickFor::kInstall, false);
  }
  ImGui::SameLine();
  if (ImGui::Button(L("Folder..."))) {
    app.Pick(window, PickFor::kInstall, true);
  }
  if (game.Installed()) {
    ImGui::SameLine();
    if (ImGui::Button(L("Verify"))) {
      app.VerifyGame(game);
    }
    if (ImGui::Button(L("Unpack data"))) {
      app.UnpackData(game, app.unpack_courses);
    }
    ImGui::SameLine();
    ImGui::Checkbox(L("With the courses (3.3 GB)"), &app.unpack_courses);
    ImGui::SameLine();
    ImGui::Checkbox(L("Keep packed archives as backup"), &app.keep_packed);
    ImGui::SameLine();
    if (ImGui::Button(L("Restore unpacked"))) {
      app.RestoreData(game);
    }
  }
  ImGui::EndDisabled();
  ImGui::Spacing();
  LanguageRow(app);
  ProfileArea(app, window, busy);
  if (game.Installed()) {
    ImGui::Spacing();
    ImGui::BeginDisabled(busy);
    if (ImGui::Button(L("Play"), Fit(L("Play"), 120))) {
      app.DumpMissingTables(game.folder, game.game.content);
      LaunchOptions options;
      options.profile = app.ProfileFolder();
      std::string error;
      Shared* shared = &app.shared;
      const std::string key = Utf8(options.profile);
      if (StartEngine(game, options,
                      [shared, key](int code) {
                        {
                          std::lock_guard lock(shared->mutex);
                          --shared->running[key];
                        }
                        shared->Log(code == 0 ? std::string(L("The game closed.")) : F("The game closed with code {}.", code));
                      },
                      error)) {
        {
          std::lock_guard lock(app.shared.mutex);
          ++app.shared.running[key];
        }
        app.shared.Log(app.profile.empty() ? F("Started {}.", game.game.engine)
                                          : F("Started {} with the profile {}.", game.game.engine, app.profile));
      } else {
        app.shared.Log(F("Not started: {}", error));
      }
    }
    ImGui::EndDisabled();
  }
}

// The language list: the game's language setting (as the settings tab's
// row), which the launcher's text follows.
void LanguageRow(App& app) {
  std::vector<std::pair<std::string, std::string>> options;
  const bool page = app.PageOpen();
  if (page) {
    options = app.page.LanguageChoices();
  } else {
    options.push_back({"", L("Automatic (the system's language)")});
    for (const auto& [code, name] : text::Available()) {
      options.push_back({code, name + " (" + code + ")"});
    }
  }
  const std::string value = app.Language();
  std::string shown = value;
  for (const auto& [option, label] : options) {
    if (option == value) {
      shown = label;
    }
  }
  RowLabel("Language");
  ImGui::SetNextItemWidth(260);
  if (ImGui::BeginCombo("##language", shown.c_str())) {
    for (const auto& [option, label] : options) {
      if (ImGui::Selectable(label.c_str(), option == value)) {
        app.SetLanguage(option);
      }
    }
    ImGui::EndCombo();
  }
}

void HomeTab(App& app, SDL_Window* window, bool busy, float log_height) {
  ImGui::BeginChild("games", ImVec2(220, -log_height), ImGuiChildFlags_Borders);
  for (int i = 0; i < int(app.games.size()); ++i) {
    const GameFolder& g = app.games[size_t(i)];
    std::string label = (g.game.name.empty() ? Utf8(g.folder.filename()) : g.game.name);
    label += g.error.empty() ? (g.Installed() ? "" : L("  (not set up)")) : L("  (error)");
    label += "##" + std::to_string(i);
    if (ImGui::Selectable(label.c_str(), app.selected == i)) {
      app.selected = i;
    }
  }
  ImGui::EndChild();
  ImGui::SameLine();
  ImGui::BeginChild("game", ImVec2(0, -log_height), ImGuiChildFlags_Borders);
  DrawGame(app, window, busy);
  ImGui::EndChild();
}

void NameDialog(App& app) {
  if (!ImGui::BeginPopupModal(T("Profile name"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }
  if (ImGui::IsWindowAppearing()) {
    ImGui::SetKeyboardFocusHere();
  }
  ImGui::SetNextItemWidth(260);
  const bool entered = ImGui::InputText("##name", app.name, sizeof(app.name), ImGuiInputTextFlags_EnterReturnsTrue);
  const std::string name = app.name;
  ImGui::BeginDisabled(!profiles::ValidName(name));
  if (ImGui::Button(L("OK"), Fit(L("OK"), 120)) || (entered && profiles::ValidName(name))) {
    std::string error;
    bool done = false;
    switch (app.name_for) {
      case NameFor::kNew:
        done = profiles::Create(app.location, name, error);
        break;
      case NameFor::kRename:
        done = profiles::Rename(app.location, app.profile, name, error);
        break;
      case NameFor::kCopy:
        done = profiles::Copy(app.location, app.profile, name, error);
        break;
    }
    if (done) {
      app.ListProfiles();
      app.SelectProfile(name);
    } else {
      app.shared.Log(F("Not done: {}", error));
    }
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button(L("Cancel"), Fit(L("Cancel"), 120))) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

void DeleteDialog(App& app) {
  if (!ImGui::BeginPopupModal(T("Delete profile"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }
  ImGui::Text(L("Delete %s?"), app.profile.c_str());
  ImGui::TextUnformatted(L("Its settings, saves and achievements are deleted with it."));
  const bool running = app.ProfileRunning(app.profile);
  if (running) {
    ImGui::TextColored(kWarning, "%s", L(kProfileRunning));
  }
  ImGui::BeginDisabled(running);
  const bool pressed = ImGui::Button(L("Delete"), Fit(L("Delete"), 120));
  ImGui::EndDisabled();
  if (pressed) {
    std::string error;
    if (profiles::Delete(app.location, app.profile, error)) {
      app.shared.Log(F("Deleted the profile {}.", app.profile));
      app.ListProfiles();
      app.SelectProfile(app.profiles.empty() ? std::string() : app.profiles.front());
    } else {
      app.shared.Log(F("Not deleted: {}", error));
    }
    ImGui::CloseCurrentPopup();
  }
  ImGui::SameLine();
  if (ImGui::Button(L("Cancel"), Fit(L("Cancel"), 120))) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

// The selected profile's achievements: the game's list with its unlocks.
void AchievementsDialog(App& app) {
  const ImVec2 size = ImGui::GetMainViewport()->WorkSize;
  ImGui::SetNextWindowSize(ImVec2(size.x * 0.8f, size.y * 0.8f), ImGuiCond_Appearing);
  bool open = true;
  if (!ImGui::BeginPopupModal(T("Achievements"), &open)) {
    return;
  }
  app.LoadAchievements();
  ImGui::Text(L("Profile: %s"), app.profile.c_str());
  const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
  DrawAchievements(app.achievements, footer);
  if (ImGui::Button(L("Close"), Fit(L("Close"), 120)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

// Asks where the profiles go when the save location changes: moved there,
// or the new location used as it is.
void LocationDialog(App& app, bool busy) {
  if (app.ask_location) {
    app.ask_location = false;
    ImGui::OpenPopup(T("Save location"));
  }
  if (!ImGui::BeginPopupModal(T("Save location"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }
  const std::filesystem::path& to = app.new_location;
  const std::vector<std::string> names = profiles::List(app.location);
  std::error_code ec;
  const bool same = std::filesystem::equivalent(app.location, to, ec) ||
                    app.location.lexically_normal() == to.lexically_normal();
  ImGui::Text(L("New save location: %s"), Utf8(to).c_str());
  const bool running = app.GameRunning();
  if (running) {
    ImGui::TextColored(kWarning, "%s", L(kGameRunning));
  }
  if (same) {
    ImGui::TextUnformatted(L("That's the save location already."));
  } else if (!names.empty()) {
    const std::vector<std::string> clashes = profiles::Clashes(app.location, to);
    ImGui::Text(L("Move the %zu profile(s) from %s there?"), names.size(), Utf8(app.location).c_str());
    if (!clashes.empty()) {
      std::string list;
      for (const std::string& name : clashes) {
        list += (list.empty() ? "" : ", ") + name;
      }
      ImGui::TextColored(kWarning, L("Can't move: it already has %s."), list.c_str());
    }
    ImGui::BeginDisabled(!clashes.empty() || busy || running);
    if (ImGui::Button(L("Move profiles"), Fit(L("Move profiles"), 160))) {
      app.MoveTo(to);
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
  }
  ImGui::BeginDisabled(running);
  if (!same && ImGui::Button(names.empty() ? L("Use") : L("Don't move"), Fit(names.empty() ? L("Use") : L("Don't move"), 160))) {
    app.UseLocation(to);
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button(L("Cancel"), Fit(L("Cancel"), 120))) {
    // After Portable changed the data folder: the profiles stay where they are.
    if (profiles::SaveLocation(app.data_folder, app.root) != app.location) {
      app.UseLocation(app.location);
    }
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

// Offers copies of the saves in another folder (the engine's own, or the
// save location in use before Portable) in the portable save location.
void ImportDialog(App& app, bool busy) {
  if (app.ask_import) {
    app.ask_import = false;
    ImGui::OpenPopup(T("Bring saves"));
  }
  if (!ImGui::BeginPopupModal(T("Bring saves"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    return;
  }
  const profiles::ImportPlan& plan = app.import_plan;
  ImGui::Text(L("%s has saves:"), Utf8(app.import_from).c_str());
  for (const std::string& name : plan.profiles) {
    ImGui::BulletText(L("the profile %s"), name.c_str());
  }
  if (!plan.loose.empty()) {
    ImGui::BulletText(L("saves without a profile (copied as the profile %s)"), plan.loose.c_str());
  }
  if (!plan.skipped.empty()) {
    std::string list;
    for (const std::string& name : plan.skipped) {
      list += (list.empty() ? "" : ", ") + name;
    }
    ImGui::TextColored(kWarning, L("Already in the portable save location, not copied: %s"), list.c_str());
  }
  ImGui::Text(L("Copy them to %s?"), Utf8(app.location).c_str());
  ImGui::TextUnformatted(L("Each copy is checked; the originals stay where they are."));
  ImGui::BeginDisabled(busy);
  if (ImGui::Button(L("Copy"), Fit(L("Copy"), 160))) {
    app.Import();
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button(L("Leave them"), Fit(L("Leave them"), 160))) {
    app.LoadProfiles();
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
}

// Opens a folder in the system's file manager.
void OpenFolder(const std::filesystem::path& folder) {
  std::string url = "file://";
  const std::string path = GenericUtf8(folder);
  if (!path.empty() && path.front() != '/') {
    url += '/';
  }
  for (unsigned char c : path) {
    if (std::isalnum(c) || std::strchr("/:-_.~", c) || c >= 0x80) {
      url += char(c);
    } else {
      char escaped[4];
      std::snprintf(escaped, sizeof(escaped), "%%%02X", c);
      url += escaped;
    }
  }
  SDL_OpenURL(url.c_str());
}

// The F4 Online tab isn't a launcher tab: the region is the profile's (on
// Home), the rest is in the game's F4 menu.
constexpr char kOnlineTab[] = "Online";

// The profile's online region (online_region, kept in the profile).
void RegionRow(App& app) {
  if (!app.page.IsOpen() || app.profile.empty()) {
    return;
  }
  const std::vector<std::pair<std::string, std::string>> options = app.page.Choices("online_region");
  if (options.empty()) {
    return;
  }
  const std::string value = app.page.SettingValue("online_region");
  std::string shown = value;
  for (const auto& [option, label] : options) {
    if (option == value) {
      shown = label;
    }
  }
  RowLabel("Region");
  ImGui::SetNextItemWidth(260);
  if (ImGui::BeginCombo("##region", shown.c_str())) {
    for (const auto& [option, label] : options) {
      if (ImGui::Selectable(label.c_str(), option == value)) {
        app.page.SetValue("online_region", option);
      }
    }
    ImGui::EndCombo();
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("%s", L("The flag shown online with the profile's name."));
  }
  if (!app.page.Error().empty()) {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1.0f), L("Not saved: %s"), app.page.Error().c_str());
  }
}

// Home's profile area: the profile and its buttons, its region, the save
// location and Portable. Not while the game runs: the save location,
// Portable, and renaming or deleting the profile it runs with.
void ProfileArea(App& app, SDL_Window* window, bool busy) {
  const bool game_running = app.GameRunning();
  const bool profile_running = app.ProfileRunning(app.profile);
  auto running_tip = [](bool running, const char* text) {
    if (running && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("%s", L(text));
    }
  };
  RowLabel("Profile");
  if (app.profiles.empty()) {
    ImGui::TextDisabled("%s", L("none"));
  } else {
    ImGui::SetNextItemWidth(260);
    if (ImGui::BeginCombo("##profile", app.profile.c_str())) {
      for (const std::string& name : app.profiles) {
        const int unlocked = app.unlocks[name];
        const std::string label = unlocked ? name + F("  ({} achievements)", unlocked) : name;
        if (ImGui::Selectable((label + "##" + name).c_str(), name == app.profile)) {
          app.SelectProfile(name);
        }
      }
      ImGui::EndCombo();
    }
  }
  auto name_button = [&](const char* label, NameFor what, bool needs_profile) {
    const bool blocked = what == NameFor::kRename && profile_running;
    ImGui::SameLine();
    ImGui::BeginDisabled((needs_profile && app.profile.empty()) || blocked);
    if (ImGui::Button(L(label))) {
      app.name_for = what;
      const std::string start = what == NameFor::kNew ? "" : what == NameFor::kCopy ? app.profile + L(" copy") : app.profile;
      std::snprintf(app.name, sizeof(app.name), "%s", start.c_str());
      ImGui::OpenPopup(T("Profile name"));
    }
    ImGui::EndDisabled();
    running_tip(blocked, kProfileRunning);
  };
  name_button("New", NameFor::kNew, false);
  name_button("Rename", NameFor::kRename, true);
  name_button("Copy", NameFor::kCopy, true);
  ImGui::SameLine();
  ImGui::BeginDisabled(app.profiles.size() <= 1 || profile_running);
  if (ImGui::Button(L("Delete"))) {
    ImGui::OpenPopup(T("Delete profile"));
  }
  ImGui::EndDisabled();
  running_tip(profile_running, kProfileRunning);
  ImGui::SameLine();
  ImGui::BeginDisabled(app.profile.empty() || app.games.empty());
  if (ImGui::Button(L("Achievements"))) {
    ImGui::OpenPopup(T("Achievements"));
  }
  ImGui::EndDisabled();
  NameDialog(app);
  DeleteDialog(app);
  AchievementsDialog(app);
  if (!app.profile_error.empty()) {
    RowLabel("");
    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1.0f), L("No profile made: %s"), app.profile_error.c_str());
  }
  RegionRow(app);

  RowLabel("Save location");
  ImGui::BeginDisabled(busy);
  if (ImGui::Button(L("Open"))) {
    std::error_code ec;
    std::filesystem::create_directories(app.location, ec);
    OpenFolder(app.location);
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(game_running);
  if (ImGui::Button(L("Change"))) {
    app.Pick(window, PickFor::kSaveLocation, true);
  }
  ImGui::EndDisabled();
  running_tip(game_running, kGameRunning);
  ImGui::SameLine();
  const std::filesystem::path default_location = profiles::DefaultSaveLocation(app.root);
  ImGui::BeginDisabled(game_running || app.location.lexically_normal() == default_location.lexically_normal());
  if (ImGui::Button(L("Default"))) {
    app.AskLocation(default_location);
  }
  ImGui::EndDisabled();
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s", game_running ? L(kGameRunning) : Utf8(default_location).c_str());
  }
  bool portable = profiles::Portable(app.root);
  ImGui::BeginDisabled(game_running);
  ImGui::SameLine();
  const bool toggled = ImGui::Checkbox(L("Portable"), &portable);
  ImGui::EndDisabled();
  if (toggled) {
    std::string error;
    const std::filesystem::path old_location = app.location;
    if (profiles::SetPortable(app.root, portable, error)) {
      // The other data folder's save location: its profiles, or these moved
      // there. Turned on: copies of these, if wanted; the originals stay.
      app.data_folder = profiles::DataFolder(app.root);
      const std::filesystem::path location = profiles::SaveLocation(app.data_folder, app.root);
      if (portable && location != old_location) {
        app.location = location;
        if (!app.AskImport(old_location)) {
          app.import_asked = false;  // then the engine's own folder, when there's nothing here yet
          app.LoadProfiles();
        }
      } else if (location != old_location && !profiles::List(old_location).empty()) {
        app.location = old_location;
        app.AskLocation(location);
      } else {
        app.LoadProfiles();
      }
      app.shared.Log(F("The launcher's settings are now in {}.", Utf8(app.data_folder)));
    } else {
      app.shared.Log(F("Not changed: {}", error));
    }
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("%s", game_running ? L(kGameRunning)
                                         : L("Keeps the launcher's settings, and by default the profiles, next to the launcher."));
  }
  RowLabel("");
  ImGui::TextDisabled("%s", Utf8(app.location).c_str());
  if (game_running) {
    RowLabel("");
    ImGui::TextColored(kWarning, "%s", L(kGameRunning));
  }
}

// What the game's last load couldn't put back from the sidecar saves (its
// parked_parts.xml beside the mod list): parked, not deleted, until the
// package is back, the car is changed or the player forgets it here (Forget:
// forget_parked.xml, which the game applies to that save at its next load,
// dropping the entry from the sidecar save only).
void DrawParked(const mods::Paths& paths) {
  static std::filesystem::file_time_type parked_time;
  static std::vector<parts::ParkedPart> parked;
  static std::filesystem::file_time_type forget_time;
  static std::vector<parts::ParkedPart> forget;
  static parts::ParkedPart asked;  // the entry the confirmation is for
  static std::string error;
  const std::filesystem::path folder = paths.list_file.parent_path();
  const std::filesystem::path parked_file = folder / parts::kParkedFile;
  const std::filesystem::path forget_file = folder / parts::kForgetFile;
  auto reload = [](const std::filesystem::path& file, std::filesystem::file_time_type& seen,
                   std::vector<parts::ParkedPart>& entries, bool (*read)(const std::string&, std::vector<parts::ParkedPart>&)) {
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(file, ec);
    if (ec) {
      entries.clear();
    } else if (time != seen) {
      seen = time;
      std::string text;
      if (!xml::ReadFile(file, text) || !read(text, entries)) {
        entries.clear();
      }
    }
  };
  reload(parked_file, parked_time, parked, parts::ReadParkedList);
  reload(forget_file, forget_time, forget, parts::ReadForgetList);
  auto write_forget = [&] {
    if (!xml::WriteFile(forget_file, parts::WriteForgetList(forget), error)) {
      return;
    }
    error.clear();
    std::error_code ec;
    forget_time = std::filesystem::last_write_time(forget_file, ec);
  };
  if (parked.empty()) {
    return;
  }
  ImGui::Separator();
  ImGui::TextColored(kWarning, L("Missing Mods Referenced By Save File: %zu"), parked.size());
  ImGui::TextWrapped("%s", L("Kept in the save, not deleted. Enable or install the package again, change the car in the "
                     "game, or Delete from Save to drop an entry from the save's addon file at the game's next load "
                     "of that save (Undo until then; the save itself is never changed)."));
  for (size_t i = 0; i < parked.size(); ++i) {
    const parts::ParkedPart& p = parked[i];
    const std::string what = p.kind == "car" ? std::string(L("the car")) : p.kind + " " + p.part;
    ImGui::PushID(int(i));
    const auto queued = std::find_if(forget.begin(), forget.end(),
                                     [&](const parts::ParkedPart& f) { return parts::SameParked(f, p); });
    if (queued != forget.end()) {
      if (ImGui::SmallButton(L("Undo"))) {
        forget.erase(queued);
        write_forget();
      }
      ImGui::SameLine();
      ImGui::TextDisabled(L("%s: %s: deleted from the save at its next load"), parts::ParkedWhere(p).c_str(),
                          what.c_str());
    } else {
      if (ImGui::SmallButton(L("Delete from Save"))) {
        asked = p;
        ImGui::OpenPopup(T("Delete from Save"));
      }
      ImGui::SameLine();
      ImGui::TextWrapped("%s: %s: %s", parts::ParkedWhere(p).c_str(), what.c_str(), p.why.c_str());
    }
    if (ImGui::BeginPopupModal(T("Delete from Save"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
      const std::string asked_what = asked.kind == "car" ? F("the car {}", asked.part) : asked.kind + " " + asked.part;
      ImGui::Text(L("Delete %s (%s) from the save?"), asked_what.c_str(), parts::ParkedWhere(asked).c_str());
      ImGui::TextWrapped("%s", L("The game drops it from the save's addon file at its next load of that save. Installing "
                         "the package again won't bring it back. The save itself isn't changed."));
      if (ImGui::Button(L("Delete from Save"))) {
        forget.push_back(asked);
        write_forget();
        ImGui::CloseCurrentPopup();
      }
      ImGui::SameLine();
      if (ImGui::Button(L("Cancel"))) {
        ImGui::CloseCurrentPopup();
      }
      ImGui::EndPopup();
    }
    ImGui::PopID();
  }
  if (!error.empty()) {
    ImGui::TextColored(kWarning, L("Couldn't write %s: %s"), parts::kForgetFile, error.c_str());
  }
}

// The mod packages in ADDON_DATA: enabled or not, their order, their state.
void ModsTab(App& app, float log_height) {
  ImGui::BeginChild("mods", ImVec2(0, -log_height), ImGuiChildFlags_Borders);
  if (app.games.empty()) {
    ImGui::TextWrapped("%s", L("No game folders next to the launcher (a folder with a game.xml)."));
    ImGui::EndChild();
    return;
  }
  const GameFolder& game = app.games[size_t(app.selected)];
  const mods::Paths paths = ModPaths(game);
  if (ImGui::Button(L("Rescan"), Fit(L("Rescan"), 100))) {
    app.LoadMods(true);
  }
  ImGui::SameLine();
  if (ImGui::Button(L("Open folder"), Fit(L("Open folder"), 100))) {
    std::error_code ec;
    std::filesystem::create_directories(paths.addon_data, ec);
    OpenFolder(paths.addon_data);
  }
  ImGui::SameLine();
  ImGui::TextDisabled("%s", L("Later in the list wins. Changes apply the next time the game starts."));
  if (!app.mod_error.empty()) {
    ImGui::TextColored(kWarning, L("Mod list not read: %s"), app.mod_error.c_str());
  }
  for (const std::string& w : app.mod_set.warnings) {
    ImGui::TextColored(kWarning, "%s", w.c_str());
  }
  std::vector<mods::Package>& packages = app.mod_set.packages;
  if (packages.empty()) {
    ImGui::TextWrapped(L("No packages in %s. A package is a folder there with a MOD.xml."), Utf8(paths.addon_data).c_str());
    DrawParked(paths);
    ImGui::EndChild();
    return;
  }

  std::vector<mods::ListEntry> list = mods::ListOf(app.mod_set);
  bool changed = false;
  // The load position of each active package.
  std::vector<int> place(packages.size(), 0);
  for (size_t at = 0; at < app.mod_set.order.size(); ++at) {
    place[app.mod_set.order[at]] = int(at) + 1;
  }
  const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
  if (ImGui::BeginTable("packages", 5, flags, ImVec2(0, 220))) {
    ImGui::TableSetupColumn(L("On"), ImGuiTableColumnFlags_WidthFixed, 30);
    ImGui::TableSetupColumn(L("Name"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn(L("Version"), ImGuiTableColumnFlags_WidthFixed, 80);
    ImGui::TableSetupColumn(L("Author"), ImGuiTableColumnFlags_WidthFixed, 140);
    ImGui::TableSetupColumn(L("Status"), ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    for (size_t i = 0; i < packages.size(); ++i) {
      const mods::Package& p = packages[i];
      ImGui::PushID(int(i));
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      bool on = list[i].enabled;
      if (ImGui::Checkbox("##on", &on)) {
        list[i].enabled = on;
        changed = true;
      }
      ImGui::TableNextColumn();
      if (ImGui::Selectable(p.manifest.name.c_str(), app.mod_selected == int(i), ImGuiSelectableFlags_SpanAllColumns |
                                                                                  ImGuiSelectableFlags_AllowOverlap)) {
        app.mod_selected = int(i);
      }
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(p.manifest.version.c_str());
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(p.manifest.author.c_str());
      ImGui::TableNextColumn();
      size_t conflicts = 0;
      for (const mods::Conflict& c : app.mod_set.conflicts) {
        conflicts += c.first == p.manifest.id || c.second == p.manifest.id;
      }
      if (!p.errors.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1.0f), L("Disabled: %s"), p.errors.front().c_str());
      } else if (p.active) {
        const std::string text = conflicts ? F("loads {}, {} conflicts", place[i], conflicts) : F("loads {}", place[i]);
        if (conflicts) {
          ImGui::TextColored(kWarning, "%s", text.c_str());
        } else {
          ImGui::TextUnformatted(text.c_str());
        }
      } else {
        ImGui::TextDisabled("%s", L("off"));
      }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  const int selected = app.mod_selected;
  const bool has = selected >= 0 && selected < int(packages.size());
  ImGui::BeginDisabled(!has || selected == 0);
  if (ImGui::Button(L("Up"), Fit(L("Up"), 100))) {
    std::swap(list[size_t(selected)], list[size_t(selected) - 1]);
    app.mod_selected = selected - 1;
    changed = true;
  }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::BeginDisabled(!has || selected + 1 >= int(packages.size()));
  if (ImGui::Button(L("Down"), Fit(L("Down"), 100))) {
    std::swap(list[size_t(selected)], list[size_t(selected) + 1]);
    app.mod_selected = selected + 1;
    changed = true;
  }
  ImGui::EndDisabled();

  if (has && !changed) {
    const mods::Package& p = packages[size_t(selected)];
    ImGui::SeparatorText(p.manifest.name.c_str());
    ImGui::TextDisabled(L("%s, ADDON_DATA/%s"), p.manifest.id.c_str(), p.folder_name.c_str());
    if (!p.manifest.description.empty()) {
      ImGui::TextWrapped("%s", p.manifest.description.c_str());
    }
    for (const std::string& e : p.errors) {
      ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1.0f), L("Error: %s"), e.c_str());
    }
    for (const std::string& n : p.notes) {
      ImGui::TextWrapped("%s", n.c_str());
    }
    const std::vector<std::string> added = mods::NewContentLines(app.mod_set, app.mod_content, size_t(selected));
    if (!added.empty() && ImGui::CollapsingHeader((F("New files and text ({})", added.size()) + "###added").c_str())) {
      for (const std::string& line : added) {
        ImGui::TextWrapped("%s", line.c_str());
      }
    }
  }
  DrawParked(paths);
  if (changed) {
    app.SaveMods(list);
  }
  ImGui::EndChild();
}

void DrawSettingsTab(App& app, const SettingsTab& tab, float log_height) {
  ImGui::BeginChild("settings", ImVec2(0, -log_height), ImGuiChildFlags_Borders);
  ImGui::TextDisabled(L("Profile: %s"), app.profile.empty() ? L("none") : app.profile.c_str());
  if (!app.page.Error().empty()) {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.35f, 1.0f), L("Not saved: %s"), app.page.Error().c_str());
  }
  app.page.DrawTab(tab);
  ImGui::EndChild();
}

}  // namespace

// Says why the window couldn't open: the program has no console to print to.
int WindowFailed(const char* what) {
  const std::string text = std::string(what) + ": " + SDL_GetError();
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Shutokou Battle X", text.c_str(), nullptr);
  SDL_Quit();
  return 1;
}

// The launcher's icon (src/resources/app.ico, also the program's icon on
// Windows); the game's window takes the game's own title image instead.
void SetWindowIcon(SDL_Window* window) {
  SDL_IOStream* bytes = SDL_IOFromConstMem(k_launcher_icon_png, sizeof(k_launcher_icon_png));
  SDL_Surface* icon = bytes != nullptr ? SDL_LoadPNG_IO(bytes, true) : nullptr;
  if (icon != nullptr) {
    SDL_SetWindowIcon(window, icon);
    SDL_DestroySurface(icon);
  }
}

// Japanese glyphs from a font the system has, merged into the default font
// (ImGui loads glyphs as they're drawn). None found: Japanese shows as boxes.
void MergeJapaneseFont() {
  std::vector<std::filesystem::path> candidates;
#ifdef _WIN32
  const char* windows = std::getenv("WINDIR");
  if (windows == nullptr) {
    return;
  }
  const std::filesystem::path fonts = std::filesystem::path(windows) / "Fonts";
  for (const char* name : {"YuGothM.ttc", "meiryo.ttc", "msgothic.ttc"}) {
    candidates.push_back(fonts / name);
  }
#else
  for (const char* path : {"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                           "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                           "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
                           "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf"}) {
    candidates.push_back(path);
  }
#endif
  for (const std::filesystem::path& path : candidates) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
      continue;
    }
    ImFontConfig config;
    config.MergeMode = true;
    if (ImGui::GetIO().Fonts->AddFontFromFileTTF(Utf8(path).c_str(), 15.0f, &config)) {
      return;
    }
  }
}

// Drawn through SDL's GPU API: the SDK builds SDL without its 2D renderer
// (SDL_RENDER off), which the game shares.
int RunWindow(const std::filesystem::path& root) {
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    return WindowFailed("SDL_Init");
  }
  SDL_Window* window = SDL_CreateWindow("Shutokou Battle X", 960, 600, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  if (!window) {
    return WindowFailed("SDL_CreateWindow");
  }
  SetWindowIcon(window);
  // The shader formats ImGui's SDL GPU back end carries.
  SDL_GPUDevice* device = SDL_CreateGPUDevice(
      SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXBC | SDL_GPU_SHADERFORMAT_METALLIB, false, nullptr);
  if (!device) {
    return WindowFailed("SDL_CreateGPUDevice");
  }
  if (!SDL_ClaimWindowForGPUDevice(device, window)) {
    return WindowFailed("SDL_ClaimWindowForGPUDevice");
  }
  SDL_SetGPUSwapchainParameters(device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_VSYNC);
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGui::GetIO().IniFilename = nullptr;
  // The F4 menu's look: its colors and font.
  ImGui::StyleColorsDark();
  base::ApplyImGuiAccent(ImGui::GetStyle());
  ImGui::GetStyle().WindowRounding = 0;
  ImFontConfig font_config;
  font_config.FontDataOwnedByAtlas = false;  // the built-in data isn't ImGui's to free
  if (ImFont* font = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(
          const_cast<uint8_t*>(k_overlay_font), int(k_overlay_font_size), 15.0f, &font_config)) {
    ImGui::GetIO().FontDefault = font;
    ImGui::GetStyle().FontSizeBase = 15.0f;
    MergeJapaneseFont();
  }
  ImGui_ImplSDL3_InitForSDLGPU(window);
  ImGui_ImplSDLGPU3_InitInfo gpu_info;
  gpu_info.Device = device;
  gpu_info.ColorTargetFormat = SDL_GetGPUSwapchainTextureFormat(device, window);
  ImGui_ImplSDLGPU3_Init(&gpu_info);

  text::SetFolder(root / "LAUNCHER" / "LANGUAGE");
  App app;
  app.root = root;
  app.Refresh();
  app.LoadProfiles();
  bool running = true;
  while (running) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      ImGui_ImplSDL3_ProcessEvent(&event);
      if (event.type == SDL_EVENT_QUIT) {
        running = false;
      }
    }
    bool busy;
    {
      std::lock_guard lock(app.shared.mutex);
      busy = app.shared.busy;
      if (app.shared.refresh) {
        app.shared.refresh = false;
        app.Refresh();
      }
    }
    bool reload_profiles = false;
    {
      std::lock_guard lock(app.shared.mutex);
      std::swap(reload_profiles, app.shared.reload_profiles);
    }
    if (reload_profiles) {
      app.LoadProfiles();
    }
    std::string picked;
    PickFor pick_for;
    {
      std::lock_guard lock(app.picked_mutex);
      picked.swap(app.picked);
      pick_for = app.pick_for;
    }
    if (!picked.empty() && pick_for == PickFor::kSaveLocation) {
      app.AskLocation(PathFromUtf8(picked));
    } else if (!picked.empty() && !app.games.empty() && !busy) {
      const GameFolder& game = app.games[size_t(app.selected)];
      switch (pick_for) {
        case PickFor::kInstall:
          app.InstallFrom(PathFromUtf8(picked), game.folder);
          break;
        case PickFor::kReplacement:
          app.UninstallDisc(game, app.uninstall_disc, PathFromUtf8(picked));
          break;
        case PickFor::kSaveLocation:
          break;
      }
    }
    app.LoadInfo();
    app.OpenPage();
    app.CheckInUse();
    text::Request(app.Language());
    text::Apply();

    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    const ImGuiViewport* view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->WorkPos);
    ImGui::SetNextWindowSize(view->WorkSize);
    ImGui::Begin("##launcher", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
    const float log_height = 170;
    LocationDialog(app, busy);
    ImportDialog(app, busy);
    if (ImGui::BeginTabBar("tabs")) {
      if (ImGui::BeginTabItem(T("Home"))) {
        HomeTab(app, window, busy, log_height);
        ImGui::EndTabItem();
      }
      if (app.page.IsOpen()) {
        for (const SettingsTab& tab : app.page.Tabs()) {
          if (tab.name == kOnlineTab) {
            continue;  // the region is on Home, with the profile
          }
          if (ImGui::BeginTabItem((L(tab.name) + std::string("###") + tab.name).c_str())) {
            DrawSettingsTab(app, tab, log_height);
            ImGui::EndTabItem();
          }
        }
      }
      if (ImGui::BeginTabItem(T("Mods"))) {
        app.LoadMods(false);
        ModsTab(app, log_height);
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }

    {
      std::lock_guard lock(app.shared.mutex);
      const float fraction = app.shared.total ? float(double(app.shared.done) / double(app.shared.total)) : 0.0f;
      ImGui::ProgressBar(busy ? fraction : 0.0f, ImVec2(-180, 0), busy ? app.shared.current_file.c_str() : "");
      // The log as one text: rebuilt when a line comes, copied whole here.
      static std::string log_text;
      static size_t log_lines = 0;
      if (log_lines != app.shared.log.size()) {
        log_lines = app.shared.log.size();
        log_text.clear();
        for (const std::string& line : app.shared.log) {
          log_text += line;
          log_text += '\n';
        }
      }
      ImGui::SameLine();
      if (ImGui::Button(L("Copy log"), Fit(L("Copy log"), 84))) {
        ImGui::SetClipboardText(log_text.c_str());
      }
      ImGui::SameLine();
      ImGui::BeginDisabled(!busy);
      if (ImGui::Button(L("Stop"), ImVec2(-1, 0))) {
        app.shared.cancel = true;
      }
      ImGui::EndDisabled();
      ImGui::BeginChild("log", ImVec2(0, 0), ImGuiChildFlags_Borders);
      // Read-only text the mouse can select (and Ctrl+C copy), as tall as
      // its lines so this child scrolls it and follows the end.
      const float text_height = float(log_lines + 1) * ImGui::GetTextLineHeight() +
                                ImGui::GetStyle().FramePadding.y * 2.0f;
      ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
      ImGui::InputTextMultiline("##log", log_text.data(), log_text.size() + 1,
                                ImVec2(-1, text_height),
                                ImGuiInputTextFlags_ReadOnly);
      ImGui::PopStyleColor();
      if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
        ImGui::SetScrollHereY(1.0f);
      }
      ImGui::EndChild();
    }
    ImGui::End();

    ImGui::Render();
    ImDrawData* draw_data = ImGui::GetDrawData();
    SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUTexture* swapchain = nullptr;
    SDL_WaitAndAcquireGPUSwapchainTexture(commands, window, &swapchain, nullptr, nullptr);
    if (swapchain && draw_data->DisplaySize.x > 0 && draw_data->DisplaySize.y > 0) {
      ImGui_ImplSDLGPU3_PrepareDrawData(draw_data, commands);
      SDL_GPUColorTargetInfo target = {};
      target.texture = swapchain;
      target.clear_color = SDL_FColor{20 / 255.0f, 20 / 255.0f, 24 / 255.0f, 1.0f};
      target.load_op = SDL_GPU_LOADOP_CLEAR;
      target.store_op = SDL_GPU_STOREOP_STORE;
      SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(commands, &target, 1, nullptr);
      ImGui_ImplSDLGPU3_RenderDrawData(draw_data, commands, pass);
      SDL_EndGPURenderPass(pass);
    }
    SDL_SubmitGPUCommandBuffer(commands);
  }
  app.shared.cancel = true;
  if (app.worker.joinable()) {
    app.worker.join();
  }
  if (app.info_worker.joinable()) {
    app.info_worker.join();
  }
  SDL_WaitForGPUIdle(device);
  ImGui_ImplSDLGPU3_Shutdown();
  ImGui_ImplSDL3_Shutdown();
  ImGui::DestroyContext();
  SDL_ReleaseWindowFromGPUDevice(device, window);
  SDL_DestroyGPUDevice(device);
  SDL_DestroyWindow(window);
  SDL_Quit();
  return 0;
}

}  // namespace launcher
