// Autosave: saves at the garage's top menu after racing or a shop or car menu.

#pragma once

#include "guest.h"

#include <cstdint>

namespace hooks {

// Main thread, from StateTable::Handle's override (title_screen.cpp).
// `object` took message `id` in state `before`; ctx.r3, its result, is left as is.
bool Autosave_Watching();
void Autosave_OnDispatch(PPCContext& ctx, uint8_t* base, uint32_t object, uint32_t id,
                         uint32_t before);

// Main thread. From the garage top's load step (sub_8218C240), on every garage entry.
void Autosave_OnGarageTopLoadStep(uint32_t garage_top);

// Main thread. After Race::DrawStep.
void Autosave_OnRaceDrawn();

}  // namespace hooks
