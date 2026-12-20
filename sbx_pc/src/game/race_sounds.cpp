// Race sound handlers, the race's music, the scene's start and the machine's
// set-up. The sound manager's slots are its own. See
// docs/audio.md.

#include "game/c_runtime.h"
#include "game/menu_sounds.h"
#include "game/sound_layer.h"
#include "game/c_runtime.h"
#include "game/race_sounds.h"

#include "base/settings.h"
#include "game/data_tables.h"
#include "game/memory.h"
#include "game/archive.h"
#include "game/model.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/car_sounds.h"
#include "game/vehicle.h"
#include "game/save_data.h"
#include "game/sound_cues.h"
#include "hooks/custom_music.h"
#include "online/car_audio_log.h"

#include <bit>
#include <cmath>


namespace {

using game::RaceSounds;
using game::SoundManager;
using guest::AddressOf;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::u32_be;


// Writable globals.
constexpr uint32_t kSoundManager = 0x826B5960;     // [it] the AudioManager
constexpr uint32_t kCarSounds = 0x826B591C;        // [it] the seven car audio objects
constexpr uint32_t kMusicLevel = 0x82606B74;       // set by the option
constexpr uint32_t kMusicLevelSaved = 0x82606BBC;  // the fade's starting level
constexpr uint32_t kEffectsLevel = 0x82606BC0;     // the cars' current level
constexpr uint32_t kEffectsOption = 0x82606BC4;
constexpr uint32_t kMusicFading = 0x826B5964;      // a byte
constexpr uint32_t kEffectsBankLoaded = 0x826C7E70;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

void SetState(RaceSounds* sounds, uint32_t clear, uint32_t set) {
  sounds->state = (sounds->state & ~clear) | set;
}

// The tick does the rest.
void RequestMusicChange(RaceSounds* sounds, uint32_t bits) {
  Global(kMusicLevelSaved) = Global(kMusicLevel);
  *At<uint8_t>(kMusicFading) = 0;
  SetState(sounds, RaceSounds::kMusicStarted, bits);
}

void RestoreEffects() { Global(kEffectsLevel) = Global(kEffectsOption); }

// CarSounds::StopAll (sub_8210FEC0) takes no argument; the rival music pick
// is Music::RequestBattle.
void StopCars(Guest& g, RaceSounds* sounds) { game::CarSoundsStopAll(g); }
void PickMusic(Guest& g, RaceSounds* sounds) { game::MusicRequestBattle(sounds); }

// ---- The music (R-audio: the sound manager's calls stay its own)

constexpr uint32_t kMusicCategory = 0x820082DC;  // "Music"
constexpr uint32_t kMusicNames = 0x82609334;     // The BGM banks' names (writable).
constexpr uint32_t kFadeStepBits = 0x3DCCCCCD;   // 0x82001F94: 0.1
constexpr uint32_t kMusicKind = 2;               // The music cues' kind word.
constexpr uint32_t kCarSoundBytes = 1264;
constexpr int kCarSoundsCount = 7;

// The sound manager's slots: game::AudioManagerSlots (its main vtable, 0x82008318).

void* Manager() { return At<void>(Global(kSoundManager)); }
f32_be& FloatGlobal(uint32_t address) { return *At<f32_be>(address); }
uint32_t MusicName(uint32_t index) { return *guest::Element<u32_be>(kMusicNames, index); }

// A word written on the frame and handed to the manager by address.
u32_be* FrameWord(const guest::StackFrame& frame, uint32_t offset, uint32_t value) {
  u32_be* word = At<u32_be>(frame.Local(offset));
  *word = value;
  return word;
}

// The music category's handle, on the frame at +80.
u32_be* MusicCategory(Guest& g, const guest::StackFrame& frame) {
  const uint32_t category = g.CallVirtual(Manager(), game::AudioManagerSlots::kGetCategory, kMusicCategory);
  return FrameWord(frame, 80, category);
}

// Car sound `i` (none when the car sounds aren't made).
uint32_t CarSound(int i) {
  const uint32_t first = Global(kCarSounds);
  return first != 0 ? first + uint32_t(i) * kCarSoundBytes : 0;
}

// CarSound::Stop (sub_8210E3A8) on the seven.
void StopCarSounds(Guest& g) {
  for (int i = 0; i < kCarSoundsCount; i++) {
    game::CarSoundPauseAll(g, At<game::CarSound>(CarSound(i)));
  }
}

// RaceSounds::ResumeCars (sub_82173B18): as the original, CarSound::ResumeAll
// (sub_8210E440) runs seven times on slot 0; the other cars restart from
// their update.
void ResumeCarSounds(Guest& g) {
  for (int i = 0; i < kCarSoundsCount; i++) {
    game::CarSoundResumeAll(g, At<game::CarSound>(Global(kCarSounds)));
  }
}

// Bgm::Load (sub_82106540, custom music's hook: it tells the music's kind by
// the return address): the bank `name`, its kind word and flag byte on the
// frame.
void LoadMusic(Guest& g, const guest::StackFrame& frame, uint32_t kind_word, uint32_t flag_byte,
               uint32_t name, uint32_t return_address) {
  *At<uint8_t>(frame.Local(flag_byte)) = 0;
  u32_be* kind = FrameWord(frame, kind_word, kMusicKind);
  custom_music::LoadBgm(g, AddressOf(kind), name, frame.Local(flag_byte), return_address);
}

}  // namespace

