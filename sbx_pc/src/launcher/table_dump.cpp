#include "launcher/table_dump.h"

#include "launcher/engine_tables.h"
#include "launcher/game_data.h"
#include "launcher/hashing.h"
#include "launcher/manifests.h"
#include "launcher/paths.h"
#include "launcher/xml.h"

#include <algorithm>
#include <bit>
#include <cctype>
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
TableKeys g_keys;

size_t TypeSize(const std::string& type) {
  if (type == "u8" || type == "s8") return 1;
  if (type == "u16" || type == "s16") return 2;
  if (type == "u32" || type == "s32" || type == "f32" || type == "ptr") return 4;
  if (type == "u64" || type == "f64") return 8;
  return 0;
}

bool TextType(const std::string& type) { return type == "ascii" || type == "utf16"; }

bool Signed(const std::string& type) { return type[0] == 's'; }

uint32_t Number(const std::string& text, int base) {
  return text.empty() ? 0 : uint32_t(std::stoul(text, nullptr, base));
}

// A <Delta> (table_dump.h, "Other builds"); false when it doesn't read.
bool ParseDelta(const std::string& head, TableDelta& d) {
  d.offset = Number(xml::Attribute(head, "Offset"), 10);
  const std::string bytes = xml::Attribute(head, "Bytes");
  if (!bytes.empty()) {
    if (bytes.size() % 2) {
      return false;
    }
    for (size_t i = 0; i < bytes.size(); i += 2) {
      d.values.push_back(std::stoul(bytes.substr(i, 2), nullptr, 16));
    }
    return true;
  }
  d.size = uint32_t(TypeSize(xml::Attribute(head, "Type")));
  const std::string stride = xml::Attribute(head, "Stride");
  d.stride = stride.empty() ? d.size : Number(stride, 10);
  std::istringstream values(xml::Attribute(head, "Values"));
  for (std::string token; values >> token;) {
    const size_t star = token.find('*');
    const uint64_t v = uint64_t(std::stoll(token.substr(0, star)));
    const size_t n = star == std::string::npos ? 1 : std::stoul(token.substr(star + 1));
    d.values.insert(d.values.end(), n, v);
  }
  return d.size != 0 && d.stride != 0 && !d.values.empty();
}

uint64_t Load(const uint8_t* p, size_t size, bool little) {
  uint64_t v = 0;
  for (size_t i = 0; i < size; ++i) {
    v = v << 8 | p[little ? size - 1 - i : i];
  }
  return v;
}

void Store(uint8_t* p, size_t size, bool little, uint64_t v) {
  for (size_t i = 0; i < size; ++i) {
    p[little ? i : size - 1 - i] = uint8_t(v >> (8 * i));
  }
}

std::string Hex(uint64_t v, size_t size) {
  char text[24];
  std::snprintf(text, sizeof(text), "0x%0*llX", int(size * 2), static_cast<unsigned long long>(v));
  return text;
}

// The shortest text that reads back to the same bits; NaNs as their bits.
template <typename Float, typename Bits>
std::string FloatText(Bits v) {
  char text[48];
  const Float value = std::bit_cast<Float>(v);
  const auto written = std::to_chars(text, text + sizeof(text), value);
  Float back = 0;
  const auto read = std::from_chars(text, written.ptr, back);
  const bool same = read.ec == std::errc() && std::bit_cast<Bits>(back) == v;
  return same ? std::string(text, written.ptr) : Hex(v, sizeof(Bits));
}

// A number's value as written: decimal (floats as FloatText), or hex with
// Format="hex". ptr values are written by the caller.
std::string Value(uint64_t v, const TableField& f) {
  const size_t size = TypeSize(f.type);
  char text[48];
  if (f.type == "f32") {
    return FloatText<float>(uint32_t(v));
  }
  if (f.type == "f64") {
    return FloatText<double>(v);
  }
  if (f.hex) {
    return Hex(v, size);
  }
  if (Signed(f.type)) {
    const int shift = int(64 - 8 * size);
    std::snprintf(text, sizeof(text), "%lld", static_cast<long long>(int64_t(v << shift) >> shift));
  } else {
    std::snprintf(text, sizeof(text), "%llu", static_cast<unsigned long long>(v));
  }
  return text;
}

// One number of a field's type: decimal (signed or not) or 0x hex; floats also
// as decimal, or 0x hex for their bits.
bool ParseValue(const std::string& text, const TableField& f, uint64_t& v) {
  const size_t size = TypeSize(f.type);
  const char* begin = text.c_str();
  char* end = nullptr;
  errno = 0;
  const bool hex = text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
  if ((f.type == "f32" || f.type == "f64") && !hex) {
    if (f.type == "f64") {
      double value = 0;
      const auto read = std::from_chars(begin, begin + text.size(), value);
      v = std::bit_cast<uint64_t>(value);
      return read.ec == std::errc() && read.ptr == begin + text.size();
    }
    float value = 0;
    const auto read = std::from_chars(begin, begin + text.size(), value);
    v = std::bit_cast<uint32_t>(value);
    return read.ec == std::errc() && read.ptr == begin + text.size();
  }
  if (hex) {
    const uint64_t n = std::strtoull(begin + 2, &end, 16);
    if (end == begin + 2 || *end != '\0' || errno == ERANGE || (size < 8 && n >> (8 * size) != 0)) {
      return false;
    }
    v = n;
    return true;
  }
  if (size == 8) {
    // Unsigned, or negative for a signed reading of the bits.
    if (text[0] == '-') {
      const int64_t n = std::strtoll(begin, &end, 10);
      v = uint64_t(n);
    } else {
      v = std::strtoull(begin, &end, 10);
    }
    return end != begin && *end == '\0' && errno != ERANGE;
  }
  const int64_t n = std::strtoll(begin, &end, 10);
  if (end == begin || *end != '\0' || errno == ERANGE) {
    return false;
  }
  // Signed or unsigned, as long as it fits the field's width.
  const int64_t most = (int64_t(1) << (8 * size)) - 1;
  const int64_t least = -(int64_t(1) << (8 * size - 1));
  if (n > most || n < least) {
    return false;
  }
  v = uint64_t(n) & uint64_t(most);
  return true;
}

int HexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

// --- Text ------------------------------------------------------------------

