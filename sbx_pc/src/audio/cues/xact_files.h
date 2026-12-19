// The game's XACT files as SBX's cue runtime reads them, in place in the
// buffers the game loaded: the global settings (XGS), sound banks (XSB) and
// in-memory wave banks (XWB), all big-endian, tool version 37. The offsets are
// the ones the recompiled XACT reads. docs/audio.md, "Formats".

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace audio::cues {

// Big-endian reads.
inline uint16_t ReadHalf(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
inline uint32_t ReadWord(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

constexpr uint16_t kNoIndex = 0xFFFF;

// XACT's name hash (the engine's string hash): the sound banks' cue names and
// the global settings' category names are found through it.
uint16_t NameHash(const char* name, uint16_t buckets);

// A hashed name table: `buckets` halfwords (an entry index or 0xFFFF), then
// 6-byte entries (the name's offset from the file's start, the next entry).
// The index answered is the entry's distance from the end of the bucket
// halfwords, in entries, as XACT works it out.
struct NameTable {
  bool present = false;  // The file's flag byte, bit 0.
  uint16_t buckets = 0;
  uint32_t table = 0;    // Offset of the bucket halfwords.
  uint32_t entries = 0;  // Offset of the entries.
};
uint16_t FindName(const uint8_t* file, size_t size, const NameTable& table, const char* name);

// --- Global settings (XGS) ---

struct XGSCategory {
  uint8_t max_instances;  // +0
  uint16_t parent;        // +6; 0xFFFF for none
  uint8_t volume;         // +8, an index into the gain table
  uint8_t flags;          // +9; bit 1: the game may look it up by name
};

struct XGSFile {
  const uint8_t* data = nullptr;
  size_t size = 0;
  std::vector<XGSCategory> categories;
  uint16_t variable_count = 0;
  NameTable category_names;
};

// False when the bytes are too short for what the header says.
bool ParseXGS(const uint8_t* data, size_t size, XGSFile* out);

// --- Sound banks (XSB) ---

// A cue's record. Simple cues: 5 bytes (flags, the sound's offset); complex
// cues: 15 bytes, the same two fields first. Prepare picks the cue's class by
// the flags: bit 1 interactive, bit 0 complex class. A complex-class cue with
// bit 2 names its sound directly; without it +1 is a variation table.
struct XSBCue {
  uint8_t flags;
  uint32_t sound;  // The sound's offset in the file (or the variation table's).

  static constexpr uint8_t kComplexClass = 0x01;
  static constexpr uint8_t kInteractive = 0x02;
  static constexpr uint8_t kDirectSound = 0x04;
};

// An event of a track's event list. The first word: the type in bits 0-4,
// the time in milliseconds in bits 5-28, bit 29 set when there is no previous
// event (else +6 is its index). Each type's record length is the sound
// bank's event iterator's (`825AD2A0`).
struct XSBEvent {
  uint8_t type = 0;
  uint32_t time = 0;
  uint32_t offset = 0;  // The record's offset in the file.
  // A play-wave event (types 1, 2, 4, 5): +8 the wave, +10 the sound bank's
  // wave bank index, +11 the loop count (255 forever).
  uint16_t wave_index = 0;
  uint8_t wave_bank = 0;
  uint8_t loop_count = 0;

  bool PlaysWave() const { return type == 1 || type == 2 || type == 4 || type == 5; }
  // Types 1-6 are the ones XACT keeps as a track's wave event (the last one).
  bool IsWaveEvent() const { return type >= 1 && type <= 6; }
};

struct XSBTrack {
  uint8_t volume = 0;  // An index into the gain table; a simple sound's one track has none (1.0).
  bool has_volume = false;
  std::vector<XSBEvent> events;
};

// A sound record.
struct XSBSound {
  uint8_t flags = 0;     // +0. Bit 0 complex (tracks); bits 1-3 RPC data; bit 4 DSP data.
  uint16_t category = 0;  // +1
  uint8_t volume = 0;     // +3, an index into the gain table
  int16_t pitch = 0;      // +4, in cents
  uint8_t priority = 0;   // +6
  uint16_t length = 0;    // +7, the record's length
  // A simple sound's wave (+9, +11).
  uint16_t wave_index = 0;
  uint8_t wave_bank = 0;

  static constexpr uint8_t kComplex = 0x01;
  static constexpr uint8_t kRuntimeParameters = 0x0E;
  static constexpr uint8_t kEffects = 0x10;
};

struct XSBFile {
  const uint8_t* data = nullptr;
  size_t size = 0;
  uint16_t simple_cue_count = 0;   // +9
  uint16_t complex_cue_count = 0;  // +11
  uint8_t wave_bank_count = 0;     // +17
  uint32_t wave_bank_names = 0;    // +50: 64 bytes each
  NameTable cue_names;             // +8 bit 0, +15, +54, +58
  std::vector<XSBCue> cues;        // Every cue, simple then complex, in index order.
  char name[65] = {};              // +74

  uint32_t CueCount() const { return uint16_t(simple_cue_count + complex_cue_count); }
  const char* WaveBankName(uint8_t index) const {
    return reinterpret_cast<const char*>(data + wave_bank_names + 64u * index);
  }
};

bool ParseXSB(const uint8_t* data, size_t size, XSBFile* out);
bool ReadSound(const XSBFile& bank, uint32_t offset, XSBSound* out);

// The record length of an event of `type` at `record` (its variable-length
// types read their count), 0 for a type XACT has no event for (above 20).
uint32_t EventRecordLength(const uint8_t* record, uint8_t type);

// A sound's tracks as XACT prepares them. A simple sound gets one track with
// one play-wave event of its own (type 1, time 0, loop count 0), as XACT's
// simple sound builds it (`825B1F00`); a complex sound's tracks follow its
// track count (+9) at +10, 5 bytes each (+0 the volume byte, +1 the event
// list: a count byte, then the events). False when a record runs past the
// file or a sound has data the runtime doesn't read (RPC or DSP blocks).
bool ReadTracks(const XSBFile& bank, uint32_t sound_offset, const XSBSound& sound,
                std::vector<XSBTrack>* out);

// What SBX's runtime can't play in a bank, one line per kind (empty when it
// plays all of it): interactive cues, variation tables, RPC or DSP data, and
// events other than play-wave ones. The game's banks have none
// (docs/audio.md); a bank with any still loads, and those parts are silent.
std::vector<std::string> UnsupportedParts(const XSBFile& bank);

// --- Wave banks (XWB) ---

enum class Codec : uint8_t { kPCM = 0, kXMA = 1, kOther = 2 };

// A wave's format word: codec in bits 0-1, channels in 2-4, the rate in 5-22,
// bit 31 16-bit samples (PCM).
struct WaveFormat {
  uint32_t word = 0;
  Codec codec() const {
    const uint32_t tag = word & 3;
    return tag == 0 ? Codec::kPCM : tag == 1 ? Codec::kXMA : Codec::kOther;
  }
  uint32_t channels() const { return (word >> 2) & 7; }
  uint32_t rate() const { return (word >> 5) & 0x3FFFF; }
  uint32_t bytes_per_sample() const { return (word & 0x80000000u) ? 2 : 1; }
};

struct XWBEntry {
  uint32_t flags_duration;  // +0: the duration in samples in bits 4-31
  WaveFormat format;        // +4
  uint32_t offset;          // +8, from the wave data's start
  uint32_t length;          // +12, bytes
  // PCM: the loop start and length in samples. XMA: +16 the loop start's bit
  // offset; +20 the loop end's bit offset in bits 4-31, then two 2-bit fields.
  uint32_t loop_start;      // +16
  uint32_t loop_length;     // +20
};

// A wave's loop region as XACT hands it to XAudio (`825AD7E8`, `825B20C0`).
struct WaveLoop {
  // PCM: in samples; with neither field set, the loop is the whole wave
  // (XACT gives its length in bytes; the voice holds it to the wave's end).
  uint32_t start = 0;
  uint32_t length = 0;
  // XMA: bit offsets into the data, and the last frame's subframe field and
  // the start's subframe skip, as SBX's XMA layer reads them.
  uint32_t start_bit = 0;
  uint32_t end_bit = 0;
  uint8_t end_subframe = 0;
  uint8_t skip_subframes = 0;
};
WaveLoop LoopOf(const XWBEntry& entry);

struct XWBFile {
  const uint8_t* data = nullptr;
  size_t size = 0;
  uint32_t flags = 0;
  char name[65] = {};
  uint32_t wave_data = 0;  // Offset of the wave data region.
  std::vector<XWBEntry> entries;
};

// Banks with compact (4-byte) entries are refused.
bool ParseXWB(const uint8_t* data, size_t size, XWBFile* out);

// A wave's length in samples as XACT works it out: PCM from its byte length,
// XMA from the entry's duration field, 0 for other codecs.
uint32_t WaveSamples(const XWBEntry& entry);
// A wave's length in milliseconds, as XACT works it out (64-bit, rounded down).
uint32_t WaveMilliseconds(const XWBEntry& entry);

}  // namespace audio::cues
