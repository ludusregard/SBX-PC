#include "launcher/image_translation.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <tuple>

namespace launcher {

namespace {

using Kind = ImageTranslation::Kind;

std::vector<std::string_view> Fields(std::string_view line) {
  std::vector<std::string_view> out;
  for (size_t at = 0;;) {
    const size_t tab = line.find('\t', at);
    out.push_back(line.substr(at, tab == std::string_view::npos ? std::string_view::npos : tab - at));
    if (tab == std::string_view::npos) {
      return out;
    }
    at = tab + 1;
  }
}

bool Number(std::string_view text, uint32_t& value, int base) {
  const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value, base);
  return ec == std::errc() && end == text.data() + text.size() && !text.empty();
}

bool Signed(std::string_view text, int64_t& value) {
  const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value, 10);
  return ec == std::errc() && end == text.data() + text.size() && !text.empty();
}

bool HexBytes(std::string_view text, std::vector<uint8_t>& out) {
  if (text.empty() || text.size() % 2) {
    return false;
  }
  for (size_t i = 0; i < text.size(); i += 2) {
    uint32_t v = 0;
    if (!Number(text.substr(i, 2), v, 16)) {
      return false;
    }
    out.push_back(uint8_t(v));
  }
  return true;
}

bool ParseRow(const std::vector<std::string_view>& f, ImageTranslation& t) {
  const std::string_view kind = f[0];
  auto hex = [&](size_t i, uint32_t& v) { return i < f.size() && Number(f[i], v, 16); };
  auto dec = [&](size_t i, uint32_t& v) { return i < f.size() && Number(f[i], v, 10); };
  ImageTranslation::Row row{};
  if (kind == "image") {
    std::string_view digest = f.size() > 5 ? f[5] : std::string_view();
    return f.size() == 6 && hex(1, t.base) && hex(2, t.image_size) && hex(3, t.entry) && hex(4, t.stack_size) &&
           DigestFromHex(digest, t.digest);
  }
  if (kind == "section") {
    ImageTranslation::Section s{f.size() > 1 ? std::string(f[1]) : "", 0, 0, false};
    if (f.size() != 5 || !hex(2, s.start) || !hex(3, s.size) || (f[4] != "ro" && f[4] != "rw")) {
      return false;
    }
    s.writable = f[4] == "rw";
    t.sections.push_back(std::move(s));
    return true;
  }
  if (kind == "ids") {
    ImageTranslation::IdRange r;
    if (f.size() != 4 || !dec(1, r.first) || !dec(2, r.last) || !dec(3, r.offset)) {
      return false;
    }
    t.ids.push_back(r);
    return true;
  }
  if (kind == "field") {
    ImageField field;
    if (f.size() != 3 || !hex(1, field.key) || !HexBytes(f[2], field.value)) {
      return false;
    }
    t.fields.push_back(std::move(field));
    return true;
  }
  if (kind == "function") {
    uint32_t from = 0, to = 0;
    if (f.size() != 3 || !hex(1, from) || !hex(2, to)) {
      return false;
    }
    t.functions[from] = to;
    return true;
  }
  if (kind == "import") {
    ImageTranslation::Import i{f.size() > 1 ? std::string(f[1]) : "", 0, 0};
    if (f.size() != 4 || !hex(2, i.slot) || !hex(3, i.thunk)) {
      return false;
    }
    t.imports.push_back(std::move(i));
    return true;
  }
  if (kind == "copy" || kind == "match") {
    row.kind = kind == "copy" ? Kind::kCopy : Kind::kMatch;
    if (f.size() != 4 || !hex(1, row.at) || !dec(2, row.length) || !hex(3, row.source)) {
      return false;
    }
  } else if (kind == "code" || kind == "data" || kind == "toc" || kind == "address") {
    row.kind = kind == "code" ? Kind::kCode : kind == "data" ? Kind::kData : kind == "toc" ? Kind::kToc : Kind::kAddress;
    row.length = 4;
    if (f.size() != 3 || !hex(1, row.at) || !hex(2, row.source)) {
      return false;
    }
  } else if (kind == "fix") {
    row.kind = Kind::kFix;
    if (f.size() != 5 || !hex(1, row.at) || !hex(2, row.source) || !dec(3, row.width) ||
        (row.width != 1 && row.width != 2 && row.width != 4)) {
      return false;
    }
    for (size_t at = 0; at <= f[4].size();) {
      const size_t comma = std::min(f[4].find(',', at), f[4].size());
      int64_t d = 0;
      if (!Signed(f[4].substr(at, comma - at), d)) {
        return false;
      }
      row.deltas.push_back(d);
      at = comma + 1;
    }
    row.length = uint32_t(row.deltas.size() * row.width);
  } else if (kind == "carry") {
    row.kind = Kind::kCarry;
    if (f.size() != 3 || !hex(1, row.at) || !HexBytes(f[2], row.bytes)) {
      return false;
    }
    row.length = uint32_t(row.bytes.size());
  } else {
    return false;
  }
  t.rows.push_back(std::move(row));
  return true;
}

uint32_t Be(const XexImage& image, uint32_t at, uint32_t width) {
  uint32_t v = 0;
  for (uint32_t i = 0; i < width; ++i) {
    v = v << 8 | image.data[at - image.base + i];
  }
  return v;
}

}  // namespace

