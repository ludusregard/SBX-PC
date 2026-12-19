#include "audio/cues/xact_files.h"

#include <cstring>

namespace audio::cues {

uint16_t NameHash(const char* name, uint16_t buckets) {
  // Each character: three times the hash (16 bits), plus half the running
  // sum (15 bits), plus the character sign-extended to 16 bits.
  uint32_t sum = 0;
  for (const char* c = name; *c != 0; c++) {
    const uint32_t hash = sum & 0xFFFF;
    const uint32_t half = (sum >> 1) & 0x7FFF;
    const uint32_t character = uint32_t(int32_t(int8_t(*c))) & 0xFFFF;
    sum = ((hash * 3) & 0xFFFF) + half + character;
  }
  return uint16_t((sum & 0xFFFF) % buckets);
}

uint16_t FindName(const uint8_t* file, size_t size, const NameTable& table, const char* name) {
  if (!table.present || table.buckets == 0) {
    return kNoIndex;
  }
  const uint32_t bucket = NameHash(name, table.buckets);
  if (table.table + 2u * bucket + 2 > size) {
    return kNoIndex;
  }
  uint16_t entry = ReadHalf(file + table.table + 2u * bucket);
  while (entry != kNoIndex) {
    const uint32_t at = table.entries + 6u * entry;
    if (at + 6 > size) {
      return kNoIndex;
    }
    const uint32_t text = ReadWord(file + at);
    if (text < size && std::strncmp(name, reinterpret_cast<const char*>(file + text), size - text) == 0) {
      // As XACT: the entry's distance from the end of the buckets.
      const uint32_t distance = at - table.table - 2u * table.buckets;
      return uint16_t(distance / 6);
    }
    entry = ReadHalf(file + at + 4);
  }
  return kNoIndex;
}

// --- XGS ---

bool ParseXGS(const uint8_t* data, size_t size, XGSFile* out) {
  constexpr size_t kHeader = 47;
  constexpr uint32_t kCategoryBytes = 10;
  if (data == nullptr || size < kHeader) {
    return false;
  }
  out->data = data;
  out->size = size;
  const uint16_t count = ReadHalf(data + 9);
  out->variable_count = ReadHalf(data + 11);
  const uint32_t categories = ReadWord(data + 23);
  if (categories + uint64_t(count) * kCategoryBytes > size) {
    return false;
  }
  out->categories.resize(count);
  for (uint32_t i = 0; i < count; i++) {
    const uint8_t* record = data + categories + i * kCategoryBytes;
    out->categories[i] = {record[0], ReadHalf(record + 6), record[8], record[9]};
  }
  out->category_names.present = (data[8] & 1) != 0;
  out->category_names.buckets = ReadHalf(data + 13);
  out->category_names.table = ReadWord(data + 31);
  out->category_names.entries = ReadWord(data + 35);
  return true;
}

// --- XSB ---

bool ParseXSB(const uint8_t* data, size_t size, XSBFile* out) {
  constexpr size_t kHeader = 74 + 64;
  constexpr uint32_t kSimpleCueBytes = 5;
  constexpr uint32_t kComplexCueBytes = 15;
  if (data == nullptr || size < kHeader) {
    return false;
  }
  out->data = data;
  out->size = size;
  out->simple_cue_count = ReadHalf(data + 9);
  out->complex_cue_count = ReadHalf(data + 11);
  out->wave_bank_count = data[17];
  out->wave_bank_names = ReadWord(data + 50);
  out->cue_names.present = (data[8] & 1) != 0;
  out->cue_names.buckets = ReadHalf(data + 15);
  out->cue_names.table = ReadWord(data + 54);
  out->cue_names.entries = ReadWord(data + 58);
  std::memcpy(out->name, data + 74, 64);
  out->name[64] = 0;
  if (out->wave_bank_names + 64ull * out->wave_bank_count > size) {
    return false;
  }
  // The bank's cue record getter (`825AD5B8`): simple cues first, then
  // complex ones.
  const uint32_t simple = ReadWord(data + 26);
  const uint32_t complex = ReadWord(data + 30);
  if (out->simple_cue_count != 0 &&
      simple + uint64_t(out->simple_cue_count) * kSimpleCueBytes > size) {
    return false;
  }
  if (out->complex_cue_count != 0 &&
      complex + uint64_t(out->complex_cue_count) * kComplexCueBytes > size) {
    return false;
  }
  out->cues.clear();
  out->cues.reserve(out->CueCount());
  for (uint32_t i = 0; i < out->simple_cue_count; i++) {
    const uint8_t* record = data + simple + i * kSimpleCueBytes;
    out->cues.push_back({record[0], ReadWord(record + 1)});
  }
  for (uint32_t i = 0; i < out->complex_cue_count; i++) {
    const uint8_t* record = data + complex + i * kComplexCueBytes;
    out->cues.push_back({record[0], ReadWord(record + 1)});
  }
  return true;
}

bool ReadSound(const XSBFile& bank, uint32_t offset, XSBSound* out) {
  constexpr uint32_t kSimpleSoundBytes = 12;
  if (uint64_t(offset) + kSimpleSoundBytes > bank.size) {
    return false;
  }
  const uint8_t* record = bank.data + offset;
  out->flags = record[0];
  out->category = ReadHalf(record + 1);
  out->volume = record[3];
  out->pitch = int16_t(ReadHalf(record + 4));
  out->priority = record[6];
  out->length = ReadHalf(record + 7);
  out->wave_index = ReadHalf(record + 9);
  out->wave_bank = record[11];
  return true;
}

uint32_t EventRecordLength(const uint8_t* record, uint8_t type) {
  // The iterator's step for each type; the variable ones hold a count of
  // 5-byte (variations) or 6-byte entries.
  switch (type) {
    case 0: return 8;
    case 1: return 12;
    case 2: return 16;
    case 3: return 16 + 5u * ReadHalf(record + 10);
    case 4: return 19;
    case 5: return 23;
    case 6: return 23 + 5u * ReadHalf(record + 17);
    case 7: return 22;
    case 8: return 22;
    case 9: return 11;
    case 10: return 45;
    case 11: return 49 + 6u * ReadHalf(record + 43);
    case 12: return 42;
    case 13: return 18;
    case 14: return 13;
    case 15: return 22;
    case 16: return 26;
    case 17: return 26;
    case 18: return 15;
    case 19: return 11;
    case 20: return 15 + 6u * ReadHalf(record + 9);
    default: return 0;
  }
}

namespace {

constexpr uint32_t kTimeMask = 0x00FFFFFF;

// The fixed fields every type's record has (its first word), and a play-wave
// event's (12 bytes).
bool ReadEvent(const XSBFile& bank, uint32_t offset, XSBEvent* out) {
  if (uint64_t(offset) + 8 > bank.size) {
    return false;
  }
  const uint8_t* record = bank.data + offset;
  const uint32_t word = ReadWord(record);
  out->type = uint8_t(word & 0x1F);
  out->time = (word >> 5) & kTimeMask;
  out->offset = offset;
  if (out->PlaysWave()) {
    if (uint64_t(offset) + 12 > bank.size) {
      return false;
    }
    out->wave_index = ReadHalf(record + 8);
    out->wave_bank = record[10];
    out->loop_count = record[11];
  }
  return true;
}

}  // namespace

bool ReadTracks(const XSBFile& bank, uint32_t sound_offset, const XSBSound& sound,
                std::vector<XSBTrack>* out) {
  out->clear();
  if ((sound.flags & (XSBSound::kRuntimeParameters | XSBSound::kEffects)) != 0) {
    return false;
  }
  if ((sound.flags & XSBSound::kComplex) == 0) {
    XSBTrack track;
    XSBEvent event;
    event.type = 1;
    event.wave_index = sound.wave_index;
    event.wave_bank = sound.wave_bank;
    event.loop_count = 0;
    track.events.push_back(event);
    out->push_back(track);
    return true;
  }
  constexpr uint32_t kTracks = 10;
  constexpr uint32_t kTrackBytes = 5;
  if (uint64_t(sound_offset) + kTracks > bank.size) {
    return false;
  }
  const uint8_t count = bank.data[sound_offset + 9];
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t at = sound_offset + kTracks + kTrackBytes * i;
    if (uint64_t(at) + kTrackBytes > bank.size) {
      return false;
    }
    XSBTrack track;
    track.volume = bank.data[at];
    track.has_volume = true;
    const uint32_t list = ReadWord(bank.data + at + 1);
    if (list >= bank.size) {
      return false;
    }
    // The bank's event iterator (`825AD238`, `825AD2A0`): a count byte, then
    // the events one after another.
    const uint8_t events = bank.data[list];
    uint32_t cursor = list + 1;
    for (uint32_t e = 0; e < events; e++) {
      XSBEvent event;
      if (!ReadEvent(bank, cursor, &event)) {
        return false;
      }
      const uint32_t length = EventRecordLength(bank.data + cursor, event.type);
      if (length == 0 || uint64_t(cursor) + length > bank.size) {
        return false;
      }
      track.events.push_back(event);
      cursor += length;
    }
    out->push_back(std::move(track));
  }
  return true;
}

