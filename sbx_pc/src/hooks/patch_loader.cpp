// Patch loader: serves archive ids from loose files in PATCH_DATA and the
// chosen language's ADDON_DATA folders instead of the .DAT archives. After
// Archive::Init (sub_8209E348), each override's TOC entry is set to start
// sector 0 with the file's size, so Archive::FindLooseFile (sub_8209D9F8)
// returns its path. Only existing ids can be replaced. See docs/game_data.md.

#include "hooks/patch_loader.h"
#include "base/launch.h"
#include "base/log.h"
#include "base/settings.h"
#include "base/system_language.h"
#include "base/text.h"
#include "hooks/kd3_test.h"
#include "hooks/native_calls.h"

#include "game/archive.h"
#include "guest.h"
#include "hooks/texture_library.h"
#include "hooks/toc_xml.h"
#include "game/units.h"


#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

SBX_SETTING_BOOL(enable_mods_patches, true, "Game", "Patches",
                 "PATCH_DATA and ADDON_DATA mods, languages, fonts and texture redraws.",
                 sbx::kRestart);
SBX_SETTING_BOOL(log_patch_loads, false, "Logging", "Mods", "Patched and language files loaded.");
SBX_SETTING_STRING(language, "", "Game", "Language",
                   "Language code from ADDON_DATA/ADDON.xml. Empty: the system's (JP on a Japanese "
                   "system, else EN if present, else JP). One for every profile.", sbx::kRestart);
// The SDF fonts need the native font shader.
SBX_SETTING_DECLARE(bool, native_shaders);

namespace {

constexpr uint32_t kBuildCount = 23009;    // BUILD ids are 0-23008.
constexpr uint32_t kBuildCrsCount = 1359;  // BUILD_CRS ids are 23009-24367.
constexpr uint32_t kBuildTocPointer = 0x82694E00;
constexpr uint32_t kBuildCrsTocPointer = 0x82694E08;

struct Override {
  uint32_t id;
  uint32_t size;
  std::string path;  // Relative to game:\, as the loose-file table's.
  uint32_t guest_path = 0;
};

// A loose file found in a folder: its id, size and game:\ path.
struct Found {
  uint32_t id;
  uint32_t size;
  std::string path;
};

std::filesystem::path g_game_data_root;
// Archive id -> override. Filled once in Archive::Init, read-only after.
std::unordered_map<uint32_t, Override> g_overrides;

// For the F4 menu.
std::mutex g_languages_mutex;
std::vector<patch_loader::Language> g_languages;
std::string g_active_language;

using base::Upper;

// The file's name if it's printable ASCII (the guest path is a C string).
std::optional<std::string> AsciiName(const std::filesystem::path& file) {
  std::string name;
  const std::filesystem::path filename = file.filename();  // kept: native() refers into it
  for (auto c : filename.native()) {
    if (c < 0x20 || c > 0x7E) {
      return std::nullopt;
    }
    name.push_back(char(c));
  }
  return name;
}

// The archive id a file name gives, or nullopt. crs: a BUILD_CRS folder,
// where the id within that archive is also taken. any: a flat folder (the
// languages'), where 0-23008 are BUILD ids and 23009-24367 BUILD_CRS ids.
std::optional<uint32_t> ParseId(const std::string& name, bool crs, bool any = false) {
  std::string stem = name.substr(0, name.find('.'));
  uint32_t n = 0;
  auto [end, ec] = std::from_chars(stem.data(), stem.data() + stem.size(), n);
  if (stem.empty() || ec != std::errc() || end != stem.data() + stem.size()) {
    return std::nullopt;
  }
  if (any) {
    return n < kBuildCount + kBuildCrsCount ? std::optional(n) : std::nullopt;
  }
  if (!crs) {
    return n < kBuildCount ? std::optional(n) : std::nullopt;
  }
  if (n < kBuildCrsCount) {
    return kBuildCount + n;
  }
  if (n >= kBuildCount && n < kBuildCount + kBuildCrsCount) {
    return n;
  }
  return std::nullopt;
}

// The regular files in `dir`, sorted; empty if it isn't a folder.
std::vector<std::filesystem::path> FilesIn(const std::filesystem::path& dir) {
  std::vector<std::filesystem::path> files;
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec)) {
    return files;
  }
  std::filesystem::directory_iterator it(dir, ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    if (it->is_regular_file(ec)) {
      files.push_back(it->path());
    }
  }
  std::sort(files.begin(), files.end());
  return files;
}

