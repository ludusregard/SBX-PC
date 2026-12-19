// Names for --shader_id_view: what a draw's material is, from its pixel
// shader (the kind) and its textures' names in the game's packs, and the
// PATCH_DATA or mod file drawn in place of one.

#pragma once

#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

#include "renderer/replaced_textures.h"

namespace renderer::material_names {

struct Texture {
  uint32_t format = 0, width = 0, height = 0;
  std::string name;
};

struct Registry {
  std::mutex mutex;
  std::unordered_map<uint32_t, Texture> by_page;  // physical >> 12
};
inline Registry& Names() {
  static Registry registry;
  return registry;
}

// Any thread. A texture of a pack the game loaded (hooks/texture_library.cpp),
// in place of what was at its page.
inline void Register(uint32_t page, uint32_t format, uint32_t width, uint32_t height,
                     const std::string& name) {
  Texture texture{format, width, height, name};
  for (char& c : texture.name) {
    if (uint8_t(c) < 0x20 || uint8_t(c) > 0x7E) {
      c = '?';  // Shift-JIS: the legend's font is ASCII
    }
  }
  Registry& names = Names();
  std::lock_guard lock(names.mutex);
  names.by_page[page] = std::move(texture);
}

// The name of the texture in a fetch constant; empty for one no pack gave
// (a render target, the vinyl sheet).
inline std::string NameOf(const uint32_t fetch[6]) {
  uint32_t page, format, width, height;
  if (!replaced::GameTexture(fetch, page, format, width, height)) {
    return {};
  }
  Registry& names = Names();
  std::lock_guard lock(names.mutex);
  auto it = names.by_page.find(page);
  if (it == names.by_page.end() || it->second.format != format || it->second.width != width ||
      it->second.height != height) {
    return {};
  }
  return it->second.name;
}

// What a material pixel shader is used for, by microcode hash, with the
// game's shared pair where it has one; null for another shader.
inline const char* KindOf(uint64_t pixel_shader) {
  struct Kind {
    uint64_t hash;
    const char* name;
  };
  static constexpr Kind kKinds[] = {
      // Cars, wheels and traffic.
      {0xA3888CA6DC7CAAAAull, "paint (1000)"},
      {0x375EE1E85E22C6A3ull, "paint or bare part (1001)"},
      {0x0E7B2A6B2E322308ull, "glass (1002)"},
      {0x0B0CB89AB60BE5C7ull, "trim (1003)"},
      {0xBDEC67D7B4DF91A1ull, "matte"},
      {0x72DE42674BE25160ull, "glossy"},
      {0x7D284F3081040B09ull, "glossy, brake"},
      {0xBD9BB201950E597Dull, "glossy, UV 2"},
      {0xE879BF6541C75A18ull, "glossy"},
      {0x9545946DCF6DAA68ull, "matte, UV 2"},
      {0x9C3EB0925F0E75E8ull, "matte"},
      {0x081DC50B5AC61E86ull, "matte"},
      {0xADC9112A32A92816ull, "flat color"},
      {0x4D4E75047AD3113Cull, "flat color"},
      {0x503D67F05D6DAA03ull, "flat color, glossy"},
      {0xD44A670FAC1645E2ull, "flat color, glossy"},
      {0xB2B10AE1E0E9FE13ull, "rim, flat color"},
      {0x76DEE068496E05C1ull, "rim"},
      {0x919CB09ADFA6FA77ull, "chrome or gloss black"},
      {0x7ECFFC514C780F01ull, "gloss, reflective"},
      {0xF3C0D4132DB33EFEull, "glow"},
      {0xB0F0ACD4B7AFFEC8ull, "glow"},
      {0x806BEF915614FFDBull, "flat, unlit"},
      {0xB4CDFEA09B540BC3ull, "bump map only"},
      // The course.
      {0x92355BEBF0E0C743ull, "course (2000)"},
      {0x197CCCA2D2748351ull, "course, lamp glow (2001)"},
      {0x959EB72BB94E0226ull, "course, grime (2002)"},
      {0xB9876682F784223Bull, "course, two layers (2003)"},
      {0x1D294C09E07EEED7ull, "windows (2005)"},
      {0xBCE303B3AB695944ull, "course, headlights (2007)"},
      {0xD81F95EF99CDCE7Aull, "course, headlights, lamp glow (2008)"},
      {0xFB2B0F39180042D3ull, "course, headlights, grime (2009)"},
      {0xA38DF64E59CB943Cull, "course, bump (2014)"},
      {0x4C302AE01D306FF7ull, "course, bump, lamp glow (2015)"},
      {0xF1E007F29B8A84AEull, "course, bump, grime (2016)"},
      {0xF785BBAF1CB0FC6Dull, "windows, reflective (2025)"},
      {0xBEBB1AEC84FE7D2Full, "clear panel (2027)"},
      {0x7436AD1E3A817843ull, "minimap"},
  };
  for (const Kind& kind : kKinds) {
    if (kind.hash == pixel_shader) {
      return kind.name;
    }
  }
  return nullptr;
}

// Where a redraw is from: "PATCH_DATA: name.dds", or "<mod>: name.dds" for a
// file in ADDON_DATA/<mod>.
inline std::string OriginOf(const std::filesystem::path& file) {
  std::string from;
  for (auto part = file.begin(); part != file.end(); ++part) {
    std::string upper = part->generic_string();
    for (char& c : upper) {
      c = char(std::toupper(uint8_t(c)));
    }
    if (upper == "PATCH_DATA") {
      from = upper;
    } else if (upper == "ADDON_DATA" && std::next(part) != file.end()) {
      from = std::next(part)->generic_string();
    }
  }
  const std::string name = file.filename().generic_string();
  return from.empty() ? name : from + ": " + name;
}

struct Material {
  std::string name;    // "trim (1003): sky34_ex"
  std::string origin;  // the first texture's redraw, if any: "PATCH_DATA: sky34_ex.dds"
};

// `fetches`: the fetch constants of the material's textures the shader reads
// (samplers 0 to 2), null for the rest.
inline Material Describe(uint8_t* base, uint64_t pixel_shader,
                         const std::array<const uint32_t*, 3>& fetches) {
  Material material;
  const char* kind = KindOf(pixel_shader);
  material.name = kind ? kind : pixel_shader ? "other" : "no pixel shader";
  bool first = true;
  for (const uint32_t* fetch : fetches) {
    if (!fetch) {
      continue;
    }
    if (material.origin.empty()) {
      if (auto redraw = replaced::Match(base, fetch)) {
        material.origin = OriginOf(redraw->file);
      }
    }
    const std::string name = NameOf(fetch);
    // A bump map goes with its color texture's name.
    if (name.empty() || (!first && name.ends_with("_nml"))) {
      continue;
    }
    material.name += (first ? ": " : " + ") + name;
    first = false;
  }
  return material;
}

}  // namespace renderer::material_names
