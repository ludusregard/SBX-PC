#include "launcher/source.h"

#include "launcher/paths.h"
#include "launcher/zarchive.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <system_error>

namespace launcher {

namespace {

bool SamePath(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    const auto ca = static_cast<unsigned char>(a[i] == '\\' ? '/' : a[i]);
    const auto cb = static_cast<unsigned char>(b[i] == '\\' ? '/' : b[i]);
    if (std::tolower(ca) != std::tolower(cb)) {
      return false;
    }
  }
  return true;
}

// The disc's file system (XDVDFS). Each directory is a binary tree of entries:
// u16 left, u16 right (in 4-byte units from the table's start), u32 sector,
// u32 size, u8 attributes, u8 name length, then the name.
class DiscImage final : public Source {
 public:
  static constexpr uint64_t kSector = 2048;

  bool Open(const std::filesystem::path& image, std::string& error) {
    location_ = image;
    in_.open(image, std::ios::binary);
    if (!in_) {
      error = "can't open " + Utf8(image);
      return false;
    }
    in_.seekg(0, std::ios::end);
    image_size_ = uint64_t(in_.tellg());

    // Trimmed XISO first, then the full disc's game partition (XGD2, XGD3, XGD1,
    // XGD2 hybrid).
    static constexpr uint64_t kPartitions[] = {0, 0xFD90000, 0x2080000, 0x18300000, 0x89D80000};
    for (uint64_t base : kPartitions) {
      uint8_t head[28];
      if (!ReadAt(base + 32 * kSector, head)) {
        continue;
      }
      if (std::memcmp(head, "MICROSOFT*XBOX*MEDIA", 20) != 0) {
        continue;
      }
      base_ = base;
      const uint32_t root_sector = Le32(head + 20);
      const uint32_t root_size = Le32(head + 24);
      std::set<uint64_t> visited;
      if (!ReadDirectory(root_sector, root_size, "", visited, 0, error)) {
        return false;
      }
      return true;
    }
    error = Utf8(image) + " isn't an Xbox 360 disc image (no game partition found)";
    return false;
  }

  bool Read(const SourceFile& file, uint64_t offset, std::span<uint8_t> out) override {
    const auto it = sectors_.find(file.path);
    if (it == sectors_.end() || offset + out.size() > file.size) {
      return false;
    }
    return ReadAt(base_ + it->second * kSector + offset, out);
  }

  std::string_view Kind() const override { return "disc image"; }

 private:
  static uint32_t Le32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
  }

  bool ReadAt(uint64_t at, std::span<uint8_t> out) {
    if (at + out.size() > image_size_) {
      return false;
    }
    in_.clear();
    in_.seekg(std::streamoff(at));
    in_.read(reinterpret_cast<char*>(out.data()), std::streamsize(out.size()));
    return bool(in_);
  }

  bool ReadDirectory(uint32_t sector, uint32_t size, const std::string& prefix,
                     std::set<uint64_t>& visited, int depth, std::string& error) {
    if (size == 0) {
      return true;
    }
    if (depth > 32 || !visited.insert(sector).second || size > (64u << 20)) {
      error = "the disc image's directory tree is damaged near " + prefix;
      return false;
    }
    std::vector<uint8_t> table(size);
    if (!ReadAt(base_ + uint64_t(sector) * kSector, table)) {
      error = "the disc image is cut short (a directory past its end)";
      return false;
    }
    std::vector<size_t> stack{0};
    std::set<size_t> seen;
    while (!stack.empty()) {
      const size_t at = stack.back();
      stack.pop_back();
      if (at + 14 > table.size() || !seen.insert(at).second) {
        continue;
      }
      const uint8_t* e = table.data() + at;
      const uint16_t left = uint16_t(e[0] | e[1] << 8);
      const uint16_t right = uint16_t(e[2] | e[3] << 8);
      if (left == 0xFFFF && right == 0xFFFF) {
        continue;  // sector padding
      }
      const uint32_t start = Le32(e + 4);
      const uint32_t length = Le32(e + 8);
      const uint8_t attributes = e[12];
      const uint8_t name_length = e[13];
      if (at + 14 + name_length > table.size()) {
        continue;
      }
      const std::string path =
          prefix + std::string(reinterpret_cast<const char*>(e + 14), name_length);
      if (attributes & 0x10) {
        if (!ReadDirectory(start, length, path + "/", visited, depth + 1, error)) {
          return false;
        }
      } else {
        if (base_ + uint64_t(start) * kSector + length > image_size_) {
          error = "the disc image is cut short (" + path + " runs past its end)";
          return false;
        }
        files_.push_back({path, length});
        sectors_[path] = start;
      }
      if (left) {
        stack.push_back(size_t(left) * 4);
      }
      if (right) {
        stack.push_back(size_t(right) * 4);
      }
    }
    return true;
  }