// `guest_dir`: the game:\ folder, backslashes, no trailing one.
std::vector<Found> ScanFolder(const std::filesystem::path& dir, const std::string& guest_dir,
                              const std::string& label, bool crs, bool any) {
  std::vector<Found> found;
  for (const auto& file : FilesIn(dir)) {
    auto name = AsciiName(file);
    if (!name) {
      SBX_LOG_WARN("patch_loader: skipped a file in {}: not an ASCII name", label);
      continue;
    }
    if (Upper(file.extension().string()) == ".XML" || Upper(file.extension().string()) == ".DDS") {
      continue;  // TOCs and redraws, not archive files
    }
    auto id = ParseId(*name, crs, any);
    if (!id) {
      SBX_LOG_WARN("patch_loader: skipped {}/{}: not an archive id", label, *name);
      continue;
    }
    std::error_code ec;
    uint64_t size = std::filesystem::file_size(file, ec);
    if (ec || size > UINT32_MAX) {
      SBX_LOG_WARN("patch_loader: skipped {}/{}: can't read its size", label, *name);
      continue;
    }
    auto same = std::find_if(found.begin(), found.end(),
                             [&](const Found& f) { return f.id == *id; });
    if (same != found.end()) {
      SBX_LOG_WARN("patch_loader: skipped {}/{}: id {} is already given by {}", label, *name, *id,
                   same->path);
      continue;
    }
    found.push_back({*id, uint32_t(size), guest_dir + "\\" + *name});
  }
  return found;
}

// `relative` uses backslashes, as the guest path takes it.
struct TreeFile {
  std::filesystem::path file;
  std::string relative;
};

std::string Shown(std::string path) {
  std::replace(path.begin(), path.end(), '\\', '/');
  return path;
}

// Recursive, sorted by path. Skips dot names, non-ASCII names, and a top-level
// MOVIE folder (a language's cutscenes, read by src/movies/movie.cpp by name).
std::vector<TreeFile> FilesUnder(const std::filesystem::path& dir, const std::string& label) {
  std::vector<TreeFile> files;
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec)) {
    return files;
  }
  std::filesystem::recursive_directory_iterator it(dir, ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    auto name = AsciiName(it->path());
    bool dot = name && !name->empty() && (*name)[0] == '.';
    if (it->is_directory(ec)) {
      if (!name || dot || (it.depth() == 0 && Upper(*name) == "MOVIE")) {
        if (!name) {
          SBX_LOG_WARN("patch_loader: skipped a folder in {}: not an ASCII name", label);
        }
        it.disable_recursion_pending();
      }
      continue;
    }
    if (dot || !it->is_regular_file(ec)) {
      continue;
    }
    if (!name) {
      SBX_LOG_WARN("patch_loader: skipped a file in {}: not an ASCII name", label);
      continue;
    }
    std::string relative;
    for (const auto& part : it->path().lexically_relative(dir)) {
      if (!relative.empty()) {
        relative += '\\';
      }
      relative += *AsciiName(part);
    }
    files.push_back({it->path(), relative});
  }
  std::sort(files.begin(), files.end(), [](const TreeFile& a, const TreeFile& b) {
    return Upper(a.relative) < Upper(b.relative);
  });
  return files;
}

struct TocEntry {
  uint32_t id;
  std::string relative;
};

