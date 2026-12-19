// ZArchive (.zar): the zstd archive XboxKit (and some emulators) keep a disc's
// files in. Read side only. Layout, all big-endian: the files' data cut into
// 64 KB blocks, each zstd-compressed (a block of exactly 64 KB is stored as
// is); offset records (a 64-bit offset every 16 blocks plus each block's size
// - 1); a name table; the file tree; a footer at the end with each section's
// offset and size. Format by Exzap (github.com/Exzap/ZArchive, MIT No
// Attribution).

#include "launcher/zarchive.h"

#include "base/byte_order.h"
#include "launcher/paths.h"

#include <zstd.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <set>

namespace launcher {

namespace {

constexpr uint64_t kBlockSize = 64 * 1024;
constexpr size_t kBlocksPerRecord = 16;
constexpr size_t kRecordSize = 8 + 2 * kBlocksPerRecord;
constexpr size_t kEntrySize = 16;
constexpr size_t kFooterSize = 16 * 6 + 32 + 8 + 4 + 4;
constexpr uint32_t kMagic = 0x169F52D6;
constexpr uint32_t kVersion1 = 0x61BF3A01;
// Deeper than any real disc's folders; stops a bad tree looping.
constexpr int kMaxDepth = 32;

uint64_t Be64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) {
    v = v << 8 | p[i];
  }
  return v;
}

using base::LoadBE32;

uint16_t Be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }

struct Section {
  uint64_t offset = 0;
  uint64_t size = 0;
};

class ZArchive final : public Source {
 public:
  ~ZArchive() override {
    if (context_) {
      ZSTD_freeDCtx(context_);
    }
  }

  bool Open(const std::filesystem::path& path, std::string& error) {
    location_ = path;
    in_.open(path, std::ios::binary);
    if (!in_) {
      error = "can't open " + Utf8(path);
      return false;
    }
    in_.seekg(0, std::ios::end);
    const uint64_t size = uint64_t(in_.tellg());
    uint8_t footer[kFooterSize];
    if (size < kFooterSize || !ReadAt(size - kFooterSize, footer)) {
      error = Utf8(path) + " isn't a ZArchive";
      return false;
    }
    if (LoadBE32(footer + kFooterSize - 4) != kMagic || LoadBE32(footer + kFooterSize - 8) != kVersion1) {
      error = Utf8(path) + " isn't a ZArchive this launcher reads (wrong magic or version)";
      return false;
    }
    Section sections[6];
    for (int i = 0; i < 6; ++i) {
      sections[i] = {Be64(footer + i * 16), Be64(footer + i * 16 + 8)};
      if (sections[i].offset + sections[i].size > size || sections[i].offset + sections[i].size < sections[i].offset) {
        error = Utf8(path) + " is damaged (a section runs past the end)";
        return false;
      }
    }
    data_ = sections[0];
    const Section records = sections[1], names = sections[2], tree = sections[3];
    if (records.size % kRecordSize || tree.size % kEntrySize || tree.size == 0) {
      error = Utf8(path) + " is damaged (bad table sizes)";
      return false;
    }
    std::vector<uint8_t> raw(records.size);
    if (!ReadAt(records.offset, raw)) {
      error = "can't read " + Utf8(path);
      return false;
    }
    records_.resize(records.size / kRecordSize);
    for (size_t r = 0; r < records_.size(); ++r) {
      const uint8_t* p = raw.data() + r * kRecordSize;
      records_[r].base = Be64(p);
      for (size_t i = 0; i < kBlocksPerRecord; ++i) {
        records_[r].sizes[i] = Be16(p + 8 + i * 2);
      }
    }
    names_.resize(names.size);
    tree_.resize(tree.size);
    if (!ReadAt(names.offset, names_) || !ReadAt(tree.offset, tree_)) {
      error = "can't read " + Utf8(path);
      return false;
    }
    std::set<uint32_t> visited;
    if (!IsDirectory(0) || !ReadDirectory(0, "", visited, 0)) {
      error = Utf8(path) + " is damaged (bad file tree)";
      return false;
    }
    context_ = ZSTD_createDCtx();
    block_.resize(kBlockSize);
    packed_.resize(kBlockSize);
    return true;
  }

  bool Read(const SourceFile& file, uint64_t offset, std::span<uint8_t> out) override {
    const auto it = starts_.find(file.path);
    if (it == starts_.end() || offset + out.size() > file.size) {
      return false;
    }
    uint64_t at = it->second + offset;
    size_t done = 0;
    while (done < out.size()) {
      const uint64_t block = at / kBlockSize;
      const size_t inside = size_t(at % kBlockSize);
      if (!LoadBlock(block)) {
        return false;
      }
      const size_t take = std::min(out.size() - done, size_t(kBlockSize) - inside);
      std::memcpy(out.data() + done, block_.data() + inside, take);
      done += take;
      at += take;
    }
    return true;
  }

