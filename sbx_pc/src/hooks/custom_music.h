// Custom music: tracks from ADDON_DATA/CUSTOM_MUSIC/<CATEGORY>/ played in
// the place of the game's music (docs/custom_music.md).

#pragma once

#include "game/guest_types.h"

#include <cstdint>
#include <filesystem>
#include <memory>

namespace audio::music {
class Track;
}

namespace custom_music {

// Scans ADDON_DATA/CUSTOM_MUSIC. Called by SbxApp before the game starts.
void SetGameDataRoot(const std::filesystem::path& root);

// For a stereo XMA sound starting (`input` its data's guest address): the
// custom track chosen at the last music pick, or nullptr for the game's own.
// The first such sound after the pick takes it; after that only the same input
// does. While BGM_SYSTEM is loaded, each sound that starts rolls for itself.
std::unique_ptr<audio::music::Track> TakeTrack(uint32_t input, const uint8_t* data, uint32_t size,
                                               uint32_t sample_rate, uint32_t channels,
                                               uint32_t ahead);

// Shuffle: another track of the same folder for when the custom track ends.
// nullptr: the caller lets the track loop.
std::unique_ptr<audio::music::Track> NextTrack(uint32_t sample_rate, uint32_t channels,
                                               uint32_t ahead);

bool Shuffle();

// --custom_music_log, for xma.cpp's messages.
bool Logging();

// Bgm::Load: `name` the bank's, swapped when the game's pick is blocked; `caller` the original
// call's return address, which tells the music's category. Returns what the original leaves in
// r3 (sub_82106540)
uint32_t LoadBgm(guest::Guest& g, uint32_t kind, uint32_t name, uint32_t flag, uint32_t caller);

}  // namespace custom_music
