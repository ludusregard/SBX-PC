// The game's XDBF resource (in its executable): the title, the achievements
// with their texts in each language, and the PNG images (the title icon and the
// achievement pictures). Read at install time for the achievements list.

#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace launcher {

struct Achievement {
  uint16_t id = 0;
  uint16_t name_string = 0, description_string = 0, locked_string = 0;
  uint32_t image = 0;
  uint16_t points = 0;
  uint32_t flags = 0;
};

struct GameResources {
  uint32_t default_language = 1;
  std::vector<Achievement> achievements;
  // language -> string id -> UTF-8 text
  std::map<uint32_t, std::map<uint16_t, std::string>> strings;
  // image id -> PNG bytes (0x8000: the title icon)
  std::map<uint64_t, std::vector<uint8_t>> images;
};

bool ReadXdbf(std::span<const uint8_t> data, GameResources& out, std::string& error);

// The language codes the format uses, as names ("en", "ja", ...); "" if unknown.
const char* LanguageCode(uint32_t language);

}  // namespace launcher
