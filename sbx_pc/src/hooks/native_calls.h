// Native code called from other overrides: where an address already has an
// override, the wrapper calls one of these, which runs our C++ with its flag on,
// else the recompiled function.

#pragma once

#include "guest.h"

#include <cstdint>

namespace hooks {

// StateTable::Handle (sub_82106410; --native_game_modes)
void NativeGameModes_Handle(PPCContext& ctx, uint8_t* base);

// GameMessages::Dispatch (sub_82106478), Modes::Tick (sub_82107A38),
// Boot::WaitForMovie (sub_82107D80; --native_game_modes, --native_boot_mode)
void NativeGameModes_Dispatch(PPCContext& ctx, uint8_t* base);
void NativeGameModes_Tick(PPCContext& ctx, uint8_t* base);
void NativeBootMode_WaitForMovie(PPCContext& ctx, uint8_t* base);

// TickHandler::Invoke (sub_8209A1C0; --native_framework)
void NativeFramework_TickHandlerInvoke(PPCContext& ctx, uint8_t* base);

// RivalLogo::Draw (sub_8220F7B0; --native_race_hud)
void NativeRaceHud_RivalLogoDraw(PPCContext& ctx, uint8_t* base);

// TextureAnimations::Advance (sub_820F1038; --native_course_scenery)
void NativeCourseScenery_AdvanceTextureAnimations(PPCContext& ctx, uint8_t* base);

// SaveData::NewGame (sub_82113FB0; --native_save_data)
void NativeSaveData_NewGame(PPCContext& ctx, uint8_t* base);

// SaveGame::Write (sub_8228CEE8; --native_save_interface)
void NativeSaveInterface_Write(PPCContext& ctx, uint8_t* base);

// CarScene::Update (sub_820C93A8; --native_scene)
void NativeScene_CarSceneUpdate(PPCContext& ctx, uint8_t* base);

// UiMovie::Update (sub_8211D4B8), UiMovie::ApplyTrack (sub_82585C40; --native_ui_movies)
void NativeUiMovies_Update(PPCContext& ctx, uint8_t* base);
void NativeUiMovies_ApplyTrack(PPCContext& ctx, uint8_t* base);

// RaceCamera::Update (sub_821573E0; --native_race_camera)
void NativeRaceCamera_Update(PPCContext& ctx, uint8_t* base);

// CourseView::Draw (sub_82225DE0; --native_camera_modes)
void NativeCameraModes_CourseViewDraw(PPCContext& ctx, uint8_t* base);

// Scenery::Draw (--native_course_scenery)
void NativeCourseScenery_Draw(PPCContext& ctx, uint8_t* base);

// Recorder::RecordObject (--native_scenery_lists)
void NativeSceneryLists_RecordObject(PPCContext& ctx, uint8_t* base);

// Model::Animate (--native_model_animation)
void NativeModelAnimation_Animate(PPCContext& ctx, uint8_t* base);

// Archive::Init (--native_archive)
void NativeArchive_Init(PPCContext& ctx, uint8_t* base);

// Input::Update (sub_82099700; --native_input), ActionMappers::Update
// (sub_8210B140), ActionMapper::Update (sub_8210C4A8; --native_action_mappers),
// PlayerControl::ReadPad (sub_8215DBF8; --native_racer_controllers)
void NativeInput_Update(PPCContext& ctx, uint8_t* base);
void NativeActionMappers_Update(PPCContext& ctx, uint8_t* base);
void NativeActionMappers_MapperUpdate(PPCContext& ctx, uint8_t* base);
void NativeRacerControllers_ReadPad(PPCContext& ctx, uint8_t* base);

// --native_cameras: CameraPasses::RecordBegins (sub_8209F998), RecordEnds
// (sub_8209F9F8), CameraPass::Disable (sub_820A0B40),
// CameraPasses::EnableForView (sub_820AA160), CameraPass::Update (sub_820A3B98)
void NativeCameras_RecordBegins(PPCContext& ctx, uint8_t* base);
void NativeCameras_RecordEnds(PPCContext& ctx, uint8_t* base);
void NativeCameras_Disable(PPCContext& ctx, uint8_t* base);
void NativeCameras_EnableForView(PPCContext& ctx, uint8_t* base);
void NativeCameras_PassUpdate(PPCContext& ctx, uint8_t* base);

}  // namespace hooks
