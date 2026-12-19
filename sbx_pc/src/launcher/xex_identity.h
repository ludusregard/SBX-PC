// The fields of an executable's header that tell one game build from another.
// The image digest covers the code and data themselves, so a retail default.xex
// and a decrypted copy of it (whose header a tool rewrote) give the same identity.

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace launcher {

struct XexIdentity {
  uint32_t title_id = 0;
  uint32_t media_id = 0;
  uint32_t version = 0;
  uint32_t base_version = 0;
  uint8_t disc = 0, disc_count = 0;
  uint32_t image_size = 0;
  uint32_t load_address = 0;
  uint32_t region = 0;  // region mask: 0xFF North America, 0xFF00 Japan/Asia, 0xFF0000 PAL
  std::array<uint8_t, 20> image_digest{};  // the page table's digest: the image's content
  bool encrypted = false;
  bool compressed = false;
};

// How many bytes of the file the header takes (its first 16 bytes are enough to
// tell). 0 if it isn't an executable this reader knows.
uint32_t XexHeaderSize(std::span<const uint8_t> first16);

// `header`: the whole header (XexHeaderSize bytes).
bool ReadXexIdentity(std::span<const uint8_t> header, XexIdentity& identity, std::string& error);

}  // namespace launcher
