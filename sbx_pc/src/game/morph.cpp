// Morphs (--native_second_set): Morph::SetUp points a morph at a base mesh's
// morph streams and its targets', and Morph::Blend writes the base's vertices
// plus each target's difference from them, scaled by the target's weight, in
// the vector unit's float steps.

#include "base/settings.h"
#include "game/model.h"
#include "game/scene_points.h"
#include "game/vector_unit.h"

SBX_SETTING_DECLARE(bool, native_second_set);

namespace {

using game::Model;
using game::Morph;
using game::MorphStream;
using game::Vector;
using game::vu::Make;
using game::vu::MultiplyAdd;
using game::vu::Subtract;
using game::vu::Vec;
using game::vu::VectorFloats;
using guest::At;
using guest::Guest;

constexpr uint32_t kVertexCountError = 0x82069B00;   // "SetCalcBlendPram::Vertex Num Error %d/%d\n"
constexpr uint32_t kVertexFormatError = 0x82069B2C;  // "SetCalcBlendPram::Vertex Format Error %d/%d\n"

// A vertex as the vector unit loads and stores it (the address taken down to
// 16 bytes).
Vector& Aligned(Vector& v) { return *At<Vector>(guest::AddressOf(&v) & ~0xFu); }
Vector& VertexAt(uint32_t vertices, uint32_t index) { return Aligned(guest::Element<Vector>(vertices, index)[0]); }

// Format 8's second stream: two vectors a vertex.
struct WideVertex {
  Vector first;
  Vector second;
};
GUEST_SIZE(WideVertex, 32);

WideVertex& WideAt(uint32_t vertices, uint32_t index) { return *guest::Element<WideVertex>(vertices, index); }

// A target's weight for x, y and z; w is left as it is (times 0).
Vec WeightOf(const Morph* morph, uint32_t target) {
  const float weight = morph->weights[target];
  return Make(weight, weight, weight, 0.0f);
}

void Copy(Guest& g, uint32_t to, uint32_t from, uint32_t size) {
  g.Call(sub_8258CB90, to, from, size);  // memcpy
}

// The blended vertex: out + (target - base) * weight.
Vec Blend(const Vector& target, const Vector& base, Vec weight, const Vector& out) {
  return MultiplyAdd(Subtract(game::vu::Load(target), game::vu::Load(base)), weight, game::vu::Load(out));
}

// Format 6: one stream.
void BlendOneStream(Guest& g, Morph* morph) {
  const uint32_t size = morph->vertex_count << 4;
  Copy(g, morph->input_a, morph->base_a, size);
  const uint32_t targets = morph->target_count;
  const uint32_t vertices = morph->vertex_count;
  const uint32_t out = morph->input_a;
  for (uint32_t target = 0; target < targets; target++) {
    game::vu::ScalarFloats(g);
    const Vec weight = WeightOf(morph, target);
    if (vertices == 0) {
      continue;
    }
    const uint32_t base = morph->base_a;
    const uint32_t from = morph->targets_a[target];
    VectorFloats(g);
    for (uint32_t i = 0; i < vertices; i++) {
      game::vu::Store(VertexAt(out, i), Blend(VertexAt(from, i), VertexAt(base, i), weight, VertexAt(out, i)));
    }
  }
  // The original then flushes the output from the data cache.
}

// Format 7: two streams of one vector a vertex.
void BlendTwoStreams(Guest& g, Morph* morph) {
  const uint32_t size = morph->vertex_count << 4;
  Copy(g, morph->input_a, morph->base_a, size);
  Copy(g, morph->input_b, morph->base_b, size);
  const uint32_t targets = morph->target_count;
  const uint32_t vertices = morph->vertex_count;
  const uint32_t out_b = morph->input_b;
  for (uint32_t target = 0; target < targets; target++) {
    game::vu::ScalarFloats(g);
    const Vec weight = WeightOf(morph, target);
    if (vertices == 0) {
      continue;
    }
    const uint32_t base_a = morph->base_a;
    const uint32_t from_a = morph->targets_a[target];
    const uint32_t from_b = morph->targets_b[target];
    const uint32_t base_b = morph->base_b;
    const uint32_t out_a = morph->input_a;
    VectorFloats(g);
    for (uint32_t i = 0; i < vertices; i++) {
      const Vec b = Blend(VertexAt(from_b, i), VertexAt(base_b, i), weight, VertexAt(out_b, i));
      const Vec a = Blend(VertexAt(from_a, i), VertexAt(base_a, i), weight, VertexAt(out_a, i));
      game::vu::Store(VertexAt(out_b, i), b);
      game::vu::Store(VertexAt(out_a, i), a);
    }
  }
}

// Format 8: the second stream has two vectors a vertex; the second one's w
// is the target's own.
void BlendWideSecondStream(Guest& g, Morph* morph) {
  const uint32_t vertex_count = morph->vertex_count;
  Copy(g, morph->input_a, morph->base_a, vertex_count << 4);
  Copy(g, morph->input_b, morph->base_b, vertex_count << 5);
  const uint32_t targets = morph->target_count;
  const uint32_t vertices = morph->vertex_count;
  const uint32_t out_a = morph->input_a;
  const uint32_t base_b = morph->base_b;
  const uint32_t out_b = morph->input_b;
  for (uint32_t target = 0; target < targets; target++) {
    const uint32_t from_b = morph->targets_b[target];
    game::vu::ScalarFloats(g);
    const Vec weight = WeightOf(morph, target);
    if (vertices == 0) {
      continue;
    }
    const uint32_t base_a = morph->base_a;
    const uint32_t from_a = morph->targets_a[target];
    for (uint32_t i = 0; i < vertices; i++) {
      VectorFloats(g);
      WideVertex& from = WideAt(from_b, i);
      WideVertex& to = WideAt(out_b, i);
      const Vec second = Blend(Aligned(from.second), Aligned(WideAt(base_b, i).second), weight, Aligned(to.second));
      const Vec a = Blend(VertexAt(from_a, i), VertexAt(base_a, i), weight, VertexAt(out_a, i));
      const Vec first = Blend(Aligned(from.first), Aligned(WideAt(base_b, i).first), weight, Aligned(to.first));
      const guest::f32_be second_w = from.second.w;
      game::vu::Store(Aligned(to.second), second);
      to.second.w = second_w;
      game::vu::Store(VertexAt(out_a, i), a);
      game::vu::Store(Aligned(to.first), first);
    }
  }
}

// A morph stream's vertices follow its header.
uint32_t VerticesOf(const MorphStream* stream) { return guest::AddressOf(stream + 1); }

// Morph::SetUp: the base mesh's streams and up to seven targets (eight or
// more count as seven), each with its weight. A target whose vertex count or
// format differs from the base's gets the debug print and is used anyway.
void MorphSetUp(Guest& g, Model* model, Morph* morph, uint32_t mesh, const guest::i32_be* target_meshes,
                const guest::f32_be* weights, uint32_t count) {
  const MorphStream* base_a = At<MorphStream>(model->MeshAt(mesh)->unknown_400);
  const MorphStream* base_b = At<MorphStream>(model->MeshAt(mesh)->unknown_404);
  if (count >= 8) {
    count = 7;
  }
  const uint32_t base_b_vertices = VerticesOf(base_b);
  morph->base_a = VerticesOf(base_a);
  morph->base_b = base_b_vertices;
  morph->vertex_count = base_a->vertex_count;
  morph->target_count = count;
  morph->format = base_b->format;
  for (uint32_t i = 0; i < count; i++) {
    const MorphStream* target = At<MorphStream>(model->MeshAt(uint32_t(int32_t(target_meshes[i])))->unknown_400);
    if (morph->vertex_count != target->vertex_count) {
      g.Call(sub_82586A00, kVertexCountError, uint32_t(morph->vertex_count), uint32_t(target->vertex_count));  // debug print
    }
    if (morph->format != base_b->format) {
      g.Call(sub_82586A00, kVertexFormatError, uint32_t(morph->format), uint32_t(target->format));  // debug print
    }
    morph->targets_b[i] = base_b_vertices;
    morph->targets_a[i] = VerticesOf(target);
    morph->weights[i] = weights[i];
  }
}

}  // namespace