// nullopt if the path leaves the folder or isn't printable ASCII.
std::optional<std::string> TocPath(const std::string& path) {
  std::string relative, part;
  auto flush = [&]() -> bool {
    if (part == "..") {
      return false;
    }
    if (!part.empty() && part != ".") {
      relative += (relative.empty() ? "" : "\\") + part;
    }
    part.clear();
    return true;
  };
  if (path.empty() || path[0] == '/' || path[0] == '\\') {
    return std::nullopt;
  }
  for (char c : path) {
    if (c < 0x20 || c > 0x7E || c == ':') {
      return std::nullopt;
    }
    if (c == '/' || c == '\\') {
      if (!flush()) {
        return std::nullopt;
      }
    } else {
      part.push_back(c);
    }
  }
  if (!flush() || relative.empty()) {
    return std::nullopt;
  }
  return relative;
}

// The <File> lines of `<folder>.xml` and the TOCs it names, with paths made
// relative to `dir`. `tocs` gets the TOC files read, for the texture library.
std::vector<TocEntry> ReadToc(const std::filesystem::path& dir, const std::string& folder,
                              const std::string& label, bool crs,
                              std::vector<std::filesystem::path>& tocs) {
  std::vector<TocEntry> entries;
  const std::filesystem::path master = toc_xml::FileIn(dir, folder + ".xml");
  if (master.empty()) {
    if (!toc_xml::FileIn(dir, "TOC.xml").empty()) {
      SBX_LOG_WARN("patch_loader: {}/TOC.xml isn't read any more: its lines go in {}.xml", label,
                   folder);
    }
    return entries;
  }
  tocs = toc_xml::Tree(dir, master, label);
  for (const std::filesystem::path& toc : tocs) {
    const std::string shown = label + "/" + toc.lexically_relative(dir).generic_string();
    const std::string text = toc_xml::Read(toc);
    if (text.find("<TOC") == std::string::npos) {
      SBX_LOG_WARN("patch_loader: {} has no <TOC> element; ignored", shown);
      continue;
    }
    std::string prefix;
    for (const auto& part : toc.parent_path().lexically_relative(dir)) {
      if (part != ".") {
        prefix += part.string() + "\\";
      }
    }
    for (const toc_xml::Element& e : toc_xml::Elements(text, "File")) {
      const std::string id_text = toc_xml::Attribute(e.head, "Id");
      const std::string path_text = toc_xml::Attribute(e.head, "Path");
      auto id = ParseId(id_text, crs);
      auto relative = TocPath(path_text);
      if (!id || !relative) {
        SBX_LOG_WARN("patch_loader: {}: skipped <File Id=\"{}\" Path=\"{}\">: {}", shown, id_text,
                     path_text, !id ? "not an archive id" : "not a path in the folder");
        continue;
      }
      entries.push_back({*id, prefix + *relative});
    }
  }
  return entries;
}

// TOC-listed files first, then files named by id. The first file for an id wins.
std::vector<Found> ScanPatchFolder(const std::filesystem::path& dir, const std::string& guest_dir,
                                   const std::string& folder, const std::string& label, bool crs,
                                   std::vector<std::filesystem::path>& tocs) {
  std::vector<Found> found;
  std::set<std::string> listed;  // the TOCs' paths, upper case
  auto add = [&](uint32_t id, const std::filesystem::path& file, const std::string& relative) {
    std::error_code ec;
    uint64_t size = std::filesystem::file_size(file, ec);
    if (ec || size > UINT32_MAX) {
      SBX_LOG_WARN("patch_loader: skipped {}/{}: can't read its size", label, Shown(relative));
      return;
    }
    auto same =
        std::find_if(found.begin(), found.end(), [&](const Found& f) { return f.id == id; });
    if (same != found.end()) {
      SBX_LOG_WARN("patch_loader: skipped {}/{}: id {} is already given by {}", label,
                   Shown(relative), id, same->path);
      return;
    }
    found.push_back({id, uint32_t(size), guest_dir + "\\" + relative});
  };

  const std::vector<TocEntry> toc = ReadToc(dir, folder, label, crs, tocs);
  for (const TocEntry& entry : toc) {
    std::filesystem::path file = dir;
    for (size_t at = 0; at <= entry.relative.size();) {
      size_t cut = std::min(entry.relative.find('\\', at), entry.relative.size());
      file /= entry.relative.substr(at, cut - at);
      at = cut + 1;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
      SBX_LOG_WARN("patch_loader: {}'s TOCs: id {}: {} not found", label, entry.id,
                   Shown(entry.relative));
      continue;
    }
    listed.insert(Upper(entry.relative));
    add(entry.id, file, entry.relative);
  }

  size_t named = 0;
  for (const TreeFile& f : FilesUnder(dir, label)) {
    const std::string upper = Upper(f.relative);
    const std::string extension = Upper(f.file.extension().string());
    if (listed.count(upper) || extension == ".XML" || extension == ".DDS") {
      continue;
    }
    auto id = ParseId(*AsciiName(f.file), crs);
    if (!id) {
      SBX_LOG_WARN("patch_loader: skipped {}/{}: not an archive id, and not in a TOC", label,
                   Shown(f.relative));
      continue;
    }
    size_t before = found.size();
    add(*id, f.file, f.relative);
    named += found.size() - before;
  }
  if (!found.empty()) {
    SBX_LOG_INFO("patch_loader: {}: {} files ({} by their TOCs, {} by their names)", label,
                 found.size(), found.size() - named, named);
  }
  return found;
}

