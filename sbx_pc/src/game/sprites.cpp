// The sprites' and billboards' helpers: the billboard
// material's set-up and lights, the billboards' states, vertices, draw and
// record, the light groups' draw, vector helpers, the sprites' resets and
// draw, a trail's turn side, the overlay's layer by kind and the sprite
// overlays' records (a facing quad, particle groups, emitters, streaks).
// The trail overlay's record is race_overlays.cpp's.

#include "base/float_convert.h"
#include "game/sprites.h"
#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/course_scenery.h"
#include "game/guest_types.h"
#include "game/lights.h"
#include "game/command_list.h"
#include "game/course_options.h"
#include "game/math.h"
#include "game/matrix_math.h"
#include "game/model.h"
#include "game/race_camera.h"
#include "game/render_services.h"
#include "game/vector_unit.h"
#include "renderer/buffers.h"
#include "subtick/per_frame_logic.h"
#include "subtick/tick_tags.h"

#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>

SBX_SETTING_BOOL(sprite_lists_one_draw, true, "Renderer", "Caching",
                 "World sprite lists (light trails, glows, particles) as one draw a list "
                 "instead of one a sprite; same picture. Off under tick replay.");

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::u16_be;
using guest::u32_be;

// A billboard material and its lights (BillboardMaterial::Init).
struct BillboardMaterial {
  u32_be alpha_mode;  // 1 after Init; LightGroups::Draw sets 32, 64 or 1024.
  u32_be blend_mode;  // 1 after Init; LightGroups::Draw sets 2 or 4.
  u32_be unknown_8;
  u32_be texture;  // 0 none.
  u32_be unknown_16;
  uint8_t unknown_20[12];
  u32_be light_count;  // Nothing to draw at 0.
  u32_be lights;       // 48 bytes each.
};
GUEST_OFFSET(BillboardMaterial, texture, 12);
GUEST_OFFSET(BillboardMaterial, light_count, 32);
GUEST_OFFSET(BillboardMaterial, lights, 36);
GUEST_SIZE(BillboardMaterial, 40);

// A sprite list (on its overlay's stack): a matrix, then up to 500 sprites'
// corners (4 each), their colors, two texture coordinate words a sprite, the
// count and the texture. A single sprite (Sprite::Reset) has the same layout
// up to its 4 corners.
struct SpriteList {
  static constexpr uint32_t kSprites = 500;
  static constexpr uint32_t kCorners = 2000;

  Matrix matrix;  // Identity after a reset.
  u32_be hidden;  // Not drawn while set.
  u32_be render_modes[2];  // Render state modes (0-5 and 0-3).
  uint8_t unknown_76[4];
  Vector corners[kCorners];
  u32_be colors[kCorners][4];  // Four words a corner.
  u32_be texture_coords[2][kSprites];  // Which texture coordinates (0-3, else all).
  u32_be count;
  u32_be texture;
  uint8_t unknown_68088[8];
};
GUEST_OFFSET(SpriteList, hidden, 64);
GUEST_OFFSET(SpriteList, corners, 80);
GUEST_OFFSET(SpriteList, colors, 32080);
GUEST_OFFSET(SpriteList, texture_coords, 64080);
GUEST_OFFSET(SpriteList, count, 68080);
GUEST_SIZE(SpriteList, 68096);

constexpr float kOne = 1.0f;   // 0x82000A20
constexpr float kZero = 0.0f;  // 0x82000A24
constexpr float kHalf = 0.5f;  // 0x82001BDC
constexpr float kDegreesPerRadian = 57.2957763671875f;  // 0x82002BBC

// The vector unit's lanes of a vector (host lane 3 is x).
simde__m128 Lanes(const Vector& v) { return simde_mm_set_ps(v.x, v.y, v.z, v.w); }

using game::vu::LengthFromSquare;

// The vector unit's view of guest vectors: the 16 bytes at
// the 16-byte boundary at or below the address, x in host lane 3.
simde__m128 LoadLanes(uint32_t address) {
  const u32_be* words = reinterpret_cast<const u32_be*>(At<Vector>(address & ~0xFu));
  return simde_mm_castsi128_ps(simde_mm_set_epi32(int(uint32_t(words[0])), int(uint32_t(words[1])),
                                                  int(uint32_t(words[2])), int(uint32_t(words[3]))));
}

void StoreLanes(uint32_t address, simde__m128 v) {
  u32_be* words = reinterpret_cast<u32_be*>(At<Vector>(address & ~0xFu));
  uint32_t lanes[4];
  simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(lanes), simde_mm_castps_si128(v));
  for (uint32_t i = 0; i < 4; i++) {
    words[i] = lanes[3 - i];
  }
}

float LaneX(simde__m128 v) {
  return std::bit_cast<float>(uint32_t(simde_mm_extract_epi32(simde_mm_castps_si128(v), 3)));
}

simde__m128 Swizzle(simde__m128 v, int order) {
  switch (order) {
    case 0x9C:  // y, z, x
      return simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(v), 0x9C));
    default:  // 0x78: z, x, y
      return simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(v), 0x78));
  }
}

// a x b as the vector code forms it: -(a.zxy b.yzx - a.yzx b.zxy).
simde__m128 Cross(simde__m128 a, simde__m128 b) {
  const simde__m128 t = simde_mm_mul_ps(Swizzle(a, 0x9C), Swizzle(b, 0x78));
  return simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(Swizzle(a, 0x78), Swizzle(b, 0x9C)), t),
                         simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))));
}

simde__m128 Dot3(simde__m128 a, simde__m128 b) { return simde_mm_dp_ps(a, b, 0xEF); }

// (s, s, s, 0) as the overlays build it on their stack.
simde__m128 Splat3(float s) {
  const uint32_t bits = std::bit_cast<uint32_t>(s);
  return simde_mm_castsi128_ps(simde_mm_set_epi32(int(bits), int(bits), int(bits), 0));
}

using game::vu::Normalize;

simde__m128 Lanes4(float x, float y, float z, float w) {
  return simde_mm_castsi128_ps(simde_mm_set_epi32(
      int(std::bit_cast<uint32_t>(x)), int(std::bit_cast<uint32_t>(y)),
      int(std::bit_cast<uint32_t>(z)), int(std::bit_cast<uint32_t>(w))));
}


}  // namespace

void BillboardMaterialInit(BillboardMaterial* material) {
  material->unknown_8 = 0;
  material->alpha_mode = 1;
  material->blend_mode = 1;
  material->texture = 0;
  material->unknown_16 = 0;
  material->lights = 0;
  material->light_count = 0;
}

// BillboardMaterial::SetLights (sub_8209F700): a count of 0 leaves them as
// they are.
void BillboardMaterialSetLights(BillboardMaterial* material, uint32_t count, uint32_t lights) {
  if (count == 0) {
    return;
  }
  material->light_count = count;
  material->lights = lights;
}

namespace {

// The billboard set as its record reads it.
struct BillboardSet {
  u32_be camera_pass;  // The pass the quads face.
  u32_be layer;        // The render queue's sort key.
};

// The render manager's scene (its virtuals: the command list, the queue).
uint32_t RenderScene(Guest& g) {
  return g.CallVirtual(At<u32_be>(*At<u32_be>(kRenderManager)), RenderManagerSlots::kScene);
}

Command* NextSlot(Guest& g, uint32_t list) {
  return At<Command>(game::CommandListTake(g, At<game::CommandList>(list), 1u));  // CommandList::AllocateSlots
}

// A command's first slot: the command, its payload's slot count, 0.
Command* CommandHeader(Guest& g, uint32_t list, uint32_t command, uint32_t count) {
  Command* slot = NextSlot(g, list);
  slot->command = command;
  slot->count = count;
  slot->argument = 0;
  return slot;
}

// A payload slot: a key (a render state, a sampler, ...) and its value.
Command* CommandPayload(Guest& g, uint32_t list, uint32_t key, uint32_t value) {
  Command* slot = NextSlot(g, list);
  slot->count = value;
  slot->command = key;
  return slot;
}

constexpr uint32_t kBillboardAlphaReference = 0x8265CD70;  // A float.
constexpr uint32_t kBillboardVertexShader = 0x82694D80;
constexpr uint32_t kBillboardPixelShader = 0x82694D84;

}  // namespace

