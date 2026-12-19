// The disc file lists of the known builds (known_files.cpp): every file on
// each disc with its SHA-1, so an install checks each file it copies and a
// repair names the damaged source file.

#pragma once

#include <span>
#include <string_view>

namespace launcher {

struct DiscFileHash {
  std::string_view path;  // as on the disc, '/'-separated
  std::string_view sha1;  // hex
};

extern const DiscFileHash kSbxDiscFiles[283];
extern const DiscFileHash kItcDiscFiles[221];

// The entry for a disc path (case ignored), or null.
const DiscFileHash* FindDiscFile(std::span<const DiscFileHash> files, std::string_view path);

}  // namespace launcher
