// The audio output's place in the SDK's runtime and the game's render driver
// (native_audio.cpp); the output itself is audio/output.h.

#pragma once

#include <rex/runtime.h>

namespace native_audio {

// Puts the output in the runtime's config: with --sbx_audio_output a hook that
// opens and closes it, otherwise SBX's SDK audio system as before.
void Configure(rex::RuntimeConfig& config);

// An output client whose frames SBX makes alone, for when the game's XAudio
// isn't started (src/game/car_voices.cpp): each frame starts silent and gets
// SBX's voices (audio::cues::MixIntoGameFrame). False when it can't open.
bool StartHostOutput();

}  // namespace native_audio
