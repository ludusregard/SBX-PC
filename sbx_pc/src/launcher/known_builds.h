// The game builds an install can come from, and where each disc file goes.

#pragma once

#include <cstdint>

#include "launcher/known_files.h"
#include <span>
#include <string>
#include <string_view>

namespace launcher {

struct KnownFile {
  std::string_view path;  // on the disc
  uint64_t size;
  std::string_view sha256;
};

struct KnownBuild {
  std::string_view id;      // "sbx", "itc": used in install.xml and game.xml
  std::string_view name;
  std::string_view prefix;  // for files kept per source: "SBX_BUILD_CRS.DAT"
  int priority;             // lower wins for files kept once (the main archive, audio)
  uint32_t title_id;
  uint32_t media_id;
  std::string_view image_digest;  // the executable's, hex
  std::span<const KnownFile> checked_files;  // hashed before anything is copied
  std::span<const DiscFileHash> disc_files = {};  // every disc file's SHA-1; empty: not checked
};

std::span<const KnownBuild> KnownBuilds();
const KnownBuild* FindBuild(std::span<const KnownBuild> builds, std::string_view id);

// Where a disc file goes in the install, relative to the content folder.
enum class Placement {
  kSkip,
  kShared,     // one copy, from the source with the lowest priority
  kPerSource,  // one copy per source, under its prefix
};

struct Target {
  Placement placement = Placement::kSkip;
  std::string path;   // in the content folder ('/'-separated)
  std::string group;  // shared files: replaced together ("build", "audio")
};

Target PlaceFile(std::string_view disc_path, const KnownBuild& build);

}  // namespace launcher
