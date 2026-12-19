// Race overlays' launch shapes, the screen sprite's record and draw and the
// opponent marker's record (--native_race_overlays).
//
// An effect's particles start in a shape around the emitter (a cube's edges,
// faces or volume, a sphere's surface or volume, a square's edges or area, a
// circle's edge or area) and leave with a random velocity: a tilt from the
// frame's up axis and a heading, or along the offset from the emitter. The
// shapes are a table of function pointers in writable data (0x8260703C), so
// recompiled code calls them through it.

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/command_list.h"
#include "game/math.h"
#include "game/matrix_math.h"
#include "game/race_camera.h"
#include "game/race_overlays.h"
#include "game/render_services.h"
#include "game/vector_unit.h"
#include "hooks/native_calls.h"

#include <bit>
#include <climits>
#include <cmath>
#include <cstdint>

SBX_SETTING_DECLARE(bool, native_race_overlays);

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::i32_be;
using guest::u16_be;
using guest::u32_be;

// An effect's launch settings, as the shapes read them.
struct LaunchParameters {
  uint8_t unknown_0[20];
  f32_be tilt;         // Degrees from the frame's up axis.
  f32_be tilt_jitter;  // The tilt is within this of it.
  f32_be speed;
  f32_be speed_jitter;
  f32_be size;  // The shape's size.
};
GUEST_OFFSET(LaunchParameters, tilt, 20);
GUEST_OFFSET(LaunchParameters, size, 36);

constexpr float kPi = std::bit_cast<float>(0x40490FDBu);                // [0x82002200]
constexpr float kRadiansPerDegree = std::bit_cast<float>(0x3C8EFA35u);  // [0x82002920]
// The launch speed's scale (writable data; 1/30 in the image).
constexpr uint32_t kSpeedScale = 0x8260707C;

// The vector unit flushes denormals; the scalar steps don't.
void ScalarFloats(Guest& g) { vu::ScalarFloats(g); }

// A random value within half the shape's size either side of 0.
float WithinHalfSize(const LaunchParameters* params) {
  const float size = params->size;
  return RandomRange(double(size * -0.5f), double(size * 0.5f));
}

// The velocity: `direction` x (speed within its jitter) x the speed scale.
void SetVelocity(const LaunchParameters* params, Vector* velocity, const Vector& direction) {
  const float jitter = RandomRange(-double(float(params->speed_jitter)), double(float(params->speed_jitter)));
  const float speed = float(params->speed + jitter) * float(*At<f32_be>(kSpeedScale));
  velocity->x = float(direction.x) * speed;
  velocity->y = float(direction.y) * speed;
  velocity->z = float(direction.z) * speed;
}

// The stack frame's matrices the tilted launches build: `turned` starts as
// the identity and is turned about x by `pitch`, then about y by `yaw`; then
// the frame x it, unless the effect is in world space.
void TurnFrame(Guest& g, Matrix* turned, Matrix* turn, double pitch, double yaw,
               const Matrix* frame, bool to_frame) {
  *turned = Identity();
  ScalarFloats(g);
  MatrixRotationX(turn, pitch);
  MatrixMultiply(g, turned, turned, turn);
  ScalarFloats(g);
  MatrixRotationY(turn, yaw);
  MatrixMultiply(g, turned, turned, turn);
  if (to_frame) {
    MatrixMultiply(g, turned, frame, turned);
  }
}

// The frame's up axis (0, 1, 0, 1) turned.
void TurnedUp(Guest& g, Vector* out, Vector* up, const Matrix* turned) {
  *up = Vector{0.0f, 1.0f, 0.0f, 1.0f};
  VectorTransform(g, out, turned, up);
}

void Offset(Vector* position, const Vector& offset) {
  position->x = float(position->x) + float(offset.x);
  position->y = float(position->y) + float(offset.y);
  position->z = float(position->z) + float(offset.z);
}

// cos and sin (sub_8258E218, sub_8258E140): the C runtime's.
double Cosine(Guest& g, double angle) {
  g.ctx.f1.f64 = angle;
  g.Call(sub_8258E218);
  return g.ctx.f1.f64;
}
double Sine(Guest& g, double angle) {
  g.ctx.f1.f64 = angle;
  g.Call(sub_8258E140);
  return g.ctx.f1.f64;
}

