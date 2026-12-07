// The custom music folders, CUSTOM_MUSIC/<CATEGORY>/ with an optional
// metadata.xml. Scanned once at start-up, read-only after; the caller decides
// the category. See docs/custom_music.md.

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "audio/music/metadata.h"

namespace audio::music {

struct Choice {
  std::filesystem::path path;
  std::string name;  // UTF-8, for messages
  // Seconds; both 0 loops the whole track.
  double loop_in = 0, loop_out = 0;
  // Volume, times the adaptive volume gain when enabled.
  double gain = 1;
};

// What plays in place of a blocked game song: a custom track, or another
// game song by bank name.
struct Substitute {
  std::optional<Choice> custom;
  std::string game;
};

class Library {
 public:
  enum class Level { kInfo, kWarning, kError };
  using Log = std::function<void(Level, const std::string&)>;
  // Whether game song `name` can play in `category` (a <Game> entry's Name).
  using ValidGame = std::function<bool(const std::string& category, const std::string& name)>;

  // Scans `root` for the `categories` folders, ignoring case; unknown folders
  // are reported. Each file is probed once; with `adaptive_volume` each is
  // also decoded once for its loudness, which slows start-up.
  void Scan(const std::filesystem::path& root, const std::vector<std::string>& categories,
            const Log& log, const ValidGame& valid_game, bool adaptive_volume);

  // The folder's ReplaceChance, else `fallback`; 0 when it has nothing to pick.
  double Chance(const std::string& category, double fallback) const;

  // A track by weight. With `not_path`, avoids that track unless it's the only one.
  // With `played` (playlist), the tracks in it sit out until every track of
  // weight above 0 has played; then a new round starts, never with the track
  // that ended the last one (unless it's the only one). The pick is added to it.
  std::optional<Choice> Pick(const std::string& category, std::mt19937& rng,
                             const std::filesystem::path* not_path = nullptr,
                             std::vector<std::filesystem::path>* played = nullptr) const;

  // Tracks with weight above 0.
  size_t Count(const std::string& category) const;

  // A game song's <Game> weight, else 1.
  double GameWeight(const std::string& category, const std::string& name) const;

  // A replacement by weight from the folder's tracks and listed game songs.
  // `played` as in Pick, for the folder's tracks only.
  std::optional<Substitute> PickSubstitute(const std::string& category, const std::string& blocked,
                                           std::mt19937& rng,
                                           std::vector<std::filesystem::path>* played = nullptr) const;

 private:
  struct Entry {
    Choice choice;
    double weight = 1;
  };
  struct Folder {
    std::string category;
    std::optional<double> replace_chance;
    std::vector<Entry> entries;
    std::vector<GameEntry> game;
  };
  const Folder* Find(const std::string& category) const;
  // The folder's track weights after the playlist round and `not_path`.
  static std::vector<double> TrackWeights(const Folder& folder,
                                          std::vector<std::filesystem::path>* played,
                                          const std::filesystem::path* not_path);

  std::vector<Folder> folders_;
};

bool IsMusicFile(const std::filesystem::path& path);

}  // namespace audio::music
