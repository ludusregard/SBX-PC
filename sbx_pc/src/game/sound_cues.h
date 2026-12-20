// The sound layer's calls (sound_cues.cpp) for native callers.

#pragma once

#include "game/guest_types.h"

namespace game {

struct AudioManager;
struct SoundBankHolder;

// SoundBankHolder::SoundBankHolder (sub_82105B48) and the holder's delete
// (sub_82117C98, the pointer cleared).
void SoundBankHolderConstruct(SoundBankHolder* holder);
void SoundBankHolderDelete(guest::Guest& g, guest::ptr<SoundBankHolder>* holder);
// SoundBankHolder::GetCueIndex (sub_82582AD8): -1 without a bank.
uint32_t SoundBankHolderCueIndex(guest::Guest& g, SoundBankHolder* holder, uint32_t name);
// AudioManager::Create (sub_82119D08): nullptr when out of memory.
AudioManager* AudioManagerCreate(guest::Guest& g, uint32_t app_parts, uint32_t name,
                                 const guest::u32_be* slot_count);
// std::vector's length error (sub_821193E8): "vector<T> too long", thrown.
void ThrowLengthError(guest::Guest& g);
// AudioManager::PlayCue (sub_821196D0; wrapped by subtick): `slot`, `cue`
// and `is_3d` by address, `position` the position's.
void AudioManagerPlayCue(guest::Guest& g, AudioManager* manager, const guest::i32_be* slot,
                         const guest::i32_be* cue, uint32_t position, const uint8_t* is_3d);

}  // namespace game
