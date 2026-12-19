// The image map file (image_map.h): written and read by the installer, read by
// the engine (system/image_map.cpp), so it needs nothing but the hash.

#include "launcher/image_map.h"

#include "launcher/hashing.h"

#include <algorithm>
#include <cstring>

namespace launcher {

namespace {

constexpr char kMagic[8] = {'S', 'B', 'X', 'I', 'M', 'A', 'G', 'E'};
constexpr uint32_t kVersion = 1;
constexpr size_t kHeaderSize = 64;
constexpr size_t kSectionSize = 48;
constexpr size_t kImportSize = 32;
constexpr uint32_t kReadOnly = 1;
constexpr uint32_t kReadWrite = 2;

uint32_t Le32(std::span<const uint8_t> b, size_t at) {
  return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24;
}

void PutLe32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
  for (int i = 0; i < 4; ++i) {
    b[at + i] = uint8_t(v >> (8 * i));
  }
}

void PutLe64(std::vector<uint8_t>& b, size_t at, uint64_t v) {
  for (int i = 0; i < 8; ++i) {
    b[at + i] = uint8_t(v >> (8 * i));
  }
}

uint64_t Le64(std::span<const uint8_t> b, size_t at) {
  return uint64_t(Le32(b, at)) | uint64_t(Le32(b, at + 4)) << 32;
}

size_t Align(size_t v, size_t to) { return (v + to - 1) / to * to; }

std::string FixedText(std::span<const uint8_t> b, size_t at, size_t size) {
  std::string text(reinterpret_cast<const char*>(b.data() + at), size);
  text.resize(std::strlen(text.c_str()));
  return text;
}

}  // namespace

bool DigestFromHex(std::string_view hex, std::array<uint8_t, 20>& digest) {
  if (hex.size() != 40) {
    return false;
  }
  for (size_t i = 0; i < 20; ++i) {
    uint8_t v = 0;
    for (char c : hex.substr(i * 2, 2)) {
      const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                  : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
      if (d < 0) {
        return false;
      }
      v = uint8_t(v << 4 | d);
    }
    digest[i] = v;
  }
  return true;
}

bool FillImportRecords(ImageMap& map, std::string& error) {
  for (ImageImport& import : map.imports) {
    bool found = false;
    for (const ImageSection& s : map.sections) {
      if (import.slot >= s.start && import.slot - s.start + 4 <= s.size) {
        const size_t at = import.slot - s.start;
        uint32_t word = 0;
        for (size_t i = 0; i < 4; ++i) {
          word = word << 8 | (at + i < s.bytes.size() ? s.bytes[at + i] : 0);
        }
        import.record = word;
        found = true;
      }
    }
    if (!found) {
      error = "an import slot isn't in the image's data";
      return false;
    }
  }
  return true;
}

std::vector<uint8_t> WriteImageMap(const ImageMap& map) {
  size_t size = kHeaderSize + map.sections.size() * kSectionSize + map.imports.size() * kImportSize;
  for (const ImageField& f : map.fields) {
    size += 8 + Align(f.value.size(), 4);
  }
  std::vector<size_t> offsets;
  for (const ImageSection& s : map.sections) {
    size = Align(size, 16);
    offsets.push_back(size);
    size += s.bytes.size();
  }
  std::vector<uint8_t> out(size, 0);
  std::memcpy(out.data(), kMagic, 8);
  PutLe32(out, 8, kVersion);
  PutLe32(out, 12, map.base);
  PutLe32(out, 16, map.image_size);
  PutLe32(out, 20, map.entry);
  PutLe32(out, 24, map.stack_size);
  PutLe32(out, 28, uint32_t(map.sections.size()));
  PutLe32(out, 32, uint32_t(map.imports.size()));
  PutLe32(out, 36, uint32_t(map.fields.size()));
  std::memcpy(out.data() + 40, map.digest.data(), 20);
  size_t at = kHeaderSize;
  for (size_t i = 0; i < map.sections.size(); ++i, at += kSectionSize) {
    const ImageSection& s = map.sections[i];
    std::memcpy(out.data() + at, s.name.data(), std::min<size_t>(s.name.size(), 8));
    PutLe32(out, at + 8, s.start);
    PutLe32(out, at + 12, s.size);
    PutLe32(out, at + 16, uint32_t(s.bytes.size()));
    PutLe32(out, at + 20, s.writable ? kReadWrite : kReadOnly);
    PutLe64(out, at + 24, offsets[i]);
    ContentHash hash;
    hash.Update(s.bytes);
    const auto digest = hash.Finish();
    std::memcpy(out.data() + at + 32, digest.data(), 16);
    std::memcpy(out.data() + offsets[i], s.bytes.data(), s.bytes.size());
  }
  for (const ImageImport& import : map.imports) {
    std::memcpy(out.data() + at, import.library.data(), std::min<size_t>(import.library.size(), 15));
    PutLe32(out, at + 16, import.slot);
    PutLe32(out, at + 20, import.thunk);
    PutLe32(out, at + 24, import.record);
    at += kImportSize;
  }
  for (const ImageField& f : map.fields) {
    PutLe32(out, at, f.key);
    PutLe32(out, at + 4, uint32_t(f.value.size()));
    std::memcpy(out.data() + at + 8, f.value.data(), f.value.size());
    at += 8 + Align(f.value.size(), 4);
  }
  return out;
}