// Billboards::RecordState (sub_8209C2C0): the material's render states on
// the command list. By the alpha mode: 16, 32, 64 and 256 {1, 1}, {56, 0};
// 1024 {1, 2}, {56, 0}, {208, the reference float}; else none. By the blend
// mode: 1 {1, 1}, {96, 0}; 2 {1, 2}, {96, 1}, {100, 64}; 4 {1, 4}, {60, 1},
// {80, 0}, {76, 1}, {72, 1}; 8 {1, 2}, {76, 4}, {72, 0}; 16 {1, 3}, {80, 4},
// {76, 1}, {72, 6}; else none. Then {1, 2}, {48, 0}, {40, 1}; the vertex
// constants (command 7: c0, 4 rows) = the identity x (the pass's view x its
// projection), the matrices on the original's frame; the shaders (commands 8
// and 9, one word each); the texture on sampler 0 (command 4), or none on
// samplers 0-3. Returns the last slot.
uint32_t BillboardsRecordState(Guest& g, const BillboardSet* set, uint32_t list,
                               const BillboardMaterial* material) {
  guest::StackFrame frame(g.ctx, 368);
  g.ctx.fpscr.disableFlushMode();
  switch (int32_t(material->alpha_mode)) {
    case 16:
    case 32:
    case 64:
    case 256:
      CommandHeader(g, list, 1, 1);
      CommandPayload(g, list, 56, 0);
      break;
    case 1024: {
      u32_be* reference = At<u32_be>(frame.Local(80));
      *reference = *At<u32_be>(kBillboardAlphaReference);
      CommandHeader(g, list, 1, 2);
      CommandPayload(g, list, 56, 0);
      CommandPayload(g, list, 208, *reference);
      break;
    }
    default:
      break;
  }
  switch (int32_t(material->blend_mode)) {
    case 1:
      CommandHeader(g, list, 1, 1);
      CommandPayload(g, list, 96, 0);
      break;
    case 2:
      CommandHeader(g, list, 1, 2);
      CommandPayload(g, list, 96, 1);
      CommandPayload(g, list, 100, 64);
      break;
    case 4:
      CommandHeader(g, list, 1, 4);
      CommandPayload(g, list, 60, 1);
      CommandPayload(g, list, 80, 0);
      CommandPayload(g, list, 76, 1);
      CommandPayload(g, list, 72, 1);
      break;
    case 8:
      CommandHeader(g, list, 1, 2);
      CommandPayload(g, list, 76, 4);
      CommandPayload(g, list, 72, 0);
      break;
    case 16:
      CommandHeader(g, list, 1, 3);
      CommandPayload(g, list, 80, 4);
      CommandPayload(g, list, 76, 1);
      CommandPayload(g, list, 72, 6);
      break;
    default:
      break;
  }
  CommandHeader(g, list, 1, 2);
  CommandPayload(g, list, 48, 0);
  CommandPayload(g, list, 40, 1);
  // The identity on the frame: the rows' w 1.0 first, then the rows to
  // 16-byte boundaries as the vector stores put them.
  Matrix* identity = At<Matrix>(frame.Local(96));
  Matrix* view_projection = At<Matrix>(frame.Local(160));
  Matrix* view = At<Matrix>(frame.Local(224));
  identity->right.w = kOne;
  identity->up.w = kOne;
  identity->forward.w = kOne;
  identity->position.w = kOne;
  const uint32_t rows = AddressOf(identity);
  *At<Vector>((rows + 0) & ~0xFu) = Vector{kOne, kZero, kZero, kZero};
  *At<Vector>((rows + 16) & ~0xFu) = Vector{kZero, kOne, kZero, kZero};
  *At<Vector>((rows + 32) & ~0xFu) = Vector{kZero, kZero, kOne, kZero};
  *At<Vector>((rows + 48) & ~0xFu) = Vector{kZero, kZero, kZero, kOne};
  const CameraPass* pass = At<CameraPass>(set->camera_pass);
  renderer::Memcpy(g, AddressOf(view), AddressOf(&pass->view), 64u);  // memcpy
  Command* constants_header = NextSlot(g, list);  // Vertex shader constants c0-c3.
  constants_header->command = 7;
  constants_header->count = 4;
  constants_header->argument = 0x10004;
  const uint32_t constants = game::CommandListTakeBytes(g, At<game::CommandList>(list), 64u, 0u);  // CommandList::AllocateBytes
  pass = At<CameraPass>(set->camera_pass);
  view_projection->right.w = kOne;
  view_projection->up.w = kOne;
  view_projection->forward.w = kOne;
  view_projection->position.w = kOne;
  game::MatrixMultiply(g, view_projection, view, &pass->projection);  // Matrix::Multiply
  game::MatrixMultiply(g, At<game::Matrix>(constants), identity, view_projection);
  CommandHeader(g, list, 8, 1);
  NextSlot(g, list)->command = *At<u32_be>(kBillboardVertexShader);
  CommandHeader(g, list, 9, 1);
  NextSlot(g, list)->command = *At<u32_be>(kBillboardPixelShader);
  if (material->texture != 0) {
    CommandHeader(g, list, 4, 1);
    return AddressOf(CommandPayload(g, list, 0, material->texture));
  }
  CommandHeader(g, list, 4, 4);
  CommandPayload(g, list, 0, 0);
  CommandPayload(g, list, 1, 0);
  CommandPayload(g, list, 2, 0);
  return AddressOf(CommandPayload(g, list, 3, 0));
}

namespace {

// A billboard vertex in the ring: a position (w 1.0), an ARGB color and
// texture coordinates.
struct BillboardVertex {
  f32_be x, y, z, w;
  u32_be color;
  f32_be u, v;
};
GUEST_SIZE(BillboardVertex, 28);

// Command 19's payload (DrawPrimitiveUP).
struct DrawPrimitivePayload {
  u32_be type;  // 13 quads, 2 points.
  guest::u16_be vertex_count;
  guest::u16_be stride;
  u32_be vertices;
};
GUEST_SIZE(DrawPrimitivePayload, 12);

constexpr uint32_t kBillboardRingHalf = 0x82694D78;    // 0 or 1, flipped each pass.
constexpr uint32_t kBillboardVertexCount = 0x82694D7C;  // Written this half.
constexpr uint32_t kBillboardDeclaration = 0x82694D88;
constexpr uint32_t kBillboardRing = 0x8265CD78;  // Two halves of 4,096 vertices.
constexpr float kBillboardDepthOffset = -0.5f;   // 0x82001BE0
constexpr float kMinusOne = -1.0f;               // 0x82001BD8
constexpr float kMaxBillboardDistance = 1000.0f;  // 0x82001BD4

using base::TruncateToInt64;

}  // namespace

// Billboards::BuildVertices (sub_8209C800): the material's lights as quads
// facing the set's camera pass, in the billboards' ring at the ring's count;
// command 10 (the vertex declaration) first. A light is skipped with no
// width and no height, beyond the pass's draw distance (its far plane, at
// most 1,000.0) from the eye, behind the view (its direction from the eye
// against the view's, both flattened in y) or when the ring's count + 4 is
// above 4,096. A quad: the light's position + (+/- the view's x column x
// width / 2) + (+/- its y column x height / 2) - its z column / 2; colors
// packed to ARGB. Alpha modes 2-64 and 256-2048 (powers of two) draw quads
// (type 13, 4 vertices a light), others points (type 2, 1 a light); 4 fewer
// for each light skipped either way. With any left, command 19 draws them
// and the ring's count goes up by them. Returns that count.
// Ours: on a ported course they fade out by CourseLightDistance.
uint32_t BillboardsBuildVertices(Guest& g, const BillboardSet* set, uint32_t list,
                                 const BillboardMaterial* material) {
  guest::StackFrame frame(g.ctx, 304);
  uint32_t count = material->light_count;
  uint32_t type = 2;
  switch (int32_t(material->alpha_mode)) {
    case 2:
    case 4:
    case 8:
    case 16:
    case 32:
    case 64:
    case 256:
    case 512:
    case 1024:
    case 2048:
      count <<= 2;
      type = 13;
      break;
    default:
      break;
  }
  CommandHeader(g, list, 10, 1);
  NextSlot(g, list)->command = *At<u32_be>(kBillboardDeclaration);
  const uint32_t ring_count = *At<u32_be>(kBillboardVertexCount);
  const uint32_t start =
      kBillboardRing + ((*At<u32_be>(kBillboardRingHalf) << 12) + ring_count) * sizeof(BillboardVertex);
  uint32_t vertex_address = start;
  const float course_reach = CourseLightDistance();
  for (uint32_t i = 0; i < material->light_count; i++) {
    const CourseLight* light = Element<CourseLight>(material->lights, i);
    g.ctx.fpscr.disableFlushMode();
    if (!(light->width > kZero) && !(light->height > kZero)) {
      count -= 4;
      continue;
    }
    const CameraPass* pass = At<CameraPass>(set->camera_pass);
    const float dx = pass->eye.x - light->head.x;
    const float dy = pass->eye.y - light->head.y;
    const float dz = pass->eye.z - light->head.z;
    const float far_plane = pass->initial_far_plane;
    g.ctx.fpscr.enableFlushModeUnconditional();
    const simde__m128 offset = Lanes4(dx, dy, dz, kOne);
    const float distance_squared = LaneX(Dot3(offset, offset));
    g.ctx.fpscr.disableFlushModeUnconditional();
    float reach = far_plane < kMaxBillboardDistance ? far_plane : kMaxBillboardDistance;
    float brightness = kOne;
    if (course_reach > kZero) {
      // Full up to 60% of the way, then down to nothing.
      reach = std::min(reach, course_reach);
      const float left = kOne - std::sqrt(distance_squared) / course_reach;
      brightness = std::clamp(left / 0.4f, kZero, kOne);
    }
    const float reach_squared = reach * reach;
    if (reach_squared < distance_squared) {
      count -= 4;
      continue;
    }
    const float to_x = -dx;
    const float to_z = -dz;
    const float view_x = pass->target.x - pass->eye.x;
    const float view_z = pass->target.z - pass->eye.z;
    g.ctx.fpscr.enableFlushModeUnconditional();
    const simde__m128 view = Normalize(Lanes4(view_x, kZero, view_z, kOne));
    const simde__m128 to_light = Normalize(Lanes4(to_x, kZero, to_z, kMinusOne));
    const float facing = LaneX(Dot3(view, to_light));
    g.ctx.fpscr.disableFlushModeUnconditional();
    if (facing < kZero || ring_count + 4 > 4096) {
      count -= 4;
      continue;
    }
    const float half_width = light->width * kHalf;
    const float half_height = light->height * kHalf;
    const Matrix& m = pass->view;
    const float ax = m.right.x * half_width;
    const float ay = m.up.x * half_width;
    const float az = m.forward.x * half_width;
    const float bx = m.right.y * half_height;
    const float by = m.up.y * half_height;
    const float bz = m.forward.y * half_height;
    const float cx = m.right.z * kBillboardDepthOffset;
    const float cy = m.up.z * kBillboardDepthOffset;
    const float cz = m.forward.z * kBillboardDepthOffset;
    uint32_t color = uint32_t(TruncateToInt64(light->head.alpha * brightness));
    color = (color << 8) | uint32_t(TruncateToInt64(light->head.red * brightness));
    color = (color << 8) | uint32_t(TruncateToInt64(light->head.green * brightness));
    color = (color << 8) | uint32_t(TruncateToInt64(light->head.blue * brightness));
    const float lx = light->head.x, ly = light->head.y, lz = light->head.z;
    BillboardVertex* v = At<BillboardVertex>(vertex_address);
    const float x0 = lx + ax, y0 = ly + ay, z0 = lz + az;
    const float x0b = x0 + bx, y0b = y0 + by, z0b = z0 + bz;
    v[0] = BillboardVertex{x0b + cx, y0b + cy, z0b + cz, kOne, color, kOne, kOne};
    const float x1 = lx - ax, y1 = ly - ay, z1 = lz - az;
    const float x1b = x1 + bx, y1b = y1 + by, z1b = z1 + bz;
    v[1] = BillboardVertex{x1b + cx, y1b + cy, z1b + cz, kOne, color, kZero, kOne};
    const float x2b = x1 - bx, y2b = y1 - by, z2b = z1 - bz;
    v[2] = BillboardVertex{x2b + cx, y2b + cy, z2b + cz, kOne, color, kZero, kZero};
    const float x3b = x0 - bx, y3b = y0 - by, z3b = z0 - bz;
    v[3] = BillboardVertex{x3b + cx, y3b + cy, z3b + cz, kOne, color, kOne, kZero};
    vertex_address += 4 * sizeof(BillboardVertex);
  }
  if (count == 0) {
    return 0;
  }
  CommandHeader(g, list, 19, 1);
  DrawPrimitivePayload* draw = At<DrawPrimitivePayload>(AddressOf(NextSlot(g, list)));
  draw->type = type;
  draw->vertex_count = uint16_t(count);
  draw->stride = sizeof(BillboardVertex);
  draw->vertices = start;
  *At<u32_be>(kBillboardVertexCount) = *At<u32_be>(kBillboardVertexCount) + count;
  return count;
}

