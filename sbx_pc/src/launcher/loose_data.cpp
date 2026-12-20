// The unpacked game data (see loose_data.h).

#include "launcher/loose_data.h"

#include "base/hash.h"
#include "game/ucl.h"
#include "launcher/hashing.h"
#include "launcher/known_files.h"
#include "launcher/mods.h"
#include "launcher/overlay_files.h"
#include "launcher/paths.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <set>
#include <sstream>
#include <system_error>

namespace launcher::loose {

namespace {

constexpr uint32_t kSectorSize = 2048;
bool g_any_archive = false;  // AcceptAnyArchiveForTests
constexpr uint32_t kFirstCrsId = overlay::kBuildCount;
constexpr uint32_t kIdCount = overlay::kBuildCount + overlay::kBuildCrsCount;
// The folders that get a TOC per sub-folder (a car, a traffic car, a wheel, a course place).
constexpr std::string_view kTwoLevels[] = {"CARS", "TRAFFIC", "WHEELS", "TIRES", "COURSES"};

std::string Master(bool crs) { return crs ? "BUILD_CRS" : "BUILD"; }

uint32_t BigEndian32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

std::string Hex64(uint64_t v) {
  char text[20];
  std::snprintf(text, sizeof(text), "%016llX", static_cast<unsigned long long>(v));
  return text;
}

std::vector<std::string> Split(const std::string& line, char by) {
  std::vector<std::string> out;
  size_t at = 0;
  while (true) {
    const size_t cut = line.find(by, at);
    out.push_back(line.substr(at, cut == std::string::npos ? std::string::npos : cut - at));
    if (cut == std::string::npos) {
      return out;
    }
    at = cut + 1;
  }
}

bool ParseNumber(const std::string& text, uint64_t& out, int base = 10) {
  if (text.empty()) {
    return false;
  }
  char* end = nullptr;
  out = std::strtoull(text.c_str(), &end, base);
  return end && *end == '\0';
}

std::filesystem::path Under(const std::filesystem::path& folder, const std::string& relative) {
  std::filesystem::path out = folder;
  for (const std::string& part : Split(relative, '/')) {
    out /= PathFromUtf8(part);
  }
  return out;
}

bool ReadAll(const std::filesystem::path& file, std::vector<uint8_t>& out) {
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    return false;
  }
  out.assign(std::istreambuf_iterator<char>(in), {});
  return !in.bad();
}

bool WriteAll(const std::filesystem::path& file, std::span<const uint8_t> bytes, std::string& error) {
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
  out.close();
  if (!out) {
    error = "can't write " + Utf8(file);
    return false;
  }
  return true;
}

bool WriteText(const std::filesystem::path& file, const std::string& text, std::string& error) {
  return WriteAll(file, {reinterpret_cast<const uint8_t*>(text.data()), text.size()}, error);
}

std::string Sha1Of(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    return {};
  }
  Sha1 sha;
  std::vector<uint8_t> buffer(1 << 20);
  while (in) {
    in.read(reinterpret_cast<char*>(buffer.data()), std::streamsize(buffer.size()));
    sha.Update({buffer.data(), size_t(in.gcount())});
  }
  const auto digest = sha.Finish();
  return ToHex(digest);
}

// The TOCs of a loose folder: the master names a TOC per top folder, each of
// kTwoLevels' a TOC per sub-folder; each lists its files from its own folder.
std::map<std::string, std::vector<std::string>> TocLines(const std::vector<Listed>& files, bool crs) {
  std::map<std::string, std::vector<std::string>> tocs;  // TOC path from the folder -> lines
  std::map<std::string, std::set<std::string>> links;
  const std::string master = Master(crs) + ".xml";
  for (const Listed& f : files) {
    const std::vector<std::string> parts = Split(f.path, '/');
    std::string folder;
    if (parts.size() > 2 && std::find(std::begin(kTwoLevels), std::end(kTwoLevels), parts[0]) != std::end(kTwoLevels)) {
      folder = parts[0] + "/" + parts[1];
      links[parts[0] + "/" + parts[0] + ".xml"].insert(parts[1] + "/" + parts[1] + ".xml");
      links[master].insert(parts[0] + "/" + parts[0] + ".xml");
    } else if (parts.size() > 1) {
      folder = parts[0];
      links[master].insert(parts[0] + "/" + parts[0] + ".xml");
    }
    const std::string toc = folder.empty() ? master : folder + "/" + Split(folder, '/').back() + ".xml";
    const std::string relative = folder.empty() ? f.path : f.path.substr(folder.size() + 1);
    tocs[toc].push_back("  <File Id=\"" + std::to_string(f.id) + "\" Path=\"" + relative + "\"/>");
  }
  for (auto& [toc, names] : links) {
    std::vector<std::string>& lines = tocs[toc];
    std::vector<std::string> head;
    for (const std::string& name : names) {
      head.push_back("  <Toc Path=\"" + name + "\"/>");
    }
    lines.insert(lines.begin(), head.begin(), head.end());
  }
  return tocs;
}

