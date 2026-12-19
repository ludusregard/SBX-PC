// Adapted from the SDK's executable loader (rexglue-sdk system/xex_module.cpp
// and system/lzx.cpp, from Xenia; BSD, see the SDK's LICENSE). The LZX
// decoder is libmspack's (LGPL 2.1, thirdparty/libmspack).

#include "launcher/xex_loader.h"

#include "launcher/aes128.h"
#include "launcher/hashing.h"
#include "launcher/xex_identity.h"

extern "C" {
#include <mspack.h>
#include <lzx.h>
}

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>

namespace launcher {

namespace {

// The retail key every disc's executable key is sealed with (public knowledge;
// emulators carry it the same way). Never used for anything but loading.
constexpr std::array<uint8_t, 16> kRetailKey = {0x20, 0xB1, 0x85, 0xA5, 0x9D, 0x28, 0xFD, 0xC3,
                                                0x40, 0x58, 0x3F, 0xBB, 0x08, 0x96, 0xBF, 0x91};

constexpr uint32_t kKeyFileFormat = 0x000003FF;
constexpr uint32_t kKeyResources = 0x000002FF;
constexpr uint32_t kKeyEntryPoint = 0x00010100;
constexpr uint32_t kKeyImportLibraries = 0x000103FF;
constexpr uint32_t kKeyStackSize = 0x00020200;
constexpr size_t kSecurityImageSize = 0x004;
constexpr size_t kSecurityLoadAddress = 0x110;
constexpr size_t kSecurityKey = 0x150;

uint32_t Be32(std::span<const uint8_t> b, size_t at) {
  return uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 |
         uint32_t(b[at + 3]);
}

uint16_t Be16(std::span<const uint8_t> b, size_t at) { return uint16_t(b[at] << 8 | b[at + 1]); }

// libmspack reads and writes through these: plain memory.
struct MemoryFile {
  uint8_t* data;
  size_t size;
  size_t at;
};

int MemRead(mspack_file* file, void* buffer, int bytes) {
  auto* f = reinterpret_cast<MemoryFile*>(file);
  const size_t take = std::min(size_t(bytes), f->size - f->at);
  std::memcpy(buffer, f->data + f->at, take);
  f->at += take;
  return int(take);
}

int MemWrite(mspack_file* file, void* buffer, int bytes) {
  auto* f = reinterpret_cast<MemoryFile*>(file);
  const size_t take = std::min(size_t(bytes), f->size - f->at);
  std::memcpy(f->data + f->at, buffer, take);
  f->at += take;
  return int(take);
}

void* MemAlloc(mspack_system*, size_t bytes) { return std::calloc(bytes, 1); }
void MemFree(void* p) { std::free(p); }
void MemCopy(void* from, void* to, size_t bytes) { std::memcpy(to, from, bytes); }

bool Lzx(std::span<uint8_t> packed, std::span<uint8_t> out, uint32_t window) {
  int bits = 0;
  while (bits < 32 && (1u << bits) != window) {
    ++bits;
  }
  if (bits == 32) {
    return false;
  }
  mspack_system sys{};
  sys.read = MemRead;
  sys.write = MemWrite;
  sys.alloc = MemAlloc;
  sys.free = MemFree;
  sys.copy = MemCopy;
  MemoryFile in{packed.data(), packed.size(), 0}, to{out.data(), out.size(), 0};
  lzxd_stream* stream = lzxd_init(&sys, reinterpret_cast<mspack_file*>(&in),
                                  reinterpret_cast<mspack_file*>(&to), bits, 0, 0x8000,
                                  off_t(out.size()), 0);
  if (!stream) {
    return false;
  }
  const int result = lzxd_decompress(stream, off_t(out.size()));
  lzxd_free(stream);
  return result == MSPACK_ERR_OK;
}

struct Header {
  uint32_t data_offset = 0, security = 0, format = 0, resources = 0;
};

bool ReadHeader(std::span<const uint8_t> file, Header& h, std::string& error) {
  const uint32_t size = XexHeaderSize(file.first(std::min<size_t>(file.size(), 16)));
  if (!size || size > file.size()) {
    error = "not an Xbox 360 executable";
    return false;
  }
  h.data_offset = size;
  h.security = Be32(file, 16);
  const uint32_t count = Be32(file, 20);
  if (24 + size_t(count) * 8 > size || size_t(h.security) + kSecurityKey + 16 > size) {
    error = "the executable's header is damaged";
    return false;
  }
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t key = Be32(file, 24 + i * 8), value = Be32(file, 24 + i * 8 + 4);
    if (key == kKeyFileFormat) {
      h.format = value;
    } else if (key == kKeyResources) {
      h.resources = value;
    }
  }
  if (!h.format || size_t(h.format) + 8 > size) {
    error = "the executable has no file format information";
    return false;
  }
  return true;
}

}  // namespace

