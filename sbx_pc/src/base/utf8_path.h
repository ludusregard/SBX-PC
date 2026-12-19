// A path from UTF-8 text (the plain std::filesystem::path(text) takes the
// Windows code page). Header only.

#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace base {

inline std::filesystem::path PathFromUtf8(std::string_view text) {
  return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

}  // namespace base