// Billboards::Record (sub_8209CD58): on the scene's command list a chunk with
// the material's states (Billboards::RecordState) and quads
// (Billboards::BuildVertices), then the slots {1, 2, 0},
// {208, 0.0's word}, {48, 1}, {36, 0, 0}; queued at the set's layer, depth
// 0, when any vertices were built. r3 as the last call leaves it.
void BillboardsRecord(Guest& g, BillboardSet* set, BillboardMaterial* material) {
  guest::StackFrame frame(g.ctx, 160);
  const uint32_t scene = RenderScene(g);
  const uint32_t list = g.CallVirtual(At<u32_be>(scene), RenderSceneSlots::kCommandList);
  game::CommandListOpenChunk(g, At<game::CommandList>(list));  // CommandList::OpenChunk
  CommandChunkHeader* header = At<CommandChunkHeader>(AddressOf(NextSlot(g, list)));
  header->kind = 5;
  header->link = 0;
  BillboardsRecordState(g, set, list, material);
  const uint32_t vertices = BillboardsBuildVertices(g, set, list, material);
  f32_be* depth = At<f32_be>(frame.Local(80));  // The word slot 208 takes.
  *depth = kZero;
  Command* slot = NextSlot(g, list);
  slot->argument = 0;
  slot->count = 2;
  slot->command = 1;
  slot = NextSlot(g, list);
  slot->count = std::bit_cast<uint32_t>(float(*depth));
  slot->command = 208;
  slot = NextSlot(g, list);
  slot->count = 1;
  slot->command = 48;
  slot = NextSlot(g, list);
  slot->count = 0;
  slot->argument = 0;
  slot->command = 36;
  game::CommandListCloseChunk(At<game::CommandList>(list));  // CommandList::CloseChunk
  if (vertices == 0) {
    return;
  }
  const uint32_t queue = g.CallVirtual(At<u32_be>(RenderScene(g)), RenderSceneSlots::kRenderQueue);
  g.ctx.f1.f64 = double(kZero);
  g.CallVirtual(At<u32_be>(queue), RenderQueueSlots::kSubmit, header, uint32_t(set->layer));
}

// Billboards::Draw (sub_8209CED0): Billboards::Record unless the material
// has no lights; whether it recorded.
bool BillboardsDraw(Guest& g, uint32_t set, BillboardMaterial* material) {
  guest::StackFrame frame(g.ctx, 96);
  if (material->light_count == 0) {
    return false;
  }
  BillboardsRecord(g, At<BillboardSet>(set), material);
  return true;
}

// LightGroups::Draw (sub_82146F00): each group's material (alpha and blend
// modes by its flags; with a texture table its texture, the current frame's
// when the animation set animates it) and lights drawn as billboards. The
// material sits on the original's frame, where Billboards::Record reads it.
// Returns the last draw's answer, or `set` with no groups.
uint32_t LightGroupsDraw(Guest& g, uint32_t set, uint32_t groups_address, uint32_t textures,
                         uint32_t animations) {
  const LightGroups* groups = At<LightGroups>(groups_address);
  guest::StackFrame frame(g.ctx, 192);
  BillboardMaterial* material = At<BillboardMaterial>(frame.Local(80));
  uint32_t result = set;
  uint32_t group_address = AddressOf(&groups->first);
  for (uint32_t i = 0; i < groups->count; i++) {
    const LightGroup* group = At<LightGroup>(group_address);
    const uint32_t lights = group_address + sizeof(LightGroup);
    BillboardMaterialInit(material);
    const uint32_t flags = group->flags;
    material->alpha_mode = (flags & LightGroup::kAlpha1024) != 0 ? 1024
                           : (flags & LightGroup::kAlpha64) != 0 ? 64
                                                                 : 32;
    material->blend_mode = (group->flags & LightGroup::kBlend2) != 0 ? 2 : 4;
    if (textures != 0) {
      uint32_t texture = group->texture;
      if (animations != 0) {
        const uint32_t animation = FindAnimationByTexture(At<AnimationSet>(animations),
                                                          texture);  // AnimationSet::FindByTexture
        if (int32_t(animation) >= 0) {
          const uint32_t current = AnimationSetCurrentFrame(At<AnimationSet>(animations), animation);  // AnimationSet::CurrentFrame
          texture = At<AnimationFrame>(current)->texture;
        }
      }
      material->texture = game::XprGetTexture(At<game::XPR>(textures), texture);  // XPR::GetTexture
    }
    BillboardMaterialSetLights(material, group->light_count, lights);
    result = BillboardsDraw(g, set, material) ? 1 : 0;
    group_address = lights + group->light_count * uint32_t(sizeof(CourseLight));
  }
  return result;
}

// Vec4::Equal (sub_82123488): every component equal (NaN never is).
bool VectorEqual(const Vector* a, const Vector* b) {
  return a->x == b->x && a->y == b->y && a->z == b->z && a->w == b->w;
}

// Sprite::Reset (sub_8211ED20) and SpriteList::Reset (sub_82129320): the
// identity matrix, the words cleared and w 1.0 in the first `corners`. The
// rows go to 16-byte boundaries as the vector stores put them, after the
// rows' w 1.0 stores they overwrite.
void ResetSprites(SpriteList* list, uint32_t corners) {
  list->matrix.right.w = kOne;
  list->matrix.up.w = kOne;
  list->matrix.forward.w = kOne;
  list->matrix.position.w = kOne;
  list->hidden = 0;
  list->render_modes[0] = 0;
  list->render_modes[1] = 0;
  const uint32_t rows = AddressOf(list);
  *At<Vector>((rows + 0) & ~0xFu) = Vector{kOne, kZero, kZero, kZero};
  *At<Vector>((rows + 16) & ~0xFu) = Vector{kZero, kOne, kZero, kZero};
  *At<Vector>((rows + 32) & ~0xFu) = Vector{kZero, kZero, kOne, kZero};
  *At<Vector>((rows + 48) & ~0xFu) = Vector{kZero, kZero, kZero, kOne};
  for (uint32_t i = 0; i < corners; i++) {
    Element<Vector>(AddressOf(list->corners), i)->w = kOne;
  }
}

// Trail::TurnSide (sub_821293A0): which way a trail turns from `a` to `b`
// about the vertical: 0 when they're equal, 1 when the cross product's y is
// above 0, else -1. The product runs on the vector unit, flushing denormals.
int32_t TrailTurnSide(Guest& g, const Vector& a, const Vector& b) {
  if (VectorEqual(&a, &b)) {
    return 0;
  }
  g.ctx.fpscr.enableFlushMode();
  const simde__m128 az_bx = simde_mm_mul_ss(simde_mm_set_ss(a.z), simde_mm_set_ss(b.x));
  const simde__m128 ax_bz = simde_mm_mul_ss(simde_mm_set_ss(a.x), simde_mm_set_ss(b.z));
  const float y = -simde_mm_cvtss_f32(simde_mm_sub_ss(ax_bz, az_bx));
  g.ctx.fpscr.disableFlushModeUnconditional();
  return y > kZero ? 1 : -1;
}


// Vector::AngleBetween (sub_821260E0): the angle between two vectors in
// degrees, acos(a . b / (|a| |b|)), from x, y and z; 0 when either length
// is 0. The lengths and the dot run on the vector unit (flushing denormals),
// the rest in scalar floats. On the original's 144-byte frame.
float VectorAngleBetween(Guest& g, const Vector& a, const Vector& b) {
  guest::StackFrame frame(g.ctx, 144);
  const simde__m128 va = Lanes(a);
  const simde__m128 vb = Lanes(b);
  g.ctx.fpscr.enableFlushMode();
  const float length_a = simde_mm_cvtss_f32(LengthFromSquare(simde_mm_dp_ps(va, va, 0xEF)));
  const float length_b = simde_mm_cvtss_f32(LengthFromSquare(simde_mm_dp_ps(vb, vb, 0xEF)));
  g.ctx.fpscr.disableFlushModeUnconditional();
  if (length_b * length_a == kZero) {
    return kZero;
  }
  g.ctx.fpscr.enableFlushModeUnconditional();
  const float dot = simde_mm_cvtss_f32(simde_mm_dp_ps(va, vb, 0xEF));
  g.ctx.fpscr.disableFlushModeUnconditional();  // The lengths come out the same again.
  g.ctx.f1.f64 = double(dot / (length_b * length_a));
  g.ctx.f1.f64 = crt::ArcCos(g, g.ctx.f1.f64);  // acos
  g.ctx.fpscr.disableFlushMode();
  return float(g.ctx.f1.f64) * kDegreesPerRadian;
}

// Overlay::LayerFor (sub_82126038): the draw layer for an overlay's kind.
uint32_t OverlayLayerFor(uint32_t kind) {
  switch (kind) {
    case 2:
      return 491;
    case 3:
      return 53;
    default:
      return 270;
  }
}

// SpriteList::Draw (sub_82128D10) for native callers: the list recorded
// (sub_821281B0, subtick's wrapper) unless hidden. r3 as it leaves it: the
// list when hidden.
uint32_t SpriteListDraw(Guest& g, uint32_t list, uint32_t pass, uint32_t layer) {
  if (At<SpriteList>(list)->hidden != 0) {
    return list;
  }
  return subtick::PerFrameLogic_RecordSpriteList(g, list, pass, layer);
}

