// Building the image map from SBX's own executable (image_map.h); the file
// format itself is image_map.cpp, which the engine reads too.

#include "launcher/image_map.h"

#include <algorithm>
#include <cstring>

namespace launcher {

namespace {

// The data sections the engine maps; the first starts at the image base.
constexpr std::string_view kMappedSections[] = {".rdata", ".data", ".XEXID"};

// PE characteristics: the section is writable.
constexpr uint32_t kPeWritable = 0x80000000;

uint32_t Le32(std::span<const uint8_t> b, size_t at) {
  return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24;
}

uint16_t Le16(std::span<const uint8_t> b, size_t at) { return uint16_t(b[at] | b[at + 1] << 8); }

std::string FixedText(std::span<const uint8_t> b, size_t at, size_t size) {
  std::string text(reinterpret_cast<const char*>(b.data() + at), size);
  text.resize(std::strlen(text.c_str()));
  return text;
}

}  // namespace

bool ImageMapFromSbx(std::span<const uint8_t> file, const XexImage& image, std::string_view digest,
                     ImageMap& map, std::string& error) {
  map = {};
  if (!DigestFromHex(digest, map.digest)) {
    error = "the build's image digest doesn't read";
    return false;
  }
  XexHeaderInfo info;
  if (!ReadXexHeaderInfo(file, info, error)) {
    return false;
  }
  map.base = image.base;
  map.image_size = uint32_t(image.data.size());
  map.entry = info.entry;
  map.stack_size = info.stack_size;

  // The sections from the image's PE header.
  const std::span<const uint8_t> d = image.data;
  if (d.size() < 0x40 || Le32(d, 0x3C) + 24 > d.size()) {
    error = "the executable's image has no section table";
    return false;
  }
  const size_t pe = Le32(d, 0x3C);
  const uint16_t count = Le16(d, pe + 6);
  size_t at = pe + 24 + Le16(d, pe + 20);
  for (uint16_t i = 0; i < count; ++i, at += 40) {
    if (at + 40 > d.size()) {
      error = "the executable's section table is damaged";
      return false;
    }
    const std::string name = FixedText(d, at, 8);
    if (std::find(std::begin(kMappedSections), std::end(kMappedSections), name) == std::end(kMappedSections)) {
      continue;
    }
    uint32_t start = image.base + Le32(d, at + 12);
    uint32_t size = Le32(d, at + 8);
    if (name == kMappedSections[0]) {  // the header page goes with it
      size += start - image.base;
      start = image.base;
    }
    if (!image.Contains(start, size)) {
      error = "section " + name + " isn't in the image";
      return false;
    }
    ImageSection s{name, start, size, (Le32(d, at + 36) & kPeWritable) != 0, {}};
    const uint8_t* p = image.data.data() + (start - image.base);
    size_t stored = size;
    while (stored > 0 && p[stored - 1] == 0) {
      --stored;
    }
    s.bytes.assign(p, p + stored);
    map.sections.push_back(std::move(s));
  }
  if (map.sections.empty()) {
    error = "the executable's image has none of the data sections";
    return false;
  }

  // Imports: a record whose word is a thunk (kind 1) follows its slot.
  for (const XexImports& library : info.imports) {
    for (size_t r = 0; r < library.records.size(); ++r) {
      ImageImport import{library.library, library.records[r], 0, 0};
      if (r + 1 < library.records.size() && image.Contains(library.records[r + 1], 4) &&
          image.Be32(library.records[r + 1]) >> 24 == 1) {
        import.thunk = library.records[++r];
      }
      map.imports.push_back(std::move(import));
    }
  }
  if (!FillImportRecords(map, error)) {
    return false;
  }
  for (uint32_t key : kImageFieldKeys) {
    ImageField field{key, {}};
    if (ReadXexHeaderField(file, key, field.value)) {
      map.fields.push_back(std::move(field));
    }
  }
  return true;
}

}  // namespace launcher