bool WriteTocs(const std::filesystem::path& folder, const std::vector<Listed>& files, bool crs, std::string& error) {
  for (const auto& [toc, lines] : TocLines(files, crs)) {
    std::string text =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<!-- The unpacked game data's TOC (docs/loose_layout.md), written by the launcher: archive ids by\n"
        "     path from this file's folder. Unpacking again rewrites it. -->\n"
        "<TOC>\n";
    for (const std::string& line : lines) {
      text += line + "\n";
    }
    text += "</TOC>\n";
    if (!WriteText(Under(folder, toc), text, error)) {
      return false;
    }
  }
  return true;
}

bool WriteList(const std::filesystem::path& file, const std::vector<Listed>& files, std::string& error) {
  std::string text =
      "# The unpacked files (docs/loose_layout.md): id, path, the stock bytes' size and XXH3-64, the file's write "
      "time\n";
  for (const Listed& f : files) {
    text += std::to_string(f.id) + "\t" + f.path + "\t" + std::to_string(f.size) + "\t" + Hex64(f.hash) + "\t" +
            std::to_string(f.time) + "\n";
  }
  return WriteText(file, text, error);
}

struct OpenArchive {
  Packed packed;
  std::vector<PackedEntry> toc;
  std::ifstream dat;
};

bool Open(const std::filesystem::path& assets, bool crs, OpenArchive& out, std::string& error) {
  if (!FindPacked(assets, crs, out.packed, error) || !ReadToc(out.packed.toc, out.toc, error)) {
    return false;
  }
  out.dat.open(out.packed.dat, std::ios::binary);
  if (!out.dat) {
    error = "can't open " + Utf8(out.packed.dat);
    return false;
  }
  return true;
}

const PackedEntry* EntryOf(const OpenArchive& archive, uint32_t id) {
  const uint32_t index = IsCourseId(id) ? id - kFirstCrsId : id;
  return index < archive.toc.size() ? &archive.toc[index] : nullptr;
}

bool Cancelled(const Progress& progress) { return progress.cancelled && progress.cancelled(); }

void Update(const Progress& progress, std::string_view file, uint64_t done, uint64_t total) {
  if (progress.update) {
    progress.update(file, done, total);
  }
}

}  // namespace

uint64_t Hash(std::span<const uint8_t> bytes) { return base::Hash64(bytes.data(), bytes.size()); }

bool IsCourseId(uint32_t id) { return id >= kFirstCrsId; }

bool Unpacked(const LayoutEntry& entry) { return entry.group != "disc"; }

bool ReadLayout(const std::filesystem::path& file, std::vector<LayoutEntry>& out, std::string& error) {
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    error = "can't read " + Utf8(file);
    return false;
  }
  out.clear();
  std::set<uint32_t> ids;
  std::set<std::string> paths;
  std::string line;
  for (size_t number = 1; std::getline(in, line); ++number) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (line.empty() || line[0] == '#') {
      continue;
    }
    const std::vector<std::string> cells = Split(line, '\t');
    uint64_t id = 0;
    if (cells.size() < 3 || !ParseNumber(cells[0], id) || id >= kIdCount || cells[2].empty() ||
        cells[2].find("..") != std::string::npos || cells[2].find('\\') != std::string::npos || cells[2][0] == '/') {
      error = Utf8(file) + ": line " + std::to_string(number) + " isn't \"id<TAB>group<TAB>path\"";
      return false;
    }
    const std::string key = (IsCourseId(uint32_t(id)) ? "C:" : "B:") + cells[2];
    if (!ids.insert(uint32_t(id)).second || !paths.insert(key).second) {
      error = Utf8(file) + ": line " + std::to_string(number) + ": the id or the path is there twice";
      return false;
    }
    out.push_back({uint32_t(id), cells[1], cells[2]});
  }
  return true;
}

