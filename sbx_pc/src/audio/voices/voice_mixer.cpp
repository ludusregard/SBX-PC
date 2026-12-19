// SBX's car voices (voice_mixer.h). docs/audio.md, "SBX's car voices".

#include "audio/voices/voice_mixer.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstring>

// No multiply and add may be fused unless written so.
#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace audio::voices {

namespace {
std::mutex active_mutex;
std::shared_ptr<Mixer> active_mixer;
}  // namespace

void SetActiveMixer(std::shared_ptr<Mixer> mixer) {
  std::lock_guard lock(active_mutex);
  active_mixer = std::move(mixer);
}

std::shared_ptr<Mixer> ActiveMixer() {
  std::lock_guard lock(active_mutex);
  return active_mixer;
}

namespace {

// The vector unit's arithmetic: denormal inputs read as zero and denormal
// results flushed to zero (keeping the sign); a multiply-add is the product
// rounded, then the sum.
float Flush(float x) { return std::fabs(x) < FLT_MIN ? std::copysign(0.0f, x) : x; }
float VectorAdd(float a, float b) { return Flush(Flush(a) + Flush(b)); }
float VectorMulAdd(float a, float b, float c) {
  return VectorAdd(Flush(Flush(a) * Flush(b)), c);
}

}  // namespace

void MixRamp(float* out, const float* in, float current, float target) {
  // XAudio's ramp: the level's step a sample (scalar), four lanes started at
  // current + 0..3 steps, four vectors 4 steps apart, each moved 16 steps a
  // pass of 16 samples.
  const float delta = (target - current) * 0.00390625f;
  const float step4 = delta * 4.0f;
  float lanes[4][4];
  for (int i = 0; i < 4; i++) {
    lanes[0][i] = VectorMulAdd(delta, float(i), current);
  }
  const float step8 = VectorAdd(step4, step4);
  const float step12 = VectorAdd(step8, step4);
  const float step16 = VectorAdd(step8, step8);
  for (int i = 0; i < 4; i++) {
    lanes[1][i] = VectorAdd(lanes[0][i], step4);
    lanes[2][i] = VectorAdd(lanes[0][i], step8);
    lanes[3][i] = VectorAdd(lanes[0][i], step12);
  }
  for (uint32_t pass = 0; pass < kFrameSamples / 16; pass++) {
    for (int v = 0; v < 4; v++) {
      for (int i = 0; i < 4; i++) {
        const uint32_t at = pass * 16 + uint32_t(v) * 4 + uint32_t(i);
        out[at] = VectorMulAdd(in[at], lanes[v][i], out[at]);
      }
    }
    for (int v = 0; v < 4; v++) {
      for (int i = 0; i < 4; i++) {
        lanes[v][i] = VectorAdd(lanes[v][i], step16);
      }
    }
  }
}

struct Mixer::Matrix {
  struct Entry {
    uint8_t input;
    uint8_t output;
    float current;
    float target;
  };
  std::vector<Entry> entries;
};

struct Mixer::Voice {
  bool submix = false;
  uint32_t channels = 1;
  std::vector<std::pair<uint32_t, Matrix>> outputs;

  // A source voice.
  WaveFormat format;
  Buffer buffer;
  bool has_buffer = false;
  uint32_t frames = 0;        // In the buffer.
  uint32_t loops_left = 0;    // 0xFFFFFFFF forever.
  uint64_t position = 0;      // 32.32, in the buffer's frames.
  uint32_t resampled_rate = 0;
  uint64_t step = 0;
  float volume = 1.0f;        // As last set.
  float volume_now = 1.0f;    // At the end of the last frame mixed.
  bool first_frame = true;
  bool running = false;
  bool stopping = false;
  uint32_t stop_passes = 0;   // Passes left before a stopping voice stops.
  uint32_t fade_passes = 0;   // The stop fade's count.
  bool finished = false;

  // A submix: what was sent to it this frame, channel after channel, and
  // its effect.
  std::vector<float> input;
  std::unique_ptr<Reverb> reverb;
  ReverbHost reverb_host;

  float Sample(uint64_t frame, uint32_t channel) const {
    const uint32_t at = uint32_t(frame) * format.channels + channel;
    if (format.sample_bytes == 2) {
      const uint8_t* p = buffer.data + at * 2;
      return float(int16_t(uint16_t(p[0] << 8 | p[1]))) * (1.0f / 32768.0f);
    }
    return float(int32_t(buffer.data[at]) - 128) * (1.0f / 128.0f);
  }
  bool Looping() const { return loops_left != 0 && buffer.loop_length != 0; }
  uint64_t LoopEnd() const { return uint64_t(buffer.loop_start) + buffer.loop_length; }
};

