// The post effects' calls (post_effect_objects.cpp) for native callers.

#pragma once

#include "game/guest_types.h"

namespace game {

// PostEffects::MarkUpdated, ToggleNoHistory and DestroyRace (sub_821324E0,
// sub_82132510, sub_82132548).
void PostEffectsMarkUpdated();
void PostEffectsToggleNoHistory();
void PostEffectsDestroyRace(guest::Guest& g);
// PostEffects::Create and InitBoot (sub_821374F0, sub_82137710): device 0 is
// the one held here.
void PostEffectsCreate(guest::Guest& g, uint32_t device, uint32_t effect);
void PostEffectsInitBoot(guest::Guest& g, uint32_t device);
// PostEffects::Record (sub_82132438) and Get (sub_821325C0: the effect at
// `index`), wrapped by src/debug/frame_state_diff.cpp.
void PostEffectsRecord(guest::Guest& g);
uint32_t PostEffectsGet(uint32_t index);
// MotionBlur::Record (sub_82134EC8) and Glow::Record (sub_821364B0): the
// effect's address. Wrapped by src/hooks/post_effects.cpp.
void MotionBlurRecord(guest::Guest& g, uint32_t blur);
void GlowRecord(guest::Guest& g, uint32_t glow);

}  // namespace game
