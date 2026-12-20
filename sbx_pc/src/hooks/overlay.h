// The overlay: archive entries served from loose files instead of the .DAT
// archives. Its layers come in load order (PATCH_DATA, then each enabled mod
// package); for an id the last layer's file wins, and the languages' files
// win over all of them (hooks/languages.h). After Archive::Init (sub_8209E348)
// each served id's TOC entry is set to start sector 0 with the file's size, so
// Archive::FindLooseFile (sub_8209D9F8) returns its path. Existing ids are
// replaced; the packages' new files are served the same way, in the new
// files' TOC (game/archive.h). docs/game_data.md, "Patch data"; docs/modding.md.

#pragma once

#include "launcher/overlay_files.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace guest {
struct Guest;
}

namespace overlay {

// One served id.
struct File {
  uint32_t id = 0;
  uint32_t size = 0;
  std::string path;    // under game:\ (backslashes), as the loose-file table's
  std::string source;  // the layer's name, for the log
};

// One layer's two archive folders (either may be empty).
struct Layer {
  std::string name;  // "PATCH_DATA" or a package's id
  const launcher::overlay::FolderScan* build = nullptr;
  const launcher::overlay::FolderScan* build_crs = nullptr;
  std::string build_guest, build_crs_guest;  // their game:\ folders
  bool package = false;
};

// PATCH_DATA/BUILD/TXR/<BUILD or BUILD_CRS> under `data_root`'s PATCH_DATA
// layer; its problems logged. `dir` gets the folder, `label` how it's shown.
launcher::overlay::FolderScan ScanPatchData(const std::filesystem::path& data_root, bool crs,
                                            std::filesystem::path& dir, std::string& label);

// The layers' files, one per id: the last layer's. Each id a later layer
// takes over is logged (between two packages as a conflict).
std::vector<File> Collect(const std::vector<Layer>& layers);

// A served file on disk, from the game data root.
std::filesystem::path OnDisk(const std::filesystem::path& data_root, const std::string& path);

// The files' TOC entries rewritten and their paths put in guest memory. Once,
// in Archive::Init.
void Apply(guest::Guest& g, const std::vector<File>& files);

// The game:\ path (guest memory) served for `id`, 0 for none.
uint32_t FindLooseFile(uint32_t id);

}  // namespace overlay