void game::MorphBlend(Guest& g, Morph* morph) {
  switch (uint32_t(morph->format)) {
    case 6:
      BlendOneStream(g, morph);
      break;
    case 7:
      BlendTwoStreams(g, morph);
      break;
    case 8:
      BlendWideSecondStream(g, morph);
      break;
    default:
      break;
  }
}

#define SBX_MORPH_FALLBACK(name)           \
  REX_FUNC_PROLOGUE();                     \
  if (!SBX_GET(native_second_set)) {       \
    __imp__##name(ctx, base);              \
    return;                                \
  }                                        \
  Guest g(ctx, base);

// Morph::Blend6, Blend7 and the format 8 blend
extern "C" REX_FUNC(sub_825710F8) {
  SBX_MORPH_FALLBACK(sub_825710F8)
  BlendOneStream(g, At<Morph>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_825711F8) {
  SBX_MORPH_FALLBACK(sub_825711F8)
  BlendTwoStreams(g, At<Morph>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82571360) {
  SBX_MORPH_FALLBACK(sub_82571360)
  BlendWideSecondStream(g, At<Morph>(ctx.r3.u32));
}

// Morph::Blend
extern "C" REX_FUNC(sub_825718A8) {
  SBX_MORPH_FALLBACK(sub_825718A8)
  game::MorphBlend(g, At<Morph>(ctx.r3.u32));
}

// Morph::SetUp: r3 the model, r4 the morph, r5 the base mesh, r6 the target
// meshes, r7 their weights, r8 how many.
extern "C" REX_FUNC(sub_8257A518) {
  SBX_MORPH_FALLBACK(sub_8257A518)
  MorphSetUp(g, At<Model>(ctx.r3.u32), At<Morph>(ctx.r4.u32), ctx.r5.u32, At<guest::i32_be>(ctx.r6.u32),
             At<guest::f32_be>(ctx.r7.u32), ctx.r8.u32);
}
