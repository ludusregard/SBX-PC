// Part model materials: alphas, paints, the paint
// palette, textures and culling.

#pragma once

#include "game/guest_types.h"
#include "game/model.h"

namespace game {

// A model block's four paint vectors (PaintVectors; game/table_refs.h), the
// columns the car materials' paint passes read.
struct PaintVectors {
  Vector columns[4];
};
GUEST_SIZE(PaintVectors, 64);

// PartModel::SetAlpha (sub_820D1848): every material of the shape (both
// groups) gets the alpha; nothing for no model.
void PartModelSetAlpha(PartModel* model, uint32_t shape, float alpha);
// PartModel::SetPair1002Alpha (sub_820D1780): only the materials of the
// texture and vinyl pair.
void PartModelSetPair1002Alpha(PartModel* model, uint32_t shape, float alpha);
// TableVector (sub_820D3218): the paint table's vector at a row and column.
void PaintTableVector(Vector* out, uint32_t row, uint32_t column);
// PartModel::SetTexture (sub_820D1420): the shape's materials (every shape's
// for -1) take the texture by number. Returns what the original leaves in r3.
uint32_t PartModelSetTexture(PartModel* model, uint32_t texture, int32_t shape);

// A color as hue (0 to 359 degrees), saturation and value (0 to 255).
struct HsvColor {
  guest::i16_be hue;
  uint8_t saturation;
  uint8_t value;
};
GUEST_SIZE(HsvColor, 4);
// Color::HsvToRgb8 (sub_820C95A8): to red, green and blue bytes, in integers.
void HsvToRgb8(uint8_t* rgb, const HsvColor* hsv);
// Color::HsvToRgb (sub_821E6F28, tuning_menu_pages.cpp): hue, saturation,
// value (and a word) to RGBA.
void HsvToRgb(guest::f32_be* rgb, const guest::f32_be* hsv);

// What PartModel::SetMaterials changes in each chosen material: six flags,
// then the values they select (vectors at the material's +0, +32 and +16,
// floats at +80, +84 and +88).
struct MaterialChange {
  guest::u32_be flags[6];
  uint8_t unknown_24[8];  // Not passed.
  Vector vectors[3];
  guest::f32_be floats[3];
  uint8_t unknown_92[4];
};
GUEST_SIZE(MaterialChange, 96);

// The caller's frame as PartModel::SetMaterials reads it: the change's
// +64 to +95 at +96 (the third vector's second half and the floats copied
// for each material), then the choice: `guard` -1, materials of `category`
// (the material's +408, -1 any), or else of `shared_pair` (+392, -1 any).
struct MaterialsArgs {
  uint8_t unknown_0[64];
  uint8_t spilled[32];     // The callee stores the change's +32 to +63 here (r7 to r10).
  uint8_t stack_tail[32];  // The change's +64 to +95.
  uint8_t unknown_128[4];
  guest::i32_be guard;
  uint8_t unknown_136[4];
  guest::i32_be category;
  uint8_t unknown_144[4];
  guest::i32_be shared_pair;
};
GUEST_OFFSET(MaterialsArgs, stack_tail, 96);
GUEST_OFFSET(MaterialsArgs, guard, 132);
GUEST_OFFSET(MaterialsArgs, category, 140);
GUEST_OFFSET(MaterialsArgs, shared_pair, 148);

// PartModel::FlipCulling (sub_820D1598): every material's cull mode 2 and 6
// swapped (a mirrored part draws its other faces).
void PartModelFlipCulling(PartModel* part);
// PartModel::ApplyPalette (sub_820D2AF0): the materials of the paint
// palette's categories (1 to 10) and shared pairs (1000 to 1004) take its
// colors.
void PartModelApplyPalette(guest::Guest& g, PartModel* part);
// PartModel::SetPaint (sub_820D0AF0) and SetPaintBody (sub_820D0FC0, `body`):
// the paint's three HSV colors (`words`, two floats each, h, s, v, pad) to
// RGB; the paint materials (category 1, pair 1000 (or 1001), and category 2
// (or pair 1004) for the second) take white at +0 and the color at +64 (the
// body the other way round), and the third color at +32.
// SetPaint also whitens every material's +64 first. The words are spilled
// into the caller's frame (+32) as the original does.
void PartModelSetPaint(guest::Guest& g, PartModel* part, const uint64_t words[6], bool body);
// PartModel::SetMaterials (sub_820D2F60): every material of every shape the
// choice in `args` picks takes the change's selected values. The change's
// first 64 bytes come by value (`words`, r4 to r10 as the caller loads
// them: the flags, then the first two vectors); the rest from `args`.
void PartModelSetMaterials(guest::Guest& g, PartModel* part, const uint64_t words[7],
                           MaterialsArgs* args);
// The change as the callers lay it out (`change` in the caller's frame,
// `args` its frame): the stack tail copied by memcpy, then SetMaterials.
void PartModelSetMaterialsFrom(guest::Guest& g, PartModel* part, const MaterialChange* change,
                               MaterialsArgs* args);

}  // namespace game
