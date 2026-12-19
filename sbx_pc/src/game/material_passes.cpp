// Part model material counts, alpha setters, paint table lookups, block-set
// tests, the shapes' textures and the HSV colors (--native_material_passes).
// The paints, the palette and culling are still recompiled.

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/material_passes.h"
#include "game/model.h"
#include "game/type12_mode.h"

#include <climits>
#include <cstring>

SBX_SETTING_BOOL(native_material_passes, true, "Overrides", "Scene", "Part model materials.");

namespace {

using game::Material;
using game::MaterialList;
using game::PartModel;
using game::Model;
using game::Vector;
using guest::AddressOf;
using guest::At;
using guest::Guest;

constexpr uint32_t kPaintVectors = 0x825F19B0;  // Vectors, 4 columns a row.
constexpr uint32_t kPaintColumns = 4;
constexpr uint32_t kPasses = 2;

bool On() { return SBX_GET(native_material_passes); }

// PartModel::MaterialCount and MaterialAt for a pass.
int32_t MaterialCount(void* model, uint32_t mesh, uint32_t pass) {
  return int32_t(game::MaterialCount(static_cast<game::Model*>(model), mesh, int32_t(pass)));
}
Material* MaterialAt(void* model, uint32_t mesh, uint32_t index, uint32_t pass) {
  return game::ModelMaterial(static_cast<game::Model*>(model), mesh, index, int32_t(pass));
}

void SetAlpha(void* model, uint32_t mesh, float alpha, bool only_1002) {
  if (model == nullptr) {
    return;
  }
  const int32_t counts[kPasses] = {MaterialCount(model, mesh, 0), MaterialCount(model, mesh, 1)};
  for (uint32_t pass = 0; pass < kPasses; pass++) {
    for (int32_t i = 0; i < counts[pass]; i++) {
      Material* material = MaterialAt(model, mesh, uint32_t(i), pass);
      if (!only_1002 || material->shared_pair == Material::kPairTextureAndVinyl) {
        material->vertex_color.w = alpha;
      }
    }
  }
}

}  // namespace

namespace game {

void PartModelSetAlpha(PartModel* model, uint32_t shape, float alpha) {
  SetAlpha(model, shape, alpha, false);
}

void PartModelSetPair1002Alpha(PartModel* model, uint32_t shape, float alpha) {
  SetAlpha(model, shape, alpha, true);
}

void PaintTableVector(Vector* out, uint32_t row, uint32_t column) {
  *out = *guest::Element<Vector>(kPaintVectors, row * kPaintColumns + column);
}

// Every material of a shape (both groups) gets the texture as its first, by
// its number and with no XPR. Returns what the original leaves in r3: its
// last material, or its last count, or the model.
uint32_t SetShapeTexture(Model* model, uint32_t texture, int32_t shape) {
  const int32_t counts[kPasses] = {int32_t(MaterialCount(model, uint32_t(shape), 0)),
                                   int32_t(MaterialCount(model, uint32_t(shape), 1))};
  uint32_t last = uint32_t(counts[1]);
  for (int32_t pass = 0; pass < int32_t(kPasses); pass++) {
    for (int32_t i = 0; i < counts[pass]; i++) {
      Material* material = ModelMaterial(model, uint32_t(shape), uint32_t(i), pass);
      material->texture_xprs[0] = 0;
      material->texture_ids[0] = texture;
      last = guest::AddressOf(material);
    }
  }
  return last;
}

uint32_t PartModelSetTexture(PartModel* part, uint32_t texture, int32_t shape) {
  if (part == nullptr) {
    return 0;
  }
  Model* model = &part->model;
  if (shape != -1) {
    return SetShapeTexture(model, texture, shape);
  }
  uint32_t last = guest::AddressOf(part);
  const int32_t shapes = int32_t(model->shape_count);
  for (int32_t i = 0; i < shapes; i++) {
    last = SetShapeTexture(model, texture, i);
  }
  return last;
}

void HsvToRgb8(uint8_t* rgb, const HsvColor* hsv) {
  const uint32_t saturation = hsv->saturation;
  const int32_t value = hsv->value;
  if (saturation == 0) {
    rgb[0] = uint8_t(value);
    rgb[1] = uint8_t(value);
    rgb[2] = uint8_t(value);
    return;
  }
  const int32_t sixths = int16_t(int16_t(hsv->hue) * 6);
  const int32_t sector = sixths / 360;
  const int32_t part = int16_t(sixths - sector * 360);
  const int32_t s = int32_t(saturation);
  const uint8_t low = uint8_t(((255 - s) * value) / 255);
  const uint8_t falling = uint8_t(((255 - (part * s) / 360) * value) / 255);
  const uint8_t rising = uint8_t(((255 - ((360 - part) * s) / 360) * value) / 255);
  const uint8_t full = uint8_t(value);
  uint8_t r, g, b;
  switch (uint32_t(sector)) {
    case 0:
      r = full, g = rising, b = low;
      break;
    case 1:
      r = falling, g = full, b = low;
      break;
    case 2:
      r = low, g = full, b = rising;
      break;
    case 3:
      r = low, g = falling, b = full;
      break;
    case 4:
      r = rising, g = low, b = full;
      break;
    default:
      r = full, g = low, b = falling;
      break;
  }
  rgb[0] = r;
  rgb[1] = g;
  rgb[2] = b;
}

}  // namespace game