// sub_82126C10: the velocity along `direction` (normalized). The tilt and the
// heading are drawn and not used, so the random sequence goes on as the game's.
void LaunchAlong(Guest& g, const LaunchParameters* params, Vector* velocity, const Vector* direction) {
  ScalarFloats(g);
  Vector along = {direction->x, direction->y, direction->z, 1.0f};
  RandomRange(-double(float(params->tilt_jitter)), double(float(params->tilt_jitter)));
  RandomRange(double(-kPi), double(kPi));
  vu::VectorFloats(g);
  vu::Store(along, vu::Normalize(vu::Load(along)));
  ScalarFloats(g);
  SetVelocity(params, velocity, along);
}

// sub_82126EA8: the velocity tilted from the frame's up axis by the tilt
// (within its jitter; made positive, at most pi) with a random heading.
// `world_space`: the effect isn't turned by the frame.
void LaunchTilted(Guest& g, const Matrix* frame, const LaunchParameters* params, Vector* velocity,
                  bool world_space) {
  guest::StackFrame stack(g.ctx, 304);
  Matrix* turned = At<Matrix>(stack.Local(80));
  Vector* direction = At<Vector>(stack.Local(144));
  Vector* up = At<Vector>(stack.Local(160));
  Matrix* turn = At<Matrix>(stack.Local(176));
  ScalarFloats(g);
  const float jitter = RandomRange(-double(float(params->tilt_jitter)), double(float(params->tilt_jitter)));
  float tilt = float(params->tilt + jitter) * kRadiansPerDegree;
  if (!(tilt >= 0.0f)) {
    tilt = -tilt;
  }
  if (!(tilt <= kPi)) {
    tilt = kPi;
  }
  const float yaw = RandomRange(double(-kPi), double(kPi));
  TurnFrame(g, turned, turn, double(tilt), double(yaw), frame, !world_space);
  TurnedUp(g, direction, up, turned);
  ScalarFloats(g);
  SetVelocity(params, velocity, *direction);
}

// sub_82126D10 (shape 0, a point): the shape's size set to 0, then a tilted launch.
void LaunchFromPoint(Guest& g, const Matrix* frame, LaunchParameters* params, Vector* velocity,
                     bool world_space) {
  params->size = 0.0f;
  LaunchTilted(g, frame, params, velocity, world_space);
}

// sub_82127040: on one of a cube's 12 edges (the cube the shape's size
// across, around the position), launched along the offset.
void LaunchFromCubeEdge(Guest& g, const LaunchParameters* params, Vector* position, Vector* velocity) {
  // The edges' two fixed coordinates, as halves of the size.
  constexpr float kCorners[4][2] = {{-1.0f, -1.0f}, {-1.0f, 1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}};
  ScalarFloats(g);
  const uint32_t edge = uint32_t(int64_t(double(RandomRange(0.0, 144.0)))) % 12;
  const float size = params->size;
  float offset[3];
  offset[edge % 3] = kCorners[edge / 3][0] * size * 0.5f;
  offset[(edge + 1) % 3] = kCorners[edge / 3][1] * size * 0.5f;
  offset[(edge + 2) % 3] = RandomRange(double(size * -0.5f), double(size * 0.5f));
  const Vector along = {offset[0], offset[1], offset[2], 1.0f};
  Offset(position, along);
  position->w = 1.0f;
  LaunchAlong(g, params, velocity, &along);
}

// sub_821271C8: on one of a cube's 6 faces, launched along the offset.
void LaunchFromCubeFace(Guest& g, const LaunchParameters* params, Vector* position, Vector* velocity) {
  constexpr float kSides[2] = {-1.0f, 1.0f};
  ScalarFloats(g);
  const uint32_t face = uint32_t(int64_t(double(RandomRange(0.0, 216.0)))) % 6;
  float offset[3];
  offset[face % 3] = kSides[face / 3] * float(params->size) * 0.5f;
  offset[(face + 1) % 3] = WithinHalfSize(params);
  offset[(face + 2) % 3] = WithinHalfSize(params);
  const Vector along = {offset[0], offset[1], offset[2], 1.0f};
  Offset(position, along);
  position->w = 1.0f;
  LaunchAlong(g, params, velocity, &along);
}

// sub_82127348: inside a cube, launched along the offset.
void LaunchFromCube(Guest& g, const LaunchParameters* params, Vector* position, Vector* velocity) {
  ScalarFloats(g);
  const float x = WithinHalfSize(params);
  const float y = WithinHalfSize(params);
  const float z = WithinHalfSize(params);
  const Vector along = {x, y, z, 1.0f};
  Offset(position, along);
  position->w = 1.0f;
  LaunchAlong(g, params, velocity, &along);
}

