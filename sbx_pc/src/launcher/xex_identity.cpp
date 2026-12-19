#include "launcher/xex_identity.h"

#include <cstring>

namespace launcher {

namespace {

// The format's own header keys.
constexpr uint32_t kKeyFileFormat = 0x000003FF;
constexpr uint32_t kKeyExecution = 0x00040006;

// Offsets in the security info block.
constexpr size_t kSecurityImageSize = 0x004;
constexpr size_t kSecurityLoadAddress = 0x110;
constexpr size_t kSecurityImageDigest = 0x114;
constexpr size_t kSecurityRegion = 0x178;
constexpr size_t kSecurityEnd = 0x180;

uint32_t Be32(std::span<const uint8_t> b, size_t at) {
  return uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 |
         uint32_t(b[at + 3]);
}

uint16_t Be16(std::span<const uint8_t> b, size_t at) {
  return uint16_t(b[at] << 8 | b[at + 1]);
}

}  // namespace

uint32_t XexHeaderSize(std::span<const uint8_t> first16) {
  if (first16.size() < 16 || std::memcmp(first16.data(), "XEX2", 4) != 0) {
    return 0;
  }
  const uint32_t size = Be32(first16, 8);  // where the image data starts
  return size >= 24 && size <= (1u << 20) ? size : 0;
}

bool ReadXexIdentity(std::span<const uint8_t> header, XexIdentity& id, std::string& error) {
  if (XexHeaderSize(header) == 0 || header.size() < XexHeaderSize(header)) {
    error = "not an Xbox 360 executable";
    return false;
  }
  const uint32_t security = Be32(header, 16);
  const uint32_t key_count = Be32(header, 20);
  if (size_t(security) + kSecurityEnd > header.size() || 24 + size_t(key_count) * 8 > header.size()) {
    error = "the executable's header is damaged";
    return false;
  }
  id = {};
  bool have_execution = false;
  for (uint32_t i = 0; i < key_count; ++i) {
    const uint32_t key = Be32(header, 24 + i * 8);
    const uint32_t value = Be32(header, 24 + i * 8 + 4);
    if (key == kKeyExecution && size_t(value) + 24 <= header.size()) {
      id.media_id = Be32(header, value);
      id.version = Be32(header, value + 4);
      id.base_version = Be32(header, value + 8);
      id.title_id = Be32(header, value + 12);
      id.disc = header[value + 18];
      id.disc_count = header[value + 19];
      have_execution = true;
    } else if (key == kKeyFileFormat && size_t(value) + 8 <= header.size()) {
      id.encrypted = Be16(header, value + 4) != 0;
      id.compressed = Be16(header, value + 6) != 0;
    }
  }
  if (!have_execution) {
    error = "the executable has no title information";
    return false;
  }
  id.image_size = Be32(header, security + kSecurityImageSize);
  id.load_address = Be32(header, security + kSecurityLoadAddress);
  id.region = Be32(header, security + kSecurityRegion);
  std::memcpy(id.image_digest.data(), header.data() + security + kSecurityImageDigest,
              id.image_digest.size());
  return true;
}

}  // namespace launcher
