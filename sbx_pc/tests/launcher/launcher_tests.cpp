// Launcher and installer tests on disc images made here, so no game data is
// needed. The installs from the real discs are run by run_image_tests.ps1.

#include "launcher/car_addons.h"
#include "launcher/car_saves.h"
#include "launcher/engine_info.h"
#include "launcher/engine_tables.h"
#include "launcher/game_data.h"
#include "launcher/hashing.h"
#include "launcher/identify.h"
#include "launcher/image_map.h"
#include "launcher/image_translation.h"
#include "launcher/install.h"
#include "launcher/loose_data.h"
#include "launcher/manifests.h"
#include "launcher/overlay_files.h"
#include "launcher/mods.h"
#include "launcher/part_addons.h"
#include "launcher/part_tables.h"
#include "launcher/paths.h"
#include "launcher/profiles.h"
#include "launcher/settings_files.h"
#include "launcher/table_dump.h"
#include "launcher/table_patch.h"
#include "launcher/xml.h"

#include "game/table_rows.h"

#include "base/settings_scope.h"

#include <array>
#include <bit>
#include <cmath>
#include <zstd.h>

#ifdef _WIN32
#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace launcher;

namespace {

int failures = 0;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
      ++failures;                                                              \
    }                                                                          \
  } while (0)

std::vector<uint8_t> Bytes(std::string_view text) { return {text.begin(), text.end()}; }

void Be32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
  b[at] = uint8_t(v >> 24);
  b[at + 1] = uint8_t(v >> 16);
  b[at + 2] = uint8_t(v >> 8);
  b[at + 3] = uint8_t(v);
}

void Le32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
  b[at] = uint8_t(v);
  b[at + 1] = uint8_t(v >> 8);
  b[at + 2] = uint8_t(v >> 16);
  b[at + 3] = uint8_t(v >> 24);
}

// A small XDBF: one achievement, its picture and the title icon, Japanese text.
std::vector<uint8_t> FakeXdbf() {
  std::vector<uint8_t> strings(14, 0), xach(14 + 36, 0), image = Bytes("PNG picture"), icon = Bytes("PNG icon");
  std::memcpy(strings.data(), "XSTR", 4);
  Be32(strings, 4, 1);
  auto add = [&](uint16_t id, std::string text) {
    strings.push_back(uint8_t(id >> 8));
    strings.push_back(uint8_t(id));
    strings.push_back(uint8_t(text.size() >> 8));
    strings.push_back(uint8_t(text.size()));
    strings.insert(strings.end(), text.begin(), text.end());
  };
  add(1, "\xE6\x92\x83\xE7\xA0\xB4");  // 撃破
  add(2, "Beat a rival");
  strings[13] = 2;
  std::memcpy(xach.data(), "XACH", 4);
  Be32(xach, 4, 1);
  xach[13] = 1;
  xach[14 + 1] = 7;   // id
  xach[14 + 3] = 1;   // name string
  xach[14 + 5] = 2;   // description
  xach[14 + 11] = 5;  // image id
  xach[14 + 13] = 30;  // points
  std::vector<std::pair<std::pair<uint16_t, uint64_t>, std::vector<uint8_t>>> entries = {
      {{1, 0x58414348}, xach}, {{3, 2}, strings}, {{2, 5}, image}, {{2, 0x8000}, icon}};
  std::vector<uint8_t> x(24 + entries.size() * 18, 0);
  std::memcpy(x.data(), "XDBF", 4);
  Be32(x, 4, 0x10000);
  Be32(x, 8, uint32_t(entries.size()));
  Be32(x, 12, uint32_t(entries.size()));
  std::vector<uint8_t> content;
  for (size_t i = 0; i < entries.size(); ++i) {
    const size_t e = 24 + i * 18;
    x[e] = uint8_t(entries[i].first.first >> 8);
    x[e + 1] = uint8_t(entries[i].first.first);
    for (int k = 0; k < 8; ++k) {
      x[e + 2 + size_t(k)] = uint8_t(entries[i].first.second >> (56 - 8 * k));
    }
    Be32(x, e + 10, uint32_t(content.size()));
    Be32(x, e + 14, uint32_t(entries[i].second.size()));
    content.insert(content.end(), entries[i].second.begin(), entries[i].second.end());
  }
  x.insert(x.end(), content.begin(), content.end());
  return x;
}

// An executable carrying what identification reads, plus a small image that
// loads (not encrypted, not compressed): "MZ" and a PE header naming .rdata
// (0x82000100), .data (0x82000200) and .XEXID (0x82000300), a table at
// 0x82000100, a string, a data pointer to it, a code pointer, an archive id
// and four bytes of the game's own in .data, and the game's resources (an
// XDBF) at 0x82000800. `other_layout`: Import Tuner Challenge's layout (the
// string and the .data words 16 bytes on, the code at 0x82000E00 instead of
// 0x82000F00, the id one higher); the test install table turns it into SBX's.
std::vector<uint8_t> FakeExecutable(uint32_t title, uint32_t media, uint8_t digest_seed,
                                    bool other_layout = false) {
  constexpr uint32_t kHeader = 0x400, kImage = 0x1000;
  std::vector<uint8_t> x(kHeader + kImage, 0);
  std::memcpy(x.data(), "XEX2", 4);
  Be32(x, 8, kHeader);  // header size
  Be32(x, 16, 0x100);   // security info
  Be32(x, 20, 3);       // header keys
  Be32(x, 24, 0x3FF);
  Be32(x, 28, 0x40);
  Be32(x, 32, 0x40006);
  Be32(x, 36, 0x60);
  Be32(x, 40, 0x2FF);
  Be32(x, 44, 0x80);
  Be32(x, 0x40, 8);  // file format: not encrypted, not compressed
  Be32(x, 0x60, media);
  Be32(x, 0x64, 1);
  Be32(x, 0x68, 1);
  Be32(x, 0x6C, title);
  x[0x72] = 1;
  x[0x73] = 1;
  const std::vector<uint8_t> xdbf = FakeXdbf();
  Be32(x, 0x80, 4 + 16);  // the resource list: one entry
  char name[9];
  std::snprintf(name, sizeof(name), "%08X", title);
  std::memcpy(x.data() + 0x84, name, 8);
  Be32(x, 0x8C, 0x82000800);
  Be32(x, 0x90, uint32_t(xdbf.size()));
  Be32(x, 0x100 + 4, kImage);
  Be32(x, 0x100 + 0x110, 0x82000000);
  for (int i = 0; i < 20; ++i) {
    x[0x100 + 0x114 + i] = uint8_t(digest_seed + i);
    x[0x100 + 0x164 + i] = uint8_t(0xA0 + i);  // header digest: not part of the identity
  }
  Be32(x, 0x100 + 0x178, 0xFD00);
  x[kHeader] = 'M';
  x[kHeader + 1] = 'Z';
  for (uint8_t i = 0; i < 8; ++i) {
    x[kHeader + 0x100 + i] = uint8_t(digest_seed * 16 + i);  // the table
  }
  Le32(x, kHeader + 0x3C, 0x40);
  std::memcpy(x.data() + kHeader + 0x40, "PE\0\0", 4);
  x[kHeader + 0x46] = 3;  // sections, no optional header
  const struct {
    const char* name;
    uint32_t va, size, flags;
  } sections[] = {{".rdata", 0x100, 0x100, 0x40000040}, {".data", 0x200, 0x100, 0xC0000040},
                  {".XEXID", 0x300, 4, 0xC2000040}};
  for (size_t i = 0; i < 3; ++i) {
    const size_t at = kHeader + 0x58 + i * 40;
    std::memcpy(x.data() + at, sections[i].name, std::strlen(sections[i].name));
    Le32(x, at + 8, sections[i].size);
    Le32(x, at + 12, sections[i].va);
    Le32(x, at + 36, sections[i].flags);
  }
  const uint32_t shift = other_layout ? 0x10 : 0;
  std::memcpy(x.data() + kHeader + 0x110 + shift, "COMMON", 6);
  Be32(x, kHeader + 0x200 + shift, 0x82000112 + shift);
  Be32(x, kHeader + 0x204 + shift, other_layout ? 0x82000E00 : 0x82000F00);
  Be32(x, kHeader + 0x208 + shift, other_layout ? 201 : 200);
  std::memcpy(x.data() + kHeader + 0x20C + shift, other_layout ? "ITC?" : "SBX!", 4);
  std::memcpy(x.data() + kHeader + 0x800, xdbf.data(), xdbf.size());
  return x;
}

// A disc image in the console's file system. `offset` places the game
// partition (0 for a trimmed image, 0xFD90000 for a full one).
std::vector<uint8_t> MakeDisc(const std::map<std::string, std::vector<uint8_t>>& files,
                              uint64_t offset = 0) {
  constexpr size_t kSector = 2048;
  struct Dir {
    std::vector<std::pair<std::string, std::string>> children;  // name, full path
  };
  std::map<std::string, Dir> dirs;
  dirs[""];
  for (const auto& [path, data] : files) {
    std::string parent;
    size_t at = 0;
    while (true) {
      const size_t slash = path.find('/', at);
      const std::string name = path.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
      const std::string full = parent.empty() ? name : parent + "/" + name;
      auto& kids = dirs[parent].children;
      if (std::find_if(kids.begin(), kids.end(), [&](auto& k) { return k.first == name; }) == kids.end()) {
        kids.push_back({name, full});
      }
      if (slash == std::string::npos) {
        break;
      }
      dirs[full];
      parent = full;
      at = slash + 1;
    }
  }
  // Layout: header at sector 32, directory tables from sector 40, then files.
  std::map<std::string, uint32_t> sector_of, size_of;
  uint32_t next = 40;
  for (auto& [path, dir] : dirs) {
    size_t bytes = 0;
    for (auto& [name, full] : dir.children) {
      bytes = (bytes + 14 + name.size() + 3) & ~size_t(3);
    }
    size_of[path] = uint32_t(bytes);
    sector_of[path] = next;
    next += uint32_t((bytes + kSector - 1) / kSector) + 1;
  }
  for (const auto& [path, data] : files) {
    sector_of[path] = next;
    size_of[path] = uint32_t(data.size());
    next += uint32_t((data.size() + kSector - 1) / kSector) + 1;
  }
  std::vector<uint8_t> image(offset + size_t(next) * kSector, 0);
  uint8_t* base = image.data() + offset;
  std::memcpy(base + 32 * kSector, "MICROSOFT*XBOX*MEDIA", 20);
  std::vector<uint8_t> head(8);
  Le32(head, 0, sector_of[""]);
  Le32(head, 4, size_of[""]);
  std::memcpy(base + 32 * kSector + 20, head.data(), 8);
  for (auto& [path, dir] : dirs) {
    std::vector<uint8_t> table(size_of[path], 0);
    size_t at = 0;
    for (size_t i = 0; i < dir.children.size(); ++i) {
      const auto& [name, full] = dir.children[i];
      const size_t size = (14 + name.size() + 3) & ~size_t(3);
      const bool is_dir = dirs.contains(full);
      // A chain down the right side: each entry's right child is the next one.
      const uint16_t right = i + 1 < dir.children.size() ? uint16_t((at + size) / 4) : 0;
      table[at + 2] = uint8_t(right);
      table[at + 3] = uint8_t(right >> 8);
      Le32(table, at + 4, sector_of[full]);
      Le32(table, at + 8, size_of[full]);
      table[at + 12] = is_dir ? 0x10 : 0x80;
      table[at + 13] = uint8_t(name.size());
      std::memcpy(table.data() + at + 14, name.data(), name.size());
      at += size;
    }
    std::memcpy(base + size_t(sector_of[path]) * kSector, table.data(), table.size());
  }
  for (const auto& [path, data] : files) {
    std::memcpy(base + size_t(sector_of[path]) * kSector, data.data(), data.size());
  }
  return image;
}

// A ZArchive of the files (zarchive.cpp has the layout): one folder level per
// path part, every block zstd-compressed unless that doesn't make it smaller.
std::vector<uint8_t> MakeZArchive(const std::map<std::string, std::vector<uint8_t>>& files) {
  constexpr size_t kBlock = 64 * 1024;
  struct Node {
    std::string name;
    bool file = false;
    uint64_t start = 0, size = 0;
    std::map<std::string, size_t> children;
  };
  std::vector<Node> nodes(1);
  std::vector<uint8_t> raw;
  for (const auto& [path, data] : files) {
    size_t at = 0, from = 0;
    while (true) {
      const size_t slash = path.find('/', from);
      const std::string part = path.substr(from, slash == std::string::npos ? std::string::npos : slash - from);
      auto it = nodes[at].children.find(part);
      size_t next;
      if (it == nodes[at].children.end()) {
        next = nodes.size();
        nodes[at].children[part] = next;
        nodes.push_back({part});
      } else {
        next = it->second;
      }
      at = next;
      if (slash == std::string::npos) {
        break;
      }
      from = slash + 1;
    }
    nodes[at].file = true;
    nodes[at].start = raw.size();
    nodes[at].size = data.size();
    raw.insert(raw.end(), data.begin(), data.end());
  }
  raw.resize((raw.size() + kBlock - 1) / kBlock * kBlock);
  auto be = [](std::vector<uint8_t>& out, uint64_t v, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) {
      out.push_back(uint8_t(v >> (i * 8)));
    }
  };
  std::vector<uint8_t> out, records;
  std::vector<uint8_t> packed(ZSTD_compressBound(kBlock));
  std::vector<uint16_t> sizes;
  for (size_t b = 0; b < raw.size(); b += kBlock) {
    if (b / kBlock % 16 == 0) {
      while (sizes.size() % 16) {
        sizes.push_back(0);
      }
      for (uint16_t s : sizes) {
        be(records, s, 2);
      }
      sizes.clear();
      be(records, out.size(), 8);
    }
    const size_t made = ZSTD_compress(packed.data(), packed.size(), raw.data() + b, kBlock, 3);
    if (made < kBlock) {
      out.insert(out.end(), packed.begin(), packed.begin() + std::ptrdiff_t(made));
      sizes.push_back(uint16_t(made - 1));
    } else {
      out.insert(out.end(), raw.begin() + std::ptrdiff_t(b), raw.begin() + std::ptrdiff_t(b + kBlock));
      sizes.push_back(uint16_t(kBlock - 1));
    }
  }
  while (sizes.size() % 16) {
    sizes.push_back(0);
  }
  for (uint16_t s : sizes) {
    be(records, s, 2);
  }
  // The tree: breadth first, so each folder's children sit together.
  std::vector<uint8_t> names, tree;
  std::vector<size_t> order{0};
  std::map<size_t, size_t> index_of{{0, 0}};
  for (size_t i = 0; i < order.size(); ++i) {
    for (const auto& [name, child] : nodes[order[i]].children) {
      index_of[child] = order.size();
      order.push_back(child);
    }
  }
  for (size_t i = 0; i < order.size(); ++i) {
    const Node& n = nodes[order[i]];
    const uint32_t name_at = i == 0 ? 0x7FFFFFFFu : uint32_t(names.size());
    if (i) {
      names.push_back(uint8_t(n.name.size()));
      names.insert(names.end(), n.name.begin(), n.name.end());
    }
    be(tree, name_at | (n.file ? 0x80000000u : 0), 4);
    if (n.file) {
      be(tree, uint32_t(n.start), 4);
      be(tree, uint32_t(n.size), 4);
      be(tree, uint32_t((n.size >> 32) << 16 | (n.start >> 32)), 4);
    } else {
      const size_t first = n.children.empty() ? 0 : index_of[n.children.begin()->second];
      be(tree, first, 4);
      be(tree, n.children.size(), 4);
      be(tree, 0, 4);
    }
  }
  std::vector<uint8_t> footer;
  const uint64_t data_size = out.size();
  auto section = [&](uint64_t offset, uint64_t size) {
    be(footer, offset, 8);
    be(footer, size, 8);
  };
  section(0, data_size);
  section(out.size(), records.size());
  out.insert(out.end(), records.begin(), records.end());
  section(out.size(), names.size());
  out.insert(out.end(), names.begin(), names.end());
  section(out.size(), tree.size());
  out.insert(out.end(), tree.begin(), tree.end());
  section(out.size(), 0);
  section(out.size(), 0);
  footer.resize(footer.size() + 32);
  be(footer, out.size() + footer.size() + 16, 8);
  be(footer, 0x61BF3A01, 4);
  be(footer, 0x169F52D6, 4);
  out.insert(out.end(), footer.begin(), footer.end());
  return out;
}

void WriteBytes(const fs::path& path, const std::vector<uint8_t>& data) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()),
                                              std::streamsize(data.size()));
}