bool ReadImageMap(std::span<const uint8_t> file, ImageMap& map, std::string& error) {
  map = {};
  if (file.size() < kHeaderSize || std::memcmp(file.data(), kMagic, 8) != 0) {
    error = "not an image map";
    return false;
  }
  if (Le32(file, 8) != kVersion) {
    error = "the image map's version isn't " + std::to_string(kVersion);
    return false;
  }
  map.base = Le32(file, 12);
  map.image_size = Le32(file, 16);
  map.entry = Le32(file, 20);
  map.stack_size = Le32(file, 24);
  const uint32_t sections = Le32(file, 28), imports = Le32(file, 32), fields = Le32(file, 36);
  std::memcpy(map.digest.data(), file.data() + 40, 20);
  size_t at = kHeaderSize;
  if (at + size_t(sections) * kSectionSize + size_t(imports) * kImportSize > file.size()) {
    error = "the image map is cut short";
    return false;
  }
  for (uint32_t i = 0; i < sections; ++i, at += kSectionSize) {
    ImageSection s{FixedText(file, at, 8), Le32(file, at + 8), Le32(file, at + 12),
                   Le32(file, at + 20) == kReadWrite, {}};
    const uint32_t stored = Le32(file, at + 16);
    const uint64_t offset = Le64(file, at + 24);
    if (stored > s.size || offset + stored > file.size()) {
      error = "the image map's section " + s.name + " is damaged";
      return false;
    }
    s.bytes.assign(file.begin() + std::ptrdiff_t(offset), file.begin() + std::ptrdiff_t(offset + stored));
    ContentHash hash;
    hash.Update(s.bytes);
    const auto digest = hash.Finish();
    if (std::memcmp(digest.data(), file.data() + at + 32, 16) != 0) {
      error = "the image map's section " + s.name + " doesn't match its hash";
      return false;
    }
    map.sections.push_back(std::move(s));
  }
  for (uint32_t i = 0; i < imports; ++i, at += kImportSize) {
    map.imports.push_back({FixedText(file, at, 16), Le32(file, at + 16), Le32(file, at + 20), Le32(file, at + 24)});
  }
  for (uint32_t i = 0; i < fields; ++i) {
    if (at + 8 > file.size() || at + 8 + Le32(file, at + 4) > file.size()) {
      error = "the image map's fields are cut short";
      return false;
    }
    ImageField f{Le32(file, at), {}};
    const uint32_t size = Le32(file, at + 4);
    f.value.assign(file.begin() + std::ptrdiff_t(at + 8), file.begin() + std::ptrdiff_t(at + 8 + size));
    map.fields.push_back(std::move(f));
    at += 8 + Align(size, 4);
  }
  return true;
}

XexImage FlatImage(const ImageMap& map) {
  XexImage image;
  image.base = map.base;
  image.data.assign(map.image_size, 0);
  for (const ImageSection& s : map.sections) {
    if (image.Contains(s.start, s.bytes.size())) {
      std::memcpy(image.data.data() + (s.start - map.base), s.bytes.data(), s.bytes.size());
    }
  }
  return image;
}

}  // namespace launcher
