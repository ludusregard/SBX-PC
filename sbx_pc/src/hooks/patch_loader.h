// Patch loader: archive overrides from PATCH_DATA and the chosen language's
// files from ADDON_DATA.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace patch_loader {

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
