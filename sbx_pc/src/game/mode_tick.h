// Mode tick helpers other native code calls.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

// The two screen fade layers, layer 1 drawn over layer 0. A fade in takes
// the alpha from 255 down to 0 over its passes, a fade out up to 255
// (ScreenFades::Update, every pass of Modes::Tick).
struct ScreenFades {
  static constexpr int kLayers = 2;

  struct Color {
    i32_be red, green, blue;
  };

  i32_be out_duration[kLayers];
  i32_be in_duration[kLayers];
  Color colors[kLayers];
  i32_be alpha[kLayers];
  i32_be in_count[kLayers];  // Passes left.
  i32_be out_count[kLayers];
};
GUEST_OFFSET(ScreenFades, colors, 16);
GUEST_OFFSET(ScreenFades, alpha, 40);
GUEST_OFFSET(ScreenFades, out_count, 56);
GUEST_SIZE(ScreenFades, 64);
constexpr uint32_t kScreenFades = 0x82694D8C;

// A colored rectangle handed to ColorRect::Record (sub_8217A260), built on the
// caller's stack.
struct ColorRect {
  Matrix transform;  // Identity for a whole camera pass.
  u32_be kind;       // 0 flat (ColorRect::RecordFlat), 1 an outline (ColorRect::RecordOutline).
  u32_be unknown_68;
  u32_be unknown_72;
  u32_be unknown_76;
  i32_be unknown_80;  // The left, in pixels (RecordFlat).
  i32_be unknown_84;  // The top.
  i32_be width;  // Pixels.
  i32_be height;
  u32_be color[4];  // Red, green, blue, alpha, 0 to 255 each.
};
GUEST_SIZE(ColorRect, 112);
GUEST_OFFSET(ColorRect, kind, 64);
GUEST_OFFSET(ColorRect, width, 88);
GUEST_OFFSET(ColorRect, color, 96);

// A textured rectangle handed to TexturedRect::Record (sub_8217A280): the
// same head as ColorRect, then the texture's corners.
struct TexturedRect {
  Matrix transform;
  u32_be kind;
  u32_be unknown_68;
  u32_be unknown_72;
  u32_be unknown_76;
  i32_be left;  // Pixels.
  i32_be top;
  i32_be width;
  i32_be height;
  guest::f32_be u0, v0;  // The texture's top left.
  guest::f32_be u1, v1;  // Its bottom right.
  u32_be texture;
  u32_be blended;  // Alpha blended.
};
GUEST_OFFSET(TexturedRect, left, 80);
GUEST_OFFSET(TexturedRect, u0, 96);
GUEST_OFFSET(TexturedRect, texture, 112);
GUEST_SIZE(TexturedRect, 120);

void ModesSetChecks(guest::Guest& g, int32_t type);  // sub_821069F0
void ScreenFadesFadeIn(int32_t passes, int32_t red, int32_t green, int32_t blue, uint32_t layer);
void ScreenFadesFadeOut(int32_t passes, int32_t red, int32_t green, int32_t blue, uint32_t layer);
void ActionMappersSetBlocked(int32_t blocked);  // sub_8209F450
ScreenFades& TheScreenFades();
bool FadesDone();  // Layer 0's fades have ended.
void FlipBillboardRing();
void SetPresenceForMode(guest::Guest& g, uint32_t type);
void SetSceneTargetMode(uint32_t type);
void SignInWatchOnModeChange(guest::Guest& g);
// SignInWatch::Update (sub_8209F000): `mode` the current mode or 0.
void SignInWatchUpdate(guest::Guest& g, uint32_t mode);
// ScreenFades::Update (sub_8209D250): steps and draws the fades; true while one runs.
bool ScreenFadesUpdate(guest::Guest& g);
// Players::SignedInSlot (sub_8209F750): the player's user's index among the
// signed-in users, or -1.
int32_t PlayersSignedInSlot(uint32_t player);
// lstrcmpA (sub_82293B78): guest strings.
int32_t LstrcmpA(guest::Guest& g, uint32_t first, uint32_t second);
// ColorRect::Record (sub_8217A260) and TexturedRect::Record (sub_8217A280):
// `key` the sort key.
void ColorRectRecord(guest::Guest& g, const ColorRect* rect, uint32_t key);
void TexturedRectRecord(guest::Guest& g, const TexturedRect* rect, uint32_t key);
// FlatDraw::Set (sub_82176B78): the render queue and the command list (guest
// addresses) the 2D draws use.
void FlatDrawSet(uint32_t queue, uint32_t list);

}  // namespace game