// sub_82127428: on a sphere's surface (a random direction in the frame, half
// the size out), launched along that direction.
void LaunchFromSphereSurface(Guest& g, const Matrix* frame, const LaunchParameters* params,
                             Vector* position, Vector* velocity) {
  guest::StackFrame stack(g.ctx, 320);
  Vector* direction = At<Vector>(stack.Local(80));
  Matrix* turned = At<Matrix>(stack.Local(96));
  Vector* up = At<Vector>(stack.Local(160));
  Matrix* turn = At<Matrix>(stack.Local(176));
  ScalarFloats(g);
  const float pitch = RandomRange(double(-kPi), double(kPi));
  const float yaw = RandomRange(0.0, double(kPi));
  TurnFrame(g, turned, turn, double(pitch), double(yaw), frame, true);
  TurnedUp(g, direction, up, turned);
  ScalarFloats(g);
  const float radius = float(params->size) * 0.5f;
  position->x = float(position->x) + float(direction->x) * radius;
  position->y = float(position->y) + float(direction->y) * radius;
  position->z = float(position->z) + float(direction->z) * radius;
  position->w = 1.0f;
  SetVelocity(params, velocity, *direction);
}

// sub_821275E0: inside a sphere (a random direction in the frame, a random
// distance within half the size), launched along that direction.
void LaunchFromSphere(Guest& g, const Matrix* frame, const LaunchParameters* params, Vector* position,
                      Vector* velocity) {
  guest::StackFrame stack(g.ctx, 320);
  Vector* direction = At<Vector>(stack.Local(80));
  Matrix* turned = At<Matrix>(stack.Local(96));
  Vector* up = At<Vector>(stack.Local(160));
  Matrix* turn = At<Matrix>(stack.Local(176));
  ScalarFloats(g);
  const float pitch = RandomRange(double(-kPi), double(kPi));
  const float yaw = RandomRange(0.0, double(kPi));
  TurnFrame(g, turned, turn, double(pitch), double(yaw), frame, true);
  ScalarFloats(g);
  const float distance = WithinHalfSize(params);
  TurnedUp(g, direction, up, turned);
  ScalarFloats(g);
  position->x = float(position->x) + float(direction->x) * distance;
  position->y = float(position->y) + float(direction->y) * distance;
  position->z = float(position->z) + float(direction->z) * distance;
  position->w = 1.0f;
  SetVelocity(params, velocity, *direction);
}

// The flat shapes' offset (x and z; y 0, w 1) put in the frame unless the
// effect is in world space, added to the position, then a tilted launch.
void LaunchFromFlat(Guest& g, const Matrix* frame, const LaunchParameters* params, Vector* position,
                    Vector* velocity, bool world_space, Vector* offset) {
  if (!world_space) {
    VectorTransform(g, offset, frame, offset);
    ScalarFloats(g);
  }
  Offset(position, *offset);
  LaunchTilted(g, frame, params, velocity, world_space);
}

// sub_821277B0: on one of a square's 4 edges (x and z, the size across).
void LaunchFromSquareEdge(Guest& g, const Matrix* frame, const LaunchParameters* params,
                          Vector* position, Vector* velocity, bool world_space) {
  constexpr float kSides[2] = {-1.0f, 1.0f};
  guest::StackFrame stack(g.ctx, 176);
  Vector* offset = At<Vector>(stack.Local(96));
  ScalarFloats(g);
  *offset = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  const uint32_t edge = uint32_t(int64_t(double(RandomRange(0.0, 100.0)))) & 3;
  const float size = params->size;
  // Even edges sit at a fixed x, odd ones at a fixed z; the other runs along the edge.
  f32_be* fixed = (edge & 1) != 0 ? &offset->z : &offset->x;
  f32_be* along = (edge & 1) != 0 ? &offset->x : &offset->z;
  *fixed = kSides[edge >> 1] * size * 0.5f;
  *along = RandomRange(double(size * -0.5f), double(size * 0.5f));
  LaunchFromFlat(g, frame, params, position, velocity, world_space, offset);
}

// sub_821278D8: inside a square (x and z).
void LaunchFromSquare(Guest& g, const Matrix* frame, const LaunchParameters* params, Vector* position,
                      Vector* velocity, bool world_space) {
  guest::StackFrame stack(g.ctx, 160);
  Vector* offset = At<Vector>(stack.Local(80));
  ScalarFloats(g);
  *offset = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  offset->x = WithinHalfSize(params);
  offset->z = WithinHalfSize(params);
  LaunchFromFlat(g, frame, params, position, velocity, world_space, offset);
}

