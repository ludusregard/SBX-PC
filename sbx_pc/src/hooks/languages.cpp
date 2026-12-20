// Languages and fonts from ADDON_DATA/ADDON.xml (see languages.h).

#include "hooks/languages.h"

#include "base/launch.h"
#include "base/log.h"
#include "base/settings.h"
#include "base/system_language.h"
#include "game/units.h"
#include "hooks/toc_xml.h"

#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <system_error>

SBX_SETTING_STRING(language, "", "Game", "Language",
                   "Language code from ADDON_DATA/ADDON.xml. Empty: the system's (JP on a Japanese "
                   "system, else EN if present, else JP). One for every profile.", sbx::kRestart);
SBX_SETTING_DECLARE(bool, log_patch_loads);  // hooks/patch_loader.cpp

namespace languages {

namespace {

using launcher::overlay::AsciiName;
using toc_xml::Upper;

// For the F4 menu.
std::mutex g_mutex;
std::vector<patch_loader::Language> g_languages;
std::string g_active;

// What ADDON.xml declares.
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

// A flat folder's files named by archive id (0-23008 BUILD, 23009-24367
// BUILD_CRS). `guest_dir`: the game:\ folder, backslashes, no trailing one.
std::vector<overlay::File> ScanFlat(const std::filesystem::path& dir, const std::string& guest_dir,
                                   const std::string& label) {
  std::vector<std::filesystem::path> paths;
  std::error_code ec;
  for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->is_regular_file(ec)) {
      paths.push_back(it->path());
    }
  }
  std::sort(paths.begin(), paths.end());
  std::vector<overlay::File> found;
  for (const std::filesystem::path& file : paths) {
    const auto name = AsciiName(file);
    if (!name) {
      SBX_LOG_WARN("languages: skipped a file in {}: not an ASCII name", label);
      continue;
    }
    const std::string extension = Upper(file.extension().string());
    if (extension == ".XML" || extension == ".DDS") {
      continue;  // TOCs and redraws, not archive files
    }
    const auto id = launcher::overlay::ParseId(*name, false, true);
    if (!id) {
      SBX_LOG_WARN("languages: skipped {}/{}: not an archive id", label, *name);
      continue;
    }
    const uint64_t size = std::filesystem::file_size(file, ec);
    if (ec || size > UINT32_MAX) {
      SBX_LOG_WARN("languages: skipped {}/{}: can't read its size", label, *name);
      continue;
    }
    const auto same = std::find_if(found.begin(), found.end(), [&](const overlay::File& f) { return f.id == *id; });
    if (same != found.end()) {
      SBX_LOG_WARN("languages: skipped {}/{}: id {} is already given by {}", label, *name, *id, same->path);
      continue;
    }
    found.push_back({*id, uint32_t(size), guest_dir + "\\" + *name, label});
  }
  return found;
}

// Reads ADDON_DATA/ADDON.xml (format in docs/modding-plan.md). Only what it
// names is read. False without an ADDON.xml.
bool ReadAddon(const std::filesystem::path& data_root, std::vector<AddonLanguage>& languages,
               std::vector<AddonFont>& fonts) {
  const std::filesystem::path root =
      toc_xml::Resolve(sbx::launch::LayerParent(data_root, "ADDON_DATA"), "ADDON_DATA");
  std::error_code ec;
  if (root.empty() || !std::filesystem::is_directory(root, ec)) {
    return false;
  }
  const std::filesystem::path master = toc_xml::FileIn(root, "ADDON.xml");
  if (master.empty()) {
    if (!toc_xml::Resolve(root, "LANGUAGE").empty()) {
      SBX_LOG_WARN("languages: ADDON_DATA has no ADDON.xml naming its languages and fonts; languages off");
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
        SBX_LOG_WARN("languages: ADDON.xml: {}: Path \"{}\" isn't a folder in ADDON_DATA", what, path);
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
        SBX_LOG_WARN("languages: ADDON.xml: {}: <Toc Path=\"{}\"> isn't a file in ADDON_DATA", what, toc_path);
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
      SBX_LOG_WARN("languages: ADDON.xml: a <Language> without a Code; skipped");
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
      SBX_LOG_WARN("languages: ADDON.xml: a <Font> without a Script; skipped");
      continue;
    }
    font.folder = folder_of(e, "font " + font.script);
    fonts.push_back(std::move(font));
  }
  return true;
}

}  // namespace