void ScanPatchData(std::vector<Found>& found, bool crs, texture_library::Source& source) {
  const std::string folder = crs ? "BUILD_CRS" : "BUILD";
  auto dir = sbx::launch::LayerParent(g_game_data_root, "PATCH_DATA") / "PATCH_DATA" / "BUILD" / "TXR" / folder;
  source.root = dir;
  source.label = "PATCH_DATA/BUILD/TXR/" + folder;
  for (Found& f : ScanPatchFolder(dir, "PATCH_DATA\\BUILD\\TXR\\" + folder, folder, source.label,
                                  crs, source.tocs)) {
    found.push_back(std::move(f));
  }
}

// What ADDON_DATA/ADDON.xml declares. Filled at Archive::Init.
struct AddonFolder {
  std::filesystem::path dir;  // on disk; empty: none
  std::string guest_dir;      // under game:\ (backslashes)
  std::string label;          // for the log
  std::vector<std::filesystem::path> tocs;
};
struct AddonLanguage {
  patch_loader::Language info;
  AddonFolder folder;
};
struct AddonFont {
  std::string script;  // upper case
  AddonFolder folder;
};
std::vector<AddonLanguage> g_addon_languages;
std::vector<AddonFont> g_addon_fonts;

// Reads ADDON_DATA/ADDON.xml (format in docs/game_data.md). Only what it
// names is read. False without an ADDON.xml.
std::filesystem::path AddonRoot() {
  return toc_xml::Resolve(sbx::launch::LayerParent(g_game_data_root, "ADDON_DATA"), "ADDON_DATA");
}

