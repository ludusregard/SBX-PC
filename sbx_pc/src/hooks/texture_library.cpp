// Texture library: loose DDS redraws, named in the TOCs by content hash or by
// archive id and texture number, drawn by the renderer in place of the game's
// textures. Packs are hashed at XPR::Create (sub_8257C880); an id with added
// textures gets its XPR2 rebuilt at Archive::Init. See docs/game_data.md.

#include "hooks/texture_library.h"
#include "game/model.h"

#include "base/byte_order.h"
#include "base/hash.h"
#include "base/log.h"
#include "base/settings.h"
#include "base/text.h"
#include "game/units.h"
#include "guest.h"
#include "hooks/toc_xml.h"
#include "renderer/material_names.h"
#include "renderer/replaced_textures.h"


#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>
#include <format>

SBX_SETTING_BOOL(log_texture_library, false, "Logging", "Mods",
                 "Texture library redraws and pack counts.");

namespace {

constexpr uint32_t kXpr2Magic = 0x58505232;  // "XPR2"
constexpr uint32_t kTx2d = 0x54583244;       // "TX2D"
constexpr uint32_t kTx2dType = kTx2d;
constexpr uint32_t kTxcm = 0x5458434D;       // "TXCM"
constexpr uint32_t kSbxsMagic = 0x53584253;  // "SBXS" read little-endian
constexpr float kDefaultSpread = 4.0f;
// A texture header: 7 D3D words, then the fetch constant (6 words).
constexpr uint32_t kTextureHeaderSize = 52;
constexpr uint32_t kTextureFetch = 0x1C;
// XPR::Create's object.
constexpr uint32_t kXprHeader = 0, kXprRecords = 16, kXprRecordCount = 20;
// More records than any pack would have: a line past this is refused.
constexpr uint32_t kMaxRecords = 4096;
constexpr uint32_t kDxt1 = 0x12;

using base::LoadBE32;

uint32_t LoadLE32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;  // the host is little-endian
}

float LoadLEFloat(const uint8_t* p) {
  float v;
  std::memcpy(&v, p, 4);
  return v;
}

using base::Upper;

// A content hash as a TOC writes it: 16 hex digits.
std::optional<uint64_t> ParseHash(const std::string& text) {
  if (text.size() != 16) {
    return std::nullopt;
  }
  uint64_t value = 0;
  for (char c : text) {
    int digit = std::isdigit(static_cast<unsigned char>(c)) ? c - '0'
                : c >= 'a' && c <= 'f'                      ? c - 'a' + 10
                : c >= 'A' && c <= 'F'                      ? c - 'A' + 10
                                                            : -1;
    if (digit < 0) {
      return std::nullopt;
    }
    value = value << 4 | uint64_t(digit);
  }
  return value;
}

// Matches sbxr_tools' formats/xenos.rs, XenosFormat::block.
bool BlockOf(uint32_t format, uint32_t& texels, uint32_t& bytes) {
  switch (format) {
    case 0x02:  // 8
      texels = 1, bytes = 1;
      return true;
    case 0x03:  // 1_5_5_5
    case 0x04:  // 5_6_5
    case 0x0A:  // 8_8
    case 0x0F:  // 4_4_4_4
      texels = 1, bytes = 2;
      return true;
    case 0x06:  // 8_8_8_8
      texels = 1, bytes = 4;
      return true;
    case 0x12:  // DXT1
    case 0x3A:  // DXT3A
    case 0x3B:  // DXT5A
    case 0x3C:  // CTX1
      texels = 4, bytes = 8;
      return true;
    case 0x13:  // DXT2/3
    case 0x14:  // DXT4/5
    case 0x31:  // DXN
      texels = 4, bytes = 16;
      return true;
    default:
      return false;
  }
}

uint32_t NextPowerOfTwo(uint32_t v) {
  uint32_t p = 1;
  while (p < v) {
    p <<= 1;
  }
  return p;
}

using base::StoreBE32;

