// The audio output's side of SBX's cue runtime and car voices: the frame
// XAudio mixed (or a silent one, when XAudio isn't started) gets the
// runtime's voices (when the game's engine is SBX's) and the cars' voices
// (--native_audio_cars), and every frame goes to --audio_record's file when
// one is set, with the settings on or off, so the same scene can be recorded
// both ways and compared.

#include "audio/cues/cue_runtime.h"
#include "audio/cues/wav_recorder.h"
#include "audio/voices/voice_mixer.h"
#include "base/log.h"
#include "base/settings.h"

#include <bit>
#include <mutex>

SBX_SETTING_STRING(audio_record, "", "Logging", "Audio",
                   "Writes the audio output (6 channels, 32-bit float, 48 kHz) to this WAV file, "
                   "from start-up to exit, for comparing runs (tools/audio_ab.py). Empty: off.",
                   sbx::kRestart);

namespace audio::cues {

namespace {
std::mutex active_mutex;
std::shared_ptr<Runtime> active_runtime;

// The audio thread's only: the recorder, opened at the first frame.
WAVRecorder recorder;
bool recorder_checked = false;
}  // namespace

void SetActiveRuntime(std::shared_ptr<Runtime> runtime) {
  std::lock_guard lock(active_mutex);
  active_runtime = std::move(runtime);
}

void MixIntoGameFrame(uint8_t* frame) {
  std::shared_ptr<Runtime> runtime;
  {
    std::lock_guard lock(active_mutex);
    runtime = active_runtime;
  }
  std::shared_ptr<voices::Mixer> cars = voices::ActiveMixer();
  if (runtime || cars) {
    float mix[kOutputChannels * kFrameSamples] = {};
    if (runtime) {
      runtime->MixFrame(mix);
    }
    if (cars) {
      cars->MixFrame(mix);
    }
    for (uint32_t i = 0; i < kOutputChannels * kFrameSamples; i++) {
      uint8_t* at = frame + 4 * i;
      const float sum = std::bit_cast<float>(ReadWord(at)) + mix[i];
      const uint32_t bits = std::bit_cast<uint32_t>(sum);
      at[0] = uint8_t(bits >> 24);
      at[1] = uint8_t(bits >> 16);
      at[2] = uint8_t(bits >> 8);
      at[3] = uint8_t(bits);
    }
  }
  if (!recorder_checked) {
    recorder_checked = true;
    const std::string path = SBX_GET(audio_record);
    if (!path.empty()) {
      if (recorder.Open(path)) {
        SBX_LOG_INFO("audio record: writing the output to {}", path);
      } else {
        SBX_LOG_ERROR("audio record: couldn't open {}", path);
      }
    }
  }
  if (recorder.is_open()) {
    recorder.WriteFrame(frame, true);
  }
}

}  // namespace audio::cues
