// The object the race's sound messages are handled on. See docs/audio.md.

#pragma once

#include "game/guest_types.h"

namespace game {

struct RaceSounds {
  // State bits. Music::RequestBattle's bits (0x40-0x2000) share the word.
  static constexpr uint32_t kMusicStarted = 0x10;   // Cue (2, 0) started.
  static constexpr uint32_t kCarsHeld = 0x4000;     // CarSounds::Tick skips the cars.
  static constexpr uint32_t kMusicChange = 0x8000;  // Fade out, then load the next music.
  static constexpr uint32_t kBit10000 = 0x10000;    // Only ever cleared here.
  static constexpr uint32_t kCarsBuilt = 0x20000;   // Set by CarSounds::Build.

  uint8_t machine[9608];  // A StateTable and more
  uint8_t effects_view[24];  // A WaveBankView (car_sounds.h) over the effects bank.
  guest::u32_be effects_buffer;  // The effects bank's (physical memory).
  guest::u32_be unknown_9636;  // Cleared by OnSceneStart.
  guest::u32_be cars_stopped;  // CarSounds::Tick stopped them while the game was paused.
  guest::u32_be state;
  guest::u32_be cars_set_up;  // 1: the cars to be built; 2: built, ticking.
  guest::i32_be course_kind;  // Picks the roaming and the results' music.
  guest::i32_be wait_ticks;   // CarSounds::Tick waits these out (10 after Build).
};
GUEST_OFFSET(RaceSounds, effects_view, 9608);
GUEST_OFFSET(RaceSounds, cars_stopped, 9640);
GUEST_OFFSET(RaceSounds, wait_ticks, 9656);
GUEST_OFFSET(RaceSounds, effects_buffer, 9632);
GUEST_OFFSET(RaceSounds, state, 9644);
GUEST_OFFSET(RaceSounds, cars_set_up, 9648);
GUEST_OFFSET(RaceSounds, course_kind, 9652);

// AudioManager at [0x826B5960], called through its vtable.
struct SoundManager {
  guest::u32_be vtable;
};

// The music (race_sounds.cpp).
bool RaceSoundsFadeMusic(guest::Guest& g);             // sub_821737C8
void RaceSoundsRestoreMusicLevel(guest::Guest& g);     // sub_82173888
void MusicPlayRoaming(guest::Guest& g, RaceSounds* sounds);    // sub_82173C70
void MusicPlayRequested(guest::Guest& g, RaceSounds* sounds);  // sub_821741B8
void MusicRequestBattle(RaceSounds* sounds);                   // sub_821743B0

// The scene's start and the machine's set-up (race_sounds.cpp).
void RaceSoundsOnSceneStart(guest::Guest& g, RaceSounds* sounds);  // sub_821744D8
void RaceSoundsInit(guest::Guest& g, RaceSounds* sounds);          // sub_82175238

// The car sounds (race_sounds.cpp).
void CarSoundsBuild(guest::Guest& g, RaceSounds* sounds);  // sub_82174048
void CarSoundsTick(guest::Guest& g, RaceSounds* sounds);   // sub_82173DE0

}  // namespace game
