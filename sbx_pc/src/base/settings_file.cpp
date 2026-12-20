// Lines are matched by key, not parsed as a whole TOML document: a key line
// is `name = value` before the first [table], with one TOML scalar. Tables
// (the SDK's [log.levels]) are kept untouched after the settings.

#include "base/settings_file.h"

#include "base/log.h"
#include "base/settings.h"
#include "base/settings_scope.h"
#include "base/text.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <map>
#include <optional>
#include <span>
#include <system_error>

namespace settings_file {
namespace {

std::filesystem::path g_path;
std::filesystem::path g_profile_path;

// Kept in the profile's file. Not ours (the SDK's cvars): the PC's.
bool InProfile(std::string_view name) {
  const sbx::SettingBase* setting = sbx::settings::Find(name);
  return setting && sbx::settings::ProfileScoped(setting->group(), setting->subgroup(), name);
}

using base::Trim;

bool IsKeyChar(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-';
}

struct KeyLine {
  std::string indent;
  std::string name;
  std::string value;    // the text after '=', trimmed, without the comment
  std::string comment;  // from the '#' on, or empty
};

// Where a value's trailing comment starts, skipping quoted strings; npos if none.
size_t CommentStart(std::string_view value) {
  size_t i = 0;
  while (i < value.size() && std::isspace(static_cast<unsigned char>(value[i]))) {
    i++;
  }
  if (i < value.size() && (value[i] == '"' || value[i] == '\'')) {
    char quote = value[i++];
    while (i < value.size() && value[i] != quote) {
      if (quote == '"' && value[i] == '\\') {
        i++;  // the escaped character
      }
      i++;
    }
    i++;  // the closing quote
  }
  size_t hash = value.find('#', std::min(i, value.size()));
  return hash;
}

std::optional<KeyLine> ParseKeyLine(std::string_view line) {
  size_t start = 0;
  while (start < line.size() && (line[start] == ' ' || line[start] == '\t')) {
    start++;
  }
  size_t end = start;
  while (end < line.size() && IsKeyChar(line[end])) {
    end++;
  }
  if (end == start) {
    return std::nullopt;
  }
  size_t equals = end;
  while (equals < line.size() && (line[equals] == ' ' || line[equals] == '\t')) {
    equals++;
  }
  if (equals >= line.size() || line[equals] != '=') {
    return std::nullopt;
  }
  KeyLine key;
  key.indent = std::string(line.substr(0, start));
  key.name = std::string(line.substr(start, end - start));
  std::string_view value = line.substr(equals + 1);
  if (size_t hash = CommentStart(value); hash != std::string_view::npos) {
    key.comment = std::string(value.substr(hash));
    value = value.substr(0, hash);
  }
  key.value = std::string(Trim(value));
  return key;
}

bool IsTableHeader(std::string_view line) {
  line = Trim(line);
  return !line.empty() && line.front() == '[';
}

std::string KeyLineText(const std::string& indent, const Entry& entry,
                        const std::string& comment) {
  std::string line = indent + entry.name + " = " + entry.value;
  if (!comment.empty()) {
    line += "  " + comment;
  }
  return line;
}

const char* kNewProfileHeader[] = {
    "# Shutoko Battle X settings of this profile, read over the PC's at every start.",
    "# Written by the Save button in the F4 menu and by the launcher.",
};

const char* kNewFileHeader[] = {
    "# Shutoko Battle X settings, loaded at every start.",
    "# Written by the Save button in the F4 menu; safe to edit by hand while the",
    "# game is closed. One setting per line: name = value (strings in quotes).",
    "# Launch options (--name=value) and SBX_<NAME> variables win over this file.",
};

}  // namespace

void SetPath(const std::filesystem::path& path) {
  g_path = path;
}

const std::filesystem::path& Path() {
  return g_path;
}

void SetProfilePath(const std::filesystem::path& path) {
  g_profile_path = path;
}

const std::filesystem::path& ProfilePath() {
  return g_profile_path;
}

bool ReadTOMLValue(std::string_view text, std::string& out) {
  text = Trim(text);
  out.clear();
  if (text.empty() || (text.front() != '"' && text.front() != '\'')) {
    out = std::string(text);  // true/false or a number, read by the setting
    return true;
  }
  const char quote = text.front();
  if (text.size() < 2 || text.back() != quote) {
    return false;
  }
  std::string_view body = text.substr(1, text.size() - 2);
  if (quote == '\'') {
    out = std::string(body);  // a literal string: no escapes
    return true;
  }
  for (size_t i = 0; i < body.size(); i++) {
    if (body[i] != '\\') {
      out += body[i];
      continue;
    }
    if (++i >= body.size()) {
      return false;
    }
    switch (body[i]) {
      case '"':
        out += '"';
        break;
      case '\\':
        out += '\\';
        break;
      case 'n':
        out += '\n';
        break;
      case 'r':
        out += '\r';
        break;
      case 't':
        out += '\t';
        break;
      case 'b':
        out += '\b';
        break;
      case 'f':
        out += '\f';
        break;
      case 'u':
      case 'U': {
        size_t digits = body[i] == 'u' ? 4 : 8;
        uint32_t code = 0;
        for (size_t d = 1; d <= digits; d++) {
          if (i + d >= body.size() || !std::isxdigit(static_cast<unsigned char>(body[i + d]))) {
            return false;
          }
          char c = char(std::tolower(static_cast<unsigned char>(body[i + d])));
          code = code * 16 + uint32_t(c <= '9' ? c - '0' : c - 'a' + 10);
        }
        i += digits;
        if (code < 0x80) {
          out += char(code);
        } else if (code < 0x800) {
          out += char(0xC0 | (code >> 6));
          out += char(0x80 | (code & 0x3F));
        } else if (code < 0x10000) {
          out += char(0xE0 | (code >> 12));
          out += char(0x80 | ((code >> 6) & 0x3F));
          out += char(0x80 | (code & 0x3F));
        } else {
          out += char(0xF0 | (code >> 18));
          out += char(0x80 | ((code >> 12) & 0x3F));
          out += char(0x80 | ((code >> 6) & 0x3F));
          out += char(0x80 | (code & 0x3F));
        }
        break;
      }
      default:
        return false;
    }
  }
  return true;
}

namespace {

int LoadFile(const std::filesystem::path& path, bool profile) {
  if (path.empty()) {
    return 0;
  }
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return 0;  // no file yet: every setting at its default
  }
  int loaded = 0;
  std::string line;
  int number = 0;
  while (std::getline(file, line)) {
    number++;
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (IsTableHeader(line)) {
      break;  // the SDK's tables: none of ours are in them
    }
    std::optional<KeyLine> key = ParseKeyLine(line);
    if (!key) {
      continue;
    }
    sbx::SettingBase* setting = sbx::settings::Find(key->name);
    if (!setting) {
      sbx::settings::Retired(key->name, path.filename().string());
      continue;  // a removed setting, or nobody's
    }
    if (profile && !InProfile(key->name)) {
      SBX_LOG_WARN("settings: {} line {}: {} is the PC's setting, not the profile's; ignored",
                   path.filename().string(), number, key->name);
      continue;
    }
    std::string value;
    if (!ReadTOMLValue(key->value, value) ||
        !setting->SetText(value, sbx::SettingSource::kConfig)) {
      SBX_LOG_WARN("settings: {} line {}: {} = {} isn't a valid value; kept {}",
                   path.filename().string(), number, key->name, key->value,
                   setting->ValueText());
      continue;
    }
    loaded++;
  }
  SBX_LOG_INFO("settings: read {} setting(s) from {}", loaded, path.string());
  return loaded;
}

}  // namespace