namespace game {

// RaceSounds::FadeMusic (sub_821737C8): the music's level a tenth of the
// saved level down; true once it's 0 (at once with a saved level of 0).
bool RaceSoundsFadeMusic(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  u32_be* category = MusicCategory(g, frame);
  const float saved = FloatGlobal(kMusicLevelSaved);
  if (saved == 0.0f) {
    return true;
  }
  f32_be& level = FloatGlobal(kMusicLevel);
  const float step = std::bit_cast<float>(kFadeStepBits);
  const float faded = float(std::fma(-double(saved), double(step), double(float(level))));
  level = faded;
  if (faded > 0.0f) {
    g.CallVirtual(Manager(), game::AudioManagerSlots::kSetCategoryVolume, category, &level);
    return false;
  }
  level = 0.0f;
  g.CallVirtual(Manager(), game::AudioManagerSlots::kSetCategoryVolume, category, &level);
  return true;
}

// RaceSounds::RestoreMusicLevel (sub_82173888): the saved level back.
void RaceSoundsRestoreMusicLevel(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  u32_be* category = MusicCategory(g, frame);
  f32_be& level = FloatGlobal(kMusicLevel);
  level = float(FloatGlobal(kMusicLevelSaved));
  g.CallVirtual(Manager(), game::AudioManagerSlots::kSetCategoryVolume, category, &level);
}

// RaceSounds::TickLeaving (sub_82173900): once, the music faded out and the
// car sounds stopped.
void RaceSoundsTickLeaving(Guest& g, RaceSounds* sounds) {
  constexpr uint32_t kFadingOut = 0x20;
  if (sounds->state & kFadingOut) {
    return;
  }
  guest::StackFrame frame(g.ctx, 112);
  u32_be* word = FrameWord(frame, 80, 0);
  u32_be* kind = FrameWord(frame, 84, kMusicKind);
  g.CallVirtual(Manager(), game::AudioManagerSlots::kStopCue, kind, word);
  sounds->state = sounds->state | kFadingOut;
  StopCarSounds(g);
}

// RaceSounds::Pause (sub_821739A8): the car sounds stopped, the music paused.
void RaceSoundsPause(Guest& g) {
  StopCarSounds(g);
  guest::StackFrame frame(g.ctx, 112);
  u32_be* category = MusicCategory(g, frame);
  g.CallVirtual(Manager(), game::AudioManagerSlots::kPauseCategory, category);
}

// RaceSounds::Unpause (sub_82173A40): CarSound::ResumeAll (sub_8210E440) run
// seven times on slot 0, as the original; the music resumed.
void RaceSoundsUnpause(Guest& g) {
  for (int i = 0; i < kCarSoundsCount; i++) {
    CarSoundResumeAll(g, At<game::CarSound>(Global(kCarSounds)));
  }
  guest::StackFrame frame(g.ctx, 112);
  u32_be* category = MusicCategory(g, frame);
  g.CallVirtual(Manager(), game::AudioManagerSlots::kResumeCategory, category);
}

// Music::PlayRoaming (sub_82173C70): bgm_tmp_06, or for course kinds 2, 4,
// 5 and 6 one of the next five at random (rand, sub_8258F558).
void MusicPlayRoaming(Guest& g, RaceSounds* sounds) {
  constexpr uint32_t kReturn = 0x82173D80;
  guest::StackFrame frame(g.ctx, 144);
  const int32_t kind = sounds->course_kind;
  if (kind == 1) {
    LoadMusic(g, frame, 96, 83, MusicName(0), kReturn);
  } else if (kind == 2 || (kind >= 4 && kind <= 6)) {
    static constexpr uint32_t kPicks[5] = {1, 2, 3, 4, 5};
    const int32_t random = game::crt::Rand(g);  // rand (0 to 32767)
    LoadMusic(g, frame, 92, 82, MusicName(kPicks[random % 5]), kReturn);
  } else if (kind == 3) {
    LoadMusic(g, frame, 88, 81, MusicName(0), kReturn);
  } else {
    LoadMusic(g, frame, 84, 80, MusicName(0), kReturn);
  }
}

// Music::PlayRequested (sub_821741B8): the battle music Music::RequestBattle
// asked for: bit 0x40 by the course variant (bgm_tmp_07, 01 or 15),
// 0x100 bgm_tmp_10, 0x80 bgm_tmp_05, 0x200 to 0x2000 the bosses'; each bit
// cleared once played.
void MusicPlayRequested(Guest& g, RaceSounds* sounds) {
  constexpr uint32_t kRaceData = 0x826B580C;  // [it] the race data
  guest::StackFrame frame(g.ctx, 144);
  if (sounds->state & 0x40) {
    const uint32_t race_kind = uint32_t(int32_t(At<RaceData>(Global(kRaceData))->course_variant));
    if (race_kind < 1) {
      LoadMusic(g, frame, 92, 82, MusicName(1), 0x8217424C);
    } else if (race_kind == 1) {
      LoadMusic(g, frame, 88, 81, MusicName(2), 0x8217424C);
    } else if (race_kind == 2) {
      LoadMusic(g, frame, 84, 80, MusicName(3), 0x8217424C);
    }
    sounds->state = sounds->state & ~0x40u;
  }
  struct Request {
    uint32_t bit;
    uint32_t name;
    uint32_t return_address;
  };
  static constexpr Request kRequests[] = {
      {0x100, 5, 0x8217427C},  {0x80, 4, 0x821742AC},   {0x200, 6, 0x821742DC},
      {0x400, 7, 0x8217430C},  {0x800, 8, 0x8217433C},  {0x1000, 9, 0x8217436C},
      {0x2000, 10, 0x8217439C}};
  for (const Request& request : kRequests) {
    if (sounds->state & request.bit) {
      LoadMusic(g, frame, 92, 82, MusicName(request.name), request.return_address);
      sounds->state = sounds->state & ~request.bit;
    }
  }
}

// Music::RequestBattle (sub_821743B0): the bit for the rival's music by the
// last racer's item kind (and for kinds 3 and 4 its id): 0x40 for none or a
// race of one.
void MusicRequestBattle(RaceSounds* sounds) {
  const RaceProgress* progress = At<RaceProgress>(Global(kRaceProgress));
  const int32_t racers = int32_t(uint32_t(progress->entry.unknown_0));
  // Not range-checked, as in the original.
  const uint32_t last = AddressOf(&progress->entry.parts[0]) + uint32_t(racers - 1) * sizeof(RaceEntryPart);
  const int32_t rival = int32_t(uint32_t(At<RaceEntryPart>(last)->unknown_4));
  uint32_t bit = 0x40;
  if (racers != 1 && rival != -1) {
    const uint32_t kind = uint32_t(int32_t(DataItem(rival)->kind));
    switch (kind) {
      case 0:
        bit = 0x40;
        break;
      case 1:
        bit = 0x100;
        break;
      case 2:
        bit = 0x80;
        break;
      case 3:
        if (rival >= 383 && rival <= 390) {
          bit = 0x400;
        } else if (rival >= 392 && rival <= 397) {
          bit = 0x800;
        } else {
          bit = 0x200;
        }
        break;
      case 4:
        bit = rival == 391 ? 0x800 : rival == 398 ? 0x1000 : 0x400;
        break;
      case 5:
        bit = 0x2000;
        break;
      default:
        bit = 0x40;
        break;
    }
  }
  sounds->state = sounds->state | bit;
}

// RaceSounds::OnBattleOver (sub_82174A60): the cars' level times 0, a car
// sounds' tick (CarSounds::Tick, sub_82173DE0), then the music changed.
void RaceSoundsOnBattleOver(Guest& g, RaceSounds* sounds) {
  FloatGlobal(kEffectsLevel) = float(FloatGlobal(kEffectsLevel)) * 0.0f;
  CarSoundsTick(g, sounds);
  RequestMusicChange(sounds, RaceSounds::kMusicChange);
}

}  // namespace game

