// Voice chat's engine (--native_voice, voice.cpp). The game makes one voice
// engine at start-up (Network::SetUpVoice) and calls it through its vtable
// without null checks. With the flag on the engine is SBX's null engine: it
// keeps the talkers the game registers and answers each call as the voice
// library does with no headset and no chat data, and plays nothing. The
// library's own engine, its worker thread and codecs are never reached.
// The audio engine's set-up (XAudio) also passes through the library once, to
// add its effects to the audio engine's effect table; that step is here too.

#pragma once

#include "game/guest_types.h"

namespace game {

using guest::u32_be;
using u64_be = guest::be<uint64_t>;

// The engine's set-up parameters (the game's are on Network::SetUpVoice's
// frame). A processing mode is a word naming the mode (the read-only words
// at 0x82064308, chat, and 0x8206430C, loopback); a talker takes at most two.
struct VoiceEngineParams {
  u32_be max_remote_talkers;
  u32_be max_local_talkers;
  u32_be local_modes;  // The modes' words.
  u32_be local_mode_count;
  u32_be remote_modes;
  u32_be remote_mode_count;
  uint8_t unknown_24[12];
  u32_be unknown_36;  // Handed to each remote talker by the library.
  u32_be unknown_40;
  uint8_t unknown_44[4];
};
GUEST_SIZE(VoiceEngineParams, 48);
GUEST_OFFSET(VoiceEngineParams, remote_mode_count, 20);
GUEST_OFFSET(VoiceEngineParams, unknown_36, 36);

// The voice library engine's methods, by vtable slot (the vtable at
// 0x82959B30, filled at the first engine's creation).
struct VoiceEngineSlots {
  static constexpr uint32_t kAddRef = 0;
  static constexpr uint32_t kRelease = 1;
  static constexpr uint32_t kLock = 2;  // 0 lock, 1 try, 2 unlock.
  static constexpr uint32_t kStartLocalModes = 3;
  static constexpr uint32_t kStopLocalModes = 4;
  static constexpr uint32_t kStartRemoteModes = 5;
  static constexpr uint32_t kStopRemoteModes = 6;
  static constexpr uint32_t kSetMaxDecodePackets = 7;
  static constexpr uint32_t kRegisterLocalTalker = 8;
  static constexpr uint32_t kUnregisterLocalTalker = 9;
  static constexpr uint32_t kRegisterRemoteTalker = 10;
  static constexpr uint32_t kUnregisterRemoteTalker = 11;
  static constexpr uint32_t kRemoteTalkers = 12;
  static constexpr uint32_t kIsHeadsetPresent = 13;
  static constexpr uint32_t kIsLocalTalking = 14;
  static constexpr uint32_t kIsRemoteTalking = 15;
  static constexpr uint32_t kSetRemoteOutputVoice = 16;
  // A remote talker's audio voice (r5: 0 its own, else the pair's) handed
  // an effect parameter call (sub_82442DE8).
  static constexpr uint32_t kSetRemoteEffectParameter = 17;
  static constexpr uint32_t kDataReady = 18;
  static constexpr uint32_t kLocalChatData = 19;
  static constexpr uint32_t kSetPlaybackPriority = 20;
  static constexpr uint32_t kSubmitChatData = 21;
  static constexpr uint32_t kCount = 22;
};

// The voice library's own engine (2,240 bytes), made with the flag off. Only
// what SBX's worker skip reads.
struct VoiceLibraryEngine {
  u32_be vtable;
  u32_be ref_count;
  uint8_t unknown_8[1296];
  u32_be started_event;  // Set by the worker once it runs.
  uint8_t unknown_1308[932];
};
GUEST_SIZE(VoiceLibraryEngine, 2240);
GUEST_OFFSET(VoiceLibraryEngine, started_event, 1304);

// A remote talker the game registered with the null engine.
struct NullRemoteTalker {
  u64_be id;            // 0: a free entry.
  u32_be output_voice;  // The audio voice it would play into.
  uint8_t reserved[4];
};
GUEST_SIZE(NullRemoteTalker, 16);

// SBX's null voice engine, in guest memory (the game holds its address), with
// max_remote_talkers NullRemoteTalker entries after it. It takes the library
// engine's vtable, so its methods are the library's addresses.
struct NullVoiceEngine {
  static constexpr uint32_t kMaxModes = 2;  // A talker's processing modes.

  u32_be vtable;
  u32_be ref_count;
  u32_be max_remote_talkers;
  u32_be max_local_talkers;
  u32_be free_local_talkers;  // Local talkers no user holds.
  u32_be local_talker[4];     // By user: 1 while it holds a local talker.
  u32_be local_mode_count;
  u32_be local_modes[kMaxModes];
  u32_be remote_mode_count;
  u32_be remote_modes[kMaxModes];
  u32_be max_decode_packets;
};
GUEST_SIZE(NullVoiceEngine, 64);
GUEST_OFFSET(NullVoiceEngine, ref_count, 4);
GUEST_OFFSET(NullVoiceEngine, local_talker, 20);
GUEST_OFFSET(NullVoiceEngine, max_decode_packets, 60);

// The audio engine's effect table: entries of 12 bytes, the first byte the
// effect's id.
struct AudioEffectEntry {
  uint8_t id;
  uint8_t unknown_1[11];
};
GUEST_SIZE(AudioEffectEntry, 12);

struct AudioEffectTable {
  uint8_t count;
  uint8_t unknown_1[3];
  u32_be entries;  // count AudioEffectEntry.
};
GUEST_SIZE(AudioEffectTable, 8);

// The audio engine's set-up record (XAudio's initialize hands it on).
struct AudioEngineParams {
  uint8_t unknown_0;  // Raised to at least 4 for voice.
  uint8_t unknown_1;  // Raised to at least 3 for voice.
  uint8_t unknown_2[2];
  guest::ptr<AudioEffectTable> effects;
  u32_be unknown_8;
};
GUEST_SIZE(AudioEngineParams, 12);

namespace voice {

// XHVCreateEngine's wrapper (sub_8255EA98): the engine for `params` into
// *engine; the result code. `worker_thread` (the game's is 0) would take a
// handle to the library's worker thread; the null engine has none.
uint32_t CreateEngine(guest::Guest& g, const VoiceEngineParams* params, uint32_t worker_thread,
                      u32_be* engine);

}  // namespace voice
}  // namespace game
