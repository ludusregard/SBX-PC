// The launcher. With no arguments it opens its window (window.cpp); these
// commands do the same work from a command line, and the tests run them.
//
//   sbx --identify <disc image or folder>
//   sbx --install  <disc image or folder> [--game <folder>] [--no-unpack] [--keep-packed]
//                                                   then the main archive unpacked loose
//                                                   and its .DAT removed (loose_data.h)
//   sbx --verify   [--game <folder>]
//   sbx --repair   <disc image or folder> [--game <folder>]
//   sbx --dump-tables [--game <folder>]             the tables again, no disc needed
//   sbx --diff-tables <edited folder> --out <folder> [--game <folder>]
//                                                   a mod's table patches: what the
//                                                   edited dumps change (table_dump.h)
//   sbx --validate-mods [--game <folder>] [--mod-list <file>] [--all]
//                                                   the mod packages' checks: the engine's
//                                                   (launcher/mods.h), the new files' and
//                                                   text's ids, and files of the game's
//                                                   own; --all: every package enabled
//   sbx --uninstall <disc> [--from <disc image or folder>] [--game <folder>]
//   sbx --write-expected <file> [--game <folder>]   hashes only, for tests
//   sbx --expect   <file> [--game <folder>]
//   sbx --dump-image <disc image, folder or default.xex> --out <folder>
//                                                   for the tools: the loaded image
//                                                   (<id>.flat) and its image map in
//                                                   its own layout (<PREFIX>.image)
//   sbx --unpack-data [--courses] [--keep-packed] [--game <folder>]
//                                                   the game data as loose files in
//                                                   DATA/BUILD (and DATA/BUILD_CRS),
//                                                   loose_data.h; the unpacked archives'
//                                                   .DAT removed unless --keep-packed
//   sbx --restore-data [--game <folder>]            the changed loose files unpacked
//                                                   again (--repair the archives first;
//                                                   a removed .DAT: --repair puts it
//                                                   back, restores, removes it again)
//   sbx --write-stock-hashes <file> [--from <PATCH_DATA folder>] [--game <folder>]
//                                                   for a release: the gameplay files'
//                                                   expected hashes (STOCK_HASHES.tsv)
//
// The game folder defaults to SBX next to the launcher.

#include "launcher/game_data.h"
#include "launcher/games.h"
#include "launcher/identify.h"
#include "launcher/image_map.h"
#include "launcher/install.h"
#include "launcher/loose_data.h"
#include "launcher/manifests.h"
#include "launcher/mods.h"
#include "launcher/paths.h"
#include "launcher/table_dump.h"
#ifdef SBX_LAUNCHER_WINDOW
#include "launcher/window.h"
#endif
#include "launcher/xex_identity.h"
#include "launcher/xex_loader.h"
#include "launcher/xml.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;
using namespace launcher;

