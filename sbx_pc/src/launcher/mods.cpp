// Mod packages (see mods.h).

#include "launcher/mods.h"

#include "launcher/game_data.h"
#include "launcher/hashing.h"
#include "launcher/known_files.h"
#include "launcher/paths.h"
#include "launcher/xml.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <system_error>

namespace launcher::mods {

namespace {

std::string Upper(std::string text) {
  for (char& c : text) {
    c = char(std::toupper(static_cast<unsigned char>(c)));
  }
  return text;
}

std::string Trim(const std::string& text) {
  const size_t start = text.find_first_not_of(" \t\r\n");
  if (start == std::string::npos) {
    return {};
  }
  return text.substr(start, text.find_last_not_of(" \t\r\n") - start + 1);
}

// An element's text with the XML escapes undone.
std::string Unescape(std::string text) {
  const std::pair<const char*, char> escapes[] = {
      {"&quot;", '"'}, {"&apos;", '\''}, {"&lt;", '<'}, {"&gt;", '>'}, {"&amp;", '&'}};
  for (const auto& [code, c] : escapes) {
    for (size_t p = 0; (p = text.find(code, p)) != std::string::npos; ++p) {
      text.replace(p, std::strlen(code), 1, c);
    }
  }
  return text;
}

bool ValidId(const std::string& id) {
  return !id.empty() && id.size() <= 64 && std::all_of(id.begin(), id.end(), [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.';
  });
}

// The top folders ADDON.xml names (a language's or font's Path or TOC).
std::set<std::string> AddonFolders(const std::filesystem::path& addon_data) {
  std::set<std::string> folders = {"LANGUAGE", "FONTS", "CUSTOM_MUSIC"};
  std::string text;
  if (!xml::ReadFile(addon_data / "ADDON.xml", text)) {
    return folders;
  }
  for (const char* tag : {"Language", "Font", "Toc"}) {
    for (const xml::Element& e : xml::Elements(text, tag)) {
      std::string path = xml::Attribute(e.head, "Path");
      std::replace(path.begin(), path.end(), '\\', '/');
      const std::string first = path.substr(0, path.find('/'));
      if (!first.empty() && first != "." && first != "..") {
        folders.insert(Upper(first));
      }
    }
  }
  return folders;
}

// The game:\ path of a folder under ADDON_DATA; empty when a part isn't ASCII.
std::string GuestFolder(const std::filesystem::path& addon_data, const std::filesystem::path& dir) {
  std::string guest = "ADDON_DATA";
  for (const auto& part : dir.lexically_relative(addon_data)) {
    const auto name = overlay::AsciiName(part);
    if (!name) {
      return {};
    }
    guest += "\\" + *name;
  }
  return guest;
}

// A manifest's folder: empty (with an error) when it isn't a folder in the package.
std::filesystem::path ContentFolder(Package& p, const std::string& path, const char* what) {
  if (path.empty()) {
    return {};
  }
  const std::filesystem::path dir = overlay::Resolve(p.folder, path);
  std::error_code ec;
  if (dir.empty() || !std::filesystem::is_directory(dir, ec)) {
    p.errors.push_back(std::string(kManifestFile) + ": <" + what + " Path=\"" + path + "\"> isn't a folder in the package");
    return {};
  }
  return dir;
}

void ReadTablePatches(Package& p, const TableContext& tables) {
  if (p.tables_dir.empty()) {
    return;
  }
  std::vector<std::filesystem::path> files;
  std::error_code ec;
  for (std::filesystem::directory_iterator it(p.tables_dir, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = Utf8(it->path().filename());
    if (!name.empty() && name[0] == '.') {
      continue;
    }
    if (it->is_regular_file(ec) && Upper(it->path().extension().string()) == ".XML") {
      files.push_back(it->path());
    } else {
      p.notes.push_back(p.manifest.tables + "/" + name + ": not a table patch (<Table>.xml); ignored");
    }
  }
  std::sort(files.begin(), files.end());
  if (files.empty()) {
    return;
  }
  if (!tables.schema) {
    p.errors.push_back("has table patches, but TABLES.xml isn't there to check them against");
    return;
  }
  for (const std::filesystem::path& file : files) {
    TablePatch patch;
    patch.source = p.manifest.id;
    patch.file = p.folder_name + "/" + p.manifest.tables + "/" + Utf8(file.filename());
    std::string text, base;
    xml::ReadFile(file, text);
    const std::string table = Utf8(file.stem());
    if (!tables.tables_folder.empty()) {
      xml::ReadFile(tables.tables_folder / file.filename(), base);
    }
    if (base.empty()) {
      // An engine table not dumped yet: its stock rows.
      for (const TableSchema& t : *tables.schema) {
        std::vector<uint8_t> bytes;
        std::string ignored;
        if (t.engine && t.name == table && EngineTableBytes(t, bytes, ignored)) {
          base = WriteTable(t, kImageBuild, 0, bytes);
        }
      }
    }
    if (!ReadTablePatch(*tables.schema, table, text, base, patch, p.errors)) {
      continue;
    }
    p.table_patches.push_back(std::move(patch));
  }
}

bool ValidLanguage(const std::string& code) {
  return !code.empty() && code.size() <= 16 && std::all_of(code.begin(), code.end(), [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-';
  });
}

void AppendCodePoint(std::u16string& out, uint32_t c) {
  if (c >= 0x10000) {
    c -= 0x10000;
    out += char16_t(0xD800 + (c >> 10));
    out += char16_t(0xDC00 + (c & 0x3FF));
  } else {
    out += char16_t(c);
  }
}

// An entity's code point (`name` between '&' and ';'), or nullopt.
std::optional<uint32_t> EntityCode(const std::string& name) {
  const std::pair<const char*, uint32_t> named[] = {
      {"lt", '<'}, {"gt", '>'}, {"amp", '&'}, {"quot", '"'}, {"apos", '\''}};
  for (const auto& [n, c] : named) {
    if (name == n) {
      return c;
    }
  }
  if (name.size() < 2 || name[0] != '#') {
    return std::nullopt;
  }
  const bool hex = name[1] == 'x' || name[1] == 'X';
  const std::string digits = name.substr(hex ? 2 : 1);
  if (digits.empty() || digits.size() > 8) {
    return std::nullopt;
  }
  uint32_t c = 0;
  for (char d : digits) {
    const int v = std::isdigit(static_cast<unsigned char>(d)) ? d - '0'
                  : hex && std::isxdigit(static_cast<unsigned char>(d)) ? std::toupper(d) - 'A' + 10
                                                                         : -1;
    if (v < 0) {
      return std::nullopt;
    }
    c = c * (hex ? 16 : 10) + uint32_t(v);
  }
  if (c == 0 || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) {
    return std::nullopt;
  }
  return c;
}

// XML text (UTF-8) as UTF-16: escapes and character references undone, line
// ends made '\n'. False when it isn't UTF-8 or a reference doesn't read.
bool DecodeText(const std::string& text, std::u16string& out) {
  out.clear();
  for (size_t i = 0; i < text.size();) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c == '\r') {
      out += u'\n';
      i += i + 1 < text.size() && text[i + 1] == '\n' ? 2 : 1;
      continue;
    }
    if (c == '&') {
      const size_t end = text.find(';', i);
      const std::optional<uint32_t> code =
          end == std::string::npos ? std::nullopt : EntityCode(text.substr(i + 1, end - i - 1));
      if (!code) {
        return false;
      }
      AppendCodePoint(out, *code);
      i = end + 1;
      continue;
    }
    if (c < 0x80) {
      out += char16_t(c);
      ++i;
      continue;
    }
    const int length = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 0;
    if (length == 0 || c >= 0xF8 || i + length > text.size()) {
      return false;
    }
    uint32_t code = c & (0x7F >> length);
    for (int k = 1; k < length; ++k) {
      const unsigned char next = static_cast<unsigned char>(text[i + k]);
      if ((next & 0xC0) != 0x80) {
        return false;
      }
      code = (code << 6) | (next & 0x3F);
    }
    const uint32_t least[] = {0, 0, 0x80, 0x800, 0x10000};
    if (code < least[length] || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
      return false;
    }
    AppendCodePoint(out, code);
    i += size_t(length);
  }
  return true;
}

// The new files the manifest's <Asset> lines and its <Assets> folder give.
void ReadNewFiles(Package& p, const std::filesystem::path& addon_data) {
  std::map<std::string, NewFile> by_key;
  auto add = [&](const std::string& key, const std::filesystem::path& file, bool gameplay) {
    NewFile f;
    f.key = key;
    f.file = file;
    f.relative = GenericUtf8(file.lexically_relative(p.folder));
    f.gameplay = gameplay;
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(file, ec);
    if (ec || size > UINT32_MAX) {
      p.errors.push_back("new file " + key + ": can't read the size of " + f.relative);
      return;
    }
    f.size = uint32_t(size);
    f.guest_path = GuestFolder(addon_data, file);
    if (f.guest_path.empty()) {
      p.errors.push_back("new file " + key + ": its path isn't ASCII (the game's paths are): " + f.relative);
      return;
    }
    by_key[key] = std::move(f);
  };
  for (const AssetLine& line : p.manifest.assets) {
    const std::string shown = std::string(kManifestFile) + ": <Asset Key=\"" + line.key + "\" Path=\"" + line.path + "\">";
    if (!ValidKey(line.key)) {
      p.errors.push_back(shown + ": the Key isn't a key (1-128 letters, digits, '_', '-', '.' or '/')");
    } else if (by_key.count(line.key)) {
      p.errors.push_back(shown + ": the Key is given twice");
    } else if (const std::filesystem::path file = overlay::FileIn(p.folder, line.path); file.empty()) {
      p.errors.push_back(shown + ": no such file in the package");
    } else {
      add(line.key, file, line.gameplay);
    }
  }
  // Addon parts' models: "PARTS/<car>/<part>/<A|B>" (part_addons.h).
  for (const parts::PartDef& part : p.parts) {
    for (const parts::ModelLine& m : part.models) {
      const std::string key = part.kind == parts::Kind::kFrontWheel ? "WHEELS/" + part.key + "/" + m.set
                                                                    : "PARTS/" + part.car + "/" + part.key + "/" + m.set;
      if (by_key.count(key)) {
        p.errors.push_back("part " + part.car + "/" + part.key + ": two set " + m.set + " models");
      } else if (const std::filesystem::path file = overlay::FileIn(p.folder, m.path); file.empty()) {
        p.errors.push_back("part " + part.car + "/" + part.key + ": no model file " + m.path + " in the package");
      } else {
        add(key, file, false);
      }
    }
  }
  if (!p.assets_dir.empty()) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(p.assets_dir, ec), end; !ec && it != end; it.increment(ec)) {
      const std::string name = Utf8(it->path().filename());
      if (!name.empty() && name[0] == '.') {
        if (it->is_directory(ec)) {
          it.disable_recursion_pending();
        }
        continue;
      }
      if (it->is_regular_file(ec)) {
        files.push_back(it->path());
      }
    }
    std::sort(files.begin(), files.end());
    for (const std::filesystem::path& file : files) {
      const std::string key = GenericUtf8(file.lexically_relative(p.assets_dir));
      const std::string shown = p.manifest.assets_folder + "/" + key;
      if (!ValidKey(key)) {
        p.notes.push_back(shown + ": its path isn't a key (1-128 letters, digits, '_', '-', '.' or '/'); skipped");
      } else if (by_key.count(key)) {
        p.notes.push_back(shown + ": an <Asset> gives the key " + key + "; this file isn't used");
      } else {
        add(key, file, Upper(key).starts_with("GAMEPLAY/"));
      }
    }
  }
  for (auto& [key, f] : by_key) {
    p.new_files.push_back(std::move(f));
  }
}

