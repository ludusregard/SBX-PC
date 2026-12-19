// AES-128 decryption in CBC mode with a zero IV, as the executable format uses
// it (the image's key and the image itself). Decryption only.

#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace launcher {

class Aes128Decrypt {
 public:
  explicit Aes128Decrypt(const std::array<uint8_t, 16>& key);

  // Decrypts whole 16-byte blocks in place; the chain carries over between
  // calls, so a buffer can be fed in pieces.
  void Cbc(std::span<uint8_t> data);

 private:
  void Block(uint8_t* block) const;

  std::array<uint8_t, 176> round_keys_{};
  std::array<uint8_t, 16> chain_{};
};

}  // namespace launcher
