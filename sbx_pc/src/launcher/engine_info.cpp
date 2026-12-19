#include "launcher/engine_info.h"

#include "launcher/games.h"
#include "launcher/paths.h"
#include "launcher/xml.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <map>
#include <system_error>

namespace launcher {

namespace {

constexpr char kCacheFile[] = "engine_info.xml";

int ToInt(const std::string& text) {
  int value = 0;
  std::from_chars(text.data(), text.data() + text.size(), value);
  return value;
}

std::string Text(const std::string& head, const std::string& name) {
  std::string value = xml::Attribute(head, name);
  for (size_t at; (at = value.find("&#10;")) != std::string::npos;) {
    value.replace(at, 5, "\n");
  }
  return value;
}

// The engine's size and time: a new build gets its info again.
std::string EngineKey(const std::filesystem::path& exe) {
  std::error_code ec;
  const uintmax_t size = std::filesystem::file_size(exe, ec);
  if (ec) {
    return {};
  }
  const auto time = std::filesystem::last_write_time(exe, ec);
  return std::to_string(size) + ":" + std::to_string(time.time_since_epoch().count());
}

}  // namespace

const SettingInfo* EngineInfo::Find(const std::string& setting) const {
  for (const SettingInfo& s : settings) {
    if (s.name == setting) {
      return &s;
    }
  }
  return nullptr;
}

bool ParseEngineInfo(const std::string& text, EngineInfo& info, std::string& error) {
  const auto roots = xml::Elements(text, "Engine");
  if (roots.empty()) {
    error = "the engine info has no <Engine>";
    return false;
  }
  const xml::Element& root = roots.front();
  info = {};
  info.name = xml::Attribute(root.head, "Name");
  info.version = xml::Attribute(root.head, "Version");
  info.content_schema = ToInt(xml::Attribute(root.head, "ContentSchema"));
  info.table_schema = ToInt(xml::Attribute(root.head, "TableSchema"));
  for (const xml::Element& e : xml::Elements(root.body, "Setting")) {
    SettingInfo s;
    s.name = xml::Attribute(e.head, "Name");
    s.type = xml::Attribute(e.head, "Type");
    s.default_value = xml::Attribute(e.head, "Default");
    s.group = xml::Attribute(e.head, "Group");
    s.subgroup = xml::Attribute(e.head, "Subgroup");
    s.label = xml::Attribute(e.head, "Label");
    s.description = Text(e.head, "Description");
    s.restart = xml::Attribute(e.head, "Restart") == "1";
    s.profile = xml::Attribute(e.head, "Scope") == "profile";
    s.requires_file = xml::Attribute(e.head, "Requires");
    s.requires_text = Text(e.head, "RequiresText");
    const std::string min = xml::Attribute(e.head, "Min"), max = xml::Attribute(e.head, "Max");
    if (!min.empty() && !max.empty()) {
      s.min = ToInt(min);
      s.max = ToInt(max);
      s.format = xml::Attribute(e.head, "Format");
    }
    for (const xml::Element& c : xml::Elements(e.body, "Choice")) {
      s.choices.push_back({xml::Attribute(c.head, "Value"), xml::Attribute(c.head, "Label")});
    }
    if (s.name.empty() || s.type.empty()) {
      error = "a <Setting> without Name or Type";
      return false;
    }
    if (s.label.empty()) {
      s.label = s.name;
    }
    if (s.group.empty()) {
      s.group = "Game";
    }
    if (s.subgroup.empty()) {
      s.subgroup = "Other";
    }
    info.settings.push_back(std::move(s));
  }
  return true;
}

bool LoadEngineInfo(const GameFolder& game, EngineInfo& info, std::string& error) {
  const std::filesystem::path exe = game.folder / PathFromUtf8(game.game.engine);
  const std::string key = EngineKey(exe);
  if (key.empty()) {
    error = "the engine " + Utf8(exe) + " isn't there";
    return false;
  }
  const std::filesystem::path cache = game.folder / kCacheFile;
  std::string text;
  if (xml::ReadFile(cache, text)) {
    const auto roots = xml::Elements(text, "EngineInfo");
    if (!roots.empty() && xml::Attribute(roots.front().head, "Engine") == key &&
        ParseEngineInfo(roots.front().body, info, error)) {
      return true;
    }
  }
  const std::filesystem::path written = game.folder / "engine_info.tmp";
  std::error_code ec;
  std::filesystem::remove(written, ec);
  const int code = RunEngine(game, {"--engine-info=" + Utf8(written)}, error);
  if (code != 0 || !xml::ReadFile(written, text)) {
    if (error.empty()) {
      error = "the engine didn't write its info (exit code " + std::to_string(code) + ")";
    }
    std::filesystem::remove(written, ec);
    return false;
  }
  std::filesystem::remove(written, ec);
  if (!ParseEngineInfo(text, info, error)) {
    return false;
  }
  const size_t start = text.find("<Engine");
  const std::string body = start == std::string::npos ? text : text.substr(start);
  std::string ignored;
  xml::WriteFile(cache,
                 "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                 "<!-- Written by the launcher from the engine's --engine-info; made again when the engine changes. -->\n"
                 "<EngineInfo" + xml::Attr("Engine", key) + ">\n" + body + "</EngineInfo>\n",
                 ignored);
  return true;
}

std::vector<SettingsTab> Layout(const EngineInfo& info) {
  // F4's order (renderer/overlay.cpp): these tabs first, the rest by name;
  // the Graphics tab's sections in this order, the rest by name.
  static constexpr std::array<const char*, 6> kTabs = {"Graphics", "Game",    "Overrides",
                                                       "Logging",  "ReXGlue", "Renderer"};
  static constexpr std::array<const char*, 6> kGraphicsOrder = {
      "Window", "Graphics API", "Renderer", "Enhancements", "Game", "Debugging"};
  std::map<std::string, std::map<std::string, std::vector<const SettingInfo*>>> tabs;
  for (const SettingInfo& s : info.settings) {
    tabs[s.group][s.subgroup].push_back(&s);
  }
  auto rank = [](const SettingInfo* s) { return s->name == "width" ? 0 : s->name == "height" ? 1 : 2; };
  std::vector<std::string> tab_order;
  for (const char* tab : kTabs) {
    if (tabs.contains(tab)) {
      tab_order.push_back(tab);
    }
  }
  for (const auto& [tab, groups] : tabs) {
    if (std::find(tab_order.begin(), tab_order.end(), tab) == tab_order.end()) {
      tab_order.push_back(tab);
    }
  }
  std::vector<SettingsTab> out;
  for (const std::string& tab_name : tab_order) {
    SettingsTab& tab = out.emplace_back();
    tab.name = tab_name;
    std::map<std::string, SettingsSection> sections;
    for (auto& [group, rows] : tabs[tab_name]) {
      std::sort(rows.begin(), rows.end(), [&](const SettingInfo* a, const SettingInfo* b) {
        return std::pair(rank(a), a->name) < std::pair(rank(b), b->name);
      });
      const size_t slash = group.find('/');
      SettingsSection& section = sections[group.substr(0, slash)];
      section.name = group.substr(0, slash);
      if (slash == std::string::npos) {
        section.rows = rows;
      } else {
        section.parts.emplace_back(group.substr(slash + 1), rows);
      }
    }
    std::vector<std::string> order;
    if (tab_name == "Graphics") {
      for (const char* name : kGraphicsOrder) {
        if (sections.contains(name)) {
          order.push_back(name);
        }
      }
    }
    for (const auto& [name, section] : sections) {
      if (std::find(order.begin(), order.end(), name) == order.end()) {
        order.push_back(name);
      }
    }
    for (const std::string& name : order) {
      tab.sections.push_back(std::move(sections[name]));
    }
  }
  return out;
}

}  // namespace launcher
