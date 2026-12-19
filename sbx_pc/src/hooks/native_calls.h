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

// Renderer::DrawFrame (sub_82091FB0), Renderer::WaitForFrame (sub_82092E60;
// --native_framework)
void NativeFramework_DrawFrame(PPCContext& ctx, uint8_t* base);
void NativeFramework_WaitForFrame(PPCContext& ctx, uint8_t* base);

// Scene::Update (sub_82098DF0), Scene::Draw (sub_82098E68; --native_framework)
void NativeFramework_SceneUpdate(PPCContext& ctx, uint8_t* base);
void NativeFramework_SceneDraw(PPCContext& ctx, uint8_t* base);

// Swatch::SetColor (sub_8217F160; --native_car_screens)
void NativeCarScreens_SetSwatchColor(PPCContext& ctx, uint8_t* base);

// WheelShop::MaxInchUp (sub_821ED5D8; --native_tuning_pages)
void NativeTuningPages_MaxInchUp(PPCContext& ctx, uint8_t* base);

// Wheels::BlockDefault (sub_820D3620), PickSetA (sub_820D8860), PickSetB
// (sub_820D8900; --native_car_models)
void NativeCarModels_BlockDefault(PPCContext& ctx, uint8_t* base);
void NativeCarModels_PickSetA(PPCContext& ctx, uint8_t* base);
void NativeCarModels_PickSetB(PPCContext& ctx, uint8_t* base);

// LightPoints::AdvanceBlinks (BlinkTimers::Advance, sub_820DC5C8;
// --native_part_draws)
void NativePartDraws_AdvanceBlinks(PPCContext& ctx, uint8_t* base);

// InteriorDials::DrawNeedles (Dash::PoseTachometer, sub_820E3EB0),
// InteriorMeters::DrawNeedles (Dash::PoseDials, sub_820E4178;
// --native_part_draws)
void NativePartDraws_DialNeedles(PPCContext& ctx, uint8_t* base);
void NativePartDraws_MeterNeedles(PPCContext& ctx, uint8_t* base);

// WheelPoints::SetUp (sub_820E8250; --native_second_set)
void NativeSecondSet_WheelPointsSetUp(PPCContext& ctx, uint8_t* base);

// SceneWheels::Draw (sub_820ECA60; --native_part_draws)
void NativePartDraws_SceneWheelsDraw(PPCContext& ctx, uint8_t* base);

// SceneModel::DrawUpdate (Car::DrawUpdate, sub_820DA930; --native_part_draws)
void NativePartDraws_DrawUpdate(PPCContext& ctx, uint8_t* base);

// Font::LoadSheet (sub_82109280; --native_strings_and_font)
void NativeStringsAndFont_LoadSheet(PPCContext& ctx, uint8_t* base);

// Bgm::Load (sub_82106540; --native_game_modes)
void NativeGameModes_BgmLoad(PPCContext& ctx, uint8_t* base);

// Minimap::Draw (sub_820F5610; --native_race_hud)
void NativeRaceHud_MinimapDraw(PPCContext& ctx, uint8_t* base);

// RivalLogo::Draw (sub_8220F7B0; --native_race_hud)
void NativeRaceHud_RivalLogoDraw(PPCContext& ctx, uint8_t* base);

// RaceHud::UpdateCountdown (sub_82210730; --native_race_hud)
void NativeRaceHud_UpdateCountdown(PPCContext& ctx, uint8_t* base);

// RaceOverlays::Run and Record (sub_8215BE00, sub_8215BE80; --native_race_overlays)
void NativeRaceOverlays_Run(PPCContext& ctx, uint8_t* base);
void NativeRaceOverlays_Record(PPCContext& ctx, uint8_t* base);

// TextureAnimations::Advance (sub_820F1038; --native_course_scenery)
void NativeCourseScenery_AdvanceTextureAnimations(PPCContext& ctx, uint8_t* base);

// SaveData::NewGame (sub_82113FB0) and NewGameKeepCars (sub_82114278;
// --native_save_data)
void NativeSaveData_NewGame(PPCContext& ctx, uint8_t* base);
void NativeSaveData_NewGameKeepCars(PPCContext& ctx, uint8_t* base);

// Splash::Run (sub_8221EC18), TitleScreen::Update (sub_8221FC48;
// --native_front_end)
void NativeFrontEnd_SplashRun(PPCContext& ctx, uint8_t* base);
void NativeFrontEnd_TitleScreenUpdate(PPCContext& ctx, uint8_t* base);

// SaveGame::Write (sub_8228CEE8; --native_save_interface)
void NativeSaveInterface_Write(PPCContext& ctx, uint8_t* base);

