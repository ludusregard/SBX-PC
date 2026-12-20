// The scenery lists' calls (scenery_lists.cpp) for native callers.

#pragma once

#include "game/guest_types.h"

namespace game {

// Recorder::RecordObject (sub_8257ACD0; wrapped by subtick, car_transforms.cpp):
// the object at `world` recorded with `view_projection` (the model it's passed
// isn't read). Returns the command's first slot.
uint32_t RecorderRecordObject(guest::Guest& g, uint32_t view_projection, uint32_t world);

}  // namespace game
