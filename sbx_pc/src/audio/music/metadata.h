// A custom music folder's metadata.xml (format in docs/custom_music.md).
// A small XML reader for this schema only: elements, attributes, comments,
// the <?xml?> declaration and the standard and numeric entities. Names are
// matched ignoring case.

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace audio::music {

struct TrackEntry {
  std::string file;  // UTF-8, as written
  double weight = 1;
  double volume = 1;  // 0 to 2; 2 is +6 dB
  // Seconds; unset loops the whole track.
  std::optional<double> loop_in, loop_out;
  int line = 0;  // for messages
};

// A game song by bank name, with a weight (0 blocks it).
struct GameEntry {
  std::string name;
  double weight = 1;
  int line = 0;
};

struct Metadata {
  std::optional<std::string> category;
  std::optional<double> replace_chance;
  std::vector<TrackEntry> tracks;
  std::vector<GameEntry> game;
};

// A malformed file or bad value gives nullopt and `error`; ignored things go
// to `warnings`.
std::optional<Metadata> ParseMetadata(std::string_view text, std::string* error,
                                      std::vector<std::string>* warnings);

// ASCII case-insensitive equality.
bool SameName(std::string_view a, std::string_view b);

}  // namespace audio::music