// The save layer's per-player calls (--native_save_interface): SaveGame::Finish
// (sub_8228CD98), DeviceState (sub_8228CDD0), Status (sub_8228CE08), Pump
// (sub_8228CE40), Read (sub_8228CFA8). r3 the player; r3 back the result.
void NativeSaveInterface_Finish(PPCContext& ctx, uint8_t* base);
void NativeSaveInterface_DeviceState(PPCContext& ctx, uint8_t* base);
void NativeSaveInterface_Status(PPCContext& ctx, uint8_t* base);
void NativeSaveInterface_Pump(PPCContext& ctx, uint8_t* base);
void NativeSaveInterface_Read(PPCContext& ctx, uint8_t* base);

// CarScene::Update (sub_820C93A8; --native_scene)
void NativeScene_CarSceneUpdate(PPCContext& ctx, uint8_t* base);
// CarScene::DrawObjects (sub_820C5BA0; --native_scene)
void NativeScene_DrawObjects(PPCContext& ctx, uint8_t* base);

// UiMovie::Update (sub_8211D4B8), UiMovie::ApplyTrack (sub_82585C40; --native_ui_movies)
void NativeUiMovies_Update(PPCContext& ctx, uint8_t* base);
void NativeUiMovies_ApplyTrack(PPCContext& ctx, uint8_t* base);

// AudioManager::PlayCue (sub_821196D0; --native_sound_cues)
void NativeSoundCues_PlayCue(PPCContext& ctx, uint8_t* base);

// TickerText::Offset (sub_8211B9D0) and Step (sub_8211BB10; --native_ui_movies)
void NativeUiMovies_TickerOffset(PPCContext& ctx, uint8_t* base);
void NativeUiMovies_TickerStep(PPCContext& ctx, uint8_t* base);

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

// PostEffects::Record (sub_82132438) and Get (sub_821325C0; --native_post_effects)
void NativePostEffects_Record(PPCContext& ctx, uint8_t* base);
void NativePostEffects_Get(PPCContext& ctx, uint8_t* base);
// MotionBlur::Record (sub_82134EC8) and Glow::Record (sub_821364B0; --native_post_effects)
void NativePostEffects_RecordMotionBlur(PPCContext& ctx, uint8_t* base);
void NativePostEffects_RecordGlow(PPCContext& ctx, uint8_t* base);

// StandScene::Create (GarageStage::SetUpCarScene, sub_8217E9F0;
// --native_type67_modes)
void NativeType67Modes_CreateStandScene(PPCContext& ctx, uint8_t* base);

// Race::SetUpCarScene (sub_8215A250) and Race::DrawStep (sub_82159540;
// --native_race_scene)
void NativeRaceScene_SetUpCarScene(PPCContext& ctx, uint8_t* base);
void NativeRaceScene_DrawStep(PPCContext& ctx, uint8_t* base);

// ScreenObject::Record (sub_8212F5D8; --native_screen_objects)
void NativeScreenObjects_Record(PPCContext& ctx, uint8_t* base);

// CreateFile (sub_82292F48), XEnumerate (sub_82293778; --native_files)
void NativeFiles_CreateFile(PPCContext& ctx, uint8_t* base);
void NativeFiles_Enumerate(PPCContext& ctx, uint8_t* base);

// The single commands' 15 (sub_82575148; --native_render_queue): the
// drawer's draw of its vertices.
void NativeRenderQueue_DrawerDrawVertices(PPCContext& ctx, uint8_t* base);

// VideoOutput::ResolveFrontBuffer (sub_82573538; --native_platform_objects)
void NativePlatformObjects_ResolveFrontBuffer(PPCContext& ctx, uint8_t* base);

// PowerGraph::Draw (sub_8217A620; --native_race_screens)
void NativeRaceScreens_PowerGraphDraw(PPCContext& ctx, uint8_t* base);

// XPR::Create (sub_8257C880; --native_models)
void NativeModels_XprCreate(PPCContext& ctx, uint8_t* base);

