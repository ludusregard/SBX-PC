// The game's text font (BUILD 22656). The glyph coordinates come from the
// sheet's size at the table's cell size, and the cell size also sets the size on
// screen, so a larger sheet (an exact multiple, or one with an SBXF) is given its
// size divided by the scale. See docs/game_data.md.

#include "base/log.h"
#include "base/settings.h"
#include "game/data_file.h"
#include "game/strings.h"
#include "guest.h"
#include "renderer/renderer.h"


#include <bit>

SBX_SETTING_DECLARE(bool, log_patch_loads);  // hooks/patch_loader.cpp

namespace {

// The original sheet's size.
constexpr uint32_t kSheetWidth = 576;
constexpr uint32_t kSheetHeight = 928;

// Offsets in the font's description.
constexpr uint32_t kTableHeader = 0;
constexpr uint32_t kTexture = 12;
constexpr uint32_t kTextureWidth = 16;
constexpr uint32_t kTextureHeight = 20;

// The fetch constant's place in a texture header.
constexpr uint32_t kTextureFetch = 0x1C;

// SBXF, big-endian, layout in docs/game_data.md (font_upscale's layout.rs).
constexpr uint32_t kSbxfMagic = 0x53425846;  // "SBXF"
constexpr uint32_t kSbxfDistanceField = 1;
constexpr uint32_t kSbxfGlow = 2;

struct Sbxf {
  uint32_t flags = 0, cell_pixels = 0, columns = 0, rows = 0;
  float spread = 0, glow_strength = 0, glow_radius = 0;
};

// A container's u32 (little-endian, as the archive's containers are).
uint32_t LoadLE32(uint8_t* base, uint32_t address) {
  return std::byteswap(guest::LoadU32(base, address));
}

// The SBXF is the container's third file, which the game doesn't read.
bool ReadSbxf(uint8_t* base, uint32_t container, Sbxf& out) {
  if (container == 0 || LoadLE32(base, container) != 3) {
    return false;
  }
  const uint32_t at = container + LoadLE32(base, container + 12);
  const uint32_t version = guest::LoadU32(base, at + 4);
  if (guest::LoadU32(base, at) != kSbxfMagic || version < 1 || version > 2) {
    return false;
  }
  out.flags = guest::LoadU32(base, at + 8);
  out.cell_pixels = guest::LoadU32(base, at + 12);
  out.spread = std::bit_cast<float>(guest::LoadU32(base, at + 16));
  out.columns = guest::LoadU32(base, at + 20);
  out.rows = guest::LoadU32(base, at + 24);
  if (version >= 2 && (out.flags & kSbxfGlow) != 0) {
    out.glow_strength = std::bit_cast<float>(guest::LoadU32(base, at + 28));
    out.glow_radius = std::bit_cast<float>(guest::LoadU32(base, at + 32));
  }
  return true;
}

}  // namespace

// Font::LoadSheet (sub_82109280): r3 the font, r4 the container, r6 the
// description (+16/+20 the texture's width and height, from sub_822A3160).
extern "C" GUEST_FUNC(sub_82109280) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  const uint32_t container = ctx.r4.u32;
  const uint32_t description = ctx.r6.u32;
  game::FontLoadSheet(g, guest::At<game::DataFile>(container),
                      guest::At<game::FontPage>(description));

  const uint32_t width = guest::LoadU32(base, description + kTextureWidth);
  const uint32_t height = guest::LoadU32(base, description + kTextureHeight);

  Sbxf sbxf;
  if (ReadSbxf(base, container, sbxf)) {
    const uint32_t header = guest::LoadU32(base, description + kTableHeader);
    const uint32_t cell = guest::LoadU16(base, header);
    const uint32_t scale = cell != 0 && sbxf.cell_pixels % cell == 0 ? sbxf.cell_pixels / cell : 0;
    if (scale == 0 || width % scale != 0 || height % scale != 0) {
      SBX_LOG_WARN("font: SBXF's {}-pixel cells don't fit the table's {} on a {}x{} sheet; left as "
                   "loaded",
                   sbxf.cell_pixels, cell, width, height);
      return;
    }
    guest::StoreU32(base, description + kTextureWidth, width / scale);
    guest::StoreU32(base, description + kTextureHeight, height / scale);
    const bool distance_field = (sbxf.flags & kSbxfDistanceField) != 0;
    if (distance_field) {
      const uint32_t texture = guest::LoadU32(base, description + kTexture);
      const uint32_t base_address = guest::LoadU32(base, texture + kTextureFetch + 4) & 0xFFFFF000u;
      renderer::Renderer_SetDistanceFieldFont(base_address, sbxf.spread, sbxf.glow_strength,
                                              sbxf.glow_radius);
    }
    if (distance_field) {
      SBX_LOG_INFO_IF(log_patch_loads,
                      "font: sheet is {}x{}, {}x{} cells of {} ({}x), a distance field (spread {}, "
                      "glow {} over {}); glyphs mapped as on {}x{}",
                      width, height, sbxf.columns, sbxf.rows, sbxf.cell_pixels, scale, sbxf.spread,
                      sbxf.glow_strength, sbxf.glow_radius, width / scale, height / scale);
    } else {
      SBX_LOG_INFO_IF(log_patch_loads,
                      "font: sheet is {}x{}, {}x{} cells of {} ({}x); glyphs mapped as on {}x{}", width,
                      height, sbxf.columns, sbxf.rows, sbxf.cell_pixels, scale, width / scale,
                      height / scale);
    }
    return;
  }

  if (width == kSheetWidth && height == kSheetHeight) {
    return;
  }
  const uint32_t scale = width / kSheetWidth;
  if (scale < 2 || width != kSheetWidth * scale || height != kSheetHeight * scale) {
    SBX_LOG_INFO("font: sheet is {}x{}, not a multiple of {}x{}; left as loaded", width, height,
                 kSheetWidth, kSheetHeight);
    return;
  }
  guest::StoreU32(base, description + kTextureWidth, kSheetWidth);
  guest::StoreU32(base, description + kTextureHeight, kSheetHeight);
  SBX_LOG_INFO_IF(log_patch_loads,
                  "font: sheet is {}x{} ({}x); glyphs mapped as on {}x{}", width, height, scale,
                  kSheetWidth, kSheetHeight);
}
