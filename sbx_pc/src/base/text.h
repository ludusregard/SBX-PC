// Plain text helpers (ASCII letters and spaces; other bytes are kept). Header
// only: the launcher uses it too.

#pragma once

#include <cctype>
#include <string>
#include <string_view>

namespace base {

inline std::string Upper(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    c = char(std::toupper(static_cast<unsigned char>(c)));
  }
  return out;
}

// Without the spaces at either end.
inline std::string_view Trim(std::string_view text) {
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
    text.remove_prefix(1);
  }
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
    text.remove_suffix(1);
  }
  return text;
}

}  // namespace base