bool ReadAddon(std::vector<AddonLanguage>& languages, std::vector<AddonFont>& fonts) {
  const std::filesystem::path root = AddonRoot();
  std::error_code ec;
  if (root.empty() || !std::filesystem::is_directory(root, ec)) {
    return false;
  }
  const std::filesystem::path master = toc_xml::FileIn(root, "ADDON.xml");
  if (master.empty()) {
    if (!toc_xml::Resolve(root, "LANGUAGE").empty()) {
      SBX_LOG_WARN("patch_loader: ADDON_DATA has no ADDON.xml naming its languages and fonts; "
                   "languages off");
    }
    return false;
  }
  const std::string text = toc_xml::Read(master);
  auto folder_of = [&](const toc_xml::Element& e, const std::string& what) {
    AddonFolder f;
    const std::string path = toc_xml::Attribute(e.head, "Path");
    if (!path.empty()) {
      f.dir = toc_xml::Resolve(root, path);
      if (f.dir.empty() || !std::filesystem::is_directory(f.dir, ec)) {
        SBX_LOG_WARN("patch_loader: ADDON.xml: {}: Path \"{}\" isn't a folder in ADDON_DATA", what,
                     path);
        f.dir.clear();
      } else {
        f.label = "ADDON_DATA/" + f.dir.lexically_relative(root).generic_string();
        f.guest_dir = "ADDON_DATA";
        for (const auto& part : f.dir.lexically_relative(root)) {
          f.guest_dir += "\\" + part.string();
        }
      }
    }
    for (const toc_xml::Element& toc : toc_xml::Elements(e.body, "Toc")) {
      const std::string toc_path = toc_xml::Attribute(toc.head, "Path");
      const std::filesystem::path file = toc_xml::FileIn(root, toc_path);
      if (file.empty()) {
        SBX_LOG_WARN("patch_loader: ADDON.xml: {}: <Toc Path=\"{}\"> isn't a file in ADDON_DATA",
                     what, toc_path);
        continue;
      }
      for (std::filesystem::path& t : toc_xml::Tree(root, file, "ADDON_DATA")) {
        f.tocs.push_back(std::move(t));
      }
    }
    return f;
  };
  for (const toc_xml::Element& e : toc_xml::Elements(text, "Language")) {
    AddonLanguage language;
    language.info.code = Upper(toc_xml::Attribute(e.head, "Code"));
    if (language.info.code.empty()) {
      SBX_LOG_WARN("patch_loader: ADDON.xml: a <Language> without a Code; skipped");
      continue;
    }
    language.info.name = toc_xml::Attribute(e.head, "Name");
    if (language.info.name.empty()) {
      language.info.name = language.info.code;
    }
    language.info.script = Upper(toc_xml::Attribute(e.head, "Font"));
    if (language.info.script.empty()) {
      language.info.script = "DEFAULT";
    }
    language.folder = folder_of(e, "language " + language.info.code);
    languages.push_back(std::move(language));
  }
  for (const toc_xml::Element& e : toc_xml::Elements(text, "Font")) {
    AddonFont font;
    font.script = Upper(toc_xml::Attribute(e.head, "Script"));
    if (font.script.empty()) {
      SBX_LOG_WARN("patch_loader: ADDON.xml: a <Font> without a Script; skipped");
      continue;
    }
    font.folder = folder_of(e, "font " + font.script);
    fonts.push_back(std::move(font));
  }
  return true;
}

