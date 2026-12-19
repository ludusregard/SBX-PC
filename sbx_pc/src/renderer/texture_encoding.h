// Block compression on the host (thirdparty/bc7enc: rgbcx for BC3, bc7enc
// for BC7). Any thread.

#pragma once

#include <cstdint>

namespace renderer::texture_encoding {

// One 4x4 block of RGBA bytes (R first, rows of 4 pixels) into a 16-byte
// BC3 (DXT5) block, standard byte order.
void EncodeBC3(const uint8_t pixels[64], uint8_t block[16]);

// The same into a BC7 block.
void EncodeBC7(const uint8_t pixels[64], uint8_t block[16]);

}  // namespace renderer::texture_encoding