// STRINGS/<language>.xml, each language's.
void ReadNewStrings(Package& p) {
  if (p.strings_dir.empty()) {
    return;
  }
  std::vector<std::filesystem::path> files;
  std::error_code ec;
  for (std::filesystem::directory_iterator it(p.strings_dir, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = Utf8(it->path().filename());
    if (!name.empty() && name[0] == '.') {
      continue;
    }
    if (it->is_regular_file(ec) && Upper(it->path().extension().string()) == ".XML" &&
        ValidLanguage(Utf8(it->path().stem()))) {
      files.push_back(it->path());
    } else {
      p.notes.push_back(p.manifest.strings + "/" + name + ": not a language's strings (<language code>.xml); ignored");
    }
  }
  std::sort(files.begin(), files.end());
  std::set<std::string> languages;
  for (const std::filesystem::path& file : files) {
    const std::string language = Upper(Utf8(file.stem()));
    const std::string shown = p.manifest.strings + "/" + Utf8(file.filename());
    if (!languages.insert(language).second) {
      p.errors.push_back(shown + ": another file gives " + language + "'s strings");
      continue;
    }
    std::string text;
    if (!xml::ReadFile(file, text)) {
      p.errors.push_back(shown + ": can't be read");
      continue;
    }
    ParseStrings(text, language, shown, p.new_strings, p.errors);
  }
}

// A UTF-16 text as bytes, to compare.
std::string TextBytes(const std::u16string& text) {
  std::string bytes;
  for (char16_t c : text) {
    bytes += char(c >> 8);
    bytes += char(c & 0xFF);
  }
  return bytes;
}

// The manifest's <Car>s, each with its CAR.xml read (errors on the package).
void ReadCars(Package& p, const std::string& manifest_text) {
  std::vector<cars::CarDef> found;
  cars::ParseCarEntries(manifest_text, found, p.errors);
  for (cars::CarDef& car : found) {
    car.package = p.manifest.id;
    const std::filesystem::path file = overlay::Resolve(p.folder, car.path);
    std::string text;
    if (file.empty() || !xml::ReadFile(file, text)) {
      p.errors.push_back("car " + car.key + ": can't read " + car.path);
      continue;
    }
    if (cars::ParseCarFile(text, car, p.errors)) {
      p.cars.push_back(std::move(car));
    }
  }
}

// The manifest's <Parts>, each file read (errors on the package).
// A parts file's car is a stock car's label or one of this package's cars (an
// addon car of another package: its parts load only when that car does).
void ReadParts(Package& p, const std::string& manifest_text) {
  std::vector<parts::PartsLine> lines;
  parts::ParsePartsLines(manifest_text, lines, p.errors);
  for (const parts::PartsLine& line : lines) {
    const int32_t stock_id = cars::StockCarByLabel(line.car);
    const bool own = std::any_of(p.cars.begin(), p.cars.end(), [&](const cars::CarDef& c) { return c.key == line.car; });
    if (stock_id == cars::kNoCar && !own) {
      p.notes.push_back("parts for " + line.car + ": not a stock car or this package's car; they load when that car does");
    }
    const std::filesystem::path file = overlay::Resolve(p.folder, line.path);
    std::string text;
    if (file.empty() || !xml::ReadFile(file, text)) {
      p.errors.push_back("parts of " + line.car + ": can't read " + line.path);
      continue;
    }
    std::vector<parts::PartDef> found;
    parts::ParsePartsFile(text, line.car, found, p.part_edits, p.errors);
    for (parts::PartDef& part : found) {
      part.package = p.manifest.id;
      if (parts::Info(part.kind).aero >= 0 && stock_id != cars::kNoCar && stock_id > 22) {
        p.errors.push_back("part " + line.car + "/" + part.key + ": only road cars (ids 0-22) have aero parts");
        continue;
      }
      p.parts.push_back(std::move(part));
    }
  }
}

// The manifest's <Wheels> files: every car's wheels (part_addons.h, "Wheels").
void ReadWheels(Package& p, const std::string& manifest_text) {
  for (const std::string& path : parts::WheelsLines(manifest_text)) {
    const std::filesystem::path file = path.empty() ? std::filesystem::path() : overlay::Resolve(p.folder, path);
    std::string text;
    if (file.empty() || !xml::ReadFile(file, text)) {
      p.errors.push_back("can't read the wheels file " + path);
      continue;
    }
    std::vector<parts::PartDef> wheels;
    std::vector<parts::WheelBrandDef> brands;
    parts::ParseWheelsFile(text, wheels, brands, p.errors);
    for (parts::PartDef& wheel : wheels) {
      wheel.package = p.manifest.id;
      p.parts.push_back(std::move(wheel));
    }
    for (parts::WheelBrandDef& brand : brands) {
      brand.package = p.manifest.id;
      if (!brand.logo_path.empty()) {
        brand.logo_file = overlay::FileIn(p.folder, brand.logo_path);
        if (brand.logo_file.empty()) {
          p.errors.push_back("brand " + brand.key + ": no logo file " + brand.logo_path + " in the package");
          continue;
        }
      }
      p.wheel_brands.push_back(std::move(brand));
    }
  }
}

std::string Where(const TableSchema* t, const TableEdit& e) {
  if (t && t->constants()) {
    return "constant " + e.field;
  }
  if (t && t->strings()) {
    return "string " + std::to_string(e.row);
  }
  if (t && !t->typed()) {
    return "byte " + std::to_string(e.row);
  }
  return (e.key.empty() ? "row " + std::to_string(e.row) : "row " + (t ? t->key : std::string("key")) + " " + e.key) +
         " " + e.field;
}

// The redraw lines a package's TOCs give, for the conflicts: by hash (with
// its id scope) or by id, pack and texture; only lines whose file is there.
std::vector<std::string> RedrawKeys(const Package& p) {
  std::vector<std::string> keys;
  for (const overlay::FolderScan* scan : {&p.build, &p.build_crs}) {
    for (const std::filesystem::path& toc : scan->tocs) {
      std::string text;
      xml::ReadFile(toc, text);
      auto there = [&](const std::string& head) {
        return !overlay::FileIn(toc.parent_path(), xml::Attribute(head, "File")).empty();
      };
      for (const xml::Element& section : xml::Elements(text, "ByHash")) {
        for (const xml::Element& line : xml::Elements(section.body, "Bitmap")) {
          if (there(line.head)) {
            const std::string id = xml::Attribute(line.head, "Id");
            keys.push_back("redraw hash " + Upper(xml::Attribute(line.head, "Hash")) + (id.empty() ? "" : " in id " + id));
          }
        }
      }
      for (const xml::Element& section : xml::Elements(text, "ById")) {
        for (const xml::Element& xpr : xml::Elements(section.body, "Xpr")) {
          const std::string pack = xml::Attribute(xpr.head, "Pack");
          for (const xml::Element& line : xml::Elements(xpr.body, "Bitmap")) {
            if (there(line.head)) {
              keys.push_back("redraw id " + xml::Attribute(xpr.head, "Id") + (pack.empty() || pack == "0" ? "" : " pack " + pack) +
                             " texture " + xml::Attribute(line.head, "Index"));
            }
          }
        }
      }
    }
  }
  return keys;
}

void FindConflicts(ModSet& set, const TableContext& tables) {
  std::map<std::string, std::pair<size_t, std::string>> given;  // what -> package, value
  auto add = [&](size_t index, const std::string& what, const std::string& value) {
    const auto [it, first] = given.try_emplace(what, index, value);
    if (first) {
      return;
    }
    if (it->second.first != index && it->second.second != value) {
      Package& before = set.packages[it->second.first];
      Package& after = set.packages[index];
      set.conflicts.push_back({what, before.manifest.id, after.manifest.id});
      before.notes.push_back("conflicts with " + after.manifest.id + ": " + what + " (" + after.manifest.id + " wins)");
      after.notes.push_back("conflicts with " + before.manifest.id + ": " + what + " (this one wins)");
    }
    it->second = {index, value};
  };
  for (size_t index : set.order) {
    const Package& p = set.packages[index];
    for (const overlay::FolderScan* scan : {&p.build, &p.build_crs}) {
      for (const overlay::ArchiveFile& f : scan->files) {
        add(index, "archive id " + std::to_string(f.id), Utf8(f.file));
      }
    }
    for (const TablePatch& patch : p.table_patches) {
      const TableSchema* t = nullptr;
      if (tables.schema) {
        for (const TableSchema& s : *tables.schema) {
          if (s.name == patch.table) {
            t = &s;
          }
        }
      }
      for (const TableEdit& e : patch.edits) {
        if (!e.appended) {  // each package's appended rows are its own
          add(index, "table " + patch.table + " " + Where(t, e), e.value);
        }
      }
    }
    for (const std::string& key : RedrawKeys(p)) {
      add(index, key, p.manifest.id);
    }
    for (const NewFile& f : p.new_files) {
      add(index, "new file " + f.key, Utf8(f.file));
    }
    for (const NewString& text : p.new_strings) {
      add(index, "text " + text.key + " (" + text.language + ")", TextBytes(text.text));
    }
  }
}

}  // namespace