Mixer::Mixer() = default;
Mixer::~Mixer() = default;

uint32_t Mixer::ResampledRate(uint32_t rate, double octaves) {
  const float ratio = float(std::pow(2.0, octaves));
  const float hz = float(double(rate)) * ratio;
  // fctidz's low word: toward zero, 0 for NaN.
  if (std::isnan(hz) || hz <= -9223372036854775808.0f) {
    return 0;
  }
  if (hz >= 9223372036854775808.0f) {
    return 0xFFFFFFFF;
  }
  return uint32_t(int64_t(hz));
}

uint64_t Mixer::StepOf(uint32_t resampled_rate) {
  const float ratio = float(double(resampled_rate)) / float(kOutputRate);
  return uint64_t(double(ratio) * 4294967296.0);
}

Mixer::Voice* Mixer::Find(uint32_t key) const {
  for (const auto& [k, voice] : voices_) {
    if (k == key) {
      return voice.get();
    }
  }
  return nullptr;
}

bool Mixer::CreateSource(uint32_t key, const WaveFormat& format, std::vector<Output> outputs) {
  std::lock_guard lock(mutex_);
  if (Find(key) != nullptr || format.channels == 0 || format.channels > kOutputChannels ||
      (format.sample_bytes != 1 && format.sample_bytes != 2)) {
    return false;
  }
  auto voice = std::make_unique<Voice>();
  voice->format = format;
  voice->channels = format.channels;
  for (Output& output : outputs) {
    Matrix matrix;
    for (const MatrixEntry& entry : output.matrix) {
      matrix.entries.push_back({entry.input, entry.output, entry.level, entry.level});
    }
    voice->outputs.emplace_back(output.voice, std::move(matrix));
  }
  voice->resampled_rate = format.rate;
  voice->step = StepOf(format.rate);
  voices_.emplace_back(key, std::move(voice));
  return true;
}

bool Mixer::CreateSubmix(uint32_t key, uint32_t channels, std::vector<Output> outputs,
                         ReverbHost reverb) {
  std::lock_guard lock(mutex_);
  if (Find(key) != nullptr || channels == 0 || channels > kOutputChannels) {
    return false;
  }
  auto voice = std::make_unique<Voice>();
  voice->submix = true;
  voice->channels = channels;
  voice->running = true;
  voice->input.assign(size_t(channels) * kFrameSamples, 0.0f);
  if (channels <= 2) {
    voice->reverb = std::make_unique<Reverb>(reverb.math);
  }
  voice->reverb_host = std::move(reverb);
  for (Output& output : outputs) {
    Matrix matrix;
    for (const MatrixEntry& entry : output.matrix) {
      matrix.entries.push_back({entry.input, entry.output, entry.level, entry.level});
    }
    voice->outputs.emplace_back(output.voice, std::move(matrix));
  }
  voices_.emplace_back(key, std::move(voice));
  return true;
}

bool Mixer::Has(uint32_t key) const {
  std::lock_guard lock(mutex_);
  return Find(key) != nullptr;
}

size_t Mixer::voice_count() const {
  std::lock_guard lock(mutex_);
  return voices_.size();
}

void Mixer::Destroy(uint32_t key) {
  std::lock_guard lock(mutex_);
  for (auto it = voices_.begin(); it != voices_.end(); ++it) {
    if (it->first == key) {
      voices_.erase(it);
      return;
    }
  }
}

int32_t Mixer::Submit(uint32_t key, const Buffer& buffer) {
  std::lock_guard lock(mutex_);
  Voice* voice = Find(key);
  if (voice == nullptr || voice->submix) {
    return kInvalidArgument;
  }
  voice->buffer = buffer;
  // A count past 255 other than forever plays forever, as XAudio takes it.
  if (voice->buffer.loop_count > 255) {
    voice->buffer.loop_count = 0xFFFFFFFF;
  }
  const uint32_t frame_bytes = voice->format.channels * voice->format.sample_bytes;
  voice->frames = buffer.bytes / frame_bytes;
  // The loop region comes in bytes (the wave banks' entries, as the car code
  // passes them: each region ends at or before the wave's last byte).
  voice->buffer.loop_start = buffer.loop_start / frame_bytes;
  voice->buffer.loop_length = buffer.loop_length / frame_bytes;
  if (voice->buffer.loop_length == 0 && voice->buffer.loop_start <= voice->frames) {
    voice->buffer.loop_length = voice->frames - voice->buffer.loop_start;
  }
  if (voice->LoopEnd() > voice->frames) {
    voice->buffer.loop_length = voice->frames > voice->buffer.loop_start
                                    ? voice->frames - voice->buffer.loop_start
                                    : 0;
  }
  voice->loops_left = voice->buffer.loop_count;
  voice->position = 0;
  voice->has_buffer = buffer.data != nullptr && voice->frames != 0;
  voice->finished = false;
  return kOk;
}

