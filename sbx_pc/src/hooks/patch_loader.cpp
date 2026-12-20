// Patch loader: at Archive::Init (sub_8209E348) it puts together what the
// overlay serves (hooks/overlay.h): PATCH_DATA's files, then each loaded mod
// package's (hooks/packages.h) in load order, then the chosen language's
// (hooks/languages.h), and the texture library's redraws from the same
// folders; then the packages' new files and text (hooks/new_content.h). See docs/game_data.md, "Patch data", and docs/modding.md.

#include "hooks/patch_loader.h"
#include "base/log.h"
#include "base/settings.h"

#include "game/archive.h"
#include "game/part_catalog.h"
#include "guest.h"
#include "hooks/languages.h"
#include "hooks/new_content.h"
#include "hooks/overlay.h"
#include "hooks/packages.h"
#include "hooks/texture_library.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

SBX_SETTING_BOOL(patches, true, "Game", "Patches",
                 "PATCH_DATA, the languages and fonts, and their texture redraws.", sbx::kRestart);
SBX_SETTING_BOOL(log_patch_loads, false, "Logging", "Mods", "Patched and language files loaded.");
SBX_SETTING_BOOL(loose_data, true, "Game", "Patches",
                 "The unpacked game data in DATA/BUILD and DATA/BUILD_CRS (the launcher's Unpack): served "
                 "over the packed archives.",
                 sbx::kRestart);

namespace {

std::filesystem::path g_game_data_root;
// The files served, for FileOf. Set in InitArchive.
std::vector<overlay::File> g_served;

std::string Shown(std::string path) {
  std::replace(path.begin(), path.end(), '\\', '/');
  return path;
}

// Each texture library id is prepared on the file it's served from. One with
// added textures gets a rebuilt XPR2 served from memory; its `files` entry is
// a path no file has, which the native loader serves.
void PrepareTextureLibrary(std::vector<overlay::File>& files) {
  const std::vector<uint32_t> ids = texture_library::Ids();
  if (ids.empty()) {
    return;
  }
  for (uint32_t id : ids) {
    auto own = std::find_if(files.begin(), files.end(), [&](const overlay::File& f) { return f.id == id; });
    std::vector<uint8_t> bytes;
    std::string label;
    if (own != files.end()) {
      std::ifstream in(overlay::OnDisk(g_game_data_root, own->path), std::ios::binary);
      bytes.assign(std::istreambuf_iterator<char>(in), {});
      label = Shown(own->path);
      if (!in && !in.eof()) {
        SBX_LOG_WARN("texture library: id {}: can't read {}; its texture library lines aren't used",
                     id, label);
        continue;
      }
    } else {
      std::string error;
      if (!game::ReadOriginal(id, bytes, error)) {
        SBX_LOG_WARN("texture library: id {}: the .DAT's can't be read ({}); its texture library "
                     "lines aren't used",
                     id, error);
        continue;
      }
      label = "the .DAT's";
    }
    std::vector<uint8_t> made = texture_library::Prepare(id, bytes, label);
    if (made.empty()) {
      continue;
    }
    char name[64];
    std::snprintf(name, sizeof(name), "ADDON_DATA\\TEXTURE_LIBRARY\\%08u.xpr", id);
    overlay::File served{id, uint32_t(made.size()), name, own != files.end() ? own->source : "texture library"};
    game::ServeFromHost(id, std::make_shared<const std::vector<uint8_t>>(std::move(made)));
    SBX_LOG_INFO("texture library: id {}: {} with its added textures ({} bytes), from memory", id,
                 label, served.size);
    if (own != files.end()) {
      *own = std::move(served);
    } else {
      files.push_back(std::move(served));
    }
  }
}

}  // namespace

namespace patch_loader {

void SetGameDataRoot(const std::filesystem::path& root) { g_game_data_root = root; }

std::filesystem::path GameDataRoot() { return g_game_data_root; }

std::filesystem::path FileOf(uint32_t id) {
  for (const overlay::File& f : g_served) {
    if (f.id == id) {
      const std::filesystem::path file = overlay::OnDisk(g_game_data_root, f.path);
      std::error_code ec;
      return std::filesystem::is_regular_file(file, ec) ? file : std::filesystem::path{};
    }
  }
  return {};
}

std::vector<Language> Languages() { return languages::List(); }

std::string ActiveLanguage() { return languages::Active(); }

}  // namespace patch_loader