namespace {

fs::path ExecutableFolder(const fs::path& argv0) {
#ifdef _WIN32
  wchar_t path[MAX_PATH * 4];
  const DWORD length = GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
  if (length > 0 && length < std::size(path)) {
    return fs::path(path).parent_path();
  }
#else
  std::error_code ec;
  const fs::path self = fs::read_symlink("/proc/self/exe", ec);
  if (!ec) {
    return self.parent_path();
  }
#endif
  return fs::absolute(argv0).parent_path();
}

std::string Display(const fs::path& path) { return Utf8(path); }

void PrintProgress(std::string_view file, uint64_t done, uint64_t total) {
  static auto last = std::chrono::steady_clock::time_point{};
  const auto now = std::chrono::steady_clock::now();
  if (now - last < std::chrono::milliseconds(500) && done != total) {
    return;
  }
  last = now;
  std::printf("\r  %5.1f%%  %.*s%*s", total ? 100.0 * double(done) / double(total) : 100.0,
              int(std::min<size_t>(file.size(), 60)), file.data(),
              int(60 - std::min<size_t>(file.size(), 60)), "");
  std::fflush(stdout);
}

std::unique_ptr<Source> OpenAndIdentify(const fs::path& location, Identified& identified) {
  std::string error;
  auto source = OpenSource(location, error);
  if (!source) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return nullptr;
  }
  if (!Identify(*source, KnownBuilds(), identified, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return nullptr;
  }
  const XexIdentity& x = identified.executable;
  std::printf("%s (%s): title %08X, media %08X, version %u, region %08X%s\n",
              std::string(identified.build->name).c_str(), std::string(source->Kind()).c_str(),
              x.title_id, x.media_id, x.version, x.region,
              x.encrypted ? "" : ", executable not encrypted");
  return source;
}

int CmdIdentify(const fs::path& location) {
  Identified identified;
  return OpenAndIdentify(location, identified) ? 0 : 1;
}

// A file's first `limit` bytes (0: all of it).
std::vector<uint8_t> ReadFile(const fs::path& path, size_t limit) {
  std::ifstream in(path, std::ios::binary);
  std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (limit && data.size() > limit) {
    data.resize(limit);
  }
  return data;
}

// The tools' inputs (tools/xex_tables): a known build's executable loaded as the
// console did, written flat (base 0x82000000, every section) and as an image map
// in its own layout. Nothing from it goes into an install.
int CmdDumpImage(const fs::path& location, const fs::path& out) {
  std::string error;
  std::vector<uint8_t> file;
  if (fs::is_regular_file(location) && XexHeaderSize(ReadFile(location, 16)) != 0) {
    file = ReadFile(location, 0);
  } else {
    auto source = OpenSource(location, error);
    const SourceFile* xex = source ? source->Find("default.xex") : nullptr;
    if (!xex) {
      std::fprintf(stderr, "error: %s\n", source ? "no default.xex" : error.c_str());
      return 1;
    }
    file.resize(xex->size);
    if (!source->Read(*xex, 0, file)) {
      std::fprintf(stderr, "error: can't read default.xex\n");
      return 1;
    }
  }
  XexIdentity identity;
  const uint32_t header = XexHeaderSize(std::span(file).first(std::min<size_t>(file.size(), 16)));
  if (header == 0 || header > file.size() ||
      !ReadXexIdentity(std::span(file).first(header), identity, error)) {
    std::fprintf(stderr, "error: not an executable (%s)\n", error.c_str());
    return 1;
  }
  std::string digest;
  for (uint8_t b : identity.image_digest) {
    char hex[3];
    std::snprintf(hex, sizeof(hex), "%02x", b);
    digest += hex;
  }
  const auto builds = KnownBuilds();
  const auto build =
      std::find_if(builds.begin(), builds.end(), [&](const KnownBuild& b) { return b.image_digest == digest; });
  XexImage image;
  ImageMap map;
  if (build == builds.end()) {
    std::fprintf(stderr, "error: not a known build (image digest %s)\n", digest.c_str());
    return 1;
  }
  if (!LoadXexImage(file, image, error) || !ImageMapFromSbx(file, image, build->image_digest, map, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  fs::create_directories(out);
  const fs::path flat = out / (std::string(build->id) + ".flat");
  const fs::path own = out / (std::string(build->prefix) + ".image");
  const std::vector<uint8_t> map_bytes = WriteImageMap(map);
  if (!xml::WriteFile(flat, std::string(image.data.begin(), image.data.end()), error) ||
      !xml::WriteFile(own, std::string(map_bytes.begin(), map_bytes.end()), error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  std::printf("%s: %s, %s\n", std::string(build->name).c_str(), Display(flat).c_str(), Display(own).c_str());
  return 0;
}

int CmdInstall(const fs::path& location, const fs::path& game, const std::set<std::string>& only) {
  Identified identified;
  auto source = OpenAndIdentify(location, identified);
  if (!source) {
    return 1;
  }
  std::string schema_error;
  if (!LoadTableSchema(game, schema_error)) {
    std::fprintf(stderr, "error: %s\n", schema_error.c_str());
    return 1;
  }
  InstallOptions options;
  options.only = only;
  Progress progress;
  progress.update = PrintProgress;
  std::string error;
  const bool ok = Install(*source, identified, game, KnownBuilds(), options, progress, error);
  std::printf("\n");
  if (!ok) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  std::printf("Installed %s into %s\n", std::string(identified.build->name).c_str(),
              Display(game).c_str());
  return 0;
}

int CmdUnpackData(const fs::path& game, bool courses, bool keep_packed);

// An install, then (unless --no-unpack) the main archive unpacked loose, as
// the window's install does. Only SBX's archives unpack: another disc's
// install skips it with a line.
int CmdInstallAndUnpack(const fs::path& location, const fs::path& game, bool unpack, bool keep_packed) {
  const int installed = CmdInstall(location, game, {});
  if (installed != 0 || !unpack) {
    return installed;
  }
  loose::Packed packed;
  std::string error;
  std::error_code ec;
  if (!fs::is_regular_file(game / PathFromUtf8(loose::kLayoutFile), ec) ||
      !loose::FindPacked(game / "ASSETS", false, packed, error)) {
    std::printf("Not unpacked (%s).\n", error.empty() ? "no LOOSE_LAYOUT.tsv beside the game" : error.c_str());
    return 0;
  }
  return CmdUnpackData(game, false, keep_packed);
}

// The unpacked files' check (loose_data.h); `problems` gets what changed.
bool VerifyLoose(const fs::path& game, std::vector<loose::Problem>& problems) {
  Progress progress;
  progress.update = PrintProgress;
  std::string error;
  const bool ok = loose::Verify(game / "ASSETS", progress, problems, error);
  if (!ok) {
    std::fprintf(stderr, "\nerror: %s\n", error.c_str());
    return false;
  }
  for (const loose::Problem& p : problems) {
    std::printf("  %s: DATA/%s/%s\n",
                p.kind == loose::Problem::kMissing ? "missing" : p.kind == loose::Problem::kSize ? "size" : "changed",
                p.crs ? "BUILD_CRS" : "BUILD", p.file.path.c_str());
  }
  if (!problems.empty()) {
    std::printf("%zu unpacked files changed: sbx --restore-data unpacks them again.\n", problems.size());
  }
  return true;
}

int CmdVerify(const fs::path& game, std::vector<Problem>* out = nullptr) {
  Progress progress;
  progress.update = PrintProgress;
  std::vector<Problem> problems;
  std::string error;
  const bool ok = Verify(game, "ASSETS", progress, problems, error);
  std::printf("\n");
  if (!ok) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  std::vector<loose::Problem> loose_problems;
  if (!out && !VerifyLoose(game, loose_problems)) {
    return 1;
  }
  for (const Problem& p : problems) {
    std::printf("  %s: %s\n", std::string(ProblemText(p.kind)).c_str(), p.file.path.c_str());
  }
  if (problems.empty()) {
    std::printf("All files check out.\n");
  } else {
    std::printf("%zu files need repair.\n", problems.size());
  }
  // Tables TABLES.xml names that the install doesn't have yet.
  const std::vector<std::string> undumped = UndumpedTables(game);
  for (const std::string& path : undumped) {
    std::printf("  not dumped: %s\n", path.c_str());
  }
  if (!undumped.empty()) {
    std::printf("%zu tables not dumped yet: run sbx --dump-tables.\n", undumped.size());
  }
  const bool clean = problems.empty() && undumped.empty() && loose_problems.empty();
  if (out) {
    *out = std::move(problems);
    return 0;  // the caller decides
  }
  return clean ? 0 : 1;
}

int CmdDumpTables(const fs::path& game) {
  TableRedump result;
  std::string error;
  if (!RedumpTables(game, "ASSETS", false, result, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  for (const std::string& path : result.kept) {
    std::printf("  kept (edited): %s\n", path.c_str());
  }
  std::printf("Dumped %zu tables into %s\n", result.written.size(),
              Display(game / "ASSETS" / "TABLES").c_str());
  return 0;
}

// The patches a mod ships (<package>/TABLES): each edited table file compared
// with the install's stock dump.
int CmdDiffTables(const fs::path& edited, const fs::path& out, const fs::path& game) {
  TableDiffResult result;
  std::string error;
  if (!DiffTables(game, "ASSETS", edited, out, result, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  for (const std::string& name : result.skipped) {
    std::printf("  skipped (not a table): %s\n", name.c_str());
  }
  for (const std::string& name : result.written) {
    std::printf("  patch: %s.xml\n", name.c_str());
  }
  std::printf("%zu tables changed, %zu unchanged; patches in %s\n", result.written.size(), result.unchanged.size(),
              Display(out).c_str());
  return 0;
}

// The packages as the engine would load them (the mod list, or every one with
// --all), their new files and text with the ids they get, then each package's
// files checked against the game's own. 1 when a package has an error.
int CmdValidateMods(const fs::path& folder, const std::optional<fs::path>& list_file, bool all) {
  GameFolder game;
  game.folder = folder;
  std::string error;
  if (!ReadGameManifest(folder / "game.xml", game.game, error)) {
    game.game = DefaultGameManifest();
  }
  ReadInstallManifest(folder / "install.xml", game.install, error);
  mods::Paths paths = ModPaths(game);
  if (list_file) {
    paths.list_file = *list_file;
  }
  std::vector<mods::ListEntry> list;
  if (!mods::ReadModList(paths.list_file, list, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  std::vector<mods::Package> found = mods::FindPackages(paths.addon_data);
  if (all) {
    for (const mods::Package& p : found) {
      if (std::none_of(list.begin(), list.end(), [&](const mods::ListEntry& e) { return e.id == p.manifest.id; })) {
        list.push_back({p.manifest.id, true});
      }
    }
    for (mods::ListEntry& e : list) {
      e.enabled = true;
    }
  }
  std::vector<TableSchema> schema;
  mods::TableContext tables;
  if (ReadTableSchema(paths.schema_file, schema, error)) {
    tables.schema = &schema;
    tables.tables_folder = paths.tables_folder;
  } else {
    std::printf("No TABLES.xml in %s: packages with table patches can't load.\n", Display(folder).c_str());
  }
  const mods::ModSet set = mods::Resolve(std::move(found), list, tables);
  std::printf("%zu packages in %s; %s: %zu load\n", set.packages.size(), Display(paths.addon_data).c_str(),
              all ? "every one enabled" : ("mod list " + Display(paths.list_file)).c_str(), set.order.size());
  for (const std::string& line : mods::Report(set)) {
    std::printf("  %s\n", line.c_str());
  }
  const mods::NewContent content = mods::AssignNewContent(set);
  for (size_t index : set.order) {
    for (const std::string& line : mods::NewContentLines(set, content, index)) {
      std::printf("  %s: %s\n", set.packages[index].manifest.id.c_str(), line.c_str());
    }
  }
  const std::vector<uint32_t> language_ids = mods::LanguageIds(paths.addon_data);
  size_t errors = 0, warnings = 0;
  for (const mods::Package& p : set.packages) {
    errors += p.errors.size();
    for (const std::string& line : mods::CheckContents(p, game.Installed() ? &game.install : nullptr, language_ids,
                                                       tables.schema)) {
      std::printf("  warning: %s: %s\n", p.manifest.id.c_str(), line.c_str());
      ++warnings;
    }
  }
  std::printf("%zu errors, %zu warnings, %zu conflicts.%s\n", errors, warnings, set.conflicts.size(),
              all ? "" : " A disabled package's Requires and Conflicts are checked when it's enabled (--all).");
  return errors ? 1 : 0;
}

int CmdRestoreData(const fs::path& game);

// The archives removed after an unpack (loose_data.h) whose folder has
// changed files: their content paths, for a repair to put them back first.
std::set<std::string> RemovedArchivesToPutBack(const fs::path& game, std::vector<bool>& folders) {
  std::set<std::string> out;
  folders.assign(2, false);
  std::vector<loose::Problem> problems;
  Progress quiet;
  std::string error;
  if (!loose::Verify(game / "ASSETS", quiet, problems, error)) {
    return out;
  }
  for (const loose::Problem& p : problems) {
    const fs::path dat = loose::RemovedDat(game / "ASSETS", p.crs);
    std::error_code ec;
    if (!dat.empty() && !fs::is_regular_file(dat, ec)) {
      for (const std::string& path : loose::RemovedPacked(game / "ASSETS", p.crs)) {
        out.insert(path);
      }
      folders[p.crs ? 1 : 0] = true;
    }
  }
  return out;
}

int CmdRepair(const fs::path& location, const fs::path& game, bool keep_packed) {
  // Tables a newer schema names are made from the installed image: no disc needed.
  if (!UndumpedTables(game).empty() && CmdDumpTables(game) != 0) {
    return 1;
  }
  std::vector<Problem> problems;
  if (CmdVerify(game, &problems) != 0) {
    return 1;
  }
  // A removed archive whose loose folder changed comes back from the disc for
  // the restore, and goes again after it unless --keep-packed.
  std::vector<bool> removed_folders;
  const std::set<std::string> put_back = RemovedArchivesToPutBack(game, removed_folders);
  if (!put_back.empty()) {
    if (CmdInstall(location, game, put_back) != 0 || CmdRestoreData(game) != 0) {
      return 1;
    }
    int result = 0;
    for (const bool crs : {false, true}) {
      if (!removed_folders[crs ? 1 : 0]) {
        continue;
      }
      if (keep_packed) {
        std::error_code ec;
        fs::remove(loose::LooseFolder(game / "ASSETS", crs) / PathFromUtf8(loose::kRemovedFile), ec);
        continue;
      }
      std::string error;
      Progress progress;
      progress.update = PrintProgress;
      if (!loose::RemovePacked(game / "ASSETS", crs, progress, error)) {
        std::fprintf(stderr, "\nerror: %s\n", error.c_str());
        result = 1;
      }
    }
    std::printf("\n");
    if (result != 0 || problems.empty()) {
      return result;
    }
  }
  if (problems.empty()) {
    return CmdRestoreData(game);  // the unpacked files, from the archives that check out
  }
  Identified identified;
  auto source = OpenAndIdentify(location, identified);
  if (!source) {
    return 1;
  }
  std::set<std::string> only;
  for (const Problem& p : problems) {
    if (p.file.source == identified.build->id) {
      only.insert(p.file.path);
    }
  }
  if (only.size() != problems.size()) {
    std::printf("%zu files came from another disc; repair those from it.\n",
                problems.size() - only.size());
  }
  if (only.empty()) {
    return 1;
  }
  const int installed = CmdInstall(location, game, only);
  return installed != 0 ? installed : CmdRestoreData(game);
}

// `from`: the disc that supplies the shared files next, when `disc` supplies them now.
int CmdUninstall(const std::string& disc, const std::optional<fs::path>& from, const fs::path& game) {
  std::string id = disc;
  for (char& c : id) {
    c = char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
  }
  Replacement replacement;
  std::unique_ptr<Source> source;
  std::string error;
  if (from) {
    source = OpenAndIdentify(*from, replacement.identified);
    if (!source) {
      return 1;
    }
    if (!LoadTableSchema(game, error)) {
      std::fprintf(stderr, "error: %s\n", error.c_str());
      return 1;
    }
    replacement.source = source.get();
  }
  Progress progress;
  progress.update = PrintProgress;
  const bool ok = Uninstall(game, id, KnownBuilds(), "ASSETS", from ? &replacement : nullptr, progress, error);
  std::printf("\n");
  if (!ok) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    if (!from && error.find("needs the") != std::string::npos) {
      std::fprintf(stderr, "  sbx --uninstall %s --from <disc image or folder>\n", id.c_str());
    }
    return 1;
  }
  std::printf("Uninstalled %s from %s\n", DiscLabel(id).c_str(), Display(game).c_str());
  return 0;
}

// Path, size and hash of every installed file: what a test install must match.
int CmdWriteExpected(const fs::path& file, const fs::path& game) {
  InstallManifest manifest;
  std::string error;
  if (!ReadInstallManifest(game / "install.xml", manifest, error) || manifest.files.empty()) {
    std::fprintf(stderr, "error: %s\n", error.empty() ? "nothing installed" : error.c_str());
    return 1;
  }
  manifest.sources.clear();  // the files only
  if (!xml::WriteFile(file, WriteInstallManifest(manifest), error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  std::printf("Wrote %zu files' hashes to %s\n", manifest.files.size(), Display(file).c_str());
  return 0;
}

int CmdExpect(const fs::path& file, const fs::path& game) {
  InstallManifest expected, actual;
  std::string error;
  if (!ReadInstallManifest(file, expected, error) || expected.files.empty() ||
      !ReadInstallManifest(game / "install.xml", actual, error)) {
    std::fprintf(stderr, "error: %s\n", error.empty() ? "no expected files" : error.c_str());
    return 1;
  }
  int failures = 0;
  std::map<std::string, const InstalledFile*> have;
  for (const InstalledFile& f : actual.files) {
    have[f.path] = &f;
  }
  for (const InstalledFile& want : expected.files) {
    const auto it = have.find(want.path);
    if (it == have.end()) {
      std::printf("  not installed: %s\n", want.path.c_str());
      ++failures;
      continue;
    }
    if (it->second->size != want.size || it->second->hash != want.hash ||
        it->second->source != want.source) {
      std::printf("  differs: %s\n", want.path.c_str());
      ++failures;
    }
    have.erase(it);
  }
  for (const auto& [path, f] : have) {
    std::printf("  not expected: %s\n", path.c_str());
    ++failures;
  }
  std::vector<Problem> problems;
  if (CmdVerify(game, &problems) != 0 || !problems.empty()) {
    ++failures;
  }
  if (failures) {
    std::printf("FAILED: %d differences from %s\n", failures, Display(file).c_str());
    return 1;
  }
  std::printf("Install matches %s\n", Display(file).c_str());
  return 0;
}

// The unpacked archives' .DAT removed (loose_data.h, RemovePacked).
int RemovePackedArchives(const fs::path& game, bool courses) {
  Progress progress;
  progress.update = PrintProgress;
  int result = 0;
  for (const bool crs : {false, true}) {
    if (crs && !courses) {
      continue;
    }
    std::string error;
    const bool ok = loose::RemovePacked(game / "ASSETS", crs, progress, error);
    std::printf("\n");
    if (!ok) {
      std::fprintf(stderr, "error: %s\n", error.c_str());
      result = 1;
      continue;
    }
    std::printf("Removed the packed %s archive: DATA/%s has it all (--keep-packed keeps it).\n",
                crs ? "course" : "main", crs ? "BUILD_CRS" : "BUILD");
  }
  return result;
}

int CmdUnpackData(const fs::path& game, bool courses, bool keep_packed) {
  std::vector<loose::LayoutEntry> layout;
  std::string error;
  if (!loose::ReadLayout(game / PathFromUtf8(loose::kLayoutFile), layout, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  Progress progress;
  progress.update = PrintProgress;
  loose::Report report;
  const bool ok = loose::Unpack(game / "ASSETS", layout, {courses}, progress, report, error);
  std::printf("\n");
  if (!ok) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  std::printf("Unpacked %zu files (%llu MB) into DATA/BUILD%s; %zu ids have no data.\n", report.files,
              static_cast<unsigned long long>(report.bytes >> 20), courses ? " and DATA/BUILD_CRS" : "", report.empty);
  if (keep_packed) {
    for (const bool crs : {false, true}) {
      std::error_code ec;  // an archive that's back is no longer removed
      const fs::path dat = loose::RemovedDat(game / "ASSETS", crs);
      if (!dat.empty() && fs::is_regular_file(dat, ec)) {
        fs::remove(loose::LooseFolder(game / "ASSETS", crs) / PathFromUtf8(loose::kRemovedFile), ec);
      }
    }
    return 0;
  }
  return RemovePackedArchives(game, courses);
}

int CmdRestoreData(const fs::path& game) {
  std::vector<loose::Problem> problems;
  if (!VerifyLoose(game, problems)) {
    return 1;
  }
  if (problems.empty()) {
    std::printf("\nThe unpacked files check out.\n");
    return 0;
  }
  Progress progress;
  progress.update = PrintProgress;
  std::string error;
  const bool ok = loose::Restore(game / "ASSETS", problems, progress, error);
  std::printf("\n");
  if (!ok) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  std::printf("Unpacked %zu files again.\n", problems.size());
  return 0;
}

int CmdWriteStockHashes(const fs::path& file, const std::optional<fs::path>& patch_data, const fs::path& game) {
  std::string error;
  if (!loose::WriteStockHashes(game / "ASSETS", patch_data ? *patch_data : game / "PATCH_DATA", file, error)) {
    std::fprintf(stderr, "error: %s\n", error.c_str());
    return 1;
  }
  std::printf("Wrote %s\n", Display(file).c_str());
  return 0;
}

int Usage() {
  std::fprintf(stderr,
               "usage:\n"
               "  sbx --identify <disc image or folder>\n"
               "  sbx --install <disc image or folder> [--game <folder>] [--no-unpack] [--keep-packed]\n"
               "  sbx --verify [--game <folder>]\n"
               "  sbx --repair <disc image or folder> [--game <folder>] [--keep-packed]\n"
               "  sbx --dump-tables [--game <folder>]\n"
               "  sbx --diff-tables <edited folder> --out <folder> [--game <folder>]\n"
               "  sbx --validate-mods [--game <folder>] [--mod-list <file>] [--all]\n"
               "  sbx --uninstall <disc: sbx or itc> [--from <disc image or folder>] [--game <folder>]\n"
               "  sbx --write-expected <file> [--game <folder>]\n"
               "  sbx --expect <file> [--game <folder>]\n"
               "  sbx --dump-image <disc image, folder or default.xex> --out <folder>\n"
               "  sbx --unpack-data [--courses] [--keep-packed] [--game <folder>]\n"
               "  sbx --restore-data [--game <folder>]\n"
               "  sbx --write-stock-hashes <file> [--from <PATCH_DATA folder>] [--game <folder>]\n");
  return 2;
}

int Run(const std::vector<fs::path>& args) {
#ifdef SBX_LAUNCHER_WINDOW
  if (args.size() <= 1) {
    return RunWindow(ExecutableFolder(args.empty() ? fs::path() : args[0]));
  }
#endif
  std::string command;
  std::optional<fs::path> operand, from, out, mod_list;
  bool all = false, courses = false, unpack = true, keep_packed = false;
  fs::path game = ExecutableFolder(args.empty() ? fs::path() : args[0]) / "SBX";
  for (size_t i = 1; i < args.size(); ++i) {
    const std::string arg = Utf8(args[i]);
    if (arg == "--game" && i + 1 < args.size()) {
      game = args[++i];
    } else if (arg == "--from" && i + 1 < args.size()) {
      from = args[++i];
    } else if (arg == "--out" && i + 1 < args.size()) {
      out = args[++i];
    } else if (arg == "--mod-list" && i + 1 < args.size()) {
      mod_list = args[++i];
    } else if (arg == "--all") {
      all = true;
    } else if (arg == "--courses") {
      courses = true;
    } else if (arg == "--no-unpack") {
      unpack = false;
    } else if (arg == "--keep-packed") {
      keep_packed = true;
    } else if (arg.starts_with("--") && command.empty()) {
      command = arg;
      if (command != "--verify" && command != "--dump-tables" && command != "--validate-mods" &&
          command != "--unpack-data" && command != "--restore-data") {
        if (i + 1 >= args.size()) {
          return Usage();
        }
        operand = args[++i];
      }
    } else {
      return Usage();
    }
  }
  if (command == "--identify") return CmdIdentify(*operand);
  if (command == "--install") return CmdInstallAndUnpack(*operand, game, unpack, keep_packed);
  if (command == "--verify") return CmdVerify(game);
  if (command == "--repair") return CmdRepair(*operand, game, keep_packed);
  if (command == "--dump-tables") return CmdDumpTables(game);
  if (command == "--validate-mods") return CmdValidateMods(game, mod_list, all);
  if (command == "--uninstall") return CmdUninstall(Utf8(*operand), from, game);
  if (command == "--write-expected") return CmdWriteExpected(*operand, game);
  if (command == "--expect") return CmdExpect(*operand, game);
  if (command == "--dump-image" && out) return CmdDumpImage(*operand, *out);
  if (command == "--diff-tables" && out) return CmdDiffTables(*operand, *out, game);
  if (command == "--unpack-data") return CmdUnpackData(game, courses, keep_packed);
  if (command == "--restore-data") return CmdRestoreData(game);
  if (command == "--write-stock-hashes") return CmdWriteStockHashes(*operand, from, game);
  return Usage();
}

}  // namespace

#ifdef _WIN32
// A window program (no console of its own); the command line writes to the
// console it was started from.
int wmain(int argc, wchar_t** argv) {
  if (argc > 1 && AttachConsole(ATTACH_PARENT_PROCESS)) {
    std::freopen("CONOUT$", "w", stdout);
    std::freopen("CONOUT$", "w", stderr);
  }
  SetConsoleOutputCP(CP_UTF8);
  std::vector<fs::path> args(argv, argv + argc);
  return Run(args);
}
#else
int main(int argc, char** argv) {
  std::vector<fs::path> args(argv, argv + argc);
  return Run(args);
}
#endif