void AppendUtf8(std::string& out, uint32_t c) {
  if (c < 0x80) {
    out += char(c);
  } else if (c < 0x800) {
    out += char(0xC0 | c >> 6);
    out += char(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    out += char(0xE0 | c >> 12);
    out += char(0x80 | (c >> 6 & 0x3F));
    out += char(0x80 | (c & 0x3F));
  } else {
    out += char(0xF0 | c >> 18);
    out += char(0x80 | (c >> 12 & 0x3F));
    out += char(0x80 | (c >> 6 & 0x3F));
    out += char(0x80 | (c & 0x3F));
  }
}

// ascii: one byte a character; utf16: one code unit (2 bytes, the table's
// order). The text as written in a file.
std::string TextOf(std::span<const uint8_t> raw, bool utf16, bool little) {
  std::string out;
  char escape[8];
  if (!utf16) {
    for (uint8_t b : raw) {
      if (b == '\\') {
        out += "\\\\";
      } else if (b >= 0x20 && b < 0x7F) {
        out += char(b);
      } else {
        std::snprintf(escape, sizeof(escape), "\\x%02X", b);
        out += escape;
      }
    }
    return out;
  }
  const size_t units = raw.size() / 2;
  for (size_t i = 0; i < units; ++i) {
    const uint32_t c = uint32_t(Load(raw.data() + i * 2, 2, little));
    const uint32_t next = i + 1 < units ? uint32_t(Load(raw.data() + i * 2 + 2, 2, little)) : 0;
    if (c >= 0xD800 && c < 0xDC00 && next >= 0xDC00 && next < 0xE000) {
      AppendUtf8(out, 0x10000 + ((c - 0xD800) << 10) + (next - 0xDC00));
      ++i;
    } else if (c == '\\') {
      out += "\\\\";
    } else if (c < 0x20 || c == 0x7F || (c >= 0xD800 && c < 0xE000)) {
      std::snprintf(escape, sizeof(escape), "\\u%04X", c);
      out += escape;
    } else {
      AppendUtf8(out, c);
    }
  }
  return out;
}

// The bytes of a file's text (TextOf's form). False when an escape or the
// UTF-8 doesn't read, or an ascii character is outside 0x20-0x7E.
bool TextBytes(const std::string& text, bool utf16, bool little, std::vector<uint8_t>& out) {
  out.clear();
  auto unit = [&](uint32_t c) {
    uint8_t b[2];
    Store(b, 2, little, c);
    out.push_back(b[0]);
    out.push_back(b[1]);
  };
  for (size_t i = 0; i < text.size();) {
    const uint8_t c = uint8_t(text[i]);
    if (c == '\\') {
      if (i + 1 >= text.size()) {
        return false;
      }
      const char kind = text[i + 1];
      if (kind == '\\') {
        utf16 ? unit('\\') : out.push_back('\\');
        i += 2;
        continue;
      }
      const size_t digits = kind == 'x' && !utf16 ? 2 : kind == 'u' && utf16 ? 4 : 0;
      if (digits == 0 || i + 2 + digits > text.size()) {
        return false;
      }
      uint32_t v = 0;
      for (size_t k = 0; k < digits; ++k) {
        const int d = HexDigit(text[i + 2 + k]);
        if (d < 0) {
          return false;
        }
        v = v << 4 | uint32_t(d);
      }
      utf16 ? unit(v) : out.push_back(uint8_t(v));
      i += 2 + digits;
      continue;
    }
    if (!utf16) {
      if (c < 0x20 || c >= 0x7F) {
        return false;
      }
      out.push_back(c);
      ++i;
      continue;
    }
    // One UTF-8 character.
    const size_t n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
    if (n == 0 || i + n > text.size()) {
      return false;
    }
    uint32_t v = n == 1 ? c : n == 2 ? c & 0x1F : n == 3 ? c & 0x0F : c & 0x07;
    for (size_t k = 1; k < n; ++k) {
      const uint8_t t = uint8_t(text[i + k]);
      if ((t & 0xC0) != 0x80) {
        return false;
      }
      v = v << 6 | (t & 0x3F);
    }
    if (v >= 0x10000) {
      v -= 0x10000;
      unit(0xD800 + (v >> 10));
      unit(0xDC00 + (v & 0x3FF));
    } else {
      unit(v);
    }
    i += n;
  }
  return true;
}

// A fixed text field's text: its bytes up to the last non-zero character.
std::string FixedText(std::span<const uint8_t> raw, bool utf16, bool little) {
  const size_t unit = utf16 ? 2 : 1;
  size_t end = raw.size() / unit * unit;
  while (end >= unit && std::all_of(raw.begin() + ptrdiff_t(end - unit), raw.begin() + ptrdiff_t(end),
                                    [](uint8_t b) { return b == 0; })) {
    end -= unit;
  }
  return TextOf(raw.subspan(0, end), utf16, little);
}

uint32_t AlignUp(uint32_t v, uint32_t to) { return (v + to - 1) / to * to; }

// --- Values ----------------------------------------------------------------

// A field's text in a file: its values, space-separated.
std::string FieldText(const TableSchema& t, const TableField& f, const uint8_t* p, const TableLinks* links) {
  if (f.text()) {
    return FixedText({p, f.size}, f.type == "utf16", t.little_endian);
  }
  const size_t size = TypeSize(f.type);
  std::string value;
  for (uint32_t i = 0; i < f.count; ++i) {
    const uint64_t v = Load(p + i * size, size, t.little_endian);
    std::string one;
    if (f.type == "ptr") {
      one = links ? links->Name(uint32_t(v)) : v == 0 ? "0" : Hex(v, 4);
    } else {
      one = Value(v, f);
    }
    value += (i ? " " : "") + one;
  }
  return value;
}

// A field's text from a file written over its bytes at `p`.
bool ReadField(const TableSchema& t, const TableField& f, const std::string& text, uint8_t* p,
               const TableLinks* links, std::string& error) {
  if (f.text()) {
    std::vector<uint8_t> raw;
    if (!TextBytes(text, f.type == "utf16", t.little_endian, raw) || raw.size() > f.size) {
      error = f.name + ": \"" + text + "\" doesn't read as text of at most " + std::to_string(f.size) + " bytes";
      return false;
    }
    std::memset(p, 0, f.size);
    std::copy(raw.begin(), raw.end(), p);
    return true;
  }
  std::istringstream in(text);
  std::string word;
  uint32_t i = 0;
  const size_t size = TypeSize(f.type);
  for (; in >> word; ++i) {
    uint64_t v = 0;
    bool ok = i < f.count;
    if (ok && f.type == "ptr") {
      uint32_t address = 0;
      ok = links ? links->Resolve(word, address) : ParseValue(word, f, v);
      if (links) {
        v = address;
      }
    } else if (ok) {
      ok = ParseValue(word, f, v);
    }
    if (!ok) {
      error = f.name + ": \"" + text + "\" doesn't read as " + std::to_string(f.count) + " " + f.type;
      return false;
    }
    Store(p + i * size, size, t.little_endian, v);
  }
  if (i != f.count) {
    error = f.name + ": " + std::to_string(i) + " values, the schema " + std::to_string(f.count);
    return false;
  }
  return true;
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

// A field or constant element's attributes.
bool ParseField(const std::string& head, TableField& field, std::string& error) {
  field.name = xml::Attribute(head, "Name");
  field.offset = Number(xml::Attribute(head, "Offset"), 10);
  field.type = xml::Attribute(head, "Type");
  field.hex = xml::Attribute(head, "Format") == "hex";
  field.size = Number(xml::Attribute(head, "Size"), 10);
  field.address = Number(xml::Attribute(head, "Address"), 16);
  if (const std::string c = xml::Attribute(head, "Count"); !c.empty()) {
    field.count = Number(c, 10);
  }
  const bool text = TextType(field.type);
  if (field.name.empty() || (!text && !TypeSize(field.type)) || field.count == 0 ||
      (text && (field.size == 0 || field.count != 1)) || (!text && field.size != 0)) {
    error = "bad field " + field.name;
    return false;
  }
  return true;
}

// "  <!-- 7 Z33 -->" after a labeled row, else empty.
// A decimal index or offset; false when it doesn't read.
bool IndexOf(const std::string& text, uint32_t& n) {
  const auto read = std::from_chars(text.data(), text.data() + text.size(), n);
  return !text.empty() && read.ec == std::errc() && read.ptr == text.data() + text.size();
}

// A <Row>'s fields over the row's bytes; a field it leaves out keeps them.
bool ReadRow(const TableSchema& t, const std::string& head, uint32_t row, uint8_t* bytes, const TableLinks* links,
             std::string& error) {
  for (const TableField& f : t.fields) {
    const std::string text_value = xml::Attribute(head, f.name);
    if (text_value.empty() && head.find(" " + f.name + "=\"") == std::string::npos) {
      continue;  // left out: the image's value
    }
    if (text_value.empty() && !f.text()) {
      continue;
    }
    if (!ReadField(t, f, text_value, bytes + f.offset, links, error)) {
      error = "row " + std::to_string(row) + ", " + error;
      return false;
    }
  }
  return true;
}

std::string LabelComment(const TableSchema& t, uint32_t row, const TableKeys* keys) {
  const std::string label = keys ? keys->RowLabel(t.name, row) : std::string();
  return label.empty() ? std::string() : "  <!-- " + std::to_string(row) + " " + label + " -->";
}

}  // namespace

uint32_t TableField::Bytes() const { return text() ? size : uint32_t(TypeSize(type)) * count; }

uint32_t TableSchema::Bytes() const {
  if (constants()) {
    uint32_t total = 0;
    for (const TableField& f : fields) {
      total += f.Bytes();
    }
    return total;
  }
  return typed() ? count * stride : size;
}

uint32_t TableSchema::Address(std::string_view build) const {
  for (const auto& [id, address] : addresses) {
    if (id == build) {
      return address;
    }
  }
  return 0;
}

const TableBuild* TableSchema::Build(std::string_view build) const {
  for (const TableBuild& b : builds) {
    if (b.id == build) {
      return &b;
    }
  }
  return nullptr;
}

std::vector<TableSpan> TableSchema::Spans(std::string_view build) const {
  std::vector<TableSpan> spans;
  if (Address(build) == 0) {
    return spans;
  }
  if (constants()) {
    // Each constant as far from the lowest one as in the schema (SBX's addresses).
    uint32_t lowest = 0xFFFFFFFFu;
    for (const TableField& f : fields) {
      lowest = std::min(lowest, f.address);
    }
    for (const TableField& f : fields) {
      spans.push_back({f.address - lowest + Address(build), f.Bytes()});
    }
  } else {
    spans.push_back({Address(build), Bytes()});
  }
  return spans;
}

std::vector<TableSpan> TableSchema::WrittenSpans(std::string_view build) const {
  if (constants() || !typed()) {
    return Spans(build);
  }
  std::vector<TableSpan> spans;
  const uint32_t address = Address(build);
  if (address == 0) {
    return spans;
  }
  std::vector<const TableField*> ordered;
  for (const TableField& f : fields) {
    ordered.push_back(&f);
  }
  std::sort(ordered.begin(), ordered.end(), [](auto* a, auto* b) { return a->offset < b->offset; });
  for (uint32_t row = 0; row < count; ++row) {
    for (const TableField* f : ordered) {
      const uint32_t at = address + row * stride + f->offset;
      if (!spans.empty() && spans.back().address + spans.back().size == at) {
        spans.back().size += f->Bytes();
      } else {
        spans.push_back({at, f->Bytes()});
      }
    }
  }
  return spans;
}

void TableLinks::Add(const TableSchema& table, uint32_t address, std::vector<uint32_t> string_offsets) {
  if (address != 0 && !table.constants() && !table.unnamed()) {
    Place place;
    place.table = &table;
    place.address = address;
    place.size = table.Bytes();
    place.strings = std::move(string_offsets);
    places_.push_back(std::move(place));
  }
}

void TableLinks::AddExtension(const TableSchema& table, uint32_t address, uint32_t added,
                              std::vector<uint32_t> string_offsets) {
  for (Place& p : places_) {
    if (p.table == &table) {
      p.extension = address;
      p.added = table.strings() ? uint32_t(string_offsets.size()) : added;
      p.extension_size = table.strings() ? added : added * table.stride;
      p.added_strings = std::move(string_offsets);
    }
  }
}

bool TableLinks::Resolve(const std::string& text, uint32_t& address) const {
  if (text.empty()) {
    return false;
  }
  if (text[0] >= '0' && text[0] <= '9') {
    char* end = nullptr;
    errno = 0;
    const unsigned long long v = std::strtoull(text.c_str(), &end, 0);
    address = uint32_t(v);
    return end != text.c_str() && *end == '\0' && errno != ERANGE && v <= 0xFFFFFFFFull;
  }
  // Name, Name[N], then +K.
  size_t name_end = 0;
  while (name_end < text.size() && (std::isalnum(uint8_t(text[name_end])) || text[name_end] == '_')) {
    ++name_end;
  }
  const std::string name = text.substr(0, name_end);
  const Place* place = nullptr;
  for (const Place& p : places_) {
    if (p.table->name == name) {
      place = &p;
    }
  }
  if (!place) {
    return false;
  }
  uint64_t at = place->address, end = uint64_t(place->address) + place->size;
  size_t i = name_end;
  auto number = [&](char close, uint64_t& n) {
    const size_t start = i;
    n = 0;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9' && i - start < 9) {
      n = n * 10 + uint64_t(text[i++] - '0');
    }
    return i > start && (close == 0 || (i < text.size() && text[i++] == close));
  };
  if (i < text.size() && text[i] == '[') {
    ++i;
    uint64_t n = 0;
    if (!number(']', n)) {
      return false;
    }
    const uint64_t stock = place->table->strings() ? place->strings.size() : place->table->count;
    if (n >= stock && n - stock < place->added) {
      // An added row (string), in the extension block.
      at = place->extension;
      end = uint64_t(place->extension) + place->extension_size;
      n -= stock;
      at += place->table->strings() ? place->added_strings[n] : n * place->table->stride;
    } else if (place->table->strings()) {
      if (n >= place->strings.size()) {
        return false;
      }
      at += place->strings[n];
    } else if (place->table->typed() && n < place->table->count) {
      at += n * place->table->stride;
    } else {
      return false;
    }
  }
  if (i < text.size() && text[i] == '+') {
    ++i;
    uint64_t k = 0;
    if (!number(0, k)) {
      return false;
    }
    at += k;
  }
  if (i != text.size() || at >= end + 1) {
    return false;  // past the table (its end itself is allowed)
  }
  address = uint32_t(at);
  return true;
}