bool ReadToc(const std::filesystem::path& toc, std::vector<PackedEntry>& out, std::string& error) {
  std::vector<uint8_t> bytes;
  if (!ReadAll(toc, bytes) || bytes.size() < 16) {
    error = "can't read " + Utf8(toc);
    return false;
  }
  const uint32_t count = BigEndian32(bytes.data());
  if (bytes.size() < 16 + uint64_t(count) * 16) {
    error = Utf8(toc) + " is shorter than its entry count says";
    return false;
  }
  out.resize(count);
  for (uint32_t i = 0; i < count; ++i) {
    const uint8_t* e = bytes.data() + 16 + size_t(i) * 16;
    out[i] = {BigEndian32(e), BigEndian32(e + 4), BigEndian32(e + 8)};
  }
  return true;
}

bool ReadEntry(std::ifstream& dat, const PackedEntry& entry, std::vector<uint8_t>& out, std::string& error) {
  std::vector<uint8_t> stored(entry.stored_size);
  dat.clear();
  dat.seekg(std::streamoff(uint64_t(entry.start_sector) * kSectorSize));
  dat.read(reinterpret_cast<char*>(stored.data()), std::streamsize(stored.size()));
  if (!dat) {
    error = "a read past the archive's end";
    return false;
  }
  if (entry.unpacked_size == 0) {
    out = std::move(stored);
    return true;
  }
  out.assign(entry.unpacked_size, 0);
  const size_t length = ucl::StreamLength(stored.data(), stored.size());
  if (length == 0 || !ucl::Unpack({stored.data(), length}, {out.data(), out.size()})) {
    error = "it doesn't unpack";
    return false;
  }
  return true;
}

void AcceptAnyArchiveForTests(bool accept) { g_any_archive = accept; }

std::filesystem::path LooseFolder(const std::filesystem::path& assets, bool crs) {
  return assets / "DATA" / PathFromUtf8(Master(crs));
}

bool FindPacked(const std::filesystem::path& assets, bool crs, Packed& out, std::string& error) {
  const std::filesystem::path txr = assets / "DATA" / "BUILD" / "TXR";
  const std::string name = Master(crs);
  const DiscFileHash* known = FindDiscFile(kSbxDiscFiles, "DATA/BUILD/TXR/" + name + ".TOC");
  for (const std::string_view prefix : {std::string_view("SBX_"), std::string_view()}) {
    if (!crs && !prefix.empty()) {
      continue;
    }
    const std::filesystem::path toc = txr / PathFromUtf8(std::string(prefix) + name + ".TOC");
    std::error_code ec;
    if (!std::filesystem::is_regular_file(toc, ec)) {
      continue;
    }
    if (!g_any_archive && (known == nullptr || Sha1Of(toc) != known->sha1)) {
      error = Utf8(toc) + " isn't Shutokou Battle X's: only its archives unpack for now";
      return false;
    }
    out = {toc, txr / PathFromUtf8(std::string(prefix) + name + ".DAT")};
    return true;
  }
  error = "no " + name + ".TOC in " + Utf8(txr);
  return false;
}

bool ReadList(const std::filesystem::path& file, std::vector<Listed>& out, std::string& error) {
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    error = "can't read " + Utf8(file);
    return false;
  }
  out.clear();
  std::string line;
  for (size_t number = 1; std::getline(in, line); ++number) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (line.empty() || line[0] == '#') {
      continue;
    }
    const std::vector<std::string> cells = Split(line, '\t');
    uint64_t id = 0, size = 0, hash = 0;
    if (cells.size() < 4 || !ParseNumber(cells[0], id) || id >= kIdCount || !ParseNumber(cells[2], size) ||
        !ParseNumber(cells[3], hash, 16) || cells[1].find("..") != std::string::npos) {
      error = Utf8(file) + ": line " + std::to_string(number) + " doesn't read";
      return false;
    }
    const int64_t time = cells.size() > 4 ? std::strtoll(cells[4].c_str(), nullptr, 10) : 0;
    out.push_back({uint32_t(id), cells[1], size, hash, time});
  }
  return true;
}

int64_t WriteTime(const std::filesystem::path& file) {
  std::error_code ec;
  const auto time = std::filesystem::last_write_time(file, ec);
  return ec ? 0 : int64_t(time.time_since_epoch().count());
}

