// The unpacked game data (docs/loose_layout.md): the archives' entries as loose
// files in DATA/BUILD and DATA/BUILD_CRS, at the paths the shipped layout
// (LOOSE_LAYOUT.tsv beside TABLES.xml) gives, with the TOCs the engine's
// overlay reads (BUILD.xml, BUILD_CRS.xml and one per folder) and LOOSE.tsv
// listing each file's size and hash. The packed archives are in
// DATA/BUILD/TXR: the engine reads every id the loose tree lacks from them, and
// the launcher restores a changed loose file from them (after repairing them
// from the disc when they changed). Once a folder has every id with data, its
// archive's .DAT can be removed (RemovePacked; its .TOC stays, the engine's
// index): PACKED_REMOVED.txt in the folder says so, the install's check skips
// it, and a restore reinstalls it from the disc first. Only SBX's archives are
// unpacked for now (the other disc's ids differ; its map comes once this
// layout is settled).
//
// STOCK_HASHES.tsv (beside TABLES.xml): the leaderboards' baseline, the
// expected hash of every gameplay archive file (mods::GameplayArchiveId):
// the disc's, and SBX's own fix where PATCH_DATA has one. Hashes only.

#pragma once

#include "launcher/install.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace launcher::loose {

inline constexpr std::string_view kLayoutFile = "LOOSE_LAYOUT.tsv";
inline constexpr std::string_view kListFile = "LOOSE.tsv";
inline constexpr std::string_view kStockHashesFile = "STOCK_HASHES.tsv";
inline constexpr std::string_view kRemovedFile = "PACKED_REMOVED.txt";

// XXH3-64, as the engine's gameplay fingerprint hashes files.
uint64_t Hash(std::span<const uint8_t> bytes);

// One line of the layout: an archive id's path from its archive's loose folder
// ('/'-separated) and the group that owns it (cars, courses, language...).
struct LayoutEntry {
  uint32_t id = 0;
  std::string group;
  std::string path;
};

// Ids from 23009 are the course archive's.
bool IsCourseId(uint32_t id);
// The disc's ids (the movies, loose on the disc) are never unpacked. The
// language ids are (the stock language's; ADDON_DATA/LANGUAGE serves over them).
bool Unpacked(const LayoutEntry& entry);

bool ReadLayout(const std::filesystem::path& file, std::vector<LayoutEntry>& out, std::string& error);

// A packed archive's TOC entry (big-endian on disc).
struct PackedEntry {
  uint32_t start_sector = 0;  // 0: no data in the .DAT (empty, or a loose file on the disc)
  uint32_t stored_size = 0;
  uint32_t unpacked_size = 0;  // 0: stored as it is
};

bool ReadToc(const std::filesystem::path& toc, std::vector<PackedEntry>& out, std::string& error);
// The entry's bytes, unpacked.
bool ReadEntry(std::ifstream& dat, const PackedEntry& entry, std::vector<uint8_t>& out, std::string& error);

// DATA/BUILD (crs: DATA/BUILD_CRS) under the content folder.
std::filesystem::path LooseFolder(const std::filesystem::path& assets, bool crs);

// The packed archive an unpack reads: SBX's (the course archive's SBX_ copy
// first, as an install with both discs names it). False when the install
// doesn't have SBX's (its TOC's SHA-1 isn't the known one).
struct Packed {
  std::filesystem::path toc, dat;
};
bool FindPacked(const std::filesystem::path& assets, bool crs, Packed& out, std::string& error);
// Tests: any archive unpacks (no known-disc check).
void AcceptAnyArchiveForTests(bool accept);

// One LOOSE.tsv line: an unpacked file (path from its archive's loose folder)
// with the stock bytes' size and hash, and the file's write time as the
// launcher left it (the engine takes the hash without reading a file whose
// size and time are unchanged).
struct Listed {
  uint32_t id = 0;
  std::string path;
  uint64_t size = 0;
  uint64_t hash = 0;
  int64_t time = 0;
};
bool ReadList(const std::filesystem::path& file, std::vector<Listed>& out, std::string& error);

// A file's write time as LOOSE.tsv has it (0 when it can't be read).
int64_t WriteTime(const std::filesystem::path& file);

// The file's stock hash when its size and write time are LOOSE.tsv's.
const Listed* Unchanged(const std::map<uint32_t, Listed>& list, uint32_t id, const std::filesystem::path& file);

struct Options {
  bool courses = false;  // the course archive too (3.3 GB more)
};

struct Report {
  size_t files = 0;
  uint64_t bytes = 0;
  size_t empty = 0;  // ids with no data (empty part slots): no file
};

// Unpacks SBX's main archive (and with options.courses its course archive)
// into the loose folders, writes their TOCs, then LOOSE.tsv last (the engine
// serves a folder only once it has one). An unpack again rewrites everything.
bool Unpack(const std::filesystem::path& assets, const std::vector<LayoutEntry>& layout, const Options& options,
            const Progress& progress, Report& report, std::string& error);

struct Problem {
  enum Kind { kMissing, kSize, kHash } kind = kMissing;
  bool crs = false;
  Listed file;
};

// Checks every file the loose folders' LOOSE.tsv list. False only when the
// check itself failed (cancelled); no loose folder is no problem.
bool Verify(const std::filesystem::path& assets, const Progress& progress, std::vector<Problem>& problems,
            std::string& error);

// The problem files unpacked again from the packed archives (repair those from
// the disc first if they changed: install's Verify).
bool Restore(const std::filesystem::path& assets, std::span<const Problem> problems, const Progress& progress,
             std::string& error);

// The gameplay baseline for the release: for each gameplay id, the disc's
// hash (from SBX's packed archives) and, where `patch_data` (a PATCH_DATA
// folder) serves one, its fix's. Lines "id<TAB>hash<TAB>disc|fix".
bool WriteStockHashes(const std::filesystem::path& assets, const std::filesystem::path& patch_data,
                      const std::filesystem::path& out, std::string& error);

// id -> its expected hashes. A missing file reads as empty (no error).
bool ReadStockHashes(const std::filesystem::path& file, std::map<uint32_t, std::vector<uint64_t>>& out,
                     std::string& error);

// The packed archive files removed after their folder was unpacked whole:
// content-relative paths ("DATA/BUILD/TXR/BUILD.DAT"), from the folder's
// PACKED_REMOVED.txt. Empty when nothing was removed.
std::vector<std::string> RemovedPacked(const std::filesystem::path& assets, bool crs);
// The removed .DAT on the host (empty path when it wasn't removed).
std::filesystem::path RemovedDat(const std::filesystem::path& assets, bool crs);

// Removes the folder's archive .DAT once the folder is whole: LOOSE.tsv lists
// every id the archive has data for (the disc's own loose files aside) and
// every listed file checks out. Writes PACKED_REMOVED.txt first. False (and
// nothing removed) when it isn't whole.
bool RemovePacked(const std::filesystem::path& assets, bool crs, const Progress& progress, std::string& error);

// PATCH_DATA's two archive folders: PATCH_DATA/BUILD and PATCH_DATA/BUILD_CRS,
// or the old layout's PATCH_DATA/BUILD/TXR/BUILD and .../BUILD_CRS while a
// PATCH_DATA/BUILD/TXR folder exists (old says which).
std::filesystem::path PatchFolder(const std::filesystem::path& patch_data, bool crs, bool* old = nullptr);

}  // namespace launcher::loose
