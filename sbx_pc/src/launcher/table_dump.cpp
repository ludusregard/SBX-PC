#include "launcher/table_dump.h"

#include "launcher/game_data.h"
#include "launcher/hashing.h"
#include "launcher/manifests.h"
#include "launcher/paths.h"
#include "launcher/xml.h"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

namespace launcher {

namespace {

std::vector<TableSchema> g_schema;

size_t TypeSize(const std::string& type) {
  if (type == "u8" || type == "s8") return 1;
  if (type == "u16" || type == "s16") return 2;
  if (type == "u32" || type == "s32" || type == "f32") return 4;
  return 0;
}

bool Signed(const std::string& type) { return type[0] == 's'; }

uint32_t Number(const std::string& text, int base) {
  return text.empty() ? 0 : uint32_t(std::stoul(text, nullptr, base));
}

uint32_t Load(const uint8_t* p, size_t size, bool little) {
  uint32_t v = 0;
  for (size_t i = 0; i < size; ++i) {
    v = v << 8 | p[little ? size - 1 - i : i];
  }
  return v;
}

void Store(uint8_t* p, size_t size, bool little, uint32_t v) {
  for (size_t i = 0; i < size; ++i) {
    p[little ? i : size - 1 - i] = uint8_t(v >> (8 * i));
  }
}

std::string Hex(uint32_t v, size_t size) {
  char text[16];
  std::snprintf(text, sizeof(text), "0x%0*X", int(size * 2), v);
  return text;
}

// A field's value as written: decimal (floats as the shortest text that reads
// back to the same bits, else their bits in hex), or hex with Format="hex".
std::string Value(uint32_t v, const TableField& f) {
  const size_t size = TypeSize(f.type);
  char text[48];
  if (f.type == "f32") {
    // The shortest text that reads back to the same float; NaNs as their bits.
    const float value = std::bit_cast<float>(v);
    const auto written = std::to_chars(text, text + sizeof(text), value);
    float back = 0;
    const auto read = std::from_chars(text, written.ptr, back);
    const bool same = read.ec == std::errc() && std::bit_cast<uint32_t>(back) == v;
    return same ? std::string(text, written.ptr) : Hex(v, 4);
  }
  if (f.hex) {
    return Hex(v, size);
  }
  if (Signed(f.type)) {
    const int shift = int(32 - 8 * size);
    std::snprintf(text, sizeof(text), "%d", int32_t(v << shift) >> shift);
  } else {
    std::snprintf(text, sizeof(text), "%u", v);
  }
  return text;
}

// One value of a field's type: decimal (signed or not) or 0x hex; floats also
// as decimal, or 0x hex for their bits.
bool ParseValue(const std::string& text, const TableField& f, uint32_t& v) {
  const size_t size = TypeSize(f.type);
  const char* begin = text.c_str();
  char* end = nullptr;
  errno = 0;
  const bool hex = text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
  if (f.type == "f32" && !hex) {
    float value = 0;
    const auto read = std::from_chars(begin, begin + text.size(), value);
    v = std::bit_cast<uint32_t>(value);
    return read.ec == std::errc() && read.ptr == begin + text.size();
  }
  int64_t n = 0;
  if (hex) {
    n = int64_t(std::strtoull(begin + 2, &end, 16));
    if (end == begin + 2) {
      return false;
    }
  } else {
    n = std::strtoll(begin, &end, 10);
  }
  if (end == begin || *end != '\0' || errno == ERANGE) {
    return false;
  }
  // Signed or unsigned, as long as it fits the field's width.
  const int64_t most = (int64_t(1) << (8 * size)) - 1;
  const int64_t least = -(int64_t(1) << (8 * size - 1));
  if (n > most || n < least) {
    return false;
  }
  v = uint32_t(uint64_t(n) & uint64_t(most));
  return true;
}

int HexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

const ImageSection* SectionAt(const ImageMap& map, uint32_t address, size_t size) {
  for (const ImageSection& s : map.sections) {
    if (address >= s.start && uint64_t(address - s.start) + size <= s.size) {
      return &s;
    }
  }
  return nullptr;
}

std::filesystem::path ContentFile(const std::filesystem::path& game_folder, const std::string& content,
                                  const std::string& path) {
  return game_folder / PathFromUtf8(content) / PathFromUtf8(path);
}

bool ReadAll(const std::filesystem::path& path, std::vector<uint8_t>& data) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return false;
  }
  data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !in.bad();
}

