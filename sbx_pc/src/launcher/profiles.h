// Player profiles: the player picks one save location, and each profile is a
// folder in it holding the player's settings, saves and achievements; the
// engine gets one with --profile (base/paths.h).
//
//   <save location>/<profile>/sbx.toml        the profile's settings (the
//                                             per-profile keys it changed)
//   <save location>/<profile>/saves/          its saves
//   <save location>/<profile>/achievements/   its unlocks
//   <data>/launcher.toml                      the launcher's own: the profile
//                                             in use, the save location
//
// <data> is the user's data folder (%APPDATA%\SBX PC, $XDG_DATA_HOME/SBX PC
// or ~/.local/share/SBX PC), or the launcher's folder when a file named
// "portable" is there. The save location is per PC: by default the engine's
// own save folder, so saves already there are found (<launcher>/Saves when
// portable).

#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace launcher::profiles {

inline constexpr char kDefaultName[] = "Default";
inline constexpr char kPortableMarker[] = "portable";

// A line for the launcher's log.
using Log = std::function<void(const std::string&)>;

bool Portable(const std::filesystem::path& launcher_folder);
// Makes or removes the marker file. Nothing is moved.
bool SetPortable(const std::filesystem::path& launcher_folder, bool portable, std::string& error);

// %APPDATA%\SBX PC, $XDG_DATA_HOME/SBX PC or ~/.local/share/SBX PC.
std::filesystem::path UserDataFolder();
std::filesystem::path DataFolder(const std::filesystem::path& launcher_folder);

// The engine's save folder without a profile: "Shutokou Battle X" in the
// user's Documents folder on Windows, in $XDG_DATA_HOME (else ~/.local/share)
// on Linux (app::UserDataRoot).
std::filesystem::path EngineDefaultSaveFolder();

// The engine's save folder, or <launcher>/Saves when portable.
std::filesystem::path DefaultSaveLocation(const std::filesystem::path& launcher_folder);
// launcher.toml's save_location (relative to the data folder if relative),
// else the default.
std::filesystem::path SaveLocation(const std::filesystem::path& data_folder,
                                   const std::filesystem::path& launcher_folder);
// Empty: back to the default. Nothing is moved.
bool SetSaveLocation(const std::filesystem::path& data_folder, const std::filesystem::path& location,
                     std::string& error);

// A folder name on every system: not empty, no path or reserved characters,
// no leading or trailing space or dot, at most 64 bytes.
bool ValidName(std::string_view name);
// What the engine writes at the top of its save folder without a profile: a
// profile id's folder (16 hex digits) and achievements/. Not profile names.
bool EngineEntry(std::string_view name);

// The profiles in `location` (folders with an sbx.toml or saves/), in name order.
std::vector<std::string> List(const std::filesystem::path& location);

// The first start: with no profile in `location`, makes the default one and
// moves the saves the engine wrote there without a profile into it (the
// profile id folders into Default/saves/, achievements/ into
// Default/achievements/; renames in one folder tree). Anything else is left
// alone. If a move fails, the moves made are undone, no profile is made and
// `error` says why. Returns true when it made the profile.
bool EnsureDefault(const std::filesystem::path& location, const Log& log, std::string& error);

bool Create(const std::filesystem::path& location, const std::string& name, std::string& error);
// Not while the game runs with the profile (InUse).
bool Rename(const std::filesystem::path& location, const std::string& from, const std::string& to,
            std::string& error);
// A copy of everything: settings, saves and achievements.
bool Copy(const std::filesystem::path& location, const std::string& from, const std::string& to,
          std::string& error);
// The profile's folder goes, with its saves and achievements. Not while the
// game runs with it.
bool Delete(const std::filesystem::path& location, const std::string& name, std::string& error);

// Folders in `to` with the name of a profile in `from`.
std::vector<std::string> Clashes(const std::filesystem::path& from, const std::filesystem::path& to);
// Moves every profile in `from` to `to`; none may clash. A rename where it
// can be, else a copy; the copies' sources are deleted only after every
// profile is in place and each copy matches its source. On a failure the
// renames are undone and the copies made are removed, so `from` is as it was.
// Not while the game runs with one of them.
bool MoveProfiles(const std::filesystem::path& from, const std::filesystem::path& to, const Log& log,
                  std::string& error);

// What ImportSaves brings from one save location to another.
struct ImportPlan {
  std::vector<std::string> profiles;  // copied
  std::vector<std::string> skipped;   // not copied: a folder of the name is there already
  // The new profile the saves without a profile (the engine's entries at the
  // top of `from`) are copied into; empty when there are none, or when the
  // name is taken (then they're in `skipped`).
  std::string loose;

  bool Empty() const { return profiles.empty() && loose.empty() && skipped.empty(); }
};
ImportPlan PlanImport(const std::filesystem::path& from, const std::filesystem::path& to);
// Copies what `plan` lists from `from` to `to` and checks each copy against
// its source byte for byte; the originals stay. Never overwrites. A copy that
// fails or differs is removed and the import stops with `error` (the copies
// made before it stay).
bool ImportSaves(const std::filesystem::path& from, const std::filesystem::path& to, const ImportPlan& plan,
                 const Log& log, std::string& error);

// While it runs with a profile the engine keeps <profile>/.in_use, holding
// its process id (base/paths.h).
inline constexpr char kInUseFile[] = ".in_use";
bool ProcessRunning(long long pid);
// The profile's .in_use names a running process. A file left by an engine
// that's gone (it crashed) doesn't count.
bool InUse(const std::filesystem::path& profile);
// The profiles in `location` an engine is running with.
std::vector<std::string> InUseList(const std::filesystem::path& location);

// How many achievements the profile has unlocked (system/achievements.h's file).
int UnlockCount(const std::filesystem::path& profile);

// launcher.toml's profile; empty if none was chosen.
std::string Selected(const std::filesystem::path& data_folder);
bool SetSelected(const std::filesystem::path& data_folder, const std::string& name, std::string& error);

}  // namespace launcher::profiles
