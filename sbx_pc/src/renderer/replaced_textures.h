// The texture library's redraws: loose DDS files the texture cache uploads
// in place of the game's guest data. The game still loads its own XPR2;
// XPR::Create's wrapper (src/hooks/texture_library.cpp) registers its
// textures. See docs/game_data.md.

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "renderer/gpu/gpu.h"

namespace renderer::replaced {

// Levels of packed block rows.
struct Image {
  gpu::Format format = gpu::Format::kUndefined;
  uint32_t block_width = 1, block_height = 1, bytes_per_block = 4;
  uint32_t width = 0, height = 0, levels = 1;
  std::vector<uint8_t> data;
  std::vector<size_t> level_offsets, level_sizes;
};

// A game texture in guest memory and the redraw drawn for it.
struct Entry {
  // From the fetch constant after XPR::Create. page: physical >> 12.
  // data_hash: of the first hash_size bytes (at most 4 KiB), which guest
  // memory must match.
  uint32_t page = 0, guest_format = 0, width = 0, height = 0;
  uint64_t data_hash = 0;
  uint32_t hash_size = 0;
  // The DDS: `size` bytes at `offset` (0: the whole file).
  std::filesystem::path file;
  uint64_t offset = 0, size = 0;
  uint32_t full_width = 0, full_height = 0, levels = 1;
  std::string name;
  // An SDF folder entry: alpha is the edge distance, 0.5 on the edge and 1
  // `spread` DDS pixels inside. Drawn in sprite mode 3
  // (shaders/boot/ui_sdf.glsl); the glow falls to 1/e every glow_radius pixels.
  // spread 0: a plain texture.
  float spread = 0, glow_strength = 0, glow_radius = 0;
};

// --patches or --mods, read once (each also leaves out its own redraws).
bool Enabled();

// False if it isn't a DDS this reads.
bool ReadHeader(const std::filesystem::path& file, uint64_t offset, uint64_t size,
                uint32_t& width, uint32_t& height, uint32_t& levels, std::string& error);

// From host-order fetch words. False if not a 2D texture with a base level.
bool GameTexture(const uint32_t fetch[6], uint32_t& page, uint32_t& format, uint32_t& width,
             uint32_t& height);

// Entry::data_hash, of bytes or of guest memory at a page.
uint64_t HashData(const uint8_t* data, uint32_t size);
uint64_t HashGuest(uint8_t* base, uint32_t page, uint32_t size);

// Any thread. Replaces what was registered at its page.
void Register(Entry entry);
// Any thread. Drops what was registered at these pages.
void Unregister(const std::vector<uint32_t>& pages);
// Any thread. Pages whose redraw was swapped (units changed): textures made
// at them or drawn from their entries are made again, redraws included.
void MarkSwapped(const std::vector<uint32_t>& pages);
// Render thread. The pages marked swapped since the last call.
std::vector<uint32_t> TakeSwapped();

// The nearest registered entry of the fetch constant's format and size
// whose data hash matches guest memory. Null with mods off.
std::shared_ptr<const Entry> Match(uint8_t* base, const uint32_t fetch[6]);

// Read once and kept while a texture uses it. Null (logged once) on error.
std::shared_ptr<const Image> Load(const Entry& entry);

// Render thread. Pages registered since the last call, whose cached
// textures are made again.
std::vector<uint32_t> TakeRegistered();

// mode | glow << 32. mode: 3 | spread in 1/256 px << 8. glow: strength in
// 1/255 | radius in 1/256 px << 8. Same layout as the font's (passes*.cpp).
// 0 for a plain entry.
uint64_t SpriteWords(const Entry& entry);

// Draws look up SDF entries only when one is registered.
bool HasDistanceFields();

// Bumped by each registration and by mods turning on or off.
uint64_t Generation();

// TSPEFFECT textures (TOC 71: tire smoke, backfire, rival icon, particles),
// by page. Draws sampling one write to the AO's light target so the AO
// isn't drawn over them. Any thread.
void SetEffectPage(uint32_t page, bool effect);
bool IsEffectPage(uint32_t page);

}  // namespace renderer::replaced
