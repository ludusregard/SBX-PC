// Interpolates the cars' world matrices and the camera passes between the
// game's 30 Hz ticks (--subtick).

#pragma once

#include <cstdint>
#include <vector>

#include "game/guest_types.h"
#include "guest.h"
#include "renderer/debug_camera.h"
#include "subtick/tick_tags.h"

namespace game {
struct CameraPass;
}  // namespace game

namespace subtick {

// CameraPass::Update (sub_820A3B98) with the subtick's camera steps around
// the native update.
void CameraPassUpdate(guest::Guest& g, game::CameraPass* pass);
// Recorder::RecordObject (sub_8257ACD0): `object`
// the model, the matrices guest addresses; the record's address. Logged by
// the caller's lr with --log_record_matrix.
uint32_t RecordObject(guest::Guest& g, uint32_t object, uint32_t view_projection, uint32_t world);

// A car's world matrix (car+16) and wheel matrices (car+80) as they were
// before they were blended, to put back. Each part is put back only if it
// still holds the blend.
struct CarTransformRestore {
  static constexpr int kWheelFloats = 128;  // 4 mounts, then 4 spins
  uint32_t address = 0;  // the world matrix's; 0 if nothing was written
  bool body = false;
  bool wheels = false;
  float saved[16] = {};
  float written[16] = {};
  float wheels_saved[kWheelFloats] = {};
  float wheels_written[kWheelFloats] = {};
};

// Logic pass, from Car::DrawUpdate (car = r3 + 4288): records this tick's
// pose (and wheels, --subtick_wheels), once per car per tick.
void CarTransforms_Record(uint8_t* base, uint32_t car);

// Before Race::DrawStep, every pass in a race: blends each recorded car
// between its last two poses and returns what it replaced.
std::vector<CarTransformRestore> CarTransforms_BlendAll(uint8_t* base);

// After Race::DrawStep, unless the game has written the matrix since.
void CarTransforms_RestoreAll(uint8_t* base, const std::vector<CarTransformRestore>& restores);

// Around Car::DrawUpdate: on a logic pass the game sets the matrices during
// the draw, so the blend is written here. address is 0 if nothing was written.
CarTransformRestore CarTransforms_DrawBegin(uint8_t* base, uint32_t car);
void CarTransforms_DrawEnd(uint8_t* base, const CarTransformRestore& restore);

// Before Race::DrawStep on a render-only pass in a race: reruns
// CameraPass::Update on the passes the last Update message updated, so this
// frame's view-projections are built from the blend.
void CarTransforms_RebuildCamera(guest::Guest& g);

// Camera updates in between belong to the draw step, not the Update message.
void CarTransforms_DrawStepBegin();
void CarTransforms_DrawStepEnd();

// Main thread, start of each pass before any game logic: puts the tick's
// camera back into every pass still holding the last frame's blend.
void CarTransforms_EndFrame(uint8_t* base);

// True if the camera pass was built from this frame's blend on this main loop
// pass and no other view has rebuilt it since. The race overlays keep such a
// pass as it is when they record.
bool CarTransforms_HoldsFrameCamera(uint8_t* base, uint32_t address);

// Around a garage stage step in the menus: its camera passes are blended.
void CarTransforms_MenuStageBegin();
void CarTransforms_MenuStageEnd();

// Around a menu 3D scene's drawing: notes the camera passes it updates, for
// the renderer's own passes (--ao).
void CarTransforms_MenuSceneBegin();
void CarTransforms_MenuSceneEnd();
// Pass 0 if a menu scene updated it on this loop pass, else the first, else 0.
uint32_t CarTransforms_MenuSceneCamera();

// The game switched the camera: no pass blends its next pose from the one
// before. `reason` must be a string literal (--log_camera_cuts).
void CarTransforms_GameCameraCut(const char* reason);

// The main camera's cuts, for effects that keep earlier frames: a serial that
// changes on each cut, and whether this tick had one. Only with --subtick.
uint64_t CarTransforms_CameraCutSerial();
bool CarTransforms_CameraCutThisTick();

// For the CameraPass::Update wrapper.
bool CarTransforms_CameraEnabled();
void CarTransforms_CameraBegin(uint8_t* base, uint32_t address);
// --camera_fov: scales the main camera's projection after its update (any mode).
void CarTransforms_CameraFov(uint8_t* base, uint32_t address);

// The debug camera (renderer/debug_camera.h) on the frame's camera pass
// (`address`: the race's pass 0, else the menus' scene camera). Start reads
// its pose (false without one) and keeps the pass's values; Stop puts them
// back. BeforeUpdate writes the debug pose ahead of CameraPass::Update.
bool CarTransforms_DebugCameraStart(uint8_t* base, uint32_t address,
                                    renderer::debug_camera::Pose& pose);
void CarTransforms_DebugCameraStop(uint8_t* base);
void CarTransforms_DebugCameraBeforeUpdate(uint8_t* base, uint32_t address);
// After it: where the update took its own eye, the view set from the pose.
void CarTransforms_DebugCameraAfterUpdate(uint8_t* base, uint32_t address);
// A cut for the renderer's history (CarTransforms_CameraCutSerial).
void CarTransforms_ViewCut();

// Tick replay (subtick/tick_tags.h). The frame's progress through the tick.
float CarTransforms_Progress();
// The cars recorded this tick with their two poses.
void CarTransforms_TickCars(std::vector<TickCar>& out);
// The camera pass at the blend's two ends: rebuilt from each end's values and
// put back (the same camera at both ends when it isn't blended). Main thread.
bool CarTransforms_CameraEnds(PPCContext& ctx, uint8_t* base, uint32_t address, TickCamera& out);

}  // namespace subtick