namespace {

// The music's steps each tick: a requested change fades the music out
// (FadeMusic, then the kind faded), waits for the fade, restores the level,
// waits for the next bank, plays it (`play`), and once the kind isn't
// playing starts cue (2, 0). `offsets` are the frame words the original
// uses; `restore_effects` sets the cars' level back with the music's.
struct MusicStepFrame {
  uint32_t bytes;
  uint32_t fade_word, fade_kind;
  uint32_t fading_word, fading_kind;
  uint32_t stop_kind, loaded_kind, playing_kind;
  uint32_t cue_word, cue_kind;
};

template <typename Play, typename MayStart>
void RunMusicStep(Guest& g, RaceSounds* sounds, const MusicStepFrame& f, bool restore_effects,
                  Play play, MayStart may_start) {
  constexpr uint32_t kFadingOut = 0x20;
  constexpr uint32_t kWaitBank = 0x2;
  constexpr uint32_t kPlayBank = 0x4;
  guest::StackFrame frame(g.ctx, f.bytes);
  if (sounds->state & RaceSounds::kMusicChange) {
    if (!game::RaceSoundsFadeMusic(g)) {
      return;
    }
    u32_be* word = FrameWord(frame, f.fade_word, 0);
    u32_be* kind = FrameWord(frame, f.fade_kind, kMusicKind);
    g.CallVirtual(Manager(), game::AudioManagerSlots::kStopCue, kind, word);
    sounds->state = (sounds->state | kFadingOut) & ~RaceSounds::kMusicChange;
  }
  if (sounds->state & kFadingOut) {
    u32_be* word = FrameWord(frame, f.fading_word, 0);
    u32_be* kind = FrameWord(frame, f.fading_kind, kMusicKind);
    if ((g.CallVirtual(Manager(), game::AudioManagerSlots::kIsCuePlaying, kind, word) & 0xFF) != 0) {
      return;
    }
    g.CallVirtual(Manager(), game::AudioManagerSlots::kReleaseBank, FrameWord(frame, f.stop_kind, kMusicKind));
    game::RaceSoundsRestoreMusicLevel(g);
    if (restore_effects) {
      RestoreEffects();
    }
    sounds->state = (sounds->state | kWaitBank) & ~kFadingOut;
  }
  if (sounds->state & kWaitBank) {
    u32_be* kind = FrameWord(frame, f.loaded_kind, kMusicKind);
    if ((g.CallVirtual(Manager(), game::AudioManagerSlots::kIsEmpty, kind) & 0xFF) == 0) {
      return;
    }
    sounds->state = (sounds->state | kPlayBank) & ~kWaitBank;
  }
  if (sounds->state & kPlayBank) {
    play(frame);
    sounds->state = sounds->state & ~kPlayBank;
  }
  u32_be* kind = FrameWord(frame, f.playing_kind, kMusicKind);
  if ((g.CallVirtual(Manager(), game::AudioManagerSlots::kIsLoading, kind) & 0xFF) != 0) {
    return;
  }
  const uint32_t state = sounds->state;
  if ((state & RaceSounds::kMusicStarted) || (state & kWaitBank) || !may_start()) {
    return;
  }
  u32_be* cue = FrameWord(frame, f.cue_word, 0);
  u32_be* cue_kind = FrameWord(frame, f.cue_kind, kMusicKind);
  game::PlaySoundCue(g, cue_kind, cue);  // Sound::Play
  sounds->state = sounds->state | RaceSounds::kMusicStarted;
}

constexpr MusicStepFrame kTickFrame = {160, 80, 84, 88, 92, 96, 100, 104, 108, 112};
constexpr MusicStepFrame kAfterBattleFrame = {176, 84, 88, 92, 96, 100, 104, 112, 108, 116};

bool Always() { return true; }

}  // namespace

namespace game {

// RaceSounds::TickDriving (sub_82174668): the cars built on the tick they're
// asked for (CarSounds::Build, sub_82174048); once built the car sounds'
// tick (sub_82173DE0) and the roaming music's steps.
void RaceSoundsTickDriving(Guest& g, RaceSounds* sounds) {
  if (sounds->cars_set_up == 1) {
    CarSoundsBuild(g, sounds);
    return;
  }
  if (sounds->cars_set_up != 2) {
    return;
  }
  CarSoundsTick(g, sounds);
  RunMusicStep(g, sounds, kTickFrame, false, [&](const guest::StackFrame&) {
    MusicPlayRoaming(g, sounds);
  }, Always);
}

// RaceSounds::RaceTick (sub_82174890): the same with the battle music, the
// cars' level restored with the music's.
void RaceSoundsRaceTick(Guest& g, RaceSounds* sounds) {
  if (sounds->cars_set_up == 1) {
    CarSoundsBuild(g, sounds);
    return;
  }
  if (sounds->cars_set_up != 2) {
    return;
  }
  CarSoundsTick(g, sounds);
  RunMusicStep(g, sounds, kTickFrame, true, [&](const guest::StackFrame&) {
    MusicPlayRequested(g, sounds);
  }, Always);
}

// RaceSounds::StageTick (sub_82174DE8) and RollingStartTick (sub_82174FF0):
// the battle music's steps alone (the rolling start restores the cars'
// level with the music's).
void RaceSoundsBattleMusicTick(Guest& g, RaceSounds* sounds, bool restore_effects) {
  RunMusicStep(g, sounds, kTickFrame, restore_effects, [&](const guest::StackFrame&) {
    MusicPlayRequested(g, sounds);
  }, Always);
}

// RaceSounds::TickAfterBattle (sub_82174AD0): the car sounds' tick, then the
// music's steps with the result's music (bgm_tmp_11 won or bgm_tmp_12, by
// the last race entry's +3924: 1 a win, or on course kind 6 without the
// link list 2; race mode 7 always the win's); the cue isn't started on the
// save's first day.
void RaceSoundsTickAfterBattle(Guest& g, RaceSounds* sounds) {
  constexpr uint32_t kRaceData = 0x826B580C;  // [it] the race data
  CarSoundsTick(g, sounds);
  RunMusicStep(g, sounds, kAfterBattleFrame, false, [&](const guest::StackFrame& frame) {
    RaceData* race = At<RaceData>(Global(kRaceData));
    const RaceEntry* last = RaceEntriesAt(&race->entries, -1);  // RaceEntries::At
    const int32_t result = int32_t(uint32_t(last->unknown_3924));
    bool won;
    if (sounds->course_kind == 6) {
      if (race->race_mode == 7) {
        won = true;
      } else if (At<SystemLinkMode>(kSystemLinkMode)->list_in_use == 0) {
        won = result == 2;
      } else {
        won = result == 1;
      }
    } else {
      won = result == 1;
    }
    LoadMusic(g, frame, 108, 80, MusicName(won ? 11 : 12), 0x82174C84);
  }, [] {
    const int32_t day = SaveDataOf(0)->day;  // SaveData::Of
    return day > 999 || day != 1;
  });
}

}  // namespace game