// sub_821279C8: on a circle's edge (x and z, the size across).
void LaunchFromCircleEdge(Guest& g, const Matrix* frame, const LaunchParameters* params,
                          Vector* position, Vector* velocity, bool world_space) {
  guest::StackFrame stack(g.ctx, 160);
  Vector* offset = At<Vector>(stack.Local(80));
  ScalarFloats(g);
  *offset = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  const float angle = RandomRange(double(-kPi), double(kPi));
  offset->x = float(Cosine(g, double(angle))) * float(params->size) * 0.5f;
  offset->z = float(Sine(g, double(angle))) * float(params->size) * 0.5f;
  LaunchFromFlat(g, frame, params, position, velocity, world_space, offset);
}

// sub_82127AD0: inside a circle (a random angle and a radius within the size
// either side, halved).
void LaunchFromCircle(Guest& g, const Matrix* frame, const LaunchParameters* params, Vector* position,
                      Vector* velocity, bool world_space) {
  guest::StackFrame stack(g.ctx, 160);
  Vector* offset = At<Vector>(stack.Local(80));
  ScalarFloats(g);
  *offset = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  const float angle = RandomRange(double(-kPi), double(kPi));
  const float radius = RandomRange(-double(float(params->size)), double(float(params->size)));
  offset->x = float(Cosine(g, double(angle))) * radius * 0.5f;
  offset->z = float(Sine(g, double(angle))) * radius * 0.5f;
  LaunchFromFlat(g, frame, params, position, velocity, world_space, offset);
}

// The screen-space sprite sub_821288D0 records (built on its caller's stack):
// a rectangle in pixels, its texture coordinates and texture.
struct ScreenSprite {
  uint8_t unknown_0[64];
  u32_be hidden;  // Not drawn while set.
  uint8_t unknown_68[12];
  i32_be x;
  i32_be y;
  i32_be width;
  i32_be height;
  f32_be u0;
  f32_be v0;
  f32_be u1;
  f32_be v1;
  u32_be texture;
  u32_be additive;  // Nonzero: blended with blend op 7, else 0 (and other states).
};
GUEST_OFFSET(ScreenSprite, hidden, 64);
GUEST_OFFSET(ScreenSprite, x, 80);
GUEST_OFFSET(ScreenSprite, u0, 96);
GUEST_OFFSET(ScreenSprite, texture, 112);
GUEST_OFFSET(ScreenSprite, additive, 116);

// The queue and command list the overlays record to ([0] the queue, [1] the
// list; RaceOverlays::SetMarkerWords).
constexpr uint32_t kOverlayRecordTargets = 0x826B5A3C;

Command* Slot(Guest& g, CommandList* list) { return At<Command>(CommandListTake(g, list, 1)); }

// A command's first slot: the command, its payload's slot count, the argument.
void PutHeader(Guest& g, CommandList* list, uint32_t command, uint32_t count, uint32_t argument) {
  Command* slot = Slot(g, list);
  slot->command = command;
  slot->count = count;
  slot->argument = argument;
}

// A render state payload slot: the state and its value.
void PutState(Guest& g, CommandList* list, uint32_t state, uint32_t value) {
  Command* slot = Slot(g, list);
  slot->command = state;
  slot->count = value;
}

void SetScreenVertex(PrimitiveVertex& vertex, int32_t x, int32_t y, float u, float v) {
  vertex.x = float(x);
  vertex.y = float(y);
  vertex.z = 1.0f;
  vertex.color = 0xFFFFFFFFu;
  vertex.u = u;
  vertex.v = v;
}

