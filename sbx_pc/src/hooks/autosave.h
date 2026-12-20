// Autosave: saves at the garage's top menu after racing or a shop or car menu.

#pragma once

#include "guest.h"

#include <cstdint>

namespace guest {
struct Guest;
}

namespace hooks {

// Main thread, from StateTable::Handle's override (title_screen.cpp).
// `object` took message `id` in state `before`; `entry` the table entry it answered.
bool Autosave_Watching();
void Autosave_OnDispatch(guest::Guest& g, uint32_t object, uint32_t id, uint32_t before,
                         uint32_t entry);

// Main thread. From the garage top's load step (sub_8218C240), on every garage entry.
void Autosave_OnGarageTopLoadStep(uint32_t garage_top);

// Main thread. After Race::DrawStep.
void Autosave_OnRaceDrawn();

// SaveGame's calls for a player (0), with --log_autosave's trace by caller
// (the adapters' return address; 0 from native code): RequestDevice
// (sub_8228CD98), the device state (sub_8228CDD0), the failure (sub_8228CE08),
// AcknowledgeFailure (sub_8228CE40), Read (sub_8228CFA8) and Write
// (sub_8228CEE8).
uint32_t SaveGameRequestDevice(guest::Guest& g, uint32_t player, uint32_t caller = 0);
uint32_t SaveGameDeviceState(guest::Guest& g, uint32_t player, uint32_t caller = 0);
uint32_t SaveGameFailure(guest::Guest& g, uint32_t player, uint32_t caller = 0);
uint32_t SaveGameAcknowledgeFailure(guest::Guest& g, uint32_t player, uint32_t caller = 0);
uint32_t SaveGameRead(guest::Guest& g, uint32_t player, uint32_t caller = 0);
void SaveGameWrite(guest::Guest& g, uint32_t caller = 0);

}  // namespace hooks