namespace {

// A sprite overlay as the overlays' records read it: a ring of records of
// their own kind from +128 (+104 its capacity) and its texture.
struct SpriteOverlay {
  uint8_t unknown_0[104];
  u32_be capacity;
  u32_be texture_holder;  // Its +0 is the texture.
  uint8_t unknown_112[16];
};
GUEST_OFFSET(SpriteOverlay, capacity, 104);
GUEST_SIZE(SpriteOverlay, 128);

uint32_t OverlayTexture(const SpriteOverlay* overlay) {
  return *reinterpret_cast<u32_be*>(guest::Host(overlay->texture_holder));
}

// The ring's next record after `at`, wrapping after the last.
uint32_t NextInRing(const SpriteOverlay* overlay, uint32_t at, uint32_t record_size) {
  const uint32_t records = AddressOf(overlay) + sizeof(SpriteOverlay);
  const uint32_t last = records + overlay->capacity * record_size - record_size;
  return at == last ? records : at + record_size;
}

// The particles of QuadParticles: a position and the sprite's two texture
// coordinate words.
struct QuadParticle {
  Vector position;
  uint8_t unknown_16[16];
  u32_be texture_coord_1;  // The list's second word.
  u32_be texture_coord_0;  // The list's first word.
  uint8_t unknown_40[8];
};
GUEST_SIZE(QuadParticle, 48);

// A group of particles drawn as quads with the same axes: across the view
// and up from it, sized by +100. The particles run on past the group.
struct QuadParticleGroup {
  Vector right;  // The quads' axes, set by the record.
  Vector up;
  uint8_t unknown_32[48];
  u32_be color[4];  // Every corner's.
  uint8_t unknown_96[4];
  f32_be size;
  uint8_t unknown_104[12];
  i32_be particle_count;
  uint8_t unknown_120[8];
  QuadParticle particles[1];
};
GUEST_OFFSET(QuadParticleGroup, color, 80);
GUEST_OFFSET(QuadParticleGroup, size, 100);
GUEST_OFFSET(QuadParticleGroup, particle_count, 116);
GUEST_SIZE(QuadParticleGroup, 176);

// The sprite overlay sub_8212B588 records (probably a particle effect): a
// ring of 15 groups.
struct QuadParticles {
  SpriteOverlay overlay;
  QuadParticleGroup groups[15];
  i32_be current;  // The first group recorded.
  uint8_t unknown_2772[4];
  i32_be count;
};
GUEST_OFFSET(QuadParticles, current, 2768);
GUEST_OFFSET(QuadParticles, count, 2776);

// Turns `axis` to `size` / its length, in x, y and z (w 0); the length on
// the vector unit (flushing denormals), the division in scalar floats.
simde__m128 ScaleToSize(Guest& g, simde__m128 axis, float size) {
  g.ctx.fpscr.enableFlushModeUnconditional();
  const float length = LaneX(LengthFromSquare(Dot3(axis, axis)));
  g.ctx.fpscr.disableFlushModeUnconditional();
  const float scale = size / length;
  g.ctx.fpscr.enableFlushModeUnconditional();
  return simde_mm_mul_ps(axis, Splat3(scale));
}

// The length of the view direction at `view` on the vector unit.
float ViewLength(Guest& g, uint32_t view) {
  g.ctx.fpscr.enableFlushMode();
  const float length = LaneX(LengthFromSquare(Dot3(LoadLanes(view), LoadLanes(view))));
  g.ctx.fpscr.disableFlushModeUnconditional();
  return length;
}

// A quad's axes (right, then up) turned to face along `view`: right = view
// x (0, 1, 0, 0) and up = right x view, each stored as made, then scaled to
// `size` over its own length.
void FaceView(Guest& g, Vector* axes, uint32_t view, float size) {
  const uint32_t right_at = AddressOf(&axes[0]);
  const uint32_t up_at = AddressOf(&axes[1]);
  // (0, 1, 0, 0), built from 0.0 and 1.0.
  const simde__m128 world_up =
      simde_mm_castsi128_ps(simde_mm_set_epi32(0, int(std::bit_cast<uint32_t>(kOne)), 0, 0));
  g.ctx.fpscr.enableFlushModeUnconditional();
  const simde__m128 right = Cross(LoadLanes(view), world_up);
  StoreLanes(right_at, right);
  const simde__m128 sized_right = ScaleToSize(g, right, size);
  StoreLanes(right_at, sized_right);
  StoreLanes(up_at, Cross(sized_right, LoadLanes(view)));
  StoreLanes(up_at, ScaleToSize(g, LoadLanes(up_at), size));
}

}  // namespace

// sub_8212B588 (a sprite overlay's record; r4 the camera pass index): one
// sprite list on the stack, with the overlay's texture and render mode 1.
// From the current group on, each group's axes are set to face the pass's
// view direction (skipped while that has no length): right = view x (0, 1,
// 0) and up = right x view, each scaled to the group's size over its own
// length. Each particle is a quad around its position (corners position
// -/+ right / 2 - up / 2, then + up), with the group's color and its two
// texture coordinate words; at most 500 sprites. Then the list drawn at the
// pass's layer. Returns r3 as SpriteList::Draw leaves it.
uint32_t QuadParticlesRecord(Guest& g, QuadParticles* particles, uint32_t pass_index) {
  guest::StackFrame frame(g.ctx, 68416);
  const CameraPass* pass = Element<CameraPass>(kCameraPasses, pass_index);
  SpriteList* list = At<SpriteList>(frame.Local(176));
  uint32_t group_address =
      AddressOf(particles->groups) + uint32_t(particles->current) * sizeof(QuadParticleGroup);
  uint32_t sprites = 0;
  ResetSprites(list, SpriteList::kCorners);
  list->texture = OverlayTexture(&particles->overlay);
  list->render_modes[0] = 1;
  list->count = 0;
  for (int32_t i = 0; i < particles->count; i++) {
    QuadParticleGroup* group = At<QuadParticleGroup>(group_address);
    const uint32_t view = AddressOf(&pass->forward);
    if (ViewLength(g, view) != kZero) {
      FaceView(g, &group->right, view, group->size);
    }
    if (group->particle_count > 0) {
      for (int32_t j = 0;;) {
        g.ctx.fpscr.disableFlushMode();
        const QuadParticle* particle = Element<QuadParticle>(AddressOf(group->particles), j);
        const uint32_t k = sprites++;
        const float ux = group->up.x, uy = group->up.y, uz = group->up.z;
        const float half_rx = group->right.x * kHalf;
        const float half_ry = group->right.y * kHalf;
        const float half_rz = group->right.z * kHalf;
        const float half_ux = ux * kHalf;
        const float half_uy = uy * kHalf;
        const float half_uz = uz * kHalf;
        const float px = particle->position.x, py = particle->position.y, pz = particle->position.z;
        const float left_x = px - half_rx;
        const float right_x = half_rx + px;
        const float left_y = py - half_ry;
        const float right_y = half_ry + py;
        const float left_z = pz - half_rz;
        const float right_z = half_rz + pz;
        const float x0 = left_x - half_ux;
        const float y0 = left_y - half_uy;
        const float z0 = left_z - half_uz;
        const float x1 = right_x - half_ux;
        const float y1 = right_y - half_uy;
        const float z1 = right_z - half_uz;
        const float x2 = ux + x0;
        const float y2 = uy + y0;
        const float z2 = uz + z0;
        const float x3 = ux + x1;
        const float y3 = uy + y1;
        const float z3 = uz + z1;
        Vector* corner = &list->corners[4 * k];
        corner[0] = Vector{x0, y0, z0, kOne};
        corner[1] = Vector{x1, y1, z1, kOne};
        corner[2] = Vector{x2, y2, z2, kOne};
        corner[3] = Vector{x3, y3, z3, kOne};
        for (uint32_t c = 0; c < 4; c++) {
          for (uint32_t w = 0; w < 4; w++) {
            list->colors[4 * k + c][w] = uint32_t(group->color[w]);
          }
        }
        list->texture_coords[0][k] = uint32_t(particle->texture_coord_0);
        list->texture_coords[1][k] = uint32_t(particle->texture_coord_1);
        if (sprites > 499) {
          break;
        }
        if (++j >= group->particle_count) {
          break;
        }
      }
    }
    if (sprites > 499) {
      break;
    }
    group_address = NextInRing(&particles->overlay, group_address, sizeof(QuadParticleGroup));
  }
  list->count = sprites;
  return SpriteListDraw(g, frame.Local(176), AddressOf(pass), OverlayLayerFor(pass_index));
}

namespace {

// A single sprite (Sprite::Reset, Sprite::Draw): a sprite list's head with
// one quad, its colors, texture coordinates and texture.
struct Sprite {
  Matrix matrix;
  u32_be hidden;
  u32_be render_modes[2];
  uint8_t unknown_76[4];
  Vector corners[4];
  u32_be colors[4][4];  // Four words a corner.
  f32_be u0, v0, u1, v1;
  u32_be texture;
};
GUEST_OFFSET(Sprite, corners, 80);
GUEST_OFFSET(Sprite, colors, 144);
GUEST_OFFSET(Sprite, u0, 208);
GUEST_OFFSET(Sprite, texture, 224);

// Sprite::Draw (sub_82128CF8): the world-space recorder (wrapped by subtick)
// unless the sprite is hidden. Returns what the recorder leaves in r3 (the
// sprite when hidden).
uint32_t DrawSprite(Guest& g, Sprite* sprite, uint32_t pass, uint32_t layer) {
  if (int32_t(uint32_t(sprite->hidden)) != 0) {
    return AddressOf(sprite);
  }
  return subtick::PerFrameLogic_RecordSprite(g, AddressOf(sprite), pass, layer);  // Sprite::Record
}

// The quad sub_8211EDD8 records, at its overlay's +144.
struct FacingQuad {
  Vector right;  // The quad's axes, set by the record.
  Vector up;
  uint8_t unknown_32[16];
  Vector position;
  uint8_t unknown_64[16];
  u32_be color[4];  // Every corner's.
  u32_be visible;
  f32_be size;
  uint8_t unknown_104[8];
  u32_be texture_index;  // In the overlay's texture holders.
  u32_be flip;           // 1 flips u, 2 both, 3 v; others neither.
};
GUEST_OFFSET(FacingQuad, position, 48);
GUEST_OFFSET(FacingQuad, color, 80);
GUEST_OFFSET(FacingQuad, visible, 96);
GUEST_OFFSET(FacingQuad, texture_index, 112);

// The overlay sub_8211EDD8 records: texture holders from +104 (their +0 the
// texture) and the quad.
struct FacingQuadOverlay {
  uint8_t unknown_0[104];
  u32_be texture_holders[10];
  FacingQuad quad;
};
GUEST_OFFSET(FacingQuadOverlay, quad, 144);

}  // namespace

