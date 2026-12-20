// The graphics library's resource calls that resource_hooks.cpp answers
// itself (the rest are renderer::device's, device_resources.h).

#pragma once

#include "renderer/device_resources.h"

#include <cstdint>

namespace renderer::device {

// Device::CreateTexture: the pool is unused. A type no texture of the game
// has stops the game.
uint32_t CreateTextureOfType(guest::Guest& g, uint32_t width, uint32_t height, uint32_t depth,
                             uint32_t levels, uint32_t usage, uint32_t format, uint32_t pool,
                             uint32_t type);

// XGSetTextureHeader: a 2D texture's header (the exponent bias is taken as
// 0). Returns the total bytes.
uint32_t SetTextureHeader(guest::Guest& g, uint32_t width, uint32_t height, uint32_t levels,
                          uint32_t usage, uint32_t format, uint32_t exponent_bias,
                          uint32_t base_address, uint32_t mip_address, uint32_t pitch,
                          uint32_t header, uint32_t base_bytes_out, uint32_t mip_bytes_out);

// Texture::GetLevelDesc: returns the level's type.
uint32_t GetTextureLevelDesc(const TextureHeader* texture, uint32_t level,
                             SurfaceDescription* description);

// A face level's place (TextureLevelPlace), the answers through the pointers.
void GetTextureLevelPlace(const TextureHeader* texture, uint32_t face, uint32_t level,
                          u32_be* row_bytes, u32_be* slice_bytes, u32_be* level_bytes,
                          u32_be* tail_offset, u32_be* width, u32_be* height, u32_be* depth,
                          u32_be* address);

// The data cache flush after shader code is written: nothing on the PC.
void FlushShaderCode(uint32_t start, uint32_t end);

}  // namespace renderer::device