std::vector<uint8_t> ReadBytes(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string Sha(const std::vector<uint8_t>& data) {
  Sha256 h;
  h.Update(data);
  return ToHex(h.Finish());
}

std::string Sha1Hex(const std::vector<uint8_t>& data) {
  Sha1 h;
  h.Update(data);
  return ToHex(h.Finish());
}

// Two fake games that look like SBX and ITC to the installer.
struct TestGames {
  std::map<std::string, std::vector<uint8_t>> sbx_files, itc_files;
  std::vector<std::string> strings;  // storage for the builds' views
  std::vector<KnownFile> sbx_checked, itc_checked;
  std::vector<DiscFileHash> sbx_disc, itc_disc;
  std::vector<KnownBuild> builds;

  TestGames() {
    strings.reserve(64);
    sbx_files = {
        {"default.xex", FakeExecutable(0x474507D1, 0x14DA48DA, 1)},
        {"DATA/BUILD/TXR/BUILD.TOC", Bytes("sbx toc")},
        {"DATA/BUILD/TXR/BUILD.DAT", std::vector<uint8_t>(5000, 0x11)},
        {"DATA/BUILD/TXR/BUILD_CRS.TOC", Bytes("sbx crs toc")},
        {"DATA/BUILD/TXR/BUILD_CRS.DAT", std::vector<uint8_t>(7000, 0x22)},
        {"DATA/TXR/MOVIE/OPENING.wmv", Bytes("sbx movie")},
        {"DATA/AUDIO/car_se.xwb", Bytes("sbx car sounds")},
        {"DATA/FONT/XFONT.XPR", Bytes("unused")},
        {"DATA/DEBUG/DEBFONT.XPR", Bytes("debug font")},
        {"DATA/DEBUG/DEBUG.XPR", Bytes("unused")},
        {"DATA/SHADERS/BloomPS.xpu", Bytes("unused")},
        {"$SystemUpdate/su20076000_00000000", Bytes("update")},
    };
    itc_files = {
        {"default.xex", FakeExecutable(0x555307EE, 0x1E9F4315, 2, true)},
        {"DATA/BUILD/TXR/BUILD.TOC", Bytes("itc toc")},
        {"DATA/BUILD/TXR/BUILD.DAT", std::vector<uint8_t>(5100, 0x33)},
        {"DATA/BUILD/TXR/BUILD_CRS.TOC", Bytes("itc crs toc")},
        {"DATA/BUILD/TXR/BUILD_CRS.DAT", std::vector<uint8_t>(7100, 0x44)},
        {"DATA/TXR/MOVIE/OPENING.wmv", Bytes("itc movie")},
        {"DATA/AUDIO/car_se.xwb", Bytes("itc car sounds")},
        {"DATA/AUDIO/itc_only.xwb", Bytes("only on itc")},
    };
    auto keep = [&](std::string s) -> std::string_view { return strings.emplace_back(std::move(s)); };
    for (auto* pair : {&sbx_files, &itc_files}) {
      auto& checked = pair == &sbx_files ? sbx_checked : itc_checked;
      for (const char* p : {"DATA/BUILD/TXR/BUILD.TOC", "DATA/BUILD/TXR/BUILD_CRS.TOC"}) {
        checked.push_back({p, (*pair)[p].size(), keep(Sha((*pair)[p]))});
      }
    }
    for (auto* pair : {&sbx_files, &itc_files}) {
      auto& disc = pair == &sbx_files ? sbx_disc : itc_disc;
      for (const auto& [path, data] : *pair) {
        disc.push_back({keep(path), keep(Sha1Hex(data))});
      }
    }
    std::string sbx_digest, itc_digest;
    for (int i = 0; i < 20; ++i) {
      const uint8_t a = uint8_t(1 + i), b = uint8_t(2 + i);
      sbx_digest += ToHex(std::span(&a, 1));
      itc_digest += ToHex(std::span(&b, 1));
    }
    builds = {
        {"sbx", "Shutokou Battle X", "SBX", 0, 0x474507D1, 0x14DA48DA, keep(sbx_digest), sbx_checked, sbx_disc},
        {"itc", "Import Tuner Challenge", "ITC", 1, 0x555307EE, 0x1E9F4315, keep(itc_digest), itc_checked, itc_disc},
    };
  }
};

// The install table that turns the fake ITC executable's image into the fake
// SBX one's: the header page copied, the table corrected, the string copied, a
// data pointer, a code pointer and an archive id translated, four bytes carried.
std::string FakeImageTable(const TestGames& games) {
  return "# test table\r\n"
         "image\t82000000\t1000\t0\t0\t" + std::string(games.builds[0].image_digest) + "\r\n"
         "section\t.rdata\t82000000\t200\tro\r\n"
         "section\t.data\t82000200\t100\trw\r\n"
         "section\t.XEXID\t82000300\t4\trw\r\n"
         "ids\t0\t104\t0\r\n"
         "ids\t106\t22822\t1\r\n"
         "copy\t82000000\t256\t82000000\r\n"
         "fix\t82000100\t82000100\t1\t-16,-16,-16,-16,-16,-16,-16,-16\r\n"
         "copy\t82000110\t8\t82000120\r\n"
         "data\t82000200\t82000210\r\n"
         "code\t82000204\t82000214\r\n"
         "toc\t82000208\t82000218\r\n"
         "carry\t8200020C\t53425821\r\n"
         "function\t82000E00\t82000F00\r\n";
}

fs::path TempFolder(const std::string& name) {
  const fs::path folder = fs::temp_directory_path() / ("sbx_launcher_tests_" + name);
  fs::remove_all(folder);
  fs::create_directories(folder);
  return folder;
}

void TestHashes() {
  Sha256 empty;
  CHECK(ToHex(empty.Finish()) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  Sha256 abc;
  abc.Update(Bytes("abc"));
  CHECK(ToHex(abc.Finish()) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  // Fed in odd pieces across block boundaries.
  std::vector<uint8_t> million(1000000, 'a');
  Sha256 pieces;
  for (size_t at = 0; at < million.size(); at += 997) {
    pieces.Update({million.data() + at, std::min<size_t>(997, million.size() - at)});
  }
  CHECK(ToHex(pieces.Finish()) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
  Sha1 empty1, abc1, pieces1;
  CHECK(ToHex(empty1.Finish()) == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
  abc1.Update(Bytes("abc"));
  CHECK(ToHex(abc1.Finish()) == "a9993e364706816aba3e25717850c26c9cd0d89d");
  for (size_t at = 0; at < million.size(); at += 997) {
    pieces1.Update({million.data() + at, std::min<size_t>(997, million.size() - at)});
  }
  CHECK(ToHex(pieces1.Finish()) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
  ContentHash one, two;
  one.Update(million);
  two.Update({million.data(), 12345});
  two.Update({million.data() + 12345, million.size() - 12345});
  CHECK(one.Finish() == two.Finish());
}

void TestDiscImage(const TestGames& games) {
  const fs::path folder = TempFolder("disc");
  for (uint64_t offset : {uint64_t(0), uint64_t(0xFD90000)}) {
    const fs::path image = folder / "game.iso";
    WriteBytes(image, MakeDisc(games.sbx_files, offset));
    std::string error;
    auto source = OpenSource(image, error);
    CHECK(source != nullptr);
    if (!source) {
      std::fprintf(stderr, "  %s\n", error.c_str());
      continue;
    }
    CHECK(source->Files().size() == games.sbx_files.size());
    const SourceFile* dat = source->Find("data\\build\\txr\\build.dat");
    CHECK(dat && dat->size == 5000);
    std::vector<uint8_t> middle(100);
    CHECK(dat && source->Read(*dat, 2000, middle) && middle[0] == 0x11 && middle[99] == 0x11);
    CHECK(dat && !source->Read(*dat, 4950, middle));  // past the end
    const SourceFile* movie = source->Find("DATA/TXR/MOVIE/OPENING.wmv");
    std::vector<uint8_t> text(9);
    CHECK(movie && source->Read(*movie, 0, text) && text == Bytes("sbx movie"));
  }
  // The hybrid layout's game partition sits past 2 GB: written sparse.
  {
    const fs::path image = folder / "hybrid.iso";
    const auto disc = MakeDisc(games.sbx_files);
    {
      std::ofstream out(image, std::ios::binary);
      out.seekp(std::streamoff(0x89D80000));
      out.write(reinterpret_cast<const char*>(disc.data()), std::streamsize(disc.size()));
    }
    std::string error;
    auto source = OpenSource(image, error);
    CHECK(source && source->Files().size() == games.sbx_files.size());
    const SourceFile* movie = source ? source->Find("DATA/TXR/MOVIE/OPENING.wmv") : nullptr;
    std::vector<uint8_t> text(9);
    CHECK(movie && source->Read(*movie, 0, text) && text == Bytes("sbx movie"));
    fs::remove(image);
  }
  // The same files in a ZArchive, and as an XboxKit .hash list over a folder.
  {
    auto files = games.sbx_files;
    files["DATA/BUILD/TXR/BIG.DAT"] = std::vector<uint8_t>(200000);
    for (size_t i = 0; i < files["DATA/BUILD/TXR/BIG.DAT"].size(); ++i) {
      files["DATA/BUILD/TXR/BIG.DAT"][i] = uint8_t(i * 2654435761u >> 13);  // doesn't compress
    }
    WriteBytes(folder / "game.zar", MakeZArchive(files));
    std::string error;
    auto source = OpenSource(folder / "game.zar", error);
    CHECK(source && source->Kind() == "ZArchive" && source->Files().size() == files.size());
    if (source) {
      for (const auto& [path, data] : files) {
        const SourceFile* f = source->Find(path);
        std::vector<uint8_t> got(f ? f->size : 0);
        CHECK(f && f->size == data.size() && source->Read(*f, 0, got) && got == data);
      }
      const SourceFile* big = source->Find("DATA/BUILD/TXR/BIG.DAT");
      std::vector<uint8_t> middle(70000);
      CHECK(big && source->Read(*big, 60000, middle) &&
            std::equal(middle.begin(), middle.end(), files["DATA/BUILD/TXR/BIG.DAT"].begin() + 60000));
    }
    // A damaged compressed block reads as an error, not as wrong bytes.
    auto broken = MakeZArchive(files);
    for (size_t i = 4; i < 64; ++i) {
      broken[i] ^= 0x5A;
    }
    WriteBytes(folder / "broken.zar", broken);
    auto damaged = OpenSource(folder / "broken.zar", error);
    const SourceFile* first = damaged ? damaged->Find("$SystemUpdate/su20076000_00000000") : nullptr;
    std::vector<uint8_t> got(first ? first->size : 0);
    CHECK(damaged && first && !damaged->Read(*first, 0, got));
    const fs::path loose = folder / "loose";
    std::string list;
    for (const auto& [path, data] : games.sbx_files) {
      WriteBytes(loose / path, data);
      list += Sha1Hex(data) + " " + path + "\n";
    }
    WriteBytes(loose / "extra.txt", Bytes("not on the disc"));
    WriteBytes(loose / "game.hash", std::vector<uint8_t>(list.begin(), list.end()));
    auto listed = OpenSource(loose / "game.hash", error);
    CHECK(listed && listed->Files().size() == games.sbx_files.size() && !listed->Find("extra.txt"));
    Identified identified;
    CHECK(listed && Identify(*listed, games.builds, identified, error));
  }
  // A cut-short image is refused.
  auto whole = MakeDisc(games.sbx_files);
  whole.resize(whole.size() - 4096);
  WriteBytes(folder / "short.iso", whole);
  std::string error;
  CHECK(OpenSource(folder / "short.iso", error) == nullptr && !error.empty());
  WriteBytes(folder / "junk.iso", std::vector<uint8_t>(200000, 7));
  CHECK(OpenSource(folder / "junk.iso", error) == nullptr);
  fs::remove_all(folder);
}

void TestIdentify(TestGames& games) {
  const fs::path folder = TempFolder("identify");
  auto check = [&](const std::map<std::string, std::vector<uint8_t>>& files, const char* want_id,
                   const char* want_error) {
    WriteBytes(folder / "game.iso", MakeDisc(files));
    std::string error;
    auto source = OpenSource(folder / "game.iso", error);
    Identified identified;
    const bool ok = source && Identify(*source, games.builds, identified, error);
    if (want_id) {
      CHECK(ok && identified.build->id == want_id);
    } else {
      CHECK(!ok && error.find(want_error) != std::string::npos);
      if (ok || error.find(want_error) == std::string::npos) {
        std::fprintf(stderr, "  got: %s\n", error.c_str());
      }
    }
  };
  check(games.sbx_files, "sbx", nullptr);
  check(games.itc_files, "itc", nullptr);

  // A decrypted copy: the tool rewrites the header (its digest changes and the
  // flags say plain), but the image digest stays.
  auto decrypted = games.sbx_files;
  for (int i = 0; i < 20; ++i) {
    decrypted["default.xex"][0x100 + 0x164 + i] = uint8_t(0x55 ^ i);
  }
  decrypted["default.xex"][0x45] = 0;
  decrypted["default.xex"][0x47] = 0;
  check(decrypted, "sbx", nullptr);

  auto other_title = games.sbx_files;
  other_title["default.xex"] = FakeExecutable(0x4D5307E6, 1, 1);
  check(other_title, nullptr, "not Shutokou Battle X");

  auto patched = games.sbx_files;
  patched["default.xex"] = FakeExecutable(0x474507D1, 0x14DA48DA, 9);
  check(patched, nullptr, "not a release this installer knows");

  auto modified = games.sbx_files;
  modified["DATA/BUILD/TXR/BUILD.TOC"] = Bytes("sbx tok");
  check(modified, nullptr, "DATA/BUILD/TXR/BUILD.TOC doesn't match");

  auto missing = games.sbx_files;
  missing.erase("DATA/BUILD/TXR/BUILD_CRS.TOC");
  check(missing, nullptr, "BUILD_CRS.TOC is missing");

  auto no_xex = games.sbx_files;
  no_xex.erase("default.xex");
  check(no_xex, nullptr, "no default.xex");

  // An extracted folder identifies the same way.
  for (const auto& [path, data] : games.itc_files) {
    WriteBytes(folder / "extracted" / path, data);
  }
  std::string error;
  auto source = OpenSource(folder / "extracted", error);
  Identified identified;
  CHECK(source && Identify(*source, games.builds, identified, error) && identified.build->id == "itc");
  fs::remove_all(folder);
}

void TestPlacement() {
  const KnownBuild& sbx = KnownBuilds()[0];
  const KnownBuild& itc = KnownBuilds()[1];
  CHECK(PlaceFile("DATA/BUILD/TXR/BUILD.DAT", itc).path == "DATA/BUILD/TXR/BUILD.DAT");
  CHECK(PlaceFile("DATA/BUILD/TXR/BUILD.DAT", itc).placement == Placement::kShared);
  CHECK(PlaceFile("DATA/BUILD/TXR/build_crs.dat", itc).path == "DATA/BUILD/TXR/ITC_BUILD_CRS.DAT");
  CHECK(PlaceFile("DATA/BUILD/TXR/BUILD_CRS.TOC", sbx).path == "DATA/BUILD/TXR/SBX_BUILD_CRS.TOC");
  CHECK(PlaceFile("DATA/TXR/MOVIE/STAGE1_OPENING.wmv", sbx).path == "DATA/TXR/MOVIE/SBX_STAGE1_OPENING.wmv");
  CHECK(PlaceFile("DATA/AUDIO/V6_5_on.xwb", sbx).group == "audio");
  CHECK(PlaceFile("DATA/AUDIO/V6_5_on.xwb", sbx).path == "DATA/AUDIO/V6_5_on.xwb");
  CHECK(PlaceFile("DATA/FONT/XFONT.XPR", sbx).placement == Placement::kSkip);
  CHECK(PlaceFile("DATA/SHADERS/BloomPS.xpu", sbx).placement == Placement::kSkip);
  CHECK(PlaceFile("DATA/DEBUG/DEBFONT.XPR", sbx).placement == Placement::kShared);
  CHECK(PlaceFile("DATA/DEBUG/DEBUG.XPR", sbx).placement == Placement::kSkip);
  CHECK(PlaceFile("default.xex", sbx).placement == Placement::kSkip);
  CHECK(PlaceFile("$SystemUpdate/su20076000_00000000", sbx).placement == Placement::kSkip);
}

void TestManifests() {
  InstallManifest m;
  m.sources.push_back({"sbx"});
  m.files.push_back({"DATA/TXR/MOVIE/SBX_\"odd\" <name>.wmv", 12, "00ff", "sbx", ""});
  m.files.push_back({"DATA/AUDIO/a.xwb", 1ull << 33, "abcd", "itc", "audio"});
  const fs::path folder = TempFolder("manifest");
  std::string error;
  CHECK(xml::WriteFile(folder / "install.xml", WriteInstallManifest(m), error));
  InstallManifest back;
  CHECK(ReadInstallManifest(folder / "install.xml", back, error));
  CHECK(back.sources.size() == 1 && back.sources[0].id == "sbx");
  // Where a disc was installed from isn't written; an older file naming it still reads.
  const auto written = ReadBytes(folder / "install.xml");
  CHECK(std::string(written.begin(), written.end()).find("From=") == std::string::npos);
  WriteBytes(folder / "old.xml", Bytes("<?xml version=\"1.0\"?>\n<Install Version=\"1\">\n"
                                       "  <Source Id=\"itc\" From=\"C:\\Games\\Import Tuner Challenge.iso\"/>\n"
                                       "  <File Path=\"DATA/AUDIO/a.xwb\" Size=\"3\" Hash=\"ab\" Source=\"itc\" Group=\"audio\"/>\n"
                                       "</Install>\n"));
  InstallManifest old;
  CHECK(ReadInstallManifest(folder / "old.xml", old, error));
  CHECK(old.sources.size() == 1 && old.sources[0].id == "itc" && old.files.size() == 1);
  const std::string rewritten = WriteInstallManifest(old);
  CHECK(rewritten.find("From=") == std::string::npos && rewritten.find("Id=\"itc\"") != std::string::npos);
  CHECK(back.files.size() == 2);
  CHECK(back.FindFile("DATA/TXR/MOVIE/SBX_\"odd\" <name>.wmv") != nullptr);
  CHECK(back.FindFile("DATA/AUDIO/a.xwb") && back.FindFile("DATA/AUDIO/a.xwb")->size == (1ull << 33));
  CHECK(back.GroupSource("audio") == "itc");

  GameManifest game = DefaultGameManifest();
  CHECK(xml::WriteFile(folder / "game.xml", WriteGameManifest(game), error));
  GameManifest game_back;
  CHECK(ReadGameManifest(folder / "game.xml", game_back, error));
  CHECK(game_back.id == "sbx" && game_back.engine == game.engine && game_back.content == "ASSETS");
  CHECK(game_back.discs.size() == 2 && game_back.discs[1] == "itc");
  fs::remove_all(folder);
}

bool InstallFrom(TestGames& games, const std::map<std::string, std::vector<uint8_t>>& files,
                 const fs::path& image, const fs::path& game, const std::set<std::string>& only = {}) {
  WriteBytes(image, MakeDisc(files));
  std::string error;
  auto source = OpenSource(image, error);
  Identified identified;
  if (!source || !Identify(*source, games.builds, identified, error)) {
    std::fprintf(stderr, "  %s\n", error.c_str());
    return false;
  }
  if (identified.build->id == "itc" && !fs::exists(game / "ASSETS/REMAP/itc_image_map.tsv")) {
    const std::string table = FakeImageTable(games);
    WriteBytes(game / "ASSETS/REMAP/itc_image_map.tsv", Bytes(table));
  }
  InstallOptions options;
  options.only = only;
  if (!Install(*source, identified, game, games.builds, options, {}, error)) {
    std::fprintf(stderr, "  %s\n", error.c_str());
    return false;
  }
  return true;
}

void TestInstallVerifyRepair(TestGames& games) {
  std::vector<TableSchema> schema;
  std::string schema_error;
  CHECK(ParseTableSchema(R"(<Tables Schema="1">
  <Table Name="Raw" Size="8"><Build Id="sbx" Address="82000100"/></Table>
  <Table Name="Rows" Count="2" Stride="4"><Build Id="sbx" Address="82000100"/>
    <Field Name="a" Offset="0" Type="u16"/><Field Name="b" Offset="2" Type="u8" Count="2"/></Table>
  <Table Name="ItcOnly" Size="4"><Build Id="itc" Address="82000100"/></Table>
</Tables>)", schema, schema_error));
  SetTableSchema(schema);
  const fs::path folder = TempFolder("install");
  const fs::path game = folder / "SBX";
  const fs::path assets = game / "ASSETS";
  CHECK(InstallFrom(games, games.sbx_files, folder / "sbx.iso", game));
  CHECK(ReadBytes(assets / "DATA/BUILD/TXR/BUILD.DAT") == games.sbx_files["DATA/BUILD/TXR/BUILD.DAT"]);
  CHECK(ReadBytes(assets / "DATA/BUILD/TXR/SBX_BUILD_CRS.DAT") == games.sbx_files["DATA/BUILD/TXR/BUILD_CRS.DAT"]);
  CHECK(fs::exists(assets / "DATA/BUILD/TXR/SBX_BUILD_CRS.TOC"));
  CHECK(fs::exists(assets / "DATA/TXR/MOVIE/SBX_OPENING.wmv"));
  CHECK(fs::exists(assets / "DATA/AUDIO/car_se.xwb"));
  CHECK(ReadBytes(assets / "DATA/DEBUG/DEBFONT.XPR") == Bytes("debug font"));
  CHECK(!fs::exists(assets / "DATA/DEBUG/DEBUG.XPR"));
  CHECK(!fs::exists(assets / "DATA/FONT") && !fs::exists(assets / "DATA/SHADERS"));
  CHECK(!fs::exists(assets / "default.xex"));
  CHECK(fs::exists(game / "game.xml"));
  // From the executable: the achievements and the tables, nothing of the executable itself.
  const auto achievements = ReadBytes(assets / "ACHIEVEMENTS/SBX/achievements.xml");
  const std::string text(achievements.begin(), achievements.end());
  CHECK(text.find("Id=\"7\" Points=\"30\" Image=\"5.png\"") != std::string::npos);
  CHECK(text.find("Language=\"ja\" Name=\"\xE6\x92\x83\xE7\xA0\xB4\" Description=\"Beat a rival\"") != std::string::npos);
  CHECK(ReadBytes(assets / "ACHIEVEMENTS/SBX/5.png") == Bytes("PNG picture"));
  CHECK(ReadBytes(assets / "ACHIEVEMENTS/SBX/title.png") == Bytes("PNG icon"));
  const auto raw = ReadBytes(assets / "TABLES/SBX/Raw.xml");
  CHECK(std::string(raw.begin(), raw.end()).find("<Bytes>1011121314151617</Bytes>") != std::string::npos);
  const auto rows = ReadBytes(assets / "TABLES/SBX/Rows.xml");
  CHECK(std::string(rows.begin(), rows.end()).find("<Row a=\"4113\" b=\"18 19\" />") != std::string::npos);
  CHECK(!fs::exists(assets / "TABLES/SBX/ItcOnly.xml"));
  CHECK(fs::exists(assets / "IMAGE/SBX.image"));

  InstallManifest manifest;
  std::string error;
  CHECK(ReadInstallManifest(game / "install.xml", manifest, error));
  CHECK(manifest.files.size() == 7 + 3 + 1 + 2);
  CHECK(manifest.GroupSource("image") == "sbx");
  CHECK(manifest.sources.size() == 1 && manifest.sources[0].id == "sbx");

  std::vector<Problem> problems;
  CHECK(Verify(game, "ASSETS", {}, problems, error) && problems.empty());

  // Damage: one byte changed, one file gone, one file cut short.
  {
    std::fstream f(assets / "DATA/BUILD/TXR/BUILD.DAT", std::ios::in | std::ios::out | std::ios::binary);
    f.seekp(1234);
    f.put(0x7F);
  }
  fs::remove(assets / "DATA/TXR/MOVIE/SBX_OPENING.wmv");
  fs::resize_file(assets / "DATA/AUDIO/car_se.xwb", 3);
  problems.clear();
  CHECK(Verify(game, "ASSETS", {}, problems, error) && problems.size() == 3);
  std::set<std::string> broken;
  for (const Problem& p : problems) {
    broken.insert(p.file.path);
  }
  CHECK(InstallFrom(games, games.sbx_files, folder / "sbx.iso", game, broken));
  problems.clear();
  CHECK(Verify(game, "ASSETS", {}, problems, error) && problems.empty());

  // A source whose file doesn't match the disc's list is refused, naming the file, and
  // nothing is left under its name.
  {
    auto damaged = games.sbx_files;
    damaged["DATA/AUDIO/car_se.xwb"] = Bytes("sbx car soundz");
    const fs::path other = folder / "SBX2";
    WriteBytes(folder / "damaged.iso", MakeDisc(damaged));
    auto source = OpenSource(folder / "damaged.iso", error);
    Identified identified;
    CHECK(source && Identify(*source, games.builds, identified, error));
    CHECK(source && !Install(*source, identified, other, games.builds, {}, {}, error));
    CHECK(error.find("DATA/AUDIO/car_se.xwb") != std::string::npos);
    CHECK(!fs::exists(other / "ASSETS/DATA/AUDIO/car_se.xwb"));
    CHECK(!fs::exists(other / "ASSETS/DATA/AUDIO/car_se.xwb.part"));
  }
  fs::remove_all(folder);
}

void TestTwoDiscs(TestGames& games) {
  // ITC first, then SBX: SBX takes over the shared files, both keep their own.
  const fs::path folder = TempFolder("two");
  const fs::path game = folder / fs::path(u8"SBX \u9996\u90FD\u9AD8");  // a folder name in Japanese
  const fs::path assets = game / "ASSETS";
  CHECK(InstallFrom(games, games.itc_files, folder / "itc.iso", game));
  CHECK(ReadBytes(assets / "DATA/AUDIO/car_se.xwb") == Bytes("itc car sounds"));
  CHECK(fs::exists(assets / "DATA/AUDIO/itc_only.xwb"));
  // ITC's image map and tables are SBX's.
  const auto image_from_itc = ReadBytes(assets / "IMAGE/SBX.image");
  CHECK(!image_from_itc.empty());
  const auto raw = ReadBytes(assets / "TABLES/SBX/Raw.xml");
  CHECK(std::string(raw.begin(), raw.end()).find("Build=\"sbx\"") != std::string::npos);
  CHECK(std::string(raw.begin(), raw.end()).find("<Bytes>1011121314151617</Bytes>") != std::string::npos);
  CHECK(!fs::exists(assets / "TABLES/ITC"));
  {
    InstallManifest manifest;
    std::string error;
    CHECK(ReadInstallManifest(game / "install.xml", manifest, error));
    CHECK(manifest.GroupSource("image") == "itc");
  }
  CHECK(InstallFrom(games, games.sbx_files, folder / "sbx.iso", game));
  CHECK(ReadBytes(assets / "IMAGE/SBX.image") == image_from_itc);
  CHECK(ReadBytes(assets / "DATA/AUDIO/car_se.xwb") == Bytes("sbx car sounds"));
  CHECK(!fs::exists(assets / "DATA/AUDIO/itc_only.xwb"));
  CHECK(ReadBytes(assets / "DATA/BUILD/TXR/BUILD.DAT") == games.sbx_files["DATA/BUILD/TXR/BUILD.DAT"]);
  CHECK(fs::exists(assets / "DATA/BUILD/TXR/ITC_BUILD_CRS.DAT"));
  CHECK(fs::exists(assets / "DATA/BUILD/TXR/SBX_BUILD_CRS.DAT"));
  CHECK(ReadBytes(assets / "DATA/TXR/MOVIE/ITC_OPENING.wmv") == Bytes("itc movie"));
  CHECK(ReadBytes(assets / "DATA/TXR/MOVIE/SBX_OPENING.wmv") == Bytes("sbx movie"));

  InstallManifest manifest;
  std::string error;
  CHECK(ReadInstallManifest(game / "install.xml", manifest, error));
  CHECK(manifest.sources.size() == 2);
  CHECK(manifest.sources[0].id == "itc" && manifest.sources[1].id == "sbx");
  CHECK(manifest.GroupSource("build") == "sbx" && manifest.GroupSource("audio") == "sbx");
  CHECK(manifest.GroupSource("image") == "sbx");
  CHECK(manifest.FindFile("DATA/AUDIO/itc_only.xwb") == nullptr);
  std::vector<Problem> problems;
  CHECK(Verify(game, "ASSETS", {}, problems, error) && problems.empty());

  // ITC again on top: the shared files stay SBX's.
  CHECK(InstallFrom(games, games.itc_files, folder / "itc.iso", game));
  CHECK(ReadBytes(assets / "DATA/AUDIO/car_se.xwb") == Bytes("sbx car sounds"));
  CHECK(!fs::exists(assets / "DATA/AUDIO/itc_only.xwb"));
  CHECK(ReadInstallManifest(game / "install.xml", manifest, error));
  CHECK(manifest.GroupSource("image") == "sbx");
  problems.clear();
  CHECK(Verify(game, "ASSETS", {}, problems, error) && problems.empty());

  // ITC alone with no install table: refused, naming it.
  {
    const fs::path other = folder / "ITC";
    WriteBytes(folder / "itc2.iso", MakeDisc(games.itc_files));
    auto source = OpenSource(folder / "itc2.iso", error);
    Identified identified;
    CHECK(source && Identify(*source, games.builds, identified, error));
    CHECK(source && !Install(*source, identified, other, games.builds, {}, {}, error));
    CHECK(error.find("itc_image_map.tsv") != std::string::npos);
  }
  fs::remove_all(folder);
}

// Uninstalling one disc: its own files go; shared files go only with the last
// disc, else they're copied from the disc that supplies them next.
void TestUninstall(TestGames& games) {
  const fs::path folder = TempFolder("uninstall");
  const fs::path game = folder / "SBX";
  const fs::path assets = game / "ASSETS";
  std::string error;
  InstallManifest manifest;
  std::vector<Problem> problems;

  // One disc: everything it installed goes, shipped files stay.
  CHECK(InstallFrom(games, games.sbx_files, folder / "sbx.iso", game));
  WriteBytes(assets / "REMAP/shipped.txt", Bytes("shipped"));
  CHECK(!Uninstall(game, "itc", games.builds, "ASSETS", nullptr, {}, error));
  CHECK(error.find("ITC isn't installed") != std::string::npos);
  CHECK(Uninstall(game, "sbx", games.builds, "ASSETS", nullptr, {}, error));
  CHECK(ReadInstallManifest(game / "install.xml", manifest, error));
  CHECK(manifest.sources.empty() && manifest.files.empty());
  CHECK(!fs::exists(assets / "DATA") && !fs::exists(assets / "IMAGE") && !fs::exists(assets / "TABLES"));
  CHECK(!fs::exists(assets / "ACHIEVEMENTS"));
  CHECK(fs::exists(assets / "REMAP/shipped.txt") && fs::exists(game / "game.xml"));

  // Both discs, the first one supplying the shared files.
  CHECK(InstallFrom(games, games.itc_files, folder / "itc.iso", game));
  CHECK(InstallFrom(games, games.sbx_files, folder / "sbx.iso", game));
  CHECK(ReadInstallManifest(game / "install.xml", manifest, error));
  {
    const UninstallPlan sbx = PlanUninstall(manifest, "sbx", games.builds);
    CHECK(sbx.next_supplier == "itc" && sbx.shared_groups.contains("audio") && sbx.shared_groups.contains("image"));
    CHECK(std::all_of(sbx.remove.begin(), sbx.remove.end(), [](const InstalledFile& f) { return f.group.empty(); }));
    const UninstallPlan itc = PlanUninstall(manifest, "itc", games.builds);
    CHECK(itc.next_supplier.empty() && itc.shared_groups.empty() && !itc.remove.empty());
  }

  // The disc that doesn't supply the shared files goes: its own files only.
  CHECK(Uninstall(game, "itc", games.builds, "ASSETS", nullptr, {}, error));
  CHECK(!fs::exists(assets / "DATA/BUILD/TXR/ITC_BUILD_CRS.DAT") && !fs::exists(assets / "DATA/TXR/MOVIE/ITC_OPENING.wmv"));
  CHECK(!fs::exists(assets / "ACHIEVEMENTS/ITC") && fs::exists(assets / "ACHIEVEMENTS/SBX/achievements.xml"));
  CHECK(fs::exists(assets / "DATA/BUILD/TXR/SBX_BUILD_CRS.DAT"));
  CHECK(ReadBytes(assets / "DATA/AUDIO/car_se.xwb") == Bytes("sbx car sounds"));
  CHECK(ReadInstallManifest(game / "install.xml", manifest, error));
  CHECK(manifest.sources.size() == 1 && manifest.sources[0].id == "sbx");
  CHECK(Verify(game, "ASSETS", {}, problems, error) && problems.empty());

  // The supplier with the other disc installed: refused without that disc or with the wrong one.
  CHECK(InstallFrom(games, games.itc_files, folder / "itc.iso", game));
  const auto image = ReadBytes(assets / "IMAGE/SBX.image");
  CHECK(!Uninstall(game, "sbx", games.builds, "ASSETS", nullptr, {}, error));
  CHECK(error.find("needs the ITC disc") != std::string::npos);
  {
    auto source = OpenSource(folder / "sbx.iso", error);
    Replacement wrong;
    CHECK(source && Identify(*source, games.builds, wrong.identified, error));
    wrong.source = source.get();
    CHECK(!Uninstall(game, "sbx", games.builds, "ASSETS", &wrong, {}, error));
    CHECK(error.find("that's the SBX disc") != std::string::npos);
  }
  CHECK(ReadInstallManifest(game / "install.xml", manifest, error));
  CHECK(manifest.sources.size() == 2 && manifest.GroupSource("audio") == "sbx");
  problems.clear();
  CHECK(Verify(game, "ASSETS", {}, problems, error) && problems.empty());

  // With the other disc: the shared files become its own, the supplier's own files go, the install
  // still checks out.
  {
    auto source = OpenSource(folder / "itc.iso", error);
    Replacement next;
    CHECK(source && Identify(*source, games.builds, next.identified, error));
    next.source = source.get();
    CHECK(Uninstall(game, "sbx", games.builds, "ASSETS", &next, {}, error));
  }
  CHECK(ReadInstallManifest(game / "install.xml", manifest, error));
  CHECK(manifest.sources.size() == 1 && manifest.sources[0].id == "itc");
  CHECK(manifest.GroupSource("build") == "itc" && manifest.GroupSource("audio") == "itc");
  CHECK(manifest.GroupSource("image") == "itc");
  CHECK(std::none_of(manifest.files.begin(), manifest.files.end(), [](const InstalledFile& f) { return f.source == "sbx"; }));
  CHECK(ReadBytes(assets / "DATA/AUDIO/car_se.xwb") == Bytes("itc car sounds"));
  CHECK(fs::exists(assets / "DATA/AUDIO/itc_only.xwb"));
  CHECK(ReadBytes(assets / "DATA/BUILD/TXR/BUILD.DAT") == games.itc_files["DATA/BUILD/TXR/BUILD.DAT"]);
  CHECK(ReadBytes(assets / "IMAGE/SBX.image") == image);
  CHECK(!fs::exists(assets / "DATA/BUILD/TXR/SBX_BUILD_CRS.DAT") && !fs::exists(assets / "ACHIEVEMENTS/SBX"));
  CHECK(fs::exists(assets / "DATA/BUILD/TXR/ITC_BUILD_CRS.DAT"));
  problems.clear();
  CHECK(Verify(game, "ASSETS", {}, problems, error) && problems.empty());
  fs::remove_all(folder);
}

// Where the launcher's settings and the save location are (the user's
// folders, or beside the launcher when it's portable) and what making,
// copying and deleting a profile does.
void TestProfiles() {
  const fs::path folder = TempFolder("profiles");
  const fs::path launcher = folder / "launcher";
  fs::create_directories(launcher);
#ifndef _WIN32
  setenv("XDG_DATA_HOME", Utf8(folder / "xdg").c_str(), 1);
  CHECK(profiles::UserDataFolder() == folder / "xdg" / "SBX PC");
  CHECK(profiles::EngineDefaultSaveFolder() == folder / "xdg" / "Shutokou Battle X");
  CHECK(profiles::DataFolder(launcher) == folder / "xdg" / "SBX PC");
  CHECK(profiles::SaveLocation(profiles::DataFolder(launcher), launcher) == folder / "xdg" / "Shutokou Battle X");
#endif
  std::string error;
  CHECK(!profiles::Portable(launcher));
  CHECK(profiles::SetPortable(launcher, true, error) && profiles::Portable(launcher));
  CHECK(profiles::DataFolder(launcher) == launcher);
  const fs::path data = profiles::DataFolder(launcher);
  CHECK(profiles::DefaultSaveLocation(launcher) == launcher / "Saves");
  CHECK(profiles::SaveLocation(data, launcher) == launcher / "Saves");
  // A location in the portable folder is kept relative to it.
  CHECK(profiles::SetSaveLocation(data, launcher / "Elsewhere", error));
  CHECK(settings_files::Read(data / "launcher.toml").at("save_location") == "Elsewhere");
  CHECK(profiles::SaveLocation(data, launcher) == launcher / "Elsewhere");
  CHECK(profiles::SetSaveLocation(data, folder / "outside", error) && profiles::SaveLocation(data, launcher) == folder / "outside");
  CHECK(profiles::SetSaveLocation(data, {}, error) && profiles::SaveLocation(data, launcher) == launcher / "Saves");
  CHECK(profiles::SetPortable(launcher, false, error) && !profiles::Portable(launcher));

  CHECK(profiles::ValidName("Default") && profiles::ValidName("John's 2nd") && profiles::ValidName("\xE9\xA6\x96\xE9\x83\xBD"));
  CHECK(!profiles::ValidName("") && !profiles::ValidName("..") && !profiles::ValidName("a/b") &&
        !profiles::ValidName("a\\b") && !profiles::ValidName("x:") && !profiles::ValidName(" a") &&
        !profiles::ValidName("a.") && !profiles::ValidName(std::string(65, 'a')));
  CHECK(profiles::EngineEntry("B13EBABEBABEBABE") && profiles::EngineEntry("achievements") &&
        !profiles::EngineEntry("Default") && !profiles::EngineEntry("B13EBABEBABEBABEX"));

  const fs::path location = folder / "location";
  CHECK(profiles::Create(location, "Third", error) && fs::is_directory(location / "Third/saves") &&
        fs::is_regular_file(location / "Third/sbx.toml"));
  CHECK(!profiles::Create(location, "bad/name", error));
  CHECK(!profiles::Create(location, "achievements", error) && !profiles::Create(location, "0000000000000000", error));
  CHECK(profiles::Create(location, "Racer", error));
  WriteBytes(location / "Racer/saves/B13EBABEBABEBABE/474507D1/00000001/TXR_DATA_1/SystemData.bin", Bytes("career"));
  WriteBytes(location / "Racer/achievements/474507D1.toml",
             Bytes("# x\n\n[unlocked.3]\nfiletime = 1\n\n[unlocked.7]\nfiletime = 2\n"));
  CHECK(profiles::UnlockCount(location / "Racer") == 2 && profiles::UnlockCount(location / "Third") == 0);
  WriteBytes(location / "Third/achievements/474507D1.toml", Bytes("unlocked = [1, 2,\n  5]\n"));
  CHECK(profiles::UnlockCount(location / "Third") == 3);
  // Not profiles: loose files, the engine's own entries, folders without sbx.toml or saves/.
  WriteBytes(location / "notes.txt", Bytes("x"));
  WriteBytes(location / "Pictures/a.png", Bytes("x"));
  fs::create_directories(location / "B13EBABEBABEBABE/474507D1");
  CHECK(profiles::List(location) == (std::vector<std::string>{"Racer", "Third"}));

  // A copy is a copy of everything; renaming keeps everything; deleting takes all of it.
  CHECK(profiles::Copy(location, "Racer", "Second", error));
  CHECK(!profiles::Copy(location, "Racer", "Second", error) && error.find("already exists") != std::string::npos);
  CHECK(ReadBytes(location / "Second/saves/B13EBABEBABEBABE/474507D1/00000001/TXR_DATA_1/SystemData.bin") == Bytes("career"));
  CHECK(profiles::UnlockCount(location / "Second") == 2);
  CHECK(profiles::Rename(location, "Second", "Fourth", error));
  CHECK(!profiles::Rename(location, "Fourth", "Racer", error));
  CHECK(profiles::List(location) == (std::vector<std::string>{"Fourth", "Racer", "Third"}));
  CHECK(profiles::Delete(location, "Fourth", error) && !fs::exists(location / "Fourth"));
  CHECK(!profiles::Delete(location, "..", error) && !profiles::Delete(location, "Pictures", error));
  CHECK(fs::exists(location / "Pictures/a.png"));

  CHECK(profiles::Selected(data).empty());
  CHECK(profiles::SetSelected(data, "Racer", error) && profiles::Selected(data) == "Racer");
  fs::remove_all(folder);
}

// The first start: the saves the engine wrote without a profile move into
// the default profile; anything else stays; a failed move changes nothing.
void TestFirstStart() {
  const fs::path folder = TempFolder("first_start");
  const fs::path location = folder / "Shutokou Battle X";
  const std::string save = "474507D1/00000001/TXR_DATA_1/SystemData.bin";
  const std::string header = "474507D1/Headers/00000001/TXR_DATA_1.header";
  WriteBytes(location / "B13EBABEBABEBABE" / save, Bytes("career"));
  WriteBytes(location / "B13EBABEBABEBABE" / header, Bytes("header"));
  WriteBytes(location / "0000000000000000/474507D1/00000002/pack/a", Bytes("shared"));
  WriteBytes(location / "achievements/474507D1.toml", Bytes("[unlocked.4]\nfiletime = 9\n"));
  WriteBytes(location / "readme.txt", Bytes("mine"));
  WriteBytes(location / "Other stuff/b", Bytes("mine"));
  std::vector<std::string> log;
  const auto add = [&log](const std::string& line) { log.push_back(line); };
  std::string error;
  CHECK(profiles::EnsureDefault(location, add, error) && error.empty());
  CHECK(log.size() == 3);
  const fs::path profile = location / "Default";
  CHECK(ReadBytes(profile / "saves/B13EBABEBABEBABE" / save) == Bytes("career"));
  CHECK(ReadBytes(profile / "saves/B13EBABEBABEBABE" / header) == Bytes("header"));
  CHECK(ReadBytes(profile / "saves/0000000000000000/474507D1/00000002/pack/a") == Bytes("shared"));
  CHECK(profiles::UnlockCount(profile) == 1 && fs::is_regular_file(profile / "sbx.toml"));
  CHECK(!fs::exists(location / "B13EBABEBABEBABE") && !fs::exists(location / "achievements"));
  CHECK(fs::exists(location / "readme.txt") && fs::exists(location / "Other stuff/b"));
  CHECK(profiles::List(location) == std::vector<std::string>{"Default"});
  // Only once: with a profile there, saves the engine writes later stay.
  WriteBytes(location / "B13EBABEBABEBABE" / save, Bytes("later"));
  CHECK(!profiles::EnsureDefault(location, add, error) && error.empty());
  CHECK(ReadBytes(location / "B13EBABEBABEBABE" / save) == Bytes("later"));

  // Nothing there: just the profile.
  CHECK(profiles::EnsureDefault(folder / "empty", add, error) && fs::is_directory(folder / "empty/Default/saves"));

  // In the way: a folder named Default that isn't a profile.
  const fs::path blocked = folder / "blocked";
  WriteBytes(blocked / "B13EBABEBABEBABE" / save, Bytes("career"));
  fs::create_directories(blocked / "Default");
  CHECK(!profiles::EnsureDefault(blocked, add, error) && error.find("already exists") != std::string::npos);
  CHECK(ReadBytes(blocked / "B13EBABEBABEBABE" / save) == Bytes("career") && profiles::List(blocked).empty());

#ifndef _WIN32
  // A move that fails (its target's path is too long, the first one's isn't):
  // the first is moved back and no profile is made.
  fs::path locked = folder;
  while (Utf8(locked).size() < 4066) {
    const size_t left = 4066 - Utf8(locked).size();  // with the separator
    locked /= std::string(std::min<size_t>(left > 1 ? left - 1 : 1, 200), 'x');
  }
  const size_t length = Utf8(locked).size();
  if (length + 26 < 4096 && length + 31 >= 4096) {
    WriteBytes(locked / "achievements/474507D1.toml", Bytes("[unlocked.4]\n"));
    WriteBytes(locked / "b13ebabebabebabe/s", Bytes("career"));
    log.clear();
    CHECK(!profiles::EnsureDefault(locked, add, error) && !error.empty());
    CHECK(log.size() == 2);  // moved, moved back
    CHECK(fs::exists(locked / "achievements/474507D1.toml") && fs::exists(locked / "b13ebabebabebabe/s"));
    CHECK(!fs::exists(locked / "Default"));
  } else {
    std::fprintf(stderr, "TestFirstStart: the failed move isn't tested (path length %zu)\n", length);
  }
#endif
  fs::remove_all(folder);
}

// Changing the save location: the profiles move there unless one would clash.
void TestMoveLocation() {
  const fs::path folder = TempFolder("move_location");
  const fs::path from = folder / "from";
  const fs::path to = folder / "to";
  std::string error;
  CHECK(profiles::Create(from, "Default", error) && profiles::Create(from, "Racer", error));
  WriteBytes(from / "Racer/saves/B13EBABEBABEBABE/474507D1/00000001/TXR_DATA_1/SystemData.bin", Bytes("career"));
  WriteBytes(from / "notes.txt", Bytes("mine"));
  WriteBytes(to / "Default/keep", Bytes("theirs"));
  std::vector<std::string> log;
  const auto add = [&log](const std::string& line) { log.push_back(line); };
  CHECK(profiles::Clashes(from, to) == std::vector<std::string>{"Default"});
  CHECK(!profiles::MoveProfiles(from, to, add, error) && error.find("Default") != std::string::npos);
  CHECK(profiles::List(from).size() == 2 && ReadBytes(to / "Default/keep") == Bytes("theirs"));
  CHECK(!profiles::MoveProfiles(from, from / "Racer/inside", add, error));

  const fs::path other = folder / "other";
  CHECK(profiles::MoveProfiles(from, other, add, error));
  CHECK(profiles::List(other) == (std::vector<std::string>{"Default", "Racer"}) && profiles::List(from).empty());
  CHECK(ReadBytes(other / "Racer/saves/B13EBABEBABEBABE/474507D1/00000001/TXR_DATA_1/SystemData.bin") == Bytes("career"));
  CHECK(fs::exists(from / "notes.txt"));
  CHECK(profiles::MoveProfiles(other, other, add, error));

#ifndef _WIN32
  // To another file system: copied, checked, then the sources deleted.
  const fs::path shm = "/dev/shm/sbx_launcher_tests_move";
  std::error_code ec;
  if (fs::is_directory("/dev/shm") && fs::remove_all(shm, ec) != uintmax_t(-1) && fs::create_directories(shm, ec)) {
    log.clear();
    CHECK(profiles::MoveProfiles(other, shm, add, error));
    CHECK(profiles::List(shm) == (std::vector<std::string>{"Default", "Racer"}) && profiles::List(other).empty());
    CHECK(ReadBytes(shm / "Racer/saves/B13EBABEBABEBABE/474507D1/00000001/TXR_DATA_1/SystemData.bin") == Bytes("career"));
    CHECK(!fs::exists(other / "Racer") && !fs::exists(other / "Default"));
    fs::remove_all(shm, ec);
  }
#endif
  fs::remove_all(folder);
}

// Portable: copies of the saves in the engine's own folder, checked, the
// originals kept, clashing names skipped.
void TestImport() {
  const fs::path folder = TempFolder("import");
  const fs::path from = folder / "Shutokou Battle X";
  const fs::path to = folder / "Saves";
  const std::string save = "B13EBABEBABEBABE/474507D1/00000001/TXR_DATA_1/SystemData.bin";
  std::string error;
  CHECK(profiles::Create(from, "Racer", error) && profiles::Create(from, "Taken", error));
  WriteBytes(from / "Racer/saves" / save, Bytes("racer"));
  WriteBytes(from / "Racer" / profiles::kInUseFile, Bytes("1\n"));
  WriteBytes(from / "Taken/saves" / save, Bytes("mine"));
  WriteBytes(from / save, Bytes("loose"));
  WriteBytes(from / "achievements/474507D1.toml", Bytes("[unlocked.4]\n"));
  WriteBytes(to / "Taken/keep", Bytes("theirs"));
  std::vector<std::string> log;
  const auto add = [&log](const std::string& line) { log.push_back(line); };

  profiles::ImportPlan plan = profiles::PlanImport(from, to);
  CHECK(plan.profiles == std::vector<std::string>{"Racer"});
  CHECK(plan.skipped == std::vector<std::string>{"Taken"});
  CHECK(plan.loose == profiles::kDefaultName);
  CHECK(profiles::ImportSaves(from, to, plan, add, error) && error.empty());
  CHECK(ReadBytes(to / "Racer/saves" / save) == Bytes("racer") && !fs::exists(to / "Racer" / profiles::kInUseFile));
  CHECK(ReadBytes(to / "Default/saves" / save) == Bytes("loose") && profiles::UnlockCount(to / "Default") == 1);
  CHECK(ReadBytes(to / "Taken/keep") == Bytes("theirs") && !fs::exists(to / "Taken/saves"));
  // The originals stay.
  CHECK(ReadBytes(from / "Racer/saves" / save) == Bytes("racer") && ReadBytes(from / save) == Bytes("loose"));
  CHECK(fs::exists(from / "achievements/474507D1.toml") && profiles::List(from).size() == 2);
  // Again: everything is there, nothing to copy.
  plan = profiles::PlanImport(from, to);
  CHECK(plan.profiles.empty() && plan.loose.empty() && plan.skipped.size() == 3);
  CHECK(profiles::PlanImport(from, from).Empty() && profiles::PlanImport(folder / "none", to).Empty());

  // A profile that appeared since the plan isn't overwritten.
  const fs::path other = folder / "other";
  plan = profiles::PlanImport(from, other);
  WriteBytes(other / "Racer/keep", Bytes("theirs"));
  CHECK(profiles::ImportSaves(from, other, plan, add, error));
  CHECK(ReadBytes(other / "Racer/keep") == Bytes("theirs") && !fs::exists(other / "Racer/saves"));
  CHECK(ReadBytes(other / "Taken/saves" / save) == Bytes("mine"));

#ifndef _WIN32
  // To another file system, as a portable drive would be.
  const fs::path shm = "/dev/shm/sbx_launcher_tests_import";
  std::error_code ec;
  if (fs::is_directory("/dev/shm") && fs::remove_all(shm, ec) != uintmax_t(-1)) {
    CHECK(profiles::ImportSaves(from, shm, profiles::PlanImport(from, shm), add, error));
    CHECK(profiles::List(shm) == (std::vector<std::string>{"Default", "Racer", "Taken"}));
    CHECK(ReadBytes(shm / "Default/saves" / save) == Bytes("loose") && fs::exists(from / save));
    fs::remove_all(shm, ec);
  }
#endif
  fs::remove_all(folder);
}

// The engine's .in_use file: a running process's id blocks renaming,
// deleting and moving the profile; a gone process's doesn't.
void TestInUse() {
  const fs::path folder = TempFolder("in_use");
  const fs::path location = folder / "location";
  std::string error;
  CHECK(profiles::Create(location, "Racer", error) && profiles::Create(location, "Other", error));
  CHECK(!profiles::InUse(location / "Racer") && profiles::InUseList(location).empty());
#ifdef _WIN32
  const long long self = _getpid();
#else
  const long long self = getpid();
#endif
  CHECK(profiles::ProcessRunning(self) && !profiles::ProcessRunning(0) && !profiles::ProcessRunning(-1));
  WriteBytes(location / "Racer" / profiles::kInUseFile, Bytes(std::to_string(self) + "\n"));
  CHECK(profiles::InUse(location / "Racer") && profiles::InUseList(location) == std::vector<std::string>{"Racer"});
  CHECK(!profiles::Delete(location, "Racer", error) && error.find("running") != std::string::npos);
  CHECK(!profiles::Rename(location, "Racer", "Renamed", error) && fs::exists(location / "Racer"));
  CHECK(!profiles::MoveProfiles(location, folder / "moved", [](const std::string&) {}, error));
  CHECK(profiles::List(location).size() == 2);
  // A copy isn't in use.
  CHECK(profiles::Copy(location, "Racer", "Copy", error) && !profiles::InUse(location / "Copy"));
  CHECK(!fs::exists(location / "Copy" / profiles::kInUseFile));

  // Stale: the process is gone (a crash), or the file doesn't hold an id.
#ifndef _WIN32
  const pid_t child = fork();
  if (child == 0) {
    _exit(0);
  }
  int status = 0;
  waitpid(child, &status, 0);
  CHECK(!profiles::ProcessRunning(child));
  WriteBytes(location / "Racer" / profiles::kInUseFile, Bytes(std::to_string(child) + "\n"));
  CHECK(!profiles::InUse(location / "Racer"));
#endif
  WriteBytes(location / "Racer" / profiles::kInUseFile, Bytes("4000000000\n"));
  CHECK(!profiles::InUse(location / "Racer"));
  WriteBytes(location / "Racer" / profiles::kInUseFile, Bytes("garbage"));
  CHECK(!profiles::InUse(location / "Racer") && profiles::InUseList(location).empty());
  CHECK(profiles::Rename(location, "Racer", "Renamed", error) && profiles::Delete(location, "Renamed", error));
  fs::remove_all(folder);
}

const char* kEngineInfo = R"(<?xml version="1.0" encoding="utf-8"?>
<Engine Name="SBX PC" Version="0.7.0" ContentSchema="1" TableSchema="1" Games="sbx itc">
  <Setting Name="fullscreen" Type="bool" Default="false" Group="Graphics" Subgroup="Window" Label="fullscreen" Description="Full screen." Restart="0" Scope="pc"/>
  <Setting Name="width" Type="int" Default="1280" Group="Graphics" Subgroup="Window" Label="width" Description="" Restart="0" Scope="pc"/>
  <Setting Name="height" Type="int" Default="720" Group="Graphics" Subgroup="Window" Label="height" Description="" Restart="0" Scope="pc"/>
  <Setting Name="render_scale" Type="int" Default="100" Group="Graphics" Subgroup="Renderer" Label="render_scale" Description="" Restart="0" Scope="pc" Min="25" Max="200" Format="%d%%"/>
  <Setting Name="ao" Type="bool" Default="true" Group="Graphics" Subgroup="Enhancements/Ambient Occlusion" Label="ao" Description="" Restart="0" Scope="pc"/>
  <Setting Name="vsync" Type="string" Default="fast" Group="Graphics" Subgroup="Graphics API" Label="vsync" Description="Two&#10;lines &amp; &quot;quotes&quot;" Restart="1" Scope="pc">
    <Choice Value="off" Label="Off"/>
    <Choice Value="fast" Label="Fast"/>
  </Setting>
  <Setting Name="online_name" Type="string" Default="" Group="Online" Subgroup="General" Label="online_name" Description="" Restart="0" Scope="profile"/>
  <Setting Name="camera_speed" Type="double" Default="1.0" Group="Game" Subgroup="Title" Label="camera_speed" Description="" Restart="0" Scope="profile"/>
  <Setting Name="native_files" Type="bool" Default="true" Group="Overrides" Subgroup="System" Label="native_files" Description="" Restart="1" Scope="pc"/>
</Engine>
)";

void TestEngineInfo() {
  EngineInfo info;
  std::string error;
  CHECK(ParseEngineInfo(kEngineInfo, info, error));
  CHECK(info.name == "SBX PC" && info.version == "0.7.0" && info.content_schema == 1 && info.table_schema == 1);
  CHECK(info.settings.size() == 9);
  const SettingInfo* vsync = info.Find("vsync");
  CHECK(vsync && vsync->type == "string" && vsync->restart && !vsync->profile && vsync->choices.size() == 2);
  CHECK(vsync && vsync->description == "Two\nlines & \"quotes\"" && vsync->choices[1].label == "Fast");
  const SettingInfo* scale = info.Find("render_scale");
  CHECK(scale && scale->min == 25 && scale->max == 200 && scale->format == "%d%%");
  CHECK(info.Find("online_name") && info.Find("online_name")->profile);
  CHECK(!ParseEngineInfo("<Nothing/>", info, error));

  // F4's order: Graphics, Game, Overrides, then the rest by name; Graphics'
  // sections in its own order; width and height first.
  CHECK(ParseEngineInfo(kEngineInfo, info, error));
  const std::vector<SettingsTab> tabs = Layout(info);
  CHECK(tabs.size() == 4 && tabs[0].name == "Graphics" && tabs[1].name == "Game" && tabs[2].name == "Overrides" &&
        tabs[3].name == "Online");
  CHECK(tabs[0].sections.size() == 4 && tabs[0].sections[0].name == "Window" &&
        tabs[0].sections[1].name == "Graphics API" && tabs[0].sections[2].name == "Renderer" &&
        tabs[0].sections[3].name == "Enhancements");
  CHECK(tabs[0].sections[0].rows.size() == 3 && tabs[0].sections[0].rows[0]->name == "width" &&
        tabs[0].sections[0].rows[1]->name == "height" && tabs[0].sections[0].rows[2]->name == "fullscreen");
  CHECK(tabs[0].sections[3].rows.empty() && tabs[0].sections[3].parts.size() == 1 &&
        tabs[0].sections[3].parts[0].first == "Ambient Occlusion");
}

// The PC's settings and the profile's: each setting goes to its own file.
void TestSettingsSplit() {
  using sbx::settings::ProfileScoped;
  CHECK(ProfileScoped("Game", "Title", "skip_splash") && !ProfileScoped("Game", "Language", "language"));
  CHECK(ProfileScoped("Game", "Audio", "custom_music") && !ProfileScoped("Game", "Audio", "audio_maxqframes"));
  CHECK(ProfileScoped("Online", "General", "online_name") && !ProfileScoped("Online", "LAN", "online_lan_port"));
  CHECK(ProfileScoped("Input", "Keyboard and Mouse", "mnk_mode") && !ProfileScoped("Logging", "Log", "log_level"));
  CHECK(!ProfileScoped("Graphics", "Window", "width") && !ProfileScoped("Game", "Fixes: Race", "post_race_check_cycles"));
  CHECK(ProfileScoped("Input", "Controller", "guide_button") && !ProfileScoped("Renderer", "Caching", "x"));
  CHECK(ProfileScoped("Input", "Keyboard and Mouse/Keybinds", "keybind_a") && !ProfileScoped("Input", "Controller", "hid_mappings_file"));
  CHECK(ProfileScoped("Graphics", "Game/Camera", "camera_fov") && ProfileScoped("Graphics", "Game/Frame Rate", "subtick_input"));
  CHECK(!ProfileScoped("Graphics", "Game/Frame Rate", "max_fps") && ProfileScoped("Game", "Achievements", "achievement_popups"));
  CHECK(!ProfileScoped("Online", "General", "online_backend") && ProfileScoped("Online", "General", "online_region"));
  CHECK(!ProfileScoped("Game", "Saves", "storage_backend") && ProfileScoped("Game", "Saves", "autosave"));
  CHECK(!ProfileScoped("Game", "Patches", "mods") && !ProfileScoped("Game", "Movies", "x"));

  EngineInfo info;
  std::string error;
  CHECK(ParseEngineInfo(kEngineInfo, info, error));
  const fs::path folder = TempFolder("settings");
  const fs::path pc = folder / "SBX/sbx.toml";
  const fs::path profile = folder / "profiles/Default/sbx.toml";
  WriteBytes(pc, Bytes("# mine\r\nwidth = 1920  # kept comment\r\nonline_name = \"From PC\"\r\nother_thing = 3\r\n"
                       "\r\n[log.levels]\r\nx = \"y\"\r\n"));
  const auto pc_values = settings_files::Read(pc);
  CHECK(pc_values.at("width") == "1920" && pc_values.at("online_name") == "From PC" && !pc_values.contains("x"));
  // A profile setting the profile doesn't set: the PC's value shows through.
  CHECK(settings_files::Effective(*info.Find("online_name"), pc_values, {}) == "From PC");
  CHECK(settings_files::Effective(*info.Find("height"), pc_values, {}) == "720");
  CHECK(settings_files::Effective(*info.Find("width"), pc_values, {{"width", "1"}}) == "1920");

  CHECK(settings_files::Save(info,
                             {{"width", "2560"}, {"vsync", "off"}, {"online_name", "Racer \"1\""},
                              {"camera_speed", "1.0"}, {"fullscreen", "false"}},
                             pc, profile, error));
  const auto pc_text = ReadBytes(pc);
  const std::string pc_file(pc_text.begin(), pc_text.end());
  CHECK(pc_file.find("width = 2560  # kept comment\r\n") != std::string::npos);
  CHECK(pc_file.find("# Graphics / Graphics API\r\nvsync = \"off\"\r\n") != std::string::npos);
  CHECK(pc_file.find("fullscreen") == std::string::npos);  // a default adds no line
  CHECK(pc_file.find("other_thing = 3") != std::string::npos && pc_file.find("vsync") < pc_file.find("[log.levels]"));
  CHECK(pc_file.find("online_name = \"From PC\"") != std::string::npos);  // not the PC's to change
  const auto profile_values = settings_files::Read(profile);
  CHECK(profile_values.at("online_name") == "Racer \"1\"");
  CHECK(profile_values.at("camera_speed") == "1.0");  // at its default, still written
  CHECK(!profile_values.contains("width") && !profile_values.contains("vsync"));
  CHECK(settings_files::Effective(*info.Find("online_name"), settings_files::Read(pc), profile_values) == "Racer \"1\"");
  // Back to the PC's value: the line leaves the profile's file.
  CHECK(settings_files::UsePcValue("online_name", profile, error));
  CHECK(!settings_files::Read(profile).contains("online_name") && settings_files::Read(profile).contains("camera_speed"));
  CHECK(settings_files::Effective(*info.Find("online_name"), settings_files::Read(pc), settings_files::Read(profile)) == "From PC");

  // Without a profile everything is the PC's.
  CHECK(settings_files::Save(info, {{"online_name", "Solo"}}, pc, {}, error));
  CHECK(settings_files::Read(pc).at("online_name") == "Solo");
  CHECK(settings_files::TomlValue("double", "2") == "2.0" && settings_files::TomlValue("int", "x") == "0");
  fs::remove_all(folder);
}

// The image map: SBX's from its own executable, the same from ITC's through
// the install table; written and read back.
void TestImageMap(TestGames& games) {
  const KnownBuild& sbx = games.builds[0];
  const KnownBuild& itc = games.builds[1];
  std::string error;
  XexImage sbx_image, itc_image;
  CHECK(LoadXexImage(games.sbx_files["default.xex"], sbx_image, error));
  CHECK(LoadXexImage(games.itc_files["default.xex"], itc_image, error));
  ImageMap from_sbx, from_itc;
  CHECK(ImageMapFromExecutable(games.sbx_files["default.xex"], sbx_image, sbx, nullptr, from_sbx, error));
  CHECK(from_sbx.sections.size() == 3 && from_sbx.sections[0].start == 0x82000000 &&
        from_sbx.sections[0].size == 0x200 && !from_sbx.sections[0].writable && from_sbx.sections[1].writable);
  ImageTranslation table;
  CHECK(ParseImageTranslation(FakeImageTable(games), table, error));
  CHECK(ImageMapFromExecutable(games.itc_files["default.xex"], itc_image, itc, &table, from_itc, error));
  const std::vector<uint8_t> a = WriteImageMap(from_sbx), b = WriteImageMap(from_itc);
  CHECK(a == b);
  ImageMap back;
  CHECK(ReadImageMap(a, back, error));
  CHECK(WriteImageMap(back) == a);
  const XexImage flat = FlatImage(back);
  CHECK(flat.Be32(0x82000200) == 0x82000112 && flat.Be32(0x82000204) == 0x82000F00 &&
        flat.Be32(0x82000208) == 200 && flat.Be32(0x8200020C) == 0x53425821);
  CHECK(flat.Be32(0x82000800) == 0);  // the resource isn't mapped

  // ITC without its table, and tables that don't read or don't fit.
  CHECK(!ImageMapFromExecutable(games.itc_files["default.xex"], itc_image, itc, nullptr, from_itc, error));
  CHECK(!ParseImageTranslation("image\t82000000\n", table, error) && error.find("line 1") != std::string::npos);
  CHECK(!ParseImageTranslation(FakeImageTable(games) + "fix\t82000100\t82000100\t3\t1\n", table, error));
  CHECK(ParseImageTranslation(FakeImageTable(games) + "carry\t82000400\t00\n", table, error));
  CHECK(!ImageMapFromTranslation(itc_image, table, from_itc, error) && error.find("82000400") != std::string::npos);
  CHECK(ParseImageTranslation(FakeImageTable(games) + "code\t82000210\t82000100\n", table, error));
  CHECK(!ImageMapFromTranslation(itc_image, table, from_itc, error));
  std::vector<uint8_t> damaged = a;
  damaged[damaged.size() - 1] ^= 1;
  CHECK(!ReadImageMap(damaged, back, error));
}

// The golden test on the real executables, when both are given (a disc image,
// an extracted folder or the default.xex itself):
//   SBX_TEST_SBX_XEX, SBX_TEST_ITC_XEX   the two discs
//   SBX_TEST_IMAGE_TABLE                 the install table (default: the repo's
//                                        assets/REMAP/itc_image_map.tsv)
//   SBX_TEST_TABLES                      a TABLES.xml to compare the dumps with
// SBX's image map and tables from ITC's executable must be SBX's own, byte for byte.
bool ReadExecutable(const fs::path& path, std::vector<uint8_t>& file) {
  std::string error;
  if (fs::is_regular_file(path) && path.extension() == ".xex") {
    file = ReadBytes(path);
    return !file.empty();
  }
  auto source = OpenSource(path, error);
  const SourceFile* xex = source ? source->Find("default.xex") : nullptr;
  if (!xex) {
    std::fprintf(stderr, "  %s: no default.xex (%s)\n", Utf8(path).c_str(), error.c_str());
    return false;
  }
  file.resize(xex->size);
  return source->Read(*xex, 0, file);
}

void TestRealImages() {
  const char* sbx_path = std::getenv("SBX_TEST_SBX_XEX");
  const char* itc_path = std::getenv("SBX_TEST_ITC_XEX");
  if (!sbx_path || !itc_path) {
    std::printf("Golden image test skipped (set SBX_TEST_SBX_XEX and SBX_TEST_ITC_XEX).\n");
    return;
  }
  const char* table_path = std::getenv("SBX_TEST_IMAGE_TABLE");
  const fs::path table_file = table_path ? fs::path(table_path) : fs::path(SBX_TEST_ASSETS) / "REMAP/itc_image_map.tsv";
  std::vector<uint8_t> sbx_file, itc_file;
  CHECK(ReadExecutable(PathFromUtf8(sbx_path), sbx_file));
  CHECK(ReadExecutable(PathFromUtf8(itc_path), itc_file));
  const auto table_bytes = ReadBytes(table_file);
  if (table_bytes.empty()) {
    std::printf("Golden image test skipped (no install table %s).\n", Utf8(table_file).c_str());
    return;
  }
  ImageTranslation table;
  std::string error;
  CHECK(ParseImageTranslation(std::string(table_bytes.begin(), table_bytes.end()), table, error));
  const KnownBuild* sbx = FindBuild(KnownBuilds(), "sbx");
  const KnownBuild* itc = FindBuild(KnownBuilds(), "itc");
  if (const char* schema = std::getenv("SBX_TEST_TABLES")) {
    std::vector<TableSchema> tables;
    CHECK(ReadTableSchema(PathFromUtf8(schema), tables, error));
    SetTableSchema(tables);
  } else {
    SetTableSchema({});
  }
  std::vector<WrittenFile> from_sbx, from_itc;
  GameDataOptions sbx_options, itc_options;
  itc_options.translation = &table;
  error.clear();
  CHECK(GameDataFromExecutable(sbx_file, *sbx, sbx_options, from_sbx, error));
  CHECK(GameDataFromExecutable(itc_file, *itc, itc_options, from_itc, error));
  if (!error.empty()) {
    std::fprintf(stderr, "  %s\n", error.c_str());
  }
  std::erase_if(from_sbx, [](const WrittenFile& f) { return f.group != kImageGroup; });
  std::erase_if(from_itc, [](const WrittenFile& f) { return f.group != kImageGroup; });
  CHECK(from_sbx.size() == from_itc.size());
  size_t same = 0;
  for (size_t i = 0; i < std::min(from_sbx.size(), from_itc.size()); ++i) {
    if (from_sbx[i].path == from_itc[i].path && from_sbx[i].data == from_itc[i].data) {
      ++same;
    } else {
      std::fprintf(stderr, "  %s differs\n", from_sbx[i].path.c_str());
    }
  }
  CHECK(same == from_sbx.size());
  // Byte counts per section, for the log.
  ImageMap a, b;
  if (!from_sbx.empty() && !from_itc.empty() && ReadImageMap(from_sbx[0].data, a, error) &&
      ReadImageMap(from_itc[0].data, b, error)) {
    for (size_t s = 0; s < a.sections.size() && s < b.sections.size(); ++s) {
      const XexImage fa = FlatImage(a), fb = FlatImage(b);
      size_t wrong = 0;
      for (uint32_t at = a.sections[s].start; at < a.sections[s].start + a.sections[s].size; ++at) {
        wrong += fa.data[at - fa.base] != fb.data[at - fb.base];
      }
      std::printf("  %s: %u bytes, %zu stored, %zu differ\n", a.sections[s].name.c_str(), a.sections[s].size,
                  a.sections[s].bytes.size(), wrong);
    }
    std::printf("  imports %zu, fields %zu, image map %zu bytes\n", a.imports.size(), a.fields.size(),
                from_sbx[0].data.size());
  }
  std::printf("Golden image test: %zu of %zu files the same (the image map and %zu tables).\n", same,
              from_sbx.size(), from_sbx.empty() ? 0 : from_sbx.size() - 1);
}


// The golden test of the tables from the other disc (tables mode, no install
// table): with SBX_TEST_SBX_XEX and SBX_TEST_ITC_XEX, every table file dumped
// from ITC's executable through TABLES.xml's itc builds (SBX_TEST_TABLES, else
// the repo's, with its corrections file) must be SBX's own, byte for byte; the
// tables with no itc build are counted, and the install from ITC must refuse
// while there are any (none since the deltas).
// SBX_TEST_TABLES_OUT: a folder to write ITC's dumps to (for
// tools/derex/image_coverage.py, which builds SBX's image from them).
void TestRealTablesFromOtherDisc() {
  const char* sbx_path = std::getenv("SBX_TEST_SBX_XEX");
  const char* itc_path = std::getenv("SBX_TEST_ITC_XEX");
  if (!sbx_path || !itc_path) {
    std::printf("Golden tables test skipped (set SBX_TEST_SBX_XEX and SBX_TEST_ITC_XEX).\n");
    return;
  }
  const char* schema_path = std::getenv("SBX_TEST_TABLES");
  std::vector<TableSchema> schema;
  std::string error;
  CHECK(ReadTableSchema(schema_path ? PathFromUtf8(schema_path) : fs::path(SBX_TEST_SCHEMA), schema, error));
  SetTableSchema(schema);
  std::vector<uint8_t> sbx_file, itc_file;
  CHECK(ReadExecutable(PathFromUtf8(sbx_path), sbx_file));
  CHECK(ReadExecutable(PathFromUtf8(itc_path), itc_file));
  const KnownBuild* sbx = FindBuild(KnownBuilds(), "sbx");
  const KnownBuild* itc = FindBuild(KnownBuilds(), "itc");

  // SBX's dumps, and ITC's own image map dumped through the itc builds.
  std::vector<WrittenFile> from_sbx, from_itc, install;
  CHECK(GameDataFromExecutable(sbx_file, *sbx, {}, from_sbx, error));
  XexImage image;
  ImageMap map;
  CHECK(LoadXexImage(itc_file, image, error));
  CHECK(ImageMapFromSbx(itc_file, image, itc->image_digest, map, error));
  CHECK(DumpAvailableTables(map, itc->id, std::string(kImageTablesFolder), from_itc, error));
  std::map<std::string, const WrittenFile*> mine;
  for (const WrittenFile& f : from_itc) {
    mine[f.path] = &f;
  }
  size_t same = 0, differ = 0, missing = 0, corrected = 0, with_deltas = 0;
  uint64_t same_bytes = 0, missing_bytes = 0, moves = 0, pointers = 0, shifts = 0, deltas = 0;
  for (const TableSchema& t : schema) {
    // Engine tables: SBX's own, the same from either disc.
    if (!t.Address(sbx->id) && !t.engine) {
      continue;
    }
    const std::string path = std::string(kImageTablesFolder) + "/" + t.name + ".xml";
    const auto theirs =
        std::find_if(from_sbx.begin(), from_sbx.end(), [&](const WrittenFile& f) { return f.path == path; });
    CHECK(theirs != from_sbx.end());
    if (!t.Address(itc->id) && !t.engine) {
      ++missing;
      missing_bytes += t.Bytes();
      continue;
    }
    if (const TableBuild* b = t.Build(itc->id)) {
      ++corrected;
      moves += b->moves.size();
      for (const TableFix& f : b->fixes) {
        ++(f.kind == TableFix::Kind::kPointer ? pointers : shifts);
      }
      with_deltas += !b->deltas.empty();
      deltas += b->deltas.size();
    }
    if (theirs != from_sbx.end() && mine.contains(path) && mine[path]->data == theirs->data) {
      ++same;
      same_bytes += t.Bytes();
    } else {
      ++differ;
      std::fprintf(stderr, "  %s differs\n", path.c_str());
    }
  }
  CHECK(differ == 0);
  // The install (tables mode) refuses while a table can't be made; else it dumps every table.
  error.clear();
  const bool installed = GameDataFromExecutable(itc_file, *itc, {}, install, error);
  CHECK(installed == (missing == 0));
  if (!installed) {
    std::printf("  the install from ITC refuses: %s\n", error.c_str());
  } else {
    const std::string tables = std::string(kImageTablesFolder) + "/";
    const size_t dumped = size_t(std::count_if(install.begin(), install.end(), [&](const WrittenFile& f) {
      return f.path.starts_with(tables) && f.group == kImageGroup;
    }));
    CHECK(dumped == same + differ);
    std::printf("  the install from ITC dumps %zu tables\n", dumped);
  }
  if (const char* out = std::getenv("SBX_TEST_TABLES_OUT")) {
    for (const WrittenFile& f : from_itc) {
      const fs::path to = PathFromUtf8(out) / fs::path(f.path).filename();
      std::ofstream(to, std::ios::binary)
          .write(reinterpret_cast<const char*>(f.data.data()), std::streamsize(f.data.size()));
    }
  }
  std::printf("Golden tables test (ITC's executable): %zu tables the same as SBX's (%llu bytes; %zu of them with "
              "corrections: %llu moved pieces, %llu pointers, %llu id shifts; %zu with %llu deltas), %zu differ, "
              "%zu can't be made (%llu bytes).\n",
              same, static_cast<unsigned long long>(same_bytes), corrected, static_cast<unsigned long long>(moves),
              static_cast<unsigned long long>(pointers), static_cast<unsigned long long>(shifts), with_deltas,
              static_cast<unsigned long long>(deltas), differ, missing, static_cast<unsigned long long>(missing_bytes));
}

// Another build's tables (made-up layout): a table at another place, a moved
// piece, a pointer, an archive id shift, a constants table's own place, and a
// table the build doesn't have (DumpTables refuses, DumpAvailableTables skips).
void TestOtherBuildTables() {
  std::vector<TableSchema> schema;
  std::string error;
  CHECK(ParseTableSchema(R"(<Tables Schema="1">
  <Table Name="Rows" Count="2" Stride="8"><Build Id="sbx" Address="82000010"/>
    <Build Id="itc" Address="82000110"><Move Offset="8" Size="4" Address="82000180"/>
      <Pointer Offset="4" Value="82000020"/><IdShift Offset="12" Shift="2"/></Build>
    <Field Name="a" Offset="0" Type="u32"/><Field Name="b" Offset="4" Type="ptr"/></Table>
  <Table Name="Target" Size="4"><Build Id="sbx" Address="82000020"/><Build Id="itc" Address="82000120"/></Table>
  <Table Name="Numbers" Kind="constants"><Build Id="sbx"/><Build Id="itc" Address="82000140"/>
    <Constant Name="x" Address="82000030" Type="u16"/><Constant Name="y" Address="82000036" Type="u16"/></Table>
  <Table Name="Gone" Size="4"><Build Id="sbx" Address="82000040"/></Table>
</Tables>)", schema, error));
  CHECK(schema.size() == 4 && schema[0].Build("itc") && schema[0].Build("itc")->fixes.size() == 2);
  CHECK(schema[2].Address("sbx") == 0x82000030 && schema[2].Address("itc") == 0x82000140);
  CHECK(schema[2].Spans("itc").size() == 2 && schema[2].Spans("itc")[1].address == 0x82000146);
  ImageMap sbx, itc;
  for (ImageMap* m : {&sbx, &itc}) {
    m->base = 0x82000000;
    m->image_size = 0x1000;
    m->sections.push_back({".rdata", 0x82000000, 0x200, false, std::vector<uint8_t>(0x200, 0)});
  }
  const uint8_t rows[16] = {0, 0, 0, 1, 0x82, 0, 0, 0x20, 0, 0, 0, 3, 0, 0, 0x58, 0x60};
  const uint8_t numbers[8] = {0x12, 0x34, 0, 0, 0, 0, 0x56, 0x78};
  std::memcpy(sbx.sections[0].bytes.data() + 0x10, rows, 16);
  std::memcpy(sbx.sections[0].bytes.data() + 0x30, numbers, 8);
  // The other build: the pointer to its own place, the id two higher, row 1's first word elsewhere.
  uint8_t moved[16];
  std::memcpy(moved, rows, 16);
  moved[7] = 0x99;
  moved[11] = 0xEE;
  moved[15] = 0x62;
  std::memcpy(itc.sections[0].bytes.data() + 0x110, moved, 16);
  itc.sections[0].bytes[0x183] = 3;
  std::memcpy(itc.sections[0].bytes.data() + 0x140, numbers, 8);
  std::vector<uint8_t> a, b;
  for (size_t i = 0; i < 3; ++i) {
    CHECK(BuildTableBytes(schema[i], "sbx", sbx, a, error));
    CHECK(BuildTableBytes(schema[i], "itc", itc, b, error));
    CHECK(a == b);
  }
  CHECK(!BuildTableBytes(schema[3], "itc", itc, b, error) && error.find("Gone") != std::string::npos);
  SetTableSchema(schema);
  std::vector<WrittenFile> from_sbx, from_itc;
  CHECK(DumpTables(sbx, "sbx", "T", from_sbx, error) && from_sbx.size() == 4);
  CHECK(!DumpTables(itc, "itc", "T", from_itc, error) && error.find("1 table can't be made") == 0);
  CHECK(TablesMissingFrom("itc") == std::vector<std::string>{"Gone"});
  CHECK(DumpAvailableTables(itc, "itc", "T", from_itc, error) && from_itc.size() == 3);
  for (size_t i = 0; i < 3 && i < from_itc.size(); ++i) {
    CHECK(from_itc[i].path == from_sbx[i].path && from_itc[i].data == from_sbx[i].data);
  }
  CHECK(std::string(from_itc[0].data.begin(), from_itc[0].data.end()).find("b=\"Target\"") != std::string::npos);
  SetTableSchema({});
}

// Deltas (made-up layout): data that differs in the other build, from the
// corrections file beside TABLES.xml (a column of numbers with wrap-around, a
// float's bits, repeats) and inline (bytes mod 256); without the file the
// table can't be made from that build, and a file that doesn't match is refused.
void TestOtherBuildDeltas() {
  const fs::path folder = TempFolder("deltas");
  const std::string tables = R"(<Tables Schema="1">
  <Corrections Build="itc" File="fixes/itc.xml"/>
  <Table Name="Rows" Count="3" Stride="8"><Build Id="sbx" Address="82000010"/>
    <Build Id="itc" Address="82000110" Deltas="2"/>
    <Field Name="a" Offset="0" Type="s32"/><Field Name="b" Offset="4" Type="f32"/></Table>
  <Table Name="Text" Size="4"><Build Id="sbx" Address="82000040"/>
    <Build Id="itc" Address="82000140"><Delta Offset="1" Bytes="ff01"/></Build></Table>
</Tables>)";
  WriteBytes(folder / "TABLES.xml", Bytes(tables));
  fs::create_directories(folder / "fixes");
  WriteBytes(folder / "fixes/itc.xml", Bytes(R"(<Corrections Build="itc"><Deltas Table="Rows">
    <Delta Offset="0" Stride="8" Type="s32" Values="-2 1*2"/><Delta Offset="12" Type="f32" Values="-8388608"/>
  </Deltas></Corrections>)"));
  std::vector<TableSchema> schema;
  std::string error;
  CHECK(ReadTableSchema(folder / "TABLES.xml", schema, error));
  CHECK(schema.size() == 2 && schema[0].Build("itc") && schema[0].Build("itc")->deltas.size() == 2);
  ImageMap sbx, itc;
  for (ImageMap* m : {&sbx, &itc}) {
    m->base = 0x82000000;
    m->image_size = 0x1000;
    m->sections.push_back({".rdata", 0x82000000, 0x200, false, std::vector<uint8_t>(0x200, 0)});
  }
  // SBX: a = 1, 2, 3; row 1's b = 1.0. The other build: a = 3, 1, 2 (-2, +1, +1); b = 2.0. Text "Abcd" against "Acbd".
  const uint8_t rows[24] = {0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 2, 0x3F, 0x80, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0};
  const uint8_t other[24] = {0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 1, 0x40, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0};
  std::memcpy(sbx.sections[0].bytes.data() + 0x10, rows, 24);
  std::memcpy(itc.sections[0].bytes.data() + 0x110, other, 24);
  std::memcpy(sbx.sections[0].bytes.data() + 0x40, "Abcd", 4);
  std::memcpy(itc.sections[0].bytes.data() + 0x140, "Acbd", 4);
  std::vector<uint8_t> a, b;
  for (size_t i = 0; i < schema.size(); ++i) {
    CHECK(BuildTableBytes(schema[i], "sbx", sbx, a, error));
    CHECK(BuildTableBytes(schema[i], "itc", itc, b, error));
    CHECK(a == b);
  }
  // Without the corrections file Rows can't be made; Text keeps its own deltas.
  fs::remove(folder / "fixes/itc.xml");
  CHECK(ReadTableSchema(folder / "TABLES.xml", schema, error));
  CHECK(schema[0].Address("itc") == 0 && schema[1].Address("itc") == 0x82000140);
  SetTableSchema(schema);
  CHECK(TablesMissingFrom("itc") == std::vector<std::string>{"Rows"});
  SetTableSchema({});
  // A file with too few deltas, or deltas past the table's end, is refused.
  WriteBytes(folder / "fixes/itc.xml", Bytes(R"(<Corrections Build="itc"><Deltas Table="Rows">
    <Delta Offset="0" Type="s32" Values="1"/></Deltas></Corrections>)"));
  CHECK(!ReadTableSchema(folder / "TABLES.xml", schema, error) && error.find("1 deltas for 2") != std::string::npos);
  WriteBytes(folder / "fixes/itc.xml", Bytes(R"(<Corrections Build="itc"><Deltas Table="Rows">
    <Delta Offset="0" Type="s32" Values="1"/><Delta Offset="16" Stride="8" Type="s32" Values="1 1"/>
  </Deltas></Corrections>)"));
  CHECK(!ReadTableSchema(folder / "TABLES.xml", schema, error) && error.find("past the table") != std::string::npos);
  fs::remove_all(folder);
}

// Tables written and read back: every type, hex and float forms, an edit, a
// field left out, and files that don't match the schema.
void TestTableFiles() {
  std::vector<TableSchema> schema;
  std::string error;
  CHECK(ParseTableSchema(R"(<Tables Schema="1" Endian="big">
  <Table Name="Mixed" Count="2" Stride="20"><Build Id="sbx" Address="82000010"/>
    <Field Name="a" Offset="0" Type="s8"/><Field Name="b" Offset="1" Type="u8"/>
    <Field Name="c" Offset="2" Type="s16"/><Field Name="d" Offset="4" Type="u32" Format="hex"/>
    <Field Name="e" Offset="8" Type="f32" Count="2"/><Field Name="f" Offset="16" Type="s32"/></Table>
  <Table Name="Little" Count="1" Stride="4" Endian="little"><Build Id="sbx" Address="82000040"/>
    <Field Name="v" Offset="0" Type="u16"/></Table>
  <Table Name="Raw" Size="6"><Build Id="sbx" Address="82000050"/></Table>
</Tables>)", schema, error));
  CHECK(schema.size() == 3 && schema[1].little_endian && !schema[0].little_endian);
  ImageMap map;
  map.base = 0x82000000;
  map.image_size = 0x1000;
  map.sections.push_back({".rdata", 0x82000000, 0x100, false, {}});
  std::vector<uint8_t>& bytes = map.sections[0].bytes;
  bytes.resize(0x56);
  const uint8_t row0[20] = {0xFF, 0x80, 0x80, 0x01, 0xDE, 0xAD, 0xBE, 0xEF, 0x3F, 0x80, 0, 0,  // -1 128 -32767 ...
                            0x7F, 0xC0, 0x12, 0x34, 0x80, 0, 0, 0};                         // a NaN, INT_MIN
  std::memcpy(bytes.data() + 0x10, row0, 20);
  for (int i = 0; i < 20; ++i) {
    bytes[0x24 + i] = uint8_t(i * 7);
  }
  bytes[0x40] = 0x34;
  bytes[0x41] = 0x12;
  for (int i = 0; i < 6; ++i) {
    bytes[0x50 + i] = uint8_t(0xA0 + i);
  }
  const ImageMap original = map;
  std::vector<std::string> files;
  for (const TableSchema& t : schema) {
    std::vector<uint8_t> table(t.Bytes());
    CHECK(ReadImageBytes(map, t.Address("sbx"), table));
    files.push_back(WriteTable(t, "sbx", t.Address("sbx"), table));
    std::fill(table.begin(), table.end(), 0);
    CHECK(WriteImageBytes(map, t.Address("sbx"), table));
  }
  CHECK(files[0].find("<Row a=\"-1\" b=\"128\" c=\"-32767\" d=\"0xDEADBEEF\" e=\"1 0x7FC01234\" f=\"-2147483648\" />") !=
        std::string::npos);
  CHECK(files[1].find("<Row v=\"4660\" />") != std::string::npos);
  CHECK(files[2].find("<Bytes>A0A1A2A3A4A5</Bytes>") != std::string::npos);
  for (size_t i = 0; i < schema.size(); ++i) {
    std::vector<uint8_t> table(schema[i].Bytes());
    CHECK(ReadImageBytes(map, schema[i].Address("sbx"), table));
    CHECK(ReadTable(schema[i], files[i], table, error));
    CHECK(WriteImageBytes(map, schema[i].Address("sbx"), table));
  }
  CHECK(map.sections[0].bytes == original.sections[0].bytes);

  // An edit, a value left out (the image's stays), a table past the stored bytes.
  std::string edited = files[0];
  edited.replace(edited.find("f=\"-2147483648\""), 15, "f=\"7\"");
  edited.replace(edited.find(" b=\"128\""), 8, "");
  std::vector<uint8_t> table(schema[0].Bytes());
  CHECK(ReadImageBytes(map, 0x82000010, table));
  CHECK(ReadTable(schema[0], edited, table, error));
  CHECK(table[16] == 0 && table[19] == 7 && table[1] == 0x80);
  std::vector<uint8_t> tail(16, 0x5A);
  CHECK(WriteImageBytes(map, 0x820000F0, tail) && map.sections[0].bytes.size() == 0x100);
  CHECK(!WriteImageBytes(map, 0x820000F8, tail) && !ReadImageBytes(map, 0x820000F8, tail));

  // Files that don't fit: a row short, a value out of range, a word that isn't a number,
  // too many values, another table's file, a raw table cut short.
  std::string bad = files[0];
  bad.erase(bad.find("  <Row"), bad.find("/>") + 3 - bad.find("  <Row"));
  CHECK(!ReadTable(schema[0], bad, table, error) && error.find("rows") != std::string::npos);
  bad = files[0];
  bad.replace(bad.find("a=\"-1\""), 6, "a=\"300\"");
  CHECK(!ReadTable(schema[0], bad, table, error) && error.find("row 0, a") != std::string::npos);
  bad = files[0];
  bad.replace(bad.find("a=\"-1\""), 6, "a=\"x1\"");
  CHECK(!ReadTable(schema[0], bad, table, error));
  bad = files[0];
  bad.replace(bad.find("e=\"1 "), 6, "e=\"1 2 ");
  CHECK(!ReadTable(schema[0], bad, table, error));
  CHECK(!ReadTable(schema[0], files[1], table, error) && error.find("not the table") != std::string::npos);
  std::vector<uint8_t> raw(6);
  bad = files[2];
  bad.replace(bad.find("A5"), 2, "");
  CHECK(!ReadTable(schema[2], bad, raw, error));

  // Strings tables, constants, text fields and pointers between tables.
  std::vector<TableSchema> kinds;
  CHECK(ParseTableSchema(R"(<Tables Schema="1">
  <Table Name="Names" Kind="strings" Size="16" Align="4"><Build Id="sbx" Address="82000060"/></Table>
  <Table Name="Wide" Kind="strings" Size="12" Encoding="utf16"><Build Id="sbx" Address="82000070"/></Table>
  <Table Name="Cars" Count="2" Stride="16"><Build Id="sbx" Address="82000080"/>
    <Field Name="name" Offset="0" Type="ptr"/><Field Name="tag" Offset="4" Type="ascii" Size="4"/>
    <Field Name="title" Offset="8" Type="utf16" Size="8"/></Table>
  <Table Name="Values" Kind="constants"><Build Id="sbx"/>
    <Constant Name="scale" Address="820000A8" Type="f64"/><Constant Name="next" Address="820000A0" Type="ptr"/></Table>
</Tables>)", kinds, error));
  CHECK(kinds.size() == 4 && kinds[1].align == 2 && kinds[3].Bytes() == 12 && kinds[3].Address("sbx") == 0x820000A0);
  ImageMap small;
  small.base = 0x82000000;
  small.image_size = 0x1000;
  small.sections.push_back({".rdata", 0x82000000, 0x100, false, std::vector<uint8_t>(0xB0, 0)});
  const uint8_t image_bytes[][2] = {
      {0x60, 'A'}, {0x61, 'B'}, {0x64, 'C'}, {0x65, 'D'}, {0x66, 'E'},              // "AB", "CDE"
      {0x71, 0xE9}, {0x74, 0xD8}, {0x75, 0x3D}, {0x76, 0xDE}, {0x77, 0x00},        // U+00E9, U+1F600
      {0x80, 0x82}, {0x82, 0x00}, {0x83, 0x64}, {0x84, 'x'}, {0x85, 0x01},         // Names[1], "x\x01"
      {0x89, 'H'}, {0x8B, 'i'},                                                    // "Hi"
      {0x90, 0x82}, {0x93, 0x61}, {0x94, 'a'}, {0x95, 'b'}, {0x96, 'c'}, {0x97, 'd'},  // Names+1, "abcd"
      {0xA0, 0x82}, {0xA3, 0x90}, {0xA8, 0x3F}, {0xA9, 0xE0}};                     // Cars[1], 0.5
  for (const auto& [at, v] : image_bytes) {
    small.sections[0].bytes[at] = v;
  }
  TableLinks links;
  CHECK(LinksFromImage(kinds, "sbx", small, links, error));
  std::vector<std::string> texts;
  for (const TableSchema& t : kinds) {
    std::vector<uint8_t> table;
    CHECK(ReadTableBytes(t, "sbx", small, table));
    texts.push_back(WriteTable(t, "sbx", t.Address("sbx"), table, &links));
  }
  CHECK(texts[0].find("<String Value=\"AB\" />\n  <String Value=\"CDE\" />") != std::string::npos);
  CHECK(texts[1].find("<String Value=\"\xC3\xA9\" />\n  <String Value=\"\xF0\x9F\x98\x80\" />") != std::string::npos);
  CHECK(texts[2].find("<Row name=\"Names[1]\" tag=\"x\\x01\" title=\"Hi\" />") != std::string::npos);
  CHECK(texts[2].find("<Row name=\"Names+1\" tag=\"abcd\" title=\"\" />") != std::string::npos);
  CHECK(texts[3].find("<Constant Name=\"scale\" Address=\"820000A8\" Value=\"0.5\" />") != std::string::npos);
  CHECK(texts[3].find("Value=\"Cars[1]\"") != std::string::npos);
  // Read back over zeros: the same bytes. Then a longer first string: the
  // second moves and the pointer to it follows.
  ImageMap cleared = small;
  std::fill(cleared.sections[0].bytes.begin() + 0x60, cleared.sections[0].bytes.end(), uint8_t(0));
  std::vector<TableLoad> loads = LoadTables(kinds, "sbx", texts, cleared);
  CHECK(loads[0].loaded && loads[1].loaded && loads[2].loaded && loads[3].loaded);
  CHECK(cleared.sections[0].bytes == small.sections[0].bytes);
  texts[0].replace(texts[0].find("\"AB\""), 4, "\"ABCDEFG\"");
  loads = LoadTables(kinds, "sbx", texts, cleared);
  CHECK(loads[0].loaded && loads[2].loaded && loads[0].changed > 0);
  CHECK(cleared.sections[0].bytes[0x68] == 'C' && cleared.sections[0].bytes[0x83] == 0x68 &&
        cleared.sections[0].bytes[0x93] == 0x61);
  // Too long for the table, a reference to nothing, text too long for its field.
  bad = texts[0];
  bad.replace(bad.find("\"ABCDEFG\""), 9, "\"ABCDEFGHIJKL\"");
  CHECK(!LoadTables(kinds, "sbx", {bad, texts[1], texts[2], texts[3]}, cleared)[0].error.empty());
  bad = texts[2];
  bad.replace(bad.find("Names[1]"), 8, "Names[7]");
  CHECK(!LoadTables(kinds, "sbx", {texts[0], texts[1], bad, texts[3]}, cleared)[2].error.empty());
  bad = texts[2];
  bad.replace(bad.find("\"abcd\""), 6, "\"abcde\"");
  CHECK(!LoadTables(kinds, "sbx", {texts[0], texts[1], bad, texts[3]}, cleared)[2].error.empty());

  // Schemas that don't read.
  std::vector<TableSchema> refused;
  CHECK(!ParseTableSchema(R"(<Tables Endian="middle"><Table Name="T" Size="4"/></Tables>)", refused, error));
  CHECK(!ParseTableSchema(R"(<Tables><Table Name="T" Size="4"/><Table Name="T" Size="4"/></Tables>)", refused, error));
  CHECK(!ParseTableSchema(R"(<Tables><Table Name="T" Count="1" Stride="4">
    <Field Name="a" Offset="2" Type="u32"/></Table></Tables>)", refused, error));
  CHECK(!ParseTableSchema(R"(<Tables><Table Name="T" Kind="strings" Size="4" Encoding="latin1"/></Tables>)", refused,
                          error));
  CHECK(!ParseTableSchema(R"(<Tables><Table Name="T" Kind="constants"><Build Id="sbx"/>
    <Constant Name="a" Type="u32"/></Table></Tables>)", refused, error));
  CHECK(!ParseTableSchema(R"(<Tables><Table Name="T" Count="1" Stride="8">
    <Field Name="a" Offset="0" Type="ascii"/></Table></Tables>)", refused, error));
}

// The shipped schema on the real executable (SBX_TEST_SBX_XEX: a disc image, a
// folder or the default.xex; default: the repo's assets/default.xex.decrypt):
// every table dumped from the image map, its bytes cleared in a copy, read
// back from the dumped text, and the copy compared with the image byte for byte.
void TestRealTables() {
  const char* xex_path = std::getenv("SBX_TEST_SBX_XEX");
  const fs::path xex = xex_path ? PathFromUtf8(xex_path) : fs::path(SBX_TEST_ASSETS) / "default.xex.decrypt";
  const char* schema_path = std::getenv("SBX_TEST_TABLES");
  const fs::path schema_file = schema_path ? PathFromUtf8(schema_path) : fs::path(SBX_TEST_SCHEMA);
  std::error_code ec;
  if (!fs::exists(xex, ec) || !fs::exists(schema_file, ec)) {
    std::printf("Table round trip skipped (no %s or %s).\n", Utf8(xex).c_str(), Utf8(schema_file).c_str());
    return;
  }
  // A decrypted copy has its own extension: read as it is.
  std::vector<uint8_t> file = fs::is_regular_file(xex, ec) ? ReadBytes(xex) : std::vector<uint8_t>();
  std::vector<TableSchema> schema;
  std::string error;
  XexImage image;
  ImageMap map;
  if ((file.empty() && !ReadExecutable(xex, file)) || !ReadTableSchema(schema_file, schema, error) ||
      !LoadXexImage(file, image, error) ||
      !ImageMapFromExecutable(file, image, *FindBuild(KnownBuilds(), "sbx"), nullptr, map, error)) {
    std::fprintf(stderr, "  table round trip: %s\n", error.c_str());
    ++failures;
    return;
  }
  SetTableSchema(schema);
  std::vector<WrittenFile> dumped;
  CHECK(DumpTables(map, kImageBuild, std::string(kImageTablesFolder), dumped, error));
  SetTableSchema({});
  CHECK(dumped.size() == schema.size());
  // Every byte the tables write cleared in a copy, then the files read back over it.
  ImageMap copy = map;
  size_t rows = 0, bytes = 0;
  std::vector<std::string> texts;
  for (size_t i = 0; i < schema.size(); ++i) {
    for (const TableSpan& s : schema[i].WrittenSpans(kImageBuild)) {
      std::vector<uint8_t> zeros(s.size, 0);
      CHECK(WriteImageBytes(copy, s.address, zeros));
      bytes += s.size;
    }
    rows += schema[i].typed() && !schema[i].constants() ? schema[i].count : 0;
    texts.emplace_back(i < dumped.size() ? std::string(dumped[i].data.begin(), dumped[i].data.end()) : "");
  }
  // The engine tables go to the arena (their stock rows: nothing changes).
  TableExtensionArea arena{0x3F000000, 0x01000000, {}};
  const std::vector<TableLoad> loads = LoadTables(schema, kImageBuild, texts, copy, &arena);
  for (size_t i = 0; i < loads.size(); ++i) {
    CHECK(!schema[i].engine || loads[i].changed == 0);
    if (!loads[i].loaded) {
      std::fprintf(stderr, "  %s: %s\n", schema[i].name.c_str(), loads[i].error.c_str());
      ++failures;
    }
  }
  CHECK(copy.sections.size() == map.sections.size());
  for (size_t s = 0; s < copy.sections.size() && s < map.sections.size(); ++s) {
    std::vector<uint8_t> a(map.sections[s].size), b(copy.sections[s].size);
    CHECK(ReadImageBytes(map, map.sections[s].start, a) && ReadImageBytes(copy, copy.sections[s].start, b));
    size_t differ = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
      differ += a[i] != b[i];
    }
    if (differ) {
      std::fprintf(stderr, "  %s: %zu bytes differ after the round trip\n", map.sections[s].name.c_str(), differ);
      ++failures;
    }
  }
  std::printf("Table round trip: %zu tables (%zu rows, %zu bytes) from %s, byte for byte.\n", schema.size(), rows,
              bytes, Utf8(xex.filename()).c_str());
}

// Dumping again on an install: tables a newer schema adds, an edited file kept.
void TestRedump(TestGames& games) {
  SetTableSchema({});
  const fs::path folder = TempFolder("redump");
  const fs::path game = folder / "SBX";
  CHECK(InstallFrom(games, games.sbx_files, folder / "sbx.iso", game));
  CHECK(UndumpedTables(game).empty());  // no TABLES.xml yet
  WriteBytes(game / "TABLES.xml", Bytes(R"(<Tables Schema="1">
  <Table Name="Rows" Count="2" Stride="4"><Build Id="sbx" Address="82000100"/>
    <Field Name="a" Offset="0" Type="u16"/><Field Name="b" Offset="2" Type="u8" Count="2"/></Table>
</Tables>)"));
  CHECK(UndumpedTables(game) == std::vector<std::string>{"TABLES/SBX/Rows.xml"});
  TableRedump result;
  std::string error;
  CHECK(RedumpTables(game, "ASSETS", false, result, error) && result.written.size() == 1 && result.kept.empty());
  CHECK(UndumpedTables(game).empty());
  std::vector<Problem> problems;
  CHECK(Verify(game, "ASSETS", {}, problems, error) && problems.empty());
  InstallManifest manifest;
  CHECK(ReadInstallManifest(game / "install.xml", manifest, error));
  const InstalledFile* entry = manifest.FindFile("TABLES/SBX/Rows.xml");
  CHECK(entry && entry->group == "image" && entry->source == "sbx");

  // An edited table is kept (and verify reports it), unless overwriting is asked for.
  const fs::path rows = game / "ASSETS/TABLES/SBX/Rows.xml";
  auto text = ReadBytes(rows);
  std::string edited(text.begin(), text.end());
  edited.replace(edited.find("a=\"4113\""), 8, "a=\"5\"");
  WriteBytes(rows, Bytes(edited));
  result = {};
  CHECK(RedumpTables(game, "ASSETS", false, result, error) && result.kept.size() == 1 && result.written.empty());
  CHECK(ReadBytes(rows) == Bytes(edited));
  problems.clear();
  CHECK(Verify(game, "ASSETS", {}, problems, error) && problems.size() == 1);
  result = {};
  CHECK(RedumpTables(game, "ASSETS", true, result, error) && result.written.size() == 1);
  problems.clear();
  CHECK(Verify(game, "ASSETS", {}, problems, error) && problems.empty());
  fs::remove_all(folder);
}

// Patches (made-up layout): only the changed rows, fields, constants, strings
// and bytes, rows by index or by key, labels as comments; applying a patch
// over the stock file gives the edited values back.
void TestTablePatches() {
  std::vector<TableSchema> schema;
  std::string error;
  CHECK(ParseTableSchema(R"(<Tables Schema="1">
  <Table Name="Cars" Count="3" Stride="8" Doc="By car."><Build Id="sbx" Address="82000010"/>
    <Field Name="a" Offset="0" Type="s32" Doc="A value."/><Field Name="b" Offset="4" Type="f32"/></Table>
  <Table Name="Named" Count="3" Stride="8" Key="id"><Build Id="sbx" Address="82000030"/>
    <Field Name="id" Offset="0" Type="u32"/><Field Name="v" Offset="4" Type="s32"/></Table>
  <Table Name="Odd" Count="1" Stride="4" Key="nothing"><Build Id="sbx" Address="82000050"/>
    <Field Name="v" Offset="0" Type="s32"/></Table>
  <Table Name="Numbers" Kind="constants"><Build Id="sbx"/>
    <Constant Name="g" Address="82000060" Type="f32"/><Constant Name="n" Address="82000064" Type="u16"/></Table>
  <Table Name="Words" Kind="strings" Size="16" Align="4"><Build Id="sbx" Address="82000070"/></Table>
  <Table Name="Blob" Size="20"><Build Id="sbx" Address="82000080"/></Table>
</Tables>)",
                         schema, error));
  CHECK(schema.size() == 6 && schema[0].key.empty() && schema[1].key == "id" && schema[2].key.empty());
  TableKeys keys;
  CHECK(ParseTableKeys(R"(<Keys Schema="1"><!-- <Set Name="commented"/> -->
  <Set Name="car"><Key Id="0" Label="RX7"/><Key Id="2" Label="CON_X"/><Rows Table="Cars"/>
    <Rows Table="Named" Per="2" First="1"/></Set></Keys>)",
                       keys, error));
  CHECK(keys.sets.size() == 1 && keys.RowLabel("Cars", 0) == "RX7" && keys.RowLabel("Cars", 1).empty() &&
        keys.RowLabel("Named", 0).empty() && keys.RowLabel("Named", 2) == "RX7 (1)" && keys.RowLabel("Other", 0).empty());

  const std::string head = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
  const std::string cars = head + R"(<Table Name="Cars" Build="sbx" Address="82000010" Count="3">
  <Row a="1" b="0.5" />  <!-- 0 RX7 -->
  <Row a="2" b="1" />
  <Row a="3" b="1.5" />  <!-- 2 CON_X -->
</Table>
)";
  std::string patch, out;
  // Unchanged, numbers spelled differently, a field left out: no patch.
  std::string edited = cars;
  edited.replace(edited.find("b=\"1\""), 5, "b=\"1.0\"");
  edited.replace(edited.find(" a=\"3\""), 6, "");
  CHECK(DiffTable(schema[0], cars, edited, patch, error, &keys) && patch.empty());
  edited.replace(edited.find("a=\"1\""), 5, "a=\"-7\"");
  edited.replace(edited.find("b=\"1.5\""), 7, "b=\"2\"");
  CHECK(DiffTable(schema[0], cars, edited, patch, error, &keys));
  CHECK(patch == head + R"(<Table Name="Cars" Mode="patch">
  <Row Index="0" a="-7" />  <!-- 0 RX7 -->
  <Row Index="2" b="2" />  <!-- 2 CON_X -->
</Table>
)");
  CHECK(ApplyTablePatch(schema[0], cars, patch, out, error, &keys));
  CHECK(out == head + R"(<Table Name="Cars" Build="sbx" Address="82000010" Count="3">
  <Row a="-7" b="0.5" />  <!-- 0 RX7 -->
  <Row a="2" b="1" />
  <Row a="3" b="2" />  <!-- 2 CON_X -->
</Table>
)");
  std::vector<uint8_t> bytes(schema[0].Bytes());
  CHECK(ReadTable(schema[0], out, bytes, error));
  CHECK(DiffTable(schema[0], out, edited, patch, error) && patch.empty());
  // Mistakes: a value that doesn't read, a field or row the table doesn't have, a patch as an edited file.
  CHECK(!DiffTable(schema[0], cars, std::string(cars).replace(cars.find("a=\"2\""), 5, "a=\"x\""), patch, error) &&
        error.find("row 1") != std::string::npos);
  CHECK(!DiffTable(schema[0], cars, std::string(cars).replace(cars.find("a=\"2\""), 5, "c=\"2\""), patch, error) &&
        error.find("no field c") != std::string::npos);
  CHECK(!DiffTable(schema[0], cars, cars.substr(0, cars.find("  <Row a=\"3\"")) + "</Table>\n", patch, error));
  CHECK(!DiffTable(schema[0], cars, head + "<Table Name=\"Cars\" Mode=\"patch\"></Table>", patch, error));
  CHECK(!ApplyTablePatch(schema[0], cars, head + "<Table Name=\"Cars\" Mode=\"patch\"><Row Index=\"3\" a=\"1\" /></Table>",
                         out, error));
  CHECK(!ApplyTablePatch(schema[0], cars, head + "<Table Name=\"Cars\" Mode=\"patch\"><Row Index=\"0\" c=\"1\" /></Table>",
                         out, error));

  // By key: the key field's stock value names the row (a duplicate key: by index).
  const std::string named = head + R"(<Table Name="Named" Build="sbx" Address="82000030" Count="3">
  <Row id="10" v="1" />
  <Row id="20" v="2" />
  <Row id="20" v="3" />
</Table>
)";
  edited = named;
  edited.replace(edited.find("v=\"1\""), 5, "v=\"5\"");
  edited.replace(edited.find("v=\"3\""), 5, "v=\"6\"");
  CHECK(DiffTable(schema[1], named, edited, patch, error, &keys));
  CHECK(patch == head + R"(<Table Name="Named" Mode="patch">
  <Row Key="10" v="5" />
  <Row Index="2" v="6" />  <!-- 2 RX7 (1) -->
</Table>
)");
  CHECK(ApplyTablePatch(schema[1], named, patch, out, error) && DiffTable(schema[1], out, edited, patch, error) &&
        patch.empty());
  CHECK(!ApplyTablePatch(schema[1], named, head + "<Table Name=\"Named\" Mode=\"patch\"><Row Key=\"20\" v=\"1\" /></Table>",
                         out, error) &&
        error.find("two rows") != std::string::npos);
  CHECK(!ApplyTablePatch(schema[1], named, head + "<Table Name=\"Named\" Mode=\"patch\"><Row Key=\"30\" v=\"1\" /></Table>",
                         out, error));

  // Constants by name.
  const std::string numbers = head + R"(<Table Name="Numbers" Build="sbx" Kind="constants">
  <Constant Name="g" Address="82000060" Value="9.5" />
  <Constant Name="n" Address="82000064" Value="7" />
</Table>
)";
  edited = std::string(numbers).replace(numbers.find("Value=\"7\""), 9, "Value=\"0x8\"");
  CHECK(DiffTable(schema[3], numbers, edited, patch, error) && patch == head + R"(<Table Name="Numbers" Mode="patch">
  <Constant Name="n" Value="0x8" />
</Table>
)");
  CHECK(ApplyTablePatch(schema[3], numbers, patch, out, error) &&
        out == std::string(numbers).replace(numbers.find("Value=\"7\""), 9, "Value=\"0x8\""));
  CHECK(!DiffTable(schema[3], numbers, std::string(numbers).replace(numbers.find("\"n\""), 3, "\"m\""), patch, error));

  // Strings by index; one past the stock count appends; they must still fit; none removed.
  const std::string words = head + R"(<Table Name="Words" Build="sbx" Address="82000070" Kind="strings" Size="16">
  <String Value="ab" />
  <String Value="cd" />
</Table>
)";
  edited = std::string(words).replace(words.find("  <String Value=\"cd\" />"), 23,
                                      "  <String Value=\"ce\" />\n  <String Value=\"x\" />");
  CHECK(DiffTable(schema[4], words, edited, patch, error) && patch == head + R"(<Table Name="Words" Mode="patch">
  <String Index="1" Value="ce" />
  <String Index="2" Value="x" />
</Table>
)");
  CHECK(ApplyTablePatch(schema[4], words, patch, out, error) && DiffTable(schema[4], out, edited, patch, error) &&
        patch.empty());
  CHECK(!DiffTable(schema[4], words, std::string(words).replace(words.find("  <String Value=\"cd\" />\n"), 24, ""),
                   patch, error) &&
        error.find("remove") != std::string::npos);
  CHECK(!DiffTable(schema[4], words, std::string(words).replace(words.find("cd"), 2, "cdefghijklmnop"), patch, error));

  // Raw bytes: runs of changed bytes, joined across short gaps.
  const std::string blob = head + R"(<Table Name="Blob" Build="sbx" Address="82000080" Size="20">
  <Bytes>0000000000000000000000000000000000000000</Bytes>
</Table>
)";
  edited = std::string(blob).replace(blob.find("<Bytes>") + 7, 40, "0100000200000000000000000000000000000003");
  CHECK(DiffTable(schema[5], blob, edited, patch, error) && patch == head + R"(<Table Name="Blob" Mode="patch">
  <Bytes Offset="0">01000002</Bytes>
  <Bytes Offset="19">03</Bytes>
</Table>
)");
  CHECK(ApplyTablePatch(schema[5], blob, patch, out, error) && out == edited);
}

// sbx --diff-tables on an install: edited dumps against the stock dump made
// again from the image map (an edited installed file doesn't count), labels
// from KEYS.xml, files that aren't a table's skipped.
void TestDiffTables(TestGames& games) {
  SetTableSchema({});
  const fs::path folder = TempFolder("diff_tables");
  const fs::path game = folder / "SBX";
  CHECK(InstallFrom(games, games.sbx_files, folder / "sbx.iso", game));
  WriteBytes(game / "TABLES.xml", Bytes(R"(<Tables Schema="1">
  <Table Name="Rows" Count="2" Stride="4"><Build Id="sbx" Address="82000100"/>
    <Field Name="a" Offset="0" Type="u16"/><Field Name="b" Offset="2" Type="u8" Count="2"/></Table>
</Tables>)"));
  WriteBytes(game / "KEYS.xml", Bytes(R"(<Keys Schema="1"><Set Name="car"><Key Id="1" Label="RX8"/>
  <Rows Table="Rows"/></Set></Keys>)"));
  TableRedump redump;
  std::string error;
  CHECK(RedumpTables(game, "ASSETS", false, redump, error) && redump.written.size() == 1);
  const fs::path installed = game / "ASSETS/TABLES/SBX/Rows.xml";
  auto data = ReadBytes(installed);
  const std::string stock(data.begin(), data.end());
  CHECK(stock.find(" />  <!-- 1 RX8 -->\n") != std::string::npos);

  // The installed file edited too: the diff still goes against the image's values.
  std::string changed = stock;
  changed.replace(changed.find("a=\"4113\""), 8, "a=\"5\"");
  WriteBytes(installed, Bytes(changed));
  const fs::path edited = folder / "edited";
  fs::create_directories(edited);
  WriteBytes(edited / "Rows.xml", Bytes(std::string(stock).replace(stock.rfind("a=\""), 4, "a=\"9")));
  WriteBytes(edited / "notes.xml", Bytes("<Notes/>"));
  TableDiffResult result;
  CHECK(DiffTables(game, "ASSETS", edited, folder / "mod/TABLES", result, error));
  CHECK(result.written == std::vector<std::string>{"Rows"} && result.skipped == std::vector<std::string>{"notes.xml"});
  data = ReadBytes(folder / "mod/TABLES/Rows.xml");
  const std::string patch(data.begin(), data.end());
  CHECK(patch.find("<Table Name=\"Rows\" Mode=\"patch\">") != std::string::npos &&
        patch.find("<Row Index=\"1\" a=\"9") != std::string::npos && patch.find("<!-- 1 RX8 -->") != std::string::npos &&
        patch.find("Index=\"0\"") == std::string::npos);
  // Unchanged: no patch.
  WriteBytes(edited / "Rows.xml", Bytes(stock));
  result = {};
  CHECK(DiffTables(game, "ASSETS", edited, folder / "mod2", result, error) && result.written.empty() &&
        result.unchanged.size() == 1 && !fs::exists(folder / "mod2"));
  SetTableSchema({});
  SetTableKeys({});
  fs::remove_all(folder);
}

// --- Mod packages and table patches ------------------------------------------

void WriteText(const fs::path& path, const std::string& text) { WriteBytes(path, Bytes(text)); }

// A package folder with a manifest; `body` goes inside <Mod>.
void MakePackage(const fs::path& addon_data, const std::string& folder, const std::string& head,
                 const std::string& body = "") {
  WriteText(addon_data / folder / "MOD.xml", "<?xml version=\"1.0\"?>\n<Mod " + head + ">\n" + body + "</Mod>\n");
}

const char kModSchema[] = R"(<Tables Schema="1" Endian="big">
  <Table Name="Cars" Count="3" Stride="8" Gameplay="true"><Build Id="sbx" Address="82000010"/>
    <Field Name="rim" Offset="0" Type="s32"/><Field Name="width" Offset="4" Type="f32"/></Table>
  <Table Name="Awards" Count="2" Stride="8" Key="id"><Build Id="sbx" Address="82000030"/>
    <Field Name="kind" Offset="0" Type="s32"/><Field Name="id" Offset="4" Type="s32"/></Table>
  <Table Name="Names" Kind="strings" Size="12" Encoding="ascii"><Build Id="sbx" Address="82000040"/></Table>
  <Table Name="Physics" Kind="constants"><Build Id="sbx"/>
    <Constant Name="gravity" Address="82000050" Type="f32"/><Constant Name="drag" Address="82000054" Type="f32"/></Table>
  <Table Name="Blob" Size="4"><Build Id="sbx" Address="82000058"/></Table>
</Tables>)";

const char kCarsDump[] = R"(<?xml version="1.0" encoding="utf-8"?>
<Table Name="Cars" Build="sbx" Address="82000010" Count="3">
  <Row rim="15" width="195" />
  <Row rim="16" width="205" />
  <Row rim="17" width="225" />
</Table>
)";
const char kAwardsDump[] = R"(<Table Name="Awards" Build="sbx" Address="82000030" Count="2">
  <Row kind="0" id="7" />
  <Row kind="1" id="9" />
</Table>
)";
const char kNamesDump[] = R"(<Table Name="Names" Build="sbx" Address="82000040" Kind="strings" Size="12">
  <String Value="Z33" />
  <String Value="R34" />
</Table>
)";
const char kPhysicsDump[] = R"(<Table Name="Physics" Build="sbx" Kind="constants">
  <Constant Name="gravity" Address="82000050" Value="9.8" />
  <Constant Name="drag" Address="82000054" Value="0.3" />
</Table>
)";

void TestModManifests() {
  mods::Manifest m;
  std::vector<std::string> errors;
  CHECK(mods::ParseManifest(R"(<Mod Id="z33_tires" Name="Z33 tires" Version="1.2" Author="A &amp; B">
  <Description>
    Wider &lt;tires&gt;.
  </Description>
  <Requires Id="tire_pack"/><After Id="other"/><Conflicts Id="alt"/>
  <Build Path="BUILD"/><BuildCrs Path="CRS"/><Tables Path="TABLES"/>
</Mod>)", m, errors));
  CHECK(errors.empty());
  CHECK(m.id == "z33_tires" && m.name == "Z33 tires" && m.version == "1.2" && m.author == "A & B");
  CHECK(m.description == "Wider <tires>.");
  CHECK(m.needs == std::vector<std::string>{"tire_pack"} && m.after == std::vector<std::string>{"other"} &&
        m.conflicts == std::vector<std::string>{"alt"});
  CHECK(m.build == "BUILD" && m.build_crs == "CRS" && m.tables == "TABLES");
  // Name defaults to the Id.
  m = {};
  CHECK(mods::ParseManifest(R"(<Mod Id="a.b-c"/>)", m, errors) && m.name == "a.b-c");
  // Bad ones.
  for (const char* text : {R"(<Mod Name="no id"/>)", R"(<Mod Id="has space"/>)", R"(<Package Id="x"/>)",
                           R"(<Mod Id="x"><Requires Id="x"/></Mod>)", R"(<Mod Id="x"><Requires/></Mod>)",
                           R"(<Mod Id="x"><Build/></Mod>)"}) {
    errors.clear();
    m = {};
    CHECK(!mods::ParseManifest(text, m, errors) && !errors.empty());
  }

  // The mod list round trip; a missing file is an empty list.
  const fs::path folder = TempFolder("mod_list");
  std::vector<mods::ListEntry> list = {{"a", true}, {"b", false}, {"c", true}};
  std::string error;
  CHECK(xml::WriteFile(folder / "mods.xml", mods::WriteModList(list), error));
  std::vector<mods::ListEntry> read;
  CHECK(mods::ReadModList(folder / "mods.xml", read, error) && read.size() == 3);
  CHECK(read[0].id == "a" && read[0].enabled && read[1].id == "b" && !read[1].enabled && read[2].id == "c");
  CHECK(mods::ReadModList(folder / "none.xml", read, error) && read.empty());
  WriteText(folder / "bad.xml", "<Other/>");
  CHECK(!mods::ReadModList(folder / "bad.xml", read, error));
}

// The ids of the packages that load, in load order.
std::vector<std::string> LoadOrder(const mods::ModSet& set) {
  std::vector<std::string> ids;
  for (size_t i : set.order) {
    ids.push_back(set.packages[i].manifest.id);
  }
  return ids;
}

const mods::Package* PackageOf(const mods::ModSet& set, const std::string& id) {
  for (const mods::Package& p : set.packages) {
    if (p.manifest.id == id) {
      return &p;
    }
  }
  return nullptr;
}

bool HasText(const std::vector<std::string>& lines, const std::string& part) {
  return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
}

void TestModOrder() {
  const fs::path addon = TempFolder("mod_order") / "ADDON_DATA";
  // The built-in addons aren't packages; nor is a folder ADDON.xml names.
  WriteText(addon / "ADDON.xml", R"(<TOC><Language Code="EN" Path="LANGUAGE/EN"/><Font Script="DEFAULT" Path="EXTRA_FONTS/DEFAULT"/></TOC>)");
  fs::create_directories(addon / "LANGUAGE" / "EN");
  fs::create_directories(addon / "CUSTOM_MUSIC");
  fs::create_directories(addon / "extra_fonts" / "DEFAULT");
  fs::create_directories(addon / ".git");
  fs::create_directories(addon / "Loose");  // no MOD.xml
  MakePackage(addon, "A", R"(Id="a" Name="Mod A")");
  MakePackage(addon, "B", R"(Id="b")", R"(<Requires Id="c"/>)");
  MakePackage(addon, "C", R"(Id="c")");
  MakePackage(addon, "D", R"(Id="d")", R"(<After Id="a"/>)");
  MakePackage(addon, "E", R"(Id="e")", R"(<Conflicts Id="a"/>)");
  MakePackage(addon, "F", R"(Id="f")", R"(<Requires Id="missing"/>)");
  MakePackage(addon, "G", R"(Id="g")", R"(<Requires Id="h"/>)");
  MakePackage(addon, "H", R"(Id="h")", R"(<After Id="g"/>)");
  MakePackage(addon, "I", R"(Id="a")");  // the same Id as A
  MakePackage(addon, "J", R"(Id="j")", R"(<Requires Id="f"/>)");

  std::vector<mods::Package> found = mods::FindPackages(addon);
  std::vector<std::string> folders;
  for (const mods::Package& p : found) {
    folders.push_back(p.folder_name);
  }
  CHECK((folders == std::vector<std::string>{"A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "Loose"}));
  CHECK(!found.back().errors.empty());  // Loose: no MOD.xml

  // Default: nothing enabled.
  mods::ModSet set = mods::Resolve(mods::FindPackages(addon), {}, {});
  CHECK(set.order.empty() && set.packages.size() == 11);

  // The list's order; B moves after C (Requires), D after A (After) only when A loads.
  set = mods::Resolve(mods::FindPackages(addon), {{"d"}, {"b"}, {"a"}, {"c"}, {"nobody"}}, {});
  CHECK((LoadOrder(set) == std::vector<std::string>{"a", "d", "c", "b"}));
  CHECK(HasText(PackageOf(set, "d")->notes, "loads after a"));
  CHECK(HasText(PackageOf(set, "b")->notes, "loads after c"));
  CHECK(HasText(set.warnings, "nobody"));
  CHECK(set.packages[0].manifest.id == "d" && set.packages[1].manifest.id == "b");  // the list's order kept
  set = mods::Resolve(mods::FindPackages(addon), {{"d"}, {"a", false}}, {});
  CHECK((LoadOrder(set) == std::vector<std::string>{"d"}));

  // A requirement not enabled, not installed, or not loading (and what needs that).
  set = mods::Resolve(mods::FindPackages(addon), {{"b"}, {"f"}, {"j"}}, {});
  CHECK(LoadOrder(set).empty());
  CHECK(HasText(PackageOf(set, "b")->errors, "needs c (not enabled)"));
  CHECK(HasText(PackageOf(set, "f")->errors, "needs missing (not in ADDON_DATA)"));
  CHECK(HasText(PackageOf(set, "j")->errors, "needs f (it doesn't load)"));

  // A declared conflict: the declaring package gives way.
  set = mods::Resolve(mods::FindPackages(addon), {{"e"}, {"a"}}, {});
  CHECK((LoadOrder(set) == std::vector<std::string>{"a"}));
  CHECK(HasText(PackageOf(set, "e")->errors, "conflicts with a"));

  // A cycle of Requires and After.
  set = mods::Resolve(mods::FindPackages(addon), {{"g"}, {"h"}, {"c"}}, {});
  CHECK((LoadOrder(set) == std::vector<std::string>{"c"}));
  CHECK(HasText(PackageOf(set, "g")->errors, "cycle") && HasText(PackageOf(set, "h")->errors, "cycle"));

  // Two folders with one Id: the second doesn't load.
  set = mods::Resolve(mods::FindPackages(addon), {{"a"}}, {});
  CHECK((LoadOrder(set) == std::vector<std::string>{"a"}) && set.packages[0].folder_name == "A");
  size_t with_same = 0;
  for (const mods::Package& p : set.packages) {
    with_same += HasText(p.errors, "has the same Id");
  }
  CHECK(with_same == 1);

  // ListOf keeps every package, in order.
  const std::vector<mods::ListEntry> list = mods::ListOf(set);
  CHECK(list.size() == set.packages.size() && list[0].id == "a" && list[0].enabled && !list[1].enabled);
  CHECK(!mods::Report(set).empty());
}

void TestModTablePatches() {
  std::vector<TableSchema> schema;
  std::string error;
  CHECK(ParseTableSchema(kModSchema, schema, error));
  CHECK(schema[0].gameplay && !schema[1].gameplay && schema[1].key == "id");
  std::vector<TableSchema> bad;
  CHECK(ParseTableSchema(R"(<Tables><Table Name="X" Count="1" Stride="4" Key="nope"><Build Id="sbx" Address="82000000"/>
    <Field Name="a" Offset="0" Type="u32"/></Table></Tables>)", bad, error));
  CHECK(bad.size() == 1 && bad[0].key.empty());  // a Key naming no field is ignored

  auto read = [&](const std::string& name, const std::string& text, const std::string& base, TablePatch& patch,
                  std::vector<std::string>& errors) {
    patch = {};
    patch.source = "test";
    patch.file = name + ".xml";
    errors.clear();
    return ReadTablePatch(schema, name, text, base, patch, errors);
  };
  TablePatch patch;
  std::vector<std::string> errors;
  CHECK(read("Cars", R"(<Table Name="Cars" Mode="patch"><Row Index="1" rim="18"/><Row Index="2" width="235.5" rim="19"/></Table>)",
             kCarsDump, patch, errors));
  CHECK(patch.edits.size() == 3 && patch.edits[0].row == 1 && patch.edits[0].field == "rim" && patch.edits[0].value == "18");
  // By key, resolved against the dump, or left for the merge without one.
  CHECK(read("Awards", R"(<Table Name="Awards" Mode="patch"><Row Key="9" kind="5"/></Table>)", kAwardsDump, patch, errors));
  CHECK(patch.edits.size() == 1 && patch.edits[0].row == 1 && patch.edits[0].key.empty());
  CHECK(read("Awards", R"(<Table Name="Awards" Mode="patch"><Row Key="9" kind="5"/></Table>)", "", patch, errors));
  CHECK(patch.edits.size() == 1 && patch.edits[0].key == "9");
  CHECK(read("Names", R"(<Table Name="Names" Mode="patch"><String Index="1" Value="S15"/></Table>)", kNamesDump, patch, errors));
  CHECK(read("Physics", R"(<Table Name="Physics" Mode="patch"><Constant Name="gravity" Value="9.81"/></Table>)", kPhysicsDump, patch, errors));

  // What a patch can't do.
  const std::pair<const char*, const char*> refused[] = {
      {"Nope", R"(<Table Name="Nope" Mode="patch"><Row Index="0" a="1"/></Table>)"},                // no such table
      {"Cars", kCarsDump},                                                          // a dump
      {"Cars", R"(<Table Name="Cars" Mode="patch"><Row Index="3" rim="1"/></Table>)"},              // no row 3 (no adding)
      {"Cars", R"(<Table Name="Cars" Mode="patch"><Row Index="0" diameter="1"/></Table>)"},         // no such field
      {"Cars", R"(<Table Name="Cars" Mode="patch"><Row Index="0" rim="wide"/></Table>)"},           // doesn't read
      {"Cars", R"(<Table Name="Awards" Mode="patch"><Row Index="0" rim="1"/></Table>)"},  // another table's
      {"Cars", R"(<Table Name="Cars" Mode="patch"><Row Key="1" rim="1"/></Table>)"},                // no Key field
      {"Cars", R"(<Table Name="Cars" Mode="patch"></Table>)"},                                     // nothing
      {"Awards", R"(<Table Name="Awards" Mode="patch"><Row Key="8" kind="1"/></Table>)"},             // no row has it
      {"Names", R"(<Table Name="Names" Mode="patch"><String Index="3" Value="x"/></Table>)"},        // past the end
      {"Physics", R"(<Table Name="Physics" Mode="patch"><Constant Name="lift" Value="1"/></Table>)"},  // no such constant
      {"Blob", R"(<Table Name="Blob" Mode="patch"><Row Index="0" a="1"/></Table>)"},                // raw
  };
  for (const auto& [name, text] : refused) {
    const std::string base = std::string(name) == "Cars" ? kCarsDump : std::string(name) == "Awards" ? kAwardsDump
                             : std::string(name) == "Names" ? kNamesDump : kPhysicsDump;
    CHECK(!read(name, text, base, patch, errors) && !errors.empty());
  }

  // Merged field by field in order: the later patch wins, a conflict listed.
  TablePatch first, second;
  CHECK(read("Cars", R"(<Table Name="Cars" Mode="patch"><Row Index="0" rim="16"/><Row Index="2" width="230"/></Table>)", kCarsDump, first, errors));
  first.source = "first";
  CHECK(read("Cars", R"(<Table Name="Cars" Mode="patch"><Row Index="0" rim="18" width="200"/><Row Index="2" width="230"/></Table>)", kCarsDump, second, errors));
  second.source = "second";
  std::string merged;
  std::vector<TableConflict> conflicts;
  std::vector<std::string> problems;
  CHECK(MergeTablePatches(schema[0], kCarsDump, {&first, &second}, merged, conflicts, problems, error));
  CHECK(merged.find(R"(<Row rim="18" width="200" />)") != std::string::npos);
  CHECK(merged.find(R"(<Row rim="16" width="205" />)") != std::string::npos);  // untouched
  CHECK(merged.find(R"(<Row rim="17" width="230" />)") != std::string::npos);
  CHECK(conflicts.size() == 1 && conflicts[0].where == "row 0 rim" && conflicts[0].first == "first" &&
        conflicts[0].second == "second" && conflicts[0].second_value == "18");
  CHECK(problems.empty());
  // The merged text loads like a dump: only the patched bytes change.
  ImageMap map;
  map.base = 0x82000000;
  map.image_size = 0x1000;
  map.sections.push_back({".rdata", 0x82000000, 0x100, false, std::vector<uint8_t>(0x60)});
  std::vector<std::string> texts(schema.size());
  texts[0] = kCarsDump;
  CHECK(LoadTables(schema, "sbx", texts, map)[0].error.empty());
  const ImageMap before = map;
  texts[0] = merged;
  const std::vector<TableLoad> loads = LoadTables(schema, "sbx", texts, map);
  CHECK(loads[0].error.empty() && loads[0].changed > 0);
  std::vector<uint8_t> row0(8), row1(8);
  CHECK(ReadImageBytes(map, 0x82000010, row0) && ReadImageBytes(map, 0x82000018, row1));
  CHECK(row0[3] == 18);
  std::vector<uint8_t> old1(8);
  CHECK(ReadImageBytes(before, 0x82000018, old1) && row1 == old1);

  // A key resolved at the merge; one that matches no row is left out.
  TablePatch keyed, lost;
  CHECK(read("Awards", R"(<Table Name="Awards" Mode="patch"><Row Key="7" kind="3"/></Table>)", "", keyed, errors));
  CHECK(read("Awards", R"(<Table Name="Awards" Mode="patch"><Row Key="8" kind="4"/></Table>)", "", lost, errors));
  conflicts.clear();
  CHECK(MergeTablePatches(schema[1], kAwardsDump, {&keyed, &lost}, merged, conflicts, problems, error));
  CHECK(merged.find(R"(<Row kind="3" id="7" />)") != std::string::npos && problems.size() == 1);

  // Strings: a changed string moves the others; too long for the block is refused.
  TablePatch name;
  CHECK(read("Names", R"(<Table Name="Names" Mode="patch"><String Index="0" Value="GT-R"/></Table>)", kNamesDump, name, errors));
  CHECK(MergeTablePatches(schema[2], kNamesDump, {&name}, merged, conflicts, problems, error));
  CHECK(merged.find(R"(<String Value="GT-R" />)") != std::string::npos);
  CHECK(!read("Names", R"(<Table Name="Names" Mode="patch"><String Index="0" Value="Skyline GT"/></Table>)", kNamesDump, name, errors));
  CHECK(read("Names", R"(<Table Name="Names" Mode="patch"><String Index="0" Value="Skyline GT"/></Table>)", "", name, errors));
  problems.clear();
  CHECK(MergeTablePatches(schema[2], kNamesDump, {&name}, merged, conflicts, problems, error));
  CHECK(problems.size() == 1 && merged.find("Skyline GT") == std::string::npos);
  // The stock count appends a string.
  CHECK(read("Names", R"(<Table Name="Names" Mode="patch"><String Index="2" Value="S"/></Table>)", kNamesDump, name, errors));
  CHECK(MergeTablePatches(schema[2], kNamesDump, {&name}, merged, conflicts, problems, error));
  CHECK(merged.find(R"(<String Value="S" />)") != std::string::npos);

  // Constants by name.
  CHECK(read("Physics", R"(<Table Name="Physics" Mode="patch"><Constant Name="drag" Value="0.25"/></Table>)", kPhysicsDump, patch, errors));
  CHECK(MergeTablePatches(schema[3], kPhysicsDump, {&patch}, merged, conflicts, problems, error));
  CHECK(merged.find(R"(<Constant Name="drag" Address="82000054" Value="0.25" />)") != std::string::npos &&
        merged.find(R"(<Constant Name="gravity" Address="82000050" Value="9.8" />)") != std::string::npos);

  // Raw tables by bytes.
  TablePatch raw;
  CHECK(read("Blob", R"(<Table Name="Blob" Mode="patch"><Bytes Offset="1">FFEE</Bytes></Table>)", "", raw, errors));
  CHECK(raw.edits.size() == 2 && raw.edits[1].row == 2 && raw.edits[1].value == "EE");
  CHECK(MergeTablePatches(schema[4], "<Table Name=\"Blob\" Build=\"sbx\" Address=\"82000058\" Size=\"4\">\n  <Bytes>00000000</Bytes>\n</Table>\n",
                          {&raw}, merged, conflicts, problems, error));
  CHECK(merged.find("<Bytes>00FFEE00</Bytes>") != std::string::npos);
  CHECK(!read("Blob", R"(<Table Name="Blob" Mode="patch"><Bytes Offset="3">FFEE</Bytes></Table>)", "", raw, errors));

  // Every field of every row: a dump written as a patch.
  CHECK(read("Cars", R"(<Table Name="Cars" Mode="patch"><Row Index="0" rim="1" width="1"/><Row Index="1" rim="1" width="1"/>
    <Row Index="2" rim="1" width="1"/></Table>)", kCarsDump, patch, errors));
  CHECK(PatchSetsEverything(schema[0], patch) && !PatchSetsEverything(schema[0], first));
}

// Growable tables: the schema's Grow, Split and Fallback, rows added by
// patches (in order, from a row), their merge, the extension blocks LoadTables
// lays out (stock rows untouched, references to added rows), and the refs'
// row arithmetic.
void TestTableGrowth() {
  std::vector<TableSchema> schema;
  std::string error;
  CHECK(ParseTableSchema(R"(<Tables Schema="1">
  <Table Name="Faces" Count="3" Stride="8" Grow="extend"><Build Id="sbx" Address="82000010"/>
    <Field Name="a" Offset="0" Type="s32"/><Field Name="b" Offset="6" Type="u16"/></Table>
  <Table Name="Tires" Count="4" Stride="4" Grow="extend" Split="2" Fallback="1"><Build Id="sbx" Address="82000030"/>
    <Field Name="rim" Offset="0" Type="s32"/></Table>
  <Table Name="Kits" Count="2" Stride="4" Grow="extend" Fallback="none"><Build Id="sbx" Address="82000040"/>
    <Field Name="v" Offset="0" Type="s32"/></Table>
  <Table Name="Words" Kind="strings" Size="8" Count="2" Align="4" Grow="extend"><Build Id="sbx" Address="82000048"/></Table>
  <Table Name="List" Count="2" Stride="4" Grow="extend"><Build Id="sbx" Address="82000050"/>
    <Field Name="name" Offset="0" Type="ptr"/></Table>
  <Table Name="Fixed" Count="2" Stride="4"><Build Id="sbx" Address="82000058"/>
    <Field Name="v" Offset="0" Type="s32"/></Table>
</Tables>)",
                         schema, error));
  CHECK(schema.size() == 6 && schema[0].grow && !schema[0].fallback_past && schema[1].split == 2 &&
        schema[1].fallback == 1 && schema[2].fallback_past && schema[3].grow && schema[3].count == 2 &&
        !schema[5].grow);
  std::vector<TableSchema> bad;
  for (const char* table : {
           R"(<Table Name="X" Count="2" Stride="4" Grow="yes"><Field Name="v" Offset="0" Type="s32"/></Table>)",
           R"(<Table Name="X" Count="2" Stride="4" Split="1"><Field Name="v" Offset="0" Type="s32"/></Table>)",
           R"(<Table Name="X" Count="2" Stride="4" Grow="extend" Split="2"><Field Name="v" Offset="0" Type="s32"/></Table>)",
           R"(<Table Name="X" Count="2" Stride="4" Grow="extend" Fallback="2"><Field Name="v" Offset="0" Type="s32"/></Table>)",
           R"(<Table Name="X" Kind="strings" Size="8" Grow="extend"></Table>)",
           R"(<Table Name="X" Size="8" Grow="extend"></Table>)",
           R"(<Table Name="X" Kind="constants" Grow="extend"><Constant Name="c" Address="82000000" Type="u32"/></Table>)"}) {
    CHECK(!ParseTableSchema(std::string("<Tables>") + table + "</Tables>", bad, error) && !error.empty());
  }

  // The image: the tables' bytes, Faces' bytes between fields (4-5) marked.
  ImageMap map;
  map.base = 0x82000000;
  map.image_size = 0x1000;
  std::vector<uint8_t> image(0x60);
  for (uint32_t row = 0; row < 3; ++row) {
    Be32(image, 0x10 + row * 8, 10 + row);
    image[0x10 + row * 8 + 4] = uint8_t(0xA0 + row);
    image[0x10 + row * 8 + 5] = uint8_t(0xB0 + row);
    image[0x10 + row * 8 + 7] = uint8_t(20 + row);
  }
  for (uint32_t row = 0; row < 4; ++row) {
    Be32(image, 0x30 + row * 4, 15 + row);
  }
  Be32(image, 0x40, 1);
  Be32(image, 0x44, 2);
  std::memcpy(&image[0x48], "ab\0\0cd\0\0", 8);
  Be32(image, 0x50, 0x8200004C);
  Be32(image, 0x54, 0x82000048);
  Be32(image, 0x58, 3);
  map.sections.push_back({".rdata", 0x82000000, 0x100, false, image});
  TableLinks links;
  CHECK(LinksFromImage(schema, "sbx", map, links, error));
  std::vector<std::string> dumps;
  for (const TableSchema& t : schema) {
    std::vector<uint8_t> bytes;
    CHECK(ReadTableBytes(t, "sbx", map, bytes));
    dumps.push_back(WriteTable(t, "sbx", t.Address("sbx"), bytes, &links));
  }
  CHECK(dumps[4].find(R"(<Row name="Words[1]" />)") != std::string::npos);

  // Rows added in order, each from its From row (default the fallback, 0).
  std::string out;
  CHECK(ApplyTablePatch(schema[0], dumps[0], R"(<Table Name="Faces" Mode="patch">
  <Row Index="3" Add="true" From="1" a="7" />
  <Row Add="true" b="9" />
  <Row Index="4" a="8" />
</Table>)", out, error));
  CHECK(out.find(R"(<Row From="1" a="7" b="21" />)") != std::string::npos &&
        out.find(R"(<Row From="0" a="8" b="9" />)") != std::string::npos);
  std::string twice;
  CHECK(ApplyTablePatch(schema[0], out, R"(<Table Name="Faces" Mode="patch"><Row Index="3" b="1" /><Row Add="true" From="4" /></Table>)",
                        twice, error));
  CHECK(twice.find(R"(<Row From="1" a="7" b="1" />)") != std::string::npos &&
        twice.find(R"(<Row From="4" a="8" b="9" />)") != std::string::npos);
  for (const char* patch : {
           R"(<Table Name="Faces" Mode="patch"><Row Index="5" Add="true" a="1" /></Table>)",   // not the next row
           R"(<Table Name="Faces" Mode="patch"><Row Index="0" Add="true" a="1" /></Table>)",   // a stock row
           R"(<Table Name="Faces" Mode="patch"><Row Add="true" From="3" a="1" /></Table>)",    // From past the rows
           R"(<Table Name="Faces" Mode="patch"><Row Index="1" From="0" a="1" /></Table>)"}) {  // From on a stock row
    CHECK(!ApplyTablePatch(schema[0], dumps[0], patch, out, error) && !error.empty());
  }
  CHECK(!ApplyTablePatch(schema[5], dumps[5], R"(<Table Name="Fixed" Mode="patch"><Row Index="2" v="1" /></Table>)",
                         out, error) &&
        error.find("growable") != std::string::npos);
  CHECK(!ApplyTablePatch(schema[5], dumps[5], R"(<Table Name="Fixed" Mode="patch"><Row Add="true" v="1" /></Table>)",
                         out, error));

  // An edited dump with more rows: the patch adds them, every field given.
  std::string edited = dumps[0];
  edited.insert(edited.find("</Table>"), "  <Row a=\"30\" b=\"31\" />\n");
  std::string patch;
  CHECK(DiffTable(schema[0], dumps[0], edited, patch, error));
  CHECK(patch.find(R"(<Row Index="3" Add="true" a="30" b="31" />)") != std::string::npos);
  CHECK(ApplyTablePatch(schema[0], dumps[0], patch, out, error) && out.find(R"(<Row From="0" a="30" b="31" />)") != std::string::npos);
  edited = dumps[5];
  edited.insert(edited.find("</Table>"), "  <Row v=\"30\" />\n");
  CHECK(!DiffTable(schema[5], dumps[5], edited, patch, error));

  // The validator: adding only to a growable table; each package's appended rows its own.
  auto read = [&](const std::string& name, const std::string& text, const std::string& base, TablePatch& p,
                  const std::string& source) {
    std::vector<std::string> errors;
    p = {};
    p.source = source;
    p.file = name + ".xml";
    return ReadTablePatch(schema, name, text, base, p, errors);
  };
  TablePatch first, second, third;
  CHECK(!read("Fixed", R"(<Table Name="Fixed" Mode="patch"><Row Index="2" v="1" /></Table>)", dumps[5], first, "a"));
  CHECK(!read("Fixed", R"(<Table Name="Fixed" Mode="patch"><Row Add="true" v="1" /></Table>)", dumps[5], first, "a"));
  CHECK(!read("Faces", R"(<Table Name="Faces" Mode="patch"><Row Index="4" Add="true" a="1" /></Table>)", dumps[0], first, "a"));
  CHECK(read("Faces", R"(<Table Name="Faces" Mode="patch"><Row Add="true" From="2" /></Table>)", dumps[0], first, "a"));
  CHECK(first.edits.empty());  // a copy of row 2: adds a row, sets no field
  CHECK(read("Faces", R"(<Table Name="Faces" Mode="patch"><Row Add="true" a="5" /><Row Index="0" a="6" /></Table>)",
             dumps[0], second, "b"));
  CHECK(second.edits.size() == 2 && second.edits[0].appended && !second.edits[1].appended);
  CHECK(read("Faces", R"(<Table Name="Faces" Mode="patch"><Row Add="true" a="9" /><Row Index="0" a="7" /></Table>)",
             dumps[0], third, "c"));
  std::string merged;
  std::vector<TableConflict> conflicts;
  std::vector<std::string> problems;
  CHECK(MergeTablePatches(schema[0], dumps[0], {&first, &second, &third}, merged, conflicts, problems, error));
  CHECK(problems.empty() && conflicts.size() == 1 && conflicts[0].where == "row 0 a");
  CHECK(AddedRows(schema[0], merged) == 3 && merged.find(R"(<Row From="2" a="12" b="22" />)") != std::string::npos &&
        merged.find(R"(<Row From="0" a="5" b="20" />)") != std::string::npos &&
        merged.find(R"(<Row From="0" a="9" b="20" />)") != std::string::npos);
  CHECK(PatchSetsEverything(schema[0], second) == false);

  // Loaded: the stock rows over the image, the added rows in blocks in the
  // area (16-byte steps, schema order), references to added rows resolved.
  std::vector<std::string> texts = dumps;
  CHECK(ApplyTablePatch(schema[0], dumps[0], R"(<Table Name="Faces" Mode="patch">
  <Row Add="true" From="1" a="7" /><Row Add="true" b="9" /></Table>)", texts[0], error));
  CHECK(ApplyTablePatch(schema[1], dumps[1], R"(<Table Name="Tires" Mode="patch"><Row Add="true" rim="40" /></Table>)",
                        texts[1], error));
  CHECK(ApplyTablePatch(schema[3], dumps[3], R"(<Table Name="Words" Mode="patch"><String Index="2" Value="LONGNAME" /></Table>)",
                        texts[3], error));
  CHECK(ApplyTablePatch(schema[4], dumps[4], R"(<Table Name="List" Mode="patch"><Row Add="true" name="Words[2]" /><Row Index="0" name="Words[2]+1" /></Table>)",
                        texts[4], error));
  const ImageMap before = map;
  TableExtensionArea area{0x83000000, 0x100, {}};
  std::vector<TableLoad> loads = LoadTables(schema, "sbx", texts, map, &area);
  for (const TableLoad& load : loads) {
    CHECK(load.error.empty());
  }
  CHECK(loads[0].changed == 0 && loads[1].changed == 0 && loads[3].changed == 0 && loads[4].changed == 2);
  CHECK(area.blocks.size() == 4);
  if (area.blocks.size() == 4) {
    const TableExtension& faces = area.blocks[0];
    CHECK(faces.table == "Faces" && faces.address == 0x83000000 && faces.added == 2 && faces.bytes.size() == 16);
    // Row 3: row 1's bytes (0xA1 0xB1 between the fields) with a = 7; row 4: row 0's with b = 9.
    const std::vector<uint8_t> row3{0, 0, 0, 7, 0xA1, 0xB1, 0, 21}, row4{0, 0, 0, 10, 0xA0, 0xB0, 0, 9};
    CHECK(std::vector<uint8_t>(faces.bytes.begin(), faces.bytes.begin() + 8) == row3);
    CHECK(std::vector<uint8_t>(faces.bytes.begin() + 8, faces.bytes.end()) == row4);
    CHECK(area.blocks[1].table == "Tires" && area.blocks[1].address == 0x83000010 && area.blocks[1].bytes.size() == 4 &&
          area.blocks[1].bytes[3] == 40);
    CHECK(area.blocks[2].table == "Words" && area.blocks[2].address == 0x83000020 &&
          area.blocks[2].bytes == std::vector<uint8_t>({'L', 'O', 'N', 'G', 'N', 'A', 'M', 'E', 0, 0, 0, 0}));
    CHECK(area.blocks[3].table == "List" && area.blocks[3].address == 0x83000030 &&
          area.blocks[3].bytes == std::vector<uint8_t>({0x83, 0, 0, 0x20}));
  }
  std::vector<uint8_t> word(4);
  CHECK(ReadImageBytes(map, 0x82000050, word) && word == std::vector<uint8_t>({0x83, 0, 0, 0x21}));
  // Without an area a file with added rows is an error; with one too small, too.
  ImageMap other = before;
  loads = LoadTables(schema, "sbx", texts, other);
  CHECK(!loads[0].error.empty() && loads[5].error.empty());
  TableExtensionArea small{0x83000000, 8, {}};
  loads = LoadTables(schema, "sbx", texts, other, &small);
  CHECK(!loads[0].error.empty() && loads[1].error.empty());
  // No added rows: no blocks, the same bytes as without the area.
  other = before;
  loads = LoadTables(schema, "sbx", dumps, other, &area);
  CHECK(area.blocks.empty() && loads[0].error.empty() && loads[0].changed == 0);

  // Links: references to and names of added rows.
  TableLinks grown;
  for (const TableSchema& t : schema) {
    grown.Add(t, t.Address("sbx"), t.strings() ? std::vector<uint32_t>{0, 4} : std::vector<uint32_t>{});
  }
  grown.AddExtension(schema[0], 0x83000000, 2);
  grown.AddExtension(schema[3], 0x83000020, 12, {0});
  uint32_t address = 0;
  CHECK(grown.Resolve("Faces[4]+2", address) && address == 0x8300000A);
  CHECK(grown.Resolve("Faces[2]", address) && address == 0x82000020);
  CHECK(!grown.Resolve("Faces[5]", address));
  CHECK(grown.Resolve("Words[2]", address) && address == 0x83000020 && !grown.Resolve("Words[3]", address));
  CHECK(grown.Name(0x83000008) == "Faces[4]" && grown.Name(0x83000020) == "Words[2]" && grown.Name(0x82000018) == "Faces[1]");

  // The refs' arithmetic (game/table_rows.h): stock rows, added rows, past them.
  bool in_rows = true;
  const game::TableRows faces = game::PartRows(0x82000010, 3, 8, 0, 0x83000000, 2, 1, false, false);
  CHECK(game::RowAddress(faces, 2, in_rows) == 0x82000020 && in_rows);
  CHECK(game::RowAddress(faces, 3, in_rows) == 0x83000000 && in_rows);
  CHECK(game::RowAddress(faces, 4, in_rows) == 0x83000008 && in_rows);
  CHECK(game::RowAddress(faces, 5, in_rows) == 0x82000018 && !in_rows);  // the fallback, row 1
  CHECK(game::RowAddress(faces, 0xFFFFFFFFu, in_rows) == 0x82000018 && !in_rows);
  const game::TableRows cars = game::PartRows(0x82000030, 4, 4, 2, 0x83000010, 1, 1, false, false);
  const game::TableRows traffic = game::PartRows(0x82000030, 4, 4, 2, 0x83000010, 1, 1, false, true);
  CHECK(cars.count == 2 && cars.added == 1 && traffic.count == 2 && traffic.added == 0 && traffic.address == 0x82000038);
  CHECK(game::RowAddress(cars, 2, in_rows) == 0x83000010 && in_rows);   // the first part's added row
  CHECK(game::RowAddress(traffic, 1, in_rows) == 0x8200003C && in_rows);
  CHECK(game::RowAddress(traffic, 2, in_rows) == 0x82000038 && !in_rows);
  // Fallback="none": past the rows reads on as the original (up to as many rows again).
  const game::TableRows kits = game::PartRows(0x82000040, 2, 4, 0, 0, 0, 0, true, false);
  CHECK(game::RowAddress(kits, 3, in_rows) == 0x8200004C && !in_rows);
  CHECK(game::RowAddress(kits, 4, in_rows) == 0x82000040 && !in_rows);
  const game::TableRows kits_added = game::PartRows(0x82000040, 2, 4, 0, 0x83000040, 1, 0, true, false);
  CHECK(game::RowAddress(kits_added, 2, in_rows) == 0x83000040 && in_rows);
}

void TestModContents() {
  const fs::path root = TempFolder("mod_contents");
  const fs::path addon = root / "ADDON_DATA";
  const fs::path tables = root / "TABLES";
  WriteText(tables / "Cars.xml", kCarsDump);
  WriteText(tables / "Awards.xml", kAwardsDump);
  std::vector<TableSchema> schema;
  std::string error;
  CHECK(ParseTableSchema(kModSchema, schema, error));
  const mods::TableContext context{&schema, tables};

  // Two packages giving the same archive id, table field and redraw; one by a TOC.
  MakePackage(addon, "One", R"(Id="one")", R"(<Build Path="BUILD"/><Tables Path="TABLES"/>)");
  WriteText(addon / "One" / "BUILD" / "00000072.bin", "specs one");
  WriteText(addon / "One" / "BUILD" / "BUILD.xml", R"(<TOC><File Id="73" Path="cars/wheels.bin"/>
  <ByHash><Bitmap Hash="00000000000000AA" File="a.dds"/></ByHash></TOC>)");
  WriteText(addon / "One" / "BUILD" / "cars" / "wheels.bin", "wheels");
  WriteText(addon / "One" / "BUILD" / "a.dds", "DDS");
  WriteText(addon / "One" / "TABLES" / "Cars.xml", R"(<Table Name="Cars" Mode="patch"><Row Index="0" rim="16"/></Table>)");
  MakePackage(addon, "Two", R"(Id="two")", R"(<Build Path="build"/><Tables Path="tables"/>)");
  WriteText(addon / "Two" / "build" / "72.bin", "specs two");
  WriteText(addon / "Two" / "build" / "BUILD.xml", R"(<TOC><ByHash><Bitmap Hash="00000000000000aa" File="b.dds"/></ByHash></TOC>)");
  WriteText(addon / "Two" / "build" / "b.dds", "DDS");
  WriteText(addon / "Two" / "tables" / "Cars.xml", R"(<Table Name="Cars" Mode="patch"><Row Index="0" rim="18"/></Table>)");
  // A package whose table patch doesn't fit the schema doesn't load at all.
  MakePackage(addon, "Bad", R"(Id="bad")", R"(<Build Path="BUILD"/><Tables Path="TABLES"/>)");
  WriteText(addon / "Bad" / "BUILD" / "00000074.bin", "aero");
  WriteText(addon / "Bad" / "TABLES" / "Cars.xml", R"(<Table Name="Cars" Mode="patch"><Row Index="9" rim="16"/></Table>)");
  // A whole dump and the game's own file.
  MakePackage(addon, "Lazy", R"(Id="lazy")", R"(<Build Path="BUILD"/><Tables Path="TABLES"/>)");
  WriteText(addon / "Lazy" / "BUILD" / "00000075.bin", "the disc's own");
  WriteText(addon / "Lazy" / "TABLES" / "Cars.xml", kCarsDump);
  // A missing content folder.
  MakePackage(addon, "Gone", R"(Id="gone")", R"(<Build Path="NOPE"/>)");

  mods::ModSet set = mods::Resolve(mods::FindPackages(addon), {{"one"}, {"two"}, {"bad"}, {"lazy"}, {"gone"}}, context);
  CHECK((LoadOrder(set) == std::vector<std::string>{"one", "two"}));
  const mods::Package& one = *PackageOf(set, "one");
  CHECK(one.build.files.size() == 2 && one.build.by_toc == 1 && one.build_guest == "ADDON_DATA\\One\\BUILD");
  CHECK(one.table_patches.size() == 1 && one.table_patches[0].table == "Cars");
  CHECK(HasText(PackageOf(set, "bad")->errors, "Row Index=\"9\""));
  CHECK(HasText(PackageOf(set, "lazy")->errors, "a dumped table"));
  CHECK(HasText(PackageOf(set, "gone")->errors, "NOPE"));
  std::set<std::string> what;
  for (const mods::Conflict& c : set.conflicts) {
    CHECK(c.first == "one" && c.second == "two");
    what.insert(c.what);
  }
  CHECK(what.count("archive id 72") && what.count("table Cars row 0 rim") && what.count("redraw hash 00000000000000AA"));
  CHECK(what.size() == 3);
  CHECK(HasText(one.notes, "two wins") && HasText(PackageOf(set, "two")->notes, "this one wins"));

  // Without a schema a package with table patches can't load.
  set = mods::Resolve(mods::FindPackages(addon), {{"one"}}, {});
  CHECK(LoadOrder(set).empty() && HasText(PackageOf(set, "one")->errors, "TABLES.xml"));

  // The validator: a file the install has, a whole dump, a language's id.
  InstallManifest install;
  ContentHash own;
  own.Update(Bytes("the disc's own"));
  install.files.push_back({"DATA/BUILD/TXR/x.bin", 14, ToHex(own.Finish()), "sbx", ""});
  set = mods::Resolve(mods::FindPackages(addon), {{"lazy"}, {"one"}}, context);
  std::vector<std::string> lines = mods::CheckContents(*PackageOf(set, "lazy"), &install, {}, &schema);
  CHECK(HasText(lines, "00000075.bin: the same as a file the install has"));
  CHECK(HasText(lines, "a whole dumped table"));
  lines = mods::CheckContents(*PackageOf(set, "one"), &install, {72}, &schema);
  CHECK(lines.size() == 1 && HasText(lines, "id 72 is a language's"));

  // The language ids ADDON.xml's folders serve.
  WriteText(addon / "ADDON.xml", R"(<TOC><Language Code="EN" Path="LANGUAGE/EN"/><Font Script="DEFAULT" Path="LANGUAGE/FONTS/DEFAULT"/></TOC>)");
  WriteText(addon / "LANGUAGE" / "EN" / "00022637.bin", "text");
  WriteText(addon / "LANGUAGE" / "FONTS" / "DEFAULT" / "SDF" / "TYPEFACE" / "00022654.dat", "font");
  CHECK((mods::LanguageIds(addon) == std::vector<uint32_t>{22637, 22654}));
  CHECK(mods::GameplayArchiveId(72) && mods::GameplayArchiveId(96) && !mods::GameplayArchiveId(97) &&
        mods::GameplayArchiveId(23009) && !mods::GameplayArchiveId(22637));
}

void TestModNewContent() {
  const fs::path root = TempFolder("mod_new_content");
  const fs::path addon = root / "ADDON_DATA";
  MakePackage(addon, "One", R"(Id="one")", R"(<Asset Key="MYCAR.body" Path="cars/mycar/BODY.bin"/>
<Asset Key="MYCAR.spec" Path="CARS/MYCAR/spec.bin" Gameplay="true"/>
<Assets Path="NEW"/><Strings Path="STRINGS"/>)");
  WriteText(addon / "One" / "CARS" / "MYCAR" / "body.bin", "body one");
  WriteText(addon / "One" / "CARS" / "MYCAR" / "spec.bin", "spec");
  WriteText(addon / "One" / "NEW" / "zeta.bin", "zeta");
  WriteText(addon / "One" / "NEW" / "GAMEPLAY" / "route.bin", "route");
  WriteText(addon / "One" / "NEW" / ".hidden", "skipped");
  WriteText(addon / "One" / "NEW" / "bad name.bin", "not a key");
  WriteText(addon / "One" / "STRINGS" / "EN.xml", "<Strings>\n  <String Key=\"car.MYCAR.name\">My Car</String>\n"
            "  <String Key=\"car.MYCAR.help\">Line&#xFFD6;x &amp; y\r\nb</String>\n</Strings>\n");
  WriteText(addon / "One" / "STRINGS" / "jp.xml", "<Strings><String Key=\"car.MYCAR.name\">\xE3\x83\x9E\xE3\x82\xA4</String>"
            "<String Key=\"only.jp\">JP only</String></Strings>");
  WriteText(addon / "One" / "STRINGS" / "notes.txt", "ignored");
  // Sorts before "one" by Id but loads after it: takes over a file and a text.
  MakePackage(addon, "Two", R"(Id="a_two")", R"(<Asset Key="MYCAR.body" Path="body.bin"/>
<Asset Key="TWO.file" Path="two.bin"/><Strings Path="STRINGS"/>)");
  WriteText(addon / "Two" / "body.bin", "body two");
  WriteText(addon / "Two" / "two.bin", "two");
  WriteText(addon / "Two" / "STRINGS" / "EN.xml", R"(<Strings><String Key="car.MYCAR.name">Their Car</String>
<String Key="two.title">Two</String></Strings>)");
  // Bad keys, a missing file, text that isn't UTF-8, a key given twice.
  MakePackage(addon, "Bad", R"(Id="bad")", R"(<Asset Key="bad key" Path="x.bin"/><Asset Key="gone" Path="gone.bin"/>
<Strings Path="STRINGS"/>)");
  WriteText(addon / "Bad" / "x.bin", "x");
  WriteText(addon / "Bad" / "STRINGS" / "EN.xml", "<String Key=\"a\">\xFF</String><String Key=\"b\">1</String>"
            "<String Key=\"b\">2</String><String Key=\"c\">&bogus;</String>");

  mods::ModSet set = mods::Resolve(mods::FindPackages(addon), {{"one"}, {"a_two"}, {"bad"}}, {});
  CHECK((LoadOrder(set) == std::vector<std::string>{"one", "a_two"}));
  const mods::Package& one = *PackageOf(set, "one");
  CHECK(one.new_files.size() == 4 && one.errors.empty());
  CHECK(HasText(one.notes, "bad name.bin") && HasText(one.notes, "notes.txt"));
  const mods::Package& bad = *PackageOf(set, "bad");
  CHECK(HasText(bad.errors, "the Key isn't a key") && HasText(bad.errors, "no such file"));
  CHECK(HasText(bad.errors, "a: the text isn't UTF-8") && HasText(bad.errors, "b is given twice") &&
        HasText(bad.errors, "c: the text"));
  std::vector<std::string> errors;
  mods::Manifest m;
  CHECK(!mods::ParseManifest(R"(<Mod Id="x"><Asset Key="k"/></Mod>)", m, errors) && HasText(errors, "without a Path"));

  // Ids: by the first package giving a key (its Id), then the key.
  const mods::NewContent content = mods::AssignNewContent(set);
  CHECK(content.files.size() == 5 && content.errors.empty());
  CHECK(content.FileId("TWO.file") == 24368u && content.FileId("GAMEPLAY/route.bin") == 24369u &&
        content.FileId("MYCAR.body") == 24370u && content.FileId("MYCAR.spec") == 24371u &&
        content.FileId("zeta.bin") == 24372u && !content.FileId("nothing"));
  for (const mods::AssignedFile& f : content.files) {
    if (f.file.key == "MYCAR.body") {
      CHECK(set.packages[f.package].manifest.id == "a_two" && f.file.guest_path == "ADDON_DATA\\Two\\body.bin" &&
            f.file.size == 8 && !f.file.gameplay);
    }
    if (f.file.key == "MYCAR.spec" || f.file.key == "GAMEPLAY/route.bin") {
      CHECK(f.file.gameplay);
    }
    if (f.file.key == "zeta.bin") {
      CHECK(f.file.guest_path == "ADDON_DATA\\One\\NEW\\zeta.bin" && !f.file.gameplay);
    }
  }
  CHECK(content.StringId("two.title") == 8192u && content.StringId("car.MYCAR.help") == 8193u &&
        content.StringId("car.MYCAR.name") == 8194u && content.StringId("only.jp") == 8195u);
  // The same packages give the same ids.
  const mods::NewContent again = mods::AssignNewContent(mods::Resolve(mods::FindPackages(addon), {{"one"}, {"a_two"}}, {}));
  CHECK(again.files.size() == content.files.size() && again.strings.size() == content.strings.size());
  for (size_t i = 0; i < again.files.size() && i < content.files.size(); ++i) {
    CHECK(again.files[i].file.key == content.files[i].file.key && again.files[i].id == content.files[i].id);
  }

  // Lookups: the language, else English, else the key.
  auto text = [&](const std::string& key, const std::string& language) {
    for (const mods::AssignedString& s : content.strings) {
      if (s.key == key) {
        return mods::StringText(s, language);
      }
    }
    return std::u16string();
  };
  CHECK(text("car.MYCAR.name", "JP") == u"マイ" && text("car.MYCAR.name", "jp") == u"マイ");
  CHECK(text("car.MYCAR.name", "EN") == u"Their Car" && text("car.MYCAR.name", "FR") == u"Their Car");
  CHECK(text("car.MYCAR.help", "JP") == u"Lineￖx & y\nb");
  CHECK(text("only.jp", "FR") == u"only.jp" && text("only.jp", "JP") == u"JP only");

  // Conflicts: a later package's key wins.
  std::set<std::string> what;
  for (const mods::Conflict& c : set.conflicts) {
    CHECK(c.first == "one" && c.second == "a_two");
    what.insert(c.what);
  }
  CHECK((what == std::set<std::string>{"new file MYCAR.body", "text car.MYCAR.name (EN)"}));

  // The report and the validator's lines.
  CHECK(HasText(mods::Report(set), "4 new files, 3 new strings"));
  const std::vector<std::string> lines = mods::NewContentLines(set, content, size_t(&one - set.packages.data()));
  CHECK(HasText(lines, "new file MYCAR.body: id 24370, CARS/MYCAR/body.bin (8 bytes); a later package's is served"));
  CHECK(HasText(lines, "new file MYCAR.spec: id 24371, CARS/MYCAR/spec.bin (4 bytes), gameplay"));
  CHECK(HasText(lines, "text car.MYCAR.name: id 8194 (EN, JP)"));
  InstallManifest install;
  ContentHash own;
  own.Update(Bytes("zeta"));
  install.files.push_back({"DATA/x.bin", 4, ToHex(own.Finish()), "sbx", ""});
  CHECK(HasText(mods::CheckContents(one, &install, {}, nullptr), "NEW/zeta.bin: the same as a file the install has"));
}

}  // namespace


// --- Addon cars -----------------------------------------------------------------

void TestCarIds() {
  using namespace launcher::cars;
  CHECK(RangeOf(-1) == IdRange::kNone && RangeOf(0) == IdRange::kStock && RangeOf(71) == IdRange::kStock);
  CHECK(RangeOf(72) == IdRange::kNoCarYet && RangeOf(73) == IdRange::kGuard && RangeOf(1023) == IdRange::kGuard);
  CHECK(RangeOf(1024) == IdRange::kAddon && RangeOf(32767) == IdRange::kAddon && RangeOf(32768) == IdRange::kInvalid);
  CHECK(Fnv1a32("") == 2166136261u && Fnv1a32("a") == 0xE40C292Cu);
  // Deterministic, whatever order the keys come in; every id in the addon range.
  const std::map<std::string, int32_t> a = AssignIds({"ECLI_GSX", "Z33_NISMO", "AE86_TRUENO"});
  const std::map<std::string, int32_t> b = AssignIds({"AE86_TRUENO", "ECLI_GSX", "Z33_NISMO", "ECLI_GSX"});
  CHECK(a == b && a.size() == 3);
  for (const auto& [key, id] : a) {
    CHECK(id == kFirstAddonId + int32_t(Fnv1a32(key) % uint32_t(kAddonIdCount)));
  }
  // Two keys on one slot: the later key (sorted) probes to the next free id.
  std::map<uint32_t, std::string> seen;
  std::string first, second;
  for (int i = 0; first.empty() && i < 100000; ++i) {
    const std::string key = "K" + std::to_string(i);
    const uint32_t slot = Fnv1a32(key) % uint32_t(kAddonIdCount);
    if (const auto it = seen.find(slot); it != seen.end()) {
      first = std::min(it->second, key);
      second = std::max(it->second, key);
    }
    seen.emplace(slot, key);
  }
  CHECK(!first.empty());
  const std::map<std::string, int32_t> clash = AssignIds({second, first});
  const int32_t home = kFirstAddonId + int32_t(Fnv1a32(first) % uint32_t(kAddonIdCount));
  CHECK(clash.at(first) == home);
  CHECK(clash.at(second) == (home == kLastAddonId ? kFirstAddonId : home + 1));
  // Labels.
  CHECK(StockCarByLabel("ECLI") == 3 && StockCarByLabel("WON06") == 71 && StockCarByLabel("7") == 7 &&
        StockCarByLabel("72") == kNoCar && StockCarByLabel("ecli") == kNoCar && StockCarLabel(20) == "T86");
  CHECK(ValidKey("ECLI_GSX-2.0") && !ValidKey("") && !ValidKey("a b") && !ValidKey(std::string(33, 'A')));
  // The leaderboards' rule.
  CHECK(RankedRun(7, false, true) == Ranked::kYes);
  CHECK(RankedRun(7, true, false) == Ranked::kGameplayMods);
  CHECK(RankedRun(3, false, true) == Ranked::kCutCarOff && RankedRun(3, true, true) == Ranked::kYes);
  CHECK(RankedRun(20, false, true) == Ranked::kCutCarOff && RankedRun(9, true, true) == Ranked::kYes);
  CHECK(RankedRun(1500, true, true) == Ranked::kAddonCar && RankedRun(500, true, true) == Ranked::kNotACar);
  CHECK(RankedRun(-1, true, true) == Ranked::kNotACar && !RankedReason(Ranked::kAddonCar).empty());
}

std::string Hex8(uint32_t v) {
  char text[12];
  std::snprintf(text, sizeof(text), "%08X", v);
  return text;
}

void TestCarPackages() {
  using namespace launcher::cars;
  // The spec patch: named fields, arrays, groups and raw bytes, big-endian.
  SpecEdit edit;
  std::string error;
  CHECK(SpecField("mass", "1250", edit, error) && edit.offset == 532 && edit.bytes == (std::vector<uint8_t>{0x44, 0x9C, 0x40, 0}));
  CHECK(SpecField("gear_ratios[2]", "1.5", edit, error) && edit.offset == 384 + 8);
  CHECK(SpecField("stages[3].max_rpm", "8000", edit, error) && edit.offset == 980 + 3 * 204 + 12);
  CHECK(SpecField("rear_tires[20].grip_forward", "1", edit, error) && edit.offset == 6176 + 20 * 92 + 64);
  CHECK(SpecField("value", "0x10", edit, error) && edit.bytes == (std::vector<uint8_t>{0, 0, 0, 0x10}));
  CHECK(SpecField("turbo", "1", edit, error) && edit.offset == 709 && edit.bytes.size() == 1);
  CHECK(!SpecField("mass2", "1", edit, error) && !SpecField("gear_ratios[9]", "1", edit, error) &&
        !SpecField("mass", "heavy", edit, error) && !SpecField("turbo", "256", edit, error) &&
        !SpecField("stages[16].max_rpm", "1", edit, error) && !SpecField("gear_ratios", "1", edit, error));
  CHECK(SpecFieldNames().size() > 80);

  const fs::path folder = TempFolder("cars");
  const fs::path addon_data = folder / "ADDON_DATA";
  MakePackage(addon_data, "gsx", R"(Id="gsx")", R"(  <Car Key="ECLI_GSX" Base="ECLI" Path="CARS/GSX/CAR.xml"/>
)");
  WriteText(addon_data / "gsx" / "CARS" / "GSX" / "CAR.xml", R"(<Car Unlocked="false">
  <Spec>
    <Field Name="mass" Value="1290"/>
    <Field Name="stages[0].max_rpm" Value="7800"/>
    <Bytes Offset="0x10">3F800000</Bytes>
  </Spec>
  <Aero Car="Z33"/>
  <Picture Frame="12"/>
  <Row Table="TachFaces" From="7"/>
  <Row Table="AreaLayouts" Index="3"/>
</Car>
)");
  MakePackage(addon_data, "dup", R"(Id="dup")", R"(<Car Key="ECLI_GSX" Base="Z33" Path="CAR.xml"/>)");
  WriteText(addon_data / "dup" / "CAR.xml", "<Car/>");
  MakePackage(addon_data, "bad", R"(Id="bad")", R"(<Car Key="X" Base="BUS" Path="CAR.xml"/><Car Key="RX7" Base="RX7" Path="CAR.xml"/>
<Car Key="Y" Base="RX8" Path="CAR.xml"/>)");
  WriteText(addon_data / "bad" / "CAR.xml", R"(<Car><Spec><Field Name="nope" Value="1"/></Spec><Row Table="CarTires" Index="1"/></Car>)");
  std::vector<launcher::mods::Package> found = launcher::mods::FindPackages(addon_data);
  CHECK(found.size() == 3);
  const launcher::mods::ModSet set = launcher::mods::Resolve(
      std::move(found), {{"gsx", true}, {"dup", true}, {"bad", true}}, {});
  const launcher::mods::Package* gsx = nullptr;
  const launcher::mods::Package* dup = nullptr;
  const launcher::mods::Package* bad = nullptr;
  for (const launcher::mods::Package& p : set.packages) {
    (p.manifest.id == "gsx" ? gsx : p.manifest.id == "dup" ? dup : bad) = &p;
  }
  CHECK(gsx && gsx->active && gsx->cars.size() == 1);
  CHECK(dup && !dup->active && !dup->errors.empty());  // the same key as gsx, later in the list
  CHECK(bad && !bad->active && bad->errors.size() >= 4);  // traffic base, a stock label as key, a bad field, a bad row
  if (gsx && gsx->cars.size() == 1) {
    const CarDef& car = gsx->cars[0];
    CHECK(car.key == "ECLI_GSX" && car.base_id == 3 && car.package == "gsx" && !car.unlocked && car.aero_id == 7 &&
          car.picture_frame == 12 && car.spec.size() == 3 && car.rows.size() == 2 && car.content_hash != 0);
    // Over a base record: only the patched bytes change.
    std::vector<uint8_t> spec(kSpecBytes, 0xAB);
    ApplySpecEdits(spec, car.spec);
    CHECK(spec[532] == 0x44 && spec[0x10] == 0x3F && spec[0x13] == 0 && spec[0] == 0xAB && spec[531] == 0xAB);

    // Its rows: one patch per table, each car's rows appended from its base's.
    std::string schema_text = "<Tables Schema=\"1\">\n";
    uint32_t address = 0x82000000;
    for (const CarTable& t : CarTables()) {
      const uint32_t count = std::string(t.name) == "CarTires" ? 6 : 24 * t.per;
      schema_text += std::string("<Table Name=\"") + t.name + "\" Count=\"" + std::to_string(count) +
                     "\" Stride=\"4\" Grow=\"extend\"" + (std::string(t.name) == "CarTires" ? " Split=\"5\"" : "") +
                     "><Build Id=\"sbx\" Address=\"" + Hex8(address) + "\"/><Field Name=\"v\" Offset=\"0\" Type=\"s32\"/></Table>\n";
      address += 0x1000;
    }
    schema_text += "</Tables>";
    std::vector<TableSchema> schema;
    CHECK(ParseTableSchema(schema_text, schema, error));
    CarDef other;
    other.key = "Z33_NISMO";
    const std::vector<CarRowsSource> sources = {{&car, 3, 19}, {&other, 7, 10}};
    std::vector<std::string> errors;
    const std::vector<TablePatch> patches = CarTablePatches(schema, sources, errors);
    CHECK(errors.empty() && patches.size() == CarTables().size());
    for (const TablePatch& patch : patches) {
      const TableSchema* t = nullptr;
      for (const TableSchema& s : schema) {
        if (s.name == patch.table) t = &s;
      }
      std::string dump = "<Table Name=\"" + t->name + "\" Build=\"sbx\" Address=\"" + Hex8(t->Address("sbx")) +
                         "\" Count=\"" + std::to_string(t->count) + "\">\n";
      for (uint32_t r = 0; r < t->count; ++r) dump += "  <Row v=\"" + std::to_string(r) + "\" />\n";
      dump += "</Table>\n";
      std::string out;
      CHECK(ApplyTablePatch(*t, dump, patch.text, out, error));
      CHECK(AddedRows(*t, out) == 2 * FindCarTable(t->name)->per);
      if (t->name == "TachFaces") {
        // The car's own From, then the second car's base's row.
        CHECK(out.find(R"(<Row From="7" v="7" />)") != std::string::npos);
      }
      if (t->name == "CarTires") {
        // Block 19 and 10 are past the 5 rows of the first part: the fallback row.
        CHECK(patch.text.find("From=") == std::string::npos);
      }
      if (t->name == "PageLayouts") {
        CHECK(patch.text.find(R"(From="6")") != std::string::npos && patch.text.find(R"(From="15")") != std::string::npos);
      }
    }
  }
  fs::remove_all(folder);

  // The sample package (tests/addon_cars) against the shipped schema: its cars read, and
  // their rows patch every table a car has rows in.
  const fs::path schema_file = fs::path(SBX_TEST_SCHEMA);
  std::vector<TableSchema> real;
  if (ReadTableSchema(schema_file, real, error)) {
    std::vector<launcher::mods::Package> sample = launcher::mods::FindPackages(schema_file.parent_path().parent_path() / "tests" / "addon_cars");
    CHECK(sample.size() == 1 && sample[0].errors.empty() && sample[0].cars.size() == 2);
    CHECK(sample.size() == 1 && sample[0].new_strings.size() == 7);
    CHECK(sample.size() == 1 && sample[0].cars.size() == 2 && sample[0].cars[1].name_keys[0] == "sample.gsx.maker" &&
          sample[0].cars[1].name_keys[3].empty() && sample[0].cars[0].name_keys[1].empty());
    if (sample.size() == 1 && sample[0].cars.size() == 2) {
      const std::vector<CarRowsSource> sources = {{&sample[0].cars[0], sample[0].cars[0].base_id, 10},
                                                  {&sample[0].cars[1], sample[0].cars[1].base_id, 19}};
      std::vector<std::string> errors;
      CHECK(CarTablePatches(real, sources, errors).size() == CarTables().size() && errors.empty());
      for (const std::string& e : errors) std::fprintf(stderr, "%s\n", e.c_str());
    }
  }
}

// A save with a garage of three cars (the second an addon), the selected the
// third, and an addon id in the last results and the course records.
std::vector<uint8_t> MakeAddonSave() {
  namespace cs = launcher::car_saves;
  std::vector<uint8_t> save(cs::kSaveBytes, 0);
  auto be16 = [&](uint32_t at, int16_t v) {
    save[at] = uint8_t(uint16_t(v) >> 8);
    save[at + 1] = uint8_t(v);
  };
  // Nodes 0-2 hold slots 0-2 in order; 3-49 free.
  for (uint32_t n = 0; n < 50; ++n) {
    be16(cs::kGarageList + 4 * n, int16_t(n + 1 < 50 ? n + 1 : -1));
    be16(cs::kGarageList + 4 * n + 2, int16_t(n));
  }
  be16(cs::kGarageList + 4 * 2, -1);
  be16(cs::kGarageFreeHead, 3);
  be16(cs::kGarageHead, 0);
  be16(cs::kGarageCount, 3);
  const int32_t ids[3] = {7, 1500, 3};
  for (uint32_t slot = 0; slot < 3; ++slot) {
    const uint32_t car = cs::kGarageCars + cs::kSavedCarBytes * slot;
    for (uint32_t i = 0; i < cs::kSavedCarBytes; ++i) save[car + i] = uint8_t(slot + 1);
    // Stock levels (0) and owned bits within the stock map, as a real garage car has.
    std::fill(save.begin() + car + cs::kSavedCarSetup, save.begin() + car + cs::kSavedCarSetup + 236, uint8_t(0));
    std::fill(save.begin() + car + cs::kSavedCarOwned, save.begin() + car + cs::kSavedCarOwned + 60, uint8_t(0));
    Be32(save, car + cs::kSavedCarId, uint32_t(ids[slot]));
  }
  Be32(save, cs::kGarageSelected, 2);
  Be32(save, cs::kResultCarIds + cs::kResultBytes * 1, 1500);
  Be32(save, cs::kResultCarIds + cs::kResultBytes * 2, 7);
  Be32(save, cs::kRecordCarIds + cs::kRecordBytes * 3 + cs::kRecordEntryBytes * 4, 1500);
  return save;
}

void TestCarSidecar() {
  namespace cs = launcher::car_saves;
  bool installed = true;
  cs::Resolver resolver;
  resolver.addon_of = [](int32_t id, std::string& key, uint64_t& hash, int32_t& base) {
    if (id != 1500) return false;
    key = "ECLI_GSX";
    hash = 42;
    base = 3;
    return true;
  };
  resolver.id_of = [&](const std::string& key) { return installed && key == "ECLI_GSX" ? 1500 : -1; };
  auto be32 = [](const std::vector<uint8_t>& b, uint32_t at) {
    return uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 | b[at + 3];
  };

  const std::vector<uint8_t> live = MakeAddonSave();
  std::vector<uint8_t> stock;
  cs::Sidecar sidecar;
  cs::SplitSave(live, resolver, {}, stock, sidecar);
  // The stock file: the stand-in (car 0) in the addon car's slot, no addon id anywhere, the
  // list and the selection as they were.
  CHECK(sidecar.cars.size() == 1 && sidecar.cars[0].place == 1 && !sidecar.cars[0].selected &&
        sidecar.cars[0].key == "ECLI_GSX" && sidecar.cars[0].record.size() == cs::kSavedCarBytes &&
        sidecar.cars[0].stand_in && sidecar.cars[0].stand_in_slot == 1);
  CHECK(sidecar.results.size() == 1 && sidecar.results[0].index == 1 && sidecar.records.size() == 1 &&
        sidecar.records[0].index == 34);
  CHECK(be32(stock, cs::kGarageCount) >> 16 == 3 && be32(stock, cs::kGarageSelected) == 2);
  CHECK(be32(stock, cs::kGarageCars + cs::kSavedCarBytes + cs::kSavedCarId) == uint32_t(cs::kStandInCar));
  CHECK(cs::CheckStockSave(stock).empty() && !cs::CheckStockSave(live).empty());
  CHECK(be32(stock, cs::kResultCarIds + cs::kResultBytes) == 3 && be32(stock, cs::kResultCarIds + cs::kResultBytes * 2) == 7);
  CHECK(be32(stock, cs::kRecordCarIds + cs::kRecordBytes * 3 + cs::kRecordEntryBytes * 4) == 3);
  for (uint32_t at = 0; at + 4 <= stock.size(); at += 4) {
    if (be32(stock, at) == 1500) {
      CHECK(!"an addon id left in the stock file");
      break;
    }
  }
  CHECK(sidecar.stock_hash == cs::StockHash(stock));

  // Written and read back, then merged: the live save again, byte for byte.
  sidecar.unlocks.push_back({"ECLI_GSX", true});
  cs::Sidecar read;
  std::string error;
  CHECK(cs::ReadSidecar(cs::WriteSidecar(sidecar), read, error));
  CHECK(read.cars.size() == 1 && read.cars[0].record == sidecar.cars[0].record && read.unlocks.size() == 1 &&
        read.stock_hash == sidecar.stock_hash);
  std::vector<uint8_t> merged = stock;
  cs::Sidecar parked;
  cs::MergeReport report;
  cs::MergeSave(merged, read, resolver, parked, report);
  CHECK(report.cars == 1 && report.results == 1 && report.records == 1 && !report.stock_changed && parked.cars.empty());
  CHECK(merged == live);

  // The addon missing: the stock file as it is (the stand-in shows), the car parked and
  // listed for the notice, and written again as it was.
  installed = false;
  merged = stock;
  cs::MergeSave(merged, read, resolver, parked, report);
  CHECK(merged == stock && report.parked == 1 && parked.cars.size() == 1 && report.parked_parts.size() == 1 &&
        report.parked_parts[0].kind == "car" && report.parked_parts[0].part == "ECLI_GSX");
  std::vector<uint8_t> again;
  cs::Sidecar next;
  cs::SplitSave(merged, resolver, parked, again, next);
  CHECK(again == stock && next.cars.size() == 1 && next.cars[0].record == sidecar.cars[0].record);
  installed = true;

  // A stock file changed since (the other game saved it): the car comes back, the results stay the base car's.
  merged = stock;
  merged[100] ^= 1;
  cs::MergeSave(merged, read, resolver, parked, report);
  CHECK(report.cars == 1 && report.stock_changed && report.results == 0 &&
        be32(merged, cs::kResultCarIds + cs::kResultBytes) == 3);

  // Damaged files are refused.
  std::vector<uint8_t> cut = cs::WriteSidecar(sidecar);
  cut.resize(cut.size() - 3);
  CHECK(!cs::ReadSidecar(cut, read, error) && !error.empty());
  CHECK(!cs::ReadSidecar(Bytes("nothing"), read, error));

  // Replay keys.
  std::vector<cs::ReplayKey> keys;
  CHECK(cs::ReadReplayKeys(cs::WriteReplayKeys({{1, "ECLI_GSX", 42}, {3, "Z33_NISMO", 7}}), keys, error));
  CHECK(keys.size() == 2 && keys[1].racer == 3 && keys[1].key == "Z33_NISMO" && keys[1].hash == 7);

  // A replay: the racer's and the header's addon car as the base car, put back by key and hash.
  resolver.hash_of = [](const std::string&) { return uint64_t(42); };
  std::vector<uint8_t> replay(cs::kReplayBytes, 0);
  Be32(replay, cs::kReplayHeaderCars + 4, 1500);
  Be32(replay, cs::kReplayRacerCars + cs::kReplayRacerBytes * 5, 1500);
  Be32(replay, cs::kReplayRacerCars + cs::kReplayRacerBytes * 6, 7);
  std::vector<uint8_t> stock_replay;
  cs::SplitReplay(replay, resolver, stock_replay, keys);
  CHECK(keys.size() == 2 && keys[0].racer == cs::kReplayHeaderKey + 1 && keys[1].racer == 5);
  CHECK(be32(stock_replay, cs::kReplayHeaderCars + 4) == 3 && be32(stock_replay, cs::kReplayRacerCars + cs::kReplayRacerBytes * 5) == 3);
  std::string missing;
  std::vector<uint8_t> back = stock_replay;
  CHECK(cs::MergeReplay(back, keys, resolver, missing) && back == replay);
  keys[1].hash = 43;  // another version of the car: refused, untouched
  back = stock_replay;
  CHECK(!cs::MergeReplay(back, keys, resolver, missing) && missing == "ECLI_GSX" && back == stock_replay);
  installed = false;
  keys[1].hash = 42;
  CHECK(!cs::MergeReplay(back, keys, resolver, missing));
  installed = true;
}

void TestPartAddons() {
  namespace lp = launcher::parts;
  std::vector<std::string> errors;
  // MOD.xml's lines.
  std::vector<lp::PartsLine> lines;
  CHECK(lp::ParsePartsLines("<Mod Id=\"m\"><Parts Car=\"Z33\" Path=\"CARS/Z33/PARTS.xml\"/></Mod>", lines, errors));
  CHECK(lines.size() == 1 && lines[0].car == "Z33" && errors.empty());

  const std::string file = R"(<Parts>
  <Part Key="RS_BRAKES" Kind="brakes" Gameplay="true" From="6" Price="0.5" Value="0.4">
    <Effect strength="1.8" heat="+20" mass="x0.9"/>
  </Part>
  <Part Key="STAGE_X" Kind="engine" Gameplay="true" From="9" Price="flat:90000">
    <Effect stage_factor="1.5"/>
    <Stage rev_limit="8400" turbo="1"/>
    <Point Rpm="5600" Power="+30"/>
  </Part>
  <Part Key="VOLTEX_FB" Kind="front_bumper" Gameplay="true" From="2">
    <Aero drag="x0.98" front_lift="-0.2"/>
    <Model Set="A" Path="MODELS/fb_a.bin"/>
  </Part>
  <Part Key="LIP" Kind="front_bumper" Gameplay="false"/>
  <Part Key="WIDE" Kind="body_kit" Gameplay="true" From="1" Doors="2"/>
  <Stock Kind="brakes" Level="3"><Effect strength="1.3"/></Stock>
  <Stock Kind="front_bumper" Level="4" Hidden="true"/>
</Parts>)";
  std::vector<lp::PartDef> parts;
  std::vector<lp::StockEdit> stock;
  CHECK(lp::ParsePartsFile(file, "Z33", parts, stock, errors));
  CHECK(errors.empty() && parts.size() == 5 && stock.size() == 2);
  CHECK(parts[0].kind == lp::Kind::kBrakes && parts[0].from == 6 && parts[0].effects.size() == 3 && parts[0].price.set &&
        !parts[0].price.flat && parts[0].hash != 0);
  CHECK(parts[1].price.flat && parts[1].price.value == 90000 && parts[1].stage.size() == 2 && parts[1].points.size() == 1);
  CHECK(parts[2].aero.size() == 2 && parts[2].models.size() == 1 && parts[2].models[0].set == 'A');
  CHECK(!parts[3].gameplay && parts[3].hash == 0 && parts[3].from == 0);
  CHECK(parts[4].doors == 2 && parts[4].from == 1);
  CHECK(stock[0].gameplay() && stock[1].hidden && !stock[1].gameplay());

  // Problems: no Gameplay, a cosmetic part with physics, a From the shop lacks, a kit from no kit,
  // a field the kind hasn't, a model place a kind hasn't.
  const std::string bad = R"(<Parts>
  <Part Key="A" Kind="brakes"/>
  <Part Key="B" Kind="brakes" Gameplay="false"><Effect strength="2"/></Part>
  <Part Key="C" Kind="intake" Gameplay="true" From="7"/>
  <Part Key="D" Kind="body_kit" Gameplay="true"/>
  <Part Key="E" Kind="brakes" Gameplay="true"><Effect grip="2"/></Part>
  <Part Key="F" Kind="mirrors" Gameplay="false"><Model Set="A" Path="m.bin"/></Part>
  <Part Key="G" Kind="wings" Gameplay="true"/>
</Parts>)";
  errors.clear();
  std::vector<lp::PartDef> bad_parts;
  CHECK(!lp::ParsePartsFile(bad, "Z33", bad_parts, stock, errors));
  CHECK(errors.size() == 7);

  // Levels: past each kind's stock room, by package then key.
  std::vector<lp::PartDef> all = parts;
  lp::PartDef other = parts[2];
  other.key = "AAA";
  other.package = "b_pack";
  all.push_back(other);
  for (lp::PartDef& p : all) {
    if (p.package.empty()) p.package = "a_pack";
  }
  lp::AssignLevels(all);
  auto level_of = [&](const std::string& key) {
    for (const lp::PartDef& p : all) {
      if (p.key == key) return p.level;
    }
    return -1;
  };
  CHECK(level_of("RS_BRAKES") == 7 && level_of("STAGE_X") == 16 && level_of("LIP") == 11 && level_of("VOLTEX_FB") == 12 &&
        level_of("AAA") == 13 && level_of("WIDE") == 3);

  // The stock rows are the native code's tables; changes set, add, multiply.
  lp::EffectRow brakes = lp::StockEffect(lp::Kind::kBrakes, 6, true);
  CHECK(brakes[0] == launcher::parts::stock::kBrakeHeat[6] && brakes[1] == launcher::parts::stock::kBrakeStrength[6]);
  lp::ApplyEffects(lp::Kind::kBrakes, brakes, parts[0].effects);
  CHECK(brakes[1] == 1.8f && brakes[0] == 260.0f && std::fabs(brakes[2] - 0.9f) < 1e-6f);
  CHECK(lp::StockEffect(lp::Kind::kEngine, 9, false)[0] == 1.4f && lp::StockEffect(lp::Kind::kEngine, 9, true)[0] == 1.25f);
  CHECK(std::fabs(lp::StockEffect(lp::Kind::kExhaust, 3, true)[2] - 1.15f) < 1e-6f);

  // A data point: +30 PS at 5,600 rpm on a flat curve, its neighbors by distance.
  float curve[lp::kCurvePoints];
  for (float& v : curve) v = 0.5f;
  curve[10] = 1.0f;
  float torque = 300.0f;
  lp::ApplyCurvePoints(curve, torque, parts[1].points);
  const float added = 30.0f / (lp::kPsPerKgfmRpm * 5600.0f) / lp::kKgfmPerNewtonMeter / 300.0f;
  CHECK(std::fabs(curve[13] - (0.5f + added)) < 1e-5f && std::fabs(curve[12] - (0.5f + added * 0.5f)) < 1e-5f &&
        curve[11] == 0.5f && torque == 300.0f && curve[10] == 1.0f);
  // Past the peak: the curve is scaled back to a peak of exactly 1.0 and the torque grows.
  lp::ApplyCurvePoints(curve, torque, {{4400.0f, 150.0f, 800.0f}});
  float most = 0;
  for (float v : curve) most = std::max(most, v);
  CHECK(most == 1.0f && torque > 300.0f);

  // The stage record's fields, big-endian.
  std::array<uint8_t, 204> stage{};
  lp::ApplyStage(stage, parts[1].stage);
  CHECK(stage[20] == 0x46 && stage[21] == 0x03 && stage[175] == 1);  // 8400.0f, turbo 1

  lp::AeroRecord aero;
  aero.scales[0] = 1.0f;
  lp::ApplyAero(aero, parts[2].aero);
  CHECK(aero.scales[0] == 0.98f && aero.values[2] == -0.2f);

  // Hashes: the gameplay content only; stock changes for the fingerprint.
  lp::PartDef changed = parts[0];
  std::vector<lp::PartDef> again;
  std::vector<lp::StockEdit> again_stock;
  errors.clear();
  std::string file2 = file;
  file2.replace(file2.find("1.8"), 3, "1.9");
  CHECK(lp::ParsePartsFile(file2, "Z33", again, again_stock, errors) && again[0].hash != parts[0].hash &&
        again[1].hash == parts[1].hash);
  CHECK(lp::StockEditsHash({}) == 0 && lp::StockEditsHash(stock) != 0 && lp::StockEditsHash({stock[1]}) == 0);

  // The shared effect tables (engine tables): the stock rows are the native code's, rows level x 2 +
  // engine; the shipped schema has them with the kind's fields and a point.
  std::vector<TableSchema> shipped;
  std::string error;
  CHECK(ReadTableSchema(SBX_TEST_SCHEMA, shipped, error));
  for (size_t k = 0; k < lp::kKinds; ++k) {
    const lp::Kind kind = lp::Kind(k);
    if (!lp::HasEffects(kind)) {
      CHECK(lp::EffectTable(kind) == nullptr);
      continue;
    }
    const TableSchema* table = nullptr;
    for (const TableSchema& t : shipped) {
      table = t.name == lp::EffectTable(kind) ? &t : table;
    }
    CHECK(table && table->engine && table->gameplay && table->count == uint32_t(lp::Info(kind).menu) * 2 &&
          table->stride == (lp::EffectFieldCount(kind) + 3) * 4);
    std::vector<uint8_t> bytes;
    if (table && EngineTableBytes(*table, bytes, error)) {
      const lp::EffectRow stock = lp::StockEffect(kind, lp::Info(kind).menu - 1, true);
      const uint32_t at = (uint32_t(lp::Info(kind).menu - 1) * 2 + 1) * table->stride;
      for (uint32_t f = 0; f < lp::EffectFieldCount(kind); ++f) {
        const uint32_t raw = uint32_t(bytes[at + 4 * f]) << 24 | uint32_t(bytes[at + 4 * f + 1]) << 16 |
                             uint32_t(bytes[at + 4 * f + 2]) << 8 | bytes[at + 4 * f + 3];
        CHECK(std::bit_cast<float>(raw) == stock[f]);
      }
    } else {
      CHECK(!"no stock bytes for a part effect table");
    }
  }
  const lp::CurvePoint point = lp::PowerPoint(5600.0f, 30.0f, 0.0f);
  CHECK(point.width == 800.0f && std::fabs(point.newton_meters - parts[1].points[0].newton_meters) < 1e-3f);

  // The parked list for the Mods tab.
  std::vector<lp::ParkedPart> parked;
  CHECK(lp::ReadParkedList(lp::WriteParkedList({{"Z33", 4, "brakes", "RS_BRAKES", "its package isn't installed", {}}}), parked));
  CHECK(parked.size() == 1 && parked[0].slot == 4 && parked[0].part == "RS_BRAKES" && parked[0].why.find("package") != std::string::npos);
}

// Parts and wheels, round 2: addon wheel brands, the player's Forget of a
// parked entry, the notice's list, the tuning's designer numbers as engine
// tables (their stock rows the numbers the code held).
void TestPartsRound2() {
  namespace lp = launcher::parts;
  namespace cs = launcher::car_saves;
  std::vector<std::string> errors;

  // WHEELS.xml: an addon brand, a wheel by its key; a bad Logo, a brand named twice.
  std::vector<lp::PartDef> wheels;
  std::vector<lp::WheelBrandDef> brands;
  CHECK(lp::ParseWheelsFile(R"(<Wheels>
  <Brand Key="SBX_RACING" Logo="3"/>
  <Brand Key="PLAIN"/>
  <Wheel Key="W1" Brand="SBX_RACING" From="40" Gameplay="false">
    <Model Set="T" Path="t"/><Model Set="A" Path="a"/><Model Set="B" Path="b"/>
  </Wheel>
</Wheels>)", wheels, brands, errors));
  CHECK(errors.empty() && brands.size() == 2 && brands[0].logo == 3 && brands[1].logo == -1 && wheels.size() == 1 &&
        wheels[0].brand_key == "SBX_RACING" && wheels[0].brand == -1);
  std::vector<lp::PartDef> bad_wheels;
  std::vector<lp::WheelBrandDef> bad_brands;
  CHECK(!lp::ParseWheelsFile(R"(<Wheels><Brand Key="X" Logo="17"/><Brand Key="Y"/><Brand Key="Y"/></Wheels>)", bad_wheels,
                             bad_brands, errors));
  CHECK(errors.size() == 2);
  errors.clear();
  // A logo of its own: a DDS in the package (anything else isn't a logo).
  bad_brands.clear();
  CHECK(lp::ParseWheelsFile(R"(<Wheels><Brand Key="OWN" Logo="LOGOS/own.dds"/></Wheels>)", bad_wheels, bad_brands, errors));
  CHECK(errors.empty() && bad_brands.size() == 1 && bad_brands[0].logo == -1 && bad_brands[0].logo_path == "LOGOS/own.dds");
  CHECK(!lp::ParseWheelsFile(R"(<Wheels><Brand Key="PNG" Logo="own.png"/></Wheels>)", bad_wheels, bad_brands, errors));
  CHECK(errors.size() == 1);
  errors.clear();

  // Basic checks keep a broken package off, with the reason: a logo file
  // that isn't there, a wheel naming a brand no package declares.
  {
    const fs::path addon = TempFolder("brand_checks") / "ADDON_DATA";
    const std::string wheel_files =
        R"(<Model Set="T" Path="t.bin"/><Model Set="A" Path="a.bin"/><Model Set="B" Path="b.bin"/>)";
    for (const char* name : {"OK", "NOLOGO", "NOBRAND"}) {
      for (const char* f : {"t.bin", "a.bin", "b.bin"}) {
        WriteText(addon / name / f, "model");
      }
      MakePackage(addon, name, "Id=\"" + std::string(name) + "\"", R"(<Wheels Path="WHEELS.xml"/>)");
    }
    WriteText(addon / "OK" / "LOGOS" / "ok.dds", "DDS ");
    WriteText(addon / "OK" / "WHEELS.xml", R"(<Wheels><Brand Key="OKB" Logo="LOGOS/ok.dds"/><Wheel Key="W_OK" Brand="OKB" From="40" Gameplay="false">)" +
                                               wheel_files + "</Wheel></Wheels>");
    WriteText(addon / "NOLOGO" / "WHEELS.xml", R"(<Wheels><Brand Key="NLB" Logo="LOGOS/gone.dds"/></Wheels>)");
    WriteText(addon / "NOBRAND" / "WHEELS.xml", R"(<Wheels><Wheel Key="W_NB" Brand="NOBODY" From="40" Gameplay="false">)" +
                                                    wheel_files + "</Wheel></Wheels>");
    const mods::ModSet set = mods::Resolve(mods::FindPackages(addon), {{"OK"}, {"NOLOGO"}, {"NOBRAND"}}, {});
    CHECK(set.order.size() == 1 && set.packages[set.order[0]].manifest.id == "OK");
    for (const mods::Package& p : set.packages) {
      if (p.manifest.id == "OK") {
        CHECK(p.errors.empty() && p.wheel_brands.size() == 1 && !p.wheel_brands[0].logo_file.empty());
      } else {
        CHECK(p.errors.size() == 1);
        CHECK(p.errors[0].find(p.manifest.id == "NOLOGO" ? "no logo file" : "no package declares the brand") !=
              std::string::npos);
      }
    }
    bool broken = false;
    for (const std::string& line : mods::Report(set)) {
      broken = broken || line.starts_with("disabled (broken): ");
    }
    CHECK(broken);
  }

  // The notice lists a car's parts, not the save's shared ones (the Mods tab lists both).
  CHECK(lp::NoticeLists({"Z33", 4, "brakes", "B", "", {}}) && !lp::NoticeLists({"save", lp::kSaveWideSlot, "front_wheel", "W1", "", {}}));

  // The parked list keeps the save; the forget list reads back; SameParked by car, slot, kind, key (and save).
  const lp::ParkedPart brake{"Z33", 4, "brakes", "RS_BRAKES", "its package isn't installed", "a/TXR_DATA_1.SBX"};
  const lp::ParkedPart car{"MYCAR", 7, "car", "MYCAR", "its package isn't installed", "a/TXR_DATA_1.SBX"};
  std::vector<lp::ParkedPart> listed;
  CHECK(lp::ReadParkedList(lp::WriteParkedList({brake, car}), listed) && listed.size() == 2 && listed[0].save == brake.save);
  std::vector<lp::ParkedPart> forget;
  CHECK(lp::ReadForgetList(lp::WriteForgetList({brake}), forget) && forget.size() == 1 && lp::SameParked(forget[0], brake));
  lp::ParkedPart other_save = brake;
  other_save.save = "b/TXR_DATA_1.SBX";
  CHECK(!lp::SameParked(other_save, brake) && lp::SameParked({"Z33", 4, "brakes", "RS_BRAKES", "", {}}, brake));
  CHECK(!lp::ReadForgetList(lp::WriteParkedList({brake}), forget));  // not a forget list

  // ForgetParked drops the forgotten part and car from the parked sidecar content and the list, nothing else.
  cs::Sidecar parked;
  cs::SidecarPart part;
  part.slot = 4;
  part.kind = uint8_t(lp::Kind::kBrakes);
  part.key = "RS_BRAKES";
  cs::SidecarPart kept_part = part;
  kept_part.key = "OTHER";
  parked.parts = {part, kept_part};
  cs::SidecarCar parked_car;
  parked_car.key = "MYCAR";
  parked_car.stand_in_slot = 7;
  parked.cars = {parked_car};
  std::vector<lp::ParkedPart> report = {brake, car, {"Z33", 4, "brakes", "OTHER", "", "a/TXR_DATA_1.SBX"}};
  std::vector<lp::ParkedPart> applied;
  cs::ForgetParked(parked, report, {brake, car}, applied);
  CHECK(applied.size() == 2 && report.size() == 1 && report[0].part == "OTHER");
  CHECK(parked.parts.size() == 1 && parked.parts[0].key == "OTHER" && parked.cars.empty());
  // A forget entry for another save drops nothing.
  report = {brake};
  applied.clear();
  parked.parts = {part};
  cs::ForgetParked(parked, report, {other_save}, applied);
  CHECK(applied.empty() && report.size() == 1 && parked.parts.size() == 1);

  // The engine tables' stock rows: the numbers the code held.
  auto be32 = [](const std::vector<uint8_t>& b, size_t at) {
    return uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 | uint32_t(b[at + 3]);
  };
  const launcher::EngineTable* constants = launcher::FindEngineTable("TuningConstants");
  const launcher::EngineTable* inch_ups = launcher::FindEngineTable("CarInchUps");
  const launcher::EngineTable* brand_table = launcher::FindEngineTable("WheelBrands");
  CHECK(constants && inch_ups && brand_table);
  if (constants && inch_ups && brand_table) {
    const std::vector<uint8_t> c = constants->stock();
    const float expected[8] = {3.0f, 1.0f, 0.05f, 0.002f, 0.002f, 5.0f, 10.0f, 0.975f};
    CHECK(c.size() == 32);
    for (size_t i = 0; i < 8; ++i) {
      CHECK(std::bit_cast<float>(be32(c, i * 4)) == expected[i]);
    }
    const std::vector<uint8_t> inches = inch_ups->stock();
    static constexpr uint8_t kInchUps[23] = {3, 2, 0, 0, 3, 4, 4, 2, 4, 0, 4, 2, 2, 3, 3, 4, 4, 3, 0, 2, 0, 3, 4};
    CHECK(inches.size() == 23 * 4);
    for (size_t car_id = 0; car_id < 23; ++car_id) {
      CHECK(be32(inches, car_id * 4) == kInchUps[car_id]);
    }
    // The brands: each first the last's end, the counts the old last indexes plus one, 179 numbers in all.
    const std::vector<uint8_t> b = brand_table->stock();
    static constexpr uint32_t kLastIndex[17] = {0, 37, 7, 24, 26, 16, 6, 0, 1, 8, 8, 2, 14, 0, 1, 4, 8};
    static constexpr int32_t kLogos[16] = {30, 7, 26, 15, 17, 16, 20, 21, 19, 18, 22, 0, 12, 29, 31, 36};
    uint32_t next = 0;
    for (uint32_t brand = 0; brand < 17; ++brand) {
      const size_t at = brand * 24;
      CHECK(be32(b, at) == next && be32(b, at + 4) == kLastIndex[brand] + 1);
      next += be32(b, at + 4);
      CHECK(int32_t(be32(b, at + 8)) == (brand == 0 ? -1 : kLogos[brand - 1]));
      CHECK(be32(b, at + 16) == (brand == 0 ? 377u : 1184u + brand) && be32(b, at + 20) == (brand == 0 ? 0u : 50u));
    }
    CHECK(next == uint32_t(lp::kStockWheels));
  }
  // Addon cars get a CarInchUps row (their base car's, or their own).
  const launcher::cars::CarTable* inch_rows = launcher::cars::FindCarTable("CarInchUps");
  CHECK(inch_rows && inch_rows->per == 1 && !inch_rows->by_block);
}

void TestPartSidecar() {
  namespace cs = launcher::car_saves;
  namespace lp = launcher::parts;
  bool installed = true;
  bool part_installed = true;
  uint64_t brake_hash = 99;
  cs::Resolver resolver;
  resolver.addon_of = [](int32_t id, std::string& key, uint64_t& hash, int32_t& base) {
    if (id != 1500) return false;
    key = "ECLI_GSX";
    hash = 42;
    base = 3;
    return true;
  };
  resolver.id_of = [&](const std::string& key) { return installed && key == "ECLI_GSX" ? 1500 : -1; };
  resolver.hash_of = [](const std::string&) { return uint64_t(42); };
  resolver.part_at = [&](int32_t car, uint8_t kind, int32_t level, std::string& key, uint64_t& hash) {
    if (!part_installed) return false;
    if (car == 7 && kind == uint8_t(lp::Kind::kBrakes) && level == 7) {
      key = "RS_BRAKES";
      hash = brake_hash;
      return true;
    }
    if (car == 1500 && kind == uint8_t(lp::Kind::kFrontBumper) && level == 11) {
      key = "LIP";
      hash = 0;  // cosmetic
      return true;
    }
    return false;
  };
  resolver.level_of = [&](int32_t car, uint8_t kind, const std::string& key, uint64_t hash, std::string& why) {
    if (!part_installed) {
      why = "its package isn't installed";
      return int32_t(-1);
    }
    if (car == 7 && key == "RS_BRAKES") {
      if (hash != 0 && hash != brake_hash) {
        why = "another version";
        return int32_t(-1);
      }
      return int32_t(7);
    }
    if (car == 1500 && key == "LIP") return int32_t(11);
    why = "unknown";
    return int32_t(-1);
  };
  std::set<uint32_t> owners = {0};
  resolver.owned_of = [&](uint32_t slot) {
    std::vector<cs::OwnedPart> out;
    if (owners.count(slot)) out.push_back({uint8_t(lp::Kind::kBrakes), "RS_BRAKES", 0});
    return out;
  };
  auto be32 = [](const std::vector<uint8_t>& b, uint32_t at) {
    return uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 | b[at + 3];
  };
  const uint32_t car0 = cs::kGarageCars, car1 = cs::kGarageCars + cs::kSavedCarBytes;
  const uint32_t brake_at = cs::kSavedCarSetup + lp::Info(lp::Kind::kBrakes).setup_offset;
  const uint32_t fb_at = cs::kSavedCarSetup + lp::Info(lp::Kind::kFrontBumper).setup_offset;

  // The live save: the Z33 in slot 0 with addon brakes (level 7), the addon car with a cosmetic bumper (11).
  std::vector<uint8_t> live = MakeAddonSave();
  Be32(live, car0 + brake_at, 7);
  Be32(live, car1 + fb_at, 11);
  std::vector<uint8_t> stock;
  cs::Sidecar sidecar;
  cs::SplitSave(live, resolver, {}, stock, sidecar);
  // The rule: the stock file is a stock save (stock ids, levels and bits only).
  const std::vector<std::string> problems = cs::CheckStockSave(stock);
  CHECK(problems.empty());
  CHECK(be32(stock, car0 + brake_at) == 0 && be32(stock, car1 + fb_at) == 0);
  CHECK(sidecar.parts.size() == 3 && sidecar.cars.size() == 1);
  // The addon car's record in the sidecar holds the stock level too; its part goes by key.
  CHECK(be32(sidecar.cars[0].record, fb_at) == 0);

  cs::Sidecar read;
  std::string error;
  CHECK(cs::ReadSidecar(cs::WriteSidecar(sidecar), read, error) && read.parts.size() == 3 && read.cars[0].stand_in);
  std::vector<uint8_t> merged = stock;
  cs::Sidecar parked;
  cs::MergeReport report;
  cs::MergeSave(merged, read, resolver, parked, report);
  CHECK(merged == live && report.parts == 3 && report.owned.size() == 1 && report.owned[0].first == 0 &&
        report.parked_parts.empty() && parked.parts.empty());

  // The part's package missing: stock part fitted, the part parked and listed, never dropped.
  part_installed = false;
  merged = stock;
  cs::MergeSave(merged, read, resolver, parked, report);
  CHECK(be32(merged, car0 + brake_at) == 0 && parked.parts.size() == 3 && report.parked_parts.size() == 3 &&
        report.parked_parts[0].car == "Z33" && report.parked_parts[0].slot == 0 && report.parked_parts[0].kind == "brakes");
  std::vector<uint8_t> again;
  cs::Sidecar next;
  owners.clear();
  cs::SplitSave(merged, resolver, parked, again, next);
  CHECK(next.parts.size() == 3 && cs::CheckStockSave(again).empty());
  part_installed = true;
  owners = {0};

  // Another version of a gameplay part: parked.
  brake_hash = 100;
  merged = stock;
  cs::MergeSave(merged, read, resolver, parked, report);
  CHECK(be32(merged, car0 + brake_at) == 0 && report.parked_parts.size() == 1 && report.owned.size() == 1);
  brake_hash = 99;

  // The slot holds another car since (the original game changed the garage): parked.
  merged = stock;
  Be32(merged, car0 + cs::kSavedCarId, 8);
  cs::MergeSave(merged, read, resolver, parked, report);
  CHECK(be32(merged, car0 + brake_at) == 0 && report.parked_parts.size() == 2 &&
        report.parked_parts[0].why.find("no longer holds") != std::string::npos);

  // Another brake part fitted since: the player's choice stays, the addon part parked.
  merged = stock;
  Be32(merged, car0 + brake_at, 3);
  cs::MergeSave(merged, read, resolver, parked, report);
  CHECK(be32(merged, car0 + brake_at) == 3 && report.parked_parts.size() == 1);

  // The stand-in changed in the original game: the player's car stays, the addon car takes a free slot.
  merged = stock;
  Be32(merged, car1 + cs::kSavedCarSetup + 32, 2);  // its transmission level changed
  cs::MergeSave(merged, read, resolver, parked, report);
  CHECK(report.cars == 1 && be32(merged, cs::kGarageCount) >> 16 == 4 && be32(merged, car1 + cs::kSavedCarId) == 0 &&
        be32(merged, cs::kGarageCars + cs::kSavedCarBytes * 3 + cs::kSavedCarId) == 1500 &&
        be32(merged, cs::kGarageCars + cs::kSavedCarBytes * 3 + fb_at) == 11);

  // Replays: a racer's addon part as the stock part with its key; put back; a missing gameplay
  // part refuses the replay, a missing cosmetic one is the stock part.
  std::vector<uint8_t> replay(cs::kReplayBytes, 0);
  const uint32_t head = cs::kReplayRacerHead + cs::kReplayRacerBytes * 2;
  Be32(replay, head + cs::kSavedCarId, 7);
  Be32(replay, head + brake_at, 7);
  std::vector<uint8_t> stock_replay;
  std::vector<cs::ReplayKey> keys;
  cs::SplitReplay(replay, resolver, stock_replay, keys);
  CHECK(keys.size() == 1 && keys[0].part && keys[0].racer == 2 && be32(stock_replay, head + brake_at) == 0);
  std::vector<cs::ReplayKey> keys_read;
  CHECK(cs::ReadReplayKeys(cs::WriteReplayKeys(keys), keys_read, error) && keys_read.size() == 1 && keys_read[0].part &&
        keys_read[0].kind == uint8_t(lp::Kind::kBrakes));
  std::string missing;
  std::vector<uint8_t> back = stock_replay;
  CHECK(cs::MergeReplay(back, keys_read, resolver, missing) && back == replay);
  part_installed = false;
  back = stock_replay;
  CHECK(!cs::MergeReplay(back, keys_read, resolver, missing) && missing == "RS_BRAKES" && back == stock_replay);
  keys_read[0].hash = 0;  // a cosmetic part: loads with the stock part
  CHECK(cs::MergeReplay(back, keys_read, resolver, missing) && back == stock_replay);
  part_installed = true;
}

// Engine tables (table_dump.h, "Engine tables"): SBX's own data in the schema,
// its stock rows from SBX's code, dumped, read back and grown like the image's.
void TestEngineTables() {
  std::vector<TableSchema> schema;
  std::string error;
  CHECK(ParseTableSchema(R"(<Tables Schema="1">
  <Table Name="CourseRoutes" Source="engine" Gameplay="true" Count="23" Stride="184" Grow="extend">
    <Field Name="places" Offset="0" Type="s16" Count="10"/><Field Name="sections" Offset="20" Type="s32" Count="40"/>
    <Field Name="unknown_180" Offset="180" Type="f32"/></Table>
  <Table Name="StartPositions" Source="engine" Count="47" Stride="8">
    <Field Name="section" Offset="0" Type="s16"/><Field Name="slice" Offset="2" Type="s16"/>
    <Field Name="course_route" Offset="4" Type="s16"/></Table>
</Tables>)",
                         schema, error));
  CHECK(schema.size() == 2 && schema[0].engine && schema[0].grow && schema[0].Address("sbx") == 0 &&
        schema[1].engine && !schema[1].grow);
  for (const char* bad : {
           R"(<Table Name="CourseRoutes" Source="engine" Count="22" Stride="184"><Field Name="v" Offset="0" Type="s32"/></Table>)",
           R"(<Table Name="CourseRoutes" Source="engine" Count="23" Stride="184"><Build Id="sbx" Address="82000000"/><Field Name="v" Offset="0" Type="s32"/></Table>)",
           R"(<Table Name="NoSuchTable" Source="engine" Count="2" Stride="4"><Field Name="v" Offset="0" Type="s32"/></Table>)",
           R"(<Table Name="CourseRoutes" Source="disc" Count="23" Stride="184"><Field Name="v" Offset="0" Type="s32"/></Table>)"}) {
    std::vector<TableSchema> rejected;
    CHECK(!ParseTableSchema(std::string("<Tables Schema=\"1\">") + bad + "</Tables>", rejected, error));
  }
  // The stock rows: course 0 starts at (248, 0) on sections 135, 258 ...;
  // course 8 at (0, 10); route 0 is (135, 0), route 20 course 0's start.
  std::vector<uint8_t> routes, starts;
  CHECK(EngineTableBytes(schema[0], routes, error) && routes.size() == 23 * 184);
  CHECK(EngineTableBytes(schema[1], starts, error) && starts.size() == 47 * 8);
  if (routes.size() == 23 * 184 && starts.size() == 47 * 8) {
    CHECK(routes[0] == 0 && routes[1] == 248 && routes[20 + 3] == 135 && routes[24 + 2] == 1 && routes[24 + 3] == 2);
    CHECK(routes[8 * 184 + 3] == 10 && routes[8 * 184 + 20] == 0xFF);
    CHECK(starts[0] == 0 && starts[1] == 135 && starts[4] == 0xFF && starts[5] == 0xFF);
    CHECK(starts[20 * 8 + 4] == 0 && starts[20 * 8 + 5] == 0 && starts[14 * 8 + 5] == 11);
  }
  // Dumped (no Address) and read back byte for byte.
  const std::string dump = WriteTable(schema[0], "sbx", 0, routes);
  CHECK(dump.find("Address") == std::string::npos && dump.find("<Row") != std::string::npos);
  std::vector<uint8_t> read(routes.size(), 0);
  CHECK(ReadTable(schema[0], dump, read, error) && read == routes);
  // Every disc's dump writes them from SBX's code.
  SetTableSchema(schema);
  std::vector<WrittenFile> written;
  CHECK(DumpAvailableTables(ImageMap{}, "itc", "T", written, error) && written.size() == 2);
  // Loaded into the arena: no file is the stock rows; a patch adds a race.
  std::vector<std::string> texts(2);
  ImageMap map;
  TableExtensionArea area{0x83000000, 0x10000, {}};
  std::vector<TableLoad> loads = LoadTables(schema, "sbx", texts, map, &area);
  CHECK(loads[0].error.empty() && loads[1].error.empty() && area.blocks.size() == 2);
  if (area.blocks.size() == 2) {
    CHECK(area.blocks[0].table == "CourseRoutes" && area.blocks[0].address == 0x83000000 &&
          area.blocks[0].stock == 23 && area.blocks[0].added == 0 && area.blocks[0].bytes == routes);
    CHECK(area.blocks[1].table == "StartPositions" && area.blocks[1].address == 0x83000000 + 23 * 184 + 8 &&
          area.blocks[1].bytes == starts);
  }
  CHECK(ApplyTablePatch(schema[0], dump,
                        R"(<Table Name="CourseRoutes" Mode="patch"><Row Add="true" From="11" places="294 10 248 0 -1 -1 -1 -1 -1 -1" /></Table>)",
                        texts[0], error));
  loads = LoadTables(schema, "sbx", texts, map, &area);
  CHECK(loads[0].error.empty() && area.blocks.size() == 2);
  if (area.blocks.size() == 2) {
    const TableExtension& grown = area.blocks[0];
    CHECK(grown.added == 1 && grown.bytes.size() == 24 * 184 &&
          std::equal(routes.begin(), routes.end(), grown.bytes.begin()));
    CHECK(grown.bytes[23 * 184 + 1] == 294 - 256 && grown.bytes[23 * 184 + 5] == 248 &&
          grown.bytes[23 * 184 + 23] == routes[11 * 184 + 23]);  // the path copied from row 11
  }
  // Without the arena (the tools' loads) they're left out, not an error.
  loads = LoadTables(schema, "sbx", texts, map);
  CHECK(loads[0].error.empty() && !loads[0].loaded);
  // The shipped schema lists every engine table SBX defines.
  std::vector<TableSchema> shipped;
  CHECK(ReadTableSchema(SBX_TEST_SCHEMA, shipped, error));
  for (const EngineTable& t : EngineTables()) {
    CHECK(std::any_of(shipped.begin(), shipped.end(), [&](const TableSchema& s) {
      return s.engine && s.name == t.name && s.count == t.count && s.stride == t.stride;
    }));
  }
  // The course scenery and zone tables' stock rows: what the code they replace had.
  const auto s16 = [](const std::vector<uint8_t>& b, size_t at) { return int16_t(uint16_t(b[at] << 8 | b[at + 1])); };
  const auto s32 = [](const std::vector<uint8_t>& b, size_t at) {
    return int32_t(uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 | b[at + 3]);
  };
  const std::vector<uint8_t> scenery = FindEngineTable("CourseScenery")->stock();
  CHECK(s32(scenery, 4 * 20 + 0) == 23 && s32(scenery, 4 * 20 + 4) == 20 && s16(scenery, 4 * 20 + 12) == 20 &&
        s16(scenery, 4 * 20 + 14) == 23);                          // course 4: layouts 23 and 20, walls 20 and 23
  CHECK(s32(scenery, 9 * 20 + 4) == -1 && s16(scenery, 9 * 20 + 12) == -1);  // the test course: none
  CHECK(s16(scenery, 21 * 20 + 10) == 16 && s16(scenery, 19 * 20 + 10) == 18 && s16(scenery, 19 * 20 + 12) == 40);
  const std::vector<uint8_t> areas = FindEngineTable("SceneryAreas")->stock();
  CHECK(areas.size() == 5 * 12 && s32(areas, 0) == -1 && s32(areas, 4 * 12 + 4) == 4 && s32(areas, 4 * 12 + 8) == 54);
  const std::vector<uint8_t> ranges = FindEngineTable("TrackZoneRanges")->stock();
  CHECK(s16(ranges, 42 * 12) == 37 && s16(ranges, 42 * 12 + 10) == 239 && s16(ranges, 0 * 12 + 10) == -1);
  const std::vector<uint8_t> forks = FindEngineTable("TvZoneForks")->stock();
  CHECK(s16(forks, 0) == 8 && s16(forks, 2) == 247 && s16(forks, 54 * 4 + 2) == 74);
  const std::vector<uint8_t> entries = FindEngineTable("ParkingAreaEntries")->stock();
  CHECK(s16(entries, 0) == 293 && s16(entries, 5 * 4) == 77);
  SetTableSchema({});
}

// Wheels (part_addons.h, "Wheels"): every car's, numbered past the stock 0-178,
// in the sidecar save by key; the stock file the stock wheel.
void TestWheelAddons() {
  namespace lp = launcher::parts;
  namespace cs = launcher::car_saves;
  std::vector<std::string> errors;
  CHECK(lp::WheelsLines("<Mod Id=\"w\"><Wheels Path=\"WHEELS.xml\"/></Mod>") == std::vector<std::string>{"WHEELS.xml"});
  const std::string file = R"(<Wheels>
  <Wheel Key="TE37_18" Brand="3" From="12" Gameplay="false" Price="flat:1200">
    <Model Set="T" Path="t.bin"/><Model Set="A" Path="a.bin"/><Model Set="B" Path="b.bin"/>
  </Wheel>
  <Wheel Key="CE28" Brand="3" From="13" Gameplay="false">
    <Model Set="T" Path="t2.bin"/><Model Set="A" Path="a2.bin"/><Model Set="B" Path="b2.bin"/>
  </Wheel>
</Wheels>)";
  std::vector<lp::PartDef> wheels;
  CHECK(lp::ParseWheelsFile(file, wheels, errors) && errors.empty() && wheels.size() == 2);
  CHECK(wheels[0].kind == lp::Kind::kFrontWheel && wheels[0].brand == 3 && wheels[0].from == 12 && wheels[0].car.empty() &&
        wheels[0].models.size() == 3 && wheels[0].hash == 0 && wheels[0].price.flat);
  std::vector<lp::PartDef> bad;
  CHECK(!lp::ParseWheelsFile(R"(<Wheels>
  <Wheel Key="A" Brand="17" From="12" Gameplay="false"/>
  <Wheel Key="B" Brand="1" From="0" Gameplay="false"/>
  <Wheel Key="C" Brand="1" From="5"/>
  <Wheel Key="D" Brand="1" From="5" Gameplay="false"><Model Set="T" Path="t"/></Wheel>
  <Wheel Key="E" Brand="0" From="5" Gameplay="false"/>
</Wheels>)", bad, errors));
  CHECK(errors.size() == 5);
  for (lp::PartDef& w : wheels) w.package = "wheel_pack";
  lp::AssignLevels(wheels);
  CHECK(wheels[0].key == "CE28" && wheels[0].level == lp::kStockWheels && wheels[1].level == lp::kStockWheels + 1);

  // The sidecar: an addon wheel number fitted at the rear of the Z33 is the stock wheel (0) in the
  // stock file, its key in the sidecar, and back on load.
  cs::Resolver resolver;
  resolver.addon_of = [](int32_t, std::string&, uint64_t&, int32_t&) { return false; };
  resolver.id_of = [](const std::string&) { return -1; };
  resolver.part_at = [](int32_t, uint8_t kind, int32_t level, std::string& key, uint64_t& hash) {
    if ((kind == uint8_t(lp::Kind::kFrontWheel) || kind == uint8_t(lp::Kind::kRearWheel)) && level == lp::kStockWheels) {
      key = "CE28";
      hash = 0;
      return true;
    }
    return false;
  };
  resolver.level_of = [](int32_t, uint8_t, const std::string& key, uint64_t, std::string& why) {
    if (key == "CE28") return lp::kStockWheels;
    why = "its package isn't installed";
    return int32_t(-1);
  };
  std::vector<uint8_t> live = MakeAddonSave();
  Be32(live, cs::kGarageCars + cs::kSavedCarId, 7);  // slot 0, the Z33
  const uint32_t rear = cs::kGarageCars + cs::kSavedCarSetup + lp::Info(lp::Kind::kRearWheel).setup_offset;
  Be32(live, rear, uint32_t(lp::kStockWheels));
  std::vector<uint8_t> stock;
  cs::Sidecar sidecar;
  cs::SplitSave(live, resolver, {}, stock, sidecar);
  CHECK(stock[rear + 3] == 0 && stock[rear + 2] == 0 && sidecar.parts.size() == 1 &&
        sidecar.parts[0].kind == uint8_t(lp::Kind::kRearWheel) && sidecar.parts[0].key == "CE28");
  // Slot 1's addon car is a stand-in; the wheel's slot is a stock car: the stock file checks clean.
  std::vector<uint8_t> merged = stock;
  cs::Sidecar parked;
  cs::MergeReport report;
  cs::MergeSave(merged, sidecar, resolver, parked, report);
  CHECK(report.parts == 1 && merged[rear + 3] == uint8_t(lp::kStockWheels));
  Be32(live, rear, 300);  // past the stock numbers, no wheel: the stock file still gets 0
  cs::SplitSave(live, resolver, {}, stock, sidecar);
  CHECK(stock[rear + 3] == 0 && sidecar.parts.empty());

  // Owned addon wheels are the save's (the stock owned wheel bits are): filed
  // under the save-wide slot, back while the package is installed, else parked.
  resolver.owned_of = [](uint32_t slot) {
    std::vector<cs::OwnedPart> out;
    if (slot == lp::kSaveWideSlot) {
      out.push_back({uint8_t(lp::Kind::kFrontWheel), "CE28", 0});
      out.push_back({uint8_t(lp::Kind::kFrontWheel), "GONE", 0});
    }
    return out;
  };
  Be32(live, rear, 0);
  cs::SplitSave(live, resolver, {}, stock, sidecar);
  CHECK(sidecar.parts.size() == 2 && sidecar.parts[0].slot == lp::kSaveWideSlot && sidecar.parts[0].owned &&
        sidecar.parts[0].car_key.empty() && sidecar.parts[0].key == "CE28");
  cs::Sidecar read_back;
  std::string error;
  CHECK(cs::ReadSidecar(cs::WriteSidecar(sidecar), read_back, error) && read_back.parts.size() == 2);
  merged = stock;
  parked = {};
  report = {};
  cs::MergeSave(merged, read_back, resolver, parked, report);
  CHECK(report.owned.size() == 1 && report.owned[0].first == lp::kSaveWideSlot && report.owned[0].second.key == "CE28");
  CHECK(parked.parts.size() == 1 && parked.parts[0].key == "GONE" && report.parked_parts.size() == 1 &&
        lp::ParkedWhere(report.parked_parts[0]) == "the save's shared parts");
  CHECK(merged == stock);  // the stock file itself is unchanged by shared parts
}

// A packed archive as the disc has it: a big-endian TOC (16-byte header, then
// start sector, stored size, unpacked size, 0 per id) and the .DAT's sectors.
struct TestArchive {
  std::vector<uint8_t> toc, dat;
  explicit TestArchive(uint32_t count) : toc(16 + size_t(count) * 16, 0) {
    for (int k = 0; k < 4; ++k) {
      toc[size_t(k)] = uint8_t(count >> (24 - 8 * k));
    }
  }
  void Put32(size_t at, uint32_t v) {
    for (int k = 0; k < 4; ++k) {
      toc[at + size_t(k)] = uint8_t(v >> (24 - 8 * k));
    }
  }
  void Add(uint32_t index, const std::vector<uint8_t>& stored, uint32_t unpacked) {
    const uint32_t sector = uint32_t(dat.size() / 2048) + 1;  // sector 0 means no data
    dat.resize(size_t(sector) * 2048, 0);
    dat.insert(dat.end(), stored.begin(), stored.end());
    dat.resize((dat.size() + 2047) / 2048 * 2048, 0);
    Put32(16 + size_t(index) * 16, sector);
    Put32(20 + size_t(index) * 16, uint32_t(stored.size()));
    Put32(24 + size_t(index) * 16, unpacked);
  }
};

// NRV2B's control bits: 32-bit little-endian words, highest bit first, the
// bytes between them in stream order (game/ucl.cpp reads them so).
struct UclBits {
  std::vector<uint8_t> out;
  size_t word_at = 0;
  int left = 0;
  uint32_t word = 0;
  void Bit(bool b) {
    if (left == 0) {
      word_at = out.size();
      out.resize(out.size() + 4, 0);
      left = 32;
      word = 0;
    }
    --left;
    word |= uint32_t(b) << left;
    for (int k = 0; k < 4; ++k) {
      out[word_at + size_t(k)] = uint8_t(word >> (8 * k));
    }
  }
  void Byte(uint8_t v) { out.push_back(v); }
};

// A UCL stream: the 18-byte header, the blocks (unpacked and stored sizes,
// big-endian) and the 0 end.
std::vector<uint8_t> UclStream(const std::vector<std::pair<uint32_t, std::vector<uint8_t>>>& blocks) {
  std::vector<uint8_t> s(18, 0);
  auto put = [&](uint32_t v) {
    for (int k = 0; k < 4; ++k) {
      s.push_back(uint8_t(v >> (24 - 8 * k)));
    }
  };
  for (const auto& [unpacked, data] : blocks) {
    put(unpacked);
    put(uint32_t(data.size()));
    s.insert(s.end(), data.begin(), data.end());
  }
  put(0);
  return s;
}

std::string ReadText(const fs::path& path) {
  const std::vector<uint8_t> bytes = ReadBytes(path);
  return {bytes.begin(), bytes.end()};
}

void TestLooseData() {
  const fs::path folder = TempFolder("loose");
  const fs::path assets = folder / "ASSETS";
  const fs::path txr = assets / "DATA" / "BUILD" / "TXR";
  fs::create_directories(txr);
  // BUILD: id 72 stored as it is, id 100 an NRV2B block ("AB" 16 times: two
  // literals, then a match at offset 2 of 30), id 200 a stored UCL block, id
  // 300 empty. BUILD_CRS: id 23009 stored.
  UclBits bits;
  bits.Bit(1), bits.Byte('A'), bits.Bit(1), bits.Byte('B'), bits.Bit(0);
  bits.Bit(1), bits.Bit(1), bits.Byte(1);  // offset code 3, byte 1: offset 2
  bits.Bit(0), bits.Bit(0);                // a long length: 27 (11011) + 2, then + 1
  bits.Bit(1), bits.Bit(0), bits.Bit(0), bits.Bit(0), bits.Bit(1), bits.Bit(0), bits.Bit(1), bits.Bit(1);
  bits.Bit(0);                                            // no literal
  for (int k = 23; k >= 0; --k) {                         // the end marker: code 0x1000002
    bits.Bit((0x000002 >> k) & 1), bits.Bit(k == 0);
  }
  bits.Byte(0xFF);
  const std::vector<uint8_t> nrv = UclStream({{32, bits.out}});
  std::string ab;
  for (int k = 0; k < 16; ++k) {
    ab += "AB";
  }
  const std::vector<uint8_t> plain = Bytes("car specs");
  const std::vector<uint8_t> stored_block = UclStream({{5, Bytes("hello")}});
  TestArchive build(400), crs(4);
  build.Add(72, plain, 0);
  build.Add(100, nrv, 32);
  build.Add(200, stored_block, 5);
  crs.Add(0, Bytes("course"), 0);
  WriteBytes(txr / "BUILD.TOC", build.toc);
  WriteBytes(txr / "BUILD.DAT", build.dat);
  WriteBytes(txr / "SBX_BUILD_CRS.TOC", crs.toc);
  WriteBytes(txr / "SBX_BUILD_CRS.DAT", crs.dat);
  WriteText(folder / "LOOSE_LAYOUT.tsv",
            "# test\n72\ttables\tGLOBALS/TABLES/car_specs.bin\n100\tcars\tCARS/Z33/RACE/body.xpr\n"
            "200\tcars\tCARS/Z33/GARAGE/PARTS/fb_00.part\n300\tglobals\tGLOBALS/MISC/00000300\n"
            "1\tlanguage\tGLOBALS/FONTS/00000001.xfn\n23009\tcourses\tCOURSES/RACE_MAP/header_pool0\n");

  std::vector<loose::LayoutEntry> layout;
  std::string error;
  CHECK(loose::ReadLayout(folder / "LOOSE_LAYOUT.tsv", layout, error));
  CHECK(layout.size() == 6 && layout[1].path == "CARS/Z33/RACE/body.xpr" && loose::Unpacked(layout[4]));
  // A disc's archive that isn't SBX's doesn't unpack.
  loose::Report report;
  CHECK(!loose::Unpack(assets, layout, {}, {}, report, error) && error.find("only its archives") != std::string::npos);
  loose::AcceptAnyArchiveForTests(true);
  const bool unpacked = loose::Unpack(assets, layout, {false}, {}, report, error);
  CHECK(unpacked);
  if (!unpacked) {
    std::fprintf(stderr, "  unpack: %s\n", error.c_str());
  }
  CHECK(report.files == 3 && report.empty == 2);  // 300 and the font 1 have no data
  const fs::path data = assets / "DATA" / "BUILD";
  CHECK(ReadText(data / "CARS" / "Z33" / "RACE" / "body.xpr") == ab);
  CHECK(ReadText(data / "CARS" / "Z33" / "GARAGE" / "PARTS" / "fb_00.part") == "hello");
  CHECK(ReadText(data / "GLOBALS" / "TABLES" / "car_specs.bin") == "car specs");
  CHECK(!fs::exists(data / "GLOBALS" / "MISC" / "00000300") && !fs::exists(assets / "DATA" / "BUILD_CRS"));
  // The overlay reads it by its TOCs (the packed archives' TXR folder and LOOSE.tsv skipped).
  overlay::FolderScan scan = overlay::ScanArchiveFolder(data, "BUILD", "DATA/BUILD", false);
  CHECK(scan.files.size() == 3 && scan.by_toc == 3 && scan.warnings.empty());
  CHECK(scan.tocs.size() == 4);  // BUILD.xml, CARS/CARS.xml, CARS/Z33/Z33.xml, GLOBALS/GLOBALS.xml
  std::vector<loose::Listed> listed;
  CHECK(loose::ReadList(data / "LOOSE.tsv", listed, error) && listed.size() == 3);
  CHECK(listed[0].hash == loose::Hash(Bytes("car specs")) && listed[0].time != 0);
  std::map<uint32_t, loose::Listed> by_id;
  for (const loose::Listed& l : listed) {
    by_id[l.id] = l;
  }
  CHECK(loose::Unchanged(by_id, 72, data / "GLOBALS" / "TABLES" / "car_specs.bin") != nullptr);

  // The check and the restore.
  std::vector<loose::Problem> problems;
  CHECK(loose::Verify(assets, {}, problems, error) && problems.empty());
  WriteText(data / "CARS" / "Z33" / "RACE" / "body.xpr", "ABABABAC");
  fs::remove(data / "GLOBALS" / "TABLES" / "car_specs.bin");
  CHECK(loose::Verify(assets, {}, problems, error) && problems.size() == 2);
  CHECK(loose::Restore(assets, problems, {}, error));
  CHECK(loose::Verify(assets, {}, problems, error) && problems.empty());
  CHECK(ReadText(data / "CARS" / "Z33" / "RACE" / "body.xpr") == ab);
  CHECK(loose::ReadList(data / "LOOSE.tsv", listed, error) && listed.size() == 3);

  // The packed archive removed once its folder is whole: not with a changed
  // file, not for a folder never unpacked; then the restore asks for the disc.
  WriteText(data / "GLOBALS" / "TABLES" / "car_specs.bin", "edited");
  CHECK(!loose::RemovePacked(assets, false, {}, error) && error.find("changed or missing") != std::string::npos);
  CHECK(fs::exists(txr / "BUILD.DAT") && loose::RemovedPacked(assets, false).empty());
  CHECK(loose::Verify(assets, {}, problems, error) && problems.size() == 1 && loose::Restore(assets, problems, {}, error));
  CHECK(!loose::RemovePacked(assets, true, {}, error));  // DATA/BUILD_CRS: no LOOSE.tsv
  CHECK(loose::RemovePacked(assets, false, {}, error));
  CHECK(!fs::exists(txr / "BUILD.DAT") && fs::exists(txr / "BUILD.TOC"));
  CHECK((loose::RemovedPacked(assets, false) == std::vector<std::string>{"DATA/BUILD/TXR/BUILD.DAT"}));
  CHECK(loose::RemovedDat(assets, false) == txr / "BUILD.DAT" && loose::RemovedDat(assets, true).empty());
  WriteText(data / "GLOBALS" / "TABLES" / "car_specs.bin", "edited");
  CHECK(loose::Verify(assets, {}, problems, error) && problems.size() == 1);
  CHECK(!loose::Restore(assets, problems, {}, error) && error.find("was removed after the unpack") != std::string::npos);
  // Put back (as a repair from the disc does): the restore works, the archive goes again.
  WriteBytes(txr / "BUILD.DAT", build.dat);
  CHECK(loose::Restore(assets, problems, {}, error));
  CHECK(loose::RemovePacked(assets, false, {}, error) && !fs::exists(txr / "BUILD.DAT"));
  WriteBytes(txr / "BUILD.DAT", build.dat);
  fs::remove(data / PathFromUtf8(loose::kRemovedFile));
  // An archive id with data the folder lacks keeps the archive.
  {
    TestArchive more(400);
    more.Add(72, plain, 0);
    more.Add(100, nrv, 32);
    more.Add(200, stored_block, 5);
    more.Add(250, Bytes("not in the layout"), 0);
    WriteBytes(txr / "BUILD.TOC", more.toc);
    CHECK(!loose::RemovePacked(assets, false, {}, error) && error.find("id 250") != std::string::npos);
    WriteBytes(txr / "BUILD.TOC", build.toc);
  }

  // The courses too, from the SBX_ course archive.
  CHECK(loose::Unpack(assets, layout, {true}, {}, report, error) && report.files == 4);
  CHECK(ReadText(assets / "DATA" / "BUILD_CRS" / "COURSES" / "RACE_MAP" / "header_pool0") == "course");
  scan = overlay::ScanArchiveFolder(assets / "DATA" / "BUILD_CRS", "BUILD_CRS", "DATA/BUILD_CRS", true);
  CHECK(scan.files.size() == 1 && scan.files[0].id == 23009 && scan.warnings.empty());

  // The expected hashes: the disc's gameplay files (72, 23009), and PATCH_DATA's fix for 72.
  const fs::path patch = folder / "PATCH_DATA";
  WriteText(patch / "BUILD" / "00000072.bin", "fixed specs");
  bool old = true;
  CHECK(loose::PatchFolder(patch, false, &old) == patch / "BUILD" && !old);
  CHECK(loose::WriteStockHashes(assets, patch, folder / "STOCK_HASHES.tsv", error));
  std::map<uint32_t, std::vector<uint64_t>> expected;
  CHECK(loose::ReadStockHashes(folder / "STOCK_HASHES.tsv", expected, error));
  CHECK(expected.size() == 2 && expected[72].size() == 2 && expected[23009].size() == 1);
  CHECK(expected[72][0] == loose::Hash(Bytes("car specs")) && expected[72][1] == loose::Hash(Bytes("fixed specs")));
  CHECK(loose::ReadStockHashes(folder / "none.tsv", expected, error) && expected.empty());
  // The old layout while PATCH_DATA/BUILD/TXR is there.
  fs::create_directories(patch / "BUILD" / "TXR" / "BUILD_CRS");
  CHECK(loose::PatchFolder(patch, true, &old) == patch / "BUILD" / "TXR" / "BUILD_CRS" && old);

  // Bad layouts: a path twice, a path leaving the folder.
  WriteText(folder / "bad.tsv", "1\tcars\tA/b\n2\tcars\tA/b\n");
  CHECK(!loose::ReadLayout(folder / "bad.tsv", layout, error));
  WriteText(folder / "bad.tsv", "1\tcars\t../b\n");
  CHECK(!loose::ReadLayout(folder / "bad.tsv", layout, error));
  loose::AcceptAnyArchiveForTests(false);
}

int main() {
  TestGames games;
  TestHashes();
  TestDiscImage(games);
  TestIdentify(games);
  TestPlacement();
  TestManifests();
  TestInstallVerifyRepair(games);
  TestTwoDiscs(games);
  TestUninstall(games);
  TestProfiles();
  TestFirstStart();
  TestMoveLocation();
  TestImport();
  TestInUse();
  TestEngineInfo();
  TestSettingsSplit();
  TestImageMap(games);
  TestRealImages();
  TestRealTablesFromOtherDisc();
  TestTableFiles();
  TestOtherBuildTables();
  TestOtherBuildDeltas();
  TestRealTables();
  TestRedump(games);
  TestTablePatches();
  TestDiffTables(games);
  TestModManifests();
  TestModOrder();
  TestModTablePatches();
  TestModContents();
  TestModNewContent();
  TestTableGrowth();
  TestCarIds();
  TestCarPackages();
  TestCarSidecar();
  TestPartAddons();
  TestPartSidecar();
  TestWheelAddons();
  TestPartsRound2();
  TestEngineTables();
  TestLooseData();
  if (failures) {
    std::fprintf(stderr, "%d checks failed\n", failures);
    return 1;
  }
  std::printf("All launcher tests passed.\n");
  return 0;
}
