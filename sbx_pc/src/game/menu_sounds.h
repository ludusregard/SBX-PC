// Menu sounds and the sound volume options (menu_sounds.cpp).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

// MenuSound::Play: cue `cue_index` of bank 0, at full volume.
void PlayMenuCue(guest::Guest& g, uint32_t cue_index);
// Sound::Play: the cue at full volume (the bank and cue by address).
void PlaySoundCue(guest::Guest& g, guest::u32_be* bank, guest::u32_be* cue);
// SoundOptions::SetEffectsVolume and SetMusicVolume: a setting of 0 to 15.
void SetEffectsVolumeSetting(guest::Guest& g, int8_t setting);
void SetMusicVolumeSetting(guest::Guest& g, int8_t setting);

}  // namespace game