void Apply(const std::filesystem::path& data_root, std::vector<overlay::File>& files,
           std::vector<texture_library::Source>& redraws) {
  std::vector<AddonLanguage> addon_languages;
  std::vector<AddonFont> addon_fonts;
  if (!ReadAddon(data_root, addon_languages, addon_fonts)) {
    return;
  }

  // Keys are upper case; fonts by (quality, script).
  std::map<std::string, std::vector<overlay::File>> language_files;
  std::vector<patch_loader::Language> list;
  for (const AddonLanguage& l : addon_languages) {
    std::vector<overlay::File>& found = language_files[l.info.code];
    if (!l.folder.dir.empty()) {
      found = ScanFlat(l.folder.dir, l.folder.guest_dir, l.folder.label);
    }
    list.push_back(l.info);
  }
  std::map<std::pair<std::string, std::string>, std::vector<overlay::File>> font_files;
  for (const AddonFont& f : addon_fonts) {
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
      font_files[{quality, f.script}] = ScanFlat(dir, guest, f.folder.label + "/" + quality + "/TYPEFACE");
    }
  }

  std::set<uint32_t> language_ids, font_ids;
  for (const auto& [code, found] : language_files) {
    for (const overlay::File& f : found) {
      language_ids.insert(f.id);
    }
  }
  for (const auto& [key, found] : font_files) {
    for (const overlay::File& f : found) {
      font_ids.insert(f.id);
    }
  }
  {
    std::lock_guard lock(g_mutex);
    g_languages = list;
  }
  if (language_ids.empty() && font_ids.empty()) {
    SBX_LOG_INFO("languages: ADDON.xml's languages and fonts hold no archive files; languages off");
    for (const AddonFont& f : addon_fonts) {
      if (f.script == "DEFAULT" && !f.folder.tocs.empty()) {
        redraws.push_back({f.folder.dir, f.folder.label, f.folder.tocs});  // its redraws still apply
      }
    }
    return;
  }

  auto has = [&](const std::string& code) { return language_files.count(Upper(code)) != 0; };
  std::string wanted = Upper(SBX_GET(language));
  if (!wanted.empty() && !has(wanted) && wanted != "JP") {
    SBX_LOG_WARN("languages: --language={}: ADDON.xml has no such language; choosing one", wanted);
    wanted.clear();
  }
  if (wanted.empty()) {
    wanted = sbx::SystemLanguage() == "JP" || !has("EN") ? "JP" : "EN";
  }
  patch_loader::Language chosen;
  chosen.code = wanted;
  chosen.name = wanted;
  chosen.script = "DEFAULT";
  for (const patch_loader::Language& language : list) {
    if (Upper(language.code) == wanted) {
      chosen = language;
    }
  }
  {
    std::lock_guard lock(g_mutex);
    g_active = chosen.code;
  }
  const std::filesystem::path addon =
      toc_xml::Resolve(sbx::launch::LayerParent(data_root, "ADDON_DATA"), "ADDON_DATA");
  units::SetLanguage(addon, chosen.code);

  std::set<uint32_t> all_ids = language_ids;
  all_ids.insert(font_ids.begin(), font_ids.end());
  files.erase(std::remove_if(files.begin(), files.end(),
                             [&](const overlay::File& f) {
                               if (!all_ids.count(f.id)) {
                                 return false;
                               }
                               if (f.source == "PATCH_DATA" || f.source == "DATA") {
                                 SBX_LOG_INFO_IF(log_patch_loads,
                                                 "languages: id {}: {} ignored (a language id; the language "
                                                 "folders serve it)",
                                                 f.id, f.path);
                               } else {
                                 SBX_LOG_WARN("languages: id {}: {}'s {} ignored (a language id; the language "
                                              "folders serve it)",
                                              f.id, f.source, f.path);
                               }
                               return true;
                             }),
              files.end());

  size_t text_count = 0;
  if (const auto it = language_files.find(Upper(chosen.code)); it != language_files.end()) {
    for (const overlay::File& f : it->second) {
      files.push_back(f);
      text_count++;
    }
  }

  // SDF, then SD; in each, the script's folder, then DEFAULT.
  std::vector<std::string> scripts = {chosen.script};
  if (chosen.script != "DEFAULT") {
    scripts.push_back("DEFAULT");
  }
  size_t font_count = 0;
  for (uint32_t id : font_ids) {
    const overlay::File* pick = nullptr;
    for (const std::string quality : {"SDF", "SD"}) {
      for (const std::string& script : scripts) {
        const auto it = font_files.find({quality, script});
        if (it == font_files.end()) {
          continue;
        }
        for (const overlay::File& f : it->second) {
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
      files.push_back(*pick);
      font_count++;
    } else {
      SBX_LOG_INFO("languages: font id {}: none for script {}; the disc's", id, chosen.script);
    }
  }
  std::sort(files.begin(), files.end(), [](const overlay::File& a, const overlay::File& b) { return a.id < b.id; });
  SBX_LOG_INFO("languages: language {} ({}), font {} (SDF first): {} text files, {} fonts; {} language ids in all, "
               "the rest from the disc",
               chosen.code, chosen.name, chosen.script, text_count, font_count, all_ids.size());

  // Texture library sources: the language's unit pictures (used while
  // units = imperial; docs/modding.md); the language's TOCs; then the font scripts'.
  if (const std::filesystem::path imperial = units::ImperialTextures(addon, chosen.code); !imperial.empty()) {
    redraws.push_back({imperial.parent_path(), "ADDON_DATA/LANGUAGE/" + Upper(chosen.code) + "/UNITS/IMPERIAL",
                       toc_xml::Tree(addon, imperial, "ADDON_DATA"), true});
  }
  for (const AddonLanguage& l : addon_languages) {
    if (l.info.code == chosen.code && !l.folder.tocs.empty()) {
      redraws.push_back({l.folder.dir, l.folder.label, l.folder.tocs});
    }
  }
  for (const std::string& s : scripts) {
    for (const AddonFont& f : addon_fonts) {
      if (f.script == s && !f.folder.tocs.empty()) {
        redraws.push_back({f.folder.dir, f.folder.label, f.folder.tocs});
      }
    }
  }
}

std::vector<patch_loader::Language> List() {
  std::lock_guard lock(g_mutex);
  return g_languages;
}

std::string Active() {
  std::lock_guard lock(g_mutex);
  return g_active;
}

}  // namespace languages
