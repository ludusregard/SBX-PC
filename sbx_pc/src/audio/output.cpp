// SBX's audio output (output.h). The game's XAudio mixes 6-channel frames in
// guest code and hands them to its render driver; here one thread runs each
// client's mixer whenever SDL has played a frame, and sleeps on a condition
// variable otherwise (the SDK's Audio Worker polled a 9-handle wait, most of
// a core). SDL's audio thread converts each frame for the device (5.1 or the
// stereo fold, output_mix.h), adds the playing movie's sound, and gives the
// mixer a credit for each frame played.

#include "audio/output.h"

#include "audio/cues/cue_runtime.h"
#include "audio/output_mix.h"
#include "base/log.h"
#include "base/settings.h"
#include "game/memory.h"
#include "guest.h"
#include "hooks/intro_movie.h"
#ifdef SBX_RENDERER
#include "movies/player.h"
#endif

#include <rex/system/xmemory.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

// The names and places ReXGlue's cvars had; base/log_sdk.cpp hands them on to
// the SDK too (its audio system read audio_maxqframes).
SBX_SETTING_INT(audio_maxqframes, 8, "Game", "Audio",
                "Max buffered audio frames (range 4-64). Lower reduces latency but may cause "
                "stuttering.",
                sbx::kRestart);
SBX_SETTING_BOOL(audio_mute, false, "Game", "Audio", "Mute audio output");

SBX_SETTING_BOOL(log_audio_stats, false, "Logging", "Audio",
                 "Every 10 s, each audio client's frames played and gaps.");

namespace audio {
namespace {

struct Client {
  bool in_use = false;
  uint32_t callback = 0;
  // Guest word holding the callback's argument; the callback gets its address.
  uint32_t argument_word = 0;
  // Mixer calls allowed before SDL plays another frame.
  uint32_t credits = 0;
  std::deque<std::unique_ptr<OutputFrame>> queued;
  std::vector<std::unique_ptr<OutputFrame>> unused;
  SDL_AudioStream* stream = nullptr;
  int device_channels = 2;
  uint64_t frames_played = 0;
  uint64_t silence_fills = 0;
  uint64_t logged_frames_played = 0;
  uint64_t logged_silence_fills = 0;
  std::chrono::steady_clock::time_point logged_at = {};
};

struct State {
  std::mutex mutex;
  std::condition_variable wake;
  std::condition_variable mixer_left;
  bool open = false;
  bool running = false;
  bool mixing = false;  // the mixer thread is inside RunMixer
  bool thread_started = false;
  uint32_t queued_frames_limit = 8;
  Output::StartThread start_thread;
  std::array<Client, kOutputClients> clients;
};

State& Shared() {
  static State* state = new State();
  return *state;
}

// A frame to fill: one played before, or a new one.
std::unique_ptr<OutputFrame> TakeFrame(Client& client) {
  if (client.unused.empty()) {
    return std::make_unique<OutputFrame>();
  }
  std::unique_ptr<OutputFrame> frame = std::move(client.unused.back());
  client.unused.pop_back();
  return frame;
}

// SDL's audio thread: plays queued frames (silence when there are none)
// and gives the mixer a credit for each frame played.
void StreamCallback(void* userdata, SDL_AudioStream* stream, int additional_amount, int) {
  State& state = Shared();
  const size_t index = reinterpret_cast<size_t>(userdata);
  std::array<float, kOutputFrameSamples> data;
  static const OutputFrame kSilence{};
  bool played = false;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    Client& client = state.clients[index];
    const int len = int(sizeof(float)) * int(kOutputChannelSamples) * client.device_channels;
    while (additional_amount > 0) {
      // The playing movie's stereo, added to the front channels.
      std::array<float, 2 * kOutputChannelSamples> movie{};
#ifdef SBX_RENDERER
      movies::MixSoundingAudio(movie.data(), kOutputChannelSamples);
#endif
      auto convert = [&](const OutputFrame& frame) {
        if (SBX_GET(audio_mute)) {
          std::memset(data.data(), 0, len);
        } else if (client.device_channels == 6) {
          ToInterleaved51(frame.data(), kOutputChannelSamples, data.data(), movie.data());
        } else {
          ToInterleavedStereo(frame.data(), kOutputChannelSamples, data.data(), movie.data());
        }
      };
      if (hooks::IntroMovie_HoldsGameAudio()) {
        // During the intro the game's audio is paused, not muted: frames
        // stay queued and give no credit, so the mixer and music stand still.
        convert(kSilence);
      } else if (client.queued.empty()) {
        convert(kSilence);
        client.silence_fills++;
      } else {
        std::unique_ptr<OutputFrame> frame = std::move(client.queued.front());
        client.queued.pop_front();
        convert(*frame);
        client.unused.push_back(std::move(frame));
        client.credits++;
        client.frames_played++;
        played = true;
      }
      if (!SDL_PutAudioStreamData(stream, data.data(), len)) {
        SBX_LOG_ERROR("native audio: SDL_PutAudioStreamData failed: {}", SDL_GetError());
        break;
      }
      additional_amount -= len;
    }
    // Silence fills are frames the mixer didn't have ready: heard as gaps.
    auto now = std::chrono::steady_clock::now();
    if (client.logged_at == std::chrono::steady_clock::time_point{}) {
      client.logged_at = now;
    } else if (now - client.logged_at >= std::chrono::seconds(10)) {
      SBX_LOG_INFO_IF(log_audio_stats,
                      "native audio: client {}: {} frames played, {} silence fills in {:.1f} s; {} "
                      "queued",
                      index, client.frames_played - client.logged_frames_played,
                      client.silence_fills - client.logged_silence_fills,
                      std::chrono::duration<double>(now - client.logged_at).count(),
                      client.queued.size());
      client.logged_frames_played = client.frames_played;
      client.logged_silence_fills = client.silence_fills;
      client.logged_at = now;
    }
  }
  if (played) {
    state.wake.notify_one();
  }
}

// The default playback device: 6 channels, or the stereo fold for a stereo
// (or mono) device, as the SDK's driver did.
bool OpenStream(size_t index, SDL_AudioStream** out_stream, int* out_channels) {
  if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    SBX_LOG_ERROR("native audio: SDL_InitSubSystem(SDL_INIT_AUDIO) failed: {}", SDL_GetError());
    return false;
  }
  SDL_AudioSpec spec = {};
  spec.freq = kOutputFrequency;
  spec.format = SDL_AUDIO_F32LE;
  spec.channels = kOutputChannels;
  auto* userdata = reinterpret_cast<void*>(index);
  SDL_AudioStream* stream =
      SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, StreamCallback, userdata);
  SDL_AudioSpec device_spec = {};
  if (stream &&
      !SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &device_spec, nullptr)) {
    device_spec = spec;
  }
  if (stream && device_spec.channels <= 2) {
    SDL_DestroyAudioStream(stream);
    spec.channels = 2;
    stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, StreamCallback,
                                       userdata);
  }
  if (!stream) {
    SBX_LOG_ERROR("native audio: SDL_OpenAudioDeviceStream failed: {}", SDL_GetError());
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return false;
  }
  const char* name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(stream));
  SBX_LOG_INFO("native audio: endpoint '{}': {} ch, {} Hz; submitting {} ch", name ? name : "?",
               device_spec.channels, device_spec.freq, spec.channels);
  *out_stream = stream;
  *out_channels = spec.channels;
  return true;
}

