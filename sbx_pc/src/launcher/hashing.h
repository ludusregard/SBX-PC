// Hashes for the installer: SHA-256 identifies known files (TOCs), SHA-1 checks
// each disc file against the known builds' file lists, XXH3-128 checks every
// installed file (install.xml) since it's much faster on gigabytes.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace launcher {

class Sha256 {
 public:
  Sha256();
  void Update(std::span<const uint8_t> data);
  std::array<uint8_t, 32> Finish();

 private:
  void Block(const uint8_t* block);

  std::array<uint32_t, 8> state_;
  std::array<uint8_t, 64> buffer_{};
  size_t buffered_ = 0;
  uint64_t length_ = 0;
};

// SHA-1: the disc file lists (XboxKit's .hash format, known_files.cpp) use it.
class Sha1 {
 public:
  Sha1();
  void Update(std::span<const uint8_t> data);
  std::array<uint8_t, 20> Finish();

 private:
  void Block(const uint8_t* block);

  std::array<uint32_t, 5> state_;
  std::array<uint8_t, 64> buffer_{};
  size_t buffered_ = 0;
  uint64_t length_ = 0;
};

// Streaming XXH3-128.
class ContentHash {
 public:
  ContentHash();
  ~ContentHash();
  ContentHash(const ContentHash&) = delete;
  ContentHash& operator=(const ContentHash&) = delete;

  void Update(std::span<const uint8_t> data);
  std::array<uint8_t, 16> Finish();

 private:
  void* state_;
};

std::string ToHex(std::span<const uint8_t> bytes);

}  // namespace launcher