namespace {

// ---- The car sounds' set-up and tick

// The car sound slots' tables (writable), a word a slot unless noted.
constexpr uint32_t kSoundHolderPairs = 0x826C7DA4;  // Two WaveBankView pointers a slot.
constexpr uint32_t kSoundBuffersB = 0x826C7E00;
constexpr uint32_t kSoundBuffersA = 0x826C7E1C;
constexpr uint32_t kSoundLoading = 0x826C7E38;  // Set while the slot's banks load.
constexpr uint32_t kSoundLoaded = 0x826C7E54;
constexpr uint32_t kEngineBanks = 0x826B5928;
constexpr uint32_t kEngineTiers = 0x826B5944;
// Set while the game is paused (two words).
constexpr uint32_t kPausedA = 0x826B7420;
constexpr uint32_t kPausedB = 0x826B7424;
constexpr uint32_t kWaveBankViewBytes = 24;

uint32_t SlotWord(uint32_t table, uint32_t slot) { return *guest::Element<u32_be>(table, slot); }
uint32_t SlotSound(uint32_t slot) { return CarSound(int(slot)); }

// A car sound slot's banks put in place (the sound stopped first): its two
// views cleared and pointed at the slot's buffers, the sound started on them
// and the effects bank, its engine banks set, its car and gain, the slot no
// longer loading.
void StartSlotSound(Guest& g, RaceSounds* sounds, uint32_t slot) {
  const uint32_t sound = SlotSound(slot);
  const uint32_t pair = kSoundHolderPairs + 8 * slot;
  game::crt::FillMemory(uint32_t(*At<u32_be>(pair)), 0u, kWaveBankViewBytes);      // memset
  game::crt::FillMemory(uint32_t(*At<u32_be>(pair + 4)), 0u, kWaveBankViewBytes);  // memset
  game::WaveBankViewInit(At<game::WaveBankView>(uint32_t(*At<u32_be>(pair + 4))), SlotWord(kSoundBuffersA, slot));  // WaveBankView::Init
  game::WaveBankViewInit(At<game::WaveBankView>(uint32_t(*At<u32_be>(pair))), SlotWord(kSoundBuffersB, slot));
  const uint32_t banks = SlotWord(kEngineBanks, slot);
  const uint32_t tier = SlotWord(kEngineTiers, slot);
  game::CarSoundStart(g, At<game::CarSound>(sound), At<u32_be>(pair), AddressOf(sounds->effects_view));  // CarSound::Start
  game::CarSoundSetBanks(At<game::CarSound>(sound), banks, tier);                            // CarSound::SetBanks
  const uint32_t vehicle = AddressOf(game::VehicleGet(slot));
  At<game::CarSound>(sound)->gain = 1.0f;
  At<game::CarSound>(sound)->car = vehicle;
  *guest::Element<u32_be>(kSoundLoading, slot) = 0;
}

// The car sound slot of the racer (its vehicle handle).
uint32_t RacerSlot(int32_t racer) {
  const game::RaceRacers* racers = At<game::RaceRacers>(Global(game::kRaceRacers));
  return racers->racers[racer]->vehicle;
}

}  // namespace

namespace game {

// CarSounds::Build (sub_82174048): each slot with its banks loaded (the
// effects bank too) started; the tick waits ten ticks.
void CarSoundsBuild(Guest& g, RaceSounds* sounds) {
  sounds->wait_ticks = 10;
  for (uint32_t slot = 0; slot < uint32_t(kCarSoundsCount); slot++) {
    if (Global(kEffectsBankLoaded) == 0 || SlotWord(kSoundLoaded, slot) == 0) {
      continue;
    }
    CarSoundStop(g, At<game::CarSound>(SlotSound(slot)));  // CarSound::Stop
    WaveBankViewInit(At<game::WaveBankView>(AddressOf(sounds->effects_view)), uint32_t(sounds->effects_buffer));  // WaveBankView::Init
    StartSlotSound(g, sounds, slot);
    sounds->cars_set_up = 2;
    sounds->state = sounds->state | RaceSounds::kCarsBuilt;
  }
}

// CarSounds::Tick (sub_82173DE0): after the wait, unless held or not built:
// the racers' slots whose banks finished loading started, the others'
// sounds updated (sub_8210FFA0); the cars stopped while the game is paused
// and resumed after.
void CarSoundsTick(Guest& g, RaceSounds* sounds) {
  if (sounds->wait_ticks > 0) {
    sounds->wait_ticks = sounds->wait_ticks - 1;
    return;
  }
  if ((sounds->state & RaceSounds::kCarsHeld) != 0 || (sounds->state & RaceSounds::kCarsBuilt) == 0) {
    return;
  }
  for (int32_t racer = 0; racer < RaceRacerCount(); racer++) {
    const uint32_t slot = RacerSlot(racer);
    if (SlotWord(kSoundLoading, slot) != 0 && SlotWord(kSoundLoaded, slot) != 0) {
      CarSoundStop(g, At<game::CarSound>(SlotSound(slot)));  // CarSound::Stop
      StartSlotSound(g, sounds, slot);
    }
  }
  for (int32_t racer = 0; racer < RaceRacerCount(); racer++) {
    const uint32_t slot = RacerSlot(racer);
    if (SlotWord(kSoundLoading, slot) == 0) {
      sbx::online::UpdateCarSound(g, SlotSound(slot));  // CarSound::Update (online/car_audio_log.cpp wraps it)
    }
  }
  if (Global(kPausedA) != 0 || Global(kPausedB) != 0) {
    if (sounds->cars_stopped == 0) {
      StopCarSounds(g);
      sounds->cars_stopped = 1;
    }
    if (Global(kPausedA) != 0 || Global(kPausedB) != 0) {
      return;
    }
  }
  if (sounds->cars_stopped != 0) {
    ResumeCarSounds(g);
    sounds->cars_stopped = 0;
  }
}

}  // namespace game