// sub_8211EDD8 (an overlay's record; r4 the camera pass index): its quad,
// when visible and not behind the pass's eye (its offset from the eye along
// the view direction not below 0), as one sprite facing the view (the axes
// as the particles' quads', kept while the view has no length): corners
// position -/+ right / 2 - up / 2, then + up; the quad's color, texture and
// flips, render mode 2; drawn at the pass's layer (Sprite::Draw). Returns
// r3 as Sprite::Draw leaves it, or the overlay.
uint32_t FacingQuadRecord(Guest& g, FacingQuadOverlay* overlay, uint32_t pass_index) {
  guest::StackFrame frame(g.ctx, 432);
  FacingQuad* quad = &overlay->quad;
  if (quad->visible == 0) {
    return AddressOf(overlay);
  }
  const CameraPass* pass = Element<CameraPass>(kCameraPasses, pass_index);
  const uint32_t view = AddressOf(&pass->forward);
  g.ctx.fpscr.disableFlushMode();
  const float dx = quad->position.x - pass->eye.x;
  const float dy = quad->position.y - pass->eye.y;
  const float dz = quad->position.z - pass->eye.z;
  const simde__m128 offset = simde_mm_castsi128_ps(simde_mm_set_epi32(
      int(std::bit_cast<uint32_t>(dx)), int(std::bit_cast<uint32_t>(dy)),
      int(std::bit_cast<uint32_t>(dz)), int(std::bit_cast<uint32_t>(kOne))));
  g.ctx.fpscr.enableFlushMode();
  const float ahead = LaneX(Dot3(offset, LoadLanes(view)));
  g.ctx.fpscr.disableFlushModeUnconditional();
  if (ahead < kZero) {
    return AddressOf(overlay);
  }
  if (ViewLength(g, view) != kZero) {
    FaceView(g, &quad->right, view, quad->size);
  }
  Sprite* sprite = At<Sprite>(frame.Local(112));
  ResetSprites(At<SpriteList>(AddressOf(sprite)), 4);
  const uint32_t holder = *Element<u32_be>(AddressOf(overlay->texture_holders), quad->texture_index);
  sprite->texture = *reinterpret_cast<u32_be*>(guest::Host(holder));
  sprite->render_modes[0] = 2;
  const uint32_t flip = quad->flip;
  const bool flip_u = flip == 1 || flip == 2;
  const bool flip_v = flip == 2 || flip == 3;
  sprite->u0 = flip_u ? kOne : kZero;
  sprite->u1 = flip_u ? kZero : kOne;
  sprite->v0 = flip_v ? kOne : kZero;
  sprite->v1 = flip_v ? kZero : kOne;
  g.ctx.fpscr.disableFlushMode();
  const float px = quad->position.x, py = quad->position.y, pz = quad->position.z;
  const float ux = quad->up.x, uy = quad->up.y, uz = quad->up.z;
  const float half_rx = quad->right.x * kHalf;
  const float half_ry = quad->right.y * kHalf;
  const float half_rz = quad->right.z * kHalf;
  const float half_ux = ux * kHalf;
  const float half_uy = uy * kHalf;
  const float half_uz = uz * kHalf;
  const float left_x = px - half_rx;
  const float right_x = px + half_rx;
  const float left_y = py - half_ry;
  const float right_y = py + half_ry;
  const float left_z = pz - half_rz;
  const float right_z = pz + half_rz;
  const float x0 = left_x - half_ux;
  const float y0 = left_y - half_uy;
  const float z0 = left_z - half_uz;
  const float x1 = right_x - half_ux;
  const float y1 = right_y - half_uy;
  const float z1 = right_z - half_uz;
  const float x2 = x0 + ux;
  const float y2 = uy + y0;
  const float z2 = uz + z0;
  const float x3 = ux + x1;
  const float y3 = uy + y1;
  const float z3 = uz + z1;
  sprite->corners[0] = Vector{x0, y0, z0, kOne};
  sprite->corners[1] = Vector{x1, y1, z1, kOne};
  sprite->corners[2] = Vector{x2, y2, z2, kOne};
  sprite->corners[3] = Vector{x3, y3, z3, kOne};
  for (uint32_t c = 0; c < 4; c++) {
    for (uint32_t w = 0; w < 4; w++) {
      sprite->colors[c][w] = uint32_t(quad->color[w]);
    }
  }
  const uint32_t layer = OverlayLayerFor(pass_index);
  return DrawSprite(g, sprite, AddressOf(pass), layer);
}

namespace {

// A particle of an emitter: a position, its sprite's two texture coordinate
// words and whether it's alive.
struct EmitterParticle {
  Vector position;
  uint8_t unknown_16[16];
  u32_be texture_coord_1;  // The list's second word.
  u32_be texture_coord_0;  // The list's first word.
  u32_be alive;
  uint8_t unknown_44[4];
};
GUEST_SIZE(EmitterParticle, 48);

// An emitter (720 bytes): its particles' axes, color and size, and the
// particles from +240.
struct Emitter {
  Vector right;  // The quads' axes, set by the record.
  Vector up;
  uint8_t unknown_32[48];
  u32_be color[4];  // Every corner's.
  u32_be visible;
  f32_be size;
  uint8_t unknown_104[12];
  f32_be growth;  // The capped size is (growth + 1) x scale x 0.45.
  uint8_t unknown_120[4];
  f32_be scale;
  i32_be particle_count;
  uint8_t unknown_132[108];
  EmitterParticle particles[10];
};
GUEST_OFFSET(Emitter, color, 80);
GUEST_OFFSET(Emitter, visible, 96);
GUEST_OFFSET(Emitter, growth, 116);
GUEST_OFFSET(Emitter, scale, 124);
GUEST_OFFSET(Emitter, particle_count, 128);
GUEST_OFFSET(Emitter, particles, 240);
GUEST_SIZE(Emitter, 720);

// The sprite overlay sub_8212A780 records (probably a particle effect): a
// ring of 45 emitters.
struct ParticleEmitters {
  SpriteOverlay overlay;
  Emitter emitters[45];
  i32_be current;  // The first emitter recorded.
  uint8_t unknown_32532[4];
  i32_be count;
  uint8_t unknown_32540[84];
  i32_be size_mode;  // 2: sizes capped (but in pass 3).
};
GUEST_OFFSET(ParticleEmitters, current, 32528);
GUEST_OFFSET(ParticleEmitters, count, 32536);
GUEST_OFFSET(ParticleEmitters, size_mode, 32624);

constexpr float kEmitterSizeScale = 0.45f;  // 0x82002CF4

}  // namespace

// sub_8212A780 (a sprite overlay's record; r4 the camera pass index): one
// sprite list on the stack, with the overlay's texture and render mode 1.
// From the current emitter on, each visible one's axes face the pass's view
// as the particles' quads' do, sized by its size (or, in size mode 2 but in
// pass 3, (growth + 1) x scale x 0.45 when that's smaller). Each live
// particle not behind the eye is a quad from its position (corners position
// -/+ right / 2, then + up), with the emitter's color and its two texture
// coordinate words; at most 500 sprites. Then the list drawn at the pass's
// layer. Returns r3 as SpriteList::Draw leaves it.
uint32_t ParticleEmittersRecord(Guest& g, ParticleEmitters* emitters, uint32_t pass_index) {
  guest::StackFrame frame(g.ctx, 68400);
  const CameraPass* pass = Element<CameraPass>(kCameraPasses, pass_index);
  SpriteList* list = At<SpriteList>(frame.Local(208));
  uint32_t emitter_address =
      AddressOf(emitters->emitters) + uint32_t(emitters->current) * sizeof(Emitter);
  uint32_t sprites = 0;
  ResetSprites(list, SpriteList::kCorners);
  list->texture = OverlayTexture(&emitters->overlay);
  list->render_modes[0] = 1;
  list->count = 0;
  for (int32_t i = 0; i < emitters->count; i++) {
    Emitter* emitter = At<Emitter>(emitter_address);
    if (emitter->visible != 0) {
      g.ctx.fpscr.disableFlushMode();
      const float scale = emitter->scale;
      const float grown = float(std::fma(double(float(emitter->growth)), double(scale), double(scale)));
      const float capped = grown * kEmitterSizeScale;
      float size = emitter->size;
      if (emitters->size_mode == 2 && pass_index != 3 && capped < size) {
        size = capped;
      }
      const uint32_t view = AddressOf(&pass->forward);
      if (ViewLength(g, view) != kZero) {
        FaceView(g, &emitter->right, view, size);
      }
      if (emitter->particle_count > 0) {
        const simde__m128 view_lanes = LoadLanes(view);
        const float eye_x = pass->eye.x, eye_y = pass->eye.y, eye_z = pass->eye.z;
        for (int32_t j = 0; j < emitter->particle_count; j++) {
          const EmitterParticle* particle = Element<EmitterParticle>(AddressOf(emitter->particles), j);
          const float px = particle->position.x, py = particle->position.y, pz = particle->position.z;
          g.ctx.fpscr.disableFlushMode();
          const float dx = px - eye_x;
          const float dy = py - eye_y;
          const float dz = pz - eye_z;
          const simde__m128 offset = simde_mm_castsi128_ps(simde_mm_set_epi32(
              int(std::bit_cast<uint32_t>(dx)), int(std::bit_cast<uint32_t>(dy)),
              int(std::bit_cast<uint32_t>(dz)), int(std::bit_cast<uint32_t>(kOne))));
          g.ctx.fpscr.enableFlushModeUnconditional();
          const float ahead = LaneX(Dot3(offset, view_lanes));
          g.ctx.fpscr.disableFlushModeUnconditional();
          if (ahead < kZero || particle->alive == 0) {
            continue;
          }
          const uint32_t k = sprites++;
          const float half_rx = emitter->right.x * kHalf;
          const float half_ry = emitter->right.y * kHalf;
          const float half_rz = emitter->right.z * kHalf;
          const float ux = emitter->up.x, uy = emitter->up.y, uz = emitter->up.z;
          const float x0 = px - half_rx;
          const float y0 = py - half_ry;
          const float z0 = pz - half_rz;
          const float x1 = half_rx + px;
          const float y1 = half_ry + py;
          const float z1 = half_rz + pz;
          const float x2 = ux + x0;
          const float y2 = uy + y0;
          const float z2 = uz + z0;
          const float x3 = x1 + ux;
          const float y3 = uy + y1;
          const float z3 = uz + z1;
          Vector* corner = &list->corners[4 * k];
          corner[0] = Vector{x0, y0, z0, kOne};
          corner[1] = Vector{x1, y1, z1, kOne};
          corner[2] = Vector{x2, y2, z2, kOne};
          corner[3] = Vector{x3, y3, z3, kOne};
          for (uint32_t c = 0; c < 4; c++) {
            for (uint32_t w = 0; w < 4; w++) {
              list->colors[4 * k + c][w] = uint32_t(emitter->color[w]);
            }
          }
          list->texture_coords[0][k] = uint32_t(particle->texture_coord_0);
          list->texture_coords[1][k] = uint32_t(particle->texture_coord_1);
          if (sprites > 499) {
            break;
          }
        }
      }
      if (sprites > 499) {
        break;
      }
    }
    emitter_address = NextInRing(&emitters->overlay, emitter_address, sizeof(Emitter));
  }
  list->count = sprites;
  return SpriteListDraw(g, frame.Local(208), AddressOf(pass), OverlayLayerFor(pass_index));
}