std::string TableLinks::Name(uint32_t address) const {
  if (address == 0) {
    return "0";
  }
  for (const Place& p : places_) {
    if (p.added != 0 && address >= p.extension && address < p.extension + p.extension_size) {
      // An added row (string).
      const uint32_t offset = address - p.extension;
      const TableSchema& t = *p.table;
      if (t.strings()) {
        const auto it = std::find(p.added_strings.begin(), p.added_strings.end(), offset);
        if (it != p.added_strings.end()) {
          return t.name + "[" + std::to_string(p.strings.size() + (it - p.added_strings.begin())) + "]";
        }
        return Hex(address, 4);
      }
      const uint32_t row = t.count + offset / t.stride, k = offset % t.stride;
      return t.name + "[" + std::to_string(row) + "]" + (k ? "+" + std::to_string(k) : "");
    }
    if (address < p.address || address >= p.address + p.size) {
      continue;
    }
    const uint32_t offset = address - p.address;
    const TableSchema& t = *p.table;
    if (t.strings()) {
      const auto it = std::find(p.strings.begin(), p.strings.end(), offset);
      if (it != p.strings.end()) {
        return t.name + "[" + std::to_string(it - p.strings.begin()) + "]";
      }
    } else if (t.typed()) {
      const uint32_t row = offset / t.stride, k = offset % t.stride;
      return t.name + "[" + std::to_string(row) + "]" + (k ? "+" + std::to_string(k) : "");
    }
    return offset ? t.name + "+" + std::to_string(offset) : t.name;
  }
  return Hex(address, 4);
}

bool StringOffsets(const TableSchema& t, std::span<const uint8_t> bytes, std::vector<uint32_t>& offsets,
                   std::string& error) {
  offsets.clear();
  const uint32_t unit = t.encoding == "utf16" ? 2 : 1;
  for (uint32_t at = 0; at < bytes.size();) {
    if (std::all_of(bytes.begin() + at, bytes.end(), [](uint8_t b) { return b == 0; })) {
      break;  // the rest is zeros
    }
    offsets.push_back(at);
    uint32_t end = at;
    while (end + unit <= bytes.size() && Load(bytes.data() + end, unit, false) != 0) {
      end += unit;
    }
    if (end + unit > bytes.size()) {
      error = "table " + t.name + ": the string at +" + std::to_string(at) + " runs past Size";
      return false;
    }
    at = AlignUp(end + unit, t.align);
  }
  return true;
}

bool StringOffsets(const TableSchema& t, const std::string& text, std::vector<uint32_t>& offsets,
                   std::string& error) {
  offsets.clear();
  const bool utf16 = t.encoding == "utf16";
  const uint32_t unit = utf16 ? 2 : 1;
  const std::vector<xml::Element> head = xml::Elements(text, "Table");
  if (head.empty()) {
    error = "not a table";
    return false;
  }
  uint32_t at = 0, end = 0;
  size_t n = 0;
  for (const xml::Element& s : xml::Elements(head[0].body, "String")) {
    if (t.grow && n == t.count) {
      break;  // the added strings go to the extension block
    }
    std::vector<uint8_t> raw;
    const std::string value = xml::Attribute(s.head, "Value");
    if (!TextBytes(value, utf16, t.little_endian, raw)) {
      error = "string " + std::to_string(n) + ": \"" + value + "\" doesn't read";
      return false;
    }
    offsets.push_back(at);
    end = at + uint32_t(raw.size()) + unit;
    at = AlignUp(end, t.align);
    ++n;
  }
  if (end > t.size) {
    error = "the strings need more than the table's " + std::to_string(t.size) + " bytes";
    return false;
  }
  return true;
}

// A corrections file's deltas into the tables' builds; no file (or no
// folder) reads nothing.
bool ReadCorrections(const std::filesystem::path& folder, const std::string& build, const std::string& file,
                     std::vector<TableSchema>& tables, std::string& error) {
  std::string text;
  if (folder.empty() || !xml::ReadFile(folder / PathFromUtf8(file), text)) {
    return true;
  }
  for (const xml::Element& block : xml::Elements(text, "Deltas")) {
    const std::string name = xml::Attribute(block.head, "Table");
    const auto t = std::find_if(tables.begin(), tables.end(), [&](const TableSchema& s) { return s.name == name; });
    TableBuild* b = nullptr;
    if (t != tables.end()) {
      for (TableBuild& x : t->builds) {
        b = x.id == build ? &x : b;
      }
    }
    if (!b) {
      error = file + ": deltas for " + name + ", which has no " + build + " build with deltas";
      return false;
    }
    for (const xml::Element& d : xml::Elements(block.body, "Delta")) {
      b->deltas.emplace_back();
      if (!ParseDelta(d.head, b->deltas.back())) {
        error = file + ": a delta of " + name + " doesn't read";
        return false;
      }
    }
  }
  return true;
}

// A build's moves and corrections inside the table; one whose deltas aren't
// all there is left out (that build can't make the table).
bool CheckBuilds(TableSchema& s, std::string& error) {
  for (size_t i = 0; i < s.builds.size(); ++i) {
    const TableBuild& b = s.builds[i];
    if (b.deltas.empty() && b.expected_deltas) {
      std::erase_if(s.addresses, [&](const auto& a) { return a.first == b.id; });
      s.builds.erase(s.builds.begin() + ptrdiff_t(i--));
      continue;
    }
    bool fits = b.deltas.size() == b.expected_deltas;
    for (const TableMove& m : b.moves) {
      fits = fits && m.offset + m.size <= s.Bytes();
    }
    for (const TableFix& f : b.fixes) {
      fits = fits && f.offset + 4 <= s.Bytes();
    }
    for (const TableDelta& d : b.deltas) {
      fits = fits && d.offset + uint64_t(d.stride) * (d.values.size() - 1) + d.size <= s.Bytes();
    }
    if (!fits) {
      error = "table " + s.name + ": build " + b.id + " has a move or correction past the table's end, or " +
              std::to_string(b.deltas.size()) + " deltas for " + std::to_string(b.expected_deltas);
      return false;
    }
  }
  return true;
}

namespace {

// Grow, Split and Fallback (see table_dump.h, "Growable tables").
bool ParseGrowth(const std::string& head, TableSchema& s, std::string& error) {
  const std::string grow = xml::Attribute(head, "Grow");
  const std::string split = xml::Attribute(head, "Split");
  const std::string fallback = xml::Attribute(head, "Fallback");
  if (!grow.empty() && grow != "extend") {
    error = "Grow is extend";
    return false;
  }
  s.grow = !grow.empty();
  if (!s.grow) {
    if (!split.empty() || !fallback.empty()) {
      error = "Split and Fallback are for a growable table (Grow=\"extend\")";
      return false;
    }
    if (s.strings()) {
      s.count = 0;
    }
    return true;
  }
  if (s.constants() || (!s.typed() && !s.strings()) || (s.strings() && s.count == 0)) {
    error = "Grow is for a rows table or a strings table with a Count";
    return false;
  }
  if (!split.empty()) {
    s.split = Number(split, 10);
    if (s.strings() || s.split == 0 || s.split >= s.count) {
      error = "Split is a row of a rows table, past the first";
      return false;
    }
  }
  if (fallback == "none") {
    s.fallback_past = true;
  } else if (!fallback.empty()) {
    s.fallback = Number(fallback, 10);
    if (s.fallback >= (s.split ? s.split : s.count)) {
      error = "Fallback is a row of the table (of its first part with a Split), or none";
      return false;
    }
  }
  return true;
}

}  // namespace

