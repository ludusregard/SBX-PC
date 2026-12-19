// Reading another disc's main archive with SBX's ids: a TOC whose entry count
// isn't SBX's is turned into SBX's order through a range map (REMAP\<disc>_build_map.xml,
// written by the ITC map tools), so the rest of the game never sees the other
// disc's numbering. The entries keep their own sectors and sizes, so the
// other disc's BUILD.DAT is read as it is.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace game::toc_remap {

// SBX's BUILD.TOC entry count (the header's count; ids 0 to 23,008).
inline constexpr uint32_t kSbxBuildEntries = 23009;

struct Range {
  uint32_t first = 0, last = 0;
  int32_t offset = 0;
};

struct Map {
  uint32_t sbx_entries = 0;
  uint32_t other_entries = 0;
  std::vector<Range> ranges;
};

// Every map in `folder` (*_build_map.xml); a bad one is logged and skipped.
std::vector<Map> LoadMaps(const std::filesystem::path& folder);

// `toc`: a whole TOC file (16-byte header with the entry count, then the
// entries). When its count is another disc's that a map knows, `toc` becomes
// the SBX-ordered TOC. False with `error` when it can't be mapped.
bool ToSbxOrder(std::vector<uint8_t>& toc, const std::vector<Map>& maps, std::string& error);

}  // namespace game::toc_remap