bool ValidKey(const std::string& key) {
  return !key.empty() && key.size() <= 128 && key.front() != '/' && key.back() != '/' &&
         std::all_of(key.begin(), key.end(), [](char c) {
           return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == '/';
         });
}

bool ParseStrings(const std::string& text, const std::string& language, const std::string& file,
                  std::vector<NewString>& out, std::vector<std::string>& errors) {
  const size_t before = errors.size();
  std::set<std::string> keys;
  for (const xml::Element& e : xml::Elements(text, "String")) {
    const std::string key = xml::Attribute(e.head, "Key");
    NewString string{key, language, {}};
    if (!ValidKey(key)) {
      errors.push_back(file + ": <String Key=\"" + key + "\">: not a key (1-128 letters, digits, '_', '-', '.' or '/')");
    } else if (!keys.insert(key).second) {
      errors.push_back(file + ": the key " + key + " is given twice");
    } else if (!DecodeText(e.body, string.text)) {
      errors.push_back(file + ": " + key + ": the text isn't UTF-8, or a character reference doesn't read");
    } else {
      out.push_back(std::move(string));
    }
  }
  return errors.size() == before;
}

bool ParseManifest(const std::string& text, Manifest& m, std::vector<std::string>& errors) {
  const size_t before = errors.size();
  const std::vector<xml::Element> root = xml::Elements(text, "Mod");
  if (root.empty()) {
    errors.push_back(std::string(kManifestFile) + " has no <Mod> element");
    return false;
  }
  const std::string& head = root[0].head;
  m.id = xml::Attribute(head, "Id");
  m.name = xml::Attribute(head, "Name");
  m.version = xml::Attribute(head, "Version");
  m.author = xml::Attribute(head, "Author");
  m.description = xml::Attribute(head, "Description");
  if (!ValidId(m.id)) {
    errors.push_back(std::string(kManifestFile) + ": Id \"" + m.id +
                     "\" isn't an id (1-64 letters, digits, '_', '-' or '.')");
  }
  if (m.name.empty()) {
    m.name = m.id;
  }
  if (const std::vector<xml::Element> d = xml::Elements(root[0].body, "Description"); !d.empty()) {
    m.description = Trim(Unescape(d[0].body));
  }
  auto ids = [&](const char* tag, std::vector<std::string>& out) {
    for (const xml::Element& e : xml::Elements(root[0].body, tag)) {
      const std::string id = xml::Attribute(e.head, "Id");
      if (!ValidId(id)) {
        errors.push_back(std::string(kManifestFile) + ": a <" + tag + "> without a valid Id");
      } else if (id == m.id) {
        errors.push_back(std::string(kManifestFile) + ": <" + tag + " Id=\"" + id + "\"> names the package itself");
      } else {
        out.push_back(id);
      }
    }
  };
  ids("Requires", m.needs);
  ids("After", m.after);
  ids("Conflicts", m.conflicts);
  auto folder = [&](const char* tag, std::string& out) {
    const std::vector<xml::Element> e = xml::Elements(root[0].body, tag);
    if (!e.empty()) {
      out = xml::Attribute(e[0].head, "Path");
      if (out.empty()) {
        errors.push_back(std::string(kManifestFile) + ": <" + tag + "> without a Path");
      }
    }
  };
  folder("Build", m.build);
  folder("BuildCrs", m.build_crs);
  folder("Tables", m.tables);
  folder("Assets", m.assets_folder);
  folder("Strings", m.strings);
  for (const xml::Element& e : xml::Elements(root[0].body, "Asset")) {
    AssetLine line{xml::Attribute(e.head, "Key"), xml::Attribute(e.head, "Path"),
                   xml::Attribute(e.head, "Gameplay") == "true"};
    if (line.path.empty()) {
      errors.push_back(std::string(kManifestFile) + ": <Asset Key=\"" + line.key + "\"> without a Path");
    } else {
      m.assets.push_back(std::move(line));
    }
  }
  return errors.size() == before;
}

