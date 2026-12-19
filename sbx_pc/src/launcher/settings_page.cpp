#include "base/text.h"
#include "launcher/settings_page.h"

#include "launcher/paths.h"
#include "launcher/settings_files.h"
#include "launcher/text.h"
#include "launcher/xml.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <format>

namespace launcher {

using text::L;

namespace {

constexpr ImVec4 kWarning{1.0f, 0.75f, 0.3f, 1.0f};

using base::Upper;

// SDL's displays, by name; the engine's display setting counts them from 1.
std::vector<std::string> DisplayNames() {
  std::vector<std::string> names;
  int count = 0;
  if (SDL_DisplayID* displays = SDL_GetDisplays(&count)) {
    for (int i = 0; i < count; ++i) {
      const char* name = SDL_GetDisplayName(displays[i]);
      names.push_back(name ? name : "");
    }
    SDL_free(displays);
  }
  return names;
}

}  // namespace

void SettingsPage::Open(const EngineInfo& info, const std::filesystem::path& game_folder,
                        const std::filesystem::path& pc_file, const std::filesystem::path& profile_file,
                        const std::filesystem::path& data_folder) {
  info_ = info;
  data_folder_ = data_folder.empty() ? game_folder / "ASSETS" : data_folder;
  tabs_ = Layout(info_);
  pc_file_ = pc_file;
  profile_file_ = profile_file;
  pc_ = settings_files::Read(pc_file);
  profile_ = profile_file.empty() ? std::map<std::string, std::string>() : settings_files::Read(profile_file);
  error_.clear();
  // The languages ADDON_DATA has, as the engine finds them (the game
  // folder's layer, else the one in the assets).
  languages_.clear();
  for (const char* folder : {"ADDON_DATA", "ASSETS/ADDON_DATA"}) {
    std::string text;
    if (!xml::ReadFile(game_folder / folder / "ADDON.xml", text)) {
      continue;
    }
    for (const xml::Element& e : xml::Elements(text, "Language")) {
      const std::string code = Upper(xml::Attribute(e.head, "Code"));
      if (!code.empty()) {
        languages_.push_back({code, xml::Attribute(e.head, "Name")});
      }
    }
    break;
  }
  open_ = true;
}

std::string SettingsPage::Value(const SettingInfo& setting) const {
  return settings_files::Effective(setting, pc_, profile_);
}

std::string SettingsPage::ValueOf(const std::string& name) const {
  const SettingInfo* setting = info_.Find(name);
  return setting ? Value(*setting) : std::string();
}

bool SettingsPage::InProfile(const SettingInfo& setting) const {
  return setting.profile && !profile_file_.empty();
}

void SettingsPage::Set(const SettingInfo& setting, const std::string& value) {
  error_.clear();
  if (!settings_files::Save(info_, {{setting.name, value}}, pc_file_, profile_file_, error_)) {
    return;
  }
  (InProfile(setting) ? profile_ : pc_)[setting.name] = value;
}

void SettingsPage::SetValue(const std::string& name, const std::string& value) {
  if (const SettingInfo* setting = info_.Find(name)) {
    Set(*setting, value);
  }
}

std::vector<std::pair<std::string, std::string>> SettingsPage::LanguageChoices() const {
  std::vector<std::pair<std::string, std::string>> options;
  options.push_back({"", L("Automatic (the system's language)")});
  bool has_jp = false;
  for (const Language& language : languages_) {
    options.push_back({language.code, language.name + " (" + language.code + ")"});
    has_jp |= language.code == "JP";
  }
  if (!has_jp) {
    options.push_back({"JP", L("Japanese (JP, the disc's)")});
  }
  return options;
}

std::vector<std::pair<std::string, std::string>> SettingsPage::Choices(const std::string& name) const {
  std::vector<std::pair<std::string, std::string>> options;
  if (const SettingInfo* setting = info_.Find(name)) {
    for (const SettingChoice& choice : setting->choices) {
      options.push_back({choice.value, L(choice.label)});
    }
  }
  return options;
}

void SettingsPage::UsePcValue(const SettingInfo& setting) {
  error_.clear();
  if (settings_files::UsePcValue(setting.name, profile_file_, error_)) {
    profile_.erase(setting.name);
  }
}

// Which file the value is kept in. A profile setting the profile hasn't
// changed shows the PC's value; a changed one can go back to it.
void SettingsPage::KeptIn(const SettingInfo& setting) {
  if (!InProfile(setting)) {
    ImGui::TextDisabled("%s", L("PC"));
    return;
  }
  if (!profile_.contains(setting.name)) {
    ImGui::TextDisabled("%s", L("Profile (PC's)"));
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("%s", L("The profile uses this PC's value; a change is kept in the profile."));
    }
    return;
  }
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(L("Profile"));
  ImGui::SameLine();
  if (ImGui::SmallButton(L("Reset"))) {
    UsePcValue(setting);
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip(L("Use this PC's value: %s"), settings_files::Effective(setting, pc_, {}).c_str());
  }
}