// sub_821288D0: the sprite as a chunk on the overlays' command list: the
// texture on sampler 0, the render states (blend op 7 when additive), the
// shader set-up, four vertices (a strip) and the draw, then the chunk added
// to the queue at `layer`.
void ScreenSpriteRecord(Guest& g, const ScreenSprite* sprite, uint32_t layer) {
  const u32_be* targets = At<u32_be>(kOverlayRecordTargets);
  auto list = [&] { return At<CommandList>(targets[1]); };
  CommandListOpenChunk(g, list());
  CommandChunkHeader* chunk = At<CommandChunkHeader>(CommandListTake(g, list(), 1));
  chunk->kind = 5;
  chunk->link = 0;
  PutHeader(g, list(), 4, 1, 0);  // The texture on sampler 0.
  PutState(g, list(), 0, sprite->texture);
  PutHeader(g, list(), 1, 5, 0);  // Five render states.
  const bool additive = sprite->additive != 0;
  PutState(g, list(), 56, 6);
  PutState(g, list(), 96, 0);
  PutState(g, list(), 60, additive ? 1 : 0);
  PutState(g, list(), 72, additive ? 6 : 1);
  PutState(g, list(), 76, additive ? 7 : 0);
  PutHeader(g, list(), 2, 2, 0);
  PutHeader(g, list(), 0, 20, 1);
  PutHeader(g, list(), 0, 16, 1);
  PutHeader(g, list(), 13, 1, 0);
  PutHeader(g, list(), 6, 1, 2);
  PutHeader(g, list(), 5, 4, 0);  // Four vertices follow.
  PrimitiveVertex* vertices = At<PrimitiveVertex>(CommandListTakeVertices(g, list(), 4, false));
  ScalarFloats(g);
  const int32_t left = sprite->x;
  const int32_t top = sprite->y;
  const int32_t right = int32_t(uint32_t(sprite->width) + uint32_t(left));
  const int32_t bottom = int32_t(uint32_t(sprite->height) + uint32_t(top));
  SetScreenVertex(vertices[0], left, top, sprite->u0, sprite->v0);
  SetScreenVertex(vertices[1], right, top, sprite->u1, sprite->v0);
  SetScreenVertex(vertices[2], left, bottom, sprite->u0, sprite->v1);
  SetScreenVertex(vertices[3], right, bottom, sprite->u1, sprite->v1);
  PutHeader(g, list(), 15, 1, 0);
  CommandListTake(g, list(), 1);  // Its payload slot, left as it is.
  PutHeader(g, list(), 36, 0, 0);  // The end.
  CommandListCloseChunk(list());
  g.ctx.f1.f64 = 0.0;  // The sort depth.
  g.CallVirtual(At<u32_be>(targets[0]), RenderQueueSlots::kSubmit, chunk, layer);
}

// --- The opponent marker's record (Marker::Record) ---

constexpr float kHalf = 0.5f;               // [0x82001BDC]
constexpr float kOne = 1.0f;                // [0x82000A20]
constexpr float kZero = 0.0f;               // [0x82000A24]
constexpr float kScreenEdge = 0.05f;        // [0x820021C4]: of the view's width and height
constexpr float kHalfTurnDegrees = 180.0f;  // [0x82002C14]
constexpr float kPerQuarterTurn = std::bit_cast<float>(0x3C360B61u);  // [0x820086E8]: 1 / 90
constexpr uint32_t kScreenMarkerLayer = 602;
constexpr uint32_t kMarkerFrameBytes = 640;
constexpr uint32_t kMarkerSpriteOffset = 272;  // The world quad's sprite in the frame.

using base::TruncateToInt32;

// A guest word by address (address 0 read as memory, as the original).
uint32_t WordAt(uint32_t address) { return *reinterpret_cast<const u32_be*>(guest::Host(address)); }

// The texture for the marker's kind (state unknown_112; not range-checked).
uint32_t MarkerTexture(const Marker* marker) {
  return WordAt(*guest::Element<u32_be>(AddressOf(marker->textures), marker->state.unknown_112));
}

// Vector loads and stores go to the 16-byte boundary.
vu::Vec LoadVector(const Vector* v) { return vu::Load(*At<Vector>(AddressOf(v) & ~0xFu)); }
void StoreVector(Vector* v, vu::Vec lanes) { vu::Store(*At<Vector>(AddressOf(v) & ~0xFu), lanes); }

using game::vu::Cross;

// The length of x, y and z in every lane.
vu::Vec Length3(vu::Vec v) { return vu::LengthFromSquare(vu::Dot3(v, v)); }

// x, y and z scaled to `size` long (w times 0).
vu::Vec ScaledTo(Guest& g, vu::Vec v, float size) {
  const float length = vu::X(Length3(v));
  ScalarFloats(g);
  const float scale = size / length;
  vu::VectorFloats(g);
  return vu::Multiply(v, vu::Make(scale, scale, scale, kZero));
}

