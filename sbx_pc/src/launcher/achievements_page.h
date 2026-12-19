// The achievements a profile shows (Home's Achievements): the selected game's (the
// install's ACHIEVEMENTS/<SBX|ITC>/achievements.xml and its pictures, the
// language pack's ADDON_DATA/LANGUAGE/ACHIEVEMENTS.xml texts over them, as
// system/achievements.cpp reads them) and the profile's unlocks.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace launcher {

struct AchievementRow {
  uint32_t id = 0, points = 0, flags = 0;
  std::string name, description, locked;
  std::filesystem::path picture;  // empty: none
  uint64_t unlocked = 0;          // Windows file time; 0: locked
  bool hidden() const { return (flags & 0x8) == 0; }
};

struct AchievementList {
  std::vector<AchievementRow> rows;
  std::string secret_name = "Secret achievement";
  std::string secret_description = "Keep playing to unlock this achievement.";
  bool installed = false;  // the install's list was found (pictures, all the ids)
};

// `content`: the game data folder (ASSETS); `addon`: its ADDON_DATA; `unlocks`:
// the profile's unlocks file (empty: none); `language`: "en", "ja", ...
AchievementList ReadAchievements(const std::filesystem::path& content, const std::filesystem::path& addon,
                                 const std::filesystem::path& unlocks, const std::string& language);

// The language code the achievements use for the engine's --language value
// ("" is EN, as the engine picks it when the language pack has English).
std::string AchievementLanguage(const std::string& language_setting);

// Draws the list (pictures loaded on first use), leaving `bottom_reserve` below.
void DrawAchievements(const AchievementList& list, float bottom_reserve);

}  // namespace launcher
