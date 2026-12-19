#include "base/text.h"
#include "launcher/text.h"

#include "base/system_language.h"
#include "launcher/paths.h"
#include "launcher/xml.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <mutex>
#include <unordered_map>

namespace launcher::text {

namespace {

struct State {
  std::filesystem::path folder;
  std::string code = "EN";
  std::string requested = "EN";
  std::map<std::string, std::string> strings;  // key -> text, the language in use
  // L's results by key; nodes don't move, so the pointers stay valid.
  std::unordered_map<std::string, std::string> shown;
  std::mutex mutex;
};

State& Get() {
  static State state;
  return state;
}

using base::Upper;

// "\n" in the files is a new line.
std::string Unescape(std::string text) {
  for (size_t at = 0; (at = text.find("\\n", at)) != std::string::npos; ++at) {
    text.replace(at, 2, "\n");
  }
  return text;
}

// The placeholders in order: printf's (%s, %zu, %.1f; %% skipped) and
// std::format's ({}, {:x}; {{ skipped).
std::string Placeholders(std::string_view text) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '%') {
      if (i + 1 < text.size() && text[i + 1] == '%') {
        ++i;
        continue;
      }
      size_t j = i + 1;
      while (j < text.size() && std::strchr("0123456789.-+ #lzhjt", text[j]) != nullptr) {
        ++j;
      }
      if (j < text.size()) {
        out += std::string(text.substr(i, j + 1 - i)) + "|";
      }
      i = j;
    } else if (text[i] == '{') {
      if (i + 1 < text.size() && text[i + 1] == '{') {
        ++i;
        continue;
      }
      const size_t j = text.find('}', i);
      if (j == std::string_view::npos) {
        break;
      }
      out += std::string(text.substr(i, j + 1 - i)) + "|";
      i = j;
    }
  }
  return out;
}

void Load(State& s, const std::string& code) {
  s.strings.clear();
  s.shown.clear();
  s.code = code;
  std::string text;
  if (s.folder.empty() || !xml::ReadFile(s.folder / PathFromUtf8(code + ".xml"), text)) {
    return;
  }
  for (const xml::Element& e : xml::Elements(text, "String")) {
    const std::string key = Unescape(xml::Attribute(e.head, "Key"));
    const std::string value = Unescape(xml::Attribute(e.head, "Text"));
    if (!key.empty() && !value.empty() && Placeholders(key) == Placeholders(value)) {
      s.strings[key] = value;
    }
  }
}

}  // namespace

void SetFolder(const std::filesystem::path& folder) {
  State& s = Get();
  std::lock_guard lock(s.mutex);
  s.folder = folder;
  Load(s, s.code);
}

void Request(std::string_view code) {
  State& s = Get();
  std::lock_guard lock(s.mutex);
  std::string wanted = code.empty() ? sbx::SystemLanguage() : Upper(code);
  std::error_code ec;
  if (wanted != "EN" && !std::filesystem::is_regular_file(s.folder / PathFromUtf8(wanted + ".xml"), ec)) {
    wanted = "EN";
  }
  s.requested = wanted;
}

void Apply() {
  State& s = Get();
  std::lock_guard lock(s.mutex);
  if (s.requested != s.code) {
    Load(s, s.requested);
  }
}

const std::string& Code() {
  return Get().code;
}

std::vector<std::pair<std::string, std::string>> Available() {
  State& s = Get();
  std::lock_guard lock(s.mutex);
  std::vector<std::pair<std::string, std::string>> out;
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(s.folder, ec)) {
    if (entry.path().extension() != ".xml") {
      continue;
    }
    std::string text;
    if (!xml::ReadFile(entry.path(), text)) {
      continue;
    }
    const std::vector<xml::Element> root = xml::Elements(text, "Strings");
    if (root.empty()) {
      continue;
    }
    const std::string code = Upper(xml::Attribute(root[0].head, "Language"));
    if (!code.empty()) {
      out.push_back({code, xml::Attribute(root[0].head, "Name")});
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

const char* L(const std::string& english) {
  State& s = Get();
  std::lock_guard lock(s.mutex);
  const auto done = s.shown.find(english);
  if (done != s.shown.end()) {
    return done->second.c_str();
  }
  const size_t id = english.find("##");
  const std::string key = english.substr(0, id);
  const auto it = s.strings.find(key);
  std::string out = it == s.strings.end() ? key : it->second;
  if (id != std::string::npos) {
    out += english.substr(id);
  }
  return s.shown.emplace(english, std::move(out)).first->second.c_str();
}

const char* L(const char* english) {
  return L(std::string(english));
}

const char* T(const char* english) {
  return L(std::string(english) + "###" + english);
}

}  // namespace launcher::text
