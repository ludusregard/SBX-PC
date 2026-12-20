// The video output (video_output.cpp): the owner of
// the GPU device. Its object is race_camera.h's DisplaySettings.

#pragma once

#include "game/guest_types.h"

namespace game {

struct DisplaySettings;

DisplaySettings* VideoOutputConstruct(guest::Guest& g, DisplaySettings* output);  // sub_825736A8
void VideoOutputDestroy(guest::Guest& g, DisplaySettings* output);               // sub_82573028
// The device made (0 when it can't be); `mode` picks the aspect word.
uint32_t VideoOutputSetUpDisplay(guest::Guest& g, DisplaySettings* output, uint32_t mode);
uint32_t VideoOutputLockDevice(guest::Guest& g, DisplaySettings* output);  // sub_82573468
void VideoOutputUnlockDevice(guest::Guest& g, DisplaySettings* output, guest::u32_be* device);
void VideoOutputUnbindAll(guest::Guest& g, DisplaySettings* output);  // sub_82573598
void VideoOutputRelease(guest::Guest& g, DisplaySettings* output);    // sub_82573738
void VideoOutputPresent(guest::Guest& g, DisplaySettings* output);    // sub_825737E8
void VideoOutputResetState(guest::Guest& g, DisplaySettings* output);  // sub_825734F8
// VideoOutput::FrontBuffer (sub_82573040: the front buffer presented next) and
// FlipFrontBuffer (sub_82573058).
uint32_t VideoOutputFrontBuffer(const DisplaySettings* output);
void VideoOutputFlipFrontBuffer(DisplaySettings* output);
// VideoOutput::ResolveFrontBuffer (sub_82573538; wrapped by
// src/renderer/replay_hooks.cpp).
void VideoOutputResolveFrontBuffer(guest::Guest& g, DisplaySettings* output);

}  // namespace game