uint32_t Align(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

std::string Hex(uint32_t v) {
  char text[16];
  std::snprintf(text, sizeof(text), "0x%X", v);
  return text;
}

// Filled at Archive::Init, read only after.
struct Redraw {
  std::filesystem::path file;
  uint64_t size = 0;
  std::string label;  // for the log
  uint32_t width = 0, height = 0, levels = 1;
  float spread = 0, glow_strength = 0, glow_radius = 0;  // spread 0: raster
};
std::vector<Redraw> g_redraws;
std::map<std::filesystem::path, size_t> g_redraw_by_path;

// A ByHash line: everywhere (id kAnyId) or only in one id's packs.
constexpr uint32_t kAnyId = UINT32_MAX;
struct HashLine {
  uint32_t id = kAnyId;
  size_t redraw = 0;
  bool imperial = false;  // only while units = imperial
};
std::unordered_map<uint64_t, std::vector<HashLine>> g_by_hash;

// `game_width/height`: the size the game is told for an added texture (0: the redraw's).
struct IndexLine {
  size_t redraw = 0;
  uint32_t game_width = 0, game_height = 0;
  bool imperial = false;
};
// (id, pack: 0 the file's first XPR2) -> texture number -> line.
std::map<std::pair<uint32_t, uint32_t>, std::map<uint32_t, IndexLine>> g_by_id;
// The ids ByHash lines are kept to.
std::set<uint32_t> g_scoped_ids;
// Append: (id, pack) -> (handle, redraw) in order; handle -> the number it got.
std::map<std::pair<uint32_t, uint32_t>, std::vector<std::pair<size_t, size_t>>> g_appended;
std::map<size_t, uint32_t> g_appended_index;
size_t g_next_handle = 0;

struct Listed {
  uint32_t index = 0;
  size_t redraw = 0;
  std::string name;  // the game's (an added texture's made-up one)
  uint32_t full_width = 0, full_height = 0;
  // The XPR2's own size for a replaced texture, the line's for an added one.
  uint32_t game_width = 0, game_height = 0;
  bool added = false;
  bool imperial = false;  // a replaced texture used only while units = imperial
};

// Keyed by the hash of its header bytes.
struct Pack {
  uint32_t id = 0;
  std::string label;  // for the log
  std::vector<Listed> textures;
};
std::unordered_map<uint64_t, Pack> g_packs;

// Textures with an imperial redraw, by page: the entry drawn while units =
// imperial and the one drawn while metric (none: the game's own). Swapped
// when units changes.
struct Swap {
  renderer::replaced::Entry imperial;
  std::optional<renderer::replaced::Entry> metric;
};
std::mutex g_swap_mutex;
std::map<uint32_t, Swap> g_swaps;
bool g_listening = false;

// (page, redraw) pairs already logged.
std::mutex g_logged_mutex;
std::set<std::pair<uint32_t, size_t>> g_logged;

// The redraw at `path`, read once (two lines may name one file). Returns
// its number, or nothing if it can't be used (logged).
std::optional<size_t> AddRedraw(const std::filesystem::path& path, const std::string& shown,
                                bool sdf) {
  if (auto it = g_redraw_by_path.find(path); it != g_redraw_by_path.end()) {
    return it->second;
  }
  std::error_code ec;
  Redraw r;
  r.file = path;
  r.label = shown;
  r.size = std::filesystem::file_size(path, ec);
  std::string error;
  if (ec || !renderer::replaced::ReadHeader(path, 0, r.size, r.width, r.height, r.levels,
                                            error)) {
    SBX_LOG_WARN("texture library: {}: {}; skipped", shown, ec ? ec.message() : error);
    return std::nullopt;
  }
  // SDF parameters from the header's reserved words, else defaults under an SDF folder.
  uint8_t header[48] = {};
  std::ifstream dds(path, std::ios::binary);
  dds.read(reinterpret_cast<char*>(header), sizeof(header));
  if (dds && LoadLE32(header + 32) == kSbxsMagic) {
    sdf = true;
    r.spread = LoadLEFloat(header + 36);
    r.glow_strength = LoadLEFloat(header + 40);
    r.glow_radius = LoadLEFloat(header + 44);
    if (!(r.spread > 0.0f) || !(r.spread < 4096.0f)) {
      SBX_LOG_WARN("texture library: {}: spread {} isn't usable; {} used", shown, r.spread,
                   kDefaultSpread);
      r.spread = kDefaultSpread;
    }
    if (!(r.glow_strength >= 0.0f) || !(r.glow_radius >= 0.0f)) {
      r.glow_strength = r.glow_radius = 0.0f;
    }
  } else if (sdf) {
    r.spread = kDefaultSpread;
  }
  g_redraw_by_path.emplace(path, g_redraws.size());
  g_redraws.push_back(std::move(r));
  return g_redraws.size() - 1;
}

std::optional<uint32_t> ParseNumber(const std::string& text) {
  if (text.empty()) {
    return std::nullopt;
  }
  char* end = nullptr;
  const unsigned long long v = std::strtoull(text.c_str(), &end, 0);  // 0x.. allowed
  if (*end != '\0' || v > UINT32_MAX) {
    return std::nullopt;
  }
  return uint32_t(v);
}

// "WxH" (an added texture's game size), or 0 x 0.
std::pair<uint32_t, uint32_t> ParseSize(const std::string& text) {
  const size_t x = text.find_first_of("xX");
  if (x == std::string::npos) {
    return {0, 0};
  }
  auto w = ParseNumber(text.substr(0, x)), h = ParseNumber(text.substr(x + 1));
  return w && h ? std::pair{*w, *h} : std::pair<uint32_t, uint32_t>{0, 0};
}

// Adds a TOC's ByHash and ById lines unless an earlier TOC has them.
void AddToc(const std::filesystem::path& toc, const std::filesystem::path& root,
            const std::string& root_label, bool imperial, size_t& skipped) {
  const std::filesystem::path dir = toc.parent_path();
  const std::string label = root_label + "/" + toc.lexically_relative(root).generic_string();
  const std::string text = toc_xml::Read(toc);
  size_t lines = 0, missing = 0, used = 0;
  auto redraw_of = [&](const std::string& head, const std::string& where) -> std::optional<size_t> {
    lines++;
    const std::string file = toc_xml::Attribute(head, "File");
    if (file.empty()) {
      SBX_LOG_WARN("texture library: {}: {}: a Bitmap without a File; skipped", label, where);
      skipped++;
      return std::nullopt;
    }
    const std::filesystem::path path = toc_xml::FileIn(dir, file);
    if (path.empty()) {
      missing++;  // Not redrawn (yet): a TOC can list every bitmap.
      return std::nullopt;
    }
    const std::filesystem::path relative = path.lexically_relative(root);
    bool sdf = false;
    for (auto part = relative.begin(); part != relative.end(); ++part) {
      if (std::next(part) != relative.end() && Upper(part->string()) == "SDF") {
        sdf = true;
      }
    }
    auto r = AddRedraw(path, root_label + "/" + relative.generic_string(), sdf);
    if (!r) {
      skipped++;
    }
    return r;
  };

  for (const toc_xml::Element& section : toc_xml::Elements(text, "ByHash")) {
    for (const toc_xml::Element& line : toc_xml::Elements(section.body, "Bitmap")) {
      const auto hash = ParseHash(toc_xml::Attribute(line.head, "Hash"));
      if (!hash) {
        lines++;
        SBX_LOG_WARN("texture library: {}: a ByHash Bitmap without a 16-digit Hash; skipped",
                     label);
        skipped++;
        continue;
      }
      uint32_t id = kAnyId;
      if (const std::string text_id = toc_xml::Attribute(line.head, "Id"); !text_id.empty()) {
        auto n = ParseNumber(text_id);
        if (!n) {
          lines++;
          SBX_LOG_WARN("texture library: {}: Hash {:016X}: Id {} isn't a number; skipped", label,
                       *hash, text_id);
          skipped++;
          continue;
        }
        id = *n;
      }
      auto r = redraw_of(line.head, std::format("Hash {:016X}", *hash));
      if (!r) {
        continue;
      }
      auto& list = g_by_hash[*hash];
      if (std::any_of(list.begin(), list.end(),
                      [&](const HashLine& h) { return h.id == id && h.imperial == imperial; })) {
        continue;  // an earlier table's (or line's) wins
      }
      list.push_back({id, *r, imperial});
      if (id != kAnyId) {
        g_scoped_ids.insert(id);
      }
      used++;
    }
  }
  for (const toc_xml::Element& section : toc_xml::Elements(text, "ById")) {
    for (const toc_xml::Element& xpr : toc_xml::Elements(section.body, "Xpr")) {
      const auto id = ParseNumber(toc_xml::Attribute(xpr.head, "Id"));
      const std::string pack_text = toc_xml::Attribute(xpr.head, "Pack");
      const auto pack = pack_text.empty() ? std::optional<uint32_t>(0) : ParseNumber(pack_text);
      if (!id || !pack) {
        SBX_LOG_WARN("texture library: {}: an Xpr without a numeric Id (or Pack); skipped",
                     label);
        skipped++;
        continue;
      }
      for (const toc_xml::Element& line : toc_xml::Elements(xpr.body, "Bitmap")) {
        const auto index = ParseNumber(toc_xml::Attribute(line.head, "Index"));
        if (!index || *index >= kMaxRecords) {
          lines++;
          SBX_LOG_WARN("texture library: {}: id {}: a Bitmap without an Index below {}; skipped",
                       label, *id, kMaxRecords);
          skipped++;
          continue;
        }
        auto r = redraw_of(line.head, std::format("id {} texture {}", *id, *index));
        if (!r) {
          continue;
        }
        const auto [w, h] = ParseSize(toc_xml::Attribute(line.head, "Size"));
        if (g_by_id[{*id, *pack}].emplace(*index, IndexLine{*r, w, h, imperial}).second) {
          used++;
        }
      }
    }
  }
  if (lines) {
    SBX_LOG_INFO("texture library: {}: {} lines, {} of their files there, {} used", label, lines,
                 lines - missing, used);
  }
}

// Logs DDS files under `root` that no line names.
void LogUnnamed(const std::filesystem::path& root, const std::string& label) {
  std::error_code ec;
  size_t unnamed = 0;
  std::string first;
  std::filesystem::recursive_directory_iterator walk(
      root, std::filesystem::directory_options::skip_permission_denied, ec),
      end;
  for (; !ec && walk != end; walk.increment(ec)) {
    if (walk->is_regular_file(ec) && Upper(walk->path().extension().string()) == ".DDS" &&
        !g_redraw_by_path.count(walk->path())) {
      if (!unnamed++) {
        first = walk->path().lexically_relative(root).generic_string();
      }
    }
  }
  if (unnamed) {
    SBX_LOG_WARN("texture library: {}: {} DDS files no TOC line names (not used; {} first)",
                 label, unnamed, first);
  }
}

struct XprView {
  uint32_t offset = 0, header_size = 0, data_size = 0, count = 0;

  uint32_t DataStart() const { return offset + 12 + header_size; }
  uint32_t End() const { return DataStart() + data_size; }
};

bool ReadXpr(const std::vector<uint8_t>& f, uint32_t offset, XprView& x, std::string& error) {
  if (uint64_t(offset) + 16 > f.size() || LoadBE32(&f[offset]) != kXpr2Magic) {
    error = "no XPR2 at " + Hex(offset);
    return false;
  }
  x.offset = offset;
  x.header_size = LoadBE32(&f[offset + 4]);
  x.data_size = LoadBE32(&f[offset + 8]);
  x.count = LoadBE32(&f[offset + 12]);
  if (uint64_t(offset) + 12 + x.header_size + x.data_size > f.size() ||
      16 + uint64_t(x.count) * 16 > 12 + uint64_t(x.header_size)) {
    error = "the XPR2 at " + Hex(offset) + " is cut short";
    return false;
  }
  for (uint32_t i = 0; i < x.count; i++) {
    const uint8_t* r = &f[offset + 16 + 16 * i];
    if (uint64_t(LoadBE32(r + 4)) + LoadBE32(r + 8) > 12 + uint64_t(x.header_size) ||
        LoadBE32(r + 12) >= 12 + x.header_size) {
      error = "the XPR2 at " + Hex(offset) + ": record " + std::to_string(i) +
              " points past its header block";
      return false;
    }
  }
  return true;
}

// Header offsets are from the XPR2's +12.
struct Record {
  uint32_t type = 0, header = 0, header_size = 0;
  std::string name;
};

Record ReadRecord(const std::vector<uint8_t>& f, const XprView& x, uint32_t i) {
  Record r;
  const uint8_t* at = &f[x.offset + 16 + 16 * i];
  r.type = LoadBE32(at);
  r.header = LoadBE32(at + 4);
  r.header_size = LoadBE32(at + 8);
  uint64_t name = uint64_t(x.offset) + 12 + LoadBE32(at + 12);
  for (; name < x.DataStart() && f[name]; name++) {
    r.name.push_back(char(f[name]));
  }
  return r;
}

bool TextureSize(const std::vector<uint8_t>& f, const XprView& x, const Record& r,
                 uint32_t& width, uint32_t& height) {
  if (r.type != kTx2dType || r.header_size < kTextureHeaderSize ||
      uint64_t(r.header) + r.header_size > 12 + uint64_t(x.header_size)) {
    return false;
  }
  const uint32_t size = LoadBE32(&f[x.offset + 12 + r.header + kTextureFetch + 8]);
  width = (size & 0x1FFF) + 1;
  height = ((size >> 13) & 0x1FFF) + 1;
  return true;
}

// Tiled, no mips, as the game's DXT textures are. `data` is from the data block's start.
std::vector<uint8_t> NewTextureHeader(uint32_t width, uint32_t height, uint32_t data) {
  const uint32_t pitch = Align((width + 3) / 4, 32) * 4;  // texels
  const uint32_t words[13] = {
      3, 1, 0, 0, 0, 0xFFFF0000, 0xFFFF0000,
      0x80000002 | (pitch / 32) << 22,       // tiled, a texture; its pitch
      kDxt1 | 1 << 6 | data,                 // format, endian 8-in-16, the base address
      (width - 1) | (height - 1) << 13,      // size
      0xD10,                                 // swizzle
      0,                                     // mip levels 0 to 0
      0xA00,                                 // no mip address
  };
  std::vector<uint8_t> header(kTextureHeaderSize);
  for (uint32_t k = 0; k < 13; k++) {
    StoreBE32(&header[4 * k], words[k]);
  }
  return header;
}

// Rebuilds the XPR2 with records up to `last`. Numbers without an added line
// repeat the last texture. Each added texture gets its own data page, marked
// with the id and number so another texture's data can't pass for it.
std::vector<uint8_t> MakeAgain(const std::vector<uint8_t>& f, const XprView& x, uint32_t id,
                               const std::map<uint32_t, Listed>& added, uint32_t last,
                               std::vector<Listed>& made, std::vector<uint32_t>& repeated) {
  struct Out {
    uint32_t type;
    std::vector<uint8_t> header;
    std::string name;
  };
  std::vector<Out> records;
  for (uint32_t i = 0; i < x.count; i++) {
    Record r = ReadRecord(f, x, i);
    const uint8_t* h = &f[x.offset + 12 + r.header];
    records.push_back({r.type, std::vector<uint8_t>(h, h + r.header_size), r.name});
  }
  const uint32_t data_end = Align(x.data_size, 4096);
  uint32_t pages = 0;
  for (uint32_t i = x.count; i <= last; i++) {
    auto it = added.find(i);
    if (it != added.end()) {
      Listed t = it->second;
      t.game_width = std::clamp<uint32_t>(t.game_width ? t.game_width : t.full_width, 1, 8192);
      t.game_height =
          std::clamp<uint32_t>(t.game_height ? t.game_height : t.full_height, 1, 8192);
      t.added = true;
      if (t.name.empty()) {
        t.name = "added_" + std::to_string(i);
      }
      records.push_back(
          {kTx2dType, NewTextureHeader(t.game_width, t.game_height, data_end + 4096 * pages),
           t.name});
      pages++;
      made.push_back(std::move(t));
    } else if (x.count > 0) {
      Out again = records[x.count - 1];
      records.push_back(std::move(again));
      repeated.push_back(i);
    } else {
      // No texture to repeat: a blank 8 x 8 one.
      records.push_back(
          {kTx2dType, NewTextureHeader(8, 8, data_end + 4096 * pages), "added_" + std::to_string(i)});
      pages++;
      repeated.push_back(i);
    }
  }

  // The header block (offsets from +12): the records from +4, 4 zero bytes,
  // the names, then the headers from the next 16 bytes; to 2048 bytes.
  const uint32_t n = uint32_t(records.size());
  const uint32_t names_start = 4 + 16 * n + 4;
  uint32_t names_size = 0;
  for (const Out& r : records) {
    names_size += uint32_t(r.name.size()) + 1;
  }
  const uint32_t headers_start = Align(names_start + names_size, 16);
  uint32_t headers_end = headers_start;
  for (const Out& r : records) {
    headers_end = Align(headers_end + uint32_t(r.header.size()), 4);
  }
  const uint32_t header_size = Align(headers_end, 2048);
  const uint32_t data_size = data_end + 4096 * pages;

  std::vector<uint8_t> out(f.begin(), f.begin() + x.offset);
  const size_t xpr = out.size();
  out.resize(xpr + 12 + header_size + data_size, 0);
  uint8_t* p = &out[xpr];
  StoreBE32(p, kXpr2Magic);
  StoreBE32(p + 4, header_size);
  StoreBE32(p + 8, data_size);
  StoreBE32(p + 12, n);
  uint32_t name_at = names_start, header_at = headers_start;
  for (uint32_t i = 0; i < n; i++) {
    const Out& r = records[i];
    uint8_t* rec = p + 16 + 16 * i;
    StoreBE32(rec, r.type);
    StoreBE32(rec + 4, header_at);
    StoreBE32(rec + 8, uint32_t(r.header.size()));
    StoreBE32(rec + 12, name_at);
    std::memcpy(p + 12 + header_at, r.header.data(), r.header.size());
    std::memcpy(p + 12 + name_at, r.name.data(), r.name.size());
    name_at += uint32_t(r.name.size()) + 1;
    header_at = Align(header_at + uint32_t(r.header.size()), 4);
  }
  // The data: the XPR2's own, then the added textures' pages.
  uint8_t* data = p + 12 + header_size;
  std::memcpy(data, &f[x.DataStart()], x.data_size);
  for (uint32_t k = 0; k < pages; k++) {
    uint8_t* page = data + data_end + 4096 * k;
    std::memcpy(page, "SBXT", 4);
    StoreBE32(page + 4, id);
    StoreBE32(page + 8, x.count + k);
  }
  out.insert(out.end(), f.begin() + x.End(), f.end());
  return out;
}

bool AtTheEnd(const std::vector<uint8_t>& f, const XprView& x) {
  return std::all_of(f.begin() + x.End(), f.end(), [](uint8_t b) { return b == 0; });
}

std::vector<uint32_t> XprsIn(const std::vector<uint8_t>& f) {
  std::vector<uint32_t> found;
  std::string error;
  for (size_t at = 0; at + 16 <= f.size();) {
    XprView x;
    if (LoadBE32(&f[at]) == kXpr2Magic && ReadXpr(f, uint32_t(at), x, error)) {
      found.push_back(uint32_t(at));
      at = x.End();
    } else {
      at += 4;
    }
  }
  return found;
}

// After XPR::Create: record `index`'s name and fetch constant (host-order words).
bool CreatedTexture(uint8_t* base, uint32_t object, uint32_t file, uint32_t index,
                    std::string& name, uint32_t fetch[6]) {
  const uint32_t header = guest::LoadU32(base, object + kXprHeader);
  const uint32_t records = guest::LoadU32(base, object + kXprRecords);
  const uint32_t count = guest::LoadU32(base, object + kXprRecordCount);
  if (!header || !records || index >= count) {
    return false;
  }
  const uint32_t header_size = guest::LoadU32(base, file + 4);
  const uint32_t record = records + 16 * index;
  // The record's offset is from the header block's start (it may have
  // been made a pointer, as the name's is).
  uint32_t offset = guest::LoadU32(base, record + 4);
  uint32_t texture = offset < header_size ? header + offset : offset;
  uint32_t name_at = guest::LoadU32(base, record + 12);
  name.clear();
  for (uint32_t i = 0; i < 32 && name_at; i++) {
    char c = char(guest::LoadU8(base, name_at + i));
    if (!c) {
      break;
    }
    name.push_back(c);
  }
  for (uint32_t i = 0; i < 6; i++) {
    fetch[i] = guest::LoadU32(base, texture + kTextureFetch + 4 * i);
  }
  return true;
}

// Every texture in id 71: the particles.
constexpr char kEffectTextureName[] = "TSPEFFECT";

// Gives the renderer each texture's name (--shader_id_view), and marks effect
// textures for its AO. Others are unmarked in case they reuse an effect
// texture's memory.
void NoteTextures(uint8_t* base, uint32_t object, uint32_t file) {
  const uint32_t count = guest::LoadU32(base, object + kXprRecordCount);
  std::string name;
  uint32_t fetch[6];
  for (uint32_t i = 0; i < count; i++) {
    if (!CreatedTexture(base, object, file, i, name, fetch)) {
      continue;
    }
    const uint32_t page = texture_library::PhysicalPage(fetch[1] & 0xFFFFF000);
    renderer::replaced::SetEffectPage(page, name == kEffectTextureName);
    uint32_t fetch_page, format, width, height;
    if (renderer::replaced::GameTexture(fetch, fetch_page, format, width, height)) {
      renderer::material_names::Register(page, format, width, height, name);
    }
  }
}

// The entry for texture `index` drawn from redraw `r`, or nothing (logged).
// `game_width/height`: the size the game texture must have (0: any).
std::optional<renderer::replaced::Entry> MakeEntry(uint8_t* base, uint32_t object, uint32_t file,
                                                   uint32_t index, size_t r, uint32_t game_width,
                                                   uint32_t game_height, const std::string& how) {
  const Redraw& redraw = g_redraws[r];
  std::string name;
  uint32_t fetch[6];
  renderer::replaced::Entry entry;
  if (!CreatedTexture(base, object, file, index, name, fetch) ||
      !renderer::replaced::GameTexture(fetch, entry.page, entry.guest_format, entry.width,
                                       entry.height)) {
    SBX_LOG_WARN("texture library: {}: texture {} isn't a 2D texture after XPR::Create; {} "
                 "not used",
                 how, index, redraw.label);
    return std::nullopt;
  }
  if (game_width && (entry.width != game_width || entry.height != game_height)) {
    SBX_LOG_WARN("texture library: {}: {} is {}x{}, {}x{} when prepared; skipped", how, name,
                 entry.width, entry.height, game_width, game_height);
    return std::nullopt;
  }
  // The header holds the data's virtual address: the GPU's page is the
  // physical one.
  entry.page = texture_library::PhysicalPage(fetch[1] & 0xFFFFF000);
  entry.hash_size = 4096;
  entry.data_hash = renderer::replaced::HashGuest(base, entry.page, entry.hash_size);
  entry.file = redraw.file;
  entry.offset = 0;
  entry.size = redraw.size;
  entry.full_width = redraw.width;
  entry.full_height = redraw.height;
  entry.levels = redraw.levels;
  entry.name = name;
  entry.spread = redraw.spread;
  entry.glow_strength = redraw.glow_strength;
  entry.glow_radius = redraw.glow_radius;
  return entry;
}

// Registers `entry` (from redraw `r`), logged once per page and redraw.
void Use(renderer::replaced::Entry entry, size_t r, const std::string& how) {
  const Redraw& redraw = g_redraws[r];
  const std::string name = entry.name;
  const uint32_t page = entry.page, width = entry.width, height = entry.height;
  renderer::replaced::Register(std::move(entry));
  std::lock_guard lock(g_logged_mutex);
  if (g_logged.insert({page, r}).second) {
    // A different shape stretches the redraw over the game's texture.
    const bool same_shape =
        uint64_t(redraw.width) * height * 100 >= uint64_t(width) * redraw.height * 99 &&
        uint64_t(width) * redraw.height * 100 >= uint64_t(redraw.width) * height * 99;
    SBX_LOG_INFO_IF(log_texture_library,
                    "texture library: {} ({}x{} at {:08X}, {}) drawn from {} ({}x{}{}){}", name,
                    width, height, page << 12, how, redraw.label, redraw.width, redraw.height,
                    redraw.spread > 0.0f ? ", a distance field" : "",
                    same_shape ? "" : "; not the same shape, so it's stretched");
  }
}

bool RegisterTexture(uint8_t* base, uint32_t object, uint32_t file, uint32_t index, size_t r,
                     uint32_t game_width, uint32_t game_height, const std::string& how) {
  auto entry = MakeEntry(base, object, file, index, r, game_width, game_height, how);
  if (!entry) {
    return false;
  }
  Use(std::move(*entry), r, how);
  return true;
}

// A texture with an imperial redraw and the redraw used while metric, if
// any: the one units picks now is registered, and both are kept for a swap.
bool RegisterSwap(uint8_t* base, uint32_t object, uint32_t file, uint32_t index, size_t imperial_r,
                  std::optional<size_t> metric_r, uint32_t game_width, uint32_t game_height,
                  const std::string& how) {
  auto imperial = MakeEntry(base, object, file, index, imperial_r, game_width, game_height, how);
  if (!imperial) {
    return false;
  }
  std::optional<renderer::replaced::Entry> metric;
  if (metric_r) {
    metric = MakeEntry(base, object, file, index, *metric_r, game_width, game_height, how);
  }
  const uint32_t page = imperial->page;
  {
    std::lock_guard lock(g_swap_mutex);
    g_swaps[page] = Swap{*imperial, metric};
  }
  if (units::Imperial()) {
    Use(std::move(*imperial), imperial_r, how + " (imperial)");
  } else if (metric) {
    Use(std::move(*metric), *metric_r, how);
  } else {
    renderer::replaced::Unregister({page});  // an imperial one left from before
  }
  return true;
}

// Units changed: each texture with an imperial redraw gets the redraw units
// now picks (or the game's own), on screen from the next frame.
void SwapUnits() {
  const bool imperial = units::Imperial();
  std::vector<renderer::replaced::Entry> use;
  std::vector<uint32_t> pages, dropped;
  {
    std::lock_guard lock(g_swap_mutex);
    for (const auto& [page, s] : g_swaps) {
      pages.push_back(page);
      if (imperial) {
        use.push_back(s.imperial);
      } else if (s.metric) {
        use.push_back(*s.metric);
      } else {
        dropped.push_back(page);
      }
    }
  }
  if (pages.empty()) {
    return;
  }
  for (renderer::replaced::Entry& e : use) {
    renderer::replaced::Register(std::move(e));
  }
  renderer::replaced::Unregister(dropped);
  renderer::replaced::MarkSwapped(pages);
  SBX_LOG_INFO("texture library: units {}: {} unit pictures swapped", imperial ? "imperial" : "metric",
               pages.size());
}

}  // namespace