bool ReadModList(const std::filesystem::path& file, std::vector<ListEntry>& list, std::string& error) {
  list.clear();
  std::error_code ec;
  if (!std::filesystem::exists(file, ec)) {
    return true;
  }
  std::string text;
  if (!xml::ReadFile(file, text)) {
    error = "can't read " + Utf8(file);
    return false;
  }
  if (xml::Elements(text, "Mods").empty()) {
    error = Utf8(file) + " has no <Mods> element";
    return false;
  }
  for (const xml::Element& e : xml::Elements(xml::Elements(text, "Mods")[0].body, "Mod")) {
    ListEntry entry;
    entry.id = xml::Attribute(e.head, "Id");
    entry.enabled = xml::Attribute(e.head, "Enabled") != "false";
    if (!entry.id.empty()) {
      list.push_back(std::move(entry));
    }
  }
  return true;
}

std::string WriteModList(const std::vector<ListEntry>& list) {
  std::string text = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                     "<!-- The mod packages in ADDON_DATA in load order (later wins); written by the launcher. -->\n"
                     "<Mods>\n";
  for (const ListEntry& e : list) {
    text += "  <Mod" + xml::Attr("Id", e.id) + (e.enabled ? "" : xml::Attr("Enabled", "false")) + "/>\n";
  }
  return text + "</Mods>\n";
}