namespace game {

// RaceSounds::Unload (sub_82175198): the car sounds released (sub_8210FE48),
// each slot's two sound buffers freed and its two bank holders deleted
// (sub_82117C98), the music kind stopped, the effects bank's buffer freed.
void RaceSoundsUnload(Guest& g, RaceSounds* sounds) {
  constexpr uint32_t kSoundBuffersA = 0x826C7E1C;  // A buffer per slot.
  constexpr uint32_t kSoundBuffersB = 0x826C7E00;
  constexpr uint32_t kSoundHolders = 0x826C7DA4;   // Two holders per slot.
  CarSoundsRelease(g);  // CarSounds::Release
  for (uint32_t i = 0; i < uint32_t(kCarSoundsCount); i++) {
    memory::FreePhysical(*guest::Element<u32_be>(kSoundBuffersA, i));
    memory::FreePhysical(*guest::Element<u32_be>(kSoundBuffersB, i));
    SoundBankHolderDelete(
        g, At<guest::ptr<SoundBankHolder>>(kSoundHolders + 8 * i));  // SoundBankHolder delete
    SoundBankHolderDelete(g, At<guest::ptr<SoundBankHolder>>(kSoundHolders + 8 * i + 4));
  }
  guest::StackFrame frame(g.ctx, 144);
  g.CallVirtual(Manager(), game::AudioManagerSlots::kReleaseBank, FrameWord(frame, 80, kMusicKind));
  memory::FreePhysical(sounds->effects_buffer);
}

}  // namespace game

