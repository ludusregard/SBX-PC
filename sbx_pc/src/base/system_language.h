// The system's language for the `language` setting's Automatic choice: "JP"
// when the user's UI language is Japanese, else "EN". The game and the
// launcher both use it, so Automatic means the same in each. Header only.

#pragma once

#include <cstdlib>
#include <string>
#include <string_view>

#ifdef _WIN32
extern "C" __declspec(dllimport) unsigned short __stdcall GetUserDefaultUILanguage(void);
#endif

namespace sbx {

inline std::string SystemLanguage() {
#ifdef _WIN32
  constexpr unsigned kJapanese = 0x11;  // LANG_JAPANESE
  return (GetUserDefaultUILanguage() & 0x3FF) == kJapanese ? "JP" : "EN";
#else
  // The first of these that's set and not empty decides, as for messages.
  for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
    const char* value = std::getenv(name);
    if (value && *value) {
      return std::string_view(value).starts_with("ja") ? "JP" : "EN";
    }
  }
  return "EN";
#endif
}

}  // namespace sbx
