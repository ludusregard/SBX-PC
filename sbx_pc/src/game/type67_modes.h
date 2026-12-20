// The type 6 and 7 front-end modes' calls other files make (type67_modes.cpp):
// the dialogs' steps and the garage stand.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

struct Dialog;
struct GarageStageHolder;

// Dialog's steps: CloseConfirmStep, OpenNoticeStep, CloseNoticeStep and
// MoveCursorStep (sub_82238EF8, sub_82230288, sub_8223FC88, sub_82230320):
// nonzero once the step is done.
uint32_t DialogCloseConfirmStep(guest::Guest& g, Dialog* dialog);
uint32_t DialogOpenNoticeStep(guest::Guest& g, Dialog* dialog);
uint32_t DialogCloseNoticeStep(guest::Guest& g, Dialog* dialog);
uint32_t DialogMoveCursorStep(guest::Guest& g, Dialog* dialog);

// GarageStage::SetPlates and CameraCommand (sub_82176E38, sub_8217E7E0: in
// the camera's mode 2 only command 20 is taken).
void GarageStageSetPlates(GarageStageHolder* holder, uint32_t plates);
void GarageStageCameraCommand(guest::Guest& g, GarageStageHolder* holder, uint32_t command);
// StandScene::PollTeardown (sub_82177B38: true once the teardown has run its
// frames) and StandScene::Release (sub_8217E628).
bool StandScenePollTeardown(guest::Guest& g);
void StandSceneRelease(guest::Guest& g);
// StandScene::Create (GarageStage::SetUpCarScene, sub_8217E9F0): `cars` the
// cars of each kind. Wrapped by the parking area's hook.
void StandSceneCreate(guest::Guest& g, uint32_t cars);

}  // namespace game