int32_t Mixer::Start(uint32_t key) {
  std::lock_guard lock(mutex_);
  Voice* voice = Find(key);
  if (voice == nullptr) {
    return kInvalidArgument;
  }
  if (voice->running) {
    voice->stopping = false;
    return kOk;
  }
  voice->running = true;
  voice->stopping = false;
  voice->first_frame = true;
  return kOk;
}

int32_t Mixer::Stop(uint32_t key, bool immediate) {
  std::lock_guard lock(mutex_);
  Voice* voice = Find(key);
  if (voice == nullptr) {
    return kInvalidArgument;
  }
  if (!voice->running) {
    return kOk;
  }
  if (immediate) {
    voice->running = false;
    voice->stopping = false;
  } else if (!voice->stopping) {
    // XAudio: the voice runs on for its tail (the PCM codec's, 10 passes)
    // while the codec fades it out.
    voice->stopping = true;
    voice->stop_passes = kStopPasses;
    voice->fade_passes = kStopPasses;
  }
  return kOk;
}

uint8_t Mixer::State(uint32_t key) const {
  std::lock_guard lock(mutex_);
  const Voice* voice = Find(key);
  if (voice == nullptr) {
    return 0;
  }
  uint8_t state = 0;
  if (voice->running) {
    state |= kVoicePlaying;
  }
  if ((voice->running && voice->stopping) || voice->finished) {
    state |= kVoiceStopping;
  }
  return state;
}

int32_t Mixer::SetVolume(uint32_t key, float volume) {
  std::lock_guard lock(mutex_);
  Voice* voice = Find(key);
  if (voice == nullptr) {
    return kInvalidArgument;
  }
  voice->volume = volume;
  return kOk;
}

int32_t Mixer::SetPitch(uint32_t key, double octaves) {
  std::lock_guard lock(mutex_);
  Voice* voice = Find(key);
  if (voice == nullptr || voice->submix) {
    return kInvalidArgument;
  }
  voice->resampled_rate = ResampledRate(voice->format.rate, octaves);
  voice->step = StepOf(voice->resampled_rate);
  return kOk;
}

int32_t Mixer::SetLevels(uint32_t key, uint32_t output, const std::vector<LevelChange>& changes) {
  std::lock_guard lock(mutex_);
  Voice* voice = Find(key);
  if (voice == nullptr || output >= voice->outputs.size()) {
    return kInvalidArgument;
  }
  Matrix& matrix = voice->outputs[output].second;
  const bool immediate = !voice->running;
  for (const LevelChange& change : changes) {
    if (change.index >= matrix.entries.size()) {
      return kInvalidArgument;
    }
    Matrix::Entry& entry = matrix.entries[change.index];
    entry.target = change.level;
    if (immediate) {
      entry.current = change.level;
    }
  }
  return kOk;
}

int32_t Mixer::SetReverbPreset(uint32_t key, const ReverbPreset& preset) {
  std::lock_guard lock(mutex_);
  Voice* voice = Find(key);
  if (voice == nullptr || !voice->submix || !voice->reverb) {
    return kInvalidArgument;
  }
  voice->reverb->SetPreset(preset);
  return kOk;
}

int32_t Mixer::SetReverbWetLevel(uint32_t key, float level) {
  std::lock_guard lock(mutex_);
  Voice* voice = Find(key);
  if (voice == nullptr || !voice->submix || !voice->reverb) {
    return kInvalidArgument;
  }
  voice->reverb->SetWetLevel(level);
  return kOk;
}

// A voice's channels (256 samples each) through its outputs' matrices into
// the master (`frame`) or a submix's input.
void Mixer::Send(Voice& voice, const float* channels, uint32_t channel_count, float* frame) {
  for (auto& [target, matrix] : voice.outputs) {
    float* out = frame;
    uint32_t out_channels = kOutputChannels;
    if (target != kMaster) {
      Voice* submix = Find(target);
      if (submix == nullptr || !submix->submix) {
        continue;
      }
      out = submix->input.data();
      out_channels = submix->channels;
    }
    for (Matrix::Entry& entry : matrix.entries) {
      if (entry.output >= out_channels || entry.input >= channel_count) {
        entry.current = entry.target;
        continue;
      }
      MixRamp(out + size_t(entry.output) * kFrameSamples,
              channels + size_t(entry.input) * kFrameSamples, entry.current, entry.target);
      entry.current = entry.target;
    }
  }
}

