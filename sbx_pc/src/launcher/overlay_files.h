// Loose archive files in a folder laid out like PATCH_DATA/<BUILD or
// BUILD_CRS> (or DATA's unpacked tree): files named by archive id, or listed in the folder's master TOC
// (<BUILD or BUILD_CRS>.xml) and the TOCs it names. Shared by the engine's
// overlay (hooks/overlay.h), which serves them, and the launcher, which checks
// mod packages. The format: docs/game_data.md, "Patch data".

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace launcher::overlay {

inline constexpr uint32_t kBuildCount = 23009;   // BUILD ids are 0-23008
inline constexpr uint32_t kBuildCrsCount = 1359;  // BUILD_CRS ids are 23009-24367

// The archive id a file name gives (the part before the first dot), or
// nullopt. crs: a BUILD_CRS folder, where the id within that archive is also
// taken. any: a flat folder (the languages'), where 0-23008 are BUILD ids and
// 23009-24367 BUILD_CRS ids.
std::optional<uint32_t> ParseId(const std::string& name, bool crs, bool any = false);

// The file's name if it's printable ASCII (the game's paths are C strings).
std::optional<std::string> AsciiName(const std::filesystem::path& file);

// `relative` under `dir`, each part matched without case (Linux tells them
// apart). Empty if missing or it would leave `dir`.
std::filesystem::path Resolve(const std::filesystem::path& dir, std::string relative);
// The same, only a regular file.
std::filesystem::path FileIn(const std::filesystem::path& dir, const std::string& name);

// `first` and the TOCs it names (<Toc Path>), recursively: depth first, each
// once, 16 deep at most, every path from the naming file's folder. Problems
// go to `warnings`, shown with `label` for `root`.
std::vector<std::filesystem::path> TocTree(const std::filesystem::path& root, const std::filesystem::path& first,
                                           const std::string& label, std::vector<std::string>& warnings);

struct ArchiveFile {
  uint32_t id = 0;
  uint32_t size = 0;
  std::filesystem::path file;  // on disk
  std::string relative;        // from the folder, backslashes (as the game's path takes it)
};

struct FolderScan {
  std::vector<ArchiveFile> files;           // one per id
  std::vector<std::filesystem::path> tocs;  // the TOCs read, master first (the texture library's too)
  std::vector<std::string> warnings;        // files and lines skipped, with the reason
  size_t by_toc = 0;                        // files a TOC lists (the rest are named by id)
};

// The folder's files: the master TOC `<master>.xml` and the TOCs it names
// first, then files named by id. The first file for an id wins. Dot names,
// non-ASCII names, .xml, .dds and .tsv files are skipped, so are a top-level
// MOVIE folder (a language's cutscenes), a top-level TXR folder (the packed
// archives, or PATCH_DATA's old layout) and files neither named by id nor
// listed.
FolderScan ScanArchiveFolder(const std::filesystem::path& dir, const std::string& master, const std::string& label,
                             bool crs);

}  // namespace launcher::overlay
