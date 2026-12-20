// Texture library: loose DDS redraws drawn in place of the game's textures, by
// content hash or by archive id and texture number. See docs/game_data.md.

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace guest {
struct Guest;
}
namespace game {
struct XPR;
}

namespace texture_library {

// Each 2D texture's content hash, of the XPR2 as stored (big-endian, from the
// magic). Must match sbxr's ui-catalog.
struct Hashed {
  uint32_t record = 0;
  uint64_t hash = 0;
};
std::vector<Hashed> ContentHashes(const uint8_t* xpr, size_t size);

// A data root's TOCs, read in order. A redraw under a folder named SDF (from
// `root`) is a distance field.
struct Source {
  std::filesystem::path root;
  std::string label;
  std::vector<std::filesystem::path> tocs;
};

// At Archive::Init. The first line for a hash or texture wins, in `sources` order.
void Scan(const std::vector<Source>& sources);

// The ids the TOCs name, for Prepare.
std::vector<uint32_t> Ids();

// At Archive::Init, once per id: `base` is the file the id is served from.
// Returns the file to serve instead when textures are added (the archive
// serves it from memory), else nothing.
std::vector<uint8_t> Prepare(uint32_t id, const std::vector<uint8_t>& base,
                             const std::string& base_label);

// address >> 12, as the GPU sees it.
uint32_t PhysicalPage(uint32_t address);

// XPR::Create (sub_8257C880) with the library's replacements: the file's
// textures hashed before the game relocates them, and registered after.
// Returns XPR::Create's answer (0, or E_FAIL when the file isn't an XPR2).
uint32_t CreateXpr(guest::Guest& g, game::XPR* xpr, uint32_t file);

}  // namespace texture_library
