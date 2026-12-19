// Layout from the SDK's reader (rexglue-sdk system/util/xdbf_utils, from
// Xenia; BSD). All big-endian: a header (magic, version, entry count and used,
// free count and used), the entries (u16 section, u64 id, u32 offset, u32
// size), the free list (8 bytes each), then the content the offsets point into.

#include "launcher/xdbf.h"

#include <cstring>

namespace launcher {

namespace {

constexpr uint16_t kMetadata = 1, kImage = 2, kStringTable = 3;
constexpr uint64_t kAchievementsId = 0x58414348;  // "XACH"
constexpr uint64_t kSettingsId = 0x58535443;      // "XSTC"
constexpr size_t kHeader = 24, kEntry = 18, kFree = 8, kSection = 14, kAchievementEntry = 36;

uint64_t Be(std::span<const uint8_t> d, size_t at, int bytes) {
  uint64_t v = 0;
  for (int i = 0; i < bytes; ++i) {
    v = v << 8 | d[at + size_t(i)];
  }
  return v;
}

}  // namespace

const char* LanguageCode(uint32_t language) {
  static const char* const kCodes[] = {"",   "en", "ja", "de", "fr", "es", "it", "ko",
                                       "zh", "pt", "zh-Hans", "pl", "ru"};
  return language < std::size(kCodes) ? kCodes[language] : "";
}

bool ReadXdbf(std::span<const uint8_t> d, GameResources& out, std::string& error) {
  out = {};
  if (d.size() < kHeader || std::memcmp(d.data(), "XDBF", 4) != 0) {
    error = "the game's resources aren't an XDBF";
    return false;
  }
  const uint64_t entries = Be(d, 8, 4), used = Be(d, 12, 4), free_count = Be(d, 16, 4);
  const size_t content = kHeader + size_t(entries) * kEntry + size_t(free_count) * kFree;
  if (used > entries || content > d.size()) {
    error = "the game's resources are damaged";
    return false;
  }
  for (size_t i = 0; i < used; ++i) {
    const size_t e = kHeader + i * kEntry;
    const auto section = uint16_t(Be(d, e, 2));
    const uint64_t id = Be(d, e + 2, 8);
    const size_t at = content + size_t(Be(d, e + 10, 4)), size = size_t(Be(d, e + 14, 4));
    if (at + size > d.size() || at + size < at) {
      error = "the game's resources are damaged";
      return false;
    }
    const auto block = d.subspan(at, size);
    if (section == kImage) {
      out.images[id].assign(block.begin(), block.end());
    } else if (section == kStringTable && size >= kSection && std::memcmp(block.data(), "XSTR", 4) == 0) {
      auto& table = out.strings[uint32_t(id)];
      const size_t count = size_t(Be(block, 12, 2));
      size_t p = kSection;
      for (size_t n = 0; n < count && p + 4 <= size; ++n) {
        const auto sid = uint16_t(Be(block, p, 2));
        const size_t length = size_t(Be(block, p + 2, 2));
        p += 4;
        if (p + length > size) {
          break;
        }
        table[sid].assign(reinterpret_cast<const char*>(block.data() + p), length);
        p += length;
      }
    } else if (section == kMetadata && id == kSettingsId && size >= 16) {
      out.default_language = uint32_t(Be(block, 12, 4));
    } else if (section == kMetadata && id == kAchievementsId && size >= kSection &&
               std::memcmp(block.data(), "XACH", 4) == 0) {
      const size_t count = size_t(Be(block, 12, 2));
      for (size_t n = 0; n < count && kSection + (n + 1) * kAchievementEntry <= size; ++n) {
        const size_t p = kSection + n * kAchievementEntry;
        Achievement a;
        a.id = uint16_t(Be(block, p, 2));
        a.name_string = uint16_t(Be(block, p + 2, 2));
        a.description_string = uint16_t(Be(block, p + 4, 2));
        a.locked_string = uint16_t(Be(block, p + 6, 2));
        a.image = uint32_t(Be(block, p + 8, 4));
        a.points = uint16_t(Be(block, p + 12, 2));
        a.flags = uint32_t(Be(block, p + 16, 4));
        out.achievements.push_back(a);
      }
    }
  }
  return true;
}

}  // namespace launcher
