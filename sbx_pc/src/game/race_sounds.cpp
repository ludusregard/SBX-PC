// Race sound handlers (--native_race_sounds). The sound manager's slots, the
// car sounds, the music pick and the ticks are still recompiled. See
// docs/audio.md.

#include "game/race_sounds.h"

#include "base/settings.h"

SBX_SETTING_BOOL(native_race_sounds, true, "Overrides", "Race", "Race sound handlers.");

namespace {

using game::RaceSounds;
using game::SoundManager;
using guest::At;
using guest::Guest;
using guest::u32_be;

bool On() { return SBX_GET(native_race_sounds); }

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
// is sub_821743B0.
void StopCars(Guest& g, RaceSounds* sounds) { g.Call(sub_8210FEC0, sounds); }
void PickMusic(Guest& g, RaceSounds* sounds) { g.Call(sub_821743B0, sounds); }

}  // namespace

#define SBX_RACE_SOUNDS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                 \
  if (!On()) {                         \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

// RaceSounds::ResumeCars: as the original, CarSound::ResumeAll (sub_8210E440)
// runs seven times on slot 0; the other cars restart from their update.
extern "C" REX_FUNC(sub_82173B18) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173B18)
  for (int i = 0; i < 7; i++) {
    g.Call(sub_8210E440, Global(kCarSounds));
  }
}

// RaceSounds::OnEffectsBankLoaded
extern "C" REX_FUNC(sub_82173D90) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173D90)
  Global(kEffectsBankLoaded) = 1;
}

// RaceSounds::SetListener: the manager is read each time.
extern "C" REX_FUNC(sub_82173760) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173760)
  const uint32_t a = ctx.r3.u32, d = ctx.r6.u32;
  auto manager = [] { return At<SoundManager>(Global(kSoundManager)); };
  g.CallVirtual(manager(), 26);
  g.CallVirtual(manager(), 25, a);
  g.CallVirtual(manager(), 27, d);
}

// RaceSounds::OnStageCountdown
extern "C" REX_FUNC(sub_82173BE0) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173BE0)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  RestoreEffects();
  sounds->cars_set_up = 1;
  SetState(sounds, RaceSounds::kCarsHeld, 0);
}

// RaceSounds::OnAbortDone
extern "C" REX_FUNC(sub_82173BB8) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173BB8)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  sounds->cars_set_up = 1;
  SetState(sounds, RaceSounds::kCarsHeld, 0);
  RestoreEffects();
}

// RaceSounds::OnRollingStartDone
extern "C" REX_FUNC(sub_82173C08) {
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
extern "C" REX_FUNC(sub_82174828) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174828)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  g.Call(sub_8210FFA0, Global(kCarSounds));
  RequestMusicChange(sounds, RaceSounds::kMusicChange);
  PickMusic(g, sounds);
}

// RaceSounds::OnLeaveAfterRace: sub_82173DE0 is CarSounds::Tick.
extern "C" REX_FUNC(sub_82174D20) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174D20)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  g.Call(sub_82173DE0, sounds);
  RequestMusicChange(sounds, RaceSounds::kMusicChange);
  RestoreEffects();
}

// RaceSounds::OnNextStage
extern "C" REX_FUNC(sub_82174D88) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174D88)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  StopCars(g, sounds);
  RequestMusicChange(sounds, RaceSounds::kMusicChange | RaceSounds::kCarsHeld);
  PickMusic(g, sounds);
}

// RaceSounds::OnAbort
extern "C" REX_FUNC(sub_82173B60) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82173B60)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  StopCars(g, sounds);
  RequestMusicChange(sounds, RaceSounds::kMusicChange | RaceSounds::kCarsHeld);
}

// RaceSounds::OnRollingStart: sub_82174048 is CarSounds::Build.
extern "C" REX_FUNC(sub_82174F80) {
  SBX_RACE_SOUNDS_FALLBACK(sub_82174F80)
  RaceSounds* sounds = At<RaceSounds>(ctx.r3.u32);
  if (sounds->cars_set_up == 1) {
    g.Call(sub_82174048, sounds);
  }
  RequestMusicChange(sounds, RaceSounds::kMusicChange);
  PickMusic(g, sounds);
}
