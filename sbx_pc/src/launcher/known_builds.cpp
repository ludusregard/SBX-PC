#include "base/text.h"
#include "launcher/known_builds.h"

#include <cctype>
#include <string>

namespace launcher {

namespace {

// Hashes taken from the Redump images (SBX: disc 86493; ITC: disc 14544, one
// disc for North America and Europe).
constexpr KnownFile kSbxFiles[] = {
    {"DATA/BUILD/TXR/BUILD.TOC", 368160,
     "46e09bf51ab92c12e4ce04a03dc5574bfa800cfd9d23033518f32d94737679c7"},
    {"DATA/BUILD/TXR/BUILD_CRS.TOC", 21760,
     "a9fbe87c0b6f41d4d4326e1b9e1f2345735f0d87feeaee40d237cca4b2c9b830"},
};

constexpr KnownFile kItcFiles[] = {
    {"DATA/BUILD/TXR/BUILD.TOC", 368192,
     "c85e42a139ef21ebfd2df8ff679b9e6b8a8335f0d4acb3535bc8eb87a2908052"},
    {"DATA/BUILD/TXR/BUILD_CRS.TOC", 21760,
     "0e5c4212e7ddf0efe07c50055a296995eb43c5c20b8002ea6607082409ba094e"},
};

constexpr KnownBuild kBuilds[] = {
    {"sbx", "Shutokou Battle X", "SBX", 0, 0x474507D1, 0x14DA48DA,
     "67d122fc783a4e2e93332ec01994d12abb0cc97b", kSbxFiles, kSbxDiscFiles},
    {"itc", "Import Tuner Challenge", "ITC", 1, 0x555307EE, 0x1E9F4315,
     "291ca38d21bd2a700ec9ad5908f1697ee3a4a1fc", kItcFiles, kItcDiscFiles},
};

using base::Upper;

bool StartsWith(std::string_view text, std::string_view prefix) {
  return text.substr(0, prefix.size()) == prefix;
}

}  // namespace

std::span<const KnownBuild> KnownBuilds() { return kBuilds; }

const KnownBuild* FindBuild(std::span<const KnownBuild> builds, std::string_view id) {
  for (const KnownBuild& build : builds) {
    if (build.id == id) {
      return &build;
    }
  }
  return nullptr;
}

// Only what the game opens: the archives, the movies, the sound banks and the
// debug font (named in the loose-file table). The other fonts, the shaders and
// the rest of DATA\\DEBUG aren't used.
Target PlaceFile(std::string_view disc_path, const KnownBuild& build) {
  const std::string upper = Upper(disc_path);
  const std::string prefix = std::string(build.prefix) + "_";
  constexpr std::string_view kArchives = "DATA/BUILD/TXR/";
  constexpr std::string_view kMovies = "DATA/TXR/MOVIE/";
  constexpr std::string_view kAudio = "DATA/AUDIO/";

  if (upper == "DATA/BUILD/TXR/BUILD.DAT" || upper == "DATA/BUILD/TXR/BUILD.TOC") {
    return {Placement::kShared, upper, "build"};
  }
  if (upper == "DATA/BUILD/TXR/BUILD_CRS.DAT" || upper == "DATA/BUILD/TXR/BUILD_CRS.TOC") {
    return {Placement::kPerSource, std::string(kArchives) + prefix + upper.substr(kArchives.size()), ""};
  }
  if (StartsWith(upper, kMovies) && upper.find('/', kMovies.size()) == std::string::npos) {
    const std::string_view name = disc_path.substr(kMovies.size());
    return {Placement::kPerSource, std::string(kMovies) + prefix + std::string(name), ""};
  }
  if (upper == "DATA/DEBUG/DEBFONT.XPR") {
    return {Placement::kShared, upper, "debug"};
  }
  if (StartsWith(upper, kAudio)) {
    return {Placement::kShared, std::string(kAudio) + std::string(disc_path.substr(kAudio.size())),
            "audio"};
  }
  return {};
}

}  // namespace launcher