// The argument word lives in the kernel's own heap, as the SDK kept it (the game's
// memory: ReXGlue's or SBX's with sbx_memory).
uint32_t AllocateArgumentWord(uint32_t value) {
  const uint32_t word = game::memory::AllocateSystemBlock(4);
  *guest::At<guest::u32_be>(word) = value;
  return word;
}

void FreeArgumentWord(uint32_t word) {
  if (word != 0) {
    game::memory::FreeSystemBlock(word);
  }
}

}  // namespace

Output& Output::Get() {
  static Output output;
  return output;
}

void Output::Open(StartThread start_thread) {
  State& state = Shared();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.queued_frames_limit = uint32_t(std::clamp<int32_t>(SBX_GET(audio_maxqframes), 4, 64));
  state.start_thread = std::move(start_thread);
  state.thread_started = state.start_thread == nullptr;
  state.running = true;
  state.open = true;
  SBX_LOG_INFO("native audio: started ({} frames queued at most)", state.queued_frames_limit);
}

bool Output::IsOpen() const {
  State& state = Shared();
  std::lock_guard<std::mutex> lock(state.mutex);
  return state.open;
}

// Runs each client's mixer while it has credits. The mixer calls Submit
// before returning; SBX's own client (callback 0) is mixed here.
void Output::RunMixer(const CallMixer& call_mixer) {
  State& state = Shared();
  std::unique_lock<std::mutex> lock(state.mutex);
  state.mixing = true;
  while (state.running) {
    size_t index = kOutputClients;
    for (size_t i = 0; i < kOutputClients; i++) {
      if (state.clients[i].in_use && state.clients[i].credits) {
        index = i;
        break;
      }
    }
    if (index == kOutputClients) {
      state.wake.wait(lock);
      continue;
    }
    Client& client = state.clients[index];
    client.credits--;
    if (client.callback == 0) {
      // SBX's own client (no game mixer): a silent frame and SBX's voices.
      std::unique_ptr<OutputFrame> frame = TakeFrame(client);
      lock.unlock();
      frame->fill(0.0f);
      cues::MixIntoGameFrame(reinterpret_cast<uint8_t*>(frame->data()));
      lock.lock();
      if (state.clients[index].in_use) {
        state.clients[index].queued.push_back(std::move(frame));
      }
      continue;
    }
    const uint32_t callback = client.callback;
    const uint32_t argument_word = client.argument_word;
    lock.unlock();
    call_mixer(callback, argument_word);
    lock.lock();
  }
  state.mixing = false;
  state.mixer_left.notify_all();
}

