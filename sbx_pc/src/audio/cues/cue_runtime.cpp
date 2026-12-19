#include "audio/cues/cue_runtime.h"

#include "audio/xma_stream.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <numbers>

namespace audio::cues {

namespace {

// XACT's cue states (its sound instance's state word, 1 to 6).
enum Step : uint8_t { kCreated = 1, kPreparing, kPrepared, kPlaying, kStopping, kStopped };

uint32_t StateBits(uint8_t step) {
  switch (step) {
    case kCreated: return kCueCreated;
    case kPreparing: return kCuePreparing;
    case kPrepared: return kCuePrepared;
    case kPlaying: return kCuePlaying;
    case kStopping: return kCueStopping;
    default: return kCueStopped;
  }
}

// A sound's pitch in cents to octaves, held to two octaves either way (as
// XACT's sound constructor does).
float PitchOctaves(int16_t cents) {
  if (cents >= 2400) {
    return 2.0f;
  }
  if (cents <= -2400) {
    return -2.0f;
  }
  return float(cents) * (1.0f / 1200.0f);
}

// Milliseconds of output frames, as an event's time counts them.
uint64_t FramesToMilliseconds(uint64_t frames) {
  return frames * kFrameSamples * 1000 / kOutputRate;
}

// --- Sources ---

// PCM read in place: 16-bit signed big-endian or 8-bit unsigned. The wave
// plays from its start through the loop region's end, loops back to the
// region's start `loop_count` more times (255: forever), then plays on to
// its end, as XAudio plays the buffer XACT submits.
class PCMSource : public FrameSource {
 public:
  PCMSource(const uint8_t* data, const XWBEntry& entry, uint8_t loop_count)
      : data_(data),
        channels_(std::max(1u, entry.format.channels())),
        bytes_(entry.format.bytes_per_sample()),
        length_(WaveSamples(entry)),
        loops_left_(loop_count) {
    const WaveLoop loop = LoopOf(entry);
    loop_start_ = std::min(loop.start, length_);
    loop_end_ = uint32_t(std::min<uint64_t>(uint64_t(loop.start) + loop.length, length_));
    if (loop_count == 0 || loop_end_ <= loop_start_) {
      loops_left_ = 0;
    }
  }

  uint32_t channels() const override { return channels_; }
  bool ended() const override { return position_ >= length_ && loops_left_ == 0; }

  uint32_t Read(float* out, uint32_t frames) override {
    uint32_t done = 0;
    while (done < frames) {
      const uint32_t limit = loops_left_ != 0 ? loop_end_ : length_;
      if (position_ >= limit) {
        if (loops_left_ == 0) {
          break;
        }
        if (loops_left_ != 255) {
          loops_left_--;
        }
        position_ = loop_start_;
        continue;
      }
      for (uint32_t c = 0; c < channels_; c++) {
        const uint8_t* at = data_ + (size_t(position_) * channels_ + c) * bytes_;
        out[size_t(done) * channels_ + c] = bytes_ == 2
                                                ? float(int16_t(ReadHalf(at))) * (1.0f / 32768.0f)
                                                : (float(at[0]) - 128.0f) * (1.0f / 128.0f);
      }
      position_++;
      done++;
    }
    return done;
  }

 private:
  const uint8_t* data_;
  uint32_t channels_, bytes_, length_;
  uint32_t loop_start_ = 0, loop_end_ = 0;
  uint32_t loops_left_;
  uint32_t position_ = 0;
};

// XMA through SBX's decoder, set up as XAudio's XMA voice sets it up
// (`82453C98` over src/hooks/xma.cpp): the data from its start, and when the
// loop count isn't 0 the loop between the entry's bit offsets.
class XMASource : public FrameSource {
 public:
  bool Begin(const uint8_t* data, const XWBEntry& entry, uint8_t loop_count) {
    channels_ = std::max(1u, entry.format.channels());
    if (!stream_.Begin(data, entry.length, channels_, entry.format.rate())) {
      failed_ = true;
      return false;
    }
    if (loop_count != 0) {
      const WaveLoop loop = LoopOf(entry);
      stream_.SetLoop(loop.start_bit, loop.end_bit, loop.skip_subframes, loop.end_subframe,
                      loop_count);
    }
    stream_.DecodeAhead(kAhead);
    return true;
  }