// TableVector
extern "C" REX_FUNC(sub_820D3218) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D3218(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::PaintTableVector(At<Vector>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// PartModel::SetTexture: r3 the part model, r4 the texture, r5 the shape (-1
// all). r3 as the original leaves it.
extern "C" REX_FUNC(sub_820D1420) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D1420(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = game::PartModelSetTexture(At<game::PartModel>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32);
}

// Color::HsvToRgb8: r3 the three bytes, r4 the color.
extern "C" REX_FUNC(sub_820C95A8) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820C95A8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::HsvToRgb8(At<uint8_t>(ctx.r3.u32), At<game::HsvColor>(ctx.r4.u32));
}

// IsBlockSetA: 1 for 1, 26, 28, 33 and 36.
extern "C" REX_FUNC(sub_820D3248) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D3248(ctx, base);
    return;
  }
  ctx.r3.u64 = game::IsBlockSetA(ctx.r3.s32) ? 1 : 0;
}

// IsBlockSetB: 1 for 10 and 37.
extern "C" REX_FUNC(sub_820D3280) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D3280(ctx, base);
    return;
  }
  ctx.r3.u64 = game::IsBlockSetB(ctx.r3.s32) ? 1 : 0;
}

// RecordAt
extern "C" REX_FUNC(sub_820D3370) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D3370(ctx, base);
    return;
  }
  ctx.r3.u64 = game::PaintRecordAt(ctx.r3.u32);
}

namespace {

// One material takes the change's selected values (PartModel::SetMaterialFields,
// sub_820D2E98).
void SetMaterialFields(Material* material, const uint32_t flags[6], const game::MaterialChange& change) {
  if (flags[0] != 0) {
    material->vertex_color = change.vectors[0];
  }
  if (flags[1] != 0) {
    material->color_32 = change.vectors[1];
  }
  if (flags[2] != 0) {
    material->color_16 = change.vectors[2];
  }
  if (flags[3] != 0) {
    material->color_80.x = change.floats[0];
  }
  if (flags[4] != 0) {
    material->color_80.y = change.floats[1];
  }
  if (flags[5] != 0) {
    material->color_80.z = change.floats[2];
  }
}

// Bytes in guest order from 64-bit register words.
void StoreWords(void* to, const uint64_t* words, int count) {
  auto* out = static_cast<guest::be<uint64_t>*>(to);
  for (int i = 0; i < count; i++) {
    out[i] = words[i];
  }
}

}  // namespace

