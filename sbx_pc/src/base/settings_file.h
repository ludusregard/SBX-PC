// sbx.toml next to sbx.exe (the PC's settings) and, with a profile
// (base/paths.h), the profile's sbx.toml with the player's settings
// (base/settings_scope.h), read over the PC's. One flat `name = value` per line, with no
// [sections], since the SDK would read `[Input]` `mnk_mode` as a flag named
// `Input_mnk_mode`. Load reads ours at every start; ReXGlue reads its cvars
// from the same file right after. The F4 menu's Save button calls Save.

#pragma once

#include "base/settings.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace settings_file {

// PathConfig::config_path; set before the SDK loads it.
void SetPath(const std::filesystem::path& path);
const std::filesystem::path& Path();

// The profile's settings file; empty (the default) for none.
void SetProfilePath(const std::filesystem::path& path);
const std::filesystem::path& ProfilePath();

// A missing file is no error. Lines that aren't ours are left to the SDK.
// Then the profile's file, for the profile's settings only. Returns how many
// settings were set from the files.
int Load();

// The text after '=', comment cut, as plain text: strings unescaped, anything
// else as it stands. False for an unfinished or badly escaped string.
bool ReadTOMLValue(std::string_view text, std::string& out);

// `value` as a TOML scalar of `type` (strings quoted and escaped).
std::string TOMLValue(sbx::SettingType type, std::string_view value);

struct Entry {
  std::string name;
  std::string value;     // TOMLValue's text
  bool is_default = false;
  std::string section;   // comment over new lines, e.g. "Graphics / Window"
};

// Writes `entries` (the profile's settings to the profile's file when there
// is one, the rest to the PC's), keeping everything else: existing settings get their value
// replaced in place, new non-default ones go under their section's comment
// before any table, and other lines are kept. Written to a temporary file,
// then moved over the old one.
bool Save(const std::vector<Entry>& entries, std::string& error);

}  // namespace settings_file
