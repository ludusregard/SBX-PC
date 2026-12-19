// Tick replay's notes from the main thread (--tick_replay): what the frames
// between ticks need that the tick's command list doesn't hold.
//
// - World-space sprites (light trails, the opponent marker, world sprites):
//   their corners as recorded on the tick (blended to the tick frame's point)
//   and at the blend's two ends, so the frames between ticks can find them in
//   the kept inline vertices and move them on.
// - The debug camera: its pass at the last two ticks, so its frames between
//   ticks are blended like the game's cameras.
// - The UI movies' draws and their samples a half and a whole tick on
//   (subtick/ui_samples.h).
//
// Notes are taken on a tick's list and sealed with it (TickNotes_Seal from
// TickTags_TakeList); the render thread finds them by the list's serial.

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "subtick/tick_tags.h"
#include "subtick/ui_samples.h"

namespace subtick {

// A sprite's four corners (x, y, z each): as recorded, and at amount 0 and 1.
struct SpriteNote {
  std::array<float, 12> recorded{};
  std::array<float, 12> ends[2]{};
};

struct TickNotes {
  std::vector<SpriteNote> sprites;
  std::vector<UiDrawNote> ui_draws;
};

// Main thread, a logic pass (no-op when tick replay is off): a sprite's
// corners (16 floats: x, y, z, pad each) as recorded, and its last two ticks'.
void TickNotes_AddSprite(const float* recorded, const float* before, const float* now);
// Main thread, a sprite built around a blended center (the opponent marker):
// its recorded corners (16 floats) move with the center (`at`: the center it
// was built from; `before`/`now`: the last two ticks', 3 floats each).
void TickNotes_AddCentred(const float* recorded, const float* at, const float* before,
                          const float* now);
// Main thread, as a list is handed over: the notes taken since the last one
// go with this list (kept for a logic pass's list only).
void TickNotes_Seal(uint64_t serial, bool logic_pass);
// Render thread: a list's notes (null when none).
std::shared_ptr<const TickNotes> TickNotes_Find(uint64_t serial);

// Main thread, a tick's list with the debug camera on: the camera's two ends
// become its pass at the last tick and this one (both ends are this tick's
// camera when it's the first).
void TickBlend_DebugCameraEnds(TickCamera& camera);
// Main thread, a tick's list without the debug camera: its last ends forgotten.
void TickBlend_ForgetDebugCamera();

}  // namespace subtick