namespace game {

void PartModelSetMaterials(Guest& g, PartModel* part, const uint64_t words[7], MaterialsArgs* args) {
  // The original's frame: each material's copy of the stack tail sits at +88.
  guest::StackFrame frame(g.ctx, 256);
  StoreWords(args->spilled, words + 3, 4);
  if (part == nullptr || args->guard != -1) {
    return;
  }
  MaterialChange change;
  uint32_t flags[6];
  for (int i = 0; i < 3; i++) {
    flags[2 * i] = uint32_t(words[i] >> 32);
    flags[2 * i + 1] = uint32_t(words[i]);
  }
  StoreWords(change.vectors, words + 3, 4);
  std::memcpy(&change.vectors[2], args->stack_tail, 8);
  const int32_t category = args->category;
  const int32_t shared_pair = args->shared_pair;
  Model* model = &part->model;
  const int32_t shapes = int32_t(model->shape_count);
  uint8_t* tail = guest::Host(frame.Local(88));
  for (int32_t shape = 0; shape < shapes; shape++) {
    const int32_t count = int32_t(model->MeshAt(uint32_t(shape))->materials->count);
    for (int32_t i = 0; i < count; i++) {
      Material* material = guest::Element<Material>(
          AddressOf(model->MeshAt(uint32_t(shape))->materials->materials), uint32_t(i));
      bool apply = false;
      if (category >= 0 && category == material->category) {
        apply = true;
      } else if (shared_pair >= 0 && uint32_t(shared_pair) == material->shared_pair) {
        apply = true;
      } else if (category >= -1 && shared_pair == -1) {
        apply = true;
      }
      if (!apply) {
        continue;
      }
      // memcpy: the tail into this frame for the field setter.
      g.Call(sub_8258CB90, frame.Local(88), AddressOf(args->stack_tail) + 8, 24u);
      std::memcpy(reinterpret_cast<uint8_t*>(&change.vectors[2]) + 8, tail, 24);
      SetMaterialFields(material, flags, change);
    }
  }
}

void PartModelFlipCulling(PartModel* part) {
  if (part == nullptr) {
    return;
  }
  Model* model = &part->model;
  const int32_t shapes = int32_t(model->shape_count);
  for (int32_t shape = 0; shape < shapes; shape++) {
    const int32_t counts[kPasses] = {int32_t(MaterialCount(model, uint32_t(shape), 0)),
                                     int32_t(MaterialCount(model, uint32_t(shape), 1))};
    for (uint32_t pass = 0; pass < kPasses; pass++) {
      for (int32_t i = 0; i < counts[pass]; i++) {
        Material* material = MaterialAt(model, uint32_t(shape), uint32_t(i), pass);
        if (material->cull_mode == 2) {
          material->cull_mode = 6;
        } else if (material->cull_mode == 6) {
          material->cull_mode = 2;
        }
      }
    }
  }
}

// The car paint palette (PaintPalette::Init fills it): ten category
// entries (1 to 10) from +64, five shared-pair entries (1000 to 1004) from
// +704, 64 bytes each: three HSV colors and three floats.
constexpr uint32_t kPaintPalette = 0x826B4DF0;

void PartModelApplyPalette(Guest& g, PartModel* part) {
  // The original converts into its frame (+80, +96, +112); a color the
  // converter leaves (a negative hue) keeps what that word held.
  guest::StackFrame frame(g.ctx, 224);
  if (part == nullptr) {
    return;
  }
  auto convert = [&](uint32_t to, uint32_t hsv_address) {
    guest::f32_be* out = At<guest::f32_be>(frame.Local(to));
    const guest::f32_be* in = At<guest::f32_be>(hsv_address);
    float rgb[4] = {out[0], out[1], out[2], out[3]};
    const float hsv[3] = {in[0], in[1], in[2]};
    game::HsvToRgb(rgb, hsv);
    for (int i = 0; i < 4; i++) {
      out[i] = rgb[i];
    }
  };
  auto rgb = [&](uint32_t at) { return At<guest::f32_be>(frame.Local(at)); };
  // The colors into the material: the first at +0 and the second at +32
  // (w 1 each), the third (if `third`) at +16, the entry's floats at +80.
  auto apply = [&](Material* material, uint32_t entry, uint32_t third_hsv, bool third) {
    convert(80, entry);
    convert(96, entry + 16);
    convert(112, third_hsv);
    material->vertex_color.x = rgb(80)[0];
    material->vertex_color.z = rgb(80)[2];
    material->color_32.x = rgb(96)[0];
    material->vertex_color.y = rgb(80)[1];
    material->color_32.z = rgb(96)[2];
    material->color_32.y = rgb(96)[1];
    if (third) {
      material->color_16.x = rgb(112)[0];
    }
    material->vertex_color.w = 1.0f;
    material->color_32.w = 1.0f;
    if (third) {
      material->color_16.y = rgb(112)[1];
      material->color_16.z = rgb(112)[2];
      material->color_16.w = 1.0f;
    }
    const guest::f32_be* floats = guest::Element<guest::f32_be>(entry, 12);  // After the three colors.
    material->color_80.x = floats[0];
    material->color_80.y = floats[1];
    material->color_80.z = floats[2];
  };
  Model* model = &part->model;
  const int32_t shapes = int32_t(model->shape_count);
  for (int32_t shape = 0; shape < shapes; shape++) {
    const int32_t counts[kPasses] = {int32_t(MaterialCount(model, uint32_t(shape), 0)),
                                     int32_t(MaterialCount(model, uint32_t(shape), 1))};
    for (uint32_t pass = 0; pass < kPasses; pass++) {
      for (int32_t i = 0; i < counts[pass]; i++) {
        Material* material = MaterialAt(model, uint32_t(shape), uint32_t(i), pass);
        const int32_t category = material->category;
        for (int32_t k = 1; k <= 10; k++) {
          if (category == k) {
            const uint32_t entry = kPaintPalette + 64 * uint32_t(k);
            apply(material, entry, entry + 32, true);
          }
        }
        const uint32_t shared_pair = material->shared_pair;
        for (uint32_t j = 0; j < 5; j++) {
          if (1000 + j == shared_pair) {
            const uint32_t entry = kPaintPalette + 704 + 64 * j;
            // The third color is read from a category entry's second slot.
            apply(material, entry, entry - 672, pass == 1);
          }
        }
      }
    }
  }
}

void PartModelSetPaint(Guest& g, PartModel* part, const uint64_t words[6], bool body) {
  // The paint's three HSV colors (h, s, v and a pad each) as the original
  // spills them into its caller's frame.
  auto* spill = At<guest::be<uint64_t>>(g.ctx.r1.u32 + 32);
  for (int i = 0; i < 6; i++) {
    spill[i] = words[i];
  }
  guest::StackFrame frame(g.ctx, body ? 288 : 320);
  if (part == nullptr) {
    return;
  }
  const auto* hsv = reinterpret_cast<const guest::f32_be*>(spill);
  // Each color through the byte converter first (into the frame), then the
  // float one over it (a negative hue leaves the byte result).
  const uint32_t rgb_at[3] = {80, 84, 88};
  const uint32_t float_at[3] = {body ? 192u : 208u, body ? 208u : 224u, body ? 176u : 192u};
  for (int c = 0; c < 3; c++) {
    auto* color = At<game::HsvColor>(frame.Local(92 + 4 * c));
    color->hue = int16_t(base::TruncateToInt32(hsv[4 * c]));
    color->saturation = uint8_t(base::TruncateToInt32(hsv[4 * c + 1]));
    color->value = uint8_t(base::TruncateToInt32(hsv[4 * c + 2]));
  }
  for (int c = 0; c < 3; c++) {
    game::HsvToRgb8(guest::Host(frame.Local(rgb_at[c])), At<game::HsvColor>(frame.Local(92 + 4 * c)));
  }
  for (int c = 0; c < 3; c++) {
    const uint8_t* rgb = guest::Host(frame.Local(rgb_at[c]));
    Vector* out = At<Vector>(frame.Local(float_at[c]));
    *out = Vector{float(rgb[0]), float(rgb[1]), float(rgb[2]), 1.0f};
  }
  for (int c = 0; c < 3; c++) {
    guest::f32_be* out = At<guest::f32_be>(frame.Local(float_at[c]));
    float rgb[4] = {out[0], out[1], out[2], out[3]};
    const float in[3] = {hsv[4 * c], hsv[4 * c + 1], hsv[4 * c + 2]};
    game::HsvToRgb(rgb, in);
    for (int i = 0; i < 4; i++) {
      out[i] = rgb[i];
    }
  }
  const Vector& first = *At<Vector>(frame.Local(float_at[0]));
  const Vector& second = *At<Vector>(frame.Local(float_at[1]));
  const Vector& third = *At<Vector>(frame.Local(float_at[2]));
  const Vector white{1.0f, 1.0f, 1.0f, 1.0f};
  // The paint's materials: white at +0 and the paint at +64 (the body's the
  // other way round), the third color at +32.
  auto paint = [&](Material* material, const Vector& color) {
    material->vertex_color = body ? color : white;
    material->color_64 = body ? white : color;
    material->color_32 = third;
  };
  Model* model = &part->model;
  const int32_t shapes = int32_t(model->shape_count);
  for (int32_t shape = 0; shape < shapes; shape++) {
    const int32_t counts[kPasses] = {int32_t(MaterialCount(model, uint32_t(shape), 0)),
                                     int32_t(MaterialCount(model, uint32_t(shape), 1))};
    for (uint32_t pass = 0; pass < kPasses; pass++) {
      for (int32_t i = 0; i < counts[pass]; i++) {
        Material* material = MaterialAt(model, uint32_t(shape), uint32_t(i), pass);
        if (!body) {
          material->color_64 = white;
        }
        const int32_t category = material->category;
        const uint32_t pair = material->shared_pair;
        if (category == 1 || pair == 1000 || (!body && pair == 1001)) {
          paint(material, first);
        }
        if (material->category == 2 || (!body && material->shared_pair == 1004)) {
          paint(material, second);
        }
      }
    }
  }
}

void PartModelSetMaterialsFrom(Guest& g, PartModel* part, const MaterialChange* change,
                               MaterialsArgs* args) {
  g.Call(sub_8258CB90, args->stack_tail, reinterpret_cast<const uint8_t*>(change) + 64,
         32u);  // memcpy: the change's +64 as stack arguments
  const auto* raw = reinterpret_cast<const guest::be<uint64_t>*>(change);
  uint64_t words[7];
  for (int i = 0; i < 3; i++) {
    words[i] = raw[i];
  }
  const auto* vectors = reinterpret_cast<const guest::be<uint64_t>*>(change->vectors);
  for (int i = 0; i < 4; i++) {
    words[3 + i] = vectors[i];
  }
  PartModelSetMaterials(g, part, words, args);
}

}  // namespace game

