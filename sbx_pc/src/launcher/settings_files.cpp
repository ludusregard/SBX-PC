#include "base/text.h"
#include "launcher/settings_files.h"

#include "launcher/paths.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <optional>
#include <system_error>

namespace launcher::settings_files {

namespace {

using base::Trim;

struct KeyLine {
  std::string indent, name, value, comment;
};

// Where a value's comment starts, past a quoted string; npos if none.
size_t CommentStart(std::string_view value) {
  size_t i = 0;
  while (i < value.size() && std::isspace(static_cast<unsigned char>(value[i]))) {
    i++;
  }
  if (i < value.size() && (value[i] == '"' || value[i] == '\'')) {
    const char quote = value[i++];
    while (i < value.size() && value[i] != quote) {
      i += quote == '"' && value[i] == '\\' ? 2 : 1;
    }
    i++;
  }
  return value.find('#', std::min(i, value.size()));
}

std::optional<KeyLine> ParseKeyLine(std::string_view line) {
  size_t start = 0;
  while (start < line.size() && (line[start] == ' ' || line[start] == '\t')) {
    start++;
  }
  size_t end = start;
  while (end < line.size() &&
         (std::isalnum(static_cast<unsigned char>(line[end])) || line[end] == '_' || line[end] == '-')) {
    end++;
  }
  size_t equals = end;
  while (equals < line.size() && (line[equals] == ' ' || line[equals] == '\t')) {
    equals++;
  }
  if (end == start || equals >= line.size() || line[equals] != '=') {
    return std::nullopt;
  }
  KeyLine key{std::string(line.substr(0, start)), std::string(line.substr(start, end - start)), {}, {}};
  std::string_view value = line.substr(equals + 1);
  if (const size_t hash = CommentStart(value); hash != std::string_view::npos) {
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

std::vector<std::string> ReadLines(const std::filesystem::path& file, bool& existed) {
  std::vector<std::string> lines;
  std::ifstream in(file, std::ios::binary);
  existed = bool(in);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    lines.push_back(std::move(line));
  }
  return lines;
}

std::string KeyLineText(const std::string& indent, const Change& change, const std::string& comment) {
  return indent + change.name + " = " + change.value + (comment.empty() ? "" : "  " + comment);
}

const char* kPcHeader[] = {
    "# Shutoko Battle X settings, loaded at every start.",
    "# Written by the Save button in the F4 menu and by the launcher; safe to edit",
    "# by hand while the game is closed. One setting per line: name = value.",
};

const char* kProfileHeader[] = {
    "# Shutoko Battle X settings of this profile, read over the PC's at every start.",
    "# Written by the Save button in the F4 menu and by the launcher.",
};

}  // namespace

bool ReadTomlValue(std::string_view text, std::string& out) {
  text = Trim(text);
  out.clear();
  if (text.empty() || (text.front() != '"' && text.front() != '\'')) {
    out = std::string(text);
    return true;
  }
  const char quote = text.front();
  if (text.size() < 2 || text.back() != quote) {
    return false;
  }
  const std::string_view body = text.substr(1, text.size() - 2);
  if (quote == '\'') {
    out = std::string(body);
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
      case '"': out += '"'; break;
      case '\\': out += '\\'; break;
      case 'n': out += '\n'; break;
      case 'r': out += '\r'; break;
      case 't': out += '\t'; break;
      case 'b': out += '\b'; break;
      case 'f': out += '\f'; break;
      case 'u':
      case 'U': {
        const size_t digits = body[i] == 'u' ? 4 : 8;
        uint32_t code = 0;
        for (size_t d = 1; d <= digits; d++) {
          if (i + d >= body.size() || !std::isxdigit(static_cast<unsigned char>(body[i + d]))) {
            return false;
          }
          const char c = char(std::tolower(static_cast<unsigned char>(body[i + d])));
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

std::string TomlValue(std::string_view type, std::string_view value) {
  if (type == "bool") {
    return value == "true" || value == "1" ? "true" : "false";
  }
  if (type == "int") {
    const bool digits = !value.empty() && value != "-" &&
                        std::all_of(value.begin() + (value.front() == '-' ? 1 : 0), value.end(),
                                    [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
    return digits ? std::string(value) : "0";
  }
  if (type == "float" || type == "double") {
    std::string number(value);
    if (number.empty()) {
      return "0.0";
    }
    if (number.find_first_of(".eEni") == std::string::npos) {
      number += ".0";  // TOML floats need a fraction or an exponent
    }
    return number;
  }
  std::string text = "\"";
  for (char c : value) {
    switch (c) {
      case '"': text += "\\\""; break;
      case '\\': text += "\\\\"; break;
      case '\n': text += "\\n"; break;
      case '\r': text += "\\r"; break;
      case '\t': text += "\\t"; break;
      default:
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
          char escaped[8];
          std::snprintf(escaped, sizeof(escaped), "\\u%04X", unsigned(c));
          text += escaped;
        } else {
          text += c;
        }
    }
  }
  return text + "\"";
}

std::map<std::string, std::string> Read(const std::filesystem::path& file) {
  std::map<std::string, std::string> values;
  bool existed = false;
  for (const std::string& line : ReadLines(file, existed)) {
    if (IsTableHeader(line)) {
      break;
    }
    if (const std::optional<KeyLine> key = ParseKeyLine(line)) {
      std::string value;
      if (ReadTomlValue(key->value, value)) {
        values[key->name] = value;
      }
    }
  }
  return values;
}

bool Write(const std::filesystem::path& file, const std::vector<Change>& changes,
           std::span<const char* const> header, std::string& error) {
  bool existed = false;
  std::vector<std::string> lines = ReadLines(file, existed);
  std::map<std::string, const Change*> pending;
  for (const Change& change : changes) {
    pending[change.name] = &change;
  }

  // Existing lines: replaced in place, or removed.
  size_t first_table = lines.size();
  for (size_t i = 0; i < lines.size(); i++) {
    if (IsTableHeader(lines[i])) {
      first_table = i;
      break;
    }
    const std::optional<KeyLine> key = ParseKeyLine(lines[i]);
    const auto it = key ? pending.find(key->name) : pending.end();
    if (it == pending.end()) {
      continue;
    }
    if (it->second->remove) {
      lines.erase(lines.begin() + std::ptrdiff_t(i));
      i--;
    } else {
      lines[i] = KeyLineText(key->indent, *it->second, key->comment);
    }
    pending.erase(it);
  }
  first_table = lines.size();
  for (size_t i = 0; i < lines.size(); i++) {
    if (IsTableHeader(lines[i])) {
      first_table = i;
      break;
    }
  }

  // New ones under their section's comment; defaults add nothing.
  std::map<std::string, std::vector<const Change*>> sections;
  for (const auto& [name, change] : pending) {
    if (!change->is_default && !change->remove) {
      sections[change->section].push_back(change);
    }
  }
  std::vector<std::string> added;
  if (!existed) {
    added.assign(header.begin(), header.end());
  }
  for (const auto& [section, section_changes] : sections) {
    const std::string comment = "# " + (section.empty() ? std::string("Other") : section);
    size_t at = first_table;
    for (size_t i = 0; i < first_table; i++) {
      if (Trim(lines[i]) == comment) {
        at = i + 1;
        while (at < first_table && ParseKeyLine(lines[at])) {
          at++;
        }
        break;
      }
    }
    if (at == first_table) {
      const std::string* previous = !added.empty() ? &added.back() : first_table > 0 ? &lines[first_table - 1] : nullptr;
      if (previous && !Trim(*previous).empty()) {
        added.push_back("");
      }
      added.push_back(comment);
      for (const Change* change : section_changes) {
        added.push_back(KeyLineText("", *change, ""));
      }
      continue;
    }
    std::vector<std::string> section_lines;
    for (const Change* change : section_changes) {
      section_lines.push_back(KeyLineText("", *change, ""));
    }
    lines.insert(lines.begin() + std::ptrdiff_t(at), section_lines.begin(), section_lines.end());
    first_table += section_lines.size();
  }
  if (!added.empty() && first_table < lines.size()) {
    added.push_back("");
  }
  lines.insert(lines.begin() + std::ptrdiff_t(first_table), added.begin(), added.end());

  std::error_code ec;
  if (file.has_parent_path()) {
    std::filesystem::create_directories(file.parent_path(), ec);
  }
  std::filesystem::path temporary = file;
  temporary += ".tmp";
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    for (const std::string& line : lines) {
      out << line << "\r\n";
    }
    if (!out) {
      error = "can't write " + Utf8(temporary);
      return false;
    }
  }
  std::filesystem::rename(temporary, file, ec);
  if (ec) {
    error = "can't replace " + Utf8(file) + ": " + ec.message();
    std::filesystem::remove(temporary, ec);
    return false;
  }
  return true;
}

std::string Effective(const SettingInfo& setting, const std::map<std::string, std::string>& pc,
                      const std::map<std::string, std::string>& profile) {
  if (setting.profile) {
    if (const auto it = profile.find(setting.name); it != profile.end()) {
      return it->second;
    }
  }
  if (const auto it = pc.find(setting.name); it != pc.end()) {
    return it->second;
  }
  return setting.default_value;
}

bool Save(const EngineInfo& info, const std::map<std::string, std::string>& changed,
          const std::filesystem::path& pc_file, const std::filesystem::path& profile_file,
          std::string& error) {
  std::vector<Change> pc, profile;
  for (const auto& [name, value] : changed) {
    const SettingInfo* setting = info.Find(name);
    if (!setting) {
      continue;
    }
    Change change;
    change.name = name;
    change.value = TomlValue(setting->type, value);
    change.is_default = value == setting->default_value;
    std::string group = setting->subgroup;
    for (size_t at = group.find('/'); at != std::string::npos; at = group.find('/', at + 3)) {
      group.replace(at, 1, " / ");
    }
    change.section = setting->group + " / " + group;
    if (setting->profile && !profile_file.empty()) {
      // Written even at its default, or the PC's value would show through.
      change.is_default = false;
      profile.push_back(std::move(change));
    } else {
      pc.push_back(std::move(change));
    }
  }
  if (!profile.empty() && !Write(profile_file, profile, kProfileHeader, error)) {
    return false;
  }
  return pc.empty() || Write(pc_file, pc, kPcHeader, error);
}

bool SavePcString(const std::string& name, const std::string& value, const std::filesystem::path& pc_file,
                  std::string& error) {
  Change change;
  change.name = name;
  change.value = TomlValue("string", value);
  change.is_default = value.empty();
  return Write(pc_file, {change}, kPcHeader, error);
}

bool UsePcValue(const std::string& name, const std::filesystem::path& profile_file, std::string& error) {
  Change change;
  change.name = name;
  change.remove = true;
  return Write(profile_file, {change}, kProfileHeader, error);
}

}  // namespace launcher::settings_files
