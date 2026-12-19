// Launcher and installer tests on disc images made here, so no game data is
// needed. The installs from the real discs are run by run_image_tests.ps1.

#include "launcher/engine_info.h"
#include "launcher/game_data.h"
#include "launcher/hashing.h"
#include "launcher/identify.h"
#include "launcher/image_map.h"
#include "launcher/image_translation.h"
#include "launcher/install.h"
#include "launcher/manifests.h"
#include "launcher/paths.h"
#include "launcher/profiles.h"
#include "launcher/settings_files.h"
#include "launcher/table_dump.h"
#include "launcher/xml.h"

#include "base/settings_scope.h"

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
  CHECK(ProfileScoped("ReXGlue", "Input", "mnk_mode") && !ProfileScoped("ReXGlue", "Log", "log_level"));
  CHECK(!ProfileScoped("Graphics", "Window", "width") && !ProfileScoped("Game", "Fixes: Race", "post_race_check_cycles"));
  CHECK(!ProfileScoped("Overrides", "System", "native_files") && !ProfileScoped("Renderer", "Caching", "x"));
  CHECK(ProfileScoped("ReXGlue", "Input/Keybinds/Controller", "keybind_a") && !ProfileScoped("ReXGlue", "Input", "hid_mappings_file"));
  CHECK(ProfileScoped("Graphics", "Game/Camera", "camera_fov") && ProfileScoped("Graphics", "Game/Frame Rate", "subtick_input"));
  CHECK(!ProfileScoped("Graphics", "Game/Frame Rate", "max_fps") && ProfileScoped("Game", "Achievements", "achievement_popups"));
  CHECK(!ProfileScoped("Online", "General", "online_backend") && ProfileScoped("Online", "General", "online_region"));
  CHECK(!ProfileScoped("Game", "Patches", "enable_mods_patches") && !ProfileScoped("Game", "Movies", "play_movies_with_ffmpeg"));

  EngineInfo info;
  std::string error;
  CHECK(ParseEngineInfo(kEngineInfo, info, error));
  const fs::path folder = TempFolder("settings");
  const fs::path pc = folder / "SBX/sbx.toml";
  const fs::path profile = folder / "profiles/Default/sbx.toml";
  WriteBytes(pc, Bytes("# mine\r\nwidth = 1920  # kept comment\r\nonline_name = \"From PC\"\r\nsdk_thing = 3\r\n"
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
  CHECK(pc_file.find("sdk_thing = 3") != std::string::npos && pc_file.find("vsync") < pc_file.find("[log.levels]"));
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
  CHECK(!table_bytes.empty());
  ImageTranslation table;
  std::string error;
  CHECK(ParseImageTranslation(std::string(table_bytes.begin(), table_bytes.end()), table, error));
  const KnownBuild* sbx = FindBuild(KnownBuilds(), "sbx");
  const KnownBuild* itc = FindBuild(KnownBuilds(), "itc");
  if (const char* schema = std::getenv("SBX_TEST_TABLES")) {
    std::vector<TableSchema> tables;
    const auto text = ReadBytes(PathFromUtf8(schema));
    CHECK(ParseTableSchema(std::string(text.begin(), text.end()), tables, error));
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

  // Schemas that don't read.
  std::vector<TableSchema> refused;
  CHECK(!ParseTableSchema(R"(<Tables Endian="middle"><Table Name="T" Size="4"/></Tables>)", refused, error));
  CHECK(!ParseTableSchema(R"(<Tables><Table Name="T" Size="4"/><Table Name="T" Size="4"/></Tables>)", refused, error));
  CHECK(!ParseTableSchema(R"(<Tables><Table Name="T" Count="1" Stride="4">
    <Field Name="a" Offset="2" Type="u32"/></Table></Tables>)", refused, error));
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
  CHECK(DumpTables(FlatImage(map), kImageBuild, std::string(kImageTablesFolder), dumped, error));
  SetTableSchema({});
  CHECK(dumped.size() == schema.size());
  ImageMap copy = map;
  for (const TableSchema& t : schema) {
    std::vector<uint8_t> zeros(t.Bytes(), 0);
    CHECK(WriteImageBytes(copy, t.Address(kImageBuild), zeros));
  }
  size_t rows = 0, bytes = 0;
  for (size_t i = 0; i < schema.size() && i < dumped.size(); ++i) {
    const TableSchema& t = schema[i];
    std::vector<uint8_t> table(t.Bytes(), 0);
    if (!t.typed()) {
      // Raw tables set every byte; typed ones only their fields, so start from the image.
    } else {
      CHECK(ReadImageBytes(map, t.Address(kImageBuild), table));
      for (uint32_t row = 0; row < t.count; ++row) {
        for (const TableField& f : t.fields) {
          const size_t size = f.type == "u8" || f.type == "s8" ? 1 : f.type == "u16" || f.type == "s16" ? 2 : 4;
          std::fill_n(table.begin() + row * t.stride + f.offset, size * f.count, uint8_t(0));
        }
      }
    }
    const std::string text(dumped[i].data.begin(), dumped[i].data.end());
    if (!ReadTable(t, text, table, error)) {
      std::fprintf(stderr, "  %s: %s\n", t.name.c_str(), error.c_str());
      ++failures;
    }
    CHECK(WriteImageBytes(copy, t.Address(kImageBuild), table));
    rows += t.typed() ? t.count : 0;
    bytes += t.Bytes();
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

}  // namespace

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
  TestTableFiles();
  TestRealTables();
  TestRedump(games);
  if (failures) {
    std::fprintf(stderr, "%d checks failed\n", failures);
    return 1;
  }
  std::printf("All launcher tests passed.\n");
  return 0;
}
