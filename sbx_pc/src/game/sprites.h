// The sprites' and billboards' helpers (sprites.cpp) that other code calls.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"

namespace game {

// Sprite::Reset (sub_8211ED20) and SpriteList::Reset (sub_82129320).
void SpriteReset(uint32_t sprite);
void SpriteListReset(uint32_t list);

// Sprite::Draw (sub_82128CF8) and SpriteList::Draw (sub_82128D10): recorded
// on the camera pass's layer unless hidden. Return the recorder's r3 (the
// sprite or list when hidden).
uint32_t SpriteDraw(guest::Guest& g, uint32_t sprite, uint32_t pass, uint32_t layer);
uint32_t SpriteListDraw(guest::Guest& g, uint32_t list, uint32_t pass, uint32_t layer);

// LightGroups::Draw (sub_82146F00): set the billboard set, groups the light
// groups, textures an XPR (or 0), animations an animation set (or 0).
uint32_t LightGroupsDraw(guest::Guest& g, uint32_t set, uint32_t groups, uint32_t textures,
                         uint32_t animations);

bool VectorEqual(const Vector* a, const Vector* b);                           // sub_82123488
float VectorAngleBetween(guest::Guest& g, const Vector& a, const Vector& b);  // sub_821260E0, degrees
int32_t TrailTurnSide(guest::Guest& g, const Vector& a, const Vector& b);     // sub_821293A0
uint32_t OverlayLayerFor(uint32_t kind);                                      // sub_82126038

struct CameraPass;  // race_camera.h

// Sprite::Record (sub_82127C08) and SpriteList::Record (sub_821281B0), wrapped
// by subtick: the sprite or list at its address on the camera pass, handed to
// the queue at `layer`. Return r3 as the queue's submit leaves it.
uint32_t RecordSprite(guest::Guest& g, uint32_t sprite, const CameraPass* pass, uint32_t layer);
uint32_t RecordSpriteList(guest::Guest& g, uint32_t list, const CameraPass* pass, uint32_t layer);

}  // namespace game