// Language ids lose their PATCH_DATA file in `found` and get the chosen
// language's (and its fonts') instead.
void ApplyLanguages(std::vector<Found>& found) {
  g_addon_languages.clear();
  g_addon_fonts.clear();
  if (!ReadAddon(g_addon_languages, g_addon_fonts)) {
    return;
  }

  // Keys are upper case; fonts by (quality, script).
  std::map<std::string, std::vector<Found>> language_files;
  std::vector<patch_loader::Language> languages;
  for (const AddonLanguage& l : g_addon_languages) {
    std::vector<Found>& files = language_files[l.info.code];
    if (!l.folder.dir.empty()) {
      files = ScanFolder(l.folder.dir, l.folder.guest_dir, l.folder.label, false, true);
    }
    languages.push_back(l.info);
  }
  std::map<std::pair<std::string, std::string>, std::vector<Found>> font_files;
  for (const AddonFont& f : g_addon_fonts) {
    if (f.folder.dir.empty()) {
      continue;
    }
    for (const std::string quality : {"SDF", "SD"}) {
      const std::filesystem::path dir = toc_xml::Resolve(f.folder.dir, quality + "/TYPEFACE");
      std::error_code ec;
      if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
        continue;
      }
      std::string guest = f.folder.guest_dir;
      for (const auto& part : dir.lexically_relative(f.folder.dir)) {
        guest += "\\" + part.string();
      }
      font_files[{quality, f.script}] =
          ScanFolder(dir, guest, f.folder.label + "/" + quality + "/TYPEFACE", false, true);
    }
  }

  std::set<uint32_t> language_ids, font_ids;
  for (const auto& [code, files] : language_files) {
    for (const Found& f : files) {
      language_ids.insert(f.id);
    }
  }
  for (const auto& [key, files] : font_files) {
    for (const Found& f : files) {
      font_ids.insert(f.id);
    }
  }
  {
    std::lock_guard lock(g_languages_mutex);
    g_languages = languages;
  }
  if (language_ids.empty() && font_ids.empty()) {
    SBX_LOG_INFO("patch_loader: ADDON.xml's languages and fonts hold no archive files; "
                 "languages off");
    return;
  }

  auto has = [&](const std::string& code) { return language_files.count(Upper(code)) != 0; };
  std::string wanted = Upper(SBX_GET(language));
  if (!wanted.empty() && !has(wanted) && wanted != "JP") {
    SBX_LOG_WARN("patch_loader: --language={}: ADDON.xml has no such language; choosing one",
                 wanted);
    wanted.clear();
  }
  if (wanted.empty()) {
    wanted = sbx::SystemLanguage() == "JP" || !has("EN") ? "JP" : "EN";
  }
  patch_loader::Language chosen;
  chosen.code = wanted;
  chosen.name = wanted;
  chosen.script = "DEFAULT";
  for (const auto& language : languages) {
    if (Upper(language.code) == wanted) {
      chosen = language;
    }
  }
  {
    std::lock_guard lock(g_languages_mutex);
    g_active_language = chosen.code;
  }
  units::SetLanguage(AddonRoot(), chosen.code);

  std::set<uint32_t> all_ids = language_ids;
  all_ids.insert(font_ids.begin(), font_ids.end());
  found.erase(std::remove_if(found.begin(), found.end(),
                             [&](const Found& f) {
                               if (!all_ids.count(f.id)) {
                                 return false;
                               }
                               SBX_LOG_INFO_IF(log_patch_loads,
                                               "patch_loader: id {}: {} ignored (a language id; "
                                               "the language folders serve it)",
                                               f.id, f.path);
                               return true;
                             }),
              found.end());

  size_t text_count = 0;
  if (auto it = language_files.find(Upper(chosen.code)); it != language_files.end()) {
    for (const Found& f : it->second) {
      found.push_back(f);
      text_count++;
    }
  }

  // SDF, then SD; in each, the script's folder, then DEFAULT.
  const bool sdf = SBX_GET(native_shaders);
  if (!sdf) {
    SBX_LOG_INFO("patch_loader: the SDF fonts need native_shaders; using the SD fonts");
  }
  const std::string first = sdf ? "SDF" : "SD";
  const std::vector<std::string> qualities =
      sdf ? std::vector<std::string>{"SDF", "SD"} : std::vector<std::string>{"SD"};
  std::vector<std::string> scripts = {chosen.script};
  if (chosen.script != "DEFAULT") {
    scripts.push_back("DEFAULT");
  }
  size_t font_count = 0;
  for (uint32_t id : font_ids) {
    const Found* pick = nullptr;
    for (const std::string& quality : qualities) {
      for (const std::string& script : scripts) {
        auto it = font_files.find({quality, script});
        if (it == font_files.end()) {
          continue;
        }
        for (const Found& f : it->second) {
          if (f.id == id) {
            pick = &f;
            break;
          }
        }
        if (pick) {
          break;
        }
      }
      if (pick) {
        break;
      }
    }
    if (pick) {
      found.push_back(*pick);
      font_count++;
    } else {
      SBX_LOG_INFO("patch_loader: font id {}: none for script {}; the disc's", id, chosen.script);
    }
  }
  SBX_LOG_INFO("patch_loader: language {} ({}), font {} ({} first): {} text files, {} fonts; "
               "{} language ids in all, the rest from the disc",
               chosen.code, chosen.name, chosen.script, first, text_count, font_count,
               all_ids.size());
}

// A Found's path. PATCH_DATA and ADDON_DATA can be beside the data root.
std::filesystem::path OnDisk(std::string path) {
  std::replace(path.begin(), path.end(), '\\', '/');
  return sbx::launch::LayerParent(g_game_data_root, path.substr(0, path.find('/'))) / path;
}

