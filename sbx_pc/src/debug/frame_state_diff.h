// Finds game state that advances on render-only passes (--find_per_frame_state),
// which would run too fast with --subtick. Guest memory is compared around a
// sampled render-only pass; words that step like a timer are logged and, once
// seen in two samples, checked around every tick handler and delivered message
// to name the code that advances them. One sample every
// --find_per_frame_state_interval_ms (0: every pass; slow).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {
struct CameraPass;
struct SceneryManager;
}  // namespace game

namespace guest {
struct Guest;
}

namespace debug {

// Draw step parts wrapped to name which one advances watched state (the
// native code itself is the hooks' Native* functions): CameraPass::Disable
// (sub_820A0B40), CameraPasses::RecordEnds (sub_8209F9F8), Scenery::Draw
// (sub_820F5F48).
void CameraPassDisable(guest::Guest& g, game::CameraPass* pass);
void CameraPassesRecordEnds(guest::Guest& g);
void SceneryDraw(guest::Guest& g, game::SceneryManager* manager);

// Main thread, as a main loop pass starts (after the frame wait).
void FrameStateDiff_OnPassStart(uint8_t* base, bool render_only, bool in_race);

// Main thread, around a tick handler or delivered message on render-only passes.
void FrameStateDiff_Before(uint8_t* base);
void FrameStateDiff_After(uint8_t* base, const char* kind, uint32_t id);

// Race::DrawStep's parts other code calls, wrapped as the rest: ScreenObject::
// Record (sub_8212F5D8) and PostEffects::Get (sub_821325C0: effect `number`,
// 0 for none).
void RecordScreenObject(guest::Guest& g, uint32_t object);
uint32_t GetPostEffect(guest::Guest& g, uint32_t number);

// The draw step's parts native code calls by name, compared around with the
// setting on: CarScene::DrawObjects (sub_820C5BA0; returns what the original
// leaves in r3) and PostEffects::Record (sub_82132438).
uint32_t FrameStateDiff_DrawCarScene(guest::Guest& g, uint32_t scene, uint32_t view);
void FrameStateDiff_RecordPostEffects(guest::Guest& g);
// CameraPasses::EnableForView and ::RecordBegins, CarScene::Update.
void FrameStateDiff_EnableCameraPassesForView(guest::Guest& g);
void FrameStateDiff_RecordCameraPassBegins(guest::Guest& g);
void FrameStateDiff_UpdateCarScene(guest::Guest& g);

}  // namespace debug
