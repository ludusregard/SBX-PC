// The launcher's settings tabs: the F4 menu's tabs, groups and widgets, built
// from the engine's info, editing the PC's sbx.toml and the profile's (each
// row says which). A change is written as it's made.

#pragma once

#include "launcher/engine_info.h"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace launcher {

class SettingsPage {
 public:
  // The game folder's files (its sbx.toml and ADDON_DATA languages) and the
  // profile's sbx.toml (empty: none). `data_folder` is the game data (the
  // settings' required files are under it; empty: the game folder's ASSETS).
  void Open(const EngineInfo& info, const std::filesystem::path& game_folder,
            const std::filesystem::path& pc_file, const std::filesystem::path& profile_file,
            const std::filesystem::path& data_folder = {});
  bool IsOpen() const { return open_; }
  // A setting's value as the engine would read it (the profile's, else the
  // game folder's, else its default).
  std::string SettingValue(const std::string& name) const { return ValueOf(name); }
  // Writes a setting as its row does (the launcher's Home language list).
  void SetValue(const std::string& name, const std::string& value);
  // The `language` setting's choices: value, label ("" automatic, ADDON_DATA's
  // languages, and the disc's JP when ADDON_DATA has none).
  std::vector<std::pair<std::string, std::string>> LanguageChoices() const;
  // A setting's fixed choices: value, label (the launcher's region list).
  std::vector<std::pair<std::string, std::string>> Choices(const std::string& name) const;

  const std::vector<SettingsTab>& Tabs() const { return tabs_; }
  void DrawTab(const SettingsTab& tab);

  // The last write's error, empty if it worked.
  const std::string& Error() const { return error_; }

 private:
  struct Language {
    std::string code, name;
  };

  std::string Value(const SettingInfo& setting) const;
  std::string ValueOf(const std::string& name) const;
  bool InProfile(const SettingInfo& setting) const;
  void Set(const SettingInfo& setting, const std::string& value);
  void UsePcValue(const SettingInfo& setting);
  void KeptIn(const SettingInfo& setting);
  bool Disabled(const SettingInfo& setting) const;
  bool Missing(const SettingInfo& setting) const;
  void Row(const SettingInfo& setting);
  void Table(const std::vector<const SettingInfo*>& rows);
  bool Combo(const std::string& value, const std::vector<std::pair<std::string, std::string>>& options,
             std::string& picked);

  bool open_ = false;
  EngineInfo info_;
  std::vector<SettingsTab> tabs_;
  std::filesystem::path pc_file_, profile_file_;
  std::filesystem::path data_folder_;
  std::map<std::string, std::string> pc_, profile_;
  std::vector<Language> languages_;
  std::string error_;
};

}  // namespace launcher