// Mode 1 (the marker placed at distance 0): a quad in the world at the
// marker's center, its size the marker's alpha. Behind the pass's eye
// (along its view direction) nothing is drawn. While the view direction has
// a length, the axes are made again to face it: right = view x (0, 1, 0),
// up = right x view, each `size` long; else the last ones are kept.
void RecordWorldMarker(Guest& g, Marker* marker, uint32_t pass_index, CameraPass* pass,
                       SingleSprite* sprite) {
  SpriteState& state = marker->state;
  Vector& right = state.points[0];
  Vector& up = state.points[1];
  const Vector& center = state.points[3];
  ScalarFloats(g);
  const Vector offset = {float(center.x) - float(pass->eye.x), float(center.y) - float(pass->eye.y),
                         float(center.z) - float(pass->eye.z), kOne};
  vu::VectorFloats(g);
  const vu::Vec view = LoadVector(&pass->forward);
  const float ahead = vu::X(vu::Dot3(vu::Load(offset), view));
  ScalarFloats(g);
  if (ahead < kZero) {
    return;
  }
  vu::VectorFloats(g);
  const float view_length = vu::X(Length3(view));
  ScalarFloats(g);
  if (view_length != kZero) {
    vu::VectorFloats(g);
    const vu::Vec side = Cross(view, vu::Make(kZero, kOne, kZero, kZero));
    const vu::Vec right_axis = ScaledTo(g, side, state.unknown_100);
    StoreVector(&right, right_axis);
    const vu::Vec up_axis = Cross(right_axis, LoadVector(&pass->forward));
    StoreVector(&up, ScaledTo(g, up_axis, state.unknown_100));
  }

  g.Call(sub_8211ED20, sprite);  // Sprite::Reset
  ScalarFloats(g);
  const float right_x = float(right.x) * kHalf, right_y = float(right.y) * kHalf,
              right_z = float(right.z) * kHalf;
  const float up_x = float(up.x) * kHalf, up_y = float(up.y) * kHalf, up_z = float(up.z) * kHalf;
  // The bottom edge's ends, then the corners: bottom left, bottom right, then
  // each a full up higher.
  const float left_x = float(center.x) - right_x, left_y = float(center.y) - right_y,
              left_z = float(center.z) - right_z;
  const float right_end_x = right_x + float(center.x), right_end_y = float(center.y) + right_y,
              right_end_z = float(center.z) + right_z;
  Vector* corners = sprite->corners;
  corners[0].x = left_x - up_x;
  corners[0].y = left_y - up_y;
  corners[0].z = left_z - up_z;
  corners[1].x = right_end_x - up_x;
  corners[1].y = right_end_y - up_y;
  corners[1].z = right_end_z - up_z;
  corners[2].x = float(up.x) + float(corners[0].x);
  corners[2].y = float(up.y) + float(corners[0].y);
  corners[2].z = float(up.z) + float(corners[0].z);
  corners[3].x = float(corners[1].x) + float(up.x);
  corners[3].y = float(up.y) + float(corners[1].y);
  corners[3].z = float(up.z) + float(corners[1].z);
  for (Vector& corner : sprite->corners) {
    corner.w = kOne;
  }
  for (auto& color : sprite->colors) {
    for (uint32_t i = 0; i < 4; i++) {
      color[i] = uint32_t(state.flags[i]);
    }
  }
  sprite->u0 = kOne;
  sprite->v0 = kOne;
  sprite->u1 = kZero;
  sprite->v1 = kZero;
  sprite->texture = MarkerTexture(marker);
  sprite->render_mode = 1;
  // The layer is picked by the pass index (as the original passes it).
  const uint32_t layer = g.Call(sub_82126038, marker, pass_index);  // Overlay::LayerFor
  g.Call(sub_82128CF8, sprite, pass, layer);                       // Sprite::Draw
}

// A flat direction (y 0) from `from` to `to`, w 1.
Vector FlatDirection(const Vector& to, const Vector& from) {
  return Vector{float(to.x) - float(from.x), kZero, float(to.z) - float(from.z), kOne};
}