namespace {

using base::QuietNaN;

// A streak of sub_8212CDE8's (144 bytes): kind 0 a quad facing the view
// around its first point, 1 and 2 a quad from its two points, others the
// previous sprite's corners again.
struct Streak {
  Vector right;  // The axes, set by the record.
  Vector up;
  uint8_t unknown_32[16];
  Vector from;  // w kept as the first corner's.
  Vector to;    // w kept as the third corner's.
  u32_be color[4];  // Every corner's.
  u32_be visible;
  f32_be size;
  uint8_t unknown_104[24];
  u32_be kind;
  u32_be glow_texture_coord;  // The glow sprites' second texture word.
  uint8_t unknown_136[8];
};
GUEST_OFFSET(Streak, from, 48);
GUEST_OFFSET(Streak, color, 80);
GUEST_OFFSET(Streak, visible, 96);
GUEST_OFFSET(Streak, kind, 128);
GUEST_SIZE(Streak, 144);

// The sprite overlay sub_8212CDE8 records: a ring of 200 streaks, then a
// glow: 30 points around a base point.
struct Streaks {
  SpriteOverlay overlay;
  Streak streaks[200];
  i32_be current;  // The first streak recorded.
  uint8_t unknown_28932[4];
  i32_be count;
  uint8_t unknown_28940[20];
  u32_be glow;  // The glow drawn while set.
  uint8_t unknown_28964[12];
  Vector glow_base;
  Vector glow_points[30];  // Offsets from the base (x, y, z).
};
GUEST_OFFSET(Streaks, current, 28928);
GUEST_OFFSET(Streaks, count, 28936);
GUEST_OFFSET(Streaks, glow, 28960);
GUEST_OFFSET(Streaks, glow_base, 28976);
GUEST_OFFSET(Streaks, glow_points, 28992);

// One sprite's four corners as the record works them out.
struct Corners {
  float x[4], y[4], z[4];
  float w0, w2;  // The first and third corners' w; the others' are 1.0.
};

void StoreSprite(SpriteList* list, uint32_t k, const Corners& c) {
  list->corners[4 * k + 0] = Vector{c.x[0], c.y[0], c.z[0], c.w0};
  list->corners[4 * k + 1] = Vector{c.x[1], c.y[1], c.z[1], kOne};
  list->corners[4 * k + 2] = Vector{c.x[2], c.y[2], c.z[2], c.w2};
  list->corners[4 * k + 3] = Vector{c.x[3], c.y[3], c.z[3], kOne};
}

}  // namespace

// sub_8212CDE8 (a sprite overlay's record; r4 the camera pass index): its
// streaks in one sprite list (render mode 2, texture coordinate words 4 and
// 0), from the current one on, at most 500. A visible streak's axes face
// the pass's view as the particles' quads' do; kind 0 is a quad around its
// first point (corners from - right / 2 - up / 2, then + up), kinds 1 and 2
// the quad from, from + up, to, to + right, other kinds repeat the corners
// before (zeros, w 1.0, at first; kind 0 keeps the first and third corners'
// w from before too). The list drawn at the pass's layer. With the glow on
// and any streaks, a second list (render mode 4): 30 quads from the glow's
// base (the base; it plus half the current streak's right; it plus the
// point; then half the right again), colors white and (255, 200, 200, 150), texture
// words 4 and the current streak's word, drawn the same way. Returns r3 as
// the last SpriteList::Draw leaves it.
uint32_t StreaksRecord(Guest& g, Streaks* streaks, uint32_t pass_index) {
  guest::StackFrame frame(g.ctx, 136528);
  const CameraPass* pass = Element<CameraPass>(kCameraPasses, pass_index);
  SpriteList* list = At<SpriteList>(frame.Local(176));
  const uint32_t first =
      AddressOf(streaks->streaks) + uint32_t(streaks->current) * sizeof(Streak);
  uint32_t streak_address = first;
  uint32_t sprites = 0;
  ResetSprites(list, SpriteList::kCorners);
  list->count = 0;
  list->texture = OverlayTexture(&streaks->overlay);
  list->render_modes[0] = 2;
  Corners c = {{kZero, kZero, kZero, kZero}, {kZero, kZero, kZero, kZero},
               {kZero, kZero, kZero, kZero}, kOne, kOne};
  for (int32_t i = 0; i < streaks->count; i++) {
    Streak* streak = At<Streak>(streak_address);
    if (streak->visible != 0) {
      const uint32_t view = AddressOf(&pass->forward);
      if (ViewLength(g, view) != kZero) {
        FaceView(g, &streak->right, view, streak->size);
      }
      g.ctx.fpscr.disableFlushMode();
      const uint32_t kind = streak->kind;
      if (kind == 1 || kind == 2) {
        c.x[1] = streak->up.x + streak->from.x;
        c.y[1] = streak->from.y + streak->up.y;
        c.z[1] = streak->from.z + streak->up.z;
        c.x[3] = streak->right.x + streak->to.x;
        c.y[3] = streak->to.y + streak->right.y;
        c.z[3] = streak->to.z + streak->right.z;
        c.x[0] = QuietNaN(streak->from.x);
        c.y[0] = QuietNaN(streak->from.y);
        c.z[0] = QuietNaN(streak->from.z);
        c.w0 = QuietNaN(streak->from.w);
        c.x[2] = QuietNaN(streak->to.x);
        c.y[2] = QuietNaN(streak->to.y);
        c.z[2] = QuietNaN(streak->to.z);
        c.w2 = QuietNaN(streak->to.w);
      } else if (kind == 0) {
        const float half_rx = streak->right.x * kHalf;
        const float half_ry = streak->right.y * kHalf;
        const float half_rz = streak->right.z * kHalf;
        const float ux = streak->up.x, uy = streak->up.y, uz = streak->up.z;
        const float half_ux = ux * kHalf;
        const float half_uy = uy * kHalf;
        const float half_uz = uz * kHalf;
        const float px = streak->from.x, py = streak->from.y, pz = streak->from.z;
        const float left_x = px - half_rx;
        const float right_x = half_rx + px;
        const float left_y = py - half_ry;
        const float right_y = py + half_ry;
        const float left_z = pz - half_rz;
        const float right_z = pz + half_rz;
        c.x[0] = left_x - half_ux;
        c.y[0] = left_y - half_uy;
        c.z[0] = left_z - half_uz;
        c.x[1] = right_x - half_ux;
        c.y[1] = right_y - half_uy;
        c.z[1] = right_z - half_uz;
        c.x[2] = c.x[0] + ux;
        c.y[2] = uy + c.y[0];
        c.z[2] = uz + c.z[0];
        c.x[3] = c.x[1] + ux;
        c.y[3] = uy + c.y[1];
        c.z[3] = uz + c.z[1];
      }
      const uint32_t k = sprites++;
      StoreSprite(list, k, c);
      for (uint32_t corner = 0; corner < 4; corner++) {
        for (uint32_t w = 0; w < 4; w++) {
          list->colors[4 * k + corner][w] = uint32_t(streak->color[w]);
        }
      }
      list->texture_coords[0][k] = 4;
      list->texture_coords[1][k] = 0;
      if (sprites > 499) {
        break;
      }
    }
    streak_address = NextInRing(&streaks->overlay, streak_address, sizeof(Streak));
  }
  list->count = sprites;
  uint32_t result = SpriteListDraw(g, frame.Local(176), AddressOf(pass), OverlayLayerFor(pass_index));
  if (streaks->glow == 0 || streaks->count <= 0) {
    return result;
  }
  SpriteList* glow = At<SpriteList>(frame.Local(68272));
  const Streak* current = At<Streak>(first);
  ResetSprites(glow, SpriteList::kCorners);
  const uint32_t texture = OverlayTexture(&streaks->overlay);
  g.ctx.fpscr.disableFlushMode();
  const float base_x = streaks->glow_base.x, base_y = streaks->glow_base.y, base_z = streaks->glow_base.z;
  glow->render_modes[0] = 4;
  glow->count = 0;
  glow->texture = texture;
  uint32_t glows = 0;
  for (uint32_t i = 0; i < 30; i++) {
    const uint32_t k = glows++;
    const float half_rx = current->right.x * kHalf;
    const float half_ry = current->right.y * kHalf;
    const float half_rz = current->right.z * kHalf;
    const Vector& point = streaks->glow_points[i];
    const float x1 = base_x + half_rx;
    const float y1 = base_y + half_ry;
    const float z1 = base_z + half_rz;
    const float x2 = point.x + streaks->glow_base.x;
    const float y2 = point.y + streaks->glow_base.y;
    const float z2 = streaks->glow_base.z + point.z;
    Vector* corner = &glow->corners[4 * k];
    corner[0] = streaks->glow_base;
    corner[1] = Vector{x1, y1, z1, kOne};
    corner[2] = Vector{x2, y2, z2, kOne};
    corner[3] = Vector{half_rx + x1, half_ry + y1, half_rz + z1, kOne};
    constexpr uint32_t kGlowColors[4][4] = {
        {255, 255, 255, 255}, {255, 255, 255, 255}, {255, 200, 200, 150}, {255, 200, 200, 150}};
    for (uint32_t n = 0; n < 4; n++) {
      for (uint32_t w = 0; w < 4; w++) {
        glow->colors[4 * k + n][w] = kGlowColors[n][w];
      }
    }
    glow->texture_coords[0][k] = 4;
    glow->texture_coords[1][k] = uint32_t(current->glow_texture_coord);
    if (glows > 499) {
      break;
    }
  }
  glow->count = glows;
  return SpriteListDraw(g, frame.Local(68272), AddressOf(pass), OverlayLayerFor(pass_index));
}