int Load() {
  return LoadFile(g_path, false) + LoadFile(g_profile_path, true);
}

std::string TOMLValue(sbx::SettingType type, std::string_view value) {
  switch (type) {
    case sbx::SettingType::kBool:
      return value == "true" || value == "1" ? "true" : "false";
    case sbx::SettingType::kInt:
      if (!value.empty() &&
          std::all_of(value.begin() + (value.front() == '-' ? 1 : 0), value.end(),
                      [](char c) { return std::isdigit(static_cast<unsigned char>(c)); })) {
        return std::string(value);
      }
      return "0";
    case sbx::SettingType::kFloat:
    case sbx::SettingType::kDouble: {
      std::string number(value);
      if (number.empty()) {
        return "0.0";
      }
      // TOML floats need a fraction or an exponent.
      if (number.find_first_of(".eEni") == std::string::npos) {
        number += ".0";
      }
      return number;
    }
    case sbx::SettingType::kString:
      break;
  }
  // A string, quoted and escaped.
  std::string text = "\"";
  for (char c : value) {
    switch (c) {
      case '"':
        text += "\\\"";
        break;
      case '\\':
        text += "\\\\";
        break;
      case '\n':
        text += "\\n";
        break;
      case '\r':
        text += "\\r";
        break;
      case '\t':
        text += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
          char escaped[8];
          std::snprintf(escaped, sizeof(escaped), "\\u%04X", unsigned(c));
          text += escaped;
        } else {
          text += c;
        }
        break;
    }
  }
  text += '"';
  return text;
}