namespace {

// The car sound slots' other tables (writable), a word a slot unless noted.
constexpr uint32_t kSlotNumbers = 0x826C7DDC;  // The slot's own number.
constexpr uint32_t kSlotFlags = 0x826C7DF8;    // A byte a slot, cleared at the set-up.
constexpr uint32_t kSlotBufferABytes = 0x6B080;
constexpr uint32_t kSlotBufferBBytes = 0x5D2D0;
constexpr uint32_t kHolderBytes = 24;
constexpr uint32_t kEffectsBankAsset = 22887;  // DATA\AUDIO\CAR_SE.XWB, loose.
constexpr uint32_t kOnEffectsBankLoaded = 0x82173D90;
constexpr uint32_t kPhysicalAnywhere = 0xFFFFFFFF;
constexpr uint32_t kPhysicalAlignment = 2048;
constexpr uint32_t kPageReadWrite = 4;

void Memset(Guest& g, uint32_t to, uint32_t value, uint32_t bytes) { game::crt::FillMemory(to, value, bytes); }
// Through its override, as the other sound code calls it.
uint32_t AllocatePhysical(Guest& g, uint32_t bytes) {
  return game::memory::AllocatePhysical(g, bytes, kPhysicalAnywhere, kPhysicalAlignment, kPageReadWrite);  // XPhysicalAlloc
}

// RaceSounds::SetListener (sub_82173760): the listener at `position` facing
// `front` with `up`, moving at `velocity` (the guest vectors' addresses); the
// manager is read each time.
void SetListener(Guest& g, uint32_t position, uint32_t front, uint32_t up, uint32_t velocity) {
  auto manager = [] { return At<SoundManager>(Global(kSoundManager)); };
  g.CallVirtual(manager(), 26, front, up);
  g.CallVirtual(manager(), 25, position);
  g.CallVirtual(manager(), 27, velocity);
}

// The race sounds' machine: (state, message) -> handler on the race sounds,
// next state (docs/audio.md, "The race sounds").
namespace sound_state {
constexpr uint32_t kSetUp = 1;
constexpr uint32_t kRollingStart = 10;
constexpr uint32_t kBetweenStages = 17;
constexpr uint32_t kBattle = 23;
constexpr uint32_t kPausedDriving = 24;
constexpr uint32_t kPausedBattle = 25;
constexpr uint32_t kAfterBattle = 30;
constexpr uint32_t kAfterAbort = 32;
constexpr uint32_t kLeaving = 35;
constexpr uint32_t kLeavingHighway = 37;
constexpr uint32_t kDriving = 38;
constexpr uint32_t kStay = 0;
}  // namespace sound_state

namespace sound_handler {
constexpr uint32_t kOnSceneStart = 0x821744D8;
constexpr uint32_t kTickDriving = 0x82174668;
constexpr uint32_t kPause = 0x821739A8;
constexpr uint32_t kUnpause = 0x82173A40;
constexpr uint32_t kStopCars = 0x82173AC0;
constexpr uint32_t kResumeCars = 0x82173B18;
constexpr uint32_t kOnAbort = 0x82173B60;
constexpr uint32_t kOnAbortDone = 0x82173BB8;
constexpr uint32_t kOnStageCountdown = 0x82173BE0;
constexpr uint32_t kOnRollingStartDone = 0x82173C08;
constexpr uint32_t kTickLeaving = 0x82173900;
constexpr uint32_t kOnCountdown = 0x82174828;
constexpr uint32_t kRaceTick = 0x82174890;
constexpr uint32_t kOnBattleOver = 0x82174A60;
constexpr uint32_t kTickAfterBattle = 0x82174AD0;
constexpr uint32_t kOnLeaveAfterRace = 0x82174D20;
constexpr uint32_t kOnNextStage = 0x82174D88;
constexpr uint32_t kStageTick = 0x82174DE8;
constexpr uint32_t kOnRollingStart = 0x82174F80;
constexpr uint32_t kRollingStartTick = 0x82174FF0;
constexpr uint32_t kUnload = 0x82175198;
}  // namespace sound_handler

using game::RaceMessage;
using game::Transition;
using game::FunctorSlots;
namespace st = sound_state;
namespace sh = sound_handler;

// A replay starts paused.
constexpr Transition kStartTransition = {st::kSetUp, 4, sh::kOnSceneStart, st::kDriving};
constexpr Transition kReplayStartTransition = {st::kSetUp, 4, sh::kOnSceneStart, st::kPausedDriving};
constexpr FunctorSlots kStartSlots = {804, 1508};
constexpr FunctorSlots kReplayStartSlots = {164, 2660};

constexpr Transition kDrivingTransitions[] = {
    {st::kDriving, 0, sh::kTickDriving, st::kStay},
    {st::kDriving, 29, sh::kPause, st::kPausedDriving},
    {st::kDriving, 31, sh::kStopCars, st::kPausedDriving},
    {st::kDriving, 49, Transition::kNoHandler, st::kLeavingHighway},
    {st::kDriving, 44, sh::kOnAbort, st::kAfterAbort},
};
constexpr FunctorSlots kDrivingSlots[] = {{1316, 1636}, {228, 2340}, {868, 1700}, {3140, 2852}, {292, 1764}};

// The career (play mode 1) only: the countdown into a battle and the battle state.
constexpr Transition kBattleTransitions[] = {
    {st::kDriving, 14, sh::kOnRollingStart, st::kRollingStart},
    {st::kDriving, 26, sh::kOnCountdown, st::kBattle},
    {st::kBattle, 0, sh::kRaceTick, st::kStay},
    {st::kBattle, 34, sh::kOnBattleOver, st::kAfterBattle},
    {st::kBattle, 36, sh::kOnBattleOver, st::kAfterBattle},
    {st::kBattle, 19, sh::kOnBattleOver, st::kDriving},
    {st::kBattle, 29, sh::kPause, st::kPausedBattle},
    {st::kBattle, 31, sh::kStopCars, st::kPausedBattle},
    {st::kBattle, 58, sh::kStopCars, st::kPausedBattle},
};
constexpr FunctorSlots kBattleSlots[] = {{1188, 2404}, {356, 1828}, {932, 2724}, {420, 1892}, {1444, 2468},
                                         {484, 1956}, {996, 2980}, {548, 2020}, {1252, 2532}};

// Play modes 2, split screen and system link: the battle over straight from driving.
constexpr Transition kDrivingBattleOverTransitions[] = {
    {st::kDriving, 36, sh::kOnBattleOver, st::kAfterBattle},
    {st::kDriving, 34, sh::kOnBattleOver, st::kAfterBattle},
};
constexpr FunctorSlots kDrivingBattleOverSlots[] = {{612, 2084}, {1060, 2788}};

constexpr Transition kMainTransitions[] = {
    {st::kAfterBattle, 0, sh::kTickAfterBattle, st::kStay},
    {st::kAfterBattle, 40, sh::kOnLeaveAfterRace, st::kDriving},
    {st::kAfterBattle, 49, Transition::kNoHandler, st::kLeavingHighway},
    {st::kAfterBattle, 44, sh::kOnAbort, st::kAfterAbort},
    {st::kAfterBattle, 42, sh::kOnNextStage, st::kBetweenStages},
    {st::kAfterBattle, 31, sh::kStopCars, st::kStay},
    {st::kLeavingHighway, 0, sh::kTickLeaving, st::kStay},
    {st::kLeavingHighway, 50, sh::kUnload, st::kLeaving},
    {st::kPausedDriving, 0, Transition::kDoNothing, st::kStay},
    {st::kPausedDriving, 29, sh::kUnpause, st::kDriving},
    {st::kPausedDriving, 32, sh::kResumeCars, st::kDriving},
    {st::kPausedDriving, 44, sh::kOnAbort, st::kAfterAbort},
    {st::kPausedDriving, 49, Transition::kNoHandler, st::kLeavingHighway},
    {st::kPausedDriving, 14, sh::kOnRollingStart, st::kRollingStart},
    {st::kPausedBattle, 0, Transition::kDoNothing, st::kStay},
    {st::kPausedBattle, 29, sh::kUnpause, st::kBattle},
    {st::kPausedBattle, 32, sh::kResumeCars, st::kBattle},
    {st::kPausedBattle, 58, sh::kResumeCars, st::kBattle},
    {st::kPausedBattle, 44, sh::kOnAbort, st::kAfterAbort},
    {st::kPausedBattle, 49, Transition::kNoHandler, st::kLeavingHighway},
    {st::kPausedBattle, 14, sh::kOnRollingStart, st::kRollingStart},
    {st::kAfterAbort, 4, sh::kOnAbortDone, st::kDriving},
};
constexpr FunctorSlots kMainSlots[] = {{676, 2148}, {1380, 2596}, {3108, 2212}, {740, 2916}, {1124, 2276},
                                       {100, 1540}, {132, 1604},  {196, 1668},  {260, 1732}, {324, 1796},
                                       {388, 1860}, {452, 1924},  {3076, 1988}, {516, 2052}, {580, 2116},
                                       {644, 2180}, {708, 2244},  {772, 2308},  {836, 2372}, {3044, 2436},
                                       {900, 2500}, {964, 2564}};

// Between stages: the next stage's countdown goes into a battle (play mode 1)
// or back to driving (2, 4 and 6).
constexpr Transition kStagesTransitions[] = {
    {st::kBetweenStages, 0, sh::kStageTick, st::kStay},
    {st::kBetweenStages, 26, sh::kOnStageCountdown, st::kBattle},
};
constexpr FunctorSlots kStagesSlots[] = {{1028, 2628}, {1092, 2692}};
constexpr Transition kStagesDrivingTransitions[] = {
    {st::kBetweenStages, 0, sh::kStageTick, st::kStay},
    {st::kBetweenStages, 26, sh::kOnStageCountdown, st::kDriving},
};
constexpr FunctorSlots kStagesDrivingSlots[] = {{1156, 2756}, {1220, 2820}};

constexpr Transition kRollingTransitions[] = {
    {st::kRollingStart, 0, sh::kRollingStartTick, st::kStay},
    {st::kRollingStart, 10, sh::kOnRollingStartDone, st::kBattle},
    {st::kRollingStart, 31, sh::kStopCars, st::kStay},
    {st::kRollingStart, 32, sh::kResumeCars, st::kStay},
};
constexpr FunctorSlots kRollingSlots[] = {{1284, 2884}, {1348, 2948}, {1412, 3012}, {1476, 1572}};

}  // namespace

