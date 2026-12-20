// The game's message queues (GameMessages::Dispatch, sub_82106478).
// Message 0 is Update (all game logic), 1 is Draw.
//
// On a render-only pass in a race (--subtick), Update messages are consumed
// without being delivered. In the menus no message is delivered, since their
// state tables tick on message 1; their UI movies are drawn again instead.
// See docs/functions.md.

#pragma once

#include <cstdint>

namespace guest {
struct Guest;
}

namespace subtick {

// GameMessages::Dispatch (sub_82106478) and Race::DrawStep (sub_82159540),
// as wrapped here: `dispatcher` the message dispatcher, `scene` the race's.
void DispatchGameMessages(guest::Guest& g, uint32_t dispatcher);
void RaceDrawStep(guest::Guest& g, uint32_t scene);

// Main thread, in WaitForFrame.
void GameMessages_OnPassFinished(uint8_t* base);

// Main thread.
void GameMessages_SetRenderOnlyPass(bool render_only);
bool GameMessages_IsRenderOnlyPass();

// Main thread: whether the last logic pass ran the race's draw step.
bool GameMessages_InRace();

// Main thread.
bool GameMessages_Delivering();

// Main thread: the handler's target being delivered to, or 0.
uint32_t GameMessages_HandlerTarget();

// Main thread: out of a race and the scene mode unchanged for two logic
// passes. A mode change sets up over its first ticks.
bool GameMessages_MenusSettled();

// Any thread: no menu frames between ticks while set. Online play sets it
// from a race's start until the race is drawn: uncapped, the joiner's lobby
// never loaded the race.
void GameMessages_HoldMenusAt30Hz(bool hold);

uint64_t GameMessages_PassNumber();

uint64_t GameMessages_LastLogicPass();

// Any thread, for diagnostics: the pass as of its start.
void GameMessages_PassFromAnyThread(uint64_t& number, bool& render_only, bool& main_thread);


}  // namespace subtick