  uint32_t channels() const override { return channels_; }
  bool ended() const override { return failed_ || !stream_.playing(); }

  uint32_t Read(float* out, uint32_t frames) override {
    uint32_t done = 0;
    while (done < frames && !failed_) {
      stream_.DecodeAhead(kAhead);
      const uint32_t count = stream_.Contiguous(frames - done);
      if (count == 0) {
        break;
      }
      const uint8_t* samples = stream_.SamplesAt(stream_.position());
      for (uint32_t i = 0; i < count * channels_; i++) {
        out[size_t(done) * channels_ + i] =
            float(int16_t(ReadHalf(samples + 2 * i))) * (1.0f / 32768.0f);
      }
      stream_.Consume(count);
      done += count;
    }
    return done;
  }

 private:
  static constexpr uint32_t kAhead = 8192;
  xma::Stream stream_;
  uint32_t channels_ = 1;
  bool failed_ = false;
};

class SilentSource : public FrameSource {
 public:
  explicit SilentSource(uint32_t channels) : channels_(channels) {}
  uint32_t channels() const override { return channels_; }
  uint32_t Read(float*, uint32_t) override { return 0; }
  bool ended() const override { return true; }

 private:
  uint32_t channels_;
};

// --- The windowed sinc ---

constexpr int kSincHalf = 16;      // taps each side
constexpr int kSincPhases = 256;   // table rows between two input frames

double BesselI0(double x) {
  double sum = 1.0, term = 1.0;
  for (int k = 1; k < 32; k++) {
    term *= (x / (2.0 * k)) * (x / (2.0 * k));
    sum += term;
  }
  return sum;
}

// Coefficients for each phase (rows kSincPhases + 1), taps -15..16 around
// the frame before the position; low-passed at `cutoff` of the input's
// Nyquist frequency.
std::vector<float> SincTable(double cutoff) {
  constexpr double kBeta = 8.0;
  constexpr int kTaps = 2 * kSincHalf;
  std::vector<float> table(size_t(kSincPhases + 1) * kTaps);
  for (int p = 0; p <= kSincPhases; p++) {
    const double fraction = double(p) / kSincPhases;
    double sum = 0.0;
    double row[kTaps];
    for (int k = 0; k < kTaps; k++) {
      const double t = double(k - (kSincHalf - 1)) - fraction;
      const double x = std::numbers::pi * cutoff * t;
      const double sinc = std::fabs(t) < 1e-9 ? 1.0 : std::sin(x) / x;
      const double r = t / kSincHalf;
      const double window = std::fabs(r) >= 1.0 ? 0.0 : BesselI0(kBeta * std::sqrt(1.0 - r * r)) / BesselI0(kBeta);
      row[k] = cutoff * sinc * window;
      sum += row[k];
    }
    for (int k = 0; k < kTaps; k++) {
      table[size_t(p) * kTaps + k] = float(row[k] / sum);
    }
  }
  return table;
}

}  // namespace

// --- Runtime objects ---

struct Runtime::WaveBank {
  XWBFile file;
};

struct Runtime::SoundBank {
  XSBFile file;
  uint32_t live_cues = 0;
  // The wave banks its index names resolved to, kept as XACT's sound bank
  // keeps them (`825AC560`).
  std::vector<const WaveBank*> wave_banks;
};

// One wave playing: frames from its source, resampled to the output rate.
struct Runtime::Voice {
  std::unique_ptr<FrameSource> source;
  uint32_t channels = 1;
  // Source frames kept from `window_start` on, interleaved.
  std::deque<float> window;
  uint64_t window_start = 0;
  uint64_t total = UINT64_MAX;  // Frames in all, once the source has ended.
  uint64_t position = 0;        // 32.32 fixed point, in source frames.
  uint64_t step = 0;
  Resampling resampling = Resampling::kConsole;
  std::vector<float> sinc;
  float gain = 0.0f;  // The gain the last frame ended on.
  bool gain_set = false;
  bool done = false;

