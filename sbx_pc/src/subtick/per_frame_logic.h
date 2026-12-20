// Game logic the game runs from Draw (or during Update along with drawing),
// kept to once a tick with --subtick.

#pragma once

#include "guest.h"
#include "game/guest_types.h"

namespace subtick {

// Main thread, before Race::DrawStep on every pass in a race, after pass 0
// is built for the frame.
void PerFrameLogic_RecordRaceOverlays(guest::Guest& g);

// Main thread, on a render-only pass in the menus: redraws the last logic
// pass's UI movie updates from the state each had then.
void PerFrameLogic_RedrawMenuUiMovies(guest::Guest& g);

// The wrapped game functions, by name (the adapters of their addresses call
// these): each sets the registers its native reads, as a call would.
// Car::DrawUpdate: `car` the car - 4288. (sub_820DA930)
void PerFrameLogic_CarDrawUpdate(guest::Guest& g, uint32_t car);
// LightPoints::AdvanceBlinks (sub_820DC5C8)
void PerFrameLogic_AdvanceBlinks(guest::Guest& g, uint32_t points);
// InteriorDials::DrawNeedles (sub_820E3EB0)
void PerFrameLogic_DrawDialNeedles(guest::Guest& g, uint32_t dials, uint32_t block, uint32_t pass);
// InteriorMeters::DrawNeedles (sub_820E4178)
void PerFrameLogic_DrawMeterNeedles(guest::Guest& g, uint32_t meters, uint32_t block,
                                    uint32_t pass);
// TextureAnimations::Advance (sub_820F1038)
void PerFrameLogic_AdvanceTextureAnimations(guest::Guest& g, uint32_t set);
// Minimap::Draw: the scenery manager and the draw pass. (sub_820F5610)
void PerFrameLogic_DrawMinimap(guest::Guest& g, uint32_t manager, uint32_t pass);
// AudioManager::PlayCue: returns what the original leaves in r3. (sub_821196D0)
uint32_t PerFrameLogic_PlayCue(guest::Guest& g, uint32_t manager, uint32_t slot, uint32_t cue,
                               uint32_t position, uint32_t volume, uint32_t is_3d);
// TickerText::Offset: the x. (sub_8211B9D0)
double PerFrameLogic_TickerOffset(guest::Guest& g, uint32_t movie, uint32_t draw);
// TickerText::Step (sub_8211BB10)
void PerFrameLogic_TickerStep(guest::Guest& g, uint32_t movie, uint32_t text_id);
// UiMovie::Update: `draw_only` 0 advances a frame and draws, 1 only draws. Returns what the
// original leaves in r3. (sub_8211D4B8)
uint32_t PerFrameLogic_UpdateUiMovie(guest::Guest& g, uint32_t movie, uint32_t draw_only);
// Sprite::Record. Returns what the original leaves in r3.
// (sub_82127C08)
uint32_t PerFrameLogic_RecordSprite(guest::Guest& g, uint32_t sprite, uint32_t camera_pass,
                                    uint32_t layer);
// SpriteList::Record. Returns what the original leaves in r3. (sub_821281B0)
uint32_t PerFrameLogic_RecordSpriteList(guest::Guest& g, uint32_t list, uint32_t camera_pass,
                                        uint32_t layer);
// RaceCamera::Update (sub_821573E0)
void PerFrameLogic_UpdateRaceCamera(guest::Guest& g, uint32_t camera, uint32_t argument);
// RaceOverlays::Run (sub_8215BE00)
void PerFrameLogic_RunRaceOverlays(guest::Guest& g, uint32_t list);
// RaceOverlays::Record (sub_8215BE80)
void PerFrameLogic_RecordRaceOverlays(guest::Guest& g, uint32_t list);
// PowerGraph::Draw: x the graph's left, y its baseline. (sub_8217A620)
void PerFrameLogic_DrawPowerGraph(guest::Guest& g, uint32_t stage, double x, double y,
                                  uint32_t car_data);
// GarageStage::Step: `turn` nonzero turns the car a step (sub_8217DD48)
void PerFrameLogic_GarageStageStep(guest::Guest& g, uint32_t holder, uint32_t option,
                                   uint32_t turn);
// RivalLogo::Draw (sub_8220F7B0)
void PerFrameLogic_DrawRivalLogo(guest::Guest& g, uint32_t logo);
// RaceHud::UpdateCountdown (sub_82210730)
void PerFrameLogic_UpdateCountdown(guest::Guest& g, uint32_t hud);
// CourseView::Draw (sub_82225DE0)
void PerFrameLogic_DrawCourseView(guest::Guest& g, uint32_t screen);
// Model::Animate (sub_8257A460)
void PerFrameLogic_AnimateModel(guest::Guest& g, uint32_t model);
// UiMovie::ApplyTrack (sub_82585C40): `t` 0 to 1 between the keys.
void PerFrameLogic_ApplyUiMovieTrack(guest::Guest& g, uint32_t node, uint32_t track, uint32_t from,
                                     uint32_t to, double t);

}  // namespace subtick
