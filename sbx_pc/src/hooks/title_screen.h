// The boot up to the title screen and the title's idle wait (title_screen.cpp).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace hooks {

// TitleScreen::Update (sub_8221FC48) with --attract_after_s.
void TitleScreenUpdate(guest::Guest& g, uint32_t dispatcher, uint32_t screen);
// StateTable::Handle (sub_82106410), logged with --log_boot_modes and watched
// for the autosave: `set` the handler set, `message_address` the message;
// the native code's answer.
uint32_t StateTableHandle(guest::Guest& g, uint32_t set, uint32_t message_address);

}  // namespace hooks
