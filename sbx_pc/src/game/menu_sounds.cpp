// Menu sound and volume option helpers. The sound
// manager is called through its vtable and stays recompiled.

#include "game/menu_sounds.h"

#include "base/settings.h"
#include "game/guest_types.h"


namespace {

using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

// The AudioManager pointer and its vtable slots.
constexpr uint32_t kSoundManager = 0x826B5960;
constexpr uint32_t kPlayCue2DSlot = 10;         // (bank*, cue*, volume*)
constexpr uint32_t kGetCategorySlot = 29;       // (name) -> category, -1 for none
constexpr uint32_t kSetCategoryVolumeSlot = 30;  // (category*, volume*)

// Category name strings.
constexpr uint32_t kDefaultCategory = 0x8200A5C4;  // "Default": the effects
constexpr uint32_t kMusicCategory = 0x820082DC;    // "Music"

// The last volumes the game set.
constexpr uint32_t kEffectsVolume = 0x82606BC0;
constexpr uint32_t kEffectsVolume2 = 0x82606BC4;
constexpr uint32_t kMusicVolume = 0x82606B74;

constexpr int kMaxVolumeSetting = 15;


void* SoundManager() { return At<void>(*At<u32_be>(kSoundManager)); }

float GainOf(int setting) {
  if (setting == 0) {
    return 0.0f;
  }
  if (setting == kMaxVolumeSetting) {
    return 1.0f;
  }
  return float(setting) * (1.0f / kMaxVolumeSetting);
}

// The manager takes the category and gain by address, so both live on the
// guest stack.
float SetCategoryVolume(Guest& g, uint32_t category_name, int setting, uint32_t get_return,
                        uint32_t set_return) {
  guest::StackFrame frame(g.ctx, 112);
  f32_be* gain = At<f32_be>(frame.Local(80));
  i32_be* category = At<i32_be>(frame.Local(88));
  *gain = GainOf(setting);
  {
    guest::ReturnAddress from(g, get_return);
    *category = int32_t(g.CallVirtual(SoundManager(), kGetCategorySlot, category_name));
  }
  if (*category != -1) {
    guest::ReturnAddress from(g, set_return);
    g.CallVirtual(SoundManager(), kSetCategoryVolumeSlot, category, gain);
  }
  return *gain;
}

}  // namespace

// MenuSound::Play: bank 0, full volume.
void game::PlayMenuCue(Guest& g, uint32_t cue_index) {
  guest::StackFrame frame(g.ctx, 112);
  f32_be* volume = At<f32_be>(frame.Local(80));
  u32_be* cue = At<u32_be>(frame.Local(84));
  u32_be* bank = At<u32_be>(frame.Local(88));
  *cue = cue_index;
  *volume = 1.0f;
  *bank = 0;
  guest::ReturnAddress from(g, 0x82110360);
  g.CallVirtual(SoundManager(), kPlayCue2DSlot, bank, cue, volume);
}

extern "C" GUEST_FUNC(sub_82110318) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  game::PlayMenuCue(g, ctx.r3.u32);
}

// Sound::Play: full volume.
void game::PlaySoundCue(Guest& g, u32_be* bank, u32_be* cue) {
  guest::StackFrame frame(g.ctx, 96);
  f32_be* volume = At<f32_be>(frame.Local(80));
  *volume = 1.0f;
  guest::ReturnAddress from(g, 0x82173750);
  g.CallVirtual(SoundManager(), kPlayCue2DSlot, bank, cue, volume);
}

extern "C" GUEST_FUNC(sub_82173710) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  game::PlaySoundCue(g, At<u32_be>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

// SoundOptions::SetEffectsVolume
void game::SetEffectsVolumeSetting(Guest& g, int8_t setting) {
  const float gain = SetCategoryVolume(g, kDefaultCategory, setting, 0x821B8144, 0x821B816C);
  *At<f32_be>(kEffectsVolume) = gain;
  *At<f32_be>(kEffectsVolume2) = gain;
}

extern "C" GUEST_FUNC(sub_821B80C8) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  game::SetEffectsVolumeSetting(g, int8_t(ctx.r3.u32));
}

// SoundOptions::SetMusicVolume
void game::SetMusicVolumeSetting(Guest& g, int8_t setting) {
  *At<f32_be>(kMusicVolume) = SetCategoryVolume(g, kMusicCategory, setting, 0x821B8214, 0x821B823C);
}

extern "C" GUEST_FUNC(sub_821B8198) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  game::SetMusicVolumeSetting(g, int8_t(ctx.r3.u32));
}