// Model::MaterialTotal
extern "C" REX_FUNC(sub_8257A3C0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8257A3C0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = At<Model>(ctx.r3.u32)->MeshAt(ctx.r4.u32)->materials->count;
}

// Model::MaterialAt
extern "C" REX_FUNC(sub_8257A400) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8257A400(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const uint32_t list = At<Model>(ctx.r3.u32)->MeshAt(ctx.r4.u32)->materials.address;
  ctx.r3.u64 = list + offsetof(game::MaterialList, materials) +
               ctx.r5.u32 * uint32_t(sizeof(Material));
}

// PartModel::SetAlpha
extern "C" REX_FUNC(sub_820D1848) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D1848(ctx, base);
    return;
  }
  Guest g(ctx, base);
  SetAlpha(At<void>(ctx.r3.u32), ctx.r4.u32, float(ctx.f1.f64), false);
}

// PartModel::SetPair1002Alpha
extern "C" REX_FUNC(sub_820D1780) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D1780(ctx, base);
    return;
  }
  Guest g(ctx, base);
  SetAlpha(At<void>(ctx.r3.u32), ctx.r4.u32, float(ctx.f1.f64), true);
}

// PartModel::SetMaterials: r3 the part model, r4 to r10 the change's first
// 56 bytes, the rest in the caller's frame (r1).
extern "C" REX_FUNC(sub_820D2F60) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D2F60(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const uint64_t words[7] = {ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64,
                             ctx.r8.u64, ctx.r9.u64, ctx.r10.u64};
  game::PartModelSetMaterials(g, At<PartModel>(ctx.r3.u32), words,
                              At<game::MaterialsArgs>(ctx.r1.u32));
}

