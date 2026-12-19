// Textures the host makes for game textures, drawn in place of the guest's
// data like the texture library's redraws (replaced_textures.h), but made in
// memory and compressed to BC7 on a worker thread: the vinyl sheet
// (game/vinyl_sheet.cpp). Until one is ready, and once its game texture's
// data no longer matches, the game texture is drawn.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "renderer/replaced_textures.h"

namespace renderer::host_textures {

// The game texture a host texture stands in for.
struct GameTexture {
  uint32_t address = 0;  // its data: a page-aligned guest address in physical memory
  uint32_t format = 0;   // the fetch constant's texture format
  uint32_t width = 0, height = 0;
  // A hash (base::Hash64) of its first data_size bytes, which guest memory
  // must still hold.
  uint32_t data_size = 0;
  uint64_t data_hash = 0;
};

// What is drawn: RGBA bytes (R first, rows packed), each side a multiple of
// 4. Mips are made by halving while the width is above smallest_width.
struct Source {
  uint32_t width = 0, height = 0;
  std::vector<uint8_t> pixels;
  uint32_t smallest_width = 0;
};

// Any thread. Compresses the source to BC7 on a worker thread, then draws it
// for the game texture. Replaces what was submitted for the same address.
void Submit(const GameTexture& texture, Source source, std::string name);

// Any thread. The game texture at the address is gone: its host texture is
// dropped (a compression still running for it is dropped when it ends).
void Forget(uint32_t address);

// Render thread (the texture cache). The host texture for the fetch constant
// whose game texture matches it (with base, its data is checked; without,
// only its address, format and size), or null.
std::shared_ptr<const replaced::Entry> Match(uint8_t* base, const uint32_t fetch[6]);
// The image of an entry Match answered; null for any other entry.
std::shared_ptr<const replaced::Image> ImageOf(const replaced::Entry& entry);
// Pages whose host texture was made or dropped since the last call.
std::vector<uint32_t> TakeChanged();
// Bumped with each change.
uint64_t Generation();

}  // namespace renderer::host_textures