// Mode 0: a pointer at the bottom of the screen, its size the marker's
// alpha, to the side the marker lies on: placed by the flat angle between
// the view direction and the way to the marker (the middle at 180 degrees,
// a quarter turn a half screen away), kept within the screen's edges.
void RecordScreenMarker(Guest& g, Marker* marker, CameraPass* pass) {
  const SpriteState& state = marker->state;
  const Vector& center = state.points[3];
  ScalarFloats(g);
  const float width = float(double(int32_t(pass->viewport_width)));
  const float height = float(double(int32_t(pass->viewport_height)));
  const float edge_x = width * kScreenEdge;
  const float edge_y = height * kScreenEdge;
  // To the marker from the eye, and the view direction, both flat; the
  // camera's position stands in for whichever has no length.
  Vector to_marker = FlatDirection(center, pass->eye);
  const Vector& view = pass->forward;
  Vector facing = {view.x, kZero, view.z, view.w};
  vu::VectorFloats(g);
  float length = vu::X(Length3(vu::Load(to_marker)));
  ScalarFloats(g);
  if (length == kZero) {
    to_marker = FlatDirection(center, marker->camera_position);
  }
  vu::VectorFloats(g);
  length = vu::X(Length3(vu::Load(facing)));
  ScalarFloats(g);
  if (length == kZero) {
    facing = FlatDirection(marker->camera_position, pass->eye);
  }
  // Vector::AngleBetween takes each vector in two registers.
  const auto high_low = [](const f32_be& high, const f32_be& low) {
    return (uint64_t(std::bit_cast<uint32_t>(float(high))) << 32) |
           std::bit_cast<uint32_t>(float(low));
  };
  g.Call(sub_821260E0, marker, high_low(to_marker.x, to_marker.y), high_low(to_marker.z, to_marker.w),
         high_low(facing.x, facing.y), high_low(facing.z, facing.w));
  const double angle = g.ctx.f1.f64;
  ScalarFloats(g);
  float shift = float(kHalfTurnDegrees - angle) * kPerQuarterTurn * width * kHalf;
  if (TruncateToInt32(angle) < 0) {
    shift = kZero;
  }
  vu::VectorFloats(g);
  Vector turn;
  vu::Store(turn, Cross(vu::Load(to_marker), vu::Load(facing)));
  ScalarFloats(g);
  if (float(turn.y) > kZero) {
    shift = -shift;
  }
  const float size = state.unknown_100;
  const float half_size = size * kHalf;
  const float top = float(height - edge_y) - size;
  const int32_t whole_size = TruncateToInt32(size);
  const float left = float(float(std::fma(double(width), double(kHalf), -double(half_size))) + shift);
  ScreenSprite sprite;
  sprite.hidden = 0;
  sprite.x = TruncateToInt32(left);
  sprite.y = TruncateToInt32(top);
  sprite.width = whole_size;
  sprite.height = whole_size;
  sprite.u0 = kZero;
  sprite.v0 = kZero;
  sprite.u1 = kOne;
  sprite.v1 = kOne;
  sprite.texture = MarkerTexture(marker);
  sprite.additive = 1;
  if (edge_x > float(double(int32_t(sprite.x)))) {
    sprite.x = TruncateToInt32(edge_x);
  }
  const float right_limit = width - edge_x;
  if (right_limit < float(float(double(int32_t(sprite.x))) + size)) {
    sprite.x = TruncateToInt32(right_limit - size);
  }
  ScreenSpriteRecord(g, &sprite, kScreenMarkerLayer);  // ScreenSprite::Draw (not hidden)
}

// Marker::Record (sub_8212BDA0, vtable slot 7): while shown with an alpha
// above 0 (not NaN), mode 1 (+288) a world quad, mode 0 a screen pointer.
// The original builds its sprites on a 640-byte frame; Vector::AngleBetween
// writes its vectors in the frame's parameter words.
void MarkerRecord(Guest& g, Marker* marker, uint32_t pass_index) {
  guest::StackFrame frame(g.ctx, kMarkerFrameBytes);
  ScalarFloats(g);
  const SpriteState& state = marker->state;
  if (!(float(state.unknown_100) > kZero) || state.unknown_96 == 0) {
    return;
  }
  CameraPass* pass = guest::Element<CameraPass>(kCameraPasses, pass_index);
  const uint32_t mode = marker->at_zero_distance;
  if (mode == 1) {
    RecordWorldMarker(g, marker, pass_index, pass,
                      At<SingleSprite>(frame.Local(kMarkerSpriteOffset)));
  } else if (mode == 0) {
    RecordScreenMarker(g, marker, pass);
  }
}

}  // namespace
}  // namespace game

namespace {

using game::LaunchParameters;
using game::Matrix;
using game::Vector;
using guest::At;
using guest::Guest;

bool On() { return SBX_GET(native_race_overlays); }

}  // namespace

#define SBX_LAUNCH_FALLBACK(name) \
  REX_FUNC_PROLOGUE();            \
  if (!On()) {                    \
    __imp__##name(ctx, base);     \
    return;                       \
  }                               \
  Guest g(ctx, base);

// The shapes (the table's entries): r3 the effect's frame, r4 its launch
// settings, r5 the position, r6 the velocity out, r7 nonzero in world space.

// LaunchAlong: r4 the settings, r6 the velocity out, r7 the direction.
extern "C" REX_FUNC(sub_82126C10) {
  SBX_LAUNCH_FALLBACK(sub_82126C10)
  game::LaunchAlong(g, At<LaunchParameters>(ctx.r4.u32), At<Vector>(ctx.r6.u32), At<Vector>(ctx.r7.u32));
}

