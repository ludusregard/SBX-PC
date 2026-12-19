// Where an install reads the game from: a disc image (a full Redump dump in any
// of the four layouts, or an XISO: lossless, trimmed, wiped or rebuilt), a
// ZArchive (.zar), a folder the disc was extracted to, or an XboxKit .hash
// list naming the files to take from the folder it sits in. Paths are relative and '/'-separated,
// as on the disc.

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace launcher {

struct SourceFile {
  std::string path;
  uint64_t size = 0;
};

class Source {
 public:
  virtual ~Source() = default;

  // Files only, no folders.
  const std::vector<SourceFile>& Files() const { return files_; }

  // Case ignored (the disc's file system doesn't care).
  const SourceFile* Find(std::string_view path) const;

  // Reads `out.size()` bytes at `offset`. False past the end or on a read error.
  virtual bool Read(const SourceFile& file, uint64_t offset, std::span<uint8_t> out) = 0;

  // "disc image" or "folder", for messages.
  virtual std::string_view Kind() const = 0;

  const std::filesystem::path& Location() const { return location_; }

 protected:
  std::vector<SourceFile> files_;
  std::filesystem::path location_;
};

// A folder gives a folder source, a .hash file a file list, a file ending in a
// ZArchive footer a ZArchive; anything else is read as a disc image.
std::unique_ptr<Source> OpenSource(const std::filesystem::path& location, std::string& error);

// Disc images only.
std::unique_ptr<Source> OpenDiscImage(const std::filesystem::path& image, std::string& error);
std::unique_ptr<Source> OpenFolder(const std::filesystem::path& folder, std::string& error);
std::unique_ptr<Source> OpenFileList(const std::filesystem::path& list, std::string& error);

}  // namespace launcher
