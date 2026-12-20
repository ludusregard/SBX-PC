// Patch loader: Archive::Init's overrides (PATCH_DATA, the mod packages, the
// chosen language's files; hooks/overlay.h) and the languages for the menus.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace guest {
struct Guest;
}

namespace patch_loader {

// Archive::Init (sub_8209E348): the game's, then the overrides applied.
void InitArchive(guest::Guest& g, uint32_t worker_pool, uint32_t bytes);
// Archive::FindLooseFile (sub_8209D9F8): an override's path first, else the
// game's (0 for none).
uint32_t FindLooseFile(uint32_t id);

// The game data root (assets/). Set by SbxApp before the game starts.
void SetGameDataRoot(const std::filesystem::path& root);
std::filesystem::path GameDataRoot();

// The file an archive id is served from, or empty: the .DAT's (or made in
// memory). After Archive::Init.
std::filesystem::path FileOf(uint32_t id);

// A <Language> of ADDON_DATA/ADDON.xml.
struct Language {
  std::string code;    // EN, JP, ESP...
  std::string name;    // what the menu shows
  std::string script;  // its Font script, else DEFAULT
};

// Any thread, after Archive::Init. Empty if there are none / languages are off.
std::vector<Language> Languages();
std::string ActiveLanguage();

}  // namespace patch_loader