  std::ifstream in_;
  uint64_t image_size_ = 0;
  uint64_t base_ = 0;
  std::map<std::string, uint32_t> sectors_;
};

class Folder final : public Source {
 public:
  // An XboxKit .hash list ('<sha1> <path>' per line) names the files to take
  // from the folder it sits in; the rest of the folder is ignored.
  bool OpenList(const std::filesystem::path& list, std::string& error) {
    location_ = list.parent_path();
    std::ifstream in(list);
    if (!in) {
      error = "can't open " + Utf8(list);
      return false;
    }
    std::string line;
    while (std::getline(in, line)) {
      while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
        line.pop_back();
      }
      const size_t space = line.find(' ');
      if (line.empty() || space != 40) {
        if (!line.empty()) {
          error = Utf8(list) + " isn't a file list ('<sha1> <path>' per line)";
          return false;
        }
        continue;
      }
      std::string path = line.substr(41);
      std::error_code ec;
      const auto on_disk = location_ / PathFromUtf8(path);
      const uint64_t size = std::filesystem::file_size(on_disk, ec);
      if (ec) {
        error = path + " from " + Utf8(list) + " isn't in " + Utf8(location_);
        return false;
      }
      files_.push_back({std::move(path), size});
    }
    return true;
  }

  bool Open(const std::filesystem::path& folder, std::string& error) {
    location_ = folder;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(folder, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
      if (!it->is_regular_file(ec)) {
        continue;
      }
      std::string path = GenericUtf8(it->path().lexically_relative(folder));
      files_.push_back({std::move(path), it->file_size(ec)});
    }
    if (ec) {
      error = "can't read " + Utf8(folder) + ": " + ec.message();
      return false;
    }
    return true;
  }

  bool Read(const SourceFile& file, uint64_t offset, std::span<uint8_t> out) override {
    if (open_path_ != file.path) {
      open_.close();
      open_.clear();
      open_.open(location_ / PathFromUtf8(file.path), std::ios::binary);
      open_path_ = file.path;
    }
    if (!open_ || offset + out.size() > file.size) {
      return false;
    }
    open_.clear();
    open_.seekg(std::streamoff(offset));
    open_.read(reinterpret_cast<char*>(out.data()), std::streamsize(out.size()));
    return bool(open_);
  }

  std::string_view Kind() const override { return "folder"; }

 private:
  std::ifstream open_;
  std::string open_path_;
};

}  // namespace

const SourceFile* Source::Find(std::string_view path) const {
  for (const SourceFile& file : files_) {
    if (SamePath(file.path, path)) {
      return &file;
    }
  }
  return nullptr;
}

std::unique_ptr<Source> OpenDiscImage(const std::filesystem::path& image, std::string& error) {
  auto disc = std::make_unique<DiscImage>();
  if (!disc->Open(image, error)) {
    return nullptr;
  }
  return disc;
}

std::unique_ptr<Source> OpenFolder(const std::filesystem::path& folder, std::string& error) {
  auto source = std::make_unique<Folder>();
  if (!source->Open(folder, error)) {
    return nullptr;
  }
  return source;
}

std::unique_ptr<Source> OpenFileList(const std::filesystem::path& list, std::string& error) {
  auto source = std::make_unique<Folder>();
  if (!source->OpenList(list, error)) {
    return nullptr;
  }
  return source;
}

std::unique_ptr<Source> OpenSource(const std::filesystem::path& location, std::string& error) {
  std::error_code ec;
  if (std::filesystem::is_directory(location, ec)) {
    return OpenFolder(location, error);
  }
  if (!std::filesystem::exists(location, ec)) {
    error = Utf8(location) + " doesn't exist";
    return nullptr;
  }
  std::string extension = Utf8(location.extension());
  for (char& c : extension) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  if (extension == ".hash") {
    return OpenFileList(location, error);
  }
  if (IsZArchive(location)) {
    return OpenZArchive(location, error);
  }
  return OpenDiscImage(location, error);
}

}  // namespace launcher