uint32_t XexImage::Be32(uint32_t address) const {
  const size_t at = address - base;
  return uint32_t(data[at]) << 24 | uint32_t(data[at + 1]) << 16 | uint32_t(data[at + 2]) << 8 |
         uint32_t(data[at + 3]);
}

bool LoadXexImage(std::span<const uint8_t> file, XexImage& image, std::string& error) {
  Header h;
  if (!ReadHeader(file, h, error)) {
    return false;
  }
  const uint32_t info_size = Be32(file, h.format);
  const uint16_t encryption = Be16(file, h.format + 4);
  const uint16_t compression = Be16(file, h.format + 6);
  image.base = Be32(file, h.security + kSecurityLoadAddress);
  const uint32_t image_size = Be32(file, h.security + kSecurityImageSize);
  if (image_size == 0 || image_size > (256u << 20) || encryption > 1 || compression > 2 ||
      size_t(h.format) + info_size > h.data_offset) {
    error = "the executable's header is damaged";
    return false;
  }
  std::vector<uint8_t> body(file.begin() + h.data_offset, file.end());
  std::array<uint8_t, 16> key;
  std::memcpy(key.data(), file.data() + h.security + kSecurityKey, 16);
  Aes128Decrypt(kRetailKey).Cbc(key);
  if (encryption == 1) {
    body.resize(body.size() / 16 * 16);
    Aes128Decrypt(key).Cbc(body);
  }
  image.data.assign(image_size, 0);
  if (compression == 0) {  // uncompressed
    std::memcpy(image.data.data(), body.data(), std::min<size_t>(body.size(), image_size));
  } else if (compression == 1) {  // runs of data and zeros
    const uint32_t blocks = (info_size - 8) / 8;
    size_t from = 0, to = 0;
    for (uint32_t i = 0; i < blocks; ++i) {
      const uint32_t data = Be32(file, h.format + 8 + i * 8);
      const uint32_t zeros = Be32(file, h.format + 12 + i * 8);
      if (from + data > body.size() || to + data > image.data.size()) {
        error = "the executable's data runs past its end";
        return false;
      }
      std::memcpy(image.data.data() + to, body.data() + from, data);
      from += data;
      to += data + zeros;
    }
  } else {  // LZX in blocks, each chained to the next by its size and SHA-1
    uint32_t window = Be32(file, h.format + 8);
    uint32_t block_size = Be32(file, h.format + 12);
    std::array<uint8_t, 20> block_hash;
    std::memcpy(block_hash.data(), file.data() + h.format + 16, 20);
    std::vector<uint8_t> packed;
    size_t at = 0;
    while (block_size) {
      if (at + block_size > body.size() || block_size < 24) {
        error = "the executable's compressed data is damaged";
        return false;
      }
      Sha1 sha;
      sha.Update({body.data() + at, block_size});
      if (sha.Finish() != block_hash) {
        error = "the executable's compressed data doesn't check out (not a retail executable?)";
        return false;
      }
      const size_t next = at + block_size;
      const uint32_t next_size = Be32(body, at);
      std::memcpy(block_hash.data(), body.data() + at + 4, 20);
      size_t p = at + 24;
      while (p + 2 <= next) {
        const size_t chunk = size_t(body[p]) << 8 | body[p + 1];
        p += 2;
        if (!chunk) {
          break;
        }
        if (p + chunk > next) {
          error = "the executable's compressed data is damaged";
          return false;
        }
        packed.insert(packed.end(), body.begin() + std::ptrdiff_t(p), body.begin() + std::ptrdiff_t(p + chunk));
        p += chunk;
      }
      at = next;
      block_size = next_size;
    }
    if (!Lzx(packed, image.data, window)) {
      error = "the executable's compressed data doesn't decompress";
      return false;
    }
  }
  if (image.data.size() < 2 || image.data[0] != 'M' || image.data[1] != 'Z') {
    error = "the executable's image didn't load (wrong key or damaged)";
    return false;
  }
  return true;
}

