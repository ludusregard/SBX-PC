// The overlay: archive entries from loose files (see overlay.h).

#include "hooks/overlay.h"

#include "base/launch.h"
#include "base/log.h"
#include "base/settings.h"
#include "guest.h"
#include "game/archive.h"
#include "game/memory.h"
#include "launcher/loose_data.h"
#include "launcher/paths.h"
#include "system/content_arena.h"

#include <algorithm>
#include <map>
#include <unordered_map>

SBX_SETTING_DECLARE(bool, log_patch_loads);  // hooks/patch_loader.cpp

namespace overlay {

namespace {


struct Served {
  File file;
  uint32_t guest_path = 0;
};

// Archive id -> its file. Filled once in Archive::Init, read-only after.
std::unordered_map<uint32_t, Served> g_served;

std::string Shown(std::string path) {
  std::replace(path.begin(), path.end(), '\\', '/');
  return path;
}

}  // namespace

namespace {

launcher::overlay::FolderScan Scan(const std::filesystem::path& dir, bool crs, const std::string& label) {
  const std::string master = crs ? "BUILD_CRS" : "BUILD";
  launcher::overlay::FolderScan scan = launcher::overlay::ScanArchiveFolder(dir, master, label, crs);
  for (const std::string& w : scan.warnings) {
    SBX_LOG_WARN("overlay: {}", w);
  }
  if (!scan.files.empty()) {
    SBX_LOG_INFO("overlay: {}: {} files from {} TOCs ({} by their TOCs, {} by their names)", label,
                 scan.files.size(), scan.tocs.size(), scan.by_toc, scan.files.size() - scan.by_toc);
  }
  return scan;
}

}  // namespace

launcher::overlay::FolderScan ScanPatchData(const std::filesystem::path& data_root, bool crs,
                                            std::filesystem::path& dir, std::string& label, std::string& guest) {
  const std::string folder = crs ? "BUILD_CRS" : "BUILD";
  bool old = false;
  dir = launcher::loose::PatchFolder(sbx::launch::LayerParent(data_root, "PATCH_DATA") / "PATCH_DATA", crs, &old);
  label = old ? "PATCH_DATA/BUILD/TXR/" + folder : "PATCH_DATA/" + folder;
  guest = old ? "PATCH_DATA\\BUILD\\TXR\\" + folder : "PATCH_DATA\\" + folder;
  static bool told = false;
  if (old && !told) {
    told = true;
    SBX_LOG_INFO("overlay: PATCH_DATA has the old layout (BUILD/TXR/BUILD, BUILD/TXR/BUILD_CRS); its folders "
                 "move to PATCH_DATA/BUILD and PATCH_DATA/BUILD_CRS (docs/loose_layout.md)");
  }
  return Scan(dir, crs, label);
}

launcher::overlay::FolderScan ScanStockData(const std::filesystem::path& data_root, bool crs, std::string& guest) {
  const std::string folder = crs ? "BUILD_CRS" : "BUILD";
  guest = "DATA\\" + folder;
  const std::filesystem::path dir = launcher::loose::LooseFolder(data_root, crs);
  std::error_code ec;
  if (!std::filesystem::is_regular_file(dir / launcher::PathFromUtf8(launcher::loose::kListFile), ec)) {
    return {};
  }
  if (crs) {
    // Unpacked from SBX's course archive: not while another disc's is the course source.
    const std::string name =
        game::CourseFile(data_root / "DATA" / "BUILD" / "TXR", "BUILD_CRS.DAT").filename().string();
    if (name.starts_with("ITC_")) {
      SBX_LOG_INFO("overlay: DATA/BUILD_CRS (unpacked) isn't used: the courses come from {}", name);
      return {};
    }
  }
  return Scan(dir, crs, "DATA/" + folder);
}

std::vector<File> Collect(const std::vector<Layer>& layers) {
  std::map<uint32_t, File> by_id;
  for (const Layer& layer : layers) {
    std::map<std::string, size_t> over;  // the layers this one takes ids over from, with a count
    const std::pair<const launcher::overlay::FolderScan*, const std::string*> folders[] = {
        {layer.build, &layer.build_guest}, {layer.build_crs, &layer.build_crs_guest}};
    for (const auto& [scan, guest] : folders) {
      if (!scan) {
        continue;
      }
      for (const launcher::overlay::ArchiveFile& f : scan->files) {
        File file{f.id, f.size, *guest + "\\" + f.relative, layer.name};
        auto [it, first] = by_id.try_emplace(f.id, file);
        if (first) {
          continue;
        }
        if (layer.package && it->second.source != "PATCH_DATA" && it->second.source != "DATA") {
          SBX_LOG_WARN("overlay: conflict: id {}: {} ({}) over {} ({})", f.id, layer.name, Shown(file.path),
                       it->second.source, Shown(it->second.path));
        } else {
          ++over[it->second.source];
          SBX_LOG_INFO_IF(log_patch_loads, "overlay: id {}: {} ({}) over {} ({})", f.id, layer.name,
                          Shown(file.path), it->second.source, Shown(it->second.path));
        }
        it->second = std::move(file);
      }
    }
    for (const auto& [source, count] : over) {
      SBX_LOG_INFO("overlay: {}: {} ids over {}'s", layer.name, count, source);
    }
  }
  std::vector<File> files;
  for (auto& [id, file] : by_id) {
    files.push_back(std::move(file));
  }
  return files;
}

std::filesystem::path OnDisk(const std::filesystem::path& data_root, const std::string& path) {
  // The first part is the layer (PATCH_DATA, ADDON_DATA), which may be outside the assets.
  const std::string layer = path.substr(0, path.find('\\'));
  std::filesystem::path out = sbx::launch::LayerParent(data_root, layer);
  size_t start = 0;
  while (start <= path.size()) {
    const size_t end = std::min(path.find('\\', start), path.size());
    out /= path.substr(start, end - start);
    start = end + 1;
  }
  return out;
}

void Apply(guest::Guest& g, const std::vector<File>& files) {
  if (files.empty()) {
    return;
  }
  uint8_t* base = g.base;
  // Guest copies of the paths for FindLooseFile to return, in the content
  // arena (a full unpacked tree's are about 600 KB), else from the game's
  // operator new (sub_8258C000). Never freed: queued loads keep the pointer.
  uint32_t total = 0;
  for (const File& f : files) {
    total += uint32_t(f.path.size()) + 1;
  }
  uint32_t strings = sbx::content_arena::AllocateLate(total);
  if (strings == 0) {
    strings = game::memory::OperatorNew(g, total);
  }
  if (strings == 0) {
    SBX_LOG_ERROR("overlay: couldn't allocate {} bytes for the paths; no files served", total);
    return;
  }
  SBX_LOG_INFO("overlay: {} files served ({} bytes of paths at {:08X})", files.size(), total, strings);
  for (const File& f : files) {
    Served served{f, strings};
    for (char c : f.path) {
      guest::StoreU8(base, strings++, uint8_t(c));
    }
    guest::StoreU8(base, strings++, 0);

    game::TocEntry* entry = game::ArchiveEntry(f.id);
    if (entry == nullptr) {
      SBX_LOG_ERROR("overlay: id {} ({}) has no TOC entry; not served", f.id, f.path);
      continue;
    }
    const uint32_t stored = entry->stored_size;
    const uint32_t unpacked = entry->unpacked_size;
    entry->start_sector = 0;   // A loose file,
    entry->stored_size = f.size;
    entry->unpacked_size = 0;  // stored as is.

    SBX_LOG_INFO_IF(log_patch_loads, "overlay: id {} from {} ({} bytes; was {} stored, {} unpacked)", f.id, f.path,
                    f.size, stored, unpacked);
    g_served.emplace(f.id, std::move(served));
  }
}

uint32_t FindLooseFile(uint32_t id) {
  const auto it = g_served.find(id);
  if (it == g_served.end()) {
    return 0;
  }
  SBX_LOG_INFO_IF(log_patch_loads, "overlay: loading id {} from {}", id, it->second.file.path);
  return it->second.guest_path;
}

}  // namespace overlay