namespace texture_library {

std::vector<Hashed> ContentHashes(const uint8_t* x, size_t size) {
  if (size < 16 || LoadBE32(x) != kXpr2Magic) {
    return {};
  }
  const uint32_t header_size = LoadBE32(x + 4);
  const uint32_t data_size = LoadBE32(x + 8);
  const uint32_t count = LoadBE32(x + 12);
  const size_t data = 12 + size_t(header_size);
  if (count == 0 || 16 + 16 * size_t(count) > data || data > size) {
    return {};
  }
  const size_t length = std::min(size_t(data_size), size - data);

  struct Texture {
    uint32_t record, format, width, height, pitch, base, mip_address;
    bool packed_mips, cube;
  };
  std::vector<Texture> textures;
  for (uint32_t i = 0; i < count; i++) {
    const uint8_t* record = x + 16 + 16 * size_t(i);
    const uint32_t type = LoadBE32(record);
    if (type != kTx2d && type != kTxcm) {
      continue;
    }
    // The fetch constant: at +0x1C in the 52-byte header, +0x18 in the
    // 48-byte one of older packs.
    const size_t fetch =
        12 + size_t(LoadBE32(record + 4)) + (LoadBE32(record + 8) < 52 ? 0x18 : 0x1C);
    if (fetch + 24 > data) {
      return {};
    }
    const uint8_t* f = x + fetch;
    const uint32_t f0 = LoadBE32(f), f1 = LoadBE32(f + 4), f2 = LoadBE32(f + 8),
                   f5 = LoadBE32(f + 20);
    textures.push_back({i, f1 & 0x3F, (f2 & 0x1FFF) + 1, ((f2 >> 13) & 0x1FFF) + 1,
                        ((f0 >> 22) & 0x1FF) * 32, f1 & ~0xFFFu, f5 & ~0xFFFu,
                        ((f5 >> 11) & 1) != 0, type == kTxcm});
  }

  std::vector<Hashed> out;
  for (const Texture& t : textures) {
    uint32_t texels, bytes;
    if (t.cube || !BlockOf(t.format, texels, bytes)) {
      continue;
    }
    // Level 0's stored size: its pitch in blocks (32 for a packed-mip
    // texture whose power-of-two width or height is 16 or less) by its
    // height in blocks, both padded to 32, 4 KiB aligned.
    const bool small_packed =
        t.packed_mips && std::min(NextPowerOfTwo(t.width), NextPowerOfTwo(t.height)) <= 16;
    const uint32_t pitch_blocks =
        small_packed ? 32 : ((std::max(t.pitch, t.width) + texels - 1) / texels + 31) & ~31u;
    const uint32_t rows = ((t.height + texels - 1) / texels + 31) & ~31u;
    const size_t level0 = (size_t(pitch_blocks) * rows * bytes + 4095) & ~size_t(4095);
    // Cut at the next texture's start and the data's end.
    size_t next = length;
    for (const Texture& o : textures) {
      for (uint32_t start : {o.base, o.mip_address}) {
        if (start > t.base && start < next) {
          next = start;
        }
      }
    }
    const size_t end = std::min({size_t(t.base) + level0, next, length});
    if (t.base >= end) {
      continue;
    }
    const uint64_t seed =
        uint64_t(t.format) << 32 | uint64_t(t.width - 1) << 16 | uint64_t(t.height - 1);
    out.push_back({t.record, base::Hash64(x + data + t.base, end - t.base, seed)});
  }
  return out;
}

void Scan(const std::vector<Source>& sources) {
  g_redraws.clear();
  g_redraw_by_path.clear();
  g_by_hash.clear();
  g_by_id.clear();
  g_scoped_ids.clear();
  g_packs.clear();
  g_appended.clear();
  g_appended_index.clear();
  {
    std::lock_guard lock(g_swap_mutex);
    g_swaps.clear();
  }
  if (!g_listening) {
    g_listening = true;
    sbx::settings::AddChangeListener([](const sbx::SettingBase& setting) {
      if (setting.name() == "units") {
        SwapUnits();
      }
    });
  }
  size_t skipped = 0;
  for (const Source& s : sources) {
    for (const std::filesystem::path& toc : s.tocs) {
      AddToc(toc, s.root, s.label, s.imperial, skipped);
    }
  }
  for (const Source& s : sources) {
    if (!s.tocs.empty()) {
      LogUnnamed(s.root, s.label);
    }
  }

  if (g_redraws.empty() && skipped == 0) {
    return;
  }
  size_t fields = 0;
  for (const Redraw& r : g_redraws) {
    fields += r.spread > 0.0f;
  }
  size_t by_id = 0;
  for (const auto& [key, lines] : g_by_id) {
    by_id += lines.size();
  }
  SBX_LOG_INFO("texture library: {} redraws ({} distance fields), {} hashes, {} textures by id "
               "in {} packs; {} lines skipped",
               g_redraws.size(), fields, g_by_hash.size(), by_id, g_by_id.size(), skipped);
}

std::optional<size_t> Append(uint32_t id, uint32_t pack, const std::filesystem::path& file,
                             const std::string& label) {
  const std::optional<size_t> redraw = AddRedraw(file, label, false);
  if (!redraw) {
    return std::nullopt;
  }
  const size_t handle = g_next_handle++;
  g_appended[{id, pack}].push_back({handle, *redraw});
  return handle;
}

std::optional<uint32_t> AppendedIndex(size_t handle) {
  const auto it = g_appended_index.find(handle);
  if (it == g_appended_index.end()) {
    return std::nullopt;
  }
  return it->second;
}

std::vector<uint32_t> Ids() {
  std::set<uint32_t> ids(g_scoped_ids);
  for (const auto& [key, lines] : g_by_id) {
    ids.insert(key.first);
  }
  for (const auto& [key, lines] : g_appended) {
    ids.insert(key.first);
  }
  return {ids.begin(), ids.end()};
}

std::vector<uint8_t> Prepare(uint32_t id, const std::vector<uint8_t>& base,
                             const std::string& base_label) {
  std::vector<uint8_t> file = base;
  bool made_again = false;
  const std::vector<uint32_t> offsets = XprsIn(file);
  std::string error;
  // The packs the lines name that the file doesn't have.
  for (auto it = g_by_id.lower_bound({id, 0}); it != g_by_id.end() && it->first.first == id;
       ++it) {
    if (it->first.second >= offsets.size()) {
      SBX_LOG_WARN("texture library: id {} ({}) has {} XPR2s; the lines for pack {} aren't used",
                   id, base_label, offsets.size(), it->first.second);
    }
  }
  for (auto it = g_appended.lower_bound({id, 0}); it != g_appended.end() && it->first.first == id; ++it) {
    if (it->first.second >= offsets.size()) {
      SBX_LOG_WARN("texture library: id {} ({}) has {} XPR2s; {} textures added to pack {} aren't", id, base_label,
                   offsets.size(), it->second.size(), it->first.second);
    }
  }
  for (uint32_t pack = 0; pack < offsets.size(); pack++) {
    XprView x;
    // Earlier packs made again move the later ones by the same amount.
    const uint32_t offset = XprsIn(file)[pack];
    if (!ReadXpr(file, offset, x, error)) {
      continue;
    }
    const std::string label =
        "id " + std::to_string(id) + (offsets.size() > 1 ? " pack " + std::to_string(pack) : "");
    std::vector<Listed> listed;
    std::map<uint32_t, Listed> added;
    uint32_t last = 0;
    if (auto lines = g_by_id.find({id, pack}); lines != g_by_id.end()) {
      for (const auto& [index, line] : lines->second) {
        const Redraw& r = g_redraws[line.redraw];
        Listed t;
        t.index = index;
        t.redraw = line.redraw;
        t.imperial = line.imperial && index < x.count;
        t.full_width = r.width;
        t.full_height = r.height;
        if (index >= x.count) {
          t.game_width = line.game_width;
          t.game_height = line.game_height;
          last = std::max(last, index);
          added.emplace(index, t);
          continue;
        }
        Record record = ReadRecord(file, x, index);
        if (!TextureSize(file, x, record, t.game_width, t.game_height)) {
          SBX_LOG_WARN("texture library: {}: record {} ({}) isn't a texture; {} not used", label,
                       index, record.name, r.label);
          continue;
        }
        t.name = record.name;
        listed.push_back(std::move(t));
      }
    }
    // Appended textures: after the pack's and the TOCs' added ones.
    std::vector<std::pair<size_t, uint32_t>> appended;  // handle, number
    if (auto lines = g_appended.find({id, pack}); lines != g_appended.end()) {
      uint32_t next = added.empty() ? x.count : last + 1;
      for (const auto& [handle, redraw] : lines->second) {
        const Redraw& r = g_redraws[redraw];
        Listed t;
        t.index = next;
        t.redraw = redraw;
        t.full_width = r.width;
        t.full_height = r.height;
        added.emplace(next, t);
        appended.push_back({handle, next});
        last = next++;
      }
    }
    const size_t replaced_count = listed.size();
    if (!added.empty()) {
      const size_t wanted = last + 1 - x.count;
      if (!AtTheEnd(file, x)) {
        SBX_LOG_WARN("texture library: {}: the pack isn't at the end of its file, so it can't "
                     "grow; {} added textures not added",
                     label, wanted);
      } else {
        std::vector<Listed> made;
        std::vector<uint32_t> repeated;
        file = MakeAgain(file, x, id, added, last, made, repeated);
        made_again = true;
        ReadXpr(file, offset, x, error);
        for (Listed& t : made) {
          listed.push_back(std::move(t));
        }
        for (const auto& [handle, number] : appended) {
          g_appended_index[handle] = number;
        }
        if (!repeated.empty()) {
          std::string numbers;
          for (uint32_t i : repeated) {
            numbers += (numbers.empty() ? "" : ", ") + std::to_string(i);
          }
          SBX_LOG_WARN("texture library: {}: textures {} have no line: the pack's last texture "
                       "again",
                       label, numbers);
        }
      }
    }
    // Known by its header bytes at XPR::Create: for its lines by number,
    // and for hash lines kept to this id.
    if (listed.empty() && !g_scoped_ids.count(id)) {
      continue;
    }
    const uint64_t hash = base::Hash64(&file[x.offset], 12 + size_t(x.header_size));
    if (auto it = g_packs.find(hash); it != g_packs.end()) {
      SBX_LOG_WARN("texture library: {}'s pack has the same header as {}'s; {}'s lines are used",
                   label, it->second.label, it->second.label);
      continue;
    }
    Pack& p = g_packs[hash];
    p.id = id;
    p.label = label;
    if (!listed.empty()) {
      SBX_LOG_INFO_IF(log_texture_library,
                      "texture library: {} ({}): {} textures replaced, {} added", label, base_label,
                      replaced_count, listed.size() - replaced_count);
    }
    p.textures = std::move(listed);
  }
  return made_again ? file : std::vector<uint8_t>{};
}

uint32_t PhysicalPage(uint32_t address) {
  uint32_t physical = address & 0x1FFFFFFF;
  if (address >= 0xE0000000) {
    physical += 0x1000;
  }
  return (physical & 0x1FFFFFFF) >> 12;
}

}  // namespace texture_library