namespace {

// --- The world sprites' records (Sprite::Record, SpriteList::Record) ---

// The overlays' record targets: [0] the render queue, [1] the command list.
constexpr uint32_t kRecordTargets = 0x826B5A3C;

CommandList* RecordList() { return At<CommandList>(*Element<u32_be>(kRecordTargets, 1)); }

// A command's first slot: the command, its payload's slot count, the argument.
void ChunkCommand(Guest& g, uint32_t command, uint32_t count, uint32_t argument) {
  Command* slot = At<Command>(CommandListTake(g, RecordList(), 1));
  slot->command = command;
  slot->count = count;
  slot->argument = argument;
}

// A payload slot: a render state (or sampler) and its value.
void ChunkState(Guest& g, uint32_t state, uint32_t value) {
  Command* slot = At<Command>(CommandListTake(g, RecordList(), 1));
  slot->command = state;
  slot->count = value;
}

// A corner's four color words (r, g, b, a) packed as the vertex's ARGB.
uint32_t PackColor(const u32_be color[4]) {
  return (uint32_t(color[3]) << 24) | ((uint32_t(color[0]) & 0xFF) << 16) |
         ((uint32_t(color[1]) & 0xFF) << 8) | (uint32_t(color[2]) & 0xFF);
}

// The chunk's head: the texture on sampler 0, six render states (the
// second render mode picks the 56 state: 0, 2 or 6, none past 2; the first
// picks 72 and 76, mode 0 setting them twice), the transforms' set-up and
// the sprite's matrix times the pass's view-projection. Returns the chunk;
// `transform` gets the matrix's slot.
CommandChunkHeader* BeginWorldSprites(Guest& g, const Matrix* matrix, const u32_be render_modes[2],
                                      uint32_t texture, const CameraPass* pass,
                                      Matrix** transform) {
  CommandListOpenChunk(g, RecordList());
  CommandChunkHeader* chunk = At<CommandChunkHeader>(CommandListTake(g, RecordList(), 1));
  chunk->kind = 5;
  chunk->link = 0;
  ChunkCommand(g, 4, 1, 0);  // The texture on sampler 0.
  ChunkState(g, 0, texture);
  ChunkCommand(g, 1, 6, 0);  // Six render states.
  ChunkState(g, 96, 0);
  ChunkState(g, 60, 1);
  ChunkState(g, 48, 0);
  switch (uint32_t(render_modes[1])) {
    case 0:
      ChunkState(g, 56, 0);
      break;
    case 1:
      ChunkState(g, 56, 2);
      break;
    case 2:
      ChunkState(g, 56, 6);
      break;
    default:
      break;
  }
  switch (uint32_t(render_modes[0])) {
    case 0:
      ChunkState(g, 72, 1);
      ChunkState(g, 76, 0);
      ChunkState(g, 72, 6);
      ChunkState(g, 76, 7);
      break;
    case 1:
    case 3:
      ChunkState(g, 72, 6);
      ChunkState(g, 76, 7);
      break;
    case 4:
      ChunkState(g, 72, 1);
      ChunkState(g, 76, 1);
      break;
    default:
      ChunkState(g, 72, 6);
      ChunkState(g, 76, 1);
      break;
  }
  ChunkCommand(g, 2, 2, 0);
  ChunkCommand(g, 0, 20, 1);
  ChunkCommand(g, 0, 16, 1);
  ChunkCommand(g, 7, 4, 0x10004);
  *transform = At<Matrix>(CommandListTakeBytes(g, RecordList(), 64, false));
  MatrixMultiply(g, *transform, matrix, &pass->view_projection);
  return chunk;
}

// One quad: four vertices (a strip) from the corners, their colors and the
// texture rectangle, and its draw.
void PutWorldQuad(Guest& g, const Vector corners[4], const u32_be (*colors)[4], float u_left,
                  float u_right, float v_top, float v_bottom) {
  ChunkCommand(g, 13, 1, 0);
  ChunkCommand(g, 6, 0, 2);
  ChunkCommand(g, 5, 4, 0);  // Four vertices follow.
  PrimitiveVertex* vertices = At<PrimitiveVertex>(CommandListTakeVertices(g, RecordList(), 4, false));
  const float u[4] = {u_left, u_right, u_left, u_right};
  const float v[4] = {v_top, v_top, v_bottom, v_bottom};
  for (int i = 0; i < 4; i++) {
    vertices[i].x = QuietNaN(corners[i].x);
    vertices[i].y = QuietNaN(corners[i].y);
    vertices[i].z = QuietNaN(corners[i].z);
    vertices[i].color = PackColor(colors[i]);
    vertices[i].u = u[i];
    vertices[i].v = v[i];
  }
  ChunkCommand(g, 15, 1, 0);
  CommandListTake(g, RecordList(), 1);  // Its payload slot, left as it is.
}

// The chunk's end, closed and handed to the queue at `layer`, sorted by the
// transformed matrix's depth. Returns what the queue's submit leaves in r3.
uint32_t EndWorldSprites(Guest& g, CommandChunkHeader* chunk, const Matrix* transform,
                         uint32_t layer) {
  ChunkCommand(g, 36, 0, 0);  // The end.
  ChunkCommand(g, 1, 1, 0);
  ChunkState(g, 48, 1);
  CommandListCloseChunk(RecordList());
  g.ctx.f1.f64 = -double(float(transform->position.z));  // The sort depth.
  return g.CallVirtual(At<u32_be>(*Element<u32_be>(kRecordTargets, 0)), RenderQueueSlots::kSubmit,
                       chunk, layer);
}

// A list sprite's texture rectangle by its two texture coordinate words: the
// second picks the quarter (0 the top left, 1 the top right, 2 the bottom
// left), the first's bits flip it (1 across, 2 down); past 3 in either, the
// whole texture.
void ListTextureRect(uint32_t quarter, uint32_t flips, float* u_left, float* u_right,
                     float* v_top, float* v_bottom) {
  if (quarter > 2 || flips > 3) {
    *u_left = kZero;
    *u_right = kOne;
    *v_top = kZero;
    *v_bottom = kOne;
    return;
  }
  const float u_low = quarter == 1 ? kHalf : kZero;
  const float u_high = quarter == 1 ? kOne : kHalf;
  const float v_low = quarter == 2 ? kHalf : kZero;
  const float v_high = quarter == 2 ? kOne : kHalf;
  const bool flip_u = (flips & 1) != 0;
  const bool flip_v = (flips & 2) != 0;
  *u_left = flip_u ? u_high : u_low;
  *u_right = flip_u ? u_low : u_high;
  *v_top = flip_v ? v_high : v_low;
  *v_bottom = flip_v ? v_low : v_high;
}

// A sprite list's quads in one draw (sprite_lists_one_draw): one triangle
// list of the same vertices, each quad's two triangles as the strip makes
// them ((0, 1, 2), then the odd triangle (1, 3, 2): its winding and first
// vertex as the strip gives them), in the quads' order. Same output as a
// strip draw per quad (blending and depth go primitive by primitive in
// order); the drawer's states are set once where each quad set them again.
void PutWorldQuadList(Guest& g, const SpriteList* list, uint32_t count) {
  constexpr uint32_t kTriangleList = 4;
  constexpr uint32_t kOrder[6] = {0, 1, 2, 1, 3, 2};
  ChunkCommand(g, 13, 1, 0);
  ChunkCommand(g, kTriangleList, 0, 2);  // 13's item: the type, vertex shader 0, pixel shader 2.
  ChunkCommand(g, 5, 6 * count, 0);       // The vertices follow.
  PrimitiveVertex* vertices =
      At<PrimitiveVertex>(CommandListTakeVertices(g, RecordList(), 6 * count, false));
  for (uint32_t k = 0; k < count; k++) {
    float u_left, u_right, v_top, v_bottom;
    ListTextureRect(list->texture_coords[1][k], list->texture_coords[0][k], &u_left, &u_right,
                    &v_top, &v_bottom);
    const Vector* corners = &list->corners[4 * k];
    const u32_be(*colors)[4] = &list->colors[4 * k];
    const float u[4] = {u_left, u_right, u_left, u_right};
    const float v[4] = {v_top, v_top, v_bottom, v_bottom};
    PrimitiveVertex quad[4];
    for (int i = 0; i < 4; i++) {
      quad[i].x = QuietNaN(corners[i].x);
      quad[i].y = QuietNaN(corners[i].y);
      quad[i].z = QuietNaN(corners[i].z);
      quad[i].color = PackColor(colors[i]);
      quad[i].u = u[i];
      quad[i].v = v[i];
    }
    for (uint32_t i = 0; i < 6; i++) {
      vertices[6 * k + i] = quad[kOrder[i]];
    }
  }
  ChunkCommand(g, 15, 1, 0);
  CommandListTake(g, RecordList(), 1);  // Its payload slot, left as it is.
}

}  // namespace

// Sprite::Record (sub_82127C08; subtick wraps it): the sprite as one quad in
// a chunk on the overlays' command list (its matrix through the pass's view
// and projection), handed to the queue at `layer`. Returns r3 as the
// queue's submit leaves it.
uint32_t SpriteRecord(Guest& g, const Sprite* sprite, const CameraPass* pass, uint32_t layer) {
  guest::StackFrame frame(g.ctx, 272);
  Matrix* transform = nullptr;
  CommandChunkHeader* chunk =
      BeginWorldSprites(g, &sprite->matrix, sprite->render_modes, sprite->texture, pass, &transform);
  PutWorldQuad(g, sprite->corners, sprite->colors, QuietNaN(sprite->u0), QuietNaN(sprite->u1),
               QuietNaN(sprite->v0), QuietNaN(sprite->v1));
  return EndWorldSprites(g, chunk, transform, layer);
}