bool Output::Close(std::chrono::milliseconds wait) {
  State& state = Shared();
  std::unique_lock<std::mutex> lock(state.mutex);
  if (!state.running) {
    return true;
  }
  state.running = false;
  state.wake.notify_all();
  // The thread may be inside the game's mixer; give it time to return.
  return state.mixer_left.wait_for(lock, wait, [&] { return !state.mixing; });
}

void Output::UnregisterAll() {
  State& state = Shared();
  for (size_t i = 0; i < kOutputClients; i++) {
    bool in_use;
    {
      std::lock_guard<std::mutex> lock(state.mutex);
      in_use = state.clients[i].in_use;
    }
    if (in_use) {
      Unregister(i);
    }
  }
  std::lock_guard<std::mutex> lock(state.mutex);
  state.open = false;
}

int Output::Register(uint32_t callback, uint32_t callback_argument) {
  State& state = Shared();
  size_t index = kOutputClients;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    for (size_t i = 0; i < kOutputClients; i++) {
      if (!state.clients[i].in_use) {
        index = i;
        break;
      }
    }
  }
  if (index == kOutputClients) {
    SBX_LOG_ERROR("native audio: no free client for callback {:08X}", callback);
    return -1;
  }
  SDL_AudioStream* stream = nullptr;
  int device_channels = 2;
  if (!OpenStream(index, &stream, &device_channels)) {
    return -1;
  }
  const uint32_t argument_word = AllocateArgumentWord(callback_argument);
  StartThread start_thread;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    Client& client = state.clients[index];
    client = {};
    client.in_use = true;
    client.callback = callback;
    client.argument_word = argument_word;
    client.credits = state.queued_frames_limit;
    client.stream = stream;
    client.device_channels = device_channels;
    if (!state.thread_started) {
      state.thread_started = true;
      start_thread = state.start_thread;
    }
  }
  SBX_LOG_INFO("native audio: client {} registered: callback {:08X}, argument {:08X}", index,
               callback, callback_argument);
  if (start_thread && !start_thread()) {
    SBX_LOG_ERROR("native audio: the mixer's thread didn't start; no sound");
  }
  SDL_ResumeAudioDevice(SDL_GetAudioStreamDevice(stream));
  state.wake.notify_all();
  return int(index);
}

bool Output::Unregister(size_t index) {
  State& state = Shared();
  if (index >= kOutputClients) {
    return false;
  }
  // Destroy the stream outside our lock: its SDL callback takes it.
  SDL_AudioStream* stream;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.clients[index].in_use) {
      return false;
    }
    stream = state.clients[index].stream;
    state.clients[index].stream = nullptr;
  }
  if (stream) {
    SDL_DestroyAudioStream(stream);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
  }
  uint32_t argument_word;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    Client& client = state.clients[index];
    SBX_LOG_INFO("native audio: client {} unregistered ({} frames played, {} silence fills)",
                 index, client.frames_played, client.silence_fills);
    argument_word = client.argument_word;
    client = {};
  }
  FreeArgumentWord(argument_word);
  return true;
}

bool Output::Submit(size_t index, uint32_t samples) {
  State& state = Shared();
  if (index >= kOutputClients) {
    return false;
  }
  std::lock_guard<std::mutex> lock(state.mutex);
  Client& client = state.clients[index];
  if (!client.in_use) {
    return false;
  }
  const float* input = reinterpret_cast<const float*>(guest::Host(samples));
  std::unique_ptr<OutputFrame> frame = TakeFrame(client);
  std::memcpy(frame->data(), input, sizeof(OutputFrame));
  // SBX's cue runtime's voices (--native_audio_runtime) added to XAudio's mix, and
  // the frame recorded (--audio_record).
  cues::MixIntoGameFrame(reinterpret_cast<uint8_t*>(frame->data()));
  client.queued.push_back(std::move(frame));
  return true;
}

bool Output::StartHostOutput() {
  if (!IsOpen()) {
    SBX_LOG_ERROR("native audio: no audio output for SBX's own client");
    return false;
  }
  return Register(0, 0) >= 0;
}

}  // namespace audio