bool ParseTableSchema(const std::string& text, std::vector<TableSchema>& tables, std::string& error,
                      const std::filesystem::path& folder) {
  tables.clear();
  const std::vector<xml::Element> root = xml::Elements(text, "Tables");
  const std::string endian = root.empty() ? "" : xml::Attribute(root[0].head, "Endian");
  try {
    for (const xml::Element& t : xml::Elements(text, "Table")) {
      TableSchema s;
      s.name = xml::Attribute(t.head, "Name");
      s.kind = xml::Attribute(t.head, "Kind");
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
      if (!s.kind.empty() && !s.strings() && !s.constants()) {
        error = "table " + s.name + ": Kind is strings or constants";
        return false;
      }
      for (const xml::Element& b : xml::Elements(t.body, "Build")) {
        s.addresses.emplace_back(xml::Attribute(b.head, "Id"), Number(xml::Attribute(b.head, "Address"), 16));
        const std::string deltas = xml::Attribute(b.head, "Deltas");
        if (b.body.empty() && deltas.empty()) {
          continue;
        }
        TableBuild build{xml::Attribute(b.head, "Id"), {}, {}, {}, Number(deltas, 10)};
        for (const xml::Element& m : xml::Elements(b.body, "Move")) {
          build.moves.push_back({Number(xml::Attribute(m.head, "Offset"), 10),
                                 Number(xml::Attribute(m.head, "Size"), 10),
                                 Number(xml::Attribute(m.head, "Address"), 16)});
        }
        for (const xml::Element& f : xml::Elements(b.body, "Pointer")) {
          build.fixes.push_back({TableFix::Kind::kPointer, Number(xml::Attribute(f.head, "Offset"), 10),
                                 Number(xml::Attribute(f.head, "Value"), 16)});
        }
        for (const xml::Element& f : xml::Elements(b.body, "IdShift")) {
          build.fixes.push_back({TableFix::Kind::kIdShift, Number(xml::Attribute(f.head, "Offset"), 10),
                                 std::stoll(xml::Attribute(f.head, "Shift"))});
        }
        for (const xml::Element& d : xml::Elements(b.body, "Delta")) {
          build.deltas.emplace_back();
          if (!ParseDelta(d.head, build.deltas.back())) {
            error = "table " + s.name + ": a delta doesn't read";
            return false;
          }
        }
        if (deltas.empty()) {
          build.expected_deltas = build.deltas.size();
        }
        s.builds.push_back(std::move(build));
      }
      const std::vector<xml::Element> fields = xml::Elements(t.body, s.constants() ? "Constant" : "Field");
      for (const xml::Element& f : fields) {
        TableField field;
        if (!ParseField(f.head, field, error)) {
          error = "table " + s.name + ": " + error;
          return false;
        }
        if (s.constants()) {
          // Constants one after another in the table's bytes.
          field.offset = s.Bytes();
          if (field.address == 0) {
            error = "table " + s.name + ": constant " + field.name + " has no Address";
            return false;
          }
        } else if (field.offset + field.Bytes() > s.stride) {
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
      s.gameplay = xml::Attribute(t.head, "Gameplay") == "true";
      const std::string source = xml::Attribute(t.head, "Source");
      if (!source.empty() && source != "engine") {
        error = "table " + s.name + ": Source is engine";
        return false;
      }
      s.engine = !source.empty();
      if (s.engine) {
        const EngineTable* stock = FindEngineTable(s.name);
        if (!s.kind.empty() || s.fields.empty() || !s.addresses.empty()) {
          error = "table " + s.name + ": an engine table is a rows table with no <Build>";
          return false;
        }
        if (!stock || stock->count != s.count || stock->stride != s.stride) {
          error = "table " + s.name + ": SBX defines no engine table with these rows";
          return false;
        }
      }
      // The key field (rows tables); one that names no field is ignored.
      s.key = xml::Attribute(t.head, "Key");
      if (!s.kind.empty() ||
          std::none_of(s.fields.begin(), s.fields.end(), [&](const TableField& f) { return f.name == s.key; })) {
        s.key.clear();
      }
      if (s.strings()) {
        s.encoding = xml::Attribute(t.head, "Encoding");
        if (s.encoding.empty()) {
          s.encoding = "ascii";
        }
        const std::string align = xml::Attribute(t.head, "Align");
        s.align = align.empty() ? (s.encoding == "utf16" ? 2 : 1) : Number(align, 10);
        if ((s.encoding != "ascii" && s.encoding != "utf16") || s.align == 0 || (s.align & (s.align - 1)) ||
            s.size == 0 || !s.fields.empty()) {
          error = "table " + s.name + ": a strings table needs a Size, Encoding ascii or utf16, Align a power of 2";
          return false;
        }
      }
      if (s.constants()) {
        if (s.fields.empty()) {
          error = "table " + s.name + ": a constants table needs constants";
          return false;
        }
        // A build without an address (SBX's): the lowest constant's.
        uint32_t lowest = 0xFFFFFFFFu;
        for (const TableField& f : s.fields) {
          lowest = std::min(lowest, f.address);
        }
        for (auto& [id, address] : s.addresses) {
          if (address == 0) {
            address = lowest;
          }
        }
      }
      if (s.name.empty() || (s.fields.empty() ? s.size == 0 : !s.constants() && s.count == 0)) {
        error = "table " + s.name + ": needs a name and a size (or rows of fields)";
        return false;
      }
      if (!ParseGrowth(t.head, s, error)) {
        error = "table " + s.name + ": " + error;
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
    for (const xml::Element& c : xml::Elements(text, "Corrections")) {
      if (!ReadCorrections(folder, xml::Attribute(c.head, "Build"), xml::Attribute(c.head, "File"), tables, error)) {
        return false;
      }
    }
    for (TableSchema& s : tables) {
      if (!CheckBuilds(s, error)) {
        return false;
      }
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
  if (!ParseTableSchema(text, tables, error, file.parent_path())) {
    error = Utf8(file) + ": " + error;
    return false;
  }
  return true;
}

std::string WriteTable(const TableSchema& t, std::string_view build, uint32_t address,
                       std::span<const uint8_t> bytes, const TableLinks* links, const TableKeys* keys) {
  char hex_address[12];
  std::snprintf(hex_address, sizeof(hex_address), "%08X", address);
  std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
  xml += "<Table" + xml::Attr("Name", t.name) + xml::Attr("Build", std::string(build));
  if (t.constants()) {
    xml += xml::Attr("Kind", t.kind) + ">\n";
    for (const TableField& f : t.fields) {
      std::snprintf(hex_address, sizeof(hex_address), "%08X", f.address);
      xml += "  <Constant" + xml::Attr("Name", f.name) + xml::Attr("Address", hex_address) +
             xml::Attr("Value", FieldText(t, f, bytes.data() + f.offset, links)) + " />\n";
    }
  } else if (t.strings()) {
    xml += xml::Attr("Address", hex_address) + xml::Attr("Kind", t.kind) + xml::Attr("Size", std::to_string(t.size)) +
           ">\n";
    std::vector<uint32_t> offsets;
    std::string error;
    StringOffsets(t, bytes, offsets, error);  // the dump checks it first
    const bool utf16 = t.encoding == "utf16";
    const uint32_t unit = utf16 ? 2 : 1;
    for (uint32_t at : offsets) {
      uint32_t end = at;
      while (end + unit <= bytes.size() && Load(bytes.data() + end, unit, false) != 0) {
        end += unit;
      }
      xml += "  <String" + xml::Attr("Value", TextOf(bytes.subspan(at, end - at), utf16, t.little_endian)) + " />\n";
    }
  } else if (!t.typed()) {
    xml += xml::Attr("Address", hex_address) + xml::Attr("Size", std::to_string(t.size)) + ">\n";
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
    xml += (address ? xml::Attr("Address", hex_address) : std::string()) + xml::Attr("Count", std::to_string(t.count)) +
           ">\n";
    for (uint32_t row = 0; row < t.count; ++row) {
      xml += "  <Row";
      for (const TableField& f : t.fields) {
        xml += xml::Attr(f.name, FieldText(t, f, bytes.data() + row * t.stride + f.offset, links));
      }
      xml += " />" + LabelComment(t, row, keys) + "\n";
    }
  }
  xml += "</Table>\n";
  return xml;
}

bool ReadTable(const TableSchema& t, const std::string& text, std::span<uint8_t> bytes, std::string& error,
               const TableLinks* links) {
  if (bytes.size() != t.Bytes()) {
    error = "the table's bytes are the wrong size";
    return false;
  }
  const std::vector<xml::Element> head = xml::Elements(text, "Table");
  if (head.empty() || xml::Attribute(head[0].head, "Name") != t.name) {
    error = "not the table " + t.name;
    return false;
  }
  if (t.constants()) {
    // By name; a constant left out keeps its value.
    for (const xml::Element& c : xml::Elements(head[0].body, "Constant")) {
      const std::string name = xml::Attribute(c.head, "Name");
      const auto f = std::find_if(t.fields.begin(), t.fields.end(), [&](const TableField& x) { return x.name == name; });
      if (f == t.fields.end()) {
        error = "no constant " + name + " in the schema";
        return false;
      }
      const std::string value = xml::Attribute(c.head, "Value");
      if (value.empty() && !f->text()) {
        continue;
      }
      if (!ReadField(t, *f, value, bytes.data() + f->offset, links, error)) {
        return false;
      }
    }
    return true;
  }
  if (t.strings()) {
    const bool utf16 = t.encoding == "utf16";
    const uint32_t unit = utf16 ? 2 : 1;
    std::vector<uint32_t> offsets;
    if (!StringOffsets(t, text, offsets, error)) {
      return false;
    }
    std::fill(bytes.begin(), bytes.end(), uint8_t(0));
    size_t n = 0;
    for (const xml::Element& s : xml::Elements(head[0].body, "String")) {
      if (n == offsets.size()) {
        break;  // a growable table's added strings: ReadTableExtension
      }
      std::vector<uint8_t> raw;
      TextBytes(xml::Attribute(s.head, "Value"), utf16, t.little_endian, raw);
      if (offsets[n] + raw.size() + unit > bytes.size()) {
        error = "the strings need more than the table's " + std::to_string(t.size) + " bytes";
        return false;
      }
      std::copy(raw.begin(), raw.end(), bytes.begin() + offsets[n]);
      ++n;
    }
    return true;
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
  if (rows.size() < t.count || (!t.grow && rows.size() != t.count)) {
    error = "has " + std::to_string(rows.size()) + " rows, the schema " + std::to_string(t.count) +
            (t.grow ? "" : " (rows can be added only to a growable table)");
    return false;
  }
  // A growable table's added rows (past Count): ReadTableExtension.
  for (uint32_t row = 0; row < t.count; ++row) {
    if (!ReadRow(t, rows[row].head, row, bytes.data() + row * t.stride, links, error)) {
      return false;
    }
  }
  return true;
}

uint32_t AddedRows(const TableSchema& t, const std::string& text) {
  if (!t.grow) {
    return 0;
  }
  const std::vector<xml::Element> head = xml::Elements(text, "Table");
  if (head.empty()) {
    return 0;
  }
  const size_t n = xml::Elements(head[0].body, t.strings() ? "String" : "Row").size();
  return n > t.count ? uint32_t(n - t.count) : 0;
}

bool ReadTableExtension(const TableSchema& t, const std::string& text, std::span<const uint8_t> stock,
                        std::vector<uint8_t>& bytes, std::vector<uint32_t>& string_offsets, std::string& error,
                        const TableLinks* links) {
  bytes.clear();
  string_offsets.clear();
  const uint32_t added = AddedRows(t, text);
  if (added == 0) {
    return true;
  }
  const std::vector<xml::Element> head = xml::Elements(text, "Table");
  if (t.strings()) {
    const bool utf16 = t.encoding == "utf16";
    const uint32_t unit = utf16 ? 2 : 1;
    const std::vector<xml::Element> strings = xml::Elements(head[0].body, "String");
    for (size_t n = t.count; n < strings.size(); ++n) {
      std::vector<uint8_t> raw;
      const std::string value = xml::Attribute(strings[n].head, "Value");
      if (!TextBytes(value, utf16, t.little_endian, raw)) {
        error = "string " + std::to_string(n) + ": \"" + value + "\" doesn't read";
        return false;
      }
      string_offsets.push_back(uint32_t(bytes.size()));
      bytes.insert(bytes.end(), raw.begin(), raw.end());
      bytes.resize(AlignUp(uint32_t(bytes.size()) + unit, t.align), 0);
    }
    return true;
  }
  if (stock.size() != t.Bytes()) {
    error = "the table's bytes are the wrong size";
    return false;
  }
  const std::vector<xml::Element> rows = xml::Elements(head[0].body, "Row");
  bytes.resize(size_t(added) * t.stride);
  for (uint32_t row = t.count; row < rows.size(); ++row) {
    // A copy of its From row first: the bytes between fields too.
    uint32_t from = t.fallback_past ? 0 : t.fallback;
    const std::string from_text = xml::Attribute(rows[row].head, "From");
    if (!from_text.empty() && (!IndexOf(from_text, from) || from >= row)) {
      error = "row " + std::to_string(row) + ": From=\"" + from_text + "\" isn't a row before it";
      return false;
    }
    const uint8_t* source = from < t.count ? stock.data() + size_t(from) * t.stride
                                           : bytes.data() + size_t(from - t.count) * t.stride;
    uint8_t* out = bytes.data() + size_t(row - t.count) * t.stride;
    std::memmove(out, source, t.stride);
    if (!ReadRow(t, rows[row].head, row, out, links, error)) {
      return false;
    }
  }
  return true;
}

bool CheckTableValue(const TableSchema& t, const TableField* f, const std::string& text,
                     const std::vector<TableSchema>& schema, std::string& error) {
  if (!f) {
    std::vector<uint8_t> raw;
    if (!t.strings() || !TextBytes(text, t.encoding == "utf16", t.little_endian, raw)) {
      error = "\"" + text + "\" doesn't read as text";
      return false;
    }
    return true;
  }
  if (f->type != "ptr") {
    std::vector<uint8_t> scratch(f->Bytes());
    return ReadField(t, *f, text, scratch.data(), nullptr, error);
  }
  // A number, or Name, Name[N], either with +K, naming a table of the schema.
  std::istringstream in(text);
  std::string word;
  uint32_t count = 0;
  for (; in >> word; ++count) {
    uint64_t v = 0;
    bool ok = ParseValue(word, *f, v);
    if (!ok && (std::isalpha(uint8_t(word[0])) || word[0] == '_')) {
      size_t end = 0;
      while (end < word.size() && (std::isalnum(uint8_t(word[end])) || word[end] == '_')) {
        ++end;
      }
      const std::string name = word.substr(0, end);
      ok = std::any_of(schema.begin(), schema.end(),
                       [&](const TableSchema& s) { return s.name == name && !s.unnamed() && !s.constants(); });
      std::string rest = word.substr(end);
      if (ok && !rest.empty() && rest[0] == '[') {
        const size_t close = rest.find(']');
        ok = close != std::string::npos && close > 1 &&
             std::all_of(rest.begin() + 1, rest.begin() + long(close), [](char c) { return c >= '0' && c <= '9'; });
        rest = ok ? rest.substr(close + 1) : rest;
      }
      if (ok && !rest.empty()) {
        ok = rest.size() > 1 && rest[0] == '+' &&
             std::all_of(rest.begin() + 1, rest.end(), [](char c) { return c >= '0' && c <= '9'; });
      }
    }
    if (!ok) {
      error = f->name + ": \"" + word + "\" isn't an address or a reference to a table";
      return false;
    }
  }
  if (count != f->count) {
    error = f->name + ": " + std::to_string(count) + " values, the schema " + std::to_string(f->count);
    return false;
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

bool EngineTableBytes(const TableSchema& t, std::vector<uint8_t>& bytes, std::string& error) {
  const EngineTable* stock = t.engine ? FindEngineTable(t.name) : nullptr;
  if (!stock || stock->count != t.count || stock->stride != t.stride) {
    error = "table " + t.name + " isn't one of SBX's engine tables";
    return false;
  }
  bytes = stock->stock();
  if (bytes.size() != t.Bytes()) {
    error = "table " + t.name + ": SBX's stock rows aren't the schema's size";
    return false;
  }
  return true;
}

bool ReadTableBytes(const TableSchema& t, std::string_view build, const ImageMap& map, std::vector<uint8_t>& bytes) {
  if (t.engine) {
    std::string error;
    return EngineTableBytes(t, bytes, error);
  }
  bytes.assign(t.Bytes(), 0);
  const std::vector<TableSpan> spans = t.Spans(build);
  if (spans.empty()) {
    return false;
  }
  size_t at = 0;
  for (const TableSpan& s : spans) {
    if (!ReadImageBytes(map, s.address, {bytes.data() + at, s.size})) {
      return false;
    }
    at += s.size;
  }
  return true;
}

bool WriteTableBytes(const TableSchema& t, std::string_view build, ImageMap& map, std::span<const uint8_t> bytes) {
  size_t at = 0;
  for (const TableSpan& s : t.Spans(build)) {
    if (at + s.size > bytes.size() || !WriteImageBytes(map, s.address, bytes.subspan(at, s.size))) {
      return false;
    }
    at += s.size;
  }
  return at == bytes.size();
}

bool BuildTableBytes(const TableSchema& t, std::string_view build, const ImageMap& map,
                     std::vector<uint8_t>& bytes, std::string& error) {
  if (t.engine) {
    return EngineTableBytes(t, bytes, error);  // the same for every disc
  }
  char hex[12];
  std::snprintf(hex, sizeof(hex), "%08X", t.Address(build));
  if (t.Address(build) == 0) {
    error = "table " + t.name + " has no counterpart in build " + std::string(build);
    return false;
  }
  // The build's bytes where it keeps them; a moved piece may stand where the
  // rest of the table would have no section.
  bytes.assign(t.Bytes(), 0);
  const TableBuild* fixes = build == kImageBuild ? nullptr : t.Build(build);
  std::vector<bool> moved(bytes.size(), false);
  if (fixes) {
    for (const TableMove& m : fixes->moves) {
      if (!ReadImageBytes(map, m.address, {bytes.data() + m.offset, m.size})) {
        std::snprintf(hex, sizeof(hex), "%08X", m.address);
        error = "table " + t.name + " isn't in the image's data at " + hex;
        return false;
      }
      std::fill(moved.begin() + m.offset, moved.begin() + m.offset + m.size, true);
    }
  }
  size_t at = 0;
  for (const TableSpan& s : t.Spans(build)) {
    const bool whole = std::none_of(moved.begin() + at, moved.begin() + at + s.size, [](bool m) { return m; });
    for (uint32_t i = 0; i < s.size; i += whole ? s.size : 1) {
      const uint32_t n = whole ? s.size : 1;
      if (!moved[at + i] && !ReadImageBytes(map, s.address + i, {bytes.data() + at + i, n})) {
        std::snprintf(hex, sizeof(hex), "%08X", s.address + i);
        error = "table " + t.name + " isn't in the image's data at " + hex;
        return false;
      }
    }
    at += s.size;
  }
  if (fixes) {
    for (const TableFix& f : fixes->fixes) {
      uint8_t* p = bytes.data() + f.offset;
      const uint64_t v = f.kind == TableFix::Kind::kPointer ? uint64_t(f.value)
                                                            : Load(p, 4, t.little_endian) - uint64_t(f.value);
      Store(p, 4, t.little_endian, v);
    }
    // Then what differs.
    for (const TableDelta& d : fixes->deltas) {
      uint8_t* p = bytes.data() + d.offset;
      for (const uint64_t v : d.values) {
        Store(p, d.size, t.little_endian, Load(p, d.size, t.little_endian) + v);
        p += d.stride;
      }
    }
  }
  return true;
}

std::vector<std::string> TablesMissingFrom(std::string_view build) {
  std::vector<std::string> missing;
  for (const TableSchema& t : g_schema) {
    if (t.Address(kImageBuild) && !t.Address(build)) {
      missing.push_back(t.name);
    }
  }
  return missing;
}

bool LinksFromImage(const std::vector<TableSchema>& schema, std::string_view build, const ImageMap& map,
                    TableLinks& links, std::string& error) {
  links = {};
  for (const TableSchema& t : schema) {
    std::vector<uint32_t> offsets;
    if (t.strings()) {
      std::vector<uint8_t> bytes;
      if (!ReadTableBytes(t, build, map, bytes)) {
        continue;  // not in the image: the dump says so
      }
      if (!StringOffsets(t, bytes, offsets, error)) {
        return false;
      }
    }
    links.Add(t, t.Address(build), std::move(offsets));
  }
  return true;
}

namespace {

// An engine table's block at `address`: its stock rows with the file's values
// (no file: as they are), then its added rows.
void LoadEngineTable(const TableSchema& t, const std::string& text, uint32_t address, const TableLinks& links,
                     TableExtensionArea& area, TableLoad& result) {
  std::vector<uint8_t> before;
  if (!EngineTableBytes(t, before, result.error)) {
    return;
  }
  std::vector<uint8_t> bytes = before;
  if (!text.empty() && !ReadTable(t, text, bytes, result.error, &links)) {
    return;
  }
  TableExtension block{t.name, address, text.empty() ? 0 : AddedRows(t, text), t.count, bytes};
  if (block.added != 0) {
    std::vector<uint8_t> added;
    std::vector<uint32_t> offsets;
    if (!ReadTableExtension(t, text, bytes, added, offsets, result.error, &links)) {
      return;
    }
    block.bytes.insert(block.bytes.end(), added.begin(), added.end());
  }
  area.blocks.push_back(std::move(block));
  result.loaded = !text.empty();
  for (size_t k = 0; k < bytes.size(); ++k) {
    result.changed += bytes[k] != before[k];
  }
}

}  // namespace

std::vector<TableLoad> LoadTables(const std::vector<TableSchema>& schema, std::string_view build,
                                  const std::vector<std::string>& texts, ImageMap& map,
                                  TableExtensionArea* extensions) {
  std::vector<TableLoad> result(schema.size());
  // Strings tables first: their strings' places, as the files lay them out.
  TableLinks links;
  for (size_t i = 0; i < schema.size(); ++i) {
    const TableSchema& t = schema[i];
    std::vector<uint32_t> offsets;
    if (t.strings() && !texts[i].empty() && !StringOffsets(t, texts[i], offsets, result[i].error)) {
      continue;
    }
    links.Add(t, t.Address(build), std::move(offsets));
  }
  // The growable tables' added rows: a block each in the area, in schema order,
  // so references to them resolve before any table is read.
  std::vector<uint32_t> places(schema.size(), 0);
  uint32_t used = 0;
  if (extensions) {
    extensions->blocks.clear();
  }
  for (size_t i = 0; i < schema.size(); ++i) {
    const TableSchema& t = schema[i];
    const uint32_t added = texts[i].empty() || !result[i].error.empty() ? 0 : AddedRows(t, texts[i]);
    if (t.engine) {
      // The whole table: its stock rows, then its added ones.
      const uint64_t size = uint64_t(t.count + added) * t.stride;
      if (!extensions || extensions->address == 0) {
        continue;  // not in the image: only the engine's arena holds it
      }
      if (used + size > extensions->size) {
        result[i].error = "doesn't fit the " + std::to_string(extensions->size) + " bytes for added rows";
      } else {
        places[i] = extensions->address + used;
        links.Add(t, places[i]);
        links.AddExtension(t, places[i] + t.count * t.stride, added);
        used = uint32_t((used + size + 15) / 16 * 16);
      }
      continue;
    }
    if (added == 0) {
      continue;
    }
    if (!extensions || extensions->address == 0) {
      result[i].error = "adds " + std::to_string(added) + " rows, and there's no place for added rows here";
      continue;
    }
    // A strings table's added strings' places (rows: `added` rows of Stride).
    std::vector<uint8_t> bytes;
    std::vector<uint32_t> offsets;
    if (t.strings() && !ReadTableExtension(t, texts[i], {}, bytes, offsets, result[i].error)) {
      continue;
    }
    const uint32_t size = t.strings() ? uint32_t(bytes.size()) : added * t.stride;
    if (uint64_t(used) + size > extensions->size) {
      result[i].error = "its " + std::to_string(added) + " added rows don't fit the " +
                        std::to_string(extensions->size) + " bytes for added rows";
      continue;
    }
    places[i] = extensions->address + used;
    links.AddExtension(t, places[i], t.strings() ? size : added, std::move(offsets));
    used = (used + size + 15) / 16 * 16;
  }
  for (size_t i = 0; i < schema.size(); ++i) {
    const TableSchema& t = schema[i];
    if (t.engine) {
      if (result[i].error.empty() && places[i] != 0) {
        LoadEngineTable(t, texts[i], places[i], links, *extensions, result[i]);
      }
      continue;
    }
    if (texts[i].empty() || !result[i].error.empty() || t.Address(build) == 0) {
      continue;
    }
    std::vector<uint8_t> before;
    if (!ReadTableBytes(t, build, map, before)) {
      result[i].error = "isn't in the image's sections";
      continue;
    }
    std::vector<uint8_t> bytes = before;
    if (!ReadTable(t, texts[i], bytes, result[i].error, &links)) {
      continue;
    }
    if (places[i] != 0) {
      TableExtension block{t.name, places[i], AddedRows(t, texts[i]), 0, {}};
      std::vector<uint32_t> offsets;
      if (!ReadTableExtension(t, texts[i], bytes, block.bytes, offsets, result[i].error, &links)) {
        continue;
      }
      extensions->blocks.push_back(std::move(block));
    }
    WriteTableBytes(t, build, map, bytes);
    result[i].loaded = true;
    for (size_t k = 0; k < bytes.size(); ++k) {
      result[i].changed += bytes[k] != before[k];
    }
  }
  return result;
}

void SetTableSchema(std::vector<TableSchema> tables) { g_schema = std::move(tables); }

bool LoadTableSchema(const std::filesystem::path& game_folder, std::string& error) {
  std::vector<TableSchema> tables;
  if (!ReadTableSchema(game_folder / "TABLES.xml", tables, error) && !error.empty()) {
    return false;
  }
  g_schema = std::move(tables);
  // The labels are only comments: a missing or bad KEYS.xml leaves them out.
  std::string keys_error;
  g_keys = {};
  ReadTableKeys(game_folder / "KEYS.xml", g_keys, keys_error);
  return true;
}

bool DumpTables(const ImageMap& map, std::string_view build, const std::string& folder,
                std::vector<WrittenFile>& out, std::string& error) {
  const std::vector<std::string> missing = TablesMissingFrom(build);
  if (!missing.empty() && build != kImageBuild) {
    const KnownBuild* known = FindBuild(KnownBuilds(), build);
    error = std::to_string(missing.size()) + " table" + (missing.size() == 1 ? "" : "s") + " can't be made from " +
            (known ? std::string(known->name) : std::string(build)) +
            "'s executable (TABLES.xml has no " + std::string(build) +
            " build for them, or its corrections file is missing):";
    for (size_t i = 0; i < missing.size() && i < 8; ++i) {
      error += " " + missing[i];
    }
    if (missing.size() > 8) {
      error += " ...";
    }
    return false;
  }
  return DumpAvailableTables(map, build, folder, out, error);
}

bool DumpAvailableTables(const ImageMap& map, std::string_view build, const std::string& folder,
                         std::vector<WrittenFile>& out, std::string& error) {
  // Every table's bytes first (SBX's), then the links over SBX's addresses.
  std::vector<std::vector<uint8_t>> bytes(g_schema.size());
  TableLinks links;
  for (size_t i = 0; i < g_schema.size(); ++i) {
    const TableSchema& t = g_schema[i];
    if (t.engine) {
      if (!EngineTableBytes(t, bytes[i], error)) {
        return false;
      }
      continue;
    }
    if (!t.Address(kImageBuild)) {
      continue;
    }
    if (!t.Address(build)) {
      if (!t.strings()) {
        links.Add(t, t.Address(kImageBuild));  // skipped, still named (a strings table needs its strings)
      }
      continue;
    }
    if (!BuildTableBytes(t, build, map, bytes[i], error)) {
      return false;
    }
    std::vector<uint32_t> offsets;
    if (t.strings() && !StringOffsets(t, bytes[i], offsets, error)) {
      return false;
    }
    links.Add(t, t.Address(kImageBuild), std::move(offsets));
  }
  for (size_t i = 0; i < g_schema.size(); ++i) {
    const TableSchema& t = g_schema[i];
    if (!t.engine && (!t.Address(kImageBuild) || !t.Address(build))) {
      continue;
    }
    const std::string xml = WriteTable(t, kImageBuild, t.Address(kImageBuild), bytes[i], &links, &g_keys);
    out.push_back({folder + "/" + t.name + ".xml", std::vector<uint8_t>(xml.begin(), xml.end()), ""});
  }
  return true;
}

namespace {

// The tables made from the installed image map (SBX's, else another disc's in
// its own layout) with g_schema; `image_name`: the image map's content path,
// `build`: its disc.
bool DumpInstalledTables(const std::filesystem::path& game_folder, const std::string& content,
                         InstallManifest& manifest, std::vector<WrittenFile>& made, std::string& image_name,
                         std::string& build, std::string& error) {
  const KnownBuild* image_build = FindBuild(KnownBuilds(), kImageBuild);
  for (const KnownBuild& b : KnownBuilds()) {
    if (manifest.FindFile(ImageMapFile(b)) &&
        (!manifest.FindFile(ImageMapFile(*image_build)) || b.id == kImageBuild)) {
      image_build = &b;
    }
  }
  image_name = ImageMapFile(*image_build);
  build = image_build->id;
  std::vector<uint8_t> image_file;
  const auto image_path = ContentFile(game_folder, content, image_name);
  if (!ReadAll(image_path, image_file)) {
    error = "can't read " + Utf8(image_path) + " (install the game first)";
    return false;
  }
  ImageMap map;
  if (!ReadImageMap(image_file, map, error)) {
    error = Utf8(image_path) + ": " + error;
    return false;
  }
  return DumpTables(map, image_build->id, std::string(kImageTablesFolder), made, error);
}

// The game folder's TABLES.xml into g_schema and its KEYS.xml (if any) into g_keys.
bool ReadGameSchema(const std::filesystem::path& game_folder, std::string& error) {
  if (!ReadTableSchema(game_folder / "TABLES.xml", g_schema, error)) {
    if (error.empty()) {
      error = "no TABLES.xml in " + Utf8(game_folder) + " (it ships with the engine)";
    }
    return false;
  }
  std::string keys_error;
  g_keys = {};
  ReadTableKeys(game_folder / "KEYS.xml", g_keys, keys_error);
  return true;
}

}  // namespace

bool RedumpTables(const std::filesystem::path& game_folder, const std::string& content, bool overwrite_edited,
                  TableRedump& result, std::string& error) {
  if (!ReadGameSchema(game_folder, error)) {
    return false;
  }
  const std::filesystem::path manifest_path = game_folder / "install.xml";
  InstallManifest manifest;
  if (!ReadInstallManifest(manifest_path, manifest, error)) {
    return false;
  }
  std::vector<WrittenFile> made;
  std::string image_name, image_build;
  if (!DumpInstalledTables(game_folder, content, manifest, made, image_name, image_build, error)) {
    return false;
  }
  // The tables come with the image map: listed under its disc.
  const InstalledFile* image_entry = manifest.FindFile(image_name);
  const std::string source = image_entry ? image_entry->source : image_build;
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
      std::none_of(KnownBuilds().begin(), KnownBuilds().end(),
                   [&](const KnownBuild& b) { return manifest.FindFile(ImageMapFile(b)) != nullptr; })) {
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

// --- Keys --------------------------------------------------------------------

std::string TableKeys::RowLabel(std::string_view table, uint32_t row) const {
  for (const Set& set : sets) {
    for (const Rows& rows : set.rows) {
      if (rows.table != table || row < rows.first || rows.per == 0) {
        continue;
      }
      const uint32_t id = (row - rows.first) / rows.per, k = (row - rows.first) % rows.per;
      const auto label = set.labels.find(id);
      if (label == set.labels.end()) {
        return {};
      }
      return rows.per == 1 ? label->second : label->second + " (" + std::to_string(k) + ")";
    }
  }
  return {};
}

namespace {

std::string WithoutComments(std::string text) {
  for (size_t c; (c = text.find("<!--")) != std::string::npos;) {
    const size_t e = text.find("-->", c);
    text.erase(c, e == std::string::npos ? std::string::npos : e + 3 - c);
  }
  return text;
}

}  // namespace

bool ParseTableKeys(const std::string& text, TableKeys& keys, std::string& error) {
  keys.sets.clear();
  try {
    for (const xml::Element& s : xml::Elements(WithoutComments(text), "Set")) {
      TableKeys::Set set;
      set.name = xml::Attribute(s.head, "Name");
      for (const xml::Element& k : xml::Elements(s.body, "Key")) {
        set.labels[Number(xml::Attribute(k.head, "Id"), 10)] = xml::Attribute(k.head, "Label");
      }
      for (const xml::Element& r : xml::Elements(s.body, "Rows")) {
        TableKeys::Rows rows;
        rows.table = xml::Attribute(r.head, "Table");
        const std::string first = xml::Attribute(r.head, "First"), per = xml::Attribute(r.head, "Per");
        rows.first = first.empty() ? 0 : Number(first, 10);
        rows.per = per.empty() ? 1 : Number(per, 10);
        if (rows.table.empty() || rows.per == 0) {
          error = "set " + set.name + ": a <Rows> needs a Table and a Per of at least 1";
          return false;
        }
        set.rows.push_back(std::move(rows));
      }
      keys.sets.push_back(std::move(set));
    }
  } catch (...) {
    error = "an id doesn't read";
    return false;
  }
  return true;
}

bool ReadTableKeys(const std::filesystem::path& file, TableKeys& keys, std::string& error) {
  error.clear();
  keys.sets.clear();
  std::string text;
  if (!xml::ReadFile(file, text)) {
    return false;
  }
  if (!ParseTableKeys(text, keys, error)) {
    error = Utf8(file) + ": " + error;
    return false;
  }
  return true;
}

void SetTableKeys(TableKeys keys) { g_keys = std::move(keys); }

// --- Patches -------------------------------------------------------------------

namespace {

using Attributes = std::vector<std::pair<std::string, std::string>>;

// An element's attributes, in order, unescaped.
Attributes AttributesOf(const std::string& head) {
  Attributes out;
  size_t at = head.find_first_of(" \t\r\n");
  while (at != std::string::npos) {
    at = head.find_first_not_of(" \t\r\n", at);
    const size_t eq = at == std::string::npos ? at : head.find('=', at);
    if (eq == std::string::npos || eq + 1 >= head.size() || head[eq + 1] != '"') {
      break;
    }
    const size_t end = head.find('"', eq + 2);
    if (end == std::string::npos) {
      break;
    }
    std::string name = head.substr(at, eq - at);
    std::string value = xml::Attribute(" " + head.substr(at, end + 1 - at), name);
    out.emplace_back(std::move(name), std::move(value));
    at = end + 1;
  }
  return out;
}

const std::string* Find(const Attributes& attributes, const std::string& name) {
  for (const auto& [n, v] : attributes) {
    if (n == name) {
      return &v;
    }
  }
  return nullptr;
}

const TableField* FieldNamed(const TableSchema& t, const std::string& name) {
  for (const TableField& f : t.fields) {
    if (f.name == name) {
      return &f;
    }
  }
  return nullptr;
}

std::string RootHead(const std::string& text) {
  const std::vector<xml::Element> root = xml::Elements(text, "Table");
  return root.empty() ? std::string() : root[0].head;
}

std::string Body(const std::string& text) {
  const std::vector<xml::Element> root = xml::Elements(text, "Table");
  return root.empty() ? std::string() : root[0].body;
}

// Whether a field's two texts hold the same value. False with `error` when
// `edited` doesn't read; a ptr compares its words (references as text).
bool SameValue(const TableSchema& t, const TableField& f, const std::string& stock, const std::string& edited,
               bool& same, std::string& error) {
  same = stock == edited;
  if (same) {
    return true;
  }
  if (f.type == "ptr") {
    std::istringstream a(stock), b(edited);
    std::vector<std::string> x{std::istream_iterator<std::string>(a), {}};
    std::vector<std::string> y{std::istream_iterator<std::string>(b), {}};
    if (y.size() != f.count) {
      error = f.name + ": " + std::to_string(y.size()) + " values, the schema " + std::to_string(f.count);
      return false;
    }
    same = x.size() == y.size();
    for (size_t i = 0; same && i < x.size(); ++i) {
      uint64_t u = 0, v = 0;
      same = x[i] == y[i] || (ParseValue(x[i], f, u) && ParseValue(y[i], f, v) && u == v);
    }
    return true;
  }
  std::vector<uint8_t> x(f.Bytes()), y(f.Bytes());
  if (!ReadField(t, f, edited, y.data(), nullptr, error)) {
    return false;
  }
  std::string ignored;
  same = ReadField(t, f, stock, x.data(), nullptr, ignored) && x == y;
  return true;
}

bool HexBytes(const std::string& body, std::vector<uint8_t>& out) {
  std::string digits;
  for (char c : body) {
    if (!std::isspace(static_cast<unsigned char>(c))) {
      digits += c;
    }
  }
  if (digits.size() % 2) {
    return false;
  }
  for (size_t i = 0; i < digits.size(); i += 2) {
    const int hi = HexDigit(digits[i]), lo = HexDigit(digits[i + 1]);
    if (hi < 0 || lo < 0) {
      return false;
    }
    out.push_back(uint8_t(hi << 4 | lo));
  }
  return true;
}

bool RawBytes(const std::string& body, std::vector<uint8_t>& out) {
  out.clear();
  for (const xml::Element& line : xml::Elements(body, "Bytes")) {
    if (!HexBytes(line.body, out)) {
      return false;
    }
  }
  return true;
}

std::string HexText(std::span<const uint8_t> bytes) {
  std::string out;
  for (uint8_t b : bytes) {
    char hex[3];
    std::snprintf(hex, sizeof(hex), "%02X", b);
    out += hex;
  }
  return out;
}

std::string RowText(const Attributes& attributes) {
  std::string out = "  <Row";
  for (const auto& [name, value] : attributes) {
    out += xml::Attr(name, value);
  }
  return out + " />";
}

}  // namespace

bool DiffTable(const TableSchema& t, const std::string& stock_text, const std::string& edited_text, std::string& patch,
               std::string& error, const TableKeys* keys) {
  patch.clear();
  const std::string stock = WithoutComments(stock_text), edited = WithoutComments(edited_text);
  const Attributes head = AttributesOf(RootHead(edited));
  const std::string* name = Find(head, "Name");
  if (!name || *name != t.name) {
    error = "not the table " + t.name;
    return false;
  }
  if (const std::string* mode = Find(head, "Mode")) {
    error = "a patch (Mode=\"" + *mode + "\"), not a dumped file";
    return false;
  }
  const std::string stock_body = Body(stock), edited_body = Body(edited);
  std::string lines;
  if (t.constants()) {
    std::map<std::string, std::string> stock_values;
    for (const xml::Element& c : xml::Elements(stock_body, "Constant")) {
      stock_values[xml::Attribute(c.head, "Name")] = xml::Attribute(c.head, "Value");
    }
    for (const xml::Element& c : xml::Elements(edited_body, "Constant")) {
      const Attributes a = AttributesOf(c.head);
      const std::string* n = Find(a, "Name");
      const TableField* f = n ? FieldNamed(t, *n) : nullptr;
      if (!f) {
        error = "no constant " + (n ? *n : std::string()) + " in the schema";
        return false;
      }
      const std::string* value = Find(a, "Value");
      bool same = true;
      if (value && !SameValue(t, *f, stock_values[*n], *value, same, error)) {
        error = "constant " + error;
        return false;
      }
      if (!same) {
        lines += "  <Constant" + xml::Attr("Name", *n) + xml::Attr("Value", *value) + " />\n";
      }
    }
  } else if (t.strings()) {
    std::vector<uint32_t> offsets;
    if (!StringOffsets(t, edited, offsets, error)) {
      return false;
    }
    const std::vector<xml::Element> a = xml::Elements(stock_body, "String"), b = xml::Elements(edited_body, "String");
    if (b.size() < a.size()) {
      error = std::to_string(b.size()) + " strings, the stock file " + std::to_string(a.size()) +
              " (a patch can't remove strings: empty them instead)";
      return false;
    }
    const bool utf16 = t.encoding == "utf16";
    for (size_t i = 0; i < b.size(); ++i) {
      const std::string value = xml::Attribute(b[i].head, "Value");
      std::vector<uint8_t> x, y;
      bool same = i < a.size();
      if (same) {
        TextBytes(xml::Attribute(a[i].head, "Value"), utf16, t.little_endian, x);
        TextBytes(value, utf16, t.little_endian, y);
        same = x == y;
      }
      if (!same) {
        lines += "  <String" + xml::Attr("Index", std::to_string(i)) + xml::Attr("Value", value) + " />\n";
      }
    }
  } else if (!t.typed()) {
    std::vector<uint8_t> x, y;
    if (!RawBytes(stock_body, x) || !RawBytes(edited_body, y) || y.size() != t.size || x.size() != t.size) {
      error = "the <Bytes> lines don't read as " + std::to_string(t.size) + " bytes";
      return false;
    }
    // Runs of changed bytes, joined across gaps of under 8.
    for (uint32_t at = 0; at < t.size;) {
      if (x[at] == y[at]) {
        ++at;
        continue;
      }
      uint32_t end = at + 1, last = at + 1;
      for (; end < t.size && end < last + 8; ++end) {
        if (x[end] != y[end]) {
          last = end + 1;
        }
      }
      lines += "  <Bytes" + xml::Attr("Offset", std::to_string(at)) + ">" +
               HexText(std::span<const uint8_t>(y).subspan(at, last - at)) + "</Bytes>\n";
      at = last;
    }
  } else {
    const std::vector<xml::Element> a = xml::Elements(stock_body, "Row"), b = xml::Elements(edited_body, "Row");
    if (a.size() != t.count || b.size() < t.count || (!t.grow && b.size() != t.count)) {
      error = "has " + std::to_string(b.size()) + " rows, the schema " + std::to_string(t.count) +
              (t.grow ? "" : " (rows can be added only to a growable table)");
      return false;
    }
    std::map<std::string, int> key_uses;
    if (!t.key.empty()) {
      for (const xml::Element& row : a) {
        ++key_uses[xml::Attribute(row.head, t.key)];
      }
    }
    for (uint32_t row = 0; row < t.count; ++row) {
      const Attributes stock_row = AttributesOf(a[row].head), edited_row = AttributesOf(b[row].head);
      Attributes changed;
      for (const auto& [field_name, value] : edited_row) {
        const TableField* f = FieldNamed(t, field_name);
        if (!f) {
          error = "row " + std::to_string(row) + ": no field " + field_name + " in the schema";
          return false;
        }
        const std::string* before = Find(stock_row, field_name);
        bool same = true;
        if (!SameValue(t, *f, before ? *before : std::string(), value, same, error)) {
          error = "row " + std::to_string(row) + ", " + error;
          return false;
        }
        if (!same) {
          changed.emplace_back(field_name, value);
        }
      }
      if (changed.empty()) {
        continue;
      }
      const std::string* key = t.key.empty() ? nullptr : Find(stock_row, t.key);
      changed.insert(changed.begin(), key && key_uses[*key] == 1 ? std::pair<std::string, std::string>("Key", *key)
                                                                : std::pair<std::string, std::string>(
                                                                      "Index", std::to_string(row)));
      lines += RowText(changed) + LabelComment(t, row, keys) + "\n";
    }
    // A growable table's rows past the stock ones: added rows, every field given.
    for (uint32_t row = t.count; row < b.size(); ++row) {
      Attributes added{{"Index", std::to_string(row)}, {"Add", "true"}};
      for (const auto& [field_name, value] : AttributesOf(b[row].head)) {
        if (field_name == "From") {
          added.emplace_back(field_name, value);
          continue;
        }
        const TableField* f = FieldNamed(t, field_name);
        bool same = true;
        if (!f || !SameValue(t, *f, std::string(), value, same, error)) {
          error = "row " + std::to_string(row) + ": " + (f ? error : "no field " + field_name + " in the schema");
          return false;
        }
        added.emplace_back(field_name, value);
      }
      lines += RowText(added) + "\n";
    }
  }
  if (!lines.empty()) {
    patch = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Table" + xml::Attr("Name", t.name) +
            xml::Attr("Mode", "patch") + ">\n" + lines + "</Table>\n";
  }
  return true;
}

bool ApplyTablePatch(const TableSchema& t, const std::string& stock_text, const std::string& patch_text,
                     std::string& out, std::string& error, const TableKeys* keys) {
  out.clear();
  const std::string stock = WithoutComments(stock_text), patch = WithoutComments(patch_text);
  const Attributes head = AttributesOf(RootHead(patch));
  const std::string* name = Find(head, "Name");
  const std::string* mode = Find(head, "Mode");
  if (!name || *name != t.name || !mode || *mode != "patch") {
    error = "not a patch of the table " + t.name;
    return false;
  }
  const std::string stock_head = RootHead(stock);
  if (AttributesOf(stock_head).empty() || xml::Attribute(stock_head, "Name") != t.name) {
    error = "the stock file isn't the table " + t.name;
    return false;
  }
  const std::string stock_body = Body(stock), patch_body = Body(patch);
  std::string lines;
  if (t.constants()) {
    std::vector<Attributes> constants;
    for (const xml::Element& c : xml::Elements(stock_body, "Constant")) {
      constants.push_back(AttributesOf(c.head));
    }
    for (const xml::Element& c : xml::Elements(patch_body, "Constant")) {
      const std::string n = xml::Attribute(c.head, "Name");
      const auto it = std::find_if(constants.begin(), constants.end(), [&](const Attributes& a) {
        const std::string* x = Find(a, "Name");
        return x && *x == n;
      });
      if (it == constants.end()) {
        error = "no constant " + n + " in the stock file";
        return false;
      }
      for (auto& [k, v] : *it) {
        if (k == "Value") {
          v = xml::Attribute(c.head, "Value");
        }
      }
    }
    for (const Attributes& a : constants) {
      lines += "  <Constant";
      for (const auto& [k, v] : a) {
        lines += xml::Attr(k, v);
      }
      lines += " />\n";
    }
  } else if (t.strings()) {
    std::vector<std::string> strings;
    for (const xml::Element& s : xml::Elements(stock_body, "String")) {
      strings.push_back(xml::Attribute(s.head, "Value"));
    }
    for (const xml::Element& s : xml::Elements(patch_body, "String")) {
      uint32_t i = 0;
      if (!IndexOf(xml::Attribute(s.head, "Index"), i) || i > strings.size()) {
        error = "string " + std::to_string(i) + " is past the end (" + std::to_string(strings.size()) + ")";
        return false;
      }
      if (i == strings.size()) {
        strings.emplace_back();
      }
      strings[i] = xml::Attribute(s.head, "Value");
    }
    for (const std::string& s : strings) {
      lines += "  <String" + xml::Attr("Value", s) + " />\n";
    }
  } else if (!t.typed()) {
    std::vector<uint8_t> bytes;
    if (!RawBytes(stock_body, bytes) || bytes.size() != t.size) {
      error = "the stock file's <Bytes> don't read";
      return false;
    }
    for (const xml::Element& b : xml::Elements(patch_body, "Bytes")) {
      uint32_t at = 0;
      std::vector<uint8_t> run;
      if (!IndexOf(xml::Attribute(b.head, "Offset"), at) || !HexBytes(b.body, run) ||
          uint64_t(at) + run.size() > bytes.size()) {
        error = "the <Bytes> at " + std::to_string(at) + " don't read or run past the table";
        return false;
      }
      std::copy(run.begin(), run.end(), bytes.begin() + at);
    }
    for (uint32_t at = 0; at < t.size; at += 32) {
      lines += "  <Bytes>" + HexText(std::span<const uint8_t>(bytes).subspan(at, std::min(t.size - at, 32u))) +
               "</Bytes>\n";
    }
  } else {
    std::vector<Attributes> rows;
    for (const xml::Element& r : xml::Elements(stock_body, "Row")) {
      rows.push_back(AttributesOf(r.head));
    }
    // A growable table's file may hold rows added before (an earlier patch).
    if (rows.size() < t.count || (!t.grow && rows.size() != t.count)) {
      error = "the stock file has " + std::to_string(rows.size()) + " rows, the schema " + std::to_string(t.count);
      return false;
    }
    for (const xml::Element& r : xml::Elements(patch_body, "Row")) {
      const Attributes a = AttributesOf(r.head);
      const std::string* add = Find(a, "Add");
      const std::string* from = Find(a, "From");
      const std::string* index = Find(a, "Index");
      uint32_t n = 0;
      const bool appends = index ? IndexOf(*index, n) && n == rows.size() : add && *add == "true";
      if (appends || (index && IndexOf(*index, n) && n > rows.size() && t.grow)) {
        if (!t.grow) {
          error = "no row " + std::to_string(rows.size()) + ": rows can be added only to a growable table";
          return false;
        }
        if (!appends) {
          error = "row " + *index + ": rows are added in order (the next is " + std::to_string(rows.size()) + ")";
          return false;
        }
        // The new row starts as its From row (its fields; the bytes between
        // them come from that row when the file is read).
        uint32_t source = t.fallback_past ? 0 : t.fallback;
        if (from && (!IndexOf(*from, source) || source >= rows.size())) {
          error = "row " + std::to_string(rows.size()) + ": From=\"" + *from + "\" isn't a row of the table";
          return false;
        }
        Attributes copy{{"From", std::to_string(source)}};
        for (const auto& [k, v] : rows[source]) {
          if (k != "From") {
            copy.emplace_back(k, v);
          }
        }
        rows.push_back(std::move(copy));
      } else if (add && *add == "true" && index && IndexOf(*index, n) && n < t.count) {
        error = "row " + *index + " is a stock row (Add is for rows past " + std::to_string(t.count - 1) + ")";
        return false;
      } else if (from) {
        error = "From is for an added row";
        return false;
      }
      size_t row = rows.size();
      if (appends) {
        row = rows.size() - 1;
      } else if (index) {
        row = IndexOf(*index, n) ? n : rows.size();
      } else if (const std::string* key = Find(a, "Key"); key && !t.key.empty()) {
        for (size_t i = 0; i < rows.size(); ++i) {
          const std::string* v = Find(rows[i], t.key);
          if (v && *v == *key) {
            if (row != rows.size()) {
              error = "two rows have the key " + *key;
              return false;
            }
            row = i;
          }
        }
      }
      if (row >= rows.size()) {
        const std::string* index = Find(a, "Index");
        const std::string* key = Find(a, "Key");
        error = index ? "no row " + *index : key ? (t.key.empty() ? "the table has no key field (Key " + *key + ")" : "no stock row has the key " + *key) : "a row with no Index or Key";
        return false;
      }
      for (const auto& [k, v] : a) {
        if (k == "Index" || k == "Key" || k == "Add" || k == "From") {
          continue;
        }
        if (!FieldNamed(t, k)) {
          error = "row " + std::to_string(row) + ": no field " + k + " in the schema";
          return false;
        }
        auto it = std::find_if(rows[row].begin(), rows[row].end(), [&](const auto& x) { return x.first == k; });
        if (it == rows[row].end()) {
          rows[row].emplace_back(k, v);
        } else {
          it->second = v;
        }
      }
    }
    for (uint32_t row = 0; row < rows.size(); ++row) {
      lines += RowText(rows[row]) + LabelComment(t, row, keys) + "\n";
    }
  }
  out = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n" + stock_head + "\n" + lines + "</Table>\n";
  if (t.strings()) {
    std::vector<uint32_t> offsets;
    if (!StringOffsets(t, out, offsets, error)) {
      out.clear();
      return false;
    }
  }
  return true;
}

bool DiffTables(const std::filesystem::path& game_folder, const std::string& content,
                const std::filesystem::path& edited, const std::filesystem::path& out, TableDiffResult& result,
                std::string& error) {
  if (!ReadGameSchema(game_folder, error)) {
    return false;
  }
  InstallManifest manifest;
  if (!ReadInstallManifest(game_folder / "install.xml", manifest, error)) {
    return false;
  }
  std::vector<WrittenFile> made;
  std::string image_name, build;
  if (!DumpInstalledTables(game_folder, content, manifest, made, image_name, build, error)) {
    return false;
  }
  std::error_code ec;
  std::vector<std::filesystem::path> files;
  for (const auto& entry : std::filesystem::directory_iterator(edited, ec)) {
    if (entry.is_regular_file() && entry.path().extension() == ".xml") {
      files.push_back(entry.path());
    }
  }
  if (ec) {
    error = "can't read the folder " + Utf8(edited);
    return false;
  }
  std::sort(files.begin(), files.end());
  for (const std::filesystem::path& file : files) {
    const std::string table_name = Utf8(file.stem());
    const auto t = std::find_if(g_schema.begin(), g_schema.end(),
                                [&](const TableSchema& s) { return s.name == table_name; });
    const std::string stock_path = std::string(kImageTablesFolder) + "/" + table_name + ".xml";
    const auto stock = std::find_if(made.begin(), made.end(), [&](const WrittenFile& f) { return f.path == stock_path; });
    if (t == g_schema.end() || stock == made.end()) {
      result.skipped.push_back(Utf8(file.filename()));
      continue;
    }
    std::vector<uint8_t> data;
    if (!ReadAll(file, data)) {
      error = "can't read " + Utf8(file);
      return false;
    }
    std::string patch;
    if (!DiffTable(*t, std::string(stock->data.begin(), stock->data.end()), std::string(data.begin(), data.end()),
                   patch, error, &g_keys)) {
      error = Utf8(file) + ": " + error;
      return false;
    }
    if (patch.empty()) {
      result.unchanged.push_back(t->name);
      continue;
    }
    if (!xml::WriteFile(out / (t->name + ".xml"), patch, error)) {
      return false;
    }
    result.written.push_back(t->name);
  }
  return true;
}

}  // namespace launcher
