// The camera passes and app cameras (cameras.cpp) for native callers.

#pragma once

#include "game/guest_types.h"

namespace game {

struct CameraPass;  // race_camera.h

// CameraPasses::RecordBegins (sub_8209F998): the adapter's wrapper
// (frame_state_diff.cpp) isn't run for native callers.
void CameraPassesRecordBegins(guest::Guest& g);

// Called by the wrappers in debug/frame_state_diff.cpp and
// subtick/car_transforms.cpp: CameraPasses::RecordEnds (sub_8209F9F8),
// CameraPass::Disable (sub_820A0B40), CameraPasses::EnableForView
// (sub_820AA160), CameraPass::Update (sub_820A3B98).
void CameraPassesRecordEnds(guest::Guest& g);
void CameraPassDisable(CameraPass* pass);
void CameraPassesEnableForView();
void CameraPassUpdate(guest::Guest& g, CameraPass* pass);

}  // namespace game