// Each texture library id is prepared on the file it's served from. One with
// added textures gets a rebuilt XPR2 served from memory; its `files` entry is
// a path no file has, which the native loader serves.
void PrepareTextureLibrary(PPCContext& ctx, uint8_t* base, std::vector<Found>& files) {
  const std::vector<uint32_t> ids = texture_library::Ids();
  if (ids.empty()) {
    return;
  }
  guest::Guest g(ctx, base);
  const bool can_add = game::NativeArchive();
  for (uint32_t id : ids) {
    auto own = std::find_if(files.begin(), files.end(), [&](const Found& f) { return f.id == id; });
    std::vector<uint8_t> bytes;
    std::string label;
    if (own != files.end()) {
      std::ifstream in(OnDisk(own->path), std::ios::binary);
      bytes.assign(std::istreambuf_iterator<char>(in), {});
      label = Shown(own->path);
      if (!in && !in.eof()) {
        SBX_LOG_WARN("patch_loader: id {}: can't read {}; its texture library lines aren't used",
                     id, label);
        continue;
      }
    } else {
      std::string error;
      if (!game::ReadOriginal(id, bytes, error)) {
        SBX_LOG_WARN("patch_loader: id {}: the .DAT's can't be read ({}); its texture library "
                     "lines aren't used",
                     id, error);
        continue;
      }
      label = "the .DAT's";
    }
    std::vector<uint8_t> made = texture_library::Prepare(id, bytes, label, can_add);
    if (made.empty()) {
      continue;
    }
    char name[64];
    std::snprintf(name, sizeof(name), "ADDON_DATA\\TEXTURE_LIBRARY\\%08u.xpr", id);
    Found served{id, uint32_t(made.size()), name};
    game::ServeFromHost(id, std::make_shared<const std::vector<uint8_t>>(std::move(made)));
    SBX_LOG_INFO("patch_loader: id {}: {} with its added textures ({} bytes), from memory", id,
                 label, served.size);
    if (own != files.end()) {
      *own = std::move(served);
    } else {
      files.push_back(std::move(served));
    }
  }
}

}  // namespace

namespace patch_loader {

void SetGameDataRoot(const std::filesystem::path& root) { g_game_data_root = root; }

std::filesystem::path GameDataRoot() { return g_game_data_root; }

std::filesystem::path FileOf(uint32_t id) {
  const auto it = g_overrides.find(id);
  if (it == g_overrides.end()) {
    return {};
  }
  const std::filesystem::path file = OnDisk(it->second.path);
  std::error_code ec;
  return std::filesystem::is_regular_file(file, ec) ? file : std::filesystem::path{};
}

std::vector<Language> Languages() {
  std::lock_guard lock(g_languages_mutex);
  return g_languages;
}

std::string ActiveLanguage() {
  std::lock_guard lock(g_languages_mutex);
  return g_active_language;
}

}  // namespace patch_loader