// PartModel::SetMaterialFields: r3 to r5 the flags, r6 to r10 the vectors'
// words; the rest and the material in the caller's frame (+88 to +107, +116).
extern "C" REX_FUNC(sub_820D2E98) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D2E98(ctx, base);
    return;
  }
  [[maybe_unused]] Guest g(ctx, base);  // Sets where guest memory is.
  const uint64_t flag_words[3] = {ctx.r3.u64, ctx.r4.u64, ctx.r5.u64};
  uint32_t flags[6];
  for (int i = 0; i < 3; i++) {
    flags[2 * i] = uint32_t(flag_words[i] >> 32);
    flags[2 * i + 1] = uint32_t(flag_words[i]);
  }
  game::MaterialChange change;
  const uint64_t vector_words[5] = {ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64};
  StoreWords(change.vectors, vector_words, 5);
  std::memcpy(reinterpret_cast<uint8_t*>(&change.vectors[2]) + 8, guest::Host(ctx.r1.u32 + 88), 24);
  SetMaterialFields(At<Material>(*At<guest::u32_be>(ctx.r1.u32 + 116)), flags, change);
}

// PartModel::FlipCulling: r3 the part model.
extern "C" REX_FUNC(sub_820D1598) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D1598(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::PartModelFlipCulling(At<PartModel>(ctx.r3.u32));
}

// PartModel::ApplyPalette: r3 the part model.
extern "C" REX_FUNC(sub_820D2AF0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D2AF0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::PartModelApplyPalette(g, At<PartModel>(ctx.r3.u32));
}

// PartModel::SetPaint and SetPaintBody: r3 the part model, r4 to r9 the
// three HSV colors (two floats a register).
extern "C" REX_FUNC(sub_820D0AF0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D0AF0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const uint64_t words[6] = {ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64};
  game::PartModelSetPaint(g, At<PartModel>(ctx.r3.u32), words, false);
}

extern "C" REX_FUNC(sub_820D0FC0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D0FC0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const uint64_t words[6] = {ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64};
  game::PartModelSetPaint(g, At<PartModel>(ctx.r3.u32), words, true);
}
