// A game folder's two files: game.xml says what the game is and how to start
// it; install.xml lists what the installer copied there, with hashes.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace launcher {

struct GameManifest {
  std::string id;            // "sbx"
  std::string name;
  std::string engine;        // relative to the game folder: "sbx_pc.exe"
  std::string content = "ASSETS";  // relative; another game's content folder for a patch engine
  int schema = 1;            // content and table layout the engine reads
  std::vector<std::string> discs;  // any one of these installs the game: "sbx", "itc"
};

bool ReadGameManifest(const std::filesystem::path& file, GameManifest& game, std::string& error);
std::string WriteGameManifest(const GameManifest& game);

// The game folder's manifest as shipped with our engine.
GameManifest DefaultGameManifest();

// Where a disc was installed from isn't kept (an older install.xml's From is
// ignored).
struct InstalledSource {
  std::string id;  // a known build's id
};

struct InstalledFile {
  std::string path;    // in the content folder, '/'-separated
  uint64_t size = 0;
  std::string hash;    // XXH3-128, hex
  std::string source;  // the build it came from
  std::string group;   // shared files' group, empty for per-source files
};

struct InstallManifest {
  int version = 1;
  std::vector<InstalledSource> sources;
  std::vector<InstalledFile> files;

  InstalledFile* FindFile(const std::string& path);
  // The source a shared group came from, empty if none is installed.
  std::string GroupSource(const std::string& group) const;
  bool HasSource(const std::string& id) const;
  void RemoveSource(const std::string& id);
};

// A missing file reads as an empty manifest.
bool ReadInstallManifest(const std::filesystem::path& file, InstallManifest& manifest,
                         std::string& error);
std::string WriteInstallManifest(const InstallManifest& manifest);

}  // namespace launcher