  std::string_view Kind() const override { return "ZArchive"; }

 private:
  struct Record {
    uint64_t base = 0;
    uint16_t sizes[kBlocksPerRecord] = {};
  };

  bool ReadAt(uint64_t offset, std::span<uint8_t> out) {
    in_.clear();
    in_.seekg(std::streamoff(offset));
    in_.read(reinterpret_cast<char*>(out.data()), std::streamsize(out.size()));
    return bool(in_);
  }

  const uint8_t* Entry(uint32_t index) const { return tree_.data() + size_t(index) * kEntrySize; }
  uint32_t EntryCount() const { return uint32_t(tree_.size() / kEntrySize); }
  bool IsDirectory(uint32_t index) const { return !(LoadBE32(Entry(index)) & 0x80000000u); }

  bool Name(uint32_t index, std::string& name) const {
    uint32_t at = LoadBE32(Entry(index)) & 0x7FFFFFFFu;
    if (at == 0x7FFFFFFFu || at >= names_.size()) {
      return false;
    }
    uint32_t length = names_[at] & 0x7F;
    if (names_[at] & 0x80) {
      if (at + 1 >= names_.size()) {
        return false;
      }
      length |= uint32_t(names_[at + 1]) << 7;
      at += 2;
    } else {
      at += 1;
    }
    if (at + length > names_.size()) {
      return false;
    }
    name.assign(reinterpret_cast<const char*>(names_.data() + at), length);
    return true;
  }

  bool ReadDirectory(uint32_t index, const std::string& prefix, std::set<uint32_t>& visited, int depth) {
    if (depth > kMaxDepth || !visited.insert(index).second) {
      return false;
    }
    const uint8_t* e = Entry(index);
    const uint32_t first = LoadBE32(e + 4), count = LoadBE32(e + 8);
    if (first > EntryCount() || count > EntryCount() - first) {
      return false;
    }
    for (uint32_t i = first; i < first + count; ++i) {
      std::string name;
      if (!Name(i, name) || name.empty() || name.find('/') != std::string::npos) {
        return false;
      }
      const std::string path = prefix.empty() ? name : prefix + "/" + name;
      if (IsDirectory(i)) {
        if (!ReadDirectory(i, path, visited, depth + 1)) {
          return false;
        }
        continue;
      }
      const uint8_t* f = Entry(i);
      const uint32_t high = LoadBE32(f + 12);
      const uint64_t start = LoadBE32(f + 4) | uint64_t(high & 0xFFFF) << 32;
      const uint64_t size = LoadBE32(f + 8) | uint64_t(high & 0xFFFF0000u) << 16;
      files_.push_back({path, size});
      starts_[path] = start;
    }
    return true;
  }

  bool LoadBlock(uint64_t block) {
    if (block == loaded_) {
      return true;
    }
    const size_t record = size_t(block / kBlocksPerRecord), slot = size_t(block % kBlocksPerRecord);
    if (record >= records_.size()) {
      return false;
    }
    uint64_t offset = records_[record].base;
    for (size_t i = 0; i < slot; ++i) {
      offset += uint64_t(records_[record].sizes[i]) + 1;
    }
    const size_t packed = size_t(records_[record].sizes[slot]) + 1;
    if (offset + packed > data_.size) {
      return false;
    }
    loaded_ = ~0ull;
    if (packed == kBlockSize) {
      if (!ReadAt(data_.offset + offset, block_)) {
        return false;
      }
    } else {
      if (!ReadAt(data_.offset + offset, {packed_.data(), packed})) {
        return false;
      }
      const size_t made = ZSTD_decompressDCtx(context_, block_.data(), block_.size(), packed_.data(), packed);
      if (ZSTD_isError(made) || made != kBlockSize) {
        return false;
      }
    }
    loaded_ = block;
    return true;
  }

  std::ifstream in_;
  Section data_;
  std::vector<Record> records_;
  std::vector<uint8_t> names_, tree_;
  std::map<std::string, uint64_t> starts_;
  ZSTD_DCtx* context_ = nullptr;
  std::vector<uint8_t> block_, packed_;
  uint64_t loaded_ = ~0ull;
};

}  // namespace

bool IsZArchive(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return false;
  }
  in.seekg(0, std::ios::end);
  const auto size = in.tellg();
  if (size < std::streamoff(kFooterSize)) {
    return false;
  }
  uint8_t tail[8];
  in.seekg(size - std::streamoff(8));
  in.read(reinterpret_cast<char*>(tail), 8);
  return in && LoadBE32(tail) == kVersion1 && LoadBE32(tail + 4) == kMagic;
}

std::unique_ptr<Source> OpenZArchive(const std::filesystem::path& path, std::string& error) {
  auto archive = std::make_unique<ZArchive>();
  if (!archive->Open(path, error)) {
    return nullptr;
  }
  return archive;
}

}  // namespace launcher