std::vector<std::string> UnsupportedParts(const XSBFile& bank) {
  std::vector<std::string> parts;
  auto add = [&](const std::string& text) {
    for (const auto& part : parts) {
      if (part == text) {
        return;
      }
    }
    parts.push_back(text);
  };
  for (uint32_t i = 0; i < bank.cues.size(); i++) {
    const XSBCue& cue = bank.cues[i];
    if (cue.flags & XSBCue::kInteractive) {
      add("interactive cues");
      continue;
    }
    if ((cue.flags & XSBCue::kComplexClass) && (cue.flags & XSBCue::kDirectSound) == 0) {
      add("cue variation tables");
      continue;
    }
    XSBSound sound;
    std::vector<XSBTrack> tracks;
    if (!ReadSound(bank, cue.sound, &sound)) {
      add("sound records past the file's end");
      continue;
    }
    if (!ReadTracks(bank, cue.sound, sound, &tracks)) {
      add("RPC or DSP data, or unreadable event lists");
      continue;
    }
    for (const XSBTrack& track : tracks) {
      for (const XSBEvent& event : track.events) {
        if (!event.PlaysWave()) {
          add("event type " + std::to_string(event.type));
        }
      }
    }
  }
  return parts;
}

// --- XWB ---

bool ParseXWB(const uint8_t* data, size_t size, XWBFile* out) {
  constexpr uint32_t kSignature = 0x444E4257;  // "DNBW"
  constexpr uint32_t kVersion = 37;
  constexpr uint32_t kCompact = 0x20000;
  constexpr uint32_t kEntryBytes = 24;  // The fields read; a record is at least this.
  if (data == nullptr || size < 48 || ReadWord(data) != kSignature || ReadWord(data + 4) != kVersion) {
    return false;
  }
  auto segment = [&](int i, uint32_t* offset, uint32_t* length) {
    *offset = ReadWord(data + 8 + 8 * i);
    *length = ReadWord(data + 12 + 8 * i);
    return uint64_t(*offset) + *length <= size;
  };
  uint32_t bank_data, bank_length, entries, entries_length, wave_data, wave_length;
  if (!segment(0, &bank_data, &bank_length) || !segment(1, &entries, &entries_length) ||
      !segment(4, &wave_data, &wave_length) || bank_length < 76) {
    return false;
  }
  out->data = data;
  out->size = size;
  out->wave_data = wave_data;
  const uint8_t* header = data + bank_data;
  out->flags = ReadWord(header);
  if (out->flags & kCompact) {
    return false;
  }
  const uint32_t count = ReadWord(header + 4);
  std::memcpy(out->name, header + 8, 64);
  out->name[64] = 0;
  const uint32_t stride = ReadWord(header + 72);
  if (stride < kEntryBytes || uint64_t(stride) * count > entries_length) {
    return false;
  }
  out->entries.resize(count);
  for (uint32_t i = 0; i < count; i++) {
    const uint8_t* record = data + entries + i * stride;
    XWBEntry& entry = out->entries[i];
    entry.flags_duration = ReadWord(record);
    entry.format.word = ReadWord(record + 4);
    entry.offset = ReadWord(record + 8);
    entry.length = ReadWord(record + 12);
    entry.loop_start = ReadWord(record + 16);
    entry.loop_length = ReadWord(record + 20);
    if (uint64_t(wave_data) + entry.offset + entry.length > size) {
      return false;
    }
  }
  return true;
}

