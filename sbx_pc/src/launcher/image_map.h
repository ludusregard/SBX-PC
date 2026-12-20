// The image map (ASSETS/IMAGE/SBX.image): Shutokou Battle X's image data as
// the engine maps it, written by the installer from the player's disc. From
// SBX's executable it's the loaded image's data; from Import Tuner Challenge's
// it's built through the install table (image_translation.h) and comes out the
// same, byte for byte.
//
// The file (numbers little-endian; section bytes as in the image, big-endian):
//
//   header, 64 bytes:  "SBXIMAGE", version, base, image size, entry point,
//                      stack size, section count, import count, field count,
//                      the layout's image digest (20 bytes), 0
//   sections, 48 each: name (8 bytes), guest start, size, stored size,
//                      protection (1 read-only, 2 read-write), file offset (8),
//                      XXH3-128 of the stored bytes (16)
//   imports, 32 each:  library (16 bytes, zero-padded), slot, thunk (0: a
//                      variable), the slot's word as loaded (kind << 24 |
//                      library << 16 | ordinal), 0
//   fields:            key, size, the bytes (padded to 4)
//   section bytes:     each at its offset (16-byte aligned); stored size is
//                      the section's size without its trailing zeros, the
//                      rest is zero
//
// Sections: .rdata from the image base (the header page is mapped with it),
// .data and .XEXID. Not .text and the other code sections, .pdata, .reloc,
// nor .idata and .XBLD: the loader puts the title's resource (the
// achievements' XDBF) over those two, and nothing reads it from memory.

#pragma once

#include "launcher/xex_loader.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace launcher {

struct ImageSection {
  std::string name;
  uint32_t start = 0;
  uint32_t size = 0;
  bool writable = false;
  std::vector<uint8_t> bytes;  // without the trailing zeros
};

struct ImageImport {
  std::string library;
  uint32_t slot = 0;
  uint32_t thunk = 0;   // 0: a variable
  uint32_t record = 0;  // the slot's word as loaded
  uint16_t ordinal() const { return uint16_t(record); }
};

struct ImageField {
  uint32_t key = 0;
  std::vector<uint8_t> value;
};

struct ImageMap {
  std::array<uint8_t, 20> digest{};
  uint32_t base = 0;
  uint32_t image_size = 0;
  uint32_t entry = 0;
  uint32_t stack_size = 0;
  std::vector<ImageSection> sections;
  std::vector<ImageImport> imports;
  std::vector<ImageField> fields;
};

// The header fields the game asks RtlImageXexHeaderField for (the process
// heap's size; heap.cpp and the start-up), and the thread local slots the
// kernel gives the title (0x00020104: slot count, raw data address, data
// size, raw data size; SBX's own memory, guest/kernel/title.cpp).
inline constexpr uint32_t kImageFieldKeys[] = {0x00020401, 0x00020104};

// From a disc's own executable, in its own layout (image_map_sbx.cpp; SBX's,
// or the other disc's whose tables are dumped through TABLES.xml's builds):
// `file` the whole default.xex, `image` loaded from it, `digest` the build's
// image digest (hex).
bool ImageMapFromSbx(std::span<const uint8_t> file, const XexImage& image, std::string_view digest,
                     ImageMap& map, std::string& error);

// The imports' slot words, read from the map's own sections.
bool FillImportRecords(ImageMap& map, std::string& error);

std::vector<uint8_t> WriteImageMap(const ImageMap& map);
bool ReadImageMap(std::span<const uint8_t> file, ImageMap& map, std::string& error);

// The map as a flat image (sections at their addresses, zeros elsewhere).
XexImage FlatImage(const ImageMap& map);

// "ab12..." to bytes; false when it isn't 40 hex digits.
bool DigestFromHex(std::string_view hex, std::array<uint8_t, 20>& digest);

}  // namespace launcher