std::string HashOf(std::span<const uint8_t> data) {
  ContentHash hash;
  hash.Update(data);
  return ToHex(hash.Finish());
}

}  // namespace

uint32_t TableSchema::Address(std::string_view build) const {
  for (const auto& [id, address] : addresses) {
    if (id == build) {
      return address;
    }
  }
  return 0;
}

bool ParseTableSchema(const std::string& text, std::vector<TableSchema>& tables, std::string& error) {
  tables.clear();
  const std::vector<xml::Element> root = xml::Elements(text, "Tables");
  const std::string endian = root.empty() ? "" : xml::Attribute(root[0].head, "Endian");
  try {
    for (const xml::Element& t : xml::Elements(text, "Table")) {
      TableSchema s;
      s.name = xml::Attribute(t.head, "Name");
      s.size = Number(xml::Attribute(t.head, "Size"), 10);
      s.count = Number(xml::Attribute(t.head, "Count"), 10);
      s.stride = Number(xml::Attribute(t.head, "Stride"), 10);
      std::string order = xml::Attribute(t.head, "Endian");
      if (order.empty()) {
        order = endian;
      }
      if (!order.empty() && order != "big" && order != "little") {
        error = "table " + s.name + ": Endian is big or little";
        return false;
      }
      s.little_endian = order == "little";
      for (const xml::Element& b : xml::Elements(t.body, "Build")) {
        s.addresses.emplace_back(xml::Attribute(b.head, "Id"), Number(xml::Attribute(b.head, "Address"), 16));
      }
      for (const xml::Element& f : xml::Elements(t.body, "Field")) {
        TableField field{xml::Attribute(f.head, "Name"), Number(xml::Attribute(f.head, "Offset"), 10),
                         xml::Attribute(f.head, "Type"), 1, xml::Attribute(f.head, "Format") == "hex"};
        if (const std::string c = xml::Attribute(f.head, "Count"); !c.empty()) {
          field.count = Number(c, 10);
        }
        if (!TypeSize(field.type) || field.name.empty() || field.count == 0 ||
            field.offset + TypeSize(field.type) * field.count > s.stride) {
          error = "table " + s.name + ": bad field " + field.name;
          return false;
        }
        for (const TableField& other : s.fields) {
          if (other.name == field.name) {
            error = "table " + s.name + ": two fields named " + field.name;
            return false;
          }
        }
        s.fields.push_back(field);
      }
      if (s.name.empty() || (s.fields.empty() ? s.size == 0 : s.count == 0)) {
        error = "table " + s.name + ": needs a name and a size (or rows of fields)";
        return false;
      }
      for (const TableSchema& other : tables) {
        if (other.name == s.name) {
          error = "two tables named " + s.name;
          return false;
        }
      }
      tables.push_back(std::move(s));
    }
  } catch (...) {
    error = "a table's number doesn't read";
    return false;
  }
  return true;
}

bool ReadTableSchema(const std::filesystem::path& file, std::vector<TableSchema>& tables, std::string& error) {
  error.clear();
  tables.clear();
  std::string text;
  if (!xml::ReadFile(file, text)) {
    return false;
  }
  if (!ParseTableSchema(text, tables, error)) {
    error = Utf8(file) + ": " + error;
    return false;
  }
  return true;
}

std::string WriteTable(const TableSchema& t, std::string_view build, uint32_t address,
                       std::span<const uint8_t> bytes) {
  char hex_address[12];
  std::snprintf(hex_address, sizeof(hex_address), "%08X", address);
  std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
  xml += "<Table" + xml::Attr("Name", t.name) + xml::Attr("Build", std::string(build)) +
         xml::Attr("Address", hex_address);
  if (!t.typed()) {
    xml += xml::Attr("Size", std::to_string(t.size)) + ">\n";
    for (uint32_t at = 0; at < t.size; at += 32) {
      xml += "  <Bytes>";
      for (uint32_t i = at; i < std::min(t.size, at + 32); ++i) {
        char hex[3];
        std::snprintf(hex, sizeof(hex), "%02X", bytes[i]);
        xml += hex;
      }
      xml += "</Bytes>\n";
    }
  } else {
    xml += xml::Attr("Count", std::to_string(t.count)) + ">\n";
    for (uint32_t row = 0; row < t.count; ++row) {
      xml += "  <Row";
      for (const TableField& f : t.fields) {
        const size_t size = TypeSize(f.type);
        std::string value;
        for (uint32_t i = 0; i < f.count; ++i) {
          const uint8_t* p = bytes.data() + row * t.stride + f.offset + i * size;
          value += (i ? " " : "") + Value(Load(p, size, t.little_endian), f);
        }
        xml += xml::Attr(f.name, value);
      }
      xml += " />\n";
    }
  }
  xml += "</Table>\n";
  return xml;
}

