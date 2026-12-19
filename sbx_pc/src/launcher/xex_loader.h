// Loads a game executable's image the way the console did: decrypted and
// decompressed, at its load address. The launcher reads tables, achievements
// and icons from it at install time; nothing from it is kept.

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace launcher {

struct XexImage {
  uint32_t base = 0;           // load address (0x82000000 for the game)
  std::vector<uint8_t> data;   // the image, `image_size` bytes from `base`

  bool Contains(uint32_t address, size_t size) const {
    return address >= base && size_t(address - base) + size <= data.size();
  }
  uint32_t Be32(uint32_t address) const;
};

// `file`: the whole default.xex (retail: encrypted and compressed; also takes a
// decrypted or uncompressed copy).
bool LoadXexImage(std::span<const uint8_t> file, XexImage& image, std::string& error);

// The resources the header lists by name (the achievements' XDBF is "<title id>").
struct XexResource {
  std::string name;
  uint32_t address = 0;
  uint32_t size = 0;
};
bool ReadXexResources(std::span<const uint8_t> file, std::vector<XexResource>& resources,
                      std::string& error);

// What the image map takes from the header besides the image: the entry point,
// the stack size, the import records by library (each record's address in the
// image, in the header's order) and the optional fields the game asks for.
struct XexImports {
  std::string library;  // "xam.xex", "xboxkrnl.exe"
  std::vector<uint32_t> records;
};
struct XexHeaderInfo {
  uint32_t entry = 0;
  uint32_t stack_size = 0;
  std::vector<XexImports> imports;
};
bool ReadXexHeaderInfo(std::span<const uint8_t> file, XexHeaderInfo& info, std::string& error);

// An optional header field's bytes as the game reads them through
// RtlImageXexHeaderField (a one-word field: its word); false when absent.
bool ReadXexHeaderField(std::span<const uint8_t> file, uint32_t key, std::vector<uint8_t>& value);

}  // namespace launcher