namespace {

bool SaveFile(const std::filesystem::path& path, const std::vector<Entry>& entries,
              std::span<const char* const> new_header, std::string& error) {
  if (path.empty()) {
    error = "no settings file path";
    return false;
  }

  // CR stripped.
  std::vector<std::string> lines;
  bool existed = false;
  {
    std::ifstream file(path, std::ios::binary);
    if (file) {
      existed = true;
      std::string line;
      while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') {
          line.pop_back();
        }
        lines.push_back(std::move(line));
      }
    }
  }

  std::map<std::string, const Entry*> pending;
  for (const Entry& entry : entries) {
    pending[entry.name] = &entry;
  }

  size_t first_table = lines.size();
  for (size_t i = 0; i < lines.size(); i++) {
    if (IsTableHeader(lines[i])) {
      first_table = i;
      break;
    }
    std::optional<KeyLine> key = ParseKeyLine(lines[i]);
    if (!key) {
      continue;
    }
    auto it = pending.find(key->name);
    if (it == pending.end()) {
      continue;
    }
    lines[i] = KeyLineText(key->indent, *it->second, key->comment);
    pending.erase(it);
  }

  // New settings, by section, before the first table; defaults add nothing.
  std::map<std::string, std::vector<const Entry*>> sections;
  for (const auto& [name, entry] : pending) {
    if (!entry->is_default) {
      sections[entry->section].push_back(entry);
    }
  }
  // A section whose comment already exists gets its new settings after the
  // ones under it. Last first, so earlier positions stay put.
  std::vector<std::pair<size_t, std::string>> in_place;
  for (const auto& [section, section_entries] : sections) {
    std::string header = "# " + (section.empty() ? std::string("Other") : section);
    for (size_t i = 0; i < first_table; i++) {
      if (Trim(lines[i]) == header) {
        size_t end = i + 1;
        while (end < first_table && ParseKeyLine(lines[end])) {
          end++;
        }
        in_place.emplace_back(end, section);
        break;
      }
    }
  }
  std::sort(in_place.rbegin(), in_place.rend());
  for (const auto& [position, section] : in_place) {
    std::vector<std::string> section_lines;
    for (const Entry* entry : sections[section]) {
      section_lines.push_back(KeyLineText("", *entry, ""));
    }
    lines.insert(lines.begin() + std::ptrdiff_t(position), section_lines.begin(),
                 section_lines.end());
    first_table += section_lines.size();
    sections.erase(section);
  }

  std::vector<std::string> added;
  if (!existed) {
    added.assign(new_header.begin(), new_header.end());
  }
  for (const auto& [section, section_entries] : sections) {
    const std::string* previous = !added.empty()   ? &added.back()
                                  : first_table > 0 ? &lines[first_table - 1]
                                                    : nullptr;
    if (previous && !Trim(*previous).empty()) {
      added.push_back("");
    }
    added.push_back("# " + (section.empty() ? std::string("Other") : section));
    for (const Entry* entry : section_entries) {
      added.push_back(KeyLineText("", *entry, ""));
    }
  }
  if (!added.empty() && first_table < lines.size()) {
    added.push_back("");  // a gap before the tables
  }
  lines.insert(lines.begin() + std::ptrdiff_t(first_table), added.begin(), added.end());

  std::filesystem::path temporary = path;
  temporary += ".tmp";
  {
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    if (!file) {
      error = "couldn't create " + temporary.filename().string();
      return false;
    }
    for (const std::string& line : lines) {
      file << line << "\r\n";
    }
    file.flush();
    if (!file) {
      error = "couldn't write " + temporary.filename().string();
      return false;
    }
  }
  std::error_code code;
  std::filesystem::rename(temporary, path, code);
  if (code) {
    // Some file systems won't replace in a rename: copy over it instead.
    std::error_code copy_code;
    std::filesystem::copy_file(temporary, path,
                               std::filesystem::copy_options::overwrite_existing, copy_code);
    std::filesystem::remove(temporary, code);
    if (copy_code) {
      error = "couldn't replace " + path.filename().string() + ": " + copy_code.message();
      return false;
    }
  }
  SBX_LOG_INFO("settings: saved {} setting(s) to {}", entries.size(), path.string());
  return true;
}

}  // namespace

bool Save(const std::vector<Entry>& entries, std::string& error) {
  error.clear();
  std::vector<Entry> pc, profile;
  for (const Entry& entry : entries) {
    if (!g_profile_path.empty() && InProfile(entry.name)) {
      // Written even at its default, or the PC's value would show through.
      profile.push_back(entry);
      profile.back().is_default = false;
    } else {
      pc.push_back(entry);
    }
  }
  if (!profile.empty() && !SaveFile(g_profile_path, profile, kNewProfileHeader, error)) {
    return false;
  }
  return (pc.empty() && !profile.empty()) || SaveFile(g_path, pc, kNewFileHeader, error);
}

}  // namespace settings_file