bool ReadTable(const TableSchema& t, const std::string& text, std::span<uint8_t> bytes, std::string& error) {
  if (bytes.size() != t.Bytes()) {
    error = "the table's bytes are the wrong size";
    return false;
  }
  const std::vector<xml::Element> head = xml::Elements(text, "Table");
  if (head.empty() || xml::Attribute(head[0].head, "Name") != t.name) {
    error = "not the table " + t.name;
    return false;
  }
  if (!t.typed()) {
    std::vector<uint8_t> raw;
    for (const xml::Element& line : xml::Elements(head[0].body, "Bytes")) {
      for (size_t i = 0; i + 1 < line.body.size(); i += 2) {
        const int hi = HexDigit(line.body[i]), lo = HexDigit(line.body[i + 1]);
        if (hi < 0 || lo < 0) {
          error = "a <Bytes> line doesn't read";
          return false;
        }
        raw.push_back(uint8_t(hi << 4 | lo));
      }
      if (line.body.size() % 2) {
        error = "a <Bytes> line has an odd number of digits";
        return false;
      }
    }
    if (raw.size() != t.size) {
      error = "has " + std::to_string(raw.size()) + " bytes, the schema " + std::to_string(t.size);
      return false;
    }
    std::copy(raw.begin(), raw.end(), bytes.begin());
    return true;
  }
  const std::vector<xml::Element> rows = xml::Elements(head[0].body, "Row");
  if (rows.size() != t.count) {
    error = "has " + std::to_string(rows.size()) + " rows, the schema " + std::to_string(t.count);
    return false;
  }
  for (uint32_t row = 0; row < t.count; ++row) {
    for (const TableField& f : t.fields) {
      const std::string text_value = xml::Attribute(rows[row].head, f.name);
      if (text_value.empty()) {
        continue;  // left out: the image's value
      }
      std::istringstream in(text_value);
      std::string word;
      uint32_t i = 0;
      const size_t size = TypeSize(f.type);
      for (; in >> word; ++i) {
        uint32_t v = 0;
        if (i >= f.count || !ParseValue(word, f, v)) {
          error = "row " + std::to_string(row) + ", " + f.name + ": \"" + text_value + "\" doesn't read as " +
                  std::to_string(f.count) + " " + f.type;
          return false;
        }
        Store(bytes.data() + row * t.stride + f.offset + i * size, size, t.little_endian, v);
      }
      if (i != f.count) {
        error = "row " + std::to_string(row) + ", " + f.name + ": " + std::to_string(i) + " values, the schema " +
                std::to_string(f.count);
        return false;
      }
    }
  }
  return true;
}

bool ReadImageBytes(const ImageMap& map, uint32_t address, std::span<uint8_t> out) {
  const ImageSection* s = SectionAt(map, address, out.size());
  if (!s) {
    return false;
  }
  const size_t offset = address - s->start;
  for (size_t i = 0; i < out.size(); ++i) {
    out[i] = offset + i < s->bytes.size() ? s->bytes[offset + i] : 0;
  }
  return true;
}

bool WriteImageBytes(ImageMap& map, uint32_t address, std::span<const uint8_t> bytes) {
  ImageSection* s = const_cast<ImageSection*>(SectionAt(map, address, bytes.size()));
  if (!s) {
    return false;
  }
  const size_t offset = address - s->start;
  if (s->bytes.size() < offset + bytes.size()) {
    s->bytes.resize(offset + bytes.size(), 0);  // past the stored bytes: zeros until now
  }
  std::copy(bytes.begin(), bytes.end(), s->bytes.begin() + ptrdiff_t(offset));
  return true;
}