namespace game {

// RaceSounds::OnSceneStart (sub_821744D8, set-up state, message 4): the
// effects level back to the option's, the effects bank (CAR_SE.XWB) read
// into physical memory (RaceSounds::OnEffectsBankLoaded when done), the 14
// bank holders made, the roaming music started, the listener at the origin;
// the cars to be built.
void RaceSoundsOnSceneStart(Guest& g, RaceSounds* sounds) {
  guest::StackFrame frame(g.ctx, 192);
  sounds->state = 0;
  FloatGlobal(kEffectsLevel) = float(FloatGlobal(kEffectsOption));
  sounds->cars_stopped = 0;
  const uint32_t bytes = ArchiveAssetSize(kEffectsBankAsset);  // Archive::GetSize
  sounds->effects_buffer = 0;
  sounds->effects_buffer = AllocatePhysical(g, bytes);
  Global(kEffectsBankLoaded) = 0;
  const uint32_t buffer = sounds->effects_buffer;
  sounds->unknown_9636 = 0;
  sounds->wait_ticks = 0;
  ArchiveLoad(g, kEffectsBankAsset, buffer, kOnEffectsBankLoaded, 0u, 0u, 0u);  // Archive::Load
  for (uint32_t i = 0; i < 2 * uint32_t(kCarSoundsCount); i++) {
    // The XPR constructor makes the 24-byte record; it's cleared again after.
    const uint32_t holder = memory::OperatorNew(g, kHolderBytes);  // operator new
    if (holder != 0) {
      XprConstruct(At<XPR>(holder));
    }
    *guest::Element<u32_be>(kSoundHolderPairs, i) = holder;
    Memset(g, holder, 0, kHolderBytes);
  }
  MusicPlayRoaming(g, sounds);
  const uint32_t velocity = frame.Local(80);
  const uint32_t up = frame.Local(96);
  const uint32_t front = frame.Local(112);
  const uint32_t position = frame.Local(128);
  *At<Vector>(velocity) = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  *At<Vector>(up) = Vector{0.0f, 1.0f, 0.0f, 1.0f};
  *At<Vector>(front) = Vector{1.0f, 0.0f, 0.0f, 1.0f};
  *At<Vector>(position) = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  SetListener(g, position, front, up, velocity);
  sounds->cars_set_up = 1;
}

// RaceSounds::Init (sub_82175238): the race's play mode kept, each car slot's
// tables cleared and its two engine bank buffers allocated (and cleared), the
// car sounds made (CarSounds::Init), and the machine's transitions added,
// by play mode (docs/audio.md, "The race sounds").
void RaceSoundsInit(Guest& g, RaceSounds* sounds) {
  constexpr uint32_t kFrameBytes = 3280;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  sounds->course_kind = int32_t(uint32_t(At<RaceData>(Global(kRaceData))->play_mode));
  for (uint32_t slot = 0; slot < uint32_t(kCarSoundsCount); slot++) {
    *guest::Element<u32_be>(kSoundLoaded, slot) = 0;
    *guest::Element<u32_be>(kSoundLoading, slot) = 0;
    *At<uint8_t>(kSlotFlags + slot) = 0;
    *guest::Element<u32_be>(kSlotNumbers, slot) = slot;
    *guest::Element<u32_be>(kSoundBuffersA, slot) = 0;
    *guest::Element<u32_be>(kSoundBuffersB, slot) = 0;
    *guest::Element<u32_be>(kSoundBuffersA, slot) = AllocatePhysical(g, kSlotBufferABytes);
    const uint32_t buffer_b = AllocatePhysical(g, kSlotBufferBBytes);
    *guest::Element<u32_be>(kSoundBuffersB, slot) = buffer_b;
    Memset(g, buffer_b, 0, kSlotBufferBBytes);
    Memset(g, *guest::Element<u32_be>(kSoundBuffersA, slot), 0, kSlotBufferABytes);
  }
  CarSoundsInit(g);  // CarSounds::Init
  StateTable* machine = reinterpret_cast<StateTable*>(sounds->machine);
  const uint32_t owner = AddressOf(sounds);
  const int32_t play_mode = sounds->course_kind;
  machine->state = st::kSetUp;
  auto add = [&](const Transition* transitions, const FunctorSlots* slots, size_t count) {
    AddTransitionsOnFrame(g, machine, owner, transitions, slots, count, kCallerFrame);
  };
  if (play_mode == int32_t(RaceData::kPlayReplay)) {
    add(&kReplayStartTransition, &kReplayStartSlots, 1);
  } else {
    add(&kStartTransition, &kStartSlots, 1);
  }
  add(kDrivingTransitions, kDrivingSlots, std::size(kDrivingTransitions));
  const bool battles = play_mode == int32_t(RaceData::kPlayCareer);
  const bool battle_over_while_driving = play_mode == 2 || play_mode == int32_t(RaceData::kPlaySplitScreen) ||
                                        play_mode == int32_t(RaceData::kPlaySystemLink);
  if (battles) {
    add(kBattleTransitions, kBattleSlots, std::size(kBattleTransitions));
  }
  if (battle_over_while_driving) {
    add(kDrivingBattleOverTransitions, kDrivingBattleOverSlots, std::size(kDrivingBattleOverTransitions));
  }
  add(kMainTransitions, kMainSlots, std::size(kMainTransitions));
  if (battles) {
    add(kStagesTransitions, kStagesSlots, std::size(kStagesTransitions));
  }
  if (battle_over_while_driving) {
    add(kStagesDrivingTransitions, kStagesDrivingSlots, std::size(kStagesDrivingTransitions));
  }
  add(kRollingTransitions, kRollingSlots, std::size(kRollingTransitions));
}

}  // namespace game

#define SBX_RACE_SOUNDS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();               \
  Guest g(ctx, base);

