// The records the car sounds hand XAudio's voice calls (car_voices.cpp): a
// voice's set-up, its outputs and their matrices, a
// buffer, level changes, the reverb's parameters. The car code builds them on
// its stack frames (car_sounds.cpp) and in the car audio object (the 3D step,
// sub_8210E4D8). docs/audio.md, "SBX's car voices".

#pragma once

#include "game/car_sounds.h"

namespace game {

// A matrix entry: an input channel to an output channel at a level.
struct VoiceMatrixEntry {
  uint8_t input;
  uint8_t output;
  uint8_t unknown_2[2];
  f32_be level;
};
GUEST_SIZE(VoiceMatrixEntry, 8);

struct VoiceMatrix {
  uint8_t count;
  uint8_t unknown_1[3];
  u32_be entries;  // VoiceMatrixEntry[count]
};
GUEST_SIZE(VoiceMatrix, 8);

// One output of a voice: the voice sent to (0 the master) and its matrix.
struct VoiceOutputEntry {
  u32_be voice;
  u32_be matrix;  // VoiceMatrix
};
GUEST_SIZE(VoiceOutputEntry, 8);

struct VoiceOutputList {
  uint8_t count;
  uint8_t unknown_1[3];
  u32_be entries;  // VoiceOutputEntry[count]
};
GUEST_SIZE(VoiceOutputList, 8);

// XAudioCreateSourceVoice's set-up (AddVoice's frame +320).
struct SourceVoiceSetup {
  WaveFormat format;
  uint8_t unknown_12[44];
  uint8_t category;  // XAudio's voice category (the system's volume for it).
  uint8_t unknown_57[15];
  u32_be outputs;  // VoiceOutputList
  uint8_t unknown_76[16];
};
GUEST_OFFSET(SourceVoiceSetup, category, 56);
GUEST_OFFSET(SourceVoiceSetup, outputs, 72);
GUEST_SIZE(SourceVoiceSetup, 92);

// XAudioCreateSubmixVoice's set-up (CarSounds::Init's frame +224): its
// format (the cars' submix: one channel at 48 kHz) and the most channels its
// outputs carry (the reverb makes six).
struct SubmixVoiceSetup {
  uint8_t unknown_0;
  uint8_t channels;
  uint8_t unknown_2[2];
  u32_be sample_rate;
  uint8_t unknown_8;  // 0 reads as 1 (XAudio's sub_82448020).
  uint8_t output_channels;  // 0 reads as 6.
  uint8_t unknown_10[2];
  u32_be effects;  // The effect chain (the cars' reverb).
  u32_be outputs;  // VoiceOutputList
};
GUEST_OFFSET(SubmixVoiceSetup, channels, 1);
GUEST_OFFSET(SubmixVoiceSetup, output_channels, 9);
GUEST_SIZE(SubmixVoiceSetup, 20);

// A buffer submitted to a source voice (88 bytes; the rest unread here).
struct VoiceBuffer {
  u32_be data;
  u32_be bytes;
  u32_be loop_count;  // 0 none, 0xFFFFFFFF forever.
  u32_be loop_start;  // Frames.
  u32_be loop_length;
  uint8_t unknown_20[68];
};
GUEST_SIZE(VoiceBuffer, 88);

// The level records (VoiceLevelEntry to VoiceOutputLevelList) are in
// car_sounds.h: the car audio object keeps them.

// The cars' reverb preset (I3DL2; the open road 0x826065C0, the tunnel
// 0x82606680), handed to SetEffectParameters by address in a
// ReverbParameterRecord.
struct ReverbPreset {
  i32_be room;  // mB
  i32_be room_hf;
  f32_be room_rolloff;
  f32_be decay_time;
  f32_be decay_hf_ratio;
  i32_be reflections;
  f32_be reflections_delay;
  i32_be reverb;
  f32_be reverb_delay;
  f32_be diffusion;
  f32_be density;
  f32_be hf_reference;
};
GUEST_SIZE(ReverbPreset, 48);

// SetEffectParameters' record for the preset (parameter 1): where it is and
// its size (the library copies 48 bytes whatever it says).
struct ReverbParameterRecord {
  u32_be data;
  u32_be bytes;
};
GUEST_SIZE(ReverbParameterRecord, 8);

// XAudio's calls for SBX's voices (car_voices.cpp): XAudioInitialize
// (sub_82443668), XAudioCreateSourceVoice and XAudioCreateSubmixVoice
// (sub_82443670, sub_824436D0: the voice to `voice_out`), SubmitSourceBuffer
// (sub_82442FB8), a voice's Start, Stop (`flags` bit 0: at once), Release,
// GetState, SetVolume, SetFrequencyRatio (in octaves), SetOutputs and
// SetEffectParameters (sub_82443070, sub_824430B8, sub_82442D80,
// sub_82442F08, sub_824431D0, sub_82443248, sub_82442EB0, sub_82442DE8). A
// voice that isn't SBX's stops the game (XAudio's own function isn't kept).
int32_t XAudioInitialize(uint32_t parameters);
int32_t XAudioCreateSourceVoice(guest::Guest& g, const SourceVoiceSetup* setup, u32_be* voice_out);
int32_t XAudioCreateSubmixVoice(guest::Guest& g, const SubmixVoiceSetup* setup, u32_be* voice_out);
int32_t XAudioSubmitSourceBuffer(guest::Guest& g, uint32_t voice, const VoiceBuffer* buffer);
int32_t XAudioVoiceStart(guest::Guest& g, uint32_t voice);
int32_t XAudioVoiceStop(guest::Guest& g, uint32_t voice, uint32_t flags);
void XAudioVoiceRelease(guest::Guest& g, uint32_t voice);
void XAudioVoiceGetState(guest::Guest& g, uint32_t voice, uint8_t* state);
int32_t XAudioVoiceSetVolume(guest::Guest& g, uint32_t voice, float volume);
int32_t XAudioVoiceSetPitch(guest::Guest& g, uint32_t voice, double octaves);
int32_t XAudioVoiceSetOutputs(guest::Guest& g, uint32_t voice, const VoiceOutputLevelList* list);
int32_t XAudioVoiceSetEffectParameters(guest::Guest& g, uint32_t voice, uint32_t effect,
                                       uint32_t parameter, uint32_t data);

}  // namespace game