// A file the setting needs (the engine's Requires) that the game data lacks.
bool SettingsPage::Missing(const SettingInfo& setting) const {
  if (setting.requires_file.empty()) {
    return false;
  }
  std::error_code error;
  return !std::filesystem::is_regular_file(data_folder_ / PathFromUtf8(setting.requires_file), error);
}

// As the F4 menu has them: what a setting does nothing without.
bool SettingsPage::Disabled(const SettingInfo& setting) const {
  if (Missing(setting)) {
    return true;
  }
  const std::string& name = setting.name;
  const bool native_scale = ValueOf("render_scale") == "100";
  return (name == "upscaler" && native_scale) || (name == "anti_aliasing" && !native_scale) ||
         (name == "msaa" && !(native_scale && ValueOf("anti_aliasing") == "msaa")) ||
         (name == "ssgi" && ValueOf("ao") != "true") ||
         ((name == "bezel_width" || name == "display_angle") && ValueOf("span_displays") != "true") ||
         ((name == "tick_replay_ui" || name == "tick_replay_reflection_map" ||
           name == "tick_replay_light_lag_fix" || name == "tick_replay_self_test" ||
           name == "tick_replay_move_constants" || name == "log_tick_replay") &&
          ValueOf("tick_replay") == "off");
}

bool SettingsPage::Combo(const std::string& value,
                         const std::vector<std::pair<std::string, std::string>>& options, std::string& picked) {
  std::string shown = value;
  for (const auto& [option, label] : options) {
    if (option == value) {
      shown = label;
    }
  }
  bool changed = false;
  if (ImGui::BeginCombo("##v", shown.c_str())) {
    for (const auto& [option, label] : options) {
      if (ImGui::Selectable(label.c_str(), option == value)) {
        picked = option;
        changed = true;
      }
    }
    ImGui::EndCombo();
  }
  return changed;
}

