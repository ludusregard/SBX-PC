// The race HUD machine (race mode + 128664): one of the race mode's state
// machines. Its states run the in-race screens (race_hud.h) by the play mode
// it copies at the start.

#pragma once

#include "game/game_modes.h"
#include "game/guest_types.h"
#include "game/race_hud.h"

namespace game {

struct RaceHudMachine {
  StateTable machine;
  ptr<RaceScreens> screens;
  u32_be play_mode;  // RaceData::play_mode.
  u32_be paused_30;  // Set by message 30, cleared by the set-up and the pause's close.
};
GUEST_SIZE(RaceHudMachine, 9620);
GUEST_OFFSET(RaceHudMachine, screens, 9608);
GUEST_OFFSET(RaceHudMachine, paused_30, 9616);

// RaceHudMachine::Init (sub_8216C590)
void RaceHudMachineInit(guest::Guest& g, RaceHudMachine* m);

}  // namespace game
