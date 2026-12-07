// The game's mixed frames converted for SDL. XAudio mixes 5.1 (FL, FR, C, LFE,
// BL, BR) as six runs of big-endian floats; SDL takes interleaved native floats.
// The stereo fold uses the SDK driver's numbers: center and back at -3 dB into
// both sides, LFE dropped, scaled by 1 / (1 + 0.707). Clamped to [-1, 1].

#pragma once

#include <cstddef>

namespace audio {

// `input` has `samples` samples a channel, six channels one after another.
// `front`, if given, is interleaved stereo (the movies' sound) added to the
// front channels before the fold and the clamp, as XAudio routes a stereo voice.
void ToInterleaved51(const float* input, size_t samples, float* output,
                     const float* front = nullptr);
void ToInterleavedStereo(const float* input, size_t samples, float* output,
                         const float* front = nullptr);

}  // namespace audio