// The replayed render commands (the table at 0x8264EB40; --native_device),
// called from renderer/replay_hooks.cpp's wrappers. r3 the items, r4 their
// count, r5 the second argument; r3 back the slots used.
void NativeDevice_SetRenderStates(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetSamplerStates(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetBlendControls(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetTextures(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetDrawerVertices(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetDrawerIndices(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetShaderConstants(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetVertexShaders(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetPixelShaders(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetVertexDeclarations(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetStreamSources(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetIndexBuffers(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetUpDrawer(PPCContext& ctx, uint8_t* base);
void NativeDevice_DrawerDraw(PPCContext& ctx, uint8_t* base);
void NativeDevice_DrawerDrawIndexed(PPCContext& ctx, uint8_t* base);
void NativeDevice_DrawVertices(PPCContext& ctx, uint8_t* base);
void NativeDevice_DrawIndexedVertices(PPCContext& ctx, uint8_t* base);
void NativeDevice_DrawPrimitivesUp(PPCContext& ctx, uint8_t* base);
void NativeDevice_ReleaseResources(PPCContext& ctx, uint8_t* base);
void NativeDevice_Skip(PPCContext& ctx, uint8_t* base);
void NativeDevice_ReleaseObjects(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetRenderTargets(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetDepthStencils(PPCContext& ctx, uint8_t* base);
void NativeDevice_Resolve(PPCContext& ctx, uint8_t* base);
void NativeDevice_Clear(PPCContext& ctx, uint8_t* base);
void NativeDevice_DrawIndexedPrimitivesUp(PPCContext& ctx, uint8_t* base);
void NativeDevice_RunCallbacks(PPCContext& ctx, uint8_t* base);
void NativeDevice_RestoreTargets(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetViewports(PPCContext& ctx, uint8_t* base);
void NativeDevice_SetScissorRects(PPCContext& ctx, uint8_t* base);
void NativeDevice_BeginTiling(PPCContext& ctx, uint8_t* base);
void NativeDevice_EndTiling(PPCContext& ctx, uint8_t* base);
void NativeDevice_SaveTargets(PPCContext& ctx, uint8_t* base);
void NativeDevice_RestoreSaved(PPCContext& ctx, uint8_t* base);

// The graphics library's draws and PatchVertexShader (--native_device, the
// library's with --device_compare; renderer/draw_hooks.cpp), called from
// renderer/replay_hooks.cpp's wrappers: DrawVertices (sub_825A3B00),
// DrawIndexedVertices (sub_825A3ED0), BeginVertices (sub_825A31A0),
// BeginIndexedVertices (sub_825A35F0), EndVertices (sub_825A3AE0),
// PatchVertexShader (sub_822AB028).
void NativeDeviceDraws_DrawVertices(PPCContext& ctx, uint8_t* base);
void NativeDeviceDraws_DrawIndexedVertices(PPCContext& ctx, uint8_t* base);
void NativeDeviceDraws_BeginVertices(PPCContext& ctx, uint8_t* base);
void NativeDeviceDraws_BeginIndexedVertices(PPCContext& ctx, uint8_t* base);
void NativeDeviceDraws_EndVertices(PPCContext& ctx, uint8_t* base);
void NativeDeviceDraws_PatchVertexShader(PPCContext& ctx, uint8_t* base);

// The graphics library's Resolve (sub_822AC858; --native_device, the
// library's with --device_compare; renderer/resolve_hooks.cpp), called from
// renderer/replay_hooks.cpp's wrapper.
void NativeDeviceResolves_Resolve(PPCContext& ctx, uint8_t* base);

// The GPU link's wrapped entry points (renderer/link_hooks.cpp; the wrappers
// in renderer/gpu_link.cpp and renderer/draw_packets.cpp): the wait's poll
// (sub_8229B2A0), the ring wait (sub_8229B600), the segment's end
// (sub_8229C8D8), the tiling kick (sub_822B1888), the tiling worker's
// interrupt callback (sub_822B1748) and job (sub_822B1450; --native_device)
void NativeDeviceLink_PollWait(PPCContext& ctx, uint8_t* base);
void NativeDeviceLink_RingWait(PPCContext& ctx, uint8_t* base);
void NativeDeviceLink_EndSegment(PPCContext& ctx, uint8_t* base);
void NativeDeviceLink_KickTiling(PPCContext& ctx, uint8_t* base);
void NativeDeviceLink_WakeTilingWorker(PPCContext& ctx, uint8_t* base);
void NativeDeviceLink_RunTilingJob(PPCContext& ctx, uint8_t* base);

// NetState::Set (sub_82149B80; --native_network)
void NativeNetwork_SetState(PPCContext& ctx, uint8_t* base);

// CarSound::Update (sub_8210FFA0; --native_car_sounds)
void NativeCarSounds_Update(PPCContext& ctx, uint8_t* base);

// ParkingArea::SetUpScene (sub_82225548; --native_location_screen)
void NativeLocationScreen_SetUpScene(PPCContext& ctx, uint8_t* base);

// Sprite::Record (sub_82127C08), SpriteList::Record (sub_821281B0;
// --native_race_hud)
void NativeSprites_SpriteRecord(PPCContext& ctx, uint8_t* base);
void NativeSprites_ListRecord(PPCContext& ctx, uint8_t* base);

// Marker::Record (sub_8212BDA0; --native_race_overlays)
void NativeRaceOverlays_MarkerRecord(PPCContext& ctx, uint8_t* base);

// GarageStage::Step (sub_8217DD48; --native_stand_models)
void NativeStandModels_GarageStageStep(PPCContext& ctx, uint8_t* base);

// memcpy (sub_8258CB90), from its wrapper in renderer/buffers.cpp
// (--native_library_leftovers)
void NativeLibrary_Memcpy(PPCContext& ctx, uint8_t* base);

}  // namespace hooks
