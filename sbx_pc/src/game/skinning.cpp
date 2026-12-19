// CPU skinning (--native_models): Skinning::Run's steps. Each vertex's bind
// pose goes through its weights' bone matrices (the position by all four
// rows, the normals by x, y and z), each scaled by its weight vector and
// summed, the first onto (0, 0, 0, 1). The vertex formats differ only in
// where the vectors are. Float steps are the vector unit's (vector_unit.h).

#include "base/settings.h"
#include "game/model.h"
#include "game/vector_unit.h"

SBX_SETTING_DECLARE(bool, native_models);

namespace {

using game::Matrix;
using game::SkinningSetUp;
using game::Vector;
using game::vu::Vec;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::u32_be;

// The vector unit loads and stores 16-byte aligned.
Vector& VectorAt(uint32_t address) { return *At<Vector>(address & ~0xFu); }

// What the first weight's sum starts from (0x82068D60).
Vec SumStart() { return game::vu::Make(0.0f, 0.0f, 0.0f, 1.0f); }

float Lane(Vec dot) { return game::vu::X(dot); }

// The matrix's rows dotted with the vector: all four elements for a position,
// x, y and z for a normal.
Vec ThroughRows(Vec v, uint32_t matrix, bool position) {
  float dots[4];
  for (uint32_t row = 0; row < 4; row++) {
    const Vec r = game::vu::Load(VectorAt(matrix + row * 16));
    dots[row] = Lane(position ? simde_mm_dp_ps(v, r, 0xFF) : game::vu::Dot3(v, r));
  }
  return game::vu::Make(dots[0], dots[1], dots[2], dots[3]);
}

// Where one vertex format keeps its vectors: the position in one stream, and
// up to two normals (16 bytes apart) in the same stream or a second one.
struct SkinLayout {
  uint32_t source;
  uint32_t destination;
  uint32_t stride;
  uint32_t normal_source;
  uint32_t normal_destination;
  uint32_t normal_stride;
  uint32_t normals;
  bool keeps_last_w;  // The last normal's w is the bind pose's.
};

void Skin(Guest& g, const SkinningSetUp* set_up, const SkinLayout& layout) {
  uint32_t weight = 0;  // The weights and bones run on across the vertices.
  for (uint32_t vertex = 0; vertex < set_up->vertex_count; vertex++) {
    game::vu::VectorFloats(g);
    const uint32_t source = layout.source + vertex * layout.stride;
    const uint32_t normal_source = layout.normal_source + vertex * layout.normal_stride;
    const Vec position = game::vu::Load(VectorAt(source));
    Vec normals[2];
    for (uint32_t n = 0; n < layout.normals; n++) {
      normals[n] = game::vu::Load(VectorAt(normal_source + n * 16));
    }
    Vec position_sum = SumStart();
    Vec normal_sums[2] = {SumStart(), SumStart()};
    const uint32_t count = *Element<u32_be>(set_up->weight_counts, vertex);
    const uint32_t weights = count > 1 ? count : 1;
    for (uint32_t i = 0; i < weights; i++, weight++) {
      const uint32_t bone = *Element<u32_be>(set_up->bones, weight);
      const uint32_t matrix = set_up->matrices + (bone << 6);
      const Vec scale = game::vu::Load(VectorAt(set_up->weights + weight * 16));
      position_sum = game::vu::MultiplyAdd(ThroughRows(position, matrix, true), scale, position_sum);
      for (uint32_t n = 0; n < layout.normals; n++) {
        normal_sums[n] = game::vu::MultiplyAdd(ThroughRows(normals[n], matrix, false), scale, normal_sums[n]);
      }
    }
    const uint32_t normal_destination = layout.normal_destination + vertex * layout.normal_stride;
    game::vu::Store(VectorAt(layout.destination + vertex * layout.stride), position_sum);
    for (uint32_t n = 0; n < layout.normals; n++) {
      game::vu::Store(VectorAt(normal_destination + n * 16), normal_sums[n]);
    }
    if (layout.keeps_last_w) {
      game::vu::ScalarFloats(g);
      const uint32_t last = (layout.normals - 1) * 16;
      At<Vector>(normal_destination + last)->w = At<Vector>(normal_source + last)->w;
    }
  }
  // The original then flushes the posed vertices from the data cache.
}

}  // namespace

namespace game {

// Kind 5, format 6: positions only.
void SkinPositions(Guest& g, const SkinningSetUp* set_up) {
  Skin(g, set_up, {set_up->source, set_up->destination, 16, 0, 0, 0, 0, false});
}

// Kind 5, format 7: positions, and a second stream of normals.
void SkinTwoStreams(Guest& g, const SkinningSetUp* set_up) {
  Skin(g, set_up, {set_up->source, set_up->destination, 16, set_up->source_2, set_up->destination_2, 16, 1, false});
}

// Kind 5, format 8: positions, and a second stream of two vectors a vertex.
void SkinWideSecondStream(Guest& g, const SkinningSetUp* set_up) {
  Skin(g, set_up, {set_up->source, set_up->destination, 16, set_up->source_2, set_up->destination_2, 32, 2, true});
}

// Kind 9: one stream, the position and a normal.
void SkinPositionAndNormal(Guest& g, const SkinningSetUp* set_up) {
  Skin(g, set_up, {set_up->source, set_up->destination, 32, set_up->source + 16, set_up->destination + 16, 32, 1, false});
}

// Kind 10: one stream, the position and two vectors.
void SkinPositionAndTwoVectors(Guest& g, const SkinningSetUp* set_up) {
  Skin(g, set_up, {set_up->source, set_up->destination, 48, set_up->source + 16, set_up->destination + 16, 48, 2, true});
}

}  // namespace game

#define SBX_SKINNING_FALLBACK(name)  \
  REX_FUNC_PROLOGUE();               \
  if (!SBX_GET(native_models)) {     \
    __imp__##name(ctx, base);        \
    return;                          \
  }                                  \
  Guest g(ctx, base);

// The skin steps: r3 the set-up.
extern "C" REX_FUNC(sub_825707D8) {
  SBX_SKINNING_FALLBACK(sub_825707D8)
  game::SkinPositions(g, At<SkinningSetUp>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82570920) {
  SBX_SKINNING_FALLBACK(sub_82570920)
  game::SkinTwoStreams(g, At<SkinningSetUp>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82570B00) {
  SBX_SKINNING_FALLBACK(sub_82570B00)
  game::SkinWideSecondStream(g, At<SkinningSetUp>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82570D40) {
  SBX_SKINNING_FALLBACK(sub_82570D40)
  game::SkinPositionAndNormal(g, At<SkinningSetUp>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82570EE8) {
  SBX_SKINNING_FALLBACK(sub_82570EE8)
  game::SkinPositionAndTwoVectors(g, At<SkinningSetUp>(ctx.r3.u32));
}
