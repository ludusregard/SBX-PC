// SBX's audio output (audio::Output): the frames the game's audio library
// mixes, played through SDL. Each client is a mixer the library registers
// (its callback and the callback's argument); the output's own thread runs
// the mixer whenever SDL has played a frame, and the mixer hands its frame
// back (Submit). SBX's own client has no mixer: its frames start silent and
// get SBX's voices (audio::cues::MixIntoGameFrame), for when the game's XAudio
// isn't started.
//
// Who owns the thread:
// - --sbx_audio_output on with --sbx_kernel_threads: a guest thread SBX's
//   kernel makes at the first registration (output_driver.cpp), calling the
//   mixer through SBX's call table.
// - Otherwise: the SDK's host thread (native_audio.cpp), as before, calling
//   the mixer through the SDK's dispatch.
// See docs/audio.md, "XAudio and the output".

#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace audio {

// A frame as the game's XAudio mixes it: 256 samples a channel, 6 channels
// one after another, big-endian floats, at 48 kHz.
constexpr uint32_t kOutputFrequency = 48000;
constexpr uint32_t kOutputChannels = 6;
constexpr uint32_t kOutputChannelSamples = 256;
constexpr uint32_t kOutputFrameSamples = kOutputChannels * kOutputChannelSamples;
using OutputFrame = std::array<float, kOutputFrameSamples>;

// The most clients at once (the library registers one).
constexpr size_t kOutputClients = 8;

class Output {
 public:
  // The one output (never destroyed: SDL's thread may still call in at exit).
  static Output& Get();

  // Runs a client's mixer: the callback's address and the address of the
  // guest word holding its argument.
  using CallMixer = std::function<void(uint32_t callback, uint32_t argument_word)>;
  // Starts the mixer's thread, for an output whose thread starts at the first
  // registration. False when it couldn't.
  using StartThread = std::function<bool()>;

  // Before any client: the queued-frame limit (--audio_maxqframes, held to
  // 4-64) and, when the thread starts late, how to start it.
  void Open(StartThread start_thread = nullptr);
  bool IsOpen() const;

  // The mixer thread's body, until Close.
  void RunMixer(const CallMixer& call_mixer);
  // Stops the mixer thread; true when it returned within `wait`.
  bool Close(std::chrono::milliseconds wait);
  // Every client's stream closed and its argument word freed.
  void UnregisterAll();

  // A client for the mixer `callback` (0: SBX's own client), whose argument
  // is `callback_argument`. Its index, or -1 when no client is free or the
  // stream doesn't open.
  int Register(uint32_t callback, uint32_t callback_argument);
  // False when `index` isn't a client.
  bool Unregister(size_t index);
  // The client's mixed frame at `samples` (guest). False when `index` isn't
  // a client.
  bool Submit(size_t index, uint32_t samples);

  // SBX's own client (no game mixer). False when it can't open.
  bool StartHostOutput();

 private:
  Output() = default;
};

}  // namespace audio
