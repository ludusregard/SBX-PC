// Camera cuts reported by the native camera code (game/camera_cuts.h), counted
// for the camera blend (subtick/car_transforms.cpp) and the effects reset.
// With --native_camera_modes or --native_race_camera off, the recompiled
// cameras report nothing.

#include "game/camera_cuts.h"

#include "subtick/car_transforms.h"

namespace {

const char* Name(game::CameraCut cut) {
  switch (cut) {
    case game::CameraCut::kModeChange: return "race camera mode change";
    case game::CameraCut::kChaseReset: return "chase camera reset";
    case game::CameraCut::kTvCamera: return "TV camera change";
    case game::CameraCut::kScriptedShot: return "scripted camera shot change";
    case game::CameraCut::kGaragePreset: return "garage camera preset";
  }
  return "camera cut";
}

}  // namespace

void game::NoteCameraCut(CameraCut cut) {
  subtick::CarTransforms_GameCameraCut(Name(cut));
}