const Listed* Unchanged(const std::map<uint32_t, Listed>& list, uint32_t id, const std::filesystem::path& file) {
  const auto it = list.find(id);
  if (it == list.end() || it->second.time == 0) {
    return nullptr;
  }
  std::error_code ec;
  const uint64_t size = std::filesystem::file_size(file, ec);
  if (ec || size != it->second.size || WriteTime(file) != it->second.time) {
    return nullptr;
  }
  return &it->second;
}

bool Unpack(const std::filesystem::path& assets, const std::vector<LayoutEntry>& layout, const Options& options,
            const Progress& progress, Report& report, std::string& error) {
  report = {};
  for (const bool crs : {false, true}) {
    if (crs && !options.courses) {
      continue;
    }
    OpenArchive archive;
    if (!Open(assets, crs, archive, error)) {
      return false;
    }
    const std::filesystem::path folder = LooseFolder(assets, crs);
    std::error_code ec;
    // Not served until it's whole again: LOOSE.tsv goes first, the master TOC with it.
    std::filesystem::remove(folder / PathFromUtf8(kListFile), ec);
    std::filesystem::remove(folder / PathFromUtf8(Master(crs) + ".xml"), ec);
    std::vector<const LayoutEntry*> entries;
    uint64_t total = 0;
    for (const LayoutEntry& e : layout) {
      if (IsCourseId(e.id) != crs || !Unpacked(e)) {
        continue;
      }
      const PackedEntry* packed = EntryOf(archive, e.id);
      if (packed == nullptr) {
        error = Utf8(archive.packed.toc) + " has no entry for id " + std::to_string(e.id);
        return false;
      }
      if (packed->start_sector == 0 || packed->stored_size == 0) {
        ++report.empty;
        continue;
      }
      entries.push_back(&e);
      total += packed->stored_size;
    }
    std::vector<Listed> files;
    std::vector<uint8_t> bytes;
    uint64_t done = 0;
    for (const LayoutEntry* e : entries) {
      if (Cancelled(progress)) {
        error = "stopped; unpack again to finish";
        return false;
      }
      const PackedEntry& packed = *EntryOf(archive, e->id);
      Update(progress, e->path, done, total);
      if (!ReadEntry(archive.dat, packed, bytes, error)) {
        error = "id " + std::to_string(e->id) + ": " + error;
        return false;
      }
      const std::filesystem::path file = Under(folder, e->path);
      if (!WriteAll(file, bytes, error)) {
        return false;
      }
      files.push_back({e->id, e->path, bytes.size(), Hash(bytes), WriteTime(file)});
      report.bytes += bytes.size();
      done += packed.stored_size;
    }
    Update(progress, "", total, total);
    if (!WriteTocs(folder, files, crs, error) || !WriteList(folder / PathFromUtf8(kListFile), files, error)) {
      return false;
    }
    report.files += files.size();
  }
  return true;
}

bool Verify(const std::filesystem::path& assets, const Progress& progress, std::vector<Problem>& problems,
            std::string& error) {
  problems.clear();
  std::vector<std::pair<bool, Listed>> all;
  uint64_t total = 0;
  for (const bool crs : {false, true}) {
    const std::filesystem::path list = LooseFolder(assets, crs) / PathFromUtf8(kListFile);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(list, ec)) {
      continue;
    }
    std::vector<Listed> files;
    if (!ReadList(list, files, error)) {
      return false;
    }
    for (Listed& f : files) {
      total += f.size;
      all.emplace_back(crs, std::move(f));
    }
  }
  uint64_t done = 0;
  std::vector<uint8_t> bytes;
  for (const auto& [crs, f] : all) {
    if (Cancelled(progress)) {
      error = "stopped";
      return false;
    }
    Update(progress, f.path, done, total);
    done += f.size;
    const std::filesystem::path file = Under(LooseFolder(assets, crs), f.path);
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(file, ec);
    if (ec) {
      problems.push_back({Problem::kMissing, crs, f});
    } else if (size != f.size) {
      problems.push_back({Problem::kSize, crs, f});
    } else if (!ReadAll(file, bytes) || Hash(bytes) != f.hash) {
      problems.push_back({Problem::kHash, crs, f});
    }
  }
  Update(progress, "", total, total);
  return true;
}