std::vector<Package> FindPackages(const std::filesystem::path& addon_data) {
  std::vector<Package> found;
  std::error_code ec;
  if (!std::filesystem::is_directory(addon_data, ec)) {
    return found;
  }
  const std::set<std::string> reserved = AddonFolders(addon_data);
  for (std::filesystem::directory_iterator it(addon_data, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = Utf8(it->path().filename());
    if (!it->is_directory(ec) || name.empty() || name[0] == '.' || reserved.count(Upper(name))) {
      continue;
    }
    Package p;
    p.folder_name = name;
    p.folder = it->path();
    const std::filesystem::path manifest = overlay::FileIn(p.folder, kManifestFile);
    std::string text;
    if (manifest.empty() || !xml::ReadFile(manifest, text)) {
      p.manifest.id = p.manifest.name = name;
      p.errors.push_back(std::string("no ") + kManifestFile + " (every folder in ADDON_DATA but the languages, "
                         "fonts and custom music is a package)");
      found.push_back(std::move(p));
      continue;
    }
    if (!ParseManifest(text, p.manifest, p.errors) && p.manifest.id.empty()) {
      p.manifest.id = name;
    }
    p.build_dir = ContentFolder(p, p.manifest.build, "Build");
    p.build_crs_dir = ContentFolder(p, p.manifest.build_crs, "BuildCrs");
    p.tables_dir = ContentFolder(p, p.manifest.tables, "Tables");
    p.assets_dir = ContentFolder(p, p.manifest.assets_folder, "Assets");
    p.strings_dir = ContentFolder(p, p.manifest.strings, "Strings");
    ReadCars(p, text);
    ReadParts(p, text);
    ReadWheels(p, text);
    if (p.manifest.build.empty() && p.manifest.build_crs.empty() && p.manifest.tables.empty() &&
        p.manifest.assets.empty() && p.manifest.assets_folder.empty() && p.manifest.strings.empty() && p.cars.empty() &&
        p.parts.empty() && p.part_edits.empty()) {
      p.notes.push_back("its manifest names no content (Build, BuildCrs, Tables, Asset, Assets, Strings, Car, Parts or Wheels)");
    }
    auto scan = [&](const std::filesystem::path& dir, const char* master, bool crs, overlay::FolderScan& out,
                    std::string& guest) {
      if (dir.empty()) {
        return;
      }
      out = overlay::ScanArchiveFolder(dir, master, "ADDON_DATA/" + name + "/" + GenericUtf8(dir.lexically_relative(p.folder)), crs);
      guest = GuestFolder(addon_data, dir);
      if (guest.empty() && !out.files.empty()) {
        p.errors.push_back("its archive folder's path isn't ASCII (the game's paths are): " + GenericUtf8(dir));
      }
      for (const std::string& w : out.warnings) {
        p.notes.push_back(w);
      }
    };
    scan(p.build_dir, "BUILD", false, p.build, p.build_guest);
    scan(p.build_crs_dir, "BUILD_CRS", true, p.build_crs, p.build_crs_guest);
    ReadNewFiles(p, addon_data);
    ReadNewStrings(p);
    found.push_back(std::move(p));
  }
  std::sort(found.begin(), found.end(), [](const Package& a, const Package& b) {
    return Upper(a.folder_name) < Upper(b.folder_name);
  });
  return found;
}

ModSet Resolve(std::vector<Package> found, const std::vector<ListEntry>& list, const TableContext& tables) {
  ModSet set;
  // The list's order, then the packages it doesn't name (folder order).
  std::vector<bool> taken(found.size(), false);
  for (const ListEntry& entry : list) {
    bool matched = false;
    for (size_t i = 0; i < found.size(); ++i) {
      if (!taken[i] && found[i].manifest.id == entry.id) {
        taken[i] = matched = true;
        found[i].enabled = entry.enabled;
        set.packages.push_back(std::move(found[i]));
        break;
      }
    }
    if (!matched && entry.enabled) {
      set.warnings.push_back(std::string(kListFile) + " enables " + entry.id + ": no package in ADDON_DATA has that Id");
    }
  }
  for (size_t i = 0; i < found.size(); ++i) {
    if (!taken[i]) {
      found[i].enabled = false;
      set.packages.push_back(std::move(found[i]));
    }
  }
  std::vector<Package>& packages = set.packages;
  const size_t count = packages.size();

  // Two folders with one Id: the later folder's doesn't load.
  for (size_t i = 0; i < count; ++i) {
    for (size_t k = 0; k < i; ++k) {
      if (packages[k].manifest.id == packages[i].manifest.id) {
        packages[i].errors.push_back("ADDON_DATA/" + packages[k].folder_name + " has the same Id (" +
                                     packages[i].manifest.id + ")");
        break;
      }
    }
  }
  for (Package& p : packages) {
    ReadTablePatches(p, tables);
  }
  // Basic checks only (John, 2026-12-12): what's plainly broken keeps the
  // package off, with the reason. A wheel's addon brand no package in
  // ADDON_DATA declares is broken; one only a package that's off declares
  // just isn't loaded (the engine logs it).
  std::set<std::string> brand_keys;
  for (const Package& p : packages) {
    for (const parts::WheelBrandDef& b : p.wheel_brands) {
      brand_keys.insert(b.key);
    }
  }
  for (Package& p : packages) {
    for (const parts::PartDef& wheel : p.parts) {
      if (!wheel.brand_key.empty() && !brand_keys.contains(wheel.brand_key)) {
        p.errors.push_back("wheel " + wheel.key + ": no package declares the brand " + wheel.brand_key);
      }
    }
  }

  auto index_of = [&](const std::string& id) -> size_t {
    for (size_t i = 0; i < count; ++i) {
      if (packages[i].manifest.id == id) {
        return i;
      }
    }
    return count;
  };
  std::vector<bool> loads(count);
  for (size_t i = 0; i < count; ++i) {
    loads[i] = packages[i].enabled && packages[i].errors.empty();
  }
  std::vector<size_t> order;
  for (bool changed = true; changed;) {
    changed = false;
    // Requirements: enabled and loading.
    for (size_t i = 0; i < count; ++i) {
      if (!loads[i]) {
        continue;
      }
      for (const std::string& id : packages[i].manifest.needs) {
        const size_t k = index_of(id);
        if (k == count || !loads[k]) {
          packages[i].errors.push_back(
              "needs " + id + (k == count ? " (not in ADDON_DATA)"
                               : !packages[k].enabled ? " (not enabled)"
                                                      : " (it doesn't load)"));
          loads[i] = false;
          changed = true;
          break;
        }
      }
    }
    // Conflicts: in list order, so of two that name each other the first gives way.
    for (size_t i = 0; i < count; ++i) {
      if (!loads[i]) {
        continue;
      }
      for (const std::string& id : packages[i].manifest.conflicts) {
        const size_t k = index_of(id);
        if (k != count && loads[k]) {
          packages[i].errors.push_back("conflicts with " + id + " (both enabled): disable one");
          loads[i] = false;
          changed = true;
          break;
        }
      }
    }
    // Car keys: of two loading packages with one key, the later in the list gives way.
    for (size_t i = 0; i < count; ++i) {
      if (!loads[i]) {
        continue;
      }
      for (size_t k = 0; k < i && loads[i]; ++k) {
        if (!loads[k]) {
          continue;
        }
        for (const cars::CarDef& mine : packages[i].cars) {
          for (const cars::CarDef& theirs : packages[k].cars) {
            if (mine.key == theirs.key && loads[i]) {
              packages[i].errors.push_back("car " + mine.key + " is also " + packages[k].manifest.id +
                                           "'s: disable one (a car key is one car)");
              loads[i] = false;
              changed = true;
            }
          }
        }
      }
    }
    if (changed) {
      continue;
    }
    // The order: the list's, each package after its Requires and After (a
    // stable topological sort: the earliest ready package next).
    order.clear();
    std::vector<bool> placed(count, false);
    for (bool progress = true; progress;) {
      progress = false;
      for (size_t i = 0; i < count; ++i) {
        if (!loads[i] || placed[i]) {
          continue;
        }
        bool ready = true;
        for (const auto* ids : {&packages[i].manifest.needs, &packages[i].manifest.after}) {
          for (const std::string& id : *ids) {
            const size_t k = index_of(id);
            if (k != count && loads[k] && !placed[k]) {
              ready = false;
            }
          }
        }
        if (ready) {
          placed[i] = true;
          order.push_back(i);
          progress = true;
          break;
        }
      }
    }
    for (size_t i = 0; i < count; ++i) {
      if (loads[i] && !placed[i]) {
        packages[i].errors.push_back("its Requires and After make a cycle with other packages");
        loads[i] = false;
        changed = true;
      }
    }
  }
  set.order = order;
  for (size_t i = 0; i < count; ++i) {
    packages[i].active = loads[i];
  }
  // Packages moved later than the list has them: which of their Requires and After did it.
  std::vector<bool> placed(count, false);
  for (size_t i : order) {
    std::string moved;
    for (const auto* ids : {&packages[i].manifest.needs, &packages[i].manifest.after}) {
      for (const std::string& id : *ids) {
        const size_t k = index_of(id);
        if (k != count && k > i && placed[k]) {
          moved += (moved.empty() ? "" : ", ") + id;
        }
      }
    }
    if (!moved.empty()) {
      packages[i].notes.push_back("loads after " + moved + " (Requires or After), later than the list has it");
    }
    placed[i] = true;
  }
  FindConflicts(set, tables);
  for (const std::string& e : AssignNewContent(set).errors) {
    set.warnings.push_back(e);
  }
  return set;
}

ModSet Load(const Paths& paths, std::vector<TableSchema>& schema, std::string& error) {
  std::vector<ListEntry> list;
  if (!ReadModList(paths.list_file, list, error)) {
    list.clear();
  }
  TableContext tables;
  std::string schema_error;
  schema.clear();
  if (ReadTableSchema(paths.schema_file, schema, schema_error)) {
    tables.schema = &schema;
    tables.tables_folder = paths.tables_folder;
  }
  return Resolve(FindPackages(paths.addon_data), list, tables);
}

std::vector<ListEntry> ListOf(const ModSet& set) {
  std::vector<ListEntry> list;
  for (const Package& p : set.packages) {
    list.push_back({p.manifest.id, p.enabled});
  }
  return list;
}

std::vector<std::string> Report(const ModSet& set) {
  std::vector<std::string> lines;
  for (const std::string& w : set.warnings) {
    lines.push_back(w);
  }
  size_t place = 0;
  for (size_t index : set.order) {
    const Package& p = set.packages[index];
    size_t files = p.build.files.size() + p.build_crs.files.size(), edits = 0;
    for (const TablePatch& t : p.table_patches) {
      edits += t.edits.size();
    }
    std::set<std::string> string_keys;
    for (const NewString& text : p.new_strings) {
      string_keys.insert(text.key);
    }
    lines.push_back(std::to_string(++place) + ". " + p.manifest.name + " " + p.manifest.version + " (" +
                    p.manifest.id + ", ADDON_DATA/" + p.folder_name + "): " + std::to_string(files) +
                    " archive files, " + std::to_string(p.new_files.size()) + " new files, " +
                    std::to_string(string_keys.size()) + " new strings, " +
                    std::to_string(p.table_patches.size()) + " table patches (" + std::to_string(edits) +
                    " values)" + (p.cars.empty() ? std::string() : ", " + std::to_string(p.cars.size()) + " cars"));
    for (const cars::CarDef& car : p.cars) {
      lines.push_back("   car " + car.key + " (base " + car.base + ")");
    }
    for (const parts::PartDef& part : p.parts) {
      lines.push_back("   " + (part.kind == parts::Kind::kFrontWheel ? "wheel " + part.key : "part " + part.car + "/" + part.key) +
                      " (" + parts::Info(part.kind).name + (part.gameplay ? ", gameplay)" : ", cosmetic)"));
    }
    if (!p.part_edits.empty()) {
      lines.push_back("   " + std::to_string(p.part_edits.size()) + " stock part changes (in the gameplay fingerprint)");
    }
    for (const std::string& n : p.notes) {
      lines.push_back("   " + n);
    }
  }
  for (const Package& p : set.packages) {
    if (p.active) {
      continue;
    }
    if (p.enabled || !p.errors.empty()) {
      lines.push_back(std::string(!p.errors.empty() ? "disabled (broken): " : "not loaded: ") + p.manifest.name +
                      " (" + p.manifest.id + ", ADDON_DATA/" + p.folder_name + ")");
      for (const std::string& e : p.errors) {
        lines.push_back("   error: " + e);
      }
    }
  }
  for (const Conflict& c : set.conflicts) {
    lines.push_back("conflict: " + c.what + ": " + c.first + " and " + c.second + " (" + c.second + " wins)");
  }
  return lines;
}

std::optional<uint32_t> NewContent::FileId(const std::string& key) const {
  for (const AssignedFile& f : files) {
    if (f.file.key == key) {
      return f.id;
    }
  }
  return std::nullopt;
}

std::optional<uint32_t> NewContent::StringId(const std::string& key) const {
  for (const AssignedString& s : strings) {
    if (s.key == key) {
      return s.id;
    }
  }
  return std::nullopt;
}

NewContent AssignNewContent(const ModSet& set) {
  NewContent content;
  // Each key's first package (its place) and what the last one gives.
  struct FilePlace {
    std::string owner;
    size_t package = 0;
    const NewFile* file = nullptr;
  };
  struct TextPlace {
    std::string owner;
    std::map<std::string, std::u16string> texts;
  };
  std::map<std::string, FilePlace> files;
  std::map<std::string, TextPlace> texts;
  for (size_t index : set.order) {
    const Package& p = set.packages[index];
    for (const NewFile& f : p.new_files) {
      FilePlace& place = files.try_emplace(f.key, FilePlace{p.manifest.id}).first->second;
      place.package = index;
      place.file = &f;
    }
    for (const NewString& s : p.new_strings) {
      texts.try_emplace(s.key, TextPlace{p.manifest.id, {}}).first->second.texts[s.language] = s.text;
    }
  }
  // By place, then key.
  std::vector<std::pair<std::string, std::string>> file_order, text_order;
  for (const auto& [key, place] : files) {
    file_order.push_back({place.owner, key});
  }
  for (const auto& [key, place] : texts) {
    text_order.push_back({place.owner, key});
  }
  std::sort(file_order.begin(), file_order.end());
  std::sort(text_order.begin(), text_order.end());
  uint32_t id = kFirstNewFileId;
  for (const auto& [owner, key] : file_order) {
    const FilePlace& place = files[key];
    content.files.push_back({id++, place.package, *place.file});
  }
  id = kFirstNewStringId;
  for (const auto& [owner, key] : text_order) {
    if (id >= kStringIdEnd) {
      content.errors.push_back("text " + key + " (" + owner + ") has no string id: there are " +
                               std::to_string(kStringIdEnd - kFirstNewStringId) + " for new text");
      continue;
    }
    content.strings.push_back({key, id++, std::move(texts[key].texts)});
  }
  return content;
}

std::u16string StringText(const AssignedString& string, const std::string& language) {
  for (const std::string& code : {Upper(language), std::string("EN")}) {
    if (const auto it = string.texts.find(code); it != string.texts.end()) {
      return it->second;
    }
  }
  return std::u16string(string.key.begin(), string.key.end());
}

std::vector<std::string> NewContentLines(const ModSet& set, const NewContent& content, size_t package) {
  std::vector<std::string> lines;
  const Package& p = set.packages[package];
  for (const NewFile& f : p.new_files) {
    const auto id = content.FileId(f.key);
    const bool served = std::any_of(content.files.begin(), content.files.end(), [&](const AssignedFile& a) {
      return a.package == package && a.file.key == f.key;
    });
    lines.push_back("new file " + f.key + ": " + (id ? "id " + std::to_string(*id) : std::string("no id")) + ", " +
                    f.relative + " (" + std::to_string(f.size) + " bytes)" + (f.gameplay ? ", gameplay" : "") +
                    (served || !id ? "" : "; a later package's is served"));
  }
  std::map<std::string, std::string> languages;  // key -> its languages here
  for (const NewString& s : p.new_strings) {
    std::string& list = languages[s.key];
    list += (list.empty() ? "" : ", ") + s.language;
  }
  for (const auto& [key, list] : languages) {
    const auto id = content.StringId(key);
    lines.push_back("text " + key + ": " + (id ? "id " + std::to_string(*id) : std::string("no id")) + " (" + list + ")");
  }
  return lines;
}

bool GameplayArchiveId(uint32_t id) {
  return (id >= 72 && id <= 96) || (id >= overlay::kBuildCount && id < overlay::kBuildCount + overlay::kBuildCrsCount);
}

std::vector<uint32_t> LanguageIds(const std::filesystem::path& addon_data) {
  std::set<uint32_t> ids;
  std::string text;
  if (!xml::ReadFile(addon_data / "ADDON.xml", text)) {
    return {};
  }
  auto add_flat = [&](const std::filesystem::path& dir) {
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
      const auto name = overlay::AsciiName(it->path());
      const std::string extension = Upper(it->path().extension().string());
      if (it->is_regular_file(ec) && name && extension != ".XML" && extension != ".DDS") {
        if (const auto id = overlay::ParseId(*name, false, true)) {
          ids.insert(*id);
        }
      }
    }
  };
  for (const xml::Element& e : xml::Elements(text, "Language")) {
    if (const std::string path = xml::Attribute(e.head, "Path"); !path.empty()) {
      add_flat(overlay::Resolve(addon_data, path));
    }
  }
  for (const xml::Element& e : xml::Elements(text, "Font")) {
    if (const std::string path = xml::Attribute(e.head, "Path"); !path.empty()) {
      const std::filesystem::path dir = overlay::Resolve(addon_data, path);
      if (!dir.empty()) {
        add_flat(overlay::Resolve(dir, "SDF/TYPEFACE"));
        add_flat(overlay::Resolve(dir, "SD/TYPEFACE"));
      }
    }
  }
  return {ids.begin(), ids.end()};
}