void patch_loader::InitArchive(guest::Guest& g, uint32_t worker_pool, uint32_t bytes) {
  game::ArchiveInit(g, worker_pool, bytes);
  if (g_game_data_root.empty()) {
    return;
  }
  // The layers in load order, and the texture library's sources in priority
  // order (the first line for a texture wins): the language's, the fonts',
  // the packages' (last loaded first), PATCH_DATA's. DATA's unpacked tree
  // is the stock data: under every layer, with no texture library lines.
  std::vector<overlay::Layer> layers;
  std::vector<texture_library::Source> redraws;
  launcher::overlay::FolderScan stock_build, stock_build_crs;
  if (SBX_GET(loose_data)) {
    std::string guest, guest_crs;
    stock_build = overlay::ScanStockData(g_game_data_root, false, guest);
    stock_build_crs = overlay::ScanStockData(g_game_data_root, true, guest_crs);
    if (!stock_build.files.empty() || !stock_build_crs.files.empty()) {
      layers.push_back({"DATA", &stock_build, &stock_build_crs, guest, guest_crs, false});
    }
  }
  launcher::overlay::FolderScan patch_build, patch_build_crs;
  texture_library::Source patch_redraws[2];
  if (SBX_GET(patches)) {
    std::string guest, guest_crs;
    patch_build =
        overlay::ScanPatchData(g_game_data_root, false, patch_redraws[0].root, patch_redraws[0].label, guest);
    patch_build_crs =
        overlay::ScanPatchData(g_game_data_root, true, patch_redraws[1].root, patch_redraws[1].label, guest_crs);
    patch_redraws[0].tocs = patch_build.tocs;
    patch_redraws[1].tocs = patch_build_crs.tocs;
    layers.push_back({"PATCH_DATA", &patch_build, &patch_build_crs, guest, guest_crs, false});
  }
  const launcher::mods::ModSet& set = packages::Prepare(g_game_data_root);
  std::vector<texture_library::Source> package_redraws;
  for (size_t index : set.order) {
    const launcher::mods::Package& p = set.packages[index];
    layers.push_back({p.manifest.id, &p.build, &p.build_crs, p.build_guest, p.build_crs_guest, true});
    if (!p.build_crs.tocs.empty()) {
      package_redraws.push_back({p.build_crs_dir, "ADDON_DATA/" + p.folder_name + "/" + p.manifest.build_crs,
                                 p.build_crs.tocs});
    }
    if (!p.build.tocs.empty()) {
      package_redraws.push_back({p.build_dir, "ADDON_DATA/" + p.folder_name + "/" + p.manifest.build, p.build.tocs});
    }
  }
  std::vector<overlay::File> files = overlay::Collect(layers);
  if (SBX_GET(patches)) {
    languages::Apply(g_game_data_root, files, redraws);
  }
  redraws.insert(redraws.end(), package_redraws.rbegin(), package_redraws.rend());
  if (SBX_GET(patches)) {
    redraws.push_back(std::move(patch_redraws[0]));
    redraws.push_back(std::move(patch_redraws[1]));
  }
  texture_library::Scan(redraws);
  game::part_catalog::AddBrandLogos();
  PrepareTextureLibrary(files);
  new_content::Prepare(g, set, languages::Active(), files);
  packages::HashGameplayArchive(g_game_data_root, files);
  g_served = files;
  overlay::Apply(g, files);
}

// Archive::Init (sub_8209E348): reads both TOCs, then the overrides are applied.
extern "C" GUEST_FUNC(sub_8209E348) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  patch_loader::InitArchive(g, ctx.r3.u32, ctx.r4.u32);
}

uint32_t patch_loader::FindLooseFile(uint32_t id) {
  if (const uint32_t path = overlay::FindLooseFile(id)) {
    return path;
  }
  return game::FindLooseFile(id);
}

// Archive::FindLooseFile (sub_8209D9F8): an override's path first, else the game's.
extern "C" GUEST_FUNC(sub_8209D9F8) {
  ctx.r3.u64 = patch_loader::FindLooseFile(ctx.r3.u32);
}
