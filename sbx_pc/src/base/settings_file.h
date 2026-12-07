// sbx.toml next to sbx.exe: one flat `name = value` per line, with no
// [sections], since the SDK would read `[Input]` `mnk_mode` as a flag named
// `Input_mnk_mode`. Load reads ours at every start; ReXGlue reads its cvars
// from the same file right after. The F4 menu's Save button calls Save.

#pragma once

#include "base/settings.h"

#include <rex/cvar.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace settings_file {

// PathConfig::config_path; set before the SDK loads it.
void SetPath(const std::filesystem::path& path);
const std::filesystem::path& Path();

// A missing file is no error. Lines that aren't ours are left to the SDK.
// Returns how many settings were set from the file.
int Load();

// The text after '=', comment cut, as plain text: strings unescaped, anything
// else as it stands. False for an unfinished or badly escaped string.
bool ReadTOMLValue(std::string_view text, std::string& out);

std::string TOMLValue(rex::cvar::FlagType type, std::string_view value);
std::string TOMLValue(sbx::SettingType type, std::string_view value);

struct Entry {
  std::string name;
  std::string value;     // TOMLValue's text
  bool is_default = false;
  std::string section;   // comment over new lines, e.g. "Graphics / Window"
};

// Writes `entries`, keeping everything else: existing settings get their value
// replaced in place, new non-default ones go under their section's comment
// before any table, and other lines are kept. Written to a temporary file,
// then moved over the old one.
bool Save(const std::vector<Entry>& entries, std::string& error);

}  // namespace settings_file
