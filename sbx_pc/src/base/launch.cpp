#include "base/launch.h"

#include "base/setting_choices.h"
#include "base/settings.h"
#include "base/settings_scope.h"
#include "base/utf8_path.h"
#include "base/version.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string_view>
#include <system_error>

namespace sbx::launch {

namespace {

Options g_options;

using base::PathFromUtf8;

// "--name=value" or "--name value": the value, and how many arguments it took.
bool Take(std::span<const std::string> args, size_t i, std::string_view name, std::string& value,
          size_t& taken) {
  const std::string& arg = args[i];
  const std::string flag = "--" + std::string(name);
  if (arg.rfind(flag + "=", 0) == 0) {
    value = arg.substr(flag.size() + 1);
    taken = 1;
    return true;
  }
  if (arg == flag && i + 1 < args.size()) {
    value = args[i + 1];
    taken = 2;
    return true;
  }
  return false;
}

}  // namespace

const Options& Get() { return g_options; }

namespace {

std::string Escaped(std::string_view text) {
  std::string out;
  for (char c : text) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\n': out += "&#10;"; break;
      default: out += c; break;
    }
  }
  return out;
}

std::string Attr(std::string_view name, std::string_view value) {
  return " " + std::string(name) + "=\"" + Escaped(value) + "\"";
}

std::string_view TypeName(SettingType type) {
  switch (type) {
    case SettingType::kBool: return "bool";
    case SettingType::kInt: return "int";
    case SettingType::kFloat: return "float";
    case SettingType::kDouble: return "double";
    case SettingType::kString: return "string";
  }
  return "string";
}

}  // namespace

// Every setting with its F4 place and the file it's kept in (pc or profile).
std::string EngineInfo() {
  std::string out = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Engine";
  out += Attr("Name", kName);
  out += Attr("Version", kVersion);
  out += Attr("ContentSchema", std::to_string(kContentSchema));
  out += Attr("TableSchema", std::to_string(kTableSchema));
  out += Attr("Games", "sbx itc");
  out += ">\n";
  for (const SettingBase* setting : settings::All()) {
    std::string tab(setting->group()), group(setting->subgroup());
    if (tab.empty()) {
      tab = "Game";
      group = "Other";
    } else if (group.empty()) {
      group = "Other";
    }
    out += "  <Setting" + Attr("Name", setting->name()) + Attr("Type", TypeName(setting->type())) +
           Attr("Default", setting->DefaultText()) + Attr("Group", tab) + Attr("Subgroup", group) +
           Attr("Label", setting->name()) + Attr("Description", setting->description()) +
           Attr("Restart", setting->restart() ? "1" : "0") +
           (setting->required_file().empty()
                ? std::string()
                : Attr("Requires", setting->required_file()) + Attr("RequiresText", setting->required_text())) +
           Attr("Scope", settings::ProfileScoped(tab, group, setting->name()) ? "profile" : "pc");
    if (const std::optional<settings::Range> range = settings::SliderRange(setting->name())) {
      out += Attr("Min", std::to_string(range->min)) + Attr("Max", std::to_string(range->max)) +
             Attr("Format", range->format);
    }
    const std::vector<settings::Choice> choices = settings::Choices(setting->name());
    if (choices.empty()) {
      out += "/>\n";
      continue;
    }
    out += ">\n";
    for (const settings::Choice& choice : choices) {
      out += "    <Choice" + Attr("Value", choice.value) + Attr("Label", choice.label) + "/>\n";
    }
    out += "  </Setting>\n";
  }
  out += "</Engine>\n";
  return out;
}

std::vector<size_t> Apply(std::span<const std::string> args) {
  std::vector<size_t> used;
  std::string info_path;
  for (size_t i = 1; i < args.size();) {
    if (args[i] == "--") {
      break;
    }
    std::string value;
    size_t taken = 0;
    if (Take(args, i, "game-root", value, taken)) {
      g_options.game_root = PathFromUtf8(value);
    } else if (Take(args, i, "assets", value, taken)) {
      g_options.assets = PathFromUtf8(value);
    } else if (Take(args, i, "content", value, taken)) {
      g_options.content.push_back(PathFromUtf8(value));
    } else if (Take(args, i, "settings", value, taken)) {
      g_options.settings = PathFromUtf8(value);
    } else if (Take(args, i, "profile", value, taken)) {
      g_options.profile = PathFromUtf8(value);
    } else if (Take(args, i, "mod-list", value, taken)) {
      g_options.mod_list = PathFromUtf8(value);
    } else if (Take(args, i, "course-source", value, taken)) {
      for (char& c : value) {
        c = char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
      }
      g_options.course_source = value;
    } else if (Take(args, i, "engine-info", value, taken)) {
      info_path = value;
    } else {
      ++i;
      continue;
    }
    for (size_t k = 0; k < taken; ++k) {
      used.push_back(i + k);
    }
    i += taken;
  }
  if (g_options.assets.empty() && !g_options.game_root.empty()) {
    g_options.assets = g_options.game_root / "ASSETS";
  }
  if (!info_path.empty()) {
    if (info_path == "-") {
      const std::string info = EngineInfo();
      std::fwrite(info.data(), 1, info.size(), stdout);
      std::fflush(stdout);
    } else {
      std::ofstream(PathFromUtf8(info_path), std::ios::binary) << EngineInfo();
    }
    std::exit(0);
  }
  return used;
}

std::filesystem::path PerSourceFile(const std::filesystem::path& folder, const std::string& name) {
  std::vector<std::string> prefixes;
  if (g_options.course_source == "itc") {
    prefixes = {"ITC", "SBX"};
  } else {
    prefixes = {"SBX", "ITC"};
  }
  std::error_code ec;
  for (const std::string& prefix : prefixes) {
    const auto path = folder / (prefix + "_" + name);
    if (std::filesystem::exists(path, ec)) {
      return path;
    }
  }
  return folder / name;
}

std::filesystem::path LayerParent(const std::filesystem::path& data_root, std::string_view name) {
  for (auto it = g_options.content.rbegin(); it != g_options.content.rend(); ++it) {
    if (it->filename() == std::filesystem::path(name)) {
      return it->parent_path();
    }
  }
  return data_root;
}

}  // namespace sbx::launch