// RaceSounds::ResumeCars
extern "C" GUEST_FUNC(sub_82173B18) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173B18)
  ResumeCarSounds(g);
}

// RaceSounds::OnEffectsBankLoaded
extern "C" GUEST_FUNC(sub_82173D90) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173D90)
  Global(kEffectsBankLoaded) = 1;
}

// RaceSounds::SetListener: the manager is read each time.
extern "C" GUEST_FUNC(sub_82173760) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173760)
  SetListener(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// RaceSounds::OnStageCountdown
extern "C" GUEST_FUNC(sub_82173BE0) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173BE0)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  RestoreEffects();
  sounds->cars_set_up = 1;
  SetState(sounds, RaceSounds::kCarsHeld, 0);
}

// RaceSounds::OnAbortDone
extern "C" GUEST_FUNC(sub_82173BB8) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173BB8)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  sounds->cars_set_up = 1;
  SetState(sounds, RaceSounds::kCarsHeld, 0);
  RestoreEffects();
}

// RaceSounds::OnRollingStartDone
extern "C" GUEST_FUNC(sub_82173C08) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173C08)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  const uint32_t state = sounds->state;
  if ((state & RaceSounds::kCarsBuilt) && !(state & RaceSounds::kCarsHeld)) {
    StopCars(g, sounds);
    SetState(sounds, RaceSounds::kBit10000, RaceSounds::kCarsHeld);
  }
  const uint32_t now = sounds->state & ~RaceSounds::kCarsHeld;
  sounds->cars_set_up = 1;
  sounds->state = now;
}

// RaceSounds::OnCountdown: sub_8210FFA0 is CarSound::Update.
extern "C" GUEST_FUNC(sub_82174828) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174828)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  sbx::online::UpdateCarSound(g, Global(kCarSounds));
  RequestMusicChange(sounds, RaceSounds::kMusicChange);
  PickMusic(g, sounds);
}

// RaceSounds::OnLeaveAfterRace: sub_82173DE0 is CarSounds::Tick.
extern "C" GUEST_FUNC(sub_82174D20) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174D20)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  CarSoundsTick(g, sounds);
  RequestMusicChange(sounds, RaceSounds::kMusicChange);
  RestoreEffects();
}

// RaceSounds::OnNextStage
extern "C" GUEST_FUNC(sub_82174D88) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174D88)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  StopCars(g, sounds);
  RequestMusicChange(sounds, RaceSounds::kMusicChange | RaceSounds::kCarsHeld);
  PickMusic(g, sounds);
}

// RaceSounds::OnAbort
extern "C" GUEST_FUNC(sub_82173B60) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173B60)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  StopCars(g, sounds);
  RequestMusicChange(sounds, RaceSounds::kMusicChange | RaceSounds::kCarsHeld);
}

// RaceSounds::OnRollingStart: sub_82174048 is CarSounds::Build.
extern "C" GUEST_FUNC(sub_82174F80) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174F80)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  if (sounds->cars_set_up == 1) {
    CarSoundsBuild(g, sounds);
  }
  RequestMusicChange(sounds, RaceSounds::kMusicChange);
  PickMusic(g, sounds);
}

// The music: r3 the race sounds where they take them.
extern "C" GUEST_FUNC(sub_821737C8) {
  SBX_RACE_SOUNDS_FALLBACK(sub_821737C8)
  ctx.r3.u64 = game::RaceSoundsFadeMusic(g) ? 1 : 0;
}
extern "C" GUEST_FUNC(sub_82173888) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173888)
  game::RaceSoundsRestoreMusicLevel(g);
}
extern "C" GUEST_FUNC(sub_82173900) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173900)
  game::RaceSoundsTickLeaving(g, At<RaceSounds>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_821739A8) {
  SBX_RACE_SOUNDS_FALLBACK(sub_821739A8)
  game::RaceSoundsPause(g);
}
extern "C" GUEST_FUNC(sub_82173A40) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173A40)
  game::RaceSoundsUnpause(g);
}
// RaceSounds::StopCars: the seven car sounds stopped.
extern "C" GUEST_FUNC(sub_82173AC0) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173AC0)
  StopCarSounds(g);
}
extern "C" GUEST_FUNC(sub_82173C70) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173C70)
  game::MusicPlayRoaming(g, At<RaceSounds>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_821741B8) {
  SBX_RACE_SOUNDS_FALLBACK(sub_821741B8)
  game::MusicPlayRequested(g, At<RaceSounds>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_821743B0) {
  SBX_RACE_SOUNDS_FALLBACK(sub_821743B0)
  game::MusicRequestBattle(At<RaceSounds>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82174A60) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174A60)
  game::RaceSoundsOnBattleOver(g, At<RaceSounds>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82174668) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174668)
  game::RaceSoundsTickDriving(g, At<RaceSounds>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82174890) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174890)
  game::RaceSoundsRaceTick(g, At<RaceSounds>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82174AD0) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174AD0)
  game::RaceSoundsTickAfterBattle(g, At<RaceSounds>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82174DE8) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174DE8)
  game::RaceSoundsBattleMusicTick(g, At<RaceSounds>(ctx.r3.u32), false);
}
extern "C" GUEST_FUNC(sub_82174FF0) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174FF0)
  game::RaceSoundsBattleMusicTick(g, At<RaceSounds>(ctx.r3.u32), true);
}
extern "C" GUEST_FUNC(sub_82175198) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82175198)
  game::RaceSoundsUnload(g, At<RaceSounds>(ctx.r3.u32));
}

// CarSounds::Build and Tick: r3 the race sounds.
extern "C" GUEST_FUNC(sub_82174048) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174048)
  game::CarSoundsBuild(g, At<RaceSounds>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82173DE0) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173DE0)
  game::CarSoundsTick(g, At<RaceSounds>(ctx.r3.u32));
}

// RaceSounds::OnSceneStart and RaceSounds::Init: r3 the race sounds.
extern "C" GUEST_FUNC(sub_821744D8) {
  SBX_RACE_SOUNDS_FALLBACK(sub_821744D8)
  game::RaceSoundsOnSceneStart(g, At<RaceSounds>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82175238) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82175238)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  game::RaceSoundsInit(g, sounds);
  ctx.r3.u64 = AddressOf(sounds);  // As the original leaves it.
}
