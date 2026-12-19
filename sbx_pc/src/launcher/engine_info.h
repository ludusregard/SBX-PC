// What the engine says about itself (sbx_pc --engine-info, base/launch.h):
// its version and schemas and every setting with its place in the F4 menu.
// Kept beside the engine (engine_info.xml) and made again when the engine's
// size or time changes. The launcher builds its settings tabs from it, so it
// never links the engine.

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace launcher {

struct GameFolder;

struct SettingChoice {
  std::string value, label;
};

struct SettingInfo {
  std::string name, type;  // type: bool, int, float, double, string
  std::string default_value;
  std::string group, subgroup;  // the F4 tab and its group ("Section/Part")
  std::string label, description;
  bool restart = false;  // applies at the next start
  bool profile = false;  // kept in the profile's file, not the PC's
  std::string requires_file;  // needs this file under the game data (grayed out without it)
  std::string requires_text;  // why, shown with it
  std::optional<int> min, max;  // a slider
  std::string format;           // the slider's text
  std::vector<SettingChoice> choices;
};

struct EngineInfo {
  std::string name, version;
  int content_schema = 0, table_schema = 0;
  std::vector<SettingInfo> settings;

  const SettingInfo* Find(const std::string& name) const;
};

bool ParseEngineInfo(const std::string& text, EngineInfo& info, std::string& error);

// From the cache beside the engine, else by running it (and caching it).
bool LoadEngineInfo(const GameFolder& game, EngineInfo& info, std::string& error);

// The F4 menu's layout: tabs in its order, each tab's sections (a group's
// part before '/') and their parts, rows in name order with width and
// height first.
struct SettingsSection {
  std::string name;
  std::vector<const SettingInfo*> rows;
  std::vector<std::pair<std::string, std::vector<const SettingInfo*>>> parts;
};

struct SettingsTab {
  std::string name;
  std::vector<SettingsSection> sections;
};

std::vector<SettingsTab> Layout(const EngineInfo& info);

}  // namespace launcher