// XPR::Create (sub_8257C880): r3 the XPR object, r4 the XPR2 as loaded.
// Textures are hashed before the original relocates them, and registered after:
// by number first, then by hash (id-scoped lines before global ones).
uint32_t texture_library::CreateXpr(guest::Guest& g, game::XPR* xpr, uint32_t file) {
  uint8_t* base = g.base;
  const uint32_t object = guest::AddressOf(xpr);
  const Pack* pack = nullptr;
  std::vector<texture_library::Hashed> hashed;
  if (file && (!g_packs.empty() || !g_by_hash.empty()) &&
      guest::LoadU32(base, file) == kXpr2Magic) {
    const uint32_t header_size = guest::LoadU32(base, file + 4);
    const uint32_t data_size = guest::LoadU32(base, file + 8);
    // Past any XPR2 the game loads: a header that isn't one.
    if (header_size <= (64u << 20) && data_size <= (1u << 30)) {
      if (!g_packs.empty()) {
        auto it = g_packs.find(base::Hash64(base + file, 12 + size_t(header_size)));
        if (it != g_packs.end()) {
          pack = &it->second;
        }
      }
      if (!g_by_hash.empty()) {
        hashed = texture_library::ContentHashes(base + file, 12 + size_t(header_size) + data_size);
      }
    }
  }
  const uint32_t created = game::XprCreate(g, xpr, file);
  if (file && guest::LoadU32(base, file) == kXpr2Magic) {
    NoteTextures(base, object, file);
  }
  if (!pack && hashed.empty()) {
    return created;
  }

  std::set<uint32_t> done;
  if (pack) {
    for (const Listed& t : pack->textures) {
      const std::string how = pack->label + " texture " + std::to_string(t.index);
      if (t.imperial ? RegisterSwap(base, object, file, t.index, t.redraw, std::nullopt, t.game_width,
                                    t.game_height, how)
                     : RegisterTexture(base, object, file, t.index, t.redraw, t.game_width,
                                       t.game_height, how)) {
        done.insert(t.index);
      }
    }
  }
  for (const texture_library::Hashed& h : hashed) {
    if (done.count(h.record)) {
      continue;
    }
    auto it = g_by_hash.find(h.hash);
    if (it == g_by_hash.end()) {
      continue;
    }
    // A line kept to this pack's id before one for any id; an imperial line
    // and the line used while metric are both kept (units picks, and swaps).
    const HashLine* line = nullptr;
    const HashLine* imperial_line = nullptr;
    auto better = [&](const HashLine* now, const HashLine& l) {
      return !now || (pack && l.id == pack->id && now->id == kAnyId);
    };
    for (const HashLine& l : it->second) {
      if (l.id != kAnyId && !(pack && l.id == pack->id)) {
        continue;
      }
      const HashLine*& slot = l.imperial ? imperial_line : line;
      if (better(slot, l)) {
        slot = &l;
      }
    }
    const HashLine* named = imperial_line ? imperial_line : line;
    if (!named) {
      continue;
    }
    const std::string how =
        std::format("hash {:016X}{}", h.hash, named->id == kAnyId ? "" : " in id " + std::to_string(named->id));
    if (imperial_line) {
      RegisterSwap(base, object, file, h.record, imperial_line->redraw,
                   line ? std::optional<size_t>(line->redraw) : std::nullopt, 0, 0, how);
    } else {
      RegisterTexture(base, object, file, h.record, line->redraw, 0, 0, how);
    }
  }
  return created;
}
extern "C" GUEST_FUNC(sub_8257C880) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = texture_library::CreateXpr(g, guest::At<game::XPR>(ctx.r3.u32), ctx.r4.u32);
}