void SetTableSchema(std::vector<TableSchema> tables) { g_schema = std::move(tables); }

bool LoadTableSchema(const std::filesystem::path& game_folder, std::string& error) {
  std::vector<TableSchema> tables;
  if (!ReadTableSchema(game_folder / "TABLES.xml", tables, error) && !error.empty()) {
    return false;
  }
  g_schema = std::move(tables);
  return true;
}

bool DumpTables(const XexImage& image, std::string_view build, const std::string& folder,
                std::vector<WrittenFile>& out, std::string& error) {
  for (const TableSchema& t : g_schema) {
    const uint32_t address = t.Address(build);
    if (!address) {
      continue;
    }
    if (!image.Contains(address, t.Bytes())) {
      error = "table " + t.name + " isn't in the executable at " + std::to_string(address);
      return false;
    }
    const std::string xml =
        WriteTable(t, build, address, {image.data.data() + (address - image.base), t.Bytes()});
    out.push_back({folder + "/" + t.name + ".xml", std::vector<uint8_t>(xml.begin(), xml.end()), ""});
  }
  return true;
}

bool RedumpTables(const std::filesystem::path& game_folder, const std::string& content, bool overwrite_edited,
                  TableRedump& result, std::string& error) {
  if (!ReadTableSchema(game_folder / "TABLES.xml", g_schema, error)) {
    if (error.empty()) {
      error = "no TABLES.xml in " + Utf8(game_folder) + " (it ships with the engine)";
    }
    return false;
  }
  const std::filesystem::path manifest_path = game_folder / "install.xml";
  InstallManifest manifest;
  if (!ReadInstallManifest(manifest_path, manifest, error)) {
    return false;
  }
  std::vector<uint8_t> image_file;
  const auto image_path = ContentFile(game_folder, content, std::string(kImageMapFile));
  if (!ReadAll(image_path, image_file)) {
    error = "can't read " + Utf8(image_path) + " (install the game first)";
    return false;
  }
  ImageMap map;
  if (!ReadImageMap(image_file, map, error)) {
    error = Utf8(image_path) + ": " + error;
    return false;
  }
  std::vector<WrittenFile> made;
  if (!DumpTables(FlatImage(map), kImageBuild, std::string(kImageTablesFolder), made, error)) {
    return false;
  }
  // The tables come with the image map: listed under its disc.
  const InstalledFile* image_entry = manifest.FindFile(std::string(kImageMapFile));
  const std::string source = image_entry ? image_entry->source : std::string(kImageBuild);
  for (const WrittenFile& file : made) {
    const auto path = ContentFile(game_folder, content, file.path);
    const InstalledFile* listed = manifest.FindFile(file.path);
    std::vector<uint8_t> current;
    if (!overwrite_edited && ReadAll(path, current) && current != file.data &&
        (!listed || HashOf(current) != listed->hash)) {
      result.kept.push_back(file.path);
      continue;
    }
    if (!xml::WriteFile(path, std::string(file.data.begin(), file.data.end()), error)) {
      return false;
    }
    InstalledFile entry{file.path, file.data.size(), HashOf(file.data), source, std::string(kImageGroup)};
    if (InstalledFile* existing = manifest.FindFile(entry.path)) {
      *existing = std::move(entry);
    } else {
      manifest.files.push_back(std::move(entry));
    }
    result.written.push_back(file.path);
  }
  return xml::WriteFile(manifest_path, WriteInstallManifest(manifest), error);
}

std::vector<std::string> UndumpedTables(const std::filesystem::path& game_folder) {
  std::vector<TableSchema> tables;
  std::string error;
  InstallManifest manifest;
  std::vector<std::string> missing;
  if (!ReadTableSchema(game_folder / "TABLES.xml", tables, error) ||
      !ReadInstallManifest(game_folder / "install.xml", manifest, error) ||
      !manifest.FindFile(std::string(kImageMapFile))) {
    return missing;  // nothing to say without a schema or an installed image map
  }
  for (const TableSchema& t : tables) {
    const std::string path = std::string(kImageTablesFolder) + "/" + t.name + ".xml";
    if (t.Address(kImageBuild) && !manifest.FindFile(path)) {
      missing.push_back(path);
    }
  }
  return missing;
}

}  // namespace launcher