bool ReadXexResources(std::span<const uint8_t> file, std::vector<XexResource>& resources,
                      std::string& error) {
  Header h;
  if (!ReadHeader(file, h, error)) {
    return false;
  }
  resources.clear();
  if (!h.resources) {
    return true;
  }
  const uint32_t size = Be32(file, h.resources);
  for (uint32_t at = h.resources + 4; at + 16 <= h.resources + size && at + 16 <= h.data_offset; at += 16) {
    std::string name(reinterpret_cast<const char*>(file.data() + at), 8);
    name.resize(std::strlen(name.c_str()));
    resources.push_back({name, Be32(file, at + 8), Be32(file, at + 12)});
  }
  return true;
}

namespace {

// The header's value for `key` (the word in its key/value pair); false when absent.
bool HeaderValue(std::span<const uint8_t> file, uint32_t key, uint32_t& value) {
  const uint32_t size = XexHeaderSize(file.first(std::min<size_t>(file.size(), 16)));
  if (!size || size > file.size() || file.size() < 24) {
    return false;
  }
  const uint32_t count = Be32(file, 20);
  for (uint32_t i = 0; i < count && 24 + size_t(i) * 8 + 8 <= size; ++i) {
    if (Be32(file, 24 + i * 8) == key) {
      value = Be32(file, 24 + i * 8 + 4);
      return true;
    }
  }
  return false;
}

}  // namespace

bool ReadXexHeaderInfo(std::span<const uint8_t> file, XexHeaderInfo& info, std::string& error) {
  Header h;
  if (!ReadHeader(file, h, error)) {
    return false;
  }
  info = {};
  HeaderValue(file, kKeyEntryPoint, info.entry);
  HeaderValue(file, kKeyStackSize, info.stack_size);
  uint32_t at = 0;
  if (!HeaderValue(file, kKeyImportLibraries, at)) {
    return true;
  }
  if (size_t(at) + 12 > h.data_offset) {
    error = "the executable's import list is damaged";
    return false;
  }
  const uint32_t strings = Be32(file, at + 4), count = Be32(file, at + 8);
  std::vector<std::string> names;
  for (size_t p = at + 12; p < size_t(at) + 12 + strings && p < h.data_offset;) {
    std::string name(reinterpret_cast<const char*>(file.data() + p));
    p += name.size() + 1;
    names.push_back(std::move(name));
  }
  size_t p = size_t(at) + 12 + strings;
  for (uint32_t i = 0; i < count; ++i) {
    if (p + 40 > h.data_offset) {
      error = "the executable's import list is damaged";
      return false;
    }
    const uint32_t size = Be32(file, p);
    const uint8_t name = file[p + 37];  // the low byte; the high one isn't the index
    const uint16_t records = Be16(file, p + 38);
    if (size < 40 + records * 4u || p + size > h.data_offset || name >= names.size()) {
      error = "the executable's import list is damaged";
      return false;
    }
    XexImports library{names[name], {}};
    for (uint16_t r = 0; r < records; ++r) {
      library.records.push_back(Be32(file, p + 40 + r * 4u));
    }
    info.imports.push_back(std::move(library));
    p += size;
  }
  return true;
}

bool ReadXexHeaderField(std::span<const uint8_t> file, uint32_t key, std::vector<uint8_t>& value) {
  uint32_t word = 0;
  if (!HeaderValue(file, key, word)) {
    return false;
  }
  const uint32_t size = key & 0xFF;
  if (size <= 1) {  // the value is the field
    value = {uint8_t(word >> 24), uint8_t(word >> 16), uint8_t(word >> 8), uint8_t(word)};
    return true;
  }
  const size_t bytes = size == 0xFF ? (size_t(word) + 4 <= file.size() ? Be32(file, word) : 0) : size * 4u;
  if (size_t(word) + bytes > file.size()) {
    return false;
  }
  value.assign(file.begin() + word, file.begin() + word + std::ptrdiff_t(bytes));
  return true;
}

}  // namespace launcher