std::vector<std::string> CheckContents(const Package& p, const InstallManifest* install,
                                       const std::vector<uint32_t>& language_ids,
                                       const std::vector<TableSchema>* schema) {
  std::vector<std::string> lines;
  std::set<std::string> disc_sha1, installed;
  for (const std::span<const DiscFileHash> list : {std::span<const DiscFileHash>(kSbxDiscFiles),
                                                   std::span<const DiscFileHash>(kItcDiscFiles)}) {
    for (const DiscFileHash& f : list) {
      disc_sha1.emplace(f.sha1);
    }
  }
  if (install) {
    for (const InstalledFile& f : install->files) {
      installed.insert(f.hash);
    }
  }
  auto check_file = [&](const std::filesystem::path& file, const std::string& shown) {
    std::ifstream in(file, std::ios::binary);
    Sha1 sha1;
    ContentHash content;
    std::vector<uint8_t> buffer(1 << 20);
    while (in) {
      in.read(reinterpret_cast<char*>(buffer.data()), std::streamsize(buffer.size()));
      const std::span<const uint8_t> got(buffer.data(), size_t(in.gcount()));
      sha1.Update(got);
      content.Update(got);
    }
    if (disc_sha1.count(ToHex(sha1.Finish()))) {
      lines.push_back(shown + ": a file of the disc as it is (don't ship the game's files)");
    } else if (installed.count(ToHex(content.Finish()))) {
      lines.push_back(shown + ": the same as a file the install has (don't ship the game's files)");
    }
  };
  for (const overlay::FolderScan* scan : {&p.build, &p.build_crs}) {
    for (const overlay::ArchiveFile& f : scan->files) {
      check_file(f.file, "ADDON_DATA/" + p.folder_name + "/" + GenericUtf8(f.file.lexically_relative(p.folder)));
      if (std::binary_search(language_ids.begin(), language_ids.end(), f.id)) {
        lines.push_back("ADDON_DATA/" + p.folder_name + "/" + GenericUtf8(f.file.lexically_relative(p.folder)) +
                        ": id " + std::to_string(f.id) + " is a language's (ADDON.xml): the language folders serve it, "
                        "this file is ignored");
      }
    }
  }
  for (const NewFile& f : p.new_files) {
    check_file(f.file, "ADDON_DATA/" + p.folder_name + "/" + f.relative);
  }
  if (!p.tables_dir.empty()) {
    std::error_code ec;
    for (std::filesystem::directory_iterator it(p.tables_dir, ec), end; !ec && it != end; it.increment(ec)) {
      if (!it->is_regular_file(ec)) {
        continue;
      }
      const std::string shown = "ADDON_DATA/" + p.folder_name + "/" + p.manifest.tables + "/" + Utf8(it->path().filename());
      std::string text;
      xml::ReadFile(it->path(), text);
      if (IsTableDump(text)) {
        lines.push_back(shown + ": a whole dumped table: a patch lists only the values it changes");
      }
      check_file(it->path(), shown);
    }
  }
  if (schema) {
    for (const TablePatch& patch : p.table_patches) {
      for (const TableSchema& t : *schema) {
        if (t.name == patch.table && PatchSetsEverything(t, patch)) {
          lines.push_back(patch.file + ": sets every value of " + t.name + ": patch only the values that change");
        }
      }
    }
  }
  return lines;
}

}  // namespace launcher::mods