WaveLoop LoopOf(const XWBEntry& entry) {
  WaveLoop loop;
  if (entry.format.codec() == Codec::kXMA) {
    loop.start_bit = entry.loop_start;
    loop.end_bit = entry.loop_length >> 4;
    loop.end_subframe = uint8_t((entry.loop_length >> 2) & 3);
    loop.skip_subframes = uint8_t((entry.loop_length & 3) + 1);
    return loop;
  }
  loop.start = entry.loop_start;
  loop.length = entry.loop_length;
  if (entry.loop_start == 0 && entry.loop_length == 0) {
    loop.length = entry.length;
  }
  return loop;
}

uint32_t WaveSamples(const XWBEntry& entry) {
  switch (entry.format.codec()) {
    case Codec::kPCM: {
      const uint32_t frame = entry.format.bytes_per_sample() * entry.format.channels();
      return frame != 0 ? entry.length / frame : 0;
    }
    case Codec::kXMA:
      return entry.flags_duration >> 4;
    default:
      return 0;
  }
}

uint32_t WaveMilliseconds(const XWBEntry& entry) {
  const uint64_t rate = entry.format.rate();
  return rate != 0 ? uint32_t(uint64_t(WaveSamples(entry)) * 1000 / rate) : 0;
}

}  // namespace audio::cues