bool ParseImageTranslation(const std::string& text, ImageTranslation& table, std::string& error) {
  table = {};
  size_t number = 0;
  for (size_t at = 0; at < text.size();) {
    size_t end = text.find('\n', at);
    if (end == std::string::npos) {
      end = text.size();
    }
    std::string_view line(text.data() + at, end - at);
    at = end + 1;
    ++number;
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }
    if (line.empty() || line[0] == '#') {
      continue;
    }
    if (!ParseRow(Fields(line), table)) {
      error = "line " + std::to_string(number) + " doesn't read";
      return false;
    }
  }
  if (table.sections.empty() || !table.base) {
    error = "no image or section rows";
    return false;
  }
  return true;
}

bool ImageMapFromTranslation(const XexImage& image,
                             const ImageTranslation& table, ImageMap& map, std::string& error) {
  map = {};
  map.digest = table.digest;
  map.base = table.base;
  map.image_size = table.image_size;
  map.entry = table.entry;
  map.stack_size = table.stack_size;
  std::vector<std::vector<uint8_t>> buffers;
  for (const auto& s : table.sections) {
    buffers.emplace_back(s.size, 0);
  }

  // Data pointers translate through the copy runs, sorted by where they start
  // in the other image.
  std::vector<std::tuple<uint32_t, uint32_t, uint32_t>> copies;  // source, at, length
  for (const auto& r : table.rows) {
    if (r.kind == Kind::kCopy) {
      copies.emplace_back(r.source, r.at, r.length);
    }
  }
  std::sort(copies.begin(), copies.end());
  auto copied = [&](uint32_t v, uint32_t& out) {
    auto it = std::upper_bound(copies.begin(), copies.end(), v,
                               [](uint32_t a, const auto& c) { return a < std::get<0>(c); });
    if (it == copies.begin()) {
      return false;
    }
    --it;
    if (v - std::get<0>(*it) >= std::get<2>(*it)) {
      return false;
    }
    out = std::get<1>(*it) + (v - std::get<0>(*it));
    return true;
  };
  auto data = [&](uint32_t v, uint32_t& out) {
    for (uint32_t back = 0; back < 256 && back <= v; back += 4) {
      if (copied(v - back, out)) {
        out += back;
        return true;
      }
    }
    return false;
  };
  auto id = [&](uint32_t v, uint32_t& out) {
    for (const auto& r : table.ids) {
      if (v >= r.first && v <= r.last) {
        out = v - r.offset;
        return true;
      }
    }
    return false;
  };

  auto hex = [](uint32_t v) {
    char text[16];
    std::snprintf(text, sizeof(text), "%08X", v);
    return std::string(text);
  };
  for (const auto& r : table.rows) {
    size_t s = 0;
    while (s < table.sections.size() &&
           !(r.at >= table.sections[s].start && r.at - table.sections[s].start + r.length <= table.sections[s].size)) {
      ++s;
    }
    if (s == table.sections.size()) {
      error = "the install table writes outside the sections at " + hex(r.at);
      return false;
    }
    uint8_t* out = buffers[s].data() + (r.at - table.sections[s].start);
    const bool reads = r.kind != Kind::kAddress && r.kind != Kind::kCarry;
    if (reads && !image.Contains(r.source, r.length)) {
      error = "the install table reads outside the executable at " + hex(r.source);
      return false;
    }
    uint32_t word = 0;
    switch (r.kind) {
      case Kind::kCopy:
      case Kind::kMatch:
        std::memcpy(out, image.data.data() + (r.source - image.base), r.length);
        continue;
      case Kind::kCarry:
        std::memcpy(out, r.bytes.data(), r.bytes.size());
        continue;
      case Kind::kFix:
        for (size_t i = 0; i < r.deltas.size(); ++i) {
          const uint32_t at = r.source + uint32_t(i) * r.width;
          const uint64_t v = uint64_t(Be(image, at, r.width)) + uint64_t(r.deltas[i]);
          for (uint32_t b = 0; b < r.width; ++b) {
            out[i * r.width + b] = uint8_t(v >> (8 * (r.width - 1 - b)));
          }
        }
        continue;
      case Kind::kAddress:
        word = r.source;
        break;
      case Kind::kCode: {
        const auto it = table.functions.find(image.Be32(r.source));
        if (it == table.functions.end()) {
          error = "no function for the code address at " + hex(r.source);
          return false;
        }
        word = it->second;
        break;
      }
      case Kind::kData:
        if (!data(image.Be32(r.source), word)) {
          error = "no translation for the data address at " + hex(r.source);
          return false;
        }
        break;
      case Kind::kToc:
        if (!id(image.Be32(r.source), word)) {
          error = "no translation for the archive id at " + hex(r.source);
          return false;
        }
        break;
    }
    out[0] = uint8_t(word >> 24);
    out[1] = uint8_t(word >> 16);
    out[2] = uint8_t(word >> 8);
    out[3] = uint8_t(word);
  }

  for (size_t i = 0; i < table.sections.size(); ++i) {
    const auto& s = table.sections[i];
    std::vector<uint8_t>& bytes = buffers[i];
    while (!bytes.empty() && bytes.back() == 0) {
      bytes.pop_back();
    }
    map.sections.push_back({s.name, s.start, s.size, s.writable, std::move(bytes)});
  }
  for (const auto& i : table.imports) {
    map.imports.push_back({i.library, i.slot, i.thunk, 0});
  }
  if (!FillImportRecords(map, error)) {
    return false;
  }
  map.fields = table.fields;
  return true;
}

}  // namespace launcher