// Archive::Init (sub_8209E348): reads both TOCs, then the overrides are applied.
extern "C" REX_FUNC(sub_8209E348) {
  hooks::NativeArchive_Init(ctx, base);
  if (g_game_data_root.empty()) {
    return;
  }
  if (!SBX_GET(enable_mods_patches)) {
    // The texture library's TOCs come from this loader: none.
    texture_library::Scan({});
    return;
  }

  std::vector<Found> files;
  texture_library::Source build, build_crs;
  ScanPatchData(files, false, build);
  ScanPatchData(files, true, build_crs);
  ApplyLanguages(files);
  // Texture library sources in priority order: language, font script, DEFAULT, patch folders.
  {
    std::vector<texture_library::Source> sources;
    std::string code, script = "DEFAULT";
    {
      std::lock_guard lock(g_languages_mutex);
      code = g_active_language;
    }
    // With units = imperial, the language's unit pictures first (docs/modding.md).
    const std::filesystem::path addon = AddonRoot();
    const std::filesystem::path imperial = units::ImperialTextures(addon, code);
    if (!imperial.empty()) {
      sources.push_back({imperial.parent_path(), "ADDON_DATA/LANGUAGE/" + code + "/UNITS/IMPERIAL",
                         toc_xml::Tree(addon, imperial, "ADDON_DATA")});
    }
    for (const AddonLanguage& l : g_addon_languages) {
      if (l.info.code == code) {
        script = l.info.script;
        if (!l.folder.tocs.empty()) {
          sources.push_back({l.folder.dir, l.folder.label, l.folder.tocs});
        }
      }
    }
    std::vector<std::string> scripts = {script};
    if (script != "DEFAULT") {
      scripts.push_back("DEFAULT");
    }
    for (const std::string& s : scripts) {
      for (const AddonFont& f : g_addon_fonts) {
        if (f.script == s && !f.folder.tocs.empty()) {
          sources.push_back({f.folder.dir, f.folder.label, f.folder.tocs});
        }
      }
    }
    sources.push_back(std::move(build));
    sources.push_back(std::move(build_crs));
    texture_library::Scan(sources);
  }
  PrepareTextureLibrary(ctx, base, files);
  if (files.empty()) {
    return;
  }
  std::vector<Override> found;
  for (Found& f : files) {
    found.push_back({f.id, f.size, std::move(f.path)});
  }

  // Guest copies of the paths for FindLooseFile to return, from the game's
  // operator new (sub_8258C000). Never freed: queued loads keep the pointer.
  uint32_t total = 0;
  for (const auto& o : found) {
    total += uint32_t(o.path.size()) + 1;
  }
  uint64_t result = ctx.r3.u64;
  ctx.r3.u64 = total;
  sub_8258C000(ctx, base);
  uint32_t strings = ctx.r3.u32;
  ctx.r3.u64 = result;
  if (strings == 0) {
    SBX_LOG_ERROR("patch_loader: couldn't allocate {} bytes for the paths; no overrides", total);
    return;
  }

  for (auto& o : found) {
    o.guest_path = strings;
    for (char c : o.path) {
      guest::StoreU8(base, strings++, uint8_t(c));
    }
    guest::StoreU8(base, strings++, 0);

    bool crs = o.id >= kBuildCount;
    uint32_t toc = guest::LoadU32(base, crs ? kBuildCrsTocPointer : kBuildTocPointer);
    uint32_t entry = toc + 16 * ((crs ? o.id - kBuildCount : o.id) + 1);
    uint32_t stored = guest::LoadU32(base, entry + 4);
    uint32_t unpacked = guest::LoadU32(base, entry + 8);
    guest::StoreU32(base, entry + 0, 0);       // Start sector: a loose file.
    guest::StoreU32(base, entry + 4, o.size);  // Stored size.
    guest::StoreU32(base, entry + 8, 0);       // Decompressed size: stored as is.

    SBX_LOG_INFO_IF(log_patch_loads,
                    "patch_loader: id {} from {} ({} bytes; was {} stored, {} unpacked)", o.id,
                    o.path, o.size, stored, unpacked);
    g_overrides.emplace(o.id, o);
  }
}

// Archive::FindLooseFile (sub_8209D9F8): an override's path first, else the game's.
extern "C" REX_FUNC(sub_8209D9F8) {
  if (const uint32_t path = kd3_test::LoosePath(ctx.r3.u32); path != 0) {  // temporary: F4's KD3 tab
    ctx.r3.u64 = path;
    return;
  }
  auto it = g_overrides.find(ctx.r3.u32);
  if (it != g_overrides.end()) {
    SBX_LOG_INFO_IF(log_patch_loads,
                    "patch_loader: loading id {} from {}", it->first, it->second.path);
    ctx.r3.u64 = it->second.guest_path;
    return;
  }
  if (game::NativeArchive()) {
    guest::Guest g(ctx, base);
    ctx.r3.u64 = game::FindLooseFile(ctx.r3.u32);
    return;
  }
  __imp__sub_8209D9F8(ctx, base);  // reach: unused with native_archive
}
