// Part model material counts, alpha setters, paint table lookups and
// block-set tests (--native_material_passes). Paints, palette, textures and
// culling are still recompiled.

#include "base/settings.h"
#include "game/model.h"

SBX_SETTING_BOOL(native_material_passes, true, "Overrides", "Scene", "Part model materials.");

namespace {

using game::Material;
using game::Model;
using game::Vector;
using guest::At;
using guest::Guest;

constexpr uint32_t kPaintVectors = 0x825F19B0;  // Vectors, 4 columns a row.
constexpr uint32_t kPaintColumns = 4;
constexpr uint32_t kPaintRecords = 0x82003660;
constexpr uint32_t kPasses = 2;

bool On() { return SBX_GET(native_material_passes); }

// PartModel::MaterialCount and MaterialAt for a pass (still recompiled).
int32_t MaterialCount(Guest& g, void* model, uint32_t mesh, uint32_t pass) {
  return int32_t(g.Call(sub_8257A3D8, model, mesh, pass));
}
Material* MaterialAt(Guest& g, void* model, uint32_t mesh, uint32_t index, uint32_t pass) {
  return At<Material>(g.Call(sub_8257A420, model, mesh, index, pass));
}

void SetAlpha(Guest& g, void* model, uint32_t mesh, float alpha, bool only_1002) {
  if (model == nullptr) {
    return;
  }
  const int32_t counts[kPasses] = {MaterialCount(g, model, mesh, 0),
                                   MaterialCount(g, model, mesh, 1)};
  for (uint32_t pass = 0; pass < kPasses; pass++) {
    for (int32_t i = 0; i < counts[pass]; i++) {
      Material* material = MaterialAt(g, model, mesh, uint32_t(i), pass);
      if (!only_1002 || material->kind == Material::kKind1002) {
        material->alpha = alpha;
      }
    }
  }
}

}  // namespace

// TableVector
extern "C" REX_FUNC(sub_820D3218) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D3218(ctx, base);
    return;
  }
  Guest g(ctx, base);
  *At<Vector>(ctx.r3.u32) =
      *guest::Element<Vector>(kPaintVectors, ctx.r4.u32 * kPaintColumns + ctx.r5.u32);
}

// IsBlockSetA: 1 for 1, 26, 28, 33 and 36.
extern "C" REX_FUNC(sub_820D3248) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D3248(ctx, base);
    return;
  }
  const int32_t v = ctx.r3.s32;
  ctx.r3.u64 = v == 1 || v == 26 || v == 28 || v == 33 || v == 36;
}

// IsBlockSetB: 1 for 10 and 37.
extern "C" REX_FUNC(sub_820D3280) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D3280(ctx, base);
    return;
  }
  const int32_t v = ctx.r3.s32;
  ctx.r3.u64 = v == 10 || v == 37;
}

// RecordAt
extern "C" REX_FUNC(sub_820D3370) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D3370(ctx, base);
    return;
  }
  ctx.r3.u64 = kPaintRecords + ctx.r3.u32 * uint32_t(sizeof(game::PaintRecord));
}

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
  SetAlpha(g, At<void>(ctx.r3.u32), ctx.r4.u32, float(ctx.f1.f64), false);
}

// PartModel::SetPair1002Alpha
extern "C" REX_FUNC(sub_820D1780) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820D1780(ctx, base);
    return;
  }
  Guest g(ctx, base);
  SetAlpha(g, At<void>(ctx.r3.u32), ctx.r4.u32, float(ctx.f1.f64), true);
}
