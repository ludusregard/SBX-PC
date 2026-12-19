#include "base/byte_order.h"
#include "game/toc_remap.h"

#include "hooks/toc_xml.h"
#include "base/log.h"

#include <cstring>
#include <system_error>

namespace game::toc_remap {

namespace {

using base::LoadBE32;

using base::StoreBE32;

bool ParseMap(const std::string& text, Map& map) {
  const size_t head = text.find("<TocMap");
  if (head == std::string::npos) {
    return false;
  }
  const std::string element = text.substr(head, text.find('>', head) - head);
  if (toc_xml::Upper(toc_xml::Attribute(element, "Archive")) != "BUILD") {
    return false;
  }
  try {
    map.sbx_entries = uint32_t(std::stoul(toc_xml::Attribute(element, "SbxEntries")));
    map.other_entries = uint32_t(std::stoul(toc_xml::Attribute(element, "ItcEntries")));
    for (size_t at = 0; (at = text.find("<Range", at)) != std::string::npos; ++at) {
      const std::string r = text.substr(at, text.find('>', at) - at);
      map.ranges.push_back({uint32_t(std::stoul(toc_xml::Attribute(r, "First"))),
                            uint32_t(std::stoul(toc_xml::Attribute(r, "Last"))),
                            int32_t(std::stol(toc_xml::Attribute(r, "Offset")))});
    }
  } catch (...) {
    return false;
  }
  return map.sbx_entries != 0 && !map.ranges.empty();
}

}  // namespace

std::vector<Map> LoadMaps(const std::filesystem::path& folder) {
  std::vector<Map> maps;
  std::error_code ec;
  for (auto it = std::filesystem::directory_iterator(folder, ec);
       !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
    const std::string name = toc_xml::Upper(it->path().filename().string());
    if (name.size() < 14 || name.substr(name.size() - 14) != "_BUILD_MAP.XML") {
      continue;
    }
    Map map;
    if (ParseMap(toc_xml::Read(it->path()), map)) {
      maps.push_back(std::move(map));
    } else {
      SBX_LOG_ERROR("archive: {} isn't a TOC map", it->path().string());
    }
  }
  return maps;
}

bool ToSbxOrder(std::vector<uint8_t>& toc, const std::vector<Map>& maps, std::string& error) {
  if (toc.size() < 16) {
    error = "the TOC is too short";
    return false;
  }
  // The header's count is the number of entries after it (ids 0 to count - 1).
  const uint32_t count = LoadBE32(toc.data());
  if (count == kSbxBuildEntries) {
    return true;
  }
  for (const Map& map : maps) {
    if (map.other_entries != count) {
      continue;
    }
    std::vector<uint8_t> out(size_t(map.sbx_entries + 1) * 16, 0);
    std::memcpy(out.data(), toc.data(), 16);
    StoreBE32(out.data(), map.sbx_entries);
    for (uint32_t id = 0; id < map.sbx_entries; ++id) {
      const Range* range = nullptr;
      for (const Range& r : map.ranges) {
        if (id >= r.first && id <= r.last) {
          range = &r;
        }
      }
      const int64_t from = range ? int64_t(id) + range->offset : -1;
      if (from < 0 || uint64_t(from) >= count || size_t(from + 2) * 16 > toc.size()) {
        error = "the map doesn't cover id " + std::to_string(id);
        return false;
      }
      std::memcpy(out.data() + size_t(id + 1) * 16, toc.data() + size_t(from + 1) * 16, 16);
    }
    toc = std::move(out);
    return true;
  }
  error = "a TOC of " + std::to_string(count) + " entries, and no map for it";
  return false;
}

}  // namespace game::toc_remap
