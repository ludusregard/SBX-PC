// The app start-up's helpers (app_start_up.cpp) that other code calls.

#pragma once

#include "game/guest_types.h"

namespace game {

// ReportReadError (sub_8209AD48): the disc error screen; doesn't come back.
void ReportReadError(guest::Guest& g);
// Surface::EdramTiles (sub_8209AE88): the 5,120-byte EDRAM tiles a render
// target of the size and format takes.
uint32_t EdramTiles(uint32_t width, uint32_t height, uint32_t format, int32_t multisample);
// SceneTarget::RecordTargets (sub_8209AF68): the recorder's (at its address)
// targets recorded on the command list.
void SceneTargetRecordTargets(guest::Guest& g, uint32_t recorder, uint32_t commands);
// AppCameraEntry::AppCameraEntry (sub_820A7568), at its address.
void AppCameraEntryConstruct(uint32_t entry);

}  // namespace game
