// Positional audio (the audio library's X3DAudio, positional_audio.cpp): a sound's levels on the six speakers, its filters,
// reverb send and Doppler factor from a listener and an emitter. The cars'
// 3D step (sub_8210E4D8) and the 3D cues (XLAudio, sub_82582860) call it.
// docs/audio.md, "Car sounds" and "SBX's car voices".

#pragma once

#include "game/sound_layer.h"

namespace game {

// The positional audio handle (X3DAudioInitialize's out, 16 bytes).
struct PositionalAudio {
  u32_be channel_count;    // The speakers in the mask.
  i32_be lfe_channel;      // The low-frequency speaker's index, -1 without one.
  f32_be speed_of_sound;
  f32_be speed_limit;      // The speed of sound one step (one float unit) lower.
};
GUEST_SIZE(PositionalAudio, 16);

// The listener (48 bytes; the game's AudioListener starts with one).
struct PositionalListener {
  SoundVector3 front;
  SoundVector3 top;
  SoundVector3 position;
  SoundVector3 velocity;
};
GUEST_SIZE(PositionalListener, 48);

// A sound cone (32 bytes): angles in radians, levels inside and outside.
struct PositionalCone {
  f32_be inner_angle;
  f32_be outer_angle;
  f32_be inner_volume;
  f32_be outer_volume;
  f32_be inner_lpf;
  f32_be outer_lpf;
  f32_be inner_reverb;
  f32_be outer_reverb;
};
GUEST_SIZE(PositionalCone, 32);

// A distance curve: points of (distance, value), the distance scaled by the
// emitter's distance scaler.
struct PositionalCurvePoint {
  f32_be distance;
  f32_be value;
};
GUEST_SIZE(PositionalCurvePoint, 8);

struct PositionalCurve {
  u32_be points;
  u32_be count;
};
GUEST_SIZE(PositionalCurve, 8);

// The emitter (92 bytes): a cone, its orientation and position, its channels
// around it (each at an azimuth; 2 pi marks the low-frequency channel) and
// its curves (0 for the default curve).
struct PositionalEmitter {
  u32_be cone;
  SoundVector3 front;
  SoundVector3 top;
  SoundVector3 position;
  SoundVector3 velocity;
  u32_be channel_count;
  f32_be channel_radius;
  u32_be azimuths;
  u32_be volume_curve;
  u32_be lfe_curve;
  u32_be lpf_direct_curve;
  u32_be lpf_reverb_curve;
  u32_be reverb_curve;
  f32_be curve_distance_scaler;
  f32_be doppler_scaler;
};
GUEST_OFFSET(PositionalEmitter, channel_count, 52);
GUEST_OFFSET(PositionalEmitter, volume_curve, 64);
GUEST_OFFSET(PositionalEmitter, curve_distance_scaler, 84);
GUEST_SIZE(PositionalEmitter, 92);

// What a calculation writes (48 bytes). The matrix is destination-major:
// source channel s to speaker d at matrix[d * source_channels + s].
struct PositionalResult {
  u32_be matrix;  // floats
  u32_be delays;  // two floats
  u32_be source_channels;
  u32_be destination_channels;
  f32_be lpf_direct;
  f32_be lpf_reverb;
  f32_be reverb_level;
  f32_be doppler_factor;
  f32_be emitter_angle;  // Between the emitter's front and the listener.
  f32_be distance;
  f32_be emitter_velocity;   // Toward the listener.
  f32_be listener_velocity;  // Away from the emitter.
};
GUEST_OFFSET(PositionalResult, lpf_direct, 16);
GUEST_OFFSET(PositionalResult, distance, 36);
GUEST_SIZE(PositionalResult, 48);

// What a calculation works out (its flags).
struct PositionalFlags {
  static constexpr uint32_t kMatrix = 0x01;
  static constexpr uint32_t kDelay = 0x02;
  static constexpr uint32_t kLpfDirect = 0x04;
  static constexpr uint32_t kLpfReverb = 0x08;
  static constexpr uint32_t kReverb = 0x10;
  static constexpr uint32_t kDoppler = 0x20;
  static constexpr uint32_t kEmitterAngle = 0x40;
};

// X3DAudioInitialize (sub_82464B20): the handle for a speaker mask and the
// speed of sound (f1, a double rounded to float as the library stores it).
void PositionalInit(PositionalAudio* audio, uint32_t speakers, double speed_of_sound);

// X3DAudioCalculate's work (sub_82465CB8).
void PositionalCalculate(guest::Guest& g, const PositionalAudio* audio,
                         const PositionalListener* listener, const PositionalEmitter* emitter,
                         uint32_t flags, PositionalResult* result);
// X3DAudioCalculate (sub_82465CB8) for any handle: a matrix for a speaker
// count other than 2 or 6 has no native version.
void X3DAudioCalculate(guest::Guest& g, const PositionalAudio* audio,
                       const PositionalListener* listener, const PositionalEmitter* emitter,
                       uint32_t flags, PositionalResult* result);

}  // namespace game
