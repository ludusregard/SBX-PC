// Scene target: its bound targets recorded (scene_target.cpp).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

// SceneTarget::RecordBoundTargets (sub_8209B178): the scene target's surface
// and final word recorded on the command list `list` (guest address); `word`
// passed on to the recorder (unread).
void SceneTargetRecordBoundTargets(guest::Guest& g, uint32_t list, uint32_t word);

}  // namespace game