// A source voice's frame: resampled from its buffer, at its volume, through
// its outputs.
void Mixer::MixSource(Voice& voice, float* frame) {
  if (!voice.has_buffer || voice.finished) {
    // Nothing to play: XAudio stops it at its next pass.
    voice.running = false;
    voice.stopping = false;
    return;
  }
  // A stopping voice: stopped at the pass after its tail; until then the
  // codec halves the volume each pass, to 0 at the last
  // (sub_8244F6F8, sub_82454798).
  float target = voice.volume;
  if (voice.stopping) {
    if (voice.stop_passes == 0) {
      voice.running = false;
      voice.stopping = false;
      return;
    }
    voice.stop_passes--;
    voice.fade_passes--;
    target = voice.fade_passes != 0 ? voice.volume_now * 0.5f : 0.0f;
  }
  // The volume over the frame: from the last frame's (at once on the
  // first).
  const float start = voice.first_frame ? target : voice.volume_now;
  const float ramp = (target - start) * (1.0f / float(kFrameSamples));
  voice.first_frame = false;
  std::vector<float> samples(size_t(kOutputChannels) * kFrameSamples, 0.0f);
  const uint32_t channels = voice.format.channels;
  bool ended = false;
  for (uint32_t i = 0; i < kFrameSamples; i++) {
    const uint64_t index = voice.position >> 32;
    if (index >= voice.frames) {
      ended = true;
      break;
    }
    // The frame after: the loop's start at the loop's end while it loops,
    // the last frame held past the end.
    uint64_t next = index + 1;
    if (voice.Looping() && next >= voice.LoopEnd()) {
      next = voice.buffer.loop_start;
    } else if (next >= voice.frames) {
      next = index;
    }
    // The weight is the fraction's top 31 bits, as the console's converter
    // takes it.
    const float fraction = float(uint32_t(voice.position) >> 1) * (1.0f / 2147483648.0f);
    const float level = start + ramp * float(i);
    for (uint32_t channel = 0; channel < channels; channel++) {
      const float a = voice.Sample(index, channel);
      const float b = voice.Sample(next, channel);
      const float sample = a * (1.0f - fraction) + b * fraction;
      samples[size_t(channel) * kFrameSamples + i] = sample * level;
    }
    voice.position += voice.step;
    if (voice.Looping() && (voice.position >> 32) >= voice.LoopEnd()) {
      voice.position -= uint64_t(voice.buffer.loop_length) << 32;
      if (voice.loops_left != 0xFFFFFFFF) {
        voice.loops_left--;
      }
    }
  }
  voice.volume_now = target;
  Send(voice, samples.data(), channels, frame);
  if (ended || (voice.position >> 32) >= voice.frames) {
    voice.running = false;
    voice.stopping = false;
    voice.finished = true;
  }
}

// A submix's frame: its effect over what was sent to it (the cars' reverb:
// one or two channels in, the front and back pairs of six out, the center
// and LFE silent, as XAudio clears the effect's output first), then its
// outputs.
void Mixer::MixSubmix(Voice& voice, float* frame) {
  std::vector<float> effect(size_t(kOutputChannels) * kFrameSamples, 0.0f);
  if (voice.reverb) {
    // Each input channel with 4 more samples readable (the reverb's copy
    // reads them; they only reach ring slots it writes before reading).
    std::array<std::array<float, kFrameSamples + 8>, 2> input{};
    const float* channels[2] = {};
    for (uint32_t c = 0; c < voice.channels; c++) {
      std::copy_n(voice.input.data() + size_t(c) * kFrameSamples, kFrameSamples, input[c].data());
      channels[c] = input[c].data();
    }
    float* outputs[4] = {effect.data(), effect.data() + kFrameSamples,
                         effect.data() + 4 * kFrameSamples, effect.data() + 5 * kFrameSamples};
    const float ones = voice.reverb_host.ones ? voice.reverb_host.ones() : 1.0f;
    voice.reverb->Process(channels, voice.channels, outputs, ones, voice.reverb_host.math);
  }
  Send(voice, effect.data(), kOutputChannels, frame);
}

void Mixer::MixFrame(float* frame) {
  std::lock_guard lock(mutex_);
  for (auto& [key, voice] : voices_) {
    if (voice->submix) {
      std::fill(voice->input.begin(), voice->input.end(), 0.0f);
    }
  }
  for (auto& [key, voice] : voices_) {
    if (!voice->submix && voice->running) {
      MixSource(*voice, frame);
    }
  }
  for (auto& [key, voice] : voices_) {
    if (voice->submix) {
      MixSubmix(*voice, frame);
    }
  }
}

}  // namespace audio::voices
