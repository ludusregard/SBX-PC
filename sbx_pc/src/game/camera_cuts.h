// Camera cuts: where the game's camera code switches or snaps the view. The
// native camera code reports each one where it happens; subtick then doesn't
// blend the camera across it, and the effects that carry earlier frames
// (bloom, motion blur, eye adaptation, AO, the frame blend) start again
// (subtick/camera_cuts.cpp, hooks/post_effects.cpp, renderer/passes*.cpp).
//
// Report a cut on the tick its new view is first written to the viewport.

#pragma once

namespace game {

enum class CameraCut {
  kModeChange,    // RaceCamera::SetMode: view button, race start, restore, the director's switches.
  kChaseReset,    // The chase camera put straight behind the car (the reset button).
  kTvCamera,      // A TV camera's zone or path changes.
  kScriptedShot,  // The scripted camera's next shot, or its next/previous camera pick.
  kGaragePreset,  // The garage camera takes one of its presets.
};

void NoteCameraCut(CameraCut cut);

}  // namespace game