extern "C" REX_FUNC(sub_82126D10) {
  SBX_LAUNCH_FALLBACK(sub_82126D10)
  game::LaunchFromPoint(g, At<Matrix>(ctx.r3.u32), At<LaunchParameters>(ctx.r4.u32), At<Vector>(ctx.r6.u32), ctx.r7.u32 != 0);
}

extern "C" REX_FUNC(sub_82126EA8) {
  SBX_LAUNCH_FALLBACK(sub_82126EA8)
  game::LaunchTilted(g, At<Matrix>(ctx.r3.u32), At<LaunchParameters>(ctx.r4.u32), At<Vector>(ctx.r6.u32), ctx.r7.u32 != 0);
}

extern "C" REX_FUNC(sub_82127040) {
  SBX_LAUNCH_FALLBACK(sub_82127040)
  game::LaunchFromCubeEdge(g, At<LaunchParameters>(ctx.r4.u32), At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32));
}

extern "C" REX_FUNC(sub_821271C8) {
  SBX_LAUNCH_FALLBACK(sub_821271C8)
  game::LaunchFromCubeFace(g, At<LaunchParameters>(ctx.r4.u32), At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32));
}

extern "C" REX_FUNC(sub_82127348) {
  SBX_LAUNCH_FALLBACK(sub_82127348)
  game::LaunchFromCube(g, At<LaunchParameters>(ctx.r4.u32), At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32));
}

extern "C" REX_FUNC(sub_82127428) {
  SBX_LAUNCH_FALLBACK(sub_82127428)
  game::LaunchFromSphereSurface(g, At<Matrix>(ctx.r3.u32), At<LaunchParameters>(ctx.r4.u32), At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32));
}

extern "C" REX_FUNC(sub_821275E0) {
  SBX_LAUNCH_FALLBACK(sub_821275E0)
  game::LaunchFromSphere(g, At<Matrix>(ctx.r3.u32), At<LaunchParameters>(ctx.r4.u32), At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32));
}

extern "C" REX_FUNC(sub_821277B0) {
  SBX_LAUNCH_FALLBACK(sub_821277B0)
  game::LaunchFromSquareEdge(g, At<Matrix>(ctx.r3.u32), At<LaunchParameters>(ctx.r4.u32), At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32), ctx.r7.u32 != 0);
}

extern "C" REX_FUNC(sub_821278D8) {
  SBX_LAUNCH_FALLBACK(sub_821278D8)
  game::LaunchFromSquare(g, At<Matrix>(ctx.r3.u32), At<LaunchParameters>(ctx.r4.u32), At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32), ctx.r7.u32 != 0);
}

extern "C" REX_FUNC(sub_821279C8) {
  SBX_LAUNCH_FALLBACK(sub_821279C8)
  game::LaunchFromCircleEdge(g, At<Matrix>(ctx.r3.u32), At<LaunchParameters>(ctx.r4.u32), At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32), ctx.r7.u32 != 0);
}

extern "C" REX_FUNC(sub_82127AD0) {
  SBX_LAUNCH_FALLBACK(sub_82127AD0)
  game::LaunchFromCircle(g, At<Matrix>(ctx.r3.u32), At<LaunchParameters>(ctx.r4.u32), At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32), ctx.r7.u32 != 0);
}

// ScreenSprite::Record: r3 the sprite, r5 the layer.
extern "C" REX_FUNC(sub_821288D0) {
  SBX_LAUNCH_FALLBACK(sub_821288D0)
  game::ScreenSpriteRecord(g, At<game::ScreenSprite>(ctx.r3.u32), ctx.r5.u32);
}

// ScreenSprite::Draw: the record unless the sprite is hidden; r3 the
// sprite, r5 the layer.
extern "C" REX_FUNC(sub_82128CE0) {
  SBX_LAUNCH_FALLBACK(sub_82128CE0)
  const game::ScreenSprite* sprite = At<game::ScreenSprite>(ctx.r3.u32);
  if (int32_t(uint32_t(sprite->hidden)) != 0) {
    return;
  }
  game::ScreenSpriteRecord(g, sprite, ctx.r5.u32);
}

// Marker::Record's original work, for subtick/per_frame_logic.cpp's wrapper:
// r3 the marker, r4 the camera pass index.
void hooks::NativeRaceOverlays_MarkerRecord(PPCContext& ctx, uint8_t* base) {
  SBX_LAUNCH_FALLBACK(sub_8212BDA0)
  game::MarkerRecord(g, At<game::Marker>(ctx.r3.u32), ctx.r4.u32);
}
