// The settings files the launcher edits: the PC's (<game>/sbx.toml) and the
// profile's (<profile>/sbx.toml), in the engine's format (base/settings_file.h):
// one flat `name = value` per line before any [table]. Written the engine's
// way: values replaced in place, new ones under their section's comment,
// everything else kept.

#pragma once

#include "launcher/engine_info.h"

#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace launcher::settings_files {

// name -> value as plain text (strings unquoted). A missing file reads empty.
std::map<std::string, std::string> Read(const std::filesystem::path& file);

// The text after '=' as plain text. False for a bad string.
bool ReadTomlValue(std::string_view text, std::string& out);
// `value` as a TOML scalar of `type` ("bool", "int", "float", "double", "string").
std::string TomlValue(std::string_view type, std::string_view value);

struct Change {
  std::string name;
  std::string value;  // TomlValue's text
  bool is_default = false;  // a default adds no new line (an existing one is replaced)
  std::string section;  // comment over new lines, e.g. "Graphics / Window"
  bool remove = false;  // the line goes
};

// `header`: the comment a new file starts with.
bool Write(const std::filesystem::path& file, const std::vector<Change>& changes,
           std::span<const char* const> header, std::string& error);

// A setting's value as the engine will read it: the profile's file for a
// profile setting, then the PC's, then the default.
std::string Effective(const SettingInfo& setting, const std::map<std::string, std::string>& pc,
                      const std::map<std::string, std::string>& profile);

// Writes `changed` (name -> plain value) to the PC's file or the profile's by
// each setting's scope. With no profile file everything goes to the PC's.
bool Save(const EngineInfo& info, const std::map<std::string, std::string>& changed,
          const std::filesystem::path& pc_file, const std::filesystem::path& profile_file,
          std::string& error);

// Writes one string setting to the PC's file (an empty value: the default).
bool SavePcString(const std::string& name, const std::string& value, const std::filesystem::path& pc_file,
                  std::string& error);

// Takes a setting out of the profile's file: the PC's value applies again.
bool UsePcValue(const std::string& name, const std::filesystem::path& profile_file, std::string& error);

}  // namespace launcher::settings_files