bool Restore(const std::filesystem::path& assets, std::span<const Problem> problems, const Progress& progress,
             std::string& error) {
  for (const bool crs : {false, true}) {
    std::vector<const Problem*> mine;
    for (const Problem& p : problems) {
      if (p.crs == crs) {
        mine.push_back(&p);
      }
    }
    if (mine.empty()) {
      continue;
    }
    if (const std::filesystem::path removed = RemovedDat(assets, crs); !removed.empty()) {
      std::error_code ec;
      if (!std::filesystem::is_regular_file(removed, ec)) {
        error = Utf8(removed) + " was removed after the unpack: repair from the disc (it's put back, then removed "
                "again)";
        return false;
      }
    }
    OpenArchive archive;
    if (!Open(assets, crs, archive, error)) {
      return false;
    }
    const std::filesystem::path list_file = LooseFolder(assets, crs) / PathFromUtf8(kListFile);
    std::vector<Listed> list;
    if (!ReadList(list_file, list, error)) {
      return false;
    }
    std::vector<uint8_t> bytes;
    for (size_t i = 0; i < mine.size(); ++i) {
      const Listed& f = mine[i]->file;
      if (Cancelled(progress)) {
        error = "stopped";
        return false;
      }
      Update(progress, f.path, i, mine.size());
      const PackedEntry* packed = EntryOf(archive, f.id);
      if (packed == nullptr || packed->start_sector == 0 || !ReadEntry(archive.dat, *packed, bytes, error)) {
        error = "id " + std::to_string(f.id) + " can't be read from " + Utf8(archive.packed.dat) +
                (error.empty() ? "" : ": " + error);
        return false;
      }
      if (bytes.size() != f.size || Hash(bytes) != f.hash) {
        error = Utf8(archive.packed.dat) + " changed (id " + std::to_string(f.id) +
                " isn't the stock bytes): verify and repair the install from the disc first";
        return false;
      }
      const std::filesystem::path file = Under(LooseFolder(assets, crs), f.path);
      if (!WriteAll(file, bytes, error)) {
        return false;
      }
      for (Listed& l : list) {
        if (l.id == f.id) {
          l.time = WriteTime(file);
        }
      }
    }
    if (!WriteList(list_file, list, error)) {
      return false;
    }
  }
  return true;
}

std::vector<std::string> RemovedPacked(const std::filesystem::path& assets, bool crs) {
  std::vector<std::string> out;
  std::ifstream in(LooseFolder(assets, crs) / PathFromUtf8(kRemovedFile), std::ios::binary);
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (!line.empty() && line[0] != '#' && line.find("..") == std::string::npos) {
      out.push_back(line);
    }
  }
  return out;
}

std::filesystem::path RemovedDat(const std::filesystem::path& assets, bool crs) {
  const std::vector<std::string> removed = RemovedPacked(assets, crs);
  return removed.empty() ? std::filesystem::path() : Under(assets, removed.front());
}

bool RemovePacked(const std::filesystem::path& assets, bool crs, const Progress& progress, std::string& error) {
  const std::filesystem::path folder = LooseFolder(assets, crs);
  Packed packed;
  std::vector<PackedEntry> toc;
  std::vector<Listed> list;
  if (!FindPacked(assets, crs, packed, error) || !ReadToc(packed.toc, toc, error) ||
      !ReadList(folder / PathFromUtf8(kListFile), list, error)) {
    return false;
  }
  std::set<uint32_t> listed;
  for (const Listed& l : list) {
    listed.insert(l.id);
  }
  const uint32_t first = crs ? kFirstCrsId : 0;
  size_t missing = 0;
  uint32_t first_missing = 0;
  for (uint32_t index = 0; index < toc.size(); ++index) {
    const PackedEntry& e = toc[index];
    if (e.start_sector != 0 && e.stored_size != 0 && !listed.contains(first + index)) {
      if (missing++ == 0) {
        first_missing = first + index;
      }
    }
  }
  if (missing != 0) {
    error = Utf8(folder) + " lacks " + std::to_string(missing) + " of the archive's ids (id " +
            std::to_string(first_missing) + " first): the archive is kept";
    return false;
  }
  std::vector<Problem> problems;
  if (!Verify(assets, progress, problems, error)) {
    return false;
  }
  for (const Problem& p : problems) {
    if (p.crs == crs) {
      error = Utf8(folder) + " has changed or missing files (" + p.file.path + "): restore them first; the archive "
              "is kept";
      return false;
    }
  }
  const std::string relative = "DATA/BUILD/TXR/" + Utf8(packed.dat.filename());
  std::error_code ec;
  if (!std::filesystem::is_regular_file(packed.dat, ec)) {
    error = Utf8(packed.dat) + " isn't there";
    return false;
  }
  const std::filesystem::path marker = folder / PathFromUtf8(kRemovedFile);
  if (!WriteText(marker,
                 "# Packed archive files removed after this folder was unpacked whole (docs/loose_layout.md).\n" +
                     relative + "\n",
                 error)) {
    return false;
  }
  if (!std::filesystem::remove(packed.dat, ec) || ec) {
    error = "can't remove " + Utf8(packed.dat) + (ec ? ": " + ec.message() : "");
    std::filesystem::remove(marker, ec);
    return false;
  }
  return true;
}