  uint64_t WindowEnd() const { return window_start + window.size() / channels; }
  // Pulls frames from the source until `frame` is in the window or none are ready.
  void Fill(uint64_t frame) {
    float chunk[1024 * 2];
    const uint32_t per_read = uint32_t(sizeof(chunk) / sizeof(chunk[0]) / channels);
    while (WindowEnd() <= frame && total == UINT64_MAX) {
      const uint32_t got = source->Read(chunk, per_read);
      window.insert(window.end(), chunk, chunk + size_t(got) * channels);
      if (got < per_read) {
        if (source->ended()) {
          total = WindowEnd();
        }
        return;
      }
    }
  }
  // Frame `index`'s channel; 0 before the start or past the end.
  float Sample(int64_t index, uint32_t channel) const {
    if (index < int64_t(window_start) || uint64_t(index) >= WindowEnd()) {
      return 0.0f;
    }
    return window[size_t(uint64_t(index) - window_start) * channels + channel];
  }
};

struct Runtime::PlayEvent {
  XSBEvent record;
  const WaveBank* wave_bank = nullptr;
  const XWBEntry* wave = nullptr;
  std::unique_ptr<Voice> voice;  // Made at Prepare, as XACT makes its voice there.
  bool started = false;
  bool done = false;
};

struct Runtime::Track {
  float gain = 1.0f;
  std::vector<PlayEvent> events;
  // The last event of types 1-6: what XACT keeps as the track's wave event
  // (`825BAEF8`) and the properties read. -1 for none.
  int wave_event = -1;
};

struct Runtime::Cue {
  uint32_t bank = 0;
  uint16_t index = 0;
  bool has_sound = false;
  XSBSound sound = {};
  std::vector<Track> tracks;
  uint8_t step = kCreated;
  bool paused = false;
  uint64_t played_frames = 0;  // Output frames since Play, not counting paused ones.
};

template <typename List>
auto Runtime::Find(List& list, uint32_t key) -> decltype(list.begin()->second.get()) {
  for (auto& [k, value] : list) {
    if (k == key) {
      return value.get();
    }
  }
  return nullptr;
}

Runtime::Runtime(const float* gains, RuntimeOptions options)
    : gains_(gains), options_(std::move(options)) {}
Runtime::~Runtime() = default;

bool Runtime::Initialize(const uint8_t* settings, size_t size) {
  std::lock_guard lock(mutex_);
  settings_ = {};
  has_settings_ = false;
  category_volumes_.clear();
  if (settings == nullptr) {
    return true;
  }
  if (!ParseXGS(settings, size, &settings_)) {
    return false;
  }
  has_settings_ = true;
  category_volumes_.resize(settings_.categories.size());
  for (size_t i = 0; i < settings_.categories.size(); i++) {
    category_volumes_[i] = gains_[settings_.categories[i].volume];
  }
  return true;
}

// XACT's GetCategory (`825A5690`).
uint32_t Runtime::CategoryIndex(const char* name) const {
  std::lock_guard lock(mutex_);
  constexpr uint8_t kPublic = 0x2;
  if (!has_settings_) {
    return 0xFFFFFFFF;
  }
  const uint16_t index = FindName(settings_.data, settings_.size, settings_.category_names, name);
  if (index == kNoIndex || index >= settings_.categories.size() ||
      (settings_.categories[index].flags & kPublic) == 0) {
    return 0xFFFFFFFF;
  }
  return index;
}

// XACT's SetVolume (`825A5718`, `825A9430`): nothing without settings; a
// category that isn't public answers 0x8AC7000B.
int32_t Runtime::SetCategoryVolume(uint16_t category, float volume) {
  std::lock_guard lock(mutex_);
  constexpr uint8_t kPublic = 0x2;
  if (!has_settings_) {
    return kOk;
  }
  if (category >= category_volumes_.size() || (settings_.categories[category].flags & kPublic) == 0) {
    return kCategoryNotPublic;
  }
  category_volumes_[category] = gains_[settings_.categories[category].volume] * volume;
  return kOk;
}

// XACT's Pause (`825A65C8`): each cue whose sound is in the category or
// under it, unless it has stopped (`825AA218`); a sound pauses only while
// it hasn't started stopping (`825AFC20`).
int32_t Runtime::PauseCategory(uint16_t category, bool pause) {
  std::lock_guard lock(mutex_);
  constexpr uint8_t kPublic = 0x2;
  if (!has_settings_) {
    return kOk;
  }
  if (category >= settings_.categories.size() || (settings_.categories[category].flags & kPublic) == 0) {
    return kCategoryNotPublic;
  }
  for (auto& [key, cue] : cues_) {
    if (!cue->has_sound || !CategoryUnder(cue->sound.category, category)) {
      continue;
    }
    if (cue->step <= kPlaying && cue->paused != pause) {
      cue->paused = pause;
      if (options_.state_changed) {
        options_.state_changed(key, StateBits(cue->step) | (pause ? kCuePaused : 0), frames_mixed_);
      }
    }
  }
  return kOk;
}

bool Runtime::CategoryUnder(uint16_t category, uint16_t ancestor) const {
  for (size_t depth = 0; category != kNoIndex && category < settings_.categories.size() &&
                         depth <= settings_.categories.size();
       depth++) {
    if (category == ancestor) {
      return true;
    }
    category = settings_.categories[category].parent;
  }
  return false;
}

// The category's volume times its parents', from the category up
// (`825A5A68`).
float Runtime::CategoryVolume(uint16_t category) const {
  float volume = 1.0f;
  for (size_t depth = 0; category != kNoIndex && category < category_volumes_.size() &&
                         depth <= category_volumes_.size();
       depth++) {
    volume = category_volumes_[category] * volume;
    category = settings_.categories[category].parent;
  }
  return volume;
}

bool Runtime::AddWaveBank(uint32_t key, const uint8_t* data, size_t size) {
  auto bank = std::make_unique<WaveBank>();
  if (!ParseXWB(data, size, &bank->file)) {
    return false;
  }
  std::lock_guard lock(mutex_);
  wave_banks_.emplace_back(key, std::move(bank));
  return true;
}

void Runtime::RemoveWaveBank(uint32_t key) {
  std::lock_guard lock(mutex_);
  WaveBank* bank = Find(wave_banks_, key);
  if (bank == nullptr) {
    return;
  }
  // Waves playing from it end where they are.
  for (auto& [cue_key, cue] : cues_) {
    for (Track& track : cue->tracks) {
      for (PlayEvent& event : track.events) {
        if (event.wave_bank == bank) {
          event.voice.reset();
          event.wave = nullptr;
          event.wave_bank = nullptr;
          event.done = true;
        }
      }
    }
  }
  for (auto& [bank_key, sound_bank] : sound_banks_) {
    for (const WaveBank*& found : sound_bank->wave_banks) {
      if (found == bank) {
        found = nullptr;
      }
    }
  }
  std::erase_if(wave_banks_, [&](const auto& entry) { return entry.first == key; });
}

bool Runtime::HasWaveBank(uint32_t key) const {
  std::lock_guard lock(mutex_);
  return Find(wave_banks_, key) != nullptr;
}

bool Runtime::AddSoundBank(uint32_t key, const uint8_t* data, size_t size) {
  auto bank = std::make_unique<SoundBank>();
  if (!ParseXSB(data, size, &bank->file)) {
    return false;
  }
  bank->wave_banks.assign(bank->file.wave_bank_count, nullptr);
  std::lock_guard lock(mutex_);
  sound_banks_.emplace_back(key, std::move(bank));
  return true;
}

void Runtime::RemoveSoundBank(uint32_t key, std::vector<uint32_t>* cues_destroyed) {
  std::lock_guard lock(mutex_);
  std::erase_if(cues_, [&](const auto& entry) {
    if (entry.second->bank != key) {
      return false;
    }
    if (cues_destroyed != nullptr) {
      cues_destroyed->push_back(entry.first);
    }
    return true;
  });
  std::erase_if(sound_banks_, [&](const auto& entry) { return entry.first == key; });
}

bool Runtime::HasSoundBank(uint32_t key) const {
  std::lock_guard lock(mutex_);
  return Find(sound_banks_, key) != nullptr;
}

uint32_t Runtime::SoundBankState(uint32_t key) const {
  std::lock_guard lock(mutex_);
  const SoundBank* bank = Find(sound_banks_, key);
  return bank != nullptr && bank->live_cues != 0 ? 1 : 0;
}

uint16_t Runtime::CueIndex(uint32_t key, const char* name) const {
  std::lock_guard lock(mutex_);
  const SoundBank* bank = Find(sound_banks_, key);
  if (bank == nullptr) {
    return kNoIndex;
  }
  return FindName(bank->file.data, bank->file.size, bank->file.cue_names, name);
}

std::string Runtime::SoundBankName(uint32_t key) const {
  std::lock_guard lock(mutex_);
  const SoundBank* bank = Find(sound_banks_, key);
  return bank != nullptr ? std::string(bank->file.name) : std::string();
}

std::vector<std::string> Runtime::SoundBankUnsupported(uint32_t key) const {
  std::lock_guard lock(mutex_);
  const SoundBank* bank = Find(sound_banks_, key);
  return bank != nullptr ? UnsupportedParts(bank->file) : std::vector<std::string>();
}

// The sound bank's wave bank `index`: the first prepared wave bank of that
// name, in the order they were made, kept once found (`825AC560`, `825A58F0`).
const Runtime::WaveBank* Runtime::FindWaveBank(SoundBank& bank, uint8_t index) {
  if (index >= bank.wave_banks.size()) {
    return nullptr;
  }
  if (bank.wave_banks[index] != nullptr) {
    return bank.wave_banks[index];
  }
  const char* name = bank.file.WaveBankName(index);
  for (auto& [key, wave_bank] : wave_banks_) {
    if (std::strncmp(wave_bank->file.name, name, 64) == 0) {
      bank.wave_banks[index] = wave_bank.get();
      return wave_bank.get();
    }
  }
  return nullptr;
}

std::unique_ptr<Runtime::Voice> Runtime::StartVoice(const Cue& cue, const PlayEvent& event) {
  auto voice = std::make_unique<Voice>();
  const XWBEntry& entry = *event.wave;
  const uint8_t* data = event.wave_bank->file.data + event.wave_bank->file.wave_data + entry.offset;
  const uint8_t loop_count = event.record.loop_count;
  const uint32_t channels = std::max(1u, entry.format.channels());
  if (entry.format.codec() == Codec::kXMA && channels == 2 && options_.replace_music) {
    WaveStart start;
    start.data = data;
    start.size = entry.length;
    start.channels = channels;
    start.rate = entry.format.rate();
    start.codec = Codec::kXMA;
    start.loop_count = loop_count;
    voice->source = options_.replace_music(start);
  }
  if (!voice->source) {
    if (entry.format.codec() == Codec::kPCM) {
      voice->source = std::make_unique<PCMSource>(data, entry, loop_count);
    } else if (entry.format.codec() == Codec::kXMA) {
      auto xma = std::make_unique<XMASource>();
      if (xma->Begin(data, entry, loop_count)) {
        voice->source = std::move(xma);
      }
    }
  }
  if (!voice->source) {
    voice->source = std::make_unique<SilentSource>(channels);
  }
  voice->channels = voice->source->channels();
  // The frequency ratio as XAudio keeps it (a float), stepped in 32.32.
  const float ratio = float(entry.format.rate()) * std::exp2(PitchOctaves(cue.sound.pitch)) /
                      float(kOutputRate);
  voice->step = uint64_t(double(ratio) * 4294967296.0);
  voice->resampling = options_.resampling;
  if (voice->resampling == Resampling::kSinc) {
    voice->sinc = SincTable(0.97 * std::min(1.0, 1.0 / double(ratio)));
  }
  return voice;
}

int32_t Runtime::Prepare(uint32_t bank_key, uint16_t index, uint32_t cue_key) {
  std::lock_guard lock(mutex_);
  SoundBank* bank = Find(sound_banks_, bank_key);
  if (bank == nullptr) {
    return kInvalidArgument;
  }
  if (index == kNoIndex || index >= bank->file.CueCount() || index >= bank->file.cues.size()) {
    return kInvalidCueIndex;
  }
  auto cue = std::make_unique<Cue>();
  cue->bank = bank_key;
  cue->index = index;
  // The cue's class and sound (`825ABF90`, `825B2668`, `825B2778`).
  // Interactive cues and variation tables aren't played (silent cues).
  const XSBCue& record = bank->file.cues[index];
  const bool direct = (record.flags & XSBCue::kInteractive) == 0 &&
                      ((record.flags & XSBCue::kComplexClass) == 0 ||
                       (record.flags & XSBCue::kDirectSound) != 0);
  if (direct && ReadSound(bank->file, record.sound, &cue->sound)) {
    cue->has_sound = true;
    std::vector<XSBTrack> tracks;
    if (ReadTracks(bank->file, record.sound, cue->sound, &tracks)) {
      for (const XSBTrack& source : tracks) {
        Track track;
        // The track's volume (`825B5C88`, `825B5BA0`): its byte's gain, at
        // least 0; a simple sound's track 1.0.
        track.gain = source.has_volume ? std::max(gains_[source.volume], 0.0f) : 1.0f;
        for (const XSBEvent& event : source.events) {
          if (event.IsWaveEvent()) {
            track.wave_event = int(track.events.size());
          }
          if (!event.PlaysWave() && !event.IsWaveEvent()) {
            continue;  // Not played (UnsupportedParts names them).
          }
          PlayEvent play;
          play.record = event;
          if (event.PlaysWave()) {
            // The play-wave event's prepare (`825BDC28`): its wave bank,
            // then its wave (`825B4420`).
            play.wave_bank = FindWaveBank(*bank, event.wave_bank);
            if (play.wave_bank == nullptr) {
              return kWaveBankNotFound;
            }
            if (event.wave_index >= play.wave_bank->file.entries.size()) {
              return kInvalidWaveIndex;
            }
            play.wave = &play.wave_bank->file.entries[event.wave_index];
          }
          track.events.push_back(std::move(play));
        }
        cue->tracks.push_back(std::move(track));
      }
    }
  }
  for (Track& track : cue->tracks) {
    for (PlayEvent& event : track.events) {
      if (event.wave != nullptr) {
        event.voice = StartVoice(*cue, event);
      }
    }
  }
  // Preparing, then prepared in the same call: every wave is in memory.
  cue->step = kPrepared;
  bank->live_cues++;
  if (options_.state_changed) {
    options_.state_changed(cue_key, kCuePrepared, frames_mixed_);
  }
  cues_.emplace_back(cue_key, std::move(cue));
  return kOk;
}

bool Runtime::HasCue(uint32_t key) const {
  std::lock_guard lock(mutex_);
  return Find(cues_, key) != nullptr;
}

void Runtime::SetStep(uint32_t key, Cue& cue, uint8_t step) {
  cue.step = step;
  if (options_.state_changed) {
    options_.state_changed(key, StateBits(step) | (cue.paused ? kCuePaused : 0), frames_mixed_);
  }
}

// Play (`825B1030`): playing at once; its events start from the next frame.
int32_t Runtime::Play(uint32_t key) {
  std::lock_guard lock(mutex_);
  Cue* cue = Find(cues_, key);
  if (cue == nullptr) {
    return kInvalidArgument;
  }
  if (cue->step != kPrepared) {
    return kInvalidUsage;
  }
  cue->played_frames = 0;
  SetStep(key, *cue, kPlaying);
  return kOk;
}

int32_t Runtime::Stop(uint32_t key, uint32_t flags) {
  std::lock_guard lock(mutex_);
  Cue* cue = Find(cues_, key);
  if (cue == nullptr) {
    return kInvalidArgument;
  }
  if (cue->step == kStopped || cue->step == kStopping) {
    return kOk;
  }
  // Stopping now; stopped at the next frame update. A stop that isn't
  // immediate would play the sound's release; SBX's sounds have none, so it
  // stops the voices the same way.
  (void)flags;
  for (Track& track : cue->tracks) {
    for (PlayEvent& event : track.events) {
      event.voice.reset();
      event.done = true;
    }
  }
  SetStep(key, *cue, kStopping);
  return kOk;
}

uint32_t Runtime::State(uint32_t key) const {
  std::lock_guard lock(mutex_);
  const Cue* cue = Find(cues_, key);
  if (cue == nullptr) {
    return kCueStopped;
  }
  return StateBits(cue->step) | (cue->paused ? kCuePaused : 0);
}

void Runtime::Destroy(uint32_t key) {
  std::lock_guard lock(mutex_);
  Cue* cue = Find(cues_, key);
  if (cue == nullptr) {
    return;
  }
  SoundBank* bank = Find(sound_banks_, cue->bank);
  if (bank != nullptr && bank->live_cues != 0) {
    bank->live_cues--;
  }
  std::erase_if(cues_, [&](const auto& entry) { return entry.first == key; });
}

// The cue properties call (`825AAF28`): the sound's category and priority,
// then every track: the first track's wave index and length, the most
// channels and the most loops of any track's wave event.
CueProperties Runtime::Properties(uint32_t key) const {
  std::lock_guard lock(mutex_);
  CueProperties properties;
  const Cue* cue = Find(cues_, key);
  if (cue == nullptr || !cue->has_sound) {
    return properties;
  }
  properties.category = cue->sound.category;
  properties.priority = cue->sound.priority;
  uint8_t tracks = 0;
  for (const Track& track : cue->tracks) {
    if (track.wave_event >= 0) {
      const PlayEvent& event = track.events[size_t(track.wave_event)];
      if (event.wave != nullptr) {
        if (tracks == 0) {
          properties.wave_index = event.record.wave_index;
          properties.wave_milliseconds = WaveMilliseconds(*event.wave);
        }
        properties.channels = std::max(properties.channels, uint8_t(event.wave->format.channels()));
      }
      properties.loop_count = std::max(properties.loop_count, event.record.loop_count);
    }
    tracks++;
  }
  properties.track_count = tracks;
  return properties;
}

// XACT's per-frame update of a cue: a playing cue's events start once their
// time has come; it's stopped once every event has played out.
void Runtime::UpdateCue(uint32_t key, Cue& cue) {
  if (cue.step != kPlaying && cue.step != kStopping) {
    return;
  }
  bool all_done = true;
  if (cue.step == kPlaying) {
    const uint64_t milliseconds = FramesToMilliseconds(cue.played_frames);
    for (Track& track : cue.tracks) {
      for (PlayEvent& event : track.events) {
        if (!event.started && !cue.paused && event.record.time <= milliseconds) {
          event.started = true;
          if (event.voice == nullptr) {
            event.done = true;
          }
        }
        if (event.started && event.voice != nullptr && event.voice->done) {
          event.voice.reset();
          event.done = true;
        }
        all_done = all_done && event.done;
      }
    }
  }
  if (all_done) {
    SetStep(key, cue, kStopped);
  }
}

void Runtime::MixVoice(Voice& voice, float gain, float* frame) {
  // The volume moves from the last frame's to this one's over the frame.
  const float start = voice.gain_set ? voice.gain : gain;
  const float ramp = (gain - start) * (1.0f / float(kFrameSamples));
  voice.gain = gain;
  voice.gain_set = true;
  const int64_t reach = voice.resampling == Resampling::kSinc ? kSincHalf : 1;
  const uint32_t channels = std::min(voice.channels, 2u);
  for (uint32_t i = 0; i < kFrameSamples; i++) {
    const uint64_t index = voice.position >> 32;
    voice.Fill(index + uint64_t(reach));
    if (index >= voice.total) {
      voice.done = true;
      return;
    }
    if (index >= voice.WindowEnd()) {
      return;  // Not decoded yet: silence until it is.
    }
    const float level = start + ramp * float(i);
    for (uint32_t channel = 0; channel < channels; channel++) {
      float sample;
      if (voice.resampling == Resampling::kConsole) {
        // The weight is the fraction's top 31 bits, as the console's mixer
        // takes it; past the last frame the last frame holds.
        const float fraction = float(uint32_t(voice.position) >> 1) * (1.0f / 2147483648.0f);
        const float a = voice.Sample(int64_t(index), channel);
        const float b = index + 1 < voice.total ? voice.Sample(int64_t(index) + 1, channel) : a;
        sample = a * (1.0f - fraction) + b * fraction;
      } else {
        const double phase = double(uint32_t(voice.position)) * (kSincPhases / 4294967296.0);
        const int row = int(phase);
        const float blend = float(phase - row);
        const float* low = voice.sinc.data() + size_t(row) * 2 * kSincHalf;
        const float* high = low + 2 * kSincHalf;
        sample = 0.0f;
        for (int k = 0; k < 2 * kSincHalf; k++) {
          const float weight = low[k] + (high[k] - low[k]) * blend;
          sample += weight * voice.Sample(int64_t(index) + k - (kSincHalf - 1), channel);
        }
      }
      sample *= level;
      if (voice.channels == 1) {
        for (uint32_t out = 0; out < kOutputChannels; out++) {
          frame[out * kFrameSamples + i] += sample * options_.mono_levels[out];
        }
      } else {
        frame[channel * kFrameSamples + i] += sample;
      }
    }
    voice.position += voice.step;
  }
  // Frames no longer reachable go.
  const uint64_t keep = (voice.position >> 32) > uint64_t(kSincHalf) ? (voice.position >> 32) - kSincHalf : 0;
  while (voice.window_start < keep && voice.window.size() >= voice.channels) {
    voice.window.erase(voice.window.begin(), voice.window.begin() + voice.channels);
    voice.window_start++;
  }
  if ((voice.position >> 32) >= voice.total) {
    voice.done = true;
  }
}

void Runtime::MixFrame(float* frame) {
  std::lock_guard lock(mutex_);
  for (auto& [key, cue] : cues_) {
    UpdateCue(key, *cue);
  }
  for (auto& [key, cue] : cues_) {
    if (cue->step != kPlaying || cue->paused) {
      continue;
    }
    // A voice's volume (`825B0AF8`, `825B5208`): the categories', the
    // sound's, then the track's.
    const float sound = CategoryVolume(cue->sound.category) * gains_[cue->sound.volume];
    for (Track& track : cue->tracks) {
      for (PlayEvent& event : track.events) {
        if (event.started && !event.done && event.voice != nullptr && !event.voice->done) {
          MixVoice(*event.voice, sound * track.gain, frame);
        }
      }
    }
    cue->played_frames++;
  }
  frames_mixed_++;
}

void Runtime::TakeAllKeys(std::vector<uint32_t>* keys) {
  std::lock_guard lock(mutex_);
  for (auto& [key, cue] : cues_) {
    keys->push_back(key);
  }
  for (auto& [key, bank] : sound_banks_) {
    keys->push_back(key);
  }
  for (auto& [key, bank] : wave_banks_) {
    keys->push_back(key);
  }
  cues_.clear();
  sound_banks_.clear();
  wave_banks_.clear();
}

uint64_t Runtime::frames_mixed() const {
  std::lock_guard lock(mutex_);
  return frames_mixed_;
}

}  // namespace audio::cues