void SettingsPage::Row(const SettingInfo& setting) {
  const std::string& name = setting.name;
  const std::string value = Value(setting);
  ImGui::PushID(name.c_str());
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  if (setting.restart) {
    ImGui::TextColored(kWarning, L("%s (restart)"), L(setting.label));
  } else {
    ImGui::TextUnformatted(L(setting.label));
  }
  if (ImGui::IsItemHovered()) {
    std::string tip = setting.description.empty() ? std::string() : L(setting.description);
    if (!tip.empty()) {
      tip += "\n";
    }
    tip += text::F("Default: {}", setting.default_value);
    tip += "\n";
    tip += L(setting.profile ? "Kept in the profile." : "Kept on this PC.");
    if (Missing(setting)) {
      tip += "\n" + text::F("Not available: {}", L(setting.requires_text));
    }
    tip += "\n";
    tip += L("Right-click to reset.");
    ImGui::SetTooltip("%s", tip.c_str());
  }
  if (ImGui::BeginPopupContextItem("reset")) {
    if (InProfile(setting) && profile_.contains(name) && ImGui::MenuItem(L("Use this PC's value"))) {
      UsePcValue(setting);
    }
    if (ImGui::MenuItem(L("Reset to default"))) {
      Set(setting, setting.default_value);
    }
    ImGui::EndPopup();
  }
  ImGui::TableNextColumn();
  ImGui::SetNextItemWidth(-1.0f);
  ImGui::BeginDisabled(Disabled(setting));
  std::string picked;
  if (setting.type == "bool") {
    bool on = value == "true" || value == "1";
    if (ImGui::Checkbox("##v", &on)) {
      Set(setting, on ? "true" : "false");
    }
  } else if (name == "display" && setting.type == "int") {
    const std::vector<std::string> names = DisplayNames();
    std::vector<std::pair<std::string, std::string>> options = {{"0", L("Main")}};
    for (size_t i = 0; i < names.size(); ++i) {
      options.push_back({std::to_string(i + 1), std::format("{}: {}", i + 1, names[i])});
    }
    if (std::none_of(options.begin(), options.end(), [&](const auto& o) { return o.first == value; })) {
      options.push_back({value, text::F("{} (not connected)", value)});
    }
    if (Combo(value, options, picked)) {
      Set(setting, picked);
    }
  } else if (name == "language" || name == "movie_language") {
    std::vector<std::pair<std::string, std::string>> options = LanguageChoices();
    if (name == "movie_language") {
      options.front().second = L("Same as the game's language");
      if (std::none_of(languages_.begin(), languages_.end(), [](const Language& l) { return l.code == "JP"; })) {
        options.pop_back();
      }
      options.push_back({"DISC", L("The disc's movies")});
    }
    if (Combo(value, options, picked)) {
      Set(setting, picked);
    }
  } else if (!setting.choices.empty()) {
    std::vector<std::pair<std::string, std::string>> options;
    for (const SettingChoice& choice : setting.choices) {
      options.push_back({choice.value, L(choice.label)});
    }
    if (Combo(value, options, picked)) {
      Set(setting, picked);
    }
  } else if (setting.type == "int" && setting.min && setting.max) {
    int number = std::atoi(value.c_str());
    ImGui::SliderInt("##v", &number, *setting.min, *setting.max,
                     setting.format.empty() ? "%d" : setting.format.c_str());
    if (ImGui::IsItemDeactivatedAfterEdit()) {
      Set(setting, std::to_string(number));
    }
  } else if (setting.type == "int") {
    int number = std::atoi(value.c_str());
    if (ImGui::InputInt("##v", &number, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue)) {
      Set(setting, std::to_string(number));
    }
  } else if (setting.type == "float" || setting.type == "double") {
    double number = std::atof(value.c_str());
    if (ImGui::InputDouble("##v", &number, 0.0, 0.0, "%.4f", ImGuiInputTextFlags_EnterReturnsTrue)) {
      Set(setting, std::format("{}", number));
    }
  } else {
    char buffer[256];
    std::snprintf(buffer, sizeof(buffer), "%s", value.c_str());
    if (ImGui::InputText("##v", buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
      Set(setting, buffer);
    }
  }
  ImGui::EndDisabled();
  ImGui::TableNextColumn();
  KeptIn(setting);
  ImGui::PopID();
}

void SettingsPage::Table(const std::vector<const SettingInfo*>& rows) {
  if (!ImGui::BeginTable("settings", 3,
                         ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                             ImGuiTableFlags_SizingStretchProp)) {
    return;
  }
  ImGui::TableSetupColumn(L("Setting"), ImGuiTableColumnFlags_WidthStretch, 0.55f);
  ImGui::TableSetupColumn(L("Value"), ImGuiTableColumnFlags_WidthStretch, 0.45f);
  // Wide enough for the column's longest text in the language in use.
  const float kept_in = ImGui::CalcTextSize(L("Profile (PC's)")).x + ImGui::GetStyle().CellPadding.x * 2.0f;
  ImGui::TableSetupColumn(L("Kept in"), ImGuiTableColumnFlags_WidthFixed, std::max(150.0f, kept_in));
  for (const SettingInfo* row : rows) {
    Row(*row);
  }
  ImGui::EndTable();
}

void SettingsPage::DrawTab(const SettingsTab& tab) {
  ImGui::PushID(tab.name.c_str());
  for (const SettingsSection& section : tab.sections) {
    ImGui::PushID(section.name.c_str());
    if (ImGui::CollapsingHeader((L(section.name) + std::string("###") + section.name).c_str(),
                                ImGuiTreeNodeFlags_DefaultOpen)) {
      if (!section.rows.empty()) {
        Table(section.rows);
      }
      for (const auto& [part, rows] : section.parts) {
        ImGui::PushID(part.c_str());
        if (ImGui::TreeNodeEx((L(part) + std::string("###") + part).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
          Table(rows);
          ImGui::TreePop();
        }
        ImGui::PopID();
      }
    }
    ImGui::PopID();
  }
  ImGui::PopID();
}

}  // namespace launcher