std::filesystem::path PatchFolder(const std::filesystem::path& patch_data, bool crs, bool* old) {
  std::error_code ec;
  const bool old_layout = std::filesystem::is_directory(patch_data / "BUILD" / "TXR", ec);
  if (old) {
    *old = old_layout;
  }
  return old_layout ? patch_data / "BUILD" / "TXR" / PathFromUtf8(Master(crs))
                    : patch_data / PathFromUtf8(Master(crs));
}

bool WriteStockHashes(const std::filesystem::path& assets, const std::filesystem::path& patch_data,
                      const std::filesystem::path& out, std::string& error) {
  std::string text =
      "# The leaderboards' baseline (docs/loose_layout.md): each gameplay archive id's expected XXH3-64,\n"
      "# the disc's and SBX's own fix (PATCH_DATA). Hashes only. id, hash, disc|fix\n";
  size_t lines = 0;
  for (const bool crs : {false, true}) {
    OpenArchive archive;
    if (!Open(assets, crs, archive, error)) {
      return false;
    }
    std::map<uint32_t, uint64_t> fixes;
    if (!patch_data.empty()) {
      const std::filesystem::path folder = PatchFolder(patch_data, crs);
      const overlay::FolderScan scan = overlay::ScanArchiveFolder(folder, Master(crs), Utf8(folder), crs);
      std::vector<uint8_t> bytes;
      for (const overlay::ArchiveFile& f : scan.files) {
        if (mods::GameplayArchiveId(f.id) && ReadAll(f.file, bytes)) {
          fixes[f.id] = Hash(bytes);
        }
      }
    }
    const uint32_t first = crs ? kFirstCrsId : 0;
    std::vector<uint8_t> bytes;
    for (uint32_t index = 0; index < archive.toc.size(); ++index) {
      const uint32_t id = first + index;
      if (!mods::GameplayArchiveId(id)) {
        continue;
      }
      const PackedEntry& e = archive.toc[index];
      if (e.start_sector != 0 && e.stored_size != 0) {
        if (!ReadEntry(archive.dat, e, bytes, error)) {
          error = "id " + std::to_string(id) + ": " + error;
          return false;
        }
        text += std::to_string(id) + "\t" + Hex64(Hash(bytes)) + "\tdisc\n";
        ++lines;
      }
      if (const auto fix = fixes.find(id); fix != fixes.end()) {
        text += std::to_string(id) + "\t" + Hex64(fix->second) + "\tfix\n";
        ++lines;
      }
    }
  }
  if (lines == 0) {
    error = "no gameplay files found";
    return false;
  }
  return WriteText(out, text, error);
}

bool ReadStockHashes(const std::filesystem::path& file, std::map<uint32_t, std::vector<uint64_t>>& out,
                     std::string& error) {
  out.clear();
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    return true;
  }
  std::string line;
  for (size_t number = 1; std::getline(in, line); ++number) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (line.empty() || line[0] == '#') {
      continue;
    }
    const std::vector<std::string> cells = Split(line, '\t');
    uint64_t id = 0, hash = 0;
    if (cells.size() < 2 || !ParseNumber(cells[0], id) || id >= kIdCount || !ParseNumber(cells[1], hash, 16)) {
      error = Utf8(file) + ": line " + std::to_string(number) + " doesn't read";
      out.clear();
      return false;
    }
    out[uint32_t(id)].push_back(hash);
  }
  return true;
}

}  // namespace launcher::loose