// SpriteList::Record (sub_821281B0; subtick wraps it): the list's sprites
// (at most 500) as quads in one chunk, each's texture rectangle by its two
// texture coordinate words. Returns r3 as the queue's submit leaves it.
uint32_t SpriteListRecord(Guest& g, const SpriteList* list, const CameraPass* pass,
                          uint32_t layer) {
  guest::StackFrame frame(g.ctx, 368);
  uint32_t count = list->count;
  if (count > SpriteList::kSprites) {
    count = SpriteList::kSprites;
  }
  Matrix* transform = nullptr;
  CommandChunkHeader* chunk =
      BeginWorldSprites(g, &list->matrix, list->render_modes, list->texture, pass, &transform);
  // One draw for the list; a draw per sprite (the original's) under tick
  // replay, whose kept frames match the sprites' draws and corners as the
  // original records them.
  if (count != 0 && SBX_GET(sprite_lists_one_draw) &&
      subtick::TickReplay_Mode() == subtick::TickReplayMode::kOff) {
    PutWorldQuadList(g, list, count);
    return EndWorldSprites(g, chunk, transform, layer);
  }
  for (uint32_t k = 0; k < count; k++) {
    float u_left, u_right, v_top, v_bottom;
    ListTextureRect(list->texture_coords[1][k], list->texture_coords[0][k], &u_left, &u_right,
                    &v_top, &v_bottom);
    PutWorldQuad(g, &list->corners[4 * k], &list->colors[4 * k], u_left, u_right, v_top, v_bottom);
  }
  return EndWorldSprites(g, chunk, transform, layer);
}

}  // namespace game

using namespace game;

#define SBX_SPRITES_FALLBACK(name)    \
  GUEST_FUNC_PROLOGUE();              \
  [[maybe_unused]] Guest g(ctx, base);

// Sprite::Reset
void game::SpriteReset(uint32_t sprite) { ResetSprites(At<SpriteList>(sprite), 4); }

extern "C" GUEST_FUNC(sub_8211ED20) {
  SBX_SPRITES_FALLBACK(sub_8211ED20)
  SpriteReset(ctx.r3.u32);
}

// SpriteList::Reset
void game::SpriteListReset(uint32_t list) {
  ResetSprites(At<SpriteList>(list), SpriteList::kCorners);
}

extern "C" GUEST_FUNC(sub_82129320) {
  SBX_SPRITES_FALLBACK(sub_82129320)
  SpriteListReset(ctx.r3.u32);
}

// Trail::TurnSide: r3-r4 and r5-r6 the two vectors, two floats a register
// (the first in the high word).
extern "C" GUEST_FUNC(sub_821293A0) {
  SBX_SPRITES_FALLBACK(sub_821293A0)
  const auto vector = [](uint64_t xy, uint64_t zw) {
    return Vector{std::bit_cast<float>(uint32_t(xy >> 32)), std::bit_cast<float>(uint32_t(xy)),
                  std::bit_cast<float>(uint32_t(zw >> 32)), std::bit_cast<float>(uint32_t(zw))};
  };
  ctx.r3.s64 = TrailTurnSide(g, vector(ctx.r3.u64, ctx.r4.u64), vector(ctx.r5.u64, ctx.r6.u64));
}

// Vector::AngleBetween: r4-r5 and r6-r7 the two vectors, two floats a
// register; the original stores them in the caller's parameter words and
// loads them from there as vectors (from 16-byte boundaries). Returns f1.
extern "C" GUEST_FUNC(sub_821260E0) {
  SBX_SPRITES_FALLBACK(sub_821260E0)
  const uint32_t words = ctx.r1.u32 + 32;
  const uint64_t registers[] = {ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64};
  for (uint32_t i = 0; i < 4; i++) {
    *At<u32_be>(words + 8 * i) = uint32_t(registers[i] >> 32);
    *At<u32_be>(words + 8 * i + 4) = uint32_t(registers[i]);
  }
  const Vector a = *At<Vector>(words & ~0xFu);
  const Vector b = *At<Vector>((words + 16) & ~0xFu);
  ctx.f1.f64 = double(VectorAngleBetween(g, a, b));
}

// BillboardMaterial::Init: r3 the material.
extern "C" GUEST_FUNC(sub_8209F6D8) {
  SBX_SPRITES_FALLBACK(sub_8209F6D8)
  BillboardMaterialInit(At<BillboardMaterial>(ctx.r3.u32));
}

// BillboardMaterial::SetLights: r4 the light count, r5 the lights.
extern "C" GUEST_FUNC(sub_8209F700) {
  SBX_SPRITES_FALLBACK(sub_8209F700)
  BillboardMaterialSetLights(At<BillboardMaterial>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// Billboards::Record: r3 the billboard set, r4 the material.
extern "C" GUEST_FUNC(sub_8209CD58) {
  SBX_SPRITES_FALLBACK(sub_8209CD58)
  BillboardsRecord(g, At<BillboardSet>(ctx.r3.u32), At<BillboardMaterial>(ctx.r4.u32));
}

// LightGroups::Draw: r3 the billboard set, r4 the groups, r5 the texture
// table (an XPR, or 0), r6 the animation set (or 0).
extern "C" GUEST_FUNC(sub_82146F00) {
  SBX_SPRITES_FALLBACK(sub_82146F00)
  ctx.r3.u64 = LightGroupsDraw(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// Vec4::Equal: r3 and r4 the vectors.
extern "C" GUEST_FUNC(sub_82123488) {
  SBX_SPRITES_FALLBACK(sub_82123488)
  ctx.r3.u64 = VectorEqual(At<Vector>(ctx.r3.u32), At<Vector>(ctx.r4.u32)) ? 1 : 0;
}

// Overlay::LayerFor: r4 the kind.
extern "C" GUEST_FUNC(sub_82126038) {
  SBX_SPRITES_FALLBACK(sub_82126038)
  ctx.r3.u64 = OverlayLayerFor(ctx.r4.u32);
}

// Billboards::Draw: r3 the billboard set, r4 the material. Returns whether it
// recorded.
extern "C" GUEST_FUNC(sub_8209CED0) {
  SBX_SPRITES_FALLBACK(sub_8209CED0)
  ctx.r3.u64 = BillboardsDraw(g, ctx.r3.u32, At<BillboardMaterial>(ctx.r4.u32)) ? 1 : 0;
}

// A sprite overlay's record (vtable slot 5): r3 the overlay, r4 the camera
// pass index.
extern "C" GUEST_FUNC(sub_8212B588) {
  SBX_SPRITES_FALLBACK(sub_8212B588)
  ctx.r3.u64 = QuadParticlesRecord(g, At<QuadParticles>(ctx.r3.u32), ctx.r4.u32);
}

// An overlay's record (vtable slot 5): r3 the overlay, r4 the camera pass
// index.
extern "C" GUEST_FUNC(sub_8211EDD8) {
  SBX_SPRITES_FALLBACK(sub_8211EDD8)
  ctx.r3.u64 = FacingQuadRecord(g, At<FacingQuadOverlay>(ctx.r3.u32), ctx.r4.u32);
}

// A sprite overlay's record (vtable slot 5): r3 the overlay, r4 the camera
// pass index.
extern "C" GUEST_FUNC(sub_8212A780) {
  SBX_SPRITES_FALLBACK(sub_8212A780)
  ctx.r3.u64 = ParticleEmittersRecord(g, At<ParticleEmitters>(ctx.r3.u32), ctx.r4.u32);
}

// Billboards::RecordState: r3 the billboard set, r4 the command list, r5
// the material. Returns the last slot.
extern "C" GUEST_FUNC(sub_8209C2C0) {
  SBX_SPRITES_FALLBACK(sub_8209C2C0)
  ctx.r3.u64 = BillboardsRecordState(g, At<BillboardSet>(ctx.r3.u32), ctx.r4.u32,
                                     At<BillboardMaterial>(ctx.r5.u32));
}

// Billboards::BuildVertices: r3 the billboard set, r4 the command list, r5
// the material. Returns the vertex count drawn.
extern "C" GUEST_FUNC(sub_8209C800) {
  SBX_SPRITES_FALLBACK(sub_8209C800)
  ctx.r3.u64 = BillboardsBuildVertices(g, At<BillboardSet>(ctx.r3.u32), ctx.r4.u32,
                                       At<BillboardMaterial>(ctx.r5.u32));
}

// A sprite overlay's record (vtable slot 5): r3 the overlay, r4 the camera
// pass index.
extern "C" GUEST_FUNC(sub_8212CDE8) {
  SBX_SPRITES_FALLBACK(sub_8212CDE8)
  ctx.r3.u64 = StreaksRecord(g, At<Streaks>(ctx.r3.u32), ctx.r4.u32);
}

// SpriteList::Draw: a jump to sub_821281B0 (subtick's wrapper) unless
// hidden. r3 the list, r4 the camera pass, r5 the layer.
extern "C" GUEST_FUNC(sub_82128D10) {
  SBX_SPRITES_FALLBACK(sub_82128D10)
  ctx.r3.u64 = SpriteListDraw(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// Sprite::Draw
uint32_t game::SpriteDraw(Guest& g, uint32_t sprite, uint32_t pass, uint32_t layer) {
  return DrawSprite(g, At<Sprite>(sprite), pass, layer);
}

// The world-space recorder (wrapped by subtick) for a sprite not hidden: r3
// the sprite, r4 the camera pass, r5 the layer.
extern "C" GUEST_FUNC(sub_82128CF8) {
  SBX_SPRITES_FALLBACK(sub_82128CF8)
  ctx.r3.u64 = SpriteDraw(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

uint32_t game::RecordSprite(Guest& g, uint32_t sprite, const CameraPass* pass, uint32_t layer) {
  return SpriteRecord(g, At<Sprite>(sprite), pass, layer);
}

uint32_t game::RecordSpriteList(Guest& g, uint32_t list, const CameraPass* pass, uint32_t layer) {
  return SpriteListRecord(g, At<SpriteList>(list), pass, layer);
}
