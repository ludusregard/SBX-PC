// The game folders next to the launcher (root\<folder>\game.xml), what each
// has installed, and how the launcher starts its engine.

#pragma once

#include "launcher/manifests.h"
#include "launcher/mods.h"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace launcher {

struct GameFolder {
  std::filesystem::path folder;
  GameManifest game;
  InstallManifest install;
  std::string error;  // a manifest that didn't read: shown in the list, not started

  bool Installed() const { return !install.sources.empty(); }
};

// Every folder in `root` with a game.xml, folders starting with '_' left out
// (templates), in name order.
std::vector<GameFolder> ListGames(const std::filesystem::path& root);

struct LaunchOptions {
  std::string course_source;                 // "" = the install's own
  std::filesystem::path settings, profile;   // empty: the engine's defaults
};

// The engine's command line for a game folder: --game-root, --assets, the
// content layers (the shipped PATCH_DATA and ADDON_DATA folders when present)
// and --mod-list.
std::vector<std::string> EngineArguments(const GameFolder& game, const LaunchOptions& options);

// The folder the engine reads ADDON_DATA from: the game folder's, else the
// one in its content.
std::filesystem::path AddonDataFolder(const GameFolder& game);

// The mod list (mods.xml) beside the PC's settings (sbx.toml beside the engine).
std::filesystem::path ModListFile(const GameFolder& game);

// The game folder's packages, mod list and tables (mods::Load).
mods::Paths ModPaths(const GameFolder& game);

// Starts the engine and calls `done` with its exit code on another thread.
// False with `error` if it couldn't start.
bool StartEngine(const GameFolder& game, const LaunchOptions& options,
                 std::function<void(int exit_code)> done, std::string& error);

// Runs the engine with `args` and waits: its exit code, -1 if it didn't start.
int RunEngine(const GameFolder& game, const std::vector<std::string>& args, std::string& error);

}  // namespace launcher
