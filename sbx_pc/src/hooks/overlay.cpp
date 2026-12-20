// The overlay: archive entries from loose files (see overlay.h).

#include "hooks/overlay.h"

#include "base/launch.h"
#include "base/log.h"
#include "base/settings.h"
#include "guest.h"
#include "game/archive.h"
#include "game/memory.h"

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

launcher::overlay::FolderScan ScanPatchData(const std::filesystem::path& data_root, bool crs,
                                            std::filesystem::path& dir, std::string& label) {
  const std::string folder = crs ? "BUILD_CRS" : "BUILD";
  dir = sbx::launch::LayerParent(data_root, "PATCH_DATA") / "PATCH_DATA" / "BUILD" / "TXR" / folder;
  label = "PATCH_DATA/BUILD/TXR/" + folder;
  launcher::overlay::FolderScan scan = launcher::overlay::ScanArchiveFolder(dir, folder, label, crs);
  for (const std::string& w : scan.warnings) {
    SBX_LOG_WARN("overlay: {}", w);
  }
  if (!scan.files.empty()) {
    SBX_LOG_INFO("overlay: {}: {} files ({} by their TOCs, {} by their names)", label, scan.files.size(),
                 scan.by_toc, scan.files.size() - scan.by_toc);
  }
  return scan;
}

std::vector<File> Collect(const std::vector<Layer>& layers) {
  std::map<uint32_t, File> by_id;
  for (const Layer& layer : layers) {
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
        if (layer.package && it->second.source != "PATCH_DATA") {
          SBX_LOG_WARN("overlay: conflict: id {}: {} ({}) over {} ({})", f.id, layer.name, Shown(file.path),
                       it->second.source, Shown(it->second.path));
        } else {
          SBX_LOG_INFO("overlay: id {}: {} ({}) over {} ({})", f.id, layer.name, Shown(file.path), it->second.source,
                       Shown(it->second.path));
        }
        it->second = std::move(file);
      }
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
  // Guest copies of the paths for FindLooseFile to return, from the game's
  // operator new (sub_8258C000). Never freed: queued loads keep the pointer.
  uint32_t total = 0;
  for (const File& f : files) {
    total += uint32_t(f.path.size()) + 1;
  }
  uint32_t strings = game::memory::OperatorNew(g, total);
  if (strings == 0) {
    SBX_LOG_ERROR("overlay: couldn't allocate {} bytes for the paths; no files served", total);
    return;
  }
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
