// Block compression on the host: thirdparty/bc7enc (Richard Geldreich's
// bc7enc_rdo, MIT or public domain).

#include "renderer/texture_encoding.h"

#include <mutex>

#include <bc7enc.h>
#include <rgbcx.h>

namespace renderer::texture_encoding {

namespace {

// rgbcx's level 0-18 trades speed for quality; 5 is about 7 ms for a
// 1024 x 1024 sheet.
constexpr uint32_t kBC3Level = 5;

std::once_flag g_init;

void Init() {
  std::call_once(g_init, [] {
    rgbcx::init();
    bc7enc_compress_block_init();
  });
}

// The encoder's defaults: perceptual weights, all modes, uber level 0.
const bc7enc_compress_block_params& BC7Params() {
  static const bc7enc_compress_block_params params = [] {
    bc7enc_compress_block_params p;
    bc7enc_compress_block_params_init(&p);
    return p;
  }();
  return params;
}

}  // namespace

void EncodeBC3(const uint8_t pixels[64], uint8_t block[16]) {
  Init();
  rgbcx::encode_bc3(kBC3Level, block, pixels);
}

void EncodeBC7(const uint8_t pixels[64], uint8_t block[16]) {
  Init();
  bc7enc_compress_block(block, pixels, &BC7Params());
}

}  // namespace renderer::texture_encoding
