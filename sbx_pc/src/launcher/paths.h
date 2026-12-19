// Paths as text: always UTF-8, so a folder name in any language survives
// messages and the XML files (path::string() goes through the Windows code page
// and can throw).

#pragma once

#include "base/utf8_path.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace launcher {

inline std::string Utf8(const std::filesystem::path& path) {
  const std::u8string text = path.u8string();
  return {text.begin(), text.end()};
}

inline std::string GenericUtf8(const std::filesystem::path& path) {
  const std::u8string text = path.generic_u8string();
  return {text.begin(), text.end()};
}

using base::PathFromUtf8;

}  // namespace launcher
