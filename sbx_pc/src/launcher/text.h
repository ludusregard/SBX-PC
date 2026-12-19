// The launcher's text in the language in use. Each string's key is its
// English text in the code; <root>/LAUNCHER/LANGUAGE/<CODE>.xml maps keys to
// that language's text (EN.xml may reword the English). A key a file doesn't
// have shows the English. Placeholders (%s, {}) must match the key's, else the
// key is shown.

#pragma once

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace launcher::text {

// The folder the language files are in (<root>/LAUNCHER/LANGUAGE).
void SetFolder(const std::filesystem::path& folder);

// The language to use from the next frame: the game's `language` setting's
// value ("" is the system's language, as the engine picks it). A code with no
// file shows English.
void Request(std::string_view code);
// Applies a requested change; call once at the start of a frame, so the
// texts handed out during a frame stay valid until the next.
void Apply();
// The code in use ("EN", "JP", ...).
const std::string& Code();

// The languages with a file: code, the language's own name.
std::vector<std::pair<std::string, std::string>> Available();

// The text for `english`. "Text##id" keeps its "##id" (ImGui's id) after the
// translated text. Valid until the language changes (at Apply).
const char* L(const char* english);
const char* L(const std::string& english);
// A window or tab title: the text with "###<english>" after it, so its ImGui
// id stays the same in every language.
const char* T(const char* english);

// std::format with a translated format string.
template <class... Args>
std::string F(std::string_view english, const Args&... args) {
  const std::string key(english);
  try {
    return std::vformat(L(key), std::make_format_args(args...));
  } catch (const std::format_error&) {
    return std::vformat(key, std::make_format_args(args...));
  }
}

}  // namespace launcher::text
