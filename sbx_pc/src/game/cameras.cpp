// The cameras (--native_cameras): the graphics library's camera class, the game's 21
// camera passes, the app's camera and the two viewports the camera modes write. Types
// in game/race_camera.h.
//
// Four of these addresses keep the frame state diff's wrappers
// (debug/frame_state_diff.cpp: CameraPasses::RecordBegins, RecordEnds, EnableForView,
// CameraPass::Disable), and CameraPass::Update keeps subtick's
// (subtick/car_transforms.cpp). Those wrappers call hooks::NativeCameras_* here, and
// our code calls CameraPass::Update through g.Call so the cameras still blend between ticks.
//
// Vector unit math uses the generated code's SIMD operations and flush-to-zero setting,
// so every float matches.

#include "game/race_camera.h"

#include "game/app.h"

#include "base/settings.h"
#include "hooks/native_calls.h"

#include <simde/x86/sse4.1.h>

#include <bit>
#include <climits>
#include <cmath>

SBX_SETTING_BOOL(native_cameras, true, "Overrides", "Scene",
                 "Cameras, camera passes and viewports.");

namespace {

using game::CameraPass;
using game::CameraPassWords;
using game::ClearItem;
using game::Command;
using game::CommandChunkHeader;
using game::DisplaySettings;
using game::Matrix;
using game::ResolveItem;
using game::Vector;
using game::Viewport;
using game::ViewportCommandItem;
using game::Viewports;
using game::ViewportView;
using guest::AddressOf;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::i32_be;
using guest::StackFrame;
using guest::u32_be;

bool On() { return SBX_GET(native_cameras); }

// --- Float modes and the game's float steps ---

// The generated code runs scalar float math with flush-to-zero off and the
// vector unit's with it on; ours does the same before each part.
void ScalarFloats(Guest& g) { g.ctx.fpscr.disableFlushMode(); }
void VectorFloats(Guest& g) { g.ctx.fpscr.enableFlushMode(); }

constexpr float kPi = 3.14159274f;             // 0x40490FDB
constexpr float kTwoPi = 6.28318548f;          // 0x82001F80
constexpr float kInverseTwoPi = 0.159154937f;  // 0x82001F7C

// fctiwz as the generated code does it: toward zero, NaN and too-small
// values give INT_MIN, too-large INT_MAX.
int32_t TruncateToInt(double value) {
  if (std::isnan(value)) {
    return INT32_MIN;
  }
  if (value >= double(INT_MAX)) {
    return INT_MAX;
  }
  return simde_mm_cvttsd_si32(simde_mm_load_sd(&value));
}

// An angle brought into -pi..pi the camera class's way: the nearest whole
// turn taken off (fnmsubs, rounded once).
float WrapAngle(float angle) {
  const float shifted = std::copysign(kPi, angle) + angle;
  const float turns = shifted * kInverseTwoPi;
  const float whole_turns = float(double(TruncateToInt(double(turns))));
  return -float(std::fma(double(whole_turns), double(kTwoPi), -double(angle)));
}

// Integers as the game converts them (extended to 64 bits, then fcfid and
// frsp): words taken as unsigned or signed.
float UnsignedToFloat(uint32_t value) { return float(double(int64_t(value))); }
float SignedToFloat(int32_t value) { return float(double(int64_t(value))); }

// --- The vector unit ---

// A vector register as the generated code keeps it: lane 0 is the vector's
// w, lane 3 its x.
using Vec = simde__m128;

Vec Load(const Vector& v) {
  alignas(16) float lanes[4] = {v.w, v.z, v.y, v.x};
  return simde_mm_load_ps(lanes);
}

void Store(Vector& to, Vec v) {
  alignas(16) float lanes[4];
  simde_mm_store_ps(lanes, v);
  to.x = lanes[3];
  to.y = lanes[2];
  to.z = lanes[1];
  to.w = lanes[0];
}

Vec Splat(float value) { return simde_mm_set1_ps(value); }
Vec Multiply(Vec a, Vec b) { return simde_mm_mul_ps(a, b); }

// vnmsubfp: c - a * b, as the generated code computes it (-(a * b - c)).
Vec NegativeMultiplySubtract(Vec a, Vec b, Vec c) {
  return simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(a, b), c),
                         simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))));
}

// vmsum3fp128 and vmsum4fp128: the dot of x, y, z (or all four) in every lane.
Vec Dot3(Vec a, Vec b) { return simde_mm_dp_ps(a, b, 0xEF); }
Vec Dot4(Vec a, Vec b) { return simde_mm_dp_ps(a, b, 0xFF); }

// vmrghw and vmrglw: the high or low halves of a and b interleaved (a's
// first).
Vec MergeHigh(Vec a, Vec b) {
  return simde_mm_castsi128_ps(simde_mm_unpackhi_epi32(simde_mm_castps_si128(b), simde_mm_castps_si128(a)));
}
Vec MergeLow(Vec a, Vec b) {
  return simde_mm_castsi128_ps(simde_mm_unpacklo_epi32(simde_mm_castps_si128(b), simde_mm_castps_si128(a)));
}

// The lanes moved to (y, z, x, w) and (z, x, y, w), for cross products.
Vec YZX(Vec v) { return simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(v), 0x9C)); }
Vec ZXY(Vec v) { return simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(v), 0x78)); }

// a x b (w as the lanes make it).
Vec Cross(Vec a, Vec b) { return NegativeMultiplySubtract(ZXY(a), YZX(b), Multiply(YZX(a), ZXY(b))); }

// Normalize the vector unit's way: the 1 / length estimate and one Newton step; length 0
// gives its dot (all 0). All four lanes are scaled.
Vec Normalize(Vec v) {
  const Vec half = Splat(0.5f);
  const Vec dot = Dot3(v, v);
  Vec estimate = simde_mm_div_ps(Splat(1.0f), simde_mm_sqrt_ps(dot));
  const Vec half_dot = Multiply(dot, half);
  const Vec zero = simde_mm_cmpeq_ps(dot, simde_mm_setzero_ps());
  const Vec squared = Multiply(estimate, estimate);
  const Vec step = NegativeMultiplySubtract(half_dot, squared, half);
  estimate = simde_mm_add_ps(Multiply(estimate, step), estimate);
  const Vec scaled = Multiply(v, estimate);
  return simde_mm_castsi128_ps(simde_mm_or_si128(
      simde_mm_andnot_si128(simde_mm_castps_si128(zero), simde_mm_castps_si128(scaled)),
      simde_mm_and_si128(simde_mm_castps_si128(zero), simde_mm_castps_si128(dot))));
}

// A dot product's value (every lane holds it).
float DotValue(Vec v) {
  alignas(16) float lanes[4];
  simde_mm_store_ps(lanes, v);
  return lanes[3];
}

void SetVector(Vector& v, float x, float y, float z, float w) {
  v.x = x;
  v.y = y;
  v.z = z;
  v.w = w;
}

Vector MakeVector(float x, float y, float z, float w) {
  Vector v;
  SetVector(v, x, y, z, w);
  return v;
}

void SetIdentity(Matrix& m) {
  SetVector(m.right, 1, 0, 0, 0);
  SetVector(m.up, 0, 1, 0, 0);
  SetVector(m.forward, 0, 0, 1, 0);
  SetVector(m.position, 0, 0, 0, 1);
}

// --- The matrix math and the C runtime's (recompiled) ---

void MatrixMultiply(Guest& g, Matrix* out, const Matrix* a, const Matrix* b) {
  g.Call(sub_8209BE70, out, a, b);  // Matrix::Multiply
}

void MatrixCopy(Guest& g, Matrix* to, const Matrix* from) {
  g.Call(sub_820A0E18, to, from);  // Matrix::Copy
}

void RotationX(Guest& g, Matrix* out, float angle) {
  g.ctx.f1.f64 = double(angle);
  g.Call(sub_820A6818, out);  // Matrix::RotationX
}
void RotationY(Guest& g, Matrix* out, float angle) {
  g.ctx.f1.f64 = double(angle);
  g.Call(sub_820A68E8, out);  // Matrix::RotationY
}
void RotationZ(Guest& g, Matrix* out, float angle) {
  g.ctx.f1.f64 = double(angle);
  g.Call(sub_820A3088, out);  // Matrix::RotateZ
}

double Tangent(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.Call(sub_8258E2F0);  // tan
  return g.ctx.f1.f64;
}

double ArcTangent(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.Call(sub_8258DF28);  // atan
  return g.ctx.f1.f64;
}

// --- The camera class (Camera, vtable 0x82001E98) ---

constexpr uint32_t kCameraVtable = 0x82001E98;

void BuildProjection(Guest& g, CameraPass* camera) {
  // Camera::BuildProjection
  g.Call(sub_82578AF0, camera, &camera->field_of_view, &camera->aspect, &camera->far_plane,
         &camera->near_plane);
}

// Camera::SetViewportSize: the size is taken as unsigned.
void CameraSetViewportSize(Guest& g, CameraPass* camera, uint32_t width, uint32_t height) {
  ScalarFloats(g);
  const float w = UnsignedToFloat(width);
  const float h = UnsignedToFloat(height);
  camera->width = w;
  camera->height = h;
  camera->aspect = w / h;
  BuildProjection(g, camera);
}

// Camera::Update's frame, which the recompiled matrix math writes into.
struct CameraUpdateFrame {
  uint8_t unknown_0[80];
  f32_be half_angle_cosine;
  uint8_t unknown_84[12];
  f32_be half_angle_sine;
  uint8_t unknown_100[12];
  Matrix view;
  Matrix turn;
  uint8_t unknown_240[48];
};
GUEST_OFFSET(CameraUpdateFrame, half_angle_cosine, 80);
GUEST_OFFSET(CameraUpdateFrame, half_angle_sine, 96);
GUEST_OFFSET(CameraUpdateFrame, view, 112);
GUEST_OFFSET(CameraUpdateFrame, turn, 176);
GUEST_SIZE(CameraUpdateFrame, 288);

// The fourth row of a view: the position dotted with each of the turned
// matrix's columns, negated (w left as the turn has it).
void PlaceView(Guest& g, Matrix& view, const Vector& position) {
  VectorFloats(g);
  // The columns: the rows interleaved as the original does.
  const Vec row0 = Load(view.right), row1 = Load(view.up), row2 = Load(view.forward),
            row3 = Load(view.position);
  const Vec a = MergeHigh(row1, row3), b = MergeHigh(row0, row2);
  const Vec c = MergeLow(row0, row2), d = MergeLow(row1, row3);
  const Vec p = Load(position);
  const Vec x = Dot4(p, MergeHigh(b, a)), y = Dot4(p, MergeLow(b, a));
  const Vec z = Dot4(p, MergeHigh(c, d)), w = Dot4(p, MergeLow(c, d));
  Vector dots;
  Store(dots, MergeHigh(MergeHigh(x, z), MergeHigh(y, w)));
  ScalarFloats(g);
  view.position.x = -float(dots.x);
  view.position.y = -float(dots.y);
  view.position.z = -float(dots.z);
}

// Camera::Update
void CameraUpdate(Guest& g, CameraPass* camera) {
  StackFrame frame(g.ctx, sizeof(CameraUpdateFrame));
  CameraUpdateFrame* f = At<CameraUpdateFrame>(frame.Local(0));
  ScalarFloats(g);
  SetIdentity(f->view);
  RotationY(g, &f->turn, -float(camera->angles.y));
  MatrixMultiply(g, &f->view, &f->view, &f->turn);
  ScalarFloats(g);
  RotationX(g, &f->turn, -float(camera->angles.x));
  MatrixMultiply(g, &f->view, &f->view, &f->turn);
  ScalarFloats(g);
  RotationZ(g, &f->turn, -float(camera->angles.z));
  MatrixMultiply(g, &f->view, &f->view, &f->turn);
  PlaceView(g, f->view, camera->position);
  MatrixCopy(g, &camera->built_view, &f->view);
  MatrixCopy(g, &camera->view, &camera->built_view);

  ScalarFloats(g);
  camera->aspect = camera->width / camera->height;
  // The game takes tan of a constant angle and atan of that over the aspect
  // here, and doesn't use either.
  const float unused_angle = WrapAngle(std::bit_cast<float>(0x58506879u) /* 0x82069BE8 */) * 0.5f;
  const float unused_tangent = float(Tangent(g, double(unused_angle)));
  ScalarFloats(g);
  ArcTangent(g, double(unused_tangent / float(camera->aspect)));

  BuildProjection(g, camera);
  MatrixMultiply(g, &camera->view_projection, &camera->view, &camera->projection);
  ScalarFloats(g);
  g.ctx.f1.f64 = double(float(camera->field_of_view) * 0.5f);
  g.Call(sub_820A0CA8, &f->half_angle_cosine, &f->half_angle_sine);  // the half angle's cosine and sine
  ScalarFloats(g);
  camera->view_scale = float(camera->height) * 0.5f / float(f->half_angle_cosine) * float(f->half_angle_sine);
}

// Camera::Camera
void CameraConstruct(Guest& g, CameraPass* camera) {
  ScalarFloats(g);
  camera->vtable = kCameraVtable;
  for (Matrix* m : {&camera->view, &camera->projection, &camera->view_projection, &camera->built_view}) {
    m->right.w = 1.0f;
    m->up.w = 1.0f;
    m->forward.w = 1.0f;
    m->position.w = 1.0f;
  }
  camera->position.w = 1.0f;
  camera->angles.w = 1.0f;
  camera->unknown_304.right.w = 1.0f;
  camera->unknown_304.up.w = 1.0f;
  camera->unknown_304.forward.w = 1.0f;
  camera->unknown_304.position.w = 1.0f;
  SetVector(camera->position, 0.0f, -10.0f, -30.0f, 1.0f);
  SetVector(camera->angles, 0.0f, 0.0f, 0.0f, 1.0f);
  camera->near_plane = 0.1f;
  camera->far_plane = 3000.0f;
  camera->width = 640.0f;
  camera->height = 480.0f;
  camera->aspect = 1.33333337f;
  camera->field_of_view = WrapAngle(0.785398185f);  // pi / 4
  BuildProjection(g, camera);
  CameraUpdate(g, camera);
}

// --- The camera passes' globals ---

CameraPassWords* Words() { return At<CameraPassWords>(game::kCameraPassWords); }
CameraPass* Pass(int index) { return guest::Element<CameraPass>(game::kCameraPasses, uint32_t(index)); }

// CameraPasses::Mode: the reflection's mode.
int32_t PassesMode(int32_t which) { return which == 1 ? int32_t(uint32_t(Words()->mode)) : -1; }

// CameraPasses::SetMode: pass 4's field of view is 80 degrees for the 2D reflection map,
// 90 for the cube's faces.
void PassesSetMode(Guest& g, int32_t which, int32_t mode) {
  if (which != 1) {
    return;
  }
  Words()->mode = uint32_t(mode);
  if (mode != 0 && mode != 1) {
    return;
  }
  ScalarFloats(g);
  g.ctx.f1.f64 = double(mode == 0 ? 80.0f : 90.0f);
  g.CallVirtual(Pass(4), 1);  // Camera::SetFieldOfView
}

// Which of the words holds render target id 0-12 (id 1 has one for each
// mode: 2D in mode 0, the cube in mode 1).
constexpr int kRenderTargetWord[13] = {10, 11, 7, 2, 5, 15, 14, 13, 12, 4, 6, 8, 1};
constexpr int kCubeRenderTargetWord = 3;

u32_be* RenderTargetWord(uint32_t id) {
  if (id > 12) {
    return nullptr;
  }
  CameraPassWords* words = Words();
  if (id == 1) {
    const int32_t mode = int32_t(uint32_t(words->mode));
    if (mode == 0) {
      return &words->words[kRenderTargetWord[1] - 1];
    }
    return mode == 1 ? &words->words[kCubeRenderTargetWord - 1] : nullptr;
  }
  return &words->words[kRenderTargetWord[id] - 1];
}

// CameraPasses::RenderTarget
uint32_t RenderTarget(uint32_t id) {
  const u32_be* word = RenderTargetWord(id);
  return word != nullptr ? uint32_t(*word) : 0;
}

void ReleaseResource(Guest& g, uint32_t resource) {
  g.Call(sub_822A3DB8, resource);  // Resource::Release
}

// The video output (the display's virtual 7, then 3).
DisplaySettings* VideoOutput(Guest& g) {
  const uint32_t display = *At<u32_be>(game::kDisplay);
  const uint32_t mode = g.CallVirtual(At<uint8_t>(display), 7);
  return At<DisplaySettings>(g.CallVirtual(At<uint8_t>(mode), 3));
}

// CameraPass::Disable and Enable.
void PassDisable(CameraPass* pass) { pass->enabled = 0; }
void PassEnable(CameraPass* pass) { pass->enabled = 1; }

// CameraPass::ReleaseSurfaces: types 3, 4 and 10-20 release their color and
// depth surfaces (the screen's are the device's, the cube faces' pass 4's).
void PassReleaseSurfaces(Guest& g, CameraPass* pass) {
  const int32_t type = pass->type;
  const bool owns = (type >= 3 && type <= 4) || uint32_t(type - 10) <= 10;
  if (!owns) {
    return;
  }
  if (pass->color_surface != 0) {
    ReleaseResource(g, pass->color_surface);
    pass->color_surface = 0;
  }
  if (pass->depth_surface != 0) {
    ReleaseResource(g, pass->depth_surface);
    pass->depth_surface = 0;
  }
}

Viewports* GetViewports() { return At<Viewports>(*At<u32_be>(game::kViewports)); }

// CameraPasses::EnableForView: the mirror (3) only in the cockpit and hood views, the
// reflection's other five faces only in the cube's mode.
void EnableForView() {
  if (GetViewports()->split_screen == 0) {
    for (int index : {0, 10, 11, 12, 19, 20}) {
      PassEnable(Pass(index));
    }
    const int32_t mode = int32_t(uint32_t(GetViewports()->players[0]->mode));
    if (mode == 2 || mode == 1) {
      PassEnable(Pass(3));
    }
  } else {
    for (int index : {1, 2, 13, 14, 15, 16, 17, 18, 20}) {
      PassEnable(Pass(index));
    }
  }
  const int last = uint32_t(PassesMode(1)) == 1 ? 9 : 4;
  for (int index = 4; index <= last; index++) {
    PassEnable(Pass(index));
  }
}

// --- The command list ---

// The render manager's scene (its virtual 8).
uint8_t* RenderScene(Guest& g) {
  const uint32_t manager = *At<u32_be>(game::kRenderManager);
  return At<uint8_t>(g.CallVirtual(At<uint8_t>(manager), 8));
}

// The scene's command list (its virtual 1).
uint32_t CommandList(Guest& g) { return g.CallVirtual(RenderScene(g), 1); }

// A chunk handed to the render queue (the scene's virtual 2, its virtual
// 4) with a sort key.
void Submit(Guest& g, const CommandChunkHeader* chunk, uint32_t key) {
  const uint32_t queue = g.CallVirtual(RenderScene(g), 2);
  ScalarFloats(g);
  g.ctx.f1.f64 = 0.0;
  g.CallVirtual(At<uint8_t>(queue), 4, chunk, key);
}

// CommandList::OpenChunk, AllocateSlots, AllocateBytes and CloseChunk.
void OpenChunk(Guest& g, uint32_t list) { g.Call(sub_82572568, list); }
void CloseChunk(Guest& g, uint32_t list) { g.Call(sub_825725E8, list); }
template <typename T>
T* AllocateSlot(Guest& g, uint32_t list) {
  return At<T>(g.Call(sub_82572638, list, 1u));
}
template <typename T>
T* AllocateBytes(Guest& g, uint32_t list, uint32_t bytes) {
  return At<T>(g.Call(sub_82572730, list, bytes, 0u));
}

// A chunk's header (kind 5).
CommandChunkHeader* AddHeader(Guest& g, uint32_t list) {
  CommandChunkHeader* header = AllocateSlot<CommandChunkHeader>(g, list);
  header->kind = 5;
  header->unknown_4 = 0;
  return header;
}

Command* AddCommand(Guest& g, uint32_t list, uint32_t command, uint32_t count) {
  Command* slot = AllocateSlot<Command>(g, list);
  slot->argument = 0;
  slot->command = command;
  slot->count = count;
  return slot;
}

// The end of a chunk (command 36).
void AddEnd(Guest& g, uint32_t list) {
  Command* end = AllocateSlot<Command>(g, list);
  end->count = 0;
  end->command = 36;
  end->argument = 0;
}

// A clear (command 26) of what's bound.
void AddClear(Guest& g, uint32_t list, uint32_t flags, uint32_t color, float depth) {
  AddCommand(g, list, 26, 1);
  ClearItem* clear = AllocateBytes<ClearItem>(g, list, sizeof(ClearItem));
  clear->flags = flags;
  clear->color = color;
  clear->unknown_276 = 0;
  clear->unknown_4 = 0;
  clear->unknown_0 = 0;
  clear->depth = depth;
}

// The render targets (command 23), then the depth surface (command 24).
void AddTargets(Guest& g, uint32_t list, const CameraPass* pass, bool color) {
  AddCommand(g, list, 23, 4);
  for (uint32_t index = 0; index < 4; index++) {
    u32_be* slot = AllocateSlot<u32_be>(g, list);
    slot[0] = index;
    slot[1] = color ? uint32_t(pass->color_surface) : 0u;
  }
  AddCommand(g, list, 24, 1);
  *AllocateSlot<u32_be>(g, list) = pass->depth_surface;
}

// The second chunk the shadow and effect passes record inside the first's
// open chunk: command 7 (0x01020001) with a 4-byte item.
CommandChunkHeader* AddStateChunk(Guest& g, uint32_t list, uint32_t value) {
  CommandChunkHeader* header = AddHeader(g, list);
  Command* state = AddCommand(g, list, 7, 1);
  state->argument = 0x01020001;
  *AllocateBytes<u32_be>(g, list, 4) = value;
  AddEnd(g, list);
  return header;
}

// RecordClear: a clear with no targets.
void RecordClear(Guest& g, uint32_t key, uint32_t flags, uint32_t color, uint32_t depth) {
  const uint32_t list = CommandList(g);
  OpenChunk(g, list);
  CommandChunkHeader* header = AddHeader(g, list);
  ScalarFloats(g);
  AddClear(g, list, flags, color, UnsignedToFloat(depth));
  AddEnd(g, list);
  CloseChunk(g, list);
  Submit(g, header, key);
}

// CameraPass::RecordViewport
void PassRecordViewport(Guest& g, const CameraPass* pass, uint32_t key) {
  const uint32_t list = CommandList(g);
  OpenChunk(g, list);
  CommandChunkHeader* header = AddHeader(g, list);
  AddCommand(g, list, 30, 1);
  ViewportCommandItem* viewport = AllocateSlot<ViewportCommandItem>(g, list);
  viewport->x = uint16_t(int32_t(pass->viewport_x));
  viewport->y = uint16_t(int32_t(pass->viewport_y));
  viewport->width = uint16_t(int32_t(pass->viewport_width));
  viewport->height = uint16_t(int32_t(pass->viewport_height));
  viewport->min_depth = 0.0f;
  viewport->max_depth = 1.0f;
  AddEnd(g, list);
  CloseChunk(g, list);
  Submit(g, header, key);
}

// The shadow passes come in three sets of three (types 10-12, 13-15,
// 16-18): the first of each set depth only, the others with color. The
// render queue's keys by place in the set, the third set's own.
struct ShadowKeys {
  uint32_t first_sets[3];
  uint32_t third_set[3];
};
constexpr ShadowKeys kShadowBeginKeys = {{16, 4, 13}, {41, 29, 38}};
constexpr ShadowKeys kShadowEndKeys = {{20, 12, 15}, {45, 37, 40}};
constexpr uint32_t kStateBeginKey = 161;
constexpr uint32_t kStateBeginKeyThirdSet = 382;
constexpr uint32_t kStateEndKey = 601;

bool IsShadowPass(int32_t type) { return type >= 10 && type <= 18; }
int ShadowPlace(int32_t type) { return (type - 10) % 3; }

// CameraPass::RecordBegin: the shadow and effect passes also set a render state in a
// second chunk.
void PassRecordBegin(Guest& g, CameraPass* pass) {
  const uint32_t list = CommandList(g);
  const int32_t type = pass->type;
  if (type == 3 || type == 4 || type == 19) {
    OpenChunk(g, list);
    CommandChunkHeader* header = AddHeader(g, list);
    AddTargets(g, list, pass, true);
    AddCommand(g, list, 26, 1);
    ClearItem* clear = AllocateBytes<ClearItem>(g, list, sizeof(ClearItem));
    clear->flags = 49;
    clear->color = pass->clear_color;
    clear->unknown_276 = 0;
    clear->unknown_4 = 0;
    clear->unknown_0 = 0;
    ScalarFloats(g);
    clear->depth = UnsignedToFloat(pass->clear_depth);
    AddEnd(g, list);
    CloseChunk(g, list);
    Submit(g, header, type == 3 ? 49 : type == 4 ? 55 : 103);
    return;
  }
  if (IsShadowPass(type)) {
    const int place = ShadowPlace(type);
    const bool third_set = type >= 16;
    OpenChunk(g, list);
    CommandChunkHeader* header = AddHeader(g, list);
    AddTargets(g, list, pass, place != 0);
    AddClear(g, list, place == 0 ? 48 : 49, 0, 0.0f);
    AddEnd(g, list);
    CommandChunkHeader* state = AddStateChunk(g, list, 1);
    CloseChunk(g, list);
    Submit(g, header, third_set ? kShadowBeginKeys.third_set[place] : kShadowBeginKeys.first_sets[place]);
    Submit(g, state, third_set ? kStateBeginKeyThirdSet : kStateBeginKey);
    return;
  }
  if (type == 20) {
    OpenChunk(g, list);
    CommandChunkHeader* header = AddHeader(g, list);
    AddTargets(g, list, pass, false);
    // Cleared here only while the first shadow pass is off (it clears).
    if (Pass(10)->enabled == 0) {
      AddClear(g, list, 48, 0, 0.0f);
    }
    AddEnd(g, list);
    CommandChunkHeader* state = AddStateChunk(g, list, 1);
    CloseChunk(g, list);
    Submit(g, header, 22);
    Submit(g, state, kStateBeginKey);
  }
}

// A resolve (command 25) of the bound surfaces into render target `id`'s texture.
void AddResolve(Guest& g, uint32_t list, uint32_t mode, uint32_t id, uint32_t face) {
  AddCommand(g, list, 25, 1);
  ResolveItem* resolve = At<ResolveItem>(g.Call(sub_825727C8, list, 0u));  // CommandList::AllocateResolve
  resolve->unknown_0 = 2;
  resolve->mode = mode;
  const uint32_t texture = RenderTarget(id);
  resolve->unknown_36 = 0;
  resolve->face = face;
  resolve->unknown_52 = 0;
  resolve->unknown_48 = 0.0f;
  resolve->texture = texture;
  resolve->unknown_44[0] = 0;
  resolve->unknown_44[1] = 0;
  resolve->unknown_44[2] = 0;
  resolve->unknown_47 = 255;
  resolve->color_format = 0x18280186;
  resolve->unknown_60 = 0;
  resolve->depth_format = 0x1A220197;
}

// CameraPass::RecordEnd: resolves what the pass drew into its render target; the shadow
// and effect passes then set the render state back.
void PassRecordEnd(Guest& g, CameraPass* pass) {
  const uint32_t list = CommandList(g);
  const int32_t type = pass->type;
  if ((type >= 3 && type <= 9) || type == 19) {
    static constexpr uint32_t kKeys[7] = {54, 60, 66, 72, 78, 84, 90};
    OpenChunk(g, list);
    CommandChunkHeader* header = AddHeader(g, list);
    const uint32_t id = type == 3 ? 0 : type == 19 ? 11 : 1;
    const uint32_t face = type >= 5 && type <= 9 ? uint32_t(type - 4) : 0;
    AddResolve(g, list, 768, id, face);
    AddEnd(g, list);
    CloseChunk(g, list);
    Submit(g, header, type == 19 ? 105 : kKeys[type - 3]);
    return;
  }
  if (IsShadowPass(type) || type == 20) {
    OpenChunk(g, list);
    CommandChunkHeader* header = AddHeader(g, list);
    uint32_t key = 24;
    if (type == 20) {
      AddResolve(g, list, 4, 12, 0);
    } else {
      const int place = ShadowPlace(type);
      AddResolve(g, list, place == 0 ? 516 : 0, uint32_t(type - 8), 0);
      key = type >= 16 ? kShadowEndKeys.third_set[place] : kShadowEndKeys.first_sets[place];
    }
    AddEnd(g, list);
    CommandChunkHeader* state = AddStateChunk(g, list, 0);
    CloseChunk(g, list);
    Submit(g, header, key);
    Submit(g, state, kStateEndKey);
  }
}

// CameraPasses::RecordBegins and RecordEnds
void PassesRecordBegins(Guest& g) {
  for (int index = 0; index < game::kCameraPassCount; index++) {
    CameraPass* pass = Pass(index);
    if (pass->enabled != 0) {
      PassRecordBegin(g, pass);
    }
  }
}

void PassesRecordEnds(Guest& g) {
  for (int index = 0; index < game::kCameraPassCount; index++) {
    CameraPass* pass = Pass(index);
    if (pass->enabled != 0) {
      PassRecordEnd(g, pass);
    }
  }
}

// --- A camera pass's matrices (each frame) ---

// CameraPass::SetZoom: also sets the field of view from the zoom.
void PassSetZoom(Guest& g, CameraPass* pass, double zoom) {
  ScalarFloats(g);
  pass->zoom = float(zoom);
  const float half_height = SignedToFloat(pass->viewport_height) * 0.5f;
  const float angle = float(ArcTangent(g, double(float(double(half_height) / zoom))));
  ScalarFloats(g);
  pass->field_of_view = WrapAngle(angle);
}

// CameraPass::Update's frame: the view at +128 for the recompiled matrix math.
struct PassUpdateFrame {
  uint8_t unknown_0[128];
  Matrix view;
  uint8_t unknown_192[80];
};
GUEST_OFFSET(PassUpdateFrame, view, 128);
GUEST_SIZE(PassUpdateFrame, 272);

// CameraPass::Update: the shadow and effect passes stop after the viewport size; the
// others build the view from the eye, target and up, turned by the roll.
void PassUpdate(Guest& g, CameraPass* pass) {
  const uint32_t type = uint32_t(int32_t(pass->type));
  if (type < 2) {
    PassRecordViewport(g, pass, 150);
  } else if (type == 2) {
    PassRecordViewport(g, pass, 371);
  }
  ScalarFloats(g);
  g.ctx.f1.f64 = 0.0;
  g.CallVirtual(pass, 0, uint32_t(int32_t(pass->viewport_width)),
                uint32_t(int32_t(pass->viewport_height)));  // Camera::SetViewportSize
  const int32_t kind = pass->type;
  if (IsShadowPass(kind) || kind == 20) {
    return;
  }

  // Forward, normalized in place.
  ScalarFloats(g);
  Vector to_target;
  SetVector(to_target, float(pass->target.x) - float(pass->eye.x), float(pass->target.y) - float(pass->eye.y),
            float(pass->target.z) - float(pass->eye.z), 1.0f);
  pass->forward = to_target;
  VectorFloats(g);
  Store(pass->forward, Normalize(Load(pass->forward)));
  const Vec forward_once = Load(pass->forward);
  ScalarFloats(g);
  pass->forward.w = 1.0f;

  // The view's axes (forward normalized a second time).
  VectorFloats(g);
  const Vec side = Normalize(Cross(Load(pass->up), forward_once));
  const Vec forward = Normalize(forward_once);
  const Vec up = Cross(forward, side);
  Vector side_v, up_v, forward_v;
  Store(side_v, side);
  Store(up_v, up);
  Store(forward_v, forward);
  ScalarFloats(g);
  Vector negated_eye;
  SetVector(negated_eye, -float(pass->eye.x), -float(pass->eye.y), -float(pass->eye.z), -float(pass->eye.w));
  VectorFloats(g);
  const Vec eye = Load(negated_eye);
  const float place_x = DotValue(Dot3(eye, side));
  const float place_y = DotValue(Dot3(eye, up));
  const float place_z = DotValue(Dot3(eye, forward));

  StackFrame frame(g.ctx, sizeof(PassUpdateFrame));
  PassUpdateFrame* f = At<PassUpdateFrame>(frame.Local(0));
  SetVector(f->view.right, side_v.x, up_v.x, forward_v.x, 0.0f);
  SetVector(f->view.up, side_v.y, up_v.y, forward_v.y, 0.0f);
  SetVector(f->view.forward, side_v.z, up_v.z, forward_v.z, 0.0f);
  SetVector(f->view.position, place_x, place_y, place_z, 1.0f);
  MatrixCopy(g, &pass->view, &f->view);
  ScalarFloats(g);
  RotationZ(g, &f->view, pass->roll);
  MatrixMultiply(g, &pass->view, &pass->view, &f->view);

  VectorFloats(g);
  Store(pass->side, Cross(Load(pass->up), Load(pass->forward)));
  Store(pass->side, Normalize(Load(pass->side)));
  MatrixMultiply(g, &pass->view_projection, &pass->view, &pass->projection);
}



// --- A camera pass's set-up (once a pass, at boot) ---

// The device is locked while textures and surfaces are made; UnlockDevice takes a word
// of the caller's frame.
uint32_t LockDevice(Guest& g) {
  return g.Call(sub_82573468, VideoOutput(g));  // VideoOutput::LockDevice
}
void UnlockDevice(Guest& g, u32_be* device) {
  g.Call(sub_825734A8, VideoOutput(g), device);  // VideoOutput::UnlockDevice
}

// What MakeRenderTarget makes for each id: square but id 0, one level, the
// 2D type (3) but id 1's cube map in mode 1.
struct RenderTargetSpec {
  uint32_t width;
  uint32_t height;
  uint32_t format;
};
constexpr uint32_t kFormatColor = 0x18280186;
constexpr uint32_t kFormatColorAlpha = 0x182801B6;
constexpr uint32_t kFormatDepth = 0x1A220197;
constexpr uint32_t kReflectionSize = 256;  // 0x82001EC8
constexpr RenderTargetSpec kRenderTargetSpecs[13] = {
    {512, 128, kFormatColorAlpha}, {kReflectionSize, kReflectionSize, kFormatColorAlpha},
    {1024, 1024, kFormatDepth},    {512, 512, kFormatColor},
    {1024, 1024, kFormatColor},    {512, 512, kFormatDepth},
    {256, 256, kFormatColor},      {256, 256, kFormatColor},
    {512, 512, kFormatDepth},      {256, 256, kFormatColor},
    {256, 256, kFormatColor},      {256, 256, kFormatColor},
    {1024, 1024, kFormatDepth}};
constexpr uint32_t kTexture2D = 3;
constexpr uint32_t kTextureCube = 18;

// MakeRenderTarget's 112-byte frame (the locked device at +80).
struct DeviceFrame {
  uint8_t unknown_0[80];
  u32_be device;
  uint8_t unknown_84[28];
};
GUEST_SIZE(DeviceFrame, 112);

// CameraPasses::MakeRenderTarget
void MakeRenderTarget(Guest& g, uint32_t id) {
  StackFrame frame(g.ctx, sizeof(DeviceFrame));
  DeviceFrame* f = At<DeviceFrame>(frame.Local(0));
  f->device = LockDevice(g);
  const uint32_t old = RenderTarget(id);
  if (old != 0) {
    ReleaseResource(g, old);
  }
  u32_be* word = RenderTargetWord(id);
  if (word != nullptr) {
    const RenderTargetSpec& spec = kRenderTargetSpecs[id];
    const bool cube = id == 1 && Words()->mode == 1;
    // Device::CreateTexture(width, height, depth, levels, usage, format, 0, type).
    *word = g.Call(sub_822A32F0, spec.width, spec.height, cube ? 6u : 1u, 1u, 1u, spec.format, 0u,
                   cube ? kTextureCube : kTexture2D);
  }
  UnlockDevice(g, &f->device);
}

uint32_t SurfaceLevel(Guest& g, uint32_t texture) {
  return g.Call(sub_822A3168, texture, 0u);  // Texture::GetSurfaceLevel(texture, 0)
}
// A surface of a texture's face and level, allocated by XMemAlloc.
struct TextureSurface {
  static constexpr uint32_t kSurfaceType = 0x40100004;  // Its header's type bits.
  static constexpr uint32_t kKeptHeaderBit = 0x00200000;  // Taken from the texture's.

  u32_be header;
  u32_be references;
  uint8_t unknown_8[12];
  u32_be unknown_20;  // 0xFFFF0000.
  u32_be texture;
  u32_be location;  // The level in bits 28-31, the face in 22-27; the low 22 bits as allocated.
  uint8_t unknown_32[16];
};
GUEST_SIZE(TextureSurface, 48);
GUEST_OFFSET(TextureSurface, texture, 24);

// The frame CubeTexture::GetCubeMapSurface hands the texture's layout query
// (sub_822A25D8) eight words to answer in (its last three by stack words).
struct CubeSurfaceFrame {
  uint8_t linkage[84];
  u32_be stack_arguments[5];  // The 9th to 11th arguments at [0], [2], [4].
  uint8_t unknown_104[8];
  u32_be answers[8];
  uint8_t unknown_144[48];
};
GUEST_OFFSET(CubeSurfaceFrame, stack_arguments, 84);
GUEST_OFFSET(CubeSurfaceFrame, answers, 112);
GUEST_SIZE(CubeSurfaceFrame, 192);

// CubeTexture::GetCubeMapSurface (sub_822A3238): the layout query's answers aren't used.
// 0 when out of memory.
uint32_t CubeMapSurface(Guest& g, uint32_t texture, uint32_t face, uint32_t level) {
  constexpr uint32_t kAllocFlags = 0x64800000;
  StackFrame stack(g.ctx, uint32_t(sizeof(CubeSurfaceFrame)));
  CubeSurfaceFrame* frame = At<CubeSurfaceFrame>(stack.Local(0));
  frame->stack_arguments[0] = AddressOf(&frame->answers[2]);
  frame->stack_arguments[2] = AddressOf(&frame->answers[1]);
  frame->stack_arguments[4] = AddressOf(&frame->answers[0]);
  g.Call(sub_822A25D8, texture, face, level, &frame->answers[7], &frame->answers[6],
         &frame->answers[5], &frame->answers[4], &frame->answers[3]);
  TextureSurface* surface = At<TextureSurface>(g.Call(sub_82295118, uint32_t(sizeof(TextureSurface)), kAllocFlags));
  if (surface == nullptr) {
    return 0;
  }
  surface->texture = texture;
  surface->header = TextureSurface::kSurfaceType |
                    (*At<u32_be>(texture) & TextureSurface::kKeptHeaderBit);
  surface->references = 1;
  surface->unknown_20 = 0xFFFF0000u;
  surface->location = (surface->location & 0x003FFFFFu) | ((level & 0xF) << 28) | ((face & 0x3F) << 22);
  g.Call(sub_822A3D58, texture);  // AddRef
  return AddressOf(surface);
}

uint32_t CubeFaceSurface(Guest& g, uint32_t texture, uint32_t face) {
  return CubeMapSurface(g, texture, face, 0);
}

// Device::CreateSurface's parameters: where in EDRAM it goes.
struct SurfaceParameters {
  u32_be edram_tile;
  i32_be unknown_4;
  u32_be unknown_8;
};
GUEST_SIZE(SurfaceParameters, 12);

// SetUpSurfaces' frame.
struct SurfacesFrame {
  uint8_t unknown_0[80];
  u32_be device;
  uint8_t unknown_84[12];
  SurfaceParameters color;
  uint8_t unknown_108[4];
  SurfaceParameters depth;
  uint8_t unknown_124[420];
};
GUEST_OFFSET(SurfacesFrame, device, 80);
GUEST_OFFSET(SurfacesFrame, color, 96);
GUEST_SIZE(SurfacesFrame, 544);

constexpr uint32_t kEdramTileBytes = 5120;

uint32_t CreateSurface(Guest& g, const CameraPass* pass, uint32_t format, uint32_t samples,
                       SurfaceParameters* parameters) {
  // Device::CreateSurface(width, height, format, samples, parameters).
  return g.Call(sub_822A3410, uint32_t(int32_t(pass->viewport_width)), uint32_t(int32_t(pass->viewport_height)),
                format, samples, parameters);
}

// CameraPass::SetUpSurfaces: the screen's passes (0-2) use the device's own surfaces and
// the cube's other faces (5-9) the cube's face. The render target's first level is
// taken and dropped, as the game does.
void PassSetUpSurfaces(Guest& g, CameraPass* pass) {
  PassReleaseSurfaces(g, pass);
  const int32_t type = pass->type;
  uint32_t color = 0;
  uint32_t depth = 0;
  StackFrame frame(g.ctx, sizeof(SurfacesFrame));
  SurfacesFrame* f = At<SurfacesFrame>(frame.Local(0));
  f->device = 0;
  if (type >= 0 && type <= 2) {
    f->device = LockDevice(g);
    color = g.Call(sub_822A0FA0, uint32_t(f->device), 0u);  // Device::GetRenderTarget(0)
    depth = g.Call(sub_822A0FE8, uint32_t(f->device));      // Device::GetDepthStencilSurface
    UnlockDevice(g, &f->device);
  } else if (type >= 5 && type <= 9) {
    if (uint32_t(PassesMode(1)) == 1) {
      const uint32_t face = CubeFaceSurface(g, RenderTarget(1), uint32_t(type - 4));
      // The first face is drawn with the reflection pass's own surfaces.
      color = type == 5 ? uint32_t(Pass(4)->color_surface) : face;
      depth = Pass(4)->depth_surface;
    }
  } else if (type >= 3 && type <= 20) {
    const uint32_t id = type == 3 ? 0 : type == 4 ? 1 : uint32_t(type - 8);
    MakeRenderTarget(g, id);
    if (type == 4) {
      const uint32_t mode = uint32_t(PassesMode(1));
      if (mode == 0) {
        SurfaceLevel(g, RenderTarget(1));
      } else if (mode == 1) {
        CubeFaceSurface(g, RenderTarget(1), 0);
      }
    } else {
      SurfaceLevel(g, RenderTarget(id));
    }
    f->device = LockDevice(g);
    // Multisampled for the mirror, the reflection and the overhead view.
    const uint32_t samples = type == 3 || type == 4 || type == 19 ? 2 : 0;
    f->color.edram_tile = 0;
    f->color.unknown_4 = 0;
    f->color.unknown_8 = 0;
    color = CreateSurface(g, pass, type == 4 ? 0x1A2201BF : kFormatColor, samples, &f->color);
    // The depth surface in EDRAM after the color one, but for the first
    // shadow pass of each set and the effect pass.
    f->depth.unknown_8 = 0;
    if (type == 10 || type == 13 || type == 16 || type == 20) {
      f->depth.edram_tile = 0;
      f->depth.unknown_4 = -1;
    } else {
      f->depth.unknown_4 = 0;
      // (No color surface, never in play: tile 0; the original reads address 44.)
      const game::DeviceSurface* surface = At<game::DeviceSurface>(color);
      f->depth.edram_tile = surface != nullptr ? surface->edram_bytes / kEdramTileBytes : 0u;
    }
    depth = CreateSurface(g, pass, kFormatDepth, samples, &f->depth);
    UnlockDevice(g, &f->device);
  }
  pass->color_surface = color;
  pass->depth_surface = depth;
}

// A pass type's settings (CameraPass::Init).
struct PassSettings {
  int32_t x, y, width, height;
  float zoom;
  float unknown_524;
  float near_plane, far_plane;
  uint32_t unknown_552;
  uint32_t clear_color;
  bool sets_field_of_view;
  float field_of_view;
};

constexpr float kNoFov = 0.0f;
constexpr uint32_t kBlack = 0xFF000000;
constexpr float kShadowZoom = 666.325806f;  // 0x82001FB4
constexpr float kQuarterTurn = 1.57079637f;  // pi / 2
constexpr float kEighthTurn = 0.785398185f;  // pi / 4

// The settings for types past 0, which is the display's size and set up apart.
PassSettings SettingsFor(Guest& g, int32_t type) {
  switch (type) {
    case 1:
    case 2:
      return {0, type == 1 ? 0 : 288, 1024, 288, kShadowZoom, 1.0f, 1.0f, 3000.0f, 1, kBlack, true, kEighthTurn};
    case 3:
      return {0, 0, 512, 128, kShadowZoom, 1.0f, 1.0f, 500.0f, 1, kBlack, true, kEighthTurn};
    case 4: {
      const float far_plane = PassesMode(1) == 0 ? 150.0f : 80.0f;
      return {0, 0, 256, 256, kShadowZoom, 1.0f, 0.1f, far_plane, 0, kBlack, true, kQuarterTurn};
    }
    case 5:
    case 6:
    case 7:
    case 8:
    case 9:
      return {0, 0, 256, 256, kShadowZoom, 1.0f, 0.1f, type == 7 ? 40.0f : 80.0f, 0, kBlack, true, kQuarterTurn};
    case 19:
      return {0, 0, 256, 256, kShadowZoom, 1.0f, 1.0f, 256.0f, 0, 0, true, kQuarterTurn};
    case 20:
      return {0, 0, 1024, 1024, kShadowZoom, 1.0f, 1.0f, 80.0f, 0, kBlack, true, kQuarterTurn};
    default: {
      // The shadow passes.
      const int place = ShadowPlace(type);
      const bool first_set = type <= 12;
      const int32_t size = place == 1 ? (first_set ? 512 : 256) : (first_set ? 1024 : place == 0 ? 512 : 256);
      return {0, 0, size, size, kShadowZoom, 1.0f, 1.0f, 80.0f, 0, kBlack, true, kQuarterTurn};
    }
  }
}

// CameraPass::Init: types past 20 get only the camera's defaults and the common fields.
void PassInit(Guest& g, CameraPass* pass, int32_t type) {
  pass->color_surface = 0;
  pass->depth_surface = 0;
  CameraConstruct(g, pass);
  if (uint32_t(type) <= 20) {
    PassSettings s;
    if (type == 0) {
      const int32_t width = VideoOutput(g)->width;
      const int32_t height = VideoOutput(g)->height;
      s = {0, 0, width, height, kShadowZoom, 0.733258903f, 1.0f, 5000.0f, 0, kBlack, false, kNoFov};
    } else {
      s = SettingsFor(g, type);
    }
    pass->viewport_x = s.x;
    pass->viewport_y = s.y;
    pass->viewport_width = s.width;
    pass->viewport_height = s.height;
    pass->unknown_512 = 0;
    pass->zoom = s.zoom;
    pass->unknown_520 = 1.0f;
    pass->unknown_524 = s.unknown_524;
    pass->unknown_528 = 0.0f;
    pass->unknown_532 = 10.0f;
    pass->unknown_536 = 2000.0f;
    pass->unknown_540 = 2000.0f;
    pass->initial_near_plane = s.near_plane;
    pass->initial_far_plane = s.far_plane;
    pass->unknown_552 = s.unknown_552;
    if (s.sets_field_of_view) {
      pass->field_of_view = s.field_of_view;
    }
    pass->clear_color = s.clear_color;
    pass->unknown_556 = 0;
    pass->unknown_560 = 1;
    pass->unknown_568 = 1;
    pass->clear_depth = 0;
  }
  pass->near_plane = pass->initial_near_plane;
  pass->far_plane = pass->initial_far_plane;
  pass->type = type;
  pass->enabled = 0;
  ScalarFloats(g);
  pass->width = SignedToFloat(pass->viewport_width);
  pass->height = SignedToFloat(pass->viewport_height);
  g.Call(sub_820A3B98, pass);  // CameraPass::Update (subtick's wrapper)
  PassSetUpSurfaces(g, pass);
}

// CameraPasses::InitPasses: pass i of type i, then the reflection's mode applied again.
void PassesInitPasses(Guest& g) {
  for (int index = 0; index < game::kCameraPassCount; index++) {
    PassInit(g, Pass(index), index);
  }
  PassesSetMode(g, 1, int32_t(uint32_t(Words()->mode)));
}



// --- The viewports ---

// Viewport::SetZoom: the zoom of the views that follow the camera (0, 1,
// 8-17, 19), the reflection's fixed one for a 256-pixel face (2-7), and the
// overhead view's from its height (18).
void ViewportSetZoom(Guest& g, Viewport* viewport, double zoom) {
  ScalarFloats(g);
  const float face_half = UnsignedToFloat(256) * 0.5f;
  const float face_angle = float(ArcTangent(g, double(face_half)));
  ScalarFloats(g);
  const float camera_zoom = float(zoom);
  viewport->views[0].fov = camera_zoom;
  viewport->views[1].fov = camera_zoom;
  const float face_zoom = face_angle * 0.636619747f;  // 2 / pi
  for (int view = 2; view <= 7; view++) {
    viewport->views[view].fov = face_zoom;
  }
  for (int view = 8; view <= 17; view++) {
    viewport->views[view].fov = camera_zoom;
  }
  viewport->views[18].fov = 1.0f / float(viewport->overhead_height) * 32768.0f;
  viewport->views[19].fov = camera_zoom;
}

// A view at `eye` looking one unit along an axis (0 x, 1 y, 2 z).
void LookAlong(ViewportView& view, const Vector& eye, int axis, float step, const Vector& up) {
  view.eye = eye;
  view.target.x = view.eye.x;
  view.target.y = view.eye.y;
  view.target.z = view.eye.z;
  f32_be& component = axis == 0 ? view.target.x : axis == 1 ? view.target.y : view.target.z;
  component = step > 0.0f ? float(component) + 1.0f : float(component) - 1.0f;
  view.up = up;
}

// Viewport::UpdateEntries: view 0 the camera (the previous one kept as last_*), 1 the
// mirror, 2-7 the reflection, 8-16 and 19 shadow and effect views down -z, 17 the
// camera as written, 18 overhead.
void ViewportUpdateEntries(Guest& g, Viewport* viewport) {
  ViewportView* views = viewport->views;
  viewport->last_eye = views[0].eye;
  viewport->last_target = views[0].target;
  viewport->last_up = views[0].up;
  views[0].eye = viewport->eye;
  views[0].target = viewport->target;
  views[0].up = viewport->up;

  // The mirror: back along the camera's direction (the alternate target's
  // in the cockpit), its y fixed, normalized and turned around.
  ScalarFloats(g);
  const Vector& toward = viewport->mode == 1 ? viewport->alternate_target : viewport->target;
  Vector& mirror_target = views[1].target;
  mirror_target.x = float(toward.x) - float(viewport->eye.x);
  mirror_target.y = float(toward.y) - float(viewport->eye.y);
  mirror_target.z = float(toward.z) - float(viewport->eye.z);
  mirror_target.y = 0.0599999987f;
  VectorFloats(g);
  Store(mirror_target, Normalize(Load(mirror_target)));
  ScalarFloats(g);
  mirror_target.x = float(mirror_target.x) * -1.0f;
  mirror_target.y = float(mirror_target.y) * -1.0f;
  mirror_target.z = float(mirror_target.z) * -1.0f;
  mirror_target.x = float(mirror_target.x) + float(viewport->eye.x);
  mirror_target.y = float(mirror_target.y) + float(viewport->eye.y);
  mirror_target.z = float(mirror_target.z) + float(viewport->eye.z);
  views[1].eye = viewport->eye;
  views[1].up = viewport->up;

  // The reflection's first face: in the 2D map's mode toward the camera's
  // eye, in the cube's mode along +x.
  const Vector& center = viewport->reflection_center;
  const int32_t mode = PassesMode(1);
  if (mode == 0) {
    views[2].eye = center;
    views[2].target = views[0].eye;
    views[2].up.w = 1.0f;
  } else if (mode == 1) {
    views[2].eye = center;
    views[2].target.x = float(views[2].eye.x) + 1.0f;
    views[2].target.y = views[2].eye.y;
    views[2].target.z = views[2].eye.z;
    views[2].up.w = 0.0f;
  }
  if (mode == 0 || mode == 1) {
    views[2].up.z = 0.0f;
    views[2].up.y = 1.0f;
    views[2].up.x = 0.0f;
  }
  // The cube's other faces: -x, +y, -y, +z, -z.
  LookAlong(views[3], center, 0, -1.0f, MakeVector(0, 1, 0, 0));
  LookAlong(views[4], center, 1, 1.0f, MakeVector(0, 0, -1, 0));
  LookAlong(views[5], center, 1, -1.0f, MakeVector(0, 0, 1, 0));
  LookAlong(views[6], center, 2, 1.0f, MakeVector(0, 1, 0, 0));
  LookAlong(views[7], center, 2, -1.0f, MakeVector(0, 1, 0, 0));
  for (int view = 8; view <= 16; view++) {
    LookAlong(views[view], views[0].eye, 2, -1.0f, MakeVector(0, 1, 0, 1));
  }
  views[17].eye = viewport->eye;
  views[17].target = viewport->target;
  views[17].up = viewport->up;
  // Overhead: above the reflection center at half the height, looking down.
  const float height = float(viewport->overhead_height) * 0.5f;
  views[18].eye.x = center.x;
  views[18].eye.y = height;
  views[18].eye.z = center.z;
  views[18].eye.w = 1.0f;
  views[18].target.x = center.x;
  views[18].target.y = 0.0f;
  views[18].target.z = center.z;
  views[18].target.w = 1.0f;
  SetVector(views[18].up, 0.0f, 0.0f, 1.0f, 1.0f);
  LookAlong(views[19], views[0].eye, 2, -1.0f, MakeVector(0, 1, 0, 1));
}

// Viewport::Set
void ViewportSet(Guest& g, Viewport* viewport, const Vector* eye, const Vector* target,
                 const Vector* up, const Vector* center) {
  viewport->eye = *eye;
  viewport->target = *target;
  viewport->up = *up;
  viewport->reflection_center = *center;
  ViewportUpdateEntries(g, viewport);
}

// Viewport::LookAt
void ViewportLookAt(Guest& g, Viewport* viewport, const Vector* eye, const Vector* target) {
  viewport->eye = *eye;
  viewport->target = *target;
  SetVector(viewport->up, 0.0f, 1.0f, 0.0f, 1.0f);
  viewport->reflection_center = *target;
  ViewportUpdateEntries(g, viewport);
}

// A vector made once: guard bit set, destructor registered with atexit.
void MakeOnce(Guest& g, uint32_t bit, uint32_t vector, const Vector& value, uint32_t at_exit) {
  u32_be* guard = At<u32_be>(game::kViewportVectorGuard);
  const uint32_t bits = *guard;
  if ((bits & bit) != 0) {
    return;
  }
  *At<Vector>(vector) = value;
  *guard = bits | bit;
  g.Call(sub_8258C7E8, at_exit);  // atexit
}

// Viewport::Init: the zoom is for the display's width at tan(62.5 degrees).
void ViewportInit(Guest& g, Viewport* viewport) {
  const double tangent = Tangent(g, std::bit_cast<double>(0x3FF1740AF8400000ull) /* 0x820027D0 */);
  const int32_t width = VideoOutput(g)->width;
  ScalarFloats(g);
  const float zoom = SignedToFloat(width) * float(tangent) * 0.5f;
  ViewportSetZoom(g, viewport, double(zoom));
  ScalarFloats(g);
  g.ctx.f1.f64 = 0.0;
  g.Call(sub_820AA288, viewport);  // Viewport::SetRoll

  CameraPass* main = Pass(0);
  main->near_plane = 1.0f;
  viewport->mode = 0;
  // Each view's far plane: its pass's (views 1-16 are passes 3-18).
  viewport->views[0].unknown_72 = main->far_plane;
  for (int view = 1; view <= 16; view++) {
    viewport->views[view].unknown_72 = Pass(view + 2)->far_plane;
  }
  viewport->views[17].unknown_72 = 10000.0f;
  viewport->views[18].unknown_72 = Pass(19)->far_plane;
  viewport->views[19].unknown_72 = Pass(20)->far_plane;
  for (ViewportView& view : viewport->views) {
    view.unknown_0 = 0;
  }

  MakeOnce(g, 1, game::kViewportOrigin, MakeVector(0, 0, 0, 1), 0x825C01A0);
  MakeOnce(g, 2, game::kViewportTargetOffset, MakeVector(10, 0, 0, 1), 0x825C0198);
  MakeOnce(g, 4, game::kViewportUp, MakeVector(0, 1, 0, 1), 0x825C0190);
  viewport->eye_offset = *At<Vector>(game::kViewportOrigin);
  viewport->target_offset = *At<Vector>(game::kViewportTargetOffset);
  viewport->up_offset = *At<Vector>(game::kViewportUp);
  for (Vector* v : {&viewport->unknown_1728, &viewport->alternate_target_offset, &viewport->last_eye,
                    &viewport->last_target, &viewport->last_up, &viewport->unknown_1808[0],
                    &viewport->unknown_1808[1]}) {
    SetVector(*v, 0, 0, 0, 1);
  }
  viewport->unknown_1864 = viewport->views[0].fov;
  viewport->unknown_1868 = main->near_plane;
  viewport->overhead_height = 8000.0f;
  viewport->views[18].fov = 4.09600019f;
  viewport->views[18].unknown_72 = 8000.0f;
}

uint32_t VirtualAlloc(Guest& g, uint32_t size) {
  return g.Call(sub_82292DD8, 0u, size, 0x1000u, 4u);  // VirtualAlloc(0, size, MEM_COMMIT, PAGE_READWRITE)
}

void VirtualFree(Guest& g, uint32_t address) {
  g.Call(sub_82292D70, address, 0u, 0x8000u);  // VirtualFree(address, 0, MEM_RELEASE)
}

void MemSet(Guest& g, uint32_t address, uint32_t size) {
  g.Call(sub_82293CF8, address, 0u, size);  // memset
}

// Viewports::Init
void ViewportsInit(Guest& g) {
  u32_be* holder = At<u32_be>(game::kViewports);
  *holder = VirtualAlloc(g, sizeof(Viewports));
  MemSet(g, *holder, sizeof(Viewports));
  for (int player = 0; player < 2; player++) {
    const uint32_t viewport = VirtualAlloc(g, sizeof(Viewport));
    GetViewports()->players[player].address = viewport;
    MemSet(g, GetViewports()->players[player].address, sizeof(Viewport));
    ViewportInit(g, GetViewports()->players[player]);
  }
  GetViewports()->split_screen = 0;
}

// Viewports::Release
void ViewportsRelease(Guest& g) {
  for (int player = 0; player < 2; player++) {
    VirtualFree(g, GetViewports()->players[player].address);
  }
  VirtualFree(g, *At<u32_be>(game::kViewports));
  *At<u32_be>(game::kViewports) = 0;
}

// --- The app's camera (once, at boot) ---

constexpr uint32_t kAppCameraCameraVtable = 0x82002768;
constexpr uint32_t kAppCameraListVtable = 0x82002738;

uint32_t OperatorNew(Guest& g, uint32_t size) {
  return g.Call(sub_8258C000, size);  // operator new
}

// AppCamera::Camera::Camera
void AppCameraCameraConstruct(Guest& g, game::AppCameraCamera* camera) {
  CameraPass* base_camera = At<CameraPass>(AddressOf(camera));
  CameraConstruct(g, base_camera);
  base_camera->vtable = kAppCameraCameraVtable;
  for (Vector* v : {&camera->eye, &camera->target, &camera->position, &camera->unknown_448[0],
                    &camera->unknown_448[1], &camera->unknown_480[0], &camera->unknown_480[1],
                    &camera->unknown_480[2]}) {
    v->w = 1.0f;
  }
  for (Vector& v : camera->unknown_560) {
    v.w = 1.0f;
  }
  for (Vector& v : camera->unknown_624) {
    v.w = 1.0f;
  }
  camera->unknown_812 = -45.0f;
  camera->unknown_816 = 45.0f;
  camera->unknown_804 = -89.0f;
  camera->unknown_808 = 89.0f;
  camera->unknown_672 = 45.0f;
  camera->unknown_676 = 0.0900000036f;
  camera->unknown_680 = 1.5f;
  camera->unknown_684 = 0.0f;
  camera->unknown_688 = 30.0f;
  camera->unknown_692 = 200.0f;
  const Vector origin = MakeVector(0, 0, 0, 1);
  camera->unknown_624[0] = origin;
  camera->unknown_624[1] = origin;
  camera->unknown_624[2] = origin;
  camera->eye = origin;
  camera->target = MakeVector(0, 0, 10, 1);
  camera->position = base_camera->position;
  camera->unknown_448[0] = camera->target;
  camera->unknown_448[1] = camera->target;
}

// A std::vector<word> iterator as the game passes one (in a 64-bit
// register: the vector, then the element).
struct WordIterator {
  uint32_t vector;
  uint32_t element;
};
WordIterator Unpack(uint64_t word) { return {uint32_t(word >> 32), uint32_t(word)}; }

// WordVector::Erase's check: both iterators of one vector.
bool ErasableRange(WordIterator first, WordIterator last) {
  return first.vector != 0 && first.vector == last.vector;
}

// WordVector::Erase
void WordVectorErase(Guest& g, game::WordVector* vector, WordIterator first, WordIterator last) {
  if (first.element == last.element) {
    return;
  }
  const int32_t count = int32_t(uint32_t(vector->last.address) - last.element) >> 2;
  const uint32_t bytes = uint32_t(count) << 2;
  if (count > 0) {
    g.Call(sub_8258CAC8, first.element, bytes, last.element, bytes);  // memmove_s(dest, size, src, count)
  }
  vector->last.address = first.element + bytes;
}

// WordVector::Clear
void WordVectorClear(Guest& g, game::WordVector* vector) {
  const uint32_t address = AddressOf(vector);
  WordVectorErase(g, vector, {address, vector->first.address}, {address, vector->last.address});
}

// WordVector::InsertN (sub_820A9300): grows by half, or as needed, through
// MessageVector's allocator (sub_82118650).
void WordVectorInsertN(Guest& g, game::WordVector* vector, uint32_t where, uint32_t count,
                       uint32_t value) {
  constexpr uint32_t kMaxSize = 0x3FFFFFFF;
  auto words = [](uint32_t from, uint32_t to) { return uint32_t(int32_t(to - from) >> 2); };
  auto size = [&] { return vector->first.address == 0 ? 0u : words(vector->first.address, vector->last.address); };
  auto move = [&](uint32_t to, uint32_t from, uint32_t n) {
    g.Call(sub_8258CAC8, to, n * 4, from, n * 4);  // memmove_s(dest, size, src, count)
  };
  auto fill = [&](uint32_t at, uint32_t end) {
    for (; at != end; at += 4) {
      *At<u32_be>(at) = value;
    }
  };
  const uint32_t capacity = vector->first.address == 0 ? 0 : words(vector->first.address, vector->end.address);
  if (count == 0) {
    return;
  }
  if (kMaxSize - size() < count) {
    g.Call(sub_821193E8);  // The length error.
    return;
  }
  if (capacity < size() + count) {
    const uint32_t grow = capacity >> 1;
    uint32_t new_capacity = 0;
    if (kMaxSize - grow >= capacity) {
      new_capacity = grow + capacity;
    }
    if (new_capacity < size() + count) {
      new_capacity = size() + count;
    }
    const uint32_t block = g.Call(sub_82118650, new_capacity, 0u);  // MessageVector::Allocate
    const uint32_t before = words(vector->first.address, where);
    const uint32_t inserted = block + before * 4;
    if (before != 0) {
      move(block, vector->first.address, before);
    }
    fill(inserted, inserted + count * 4);
    const uint32_t after = words(where, vector->last.address);
    if (after != 0) {
      move(inserted + count * 4, where, after);
    }
    const uint32_t old_block = vector->first.address;
    const uint32_t new_size = size() + count;
    if (old_block != 0) {
      g.Call(sub_8258C868, old_block);  // operator delete
    }
    vector->first.address = block;
    vector->end.address = block + new_capacity * 4;
    vector->last.address = block + new_size * 4;
    return;
  }
  const uint32_t last = vector->last.address;
  const uint32_t after = words(where, last);
  if (after < count) {
    // Fewer words after `where` than copies.
    if (after != 0) {
      move(where + count * 4, where, after);
    }
    fill(vector->last.address, vector->last.address + (count - words(where, vector->last.address)) * 4);
    vector->last.address = vector->last.address + count * 4;
    fill(where, vector->last.address - count * 4);
    return;
  }
  const uint32_t tail = last - count * 4;
  if (count != 0) {
    move(vector->last.address, tail, words(tail, last));
  }
  vector->last.address = vector->last.address + words(tail, last) * 4;
  const int32_t middle = int32_t(tail - where) >> 2;
  if (middle > 0) {
    move(last - uint32_t(middle) * 4, where, uint32_t(middle));
  }
  fill(where, where + count * 4);
}

// WordVector::Insert (sub_820A9650): returns where the value went.
WordIterator WordVectorInsert(Guest& g, game::WordVector* vector, WordIterator where,
                              uint32_t value) {
  const uint32_t first = vector->first.address;
  uint32_t offset = 0;
  if (first != 0 && (int32_t(vector->last.address - first) >> 2) != 0) {
    offset = uint32_t(int32_t(where.element - first) >> 2);
  }
  WordVectorInsertN(g, vector, where.element, 1, value);
  return {AddressOf(vector), vector->first.address + offset * 4};
}

// WordVector::PushBack (sub_820A9730)
void WordVectorPushBack(Guest& g, game::WordVector* vector, uint32_t value) {
  const uint32_t first = vector->first.address;
  const uint32_t size = first == 0 ? 0 : uint32_t(int32_t(vector->last.address - first) >> 2);
  if (first != 0 && size < uint32_t(int32_t(vector->end.address - first) >> 2)) {
    *At<u32_be>(vector->last.address) = value;
    vector->last.address = vector->last.address + 4;
    return;
  }
  WordVectorInsert(g, vector, {AddressOf(vector), vector->last.address}, value);
}

// AppCameraList::AppCameraList
void AppCameraListConstruct(Guest& g, game::AppCameraList* list) {
  list->vtable = kAppCameraListVtable;
  game::WordVector* vector = At<game::WordVector>(OperatorNew(g, sizeof(game::WordVector)));
  if (vector != nullptr) {
    vector->first.address = 0;
    vector->last.address = 0;
    vector->end.address = 0;
  }
  list->vector = AddressOf(vector);
  if (vector != nullptr) {
    WordVectorClear(g, vector);
  } else {
    g.Call(sub_820A9110, vector);  // WordVector::Clear (on no vector: the original's checks)
  }
}

// AppCameraList::Add (its virtual 1)
void AppCameraListAdd(Guest& g, game::AppCameraList* list, uint32_t entry) {
  if (entry != 0) {
    WordVectorPushBack(g, At<game::WordVector>(list->vector), entry);
  }
}

// AppCamera::AppCamera's frame: the handlers' key and delegates.
struct AppCameraFrame {
  uint8_t unknown_0[80];
  u32_be key[2];
  uint8_t unknown_88[24];
  game::app::MemberDelegate delegates[3];
  uint8_t unknown_160[64];
};
GUEST_OFFSET(AppCameraFrame, key, 80);
GUEST_OFFSET(AppCameraFrame, delegates, 112);
GUEST_SIZE(AppCameraFrame, 224);

// AppCamera::AppCamera
void AppCameraConstruct(Guest& g, game::AppCamera* app_camera, const game::AppCameraSetUp* set_up) {
  app_camera->unknown_4 = 0;
  app_camera->vtable_8 = 0x82002638;
  app_camera->vtable_12 = 0x82002648;
  app_camera->vtable = 0x82002670;
  app_camera->vtable_8 = 0x82002660;
  app_camera->vtable_12 = 0x82002654;
  app_camera->services = set_up->services;
  ScalarFloats(g);
  for (Vector& v : app_camera->unknown_48) {
    v.w = 1.0f;
  }
  for (Vector& v : app_camera->unknown_96) {
    v.w = 1.0f;
  }
  for (Vector& v : app_camera->unknown_240) {
    v.w = 1.0f;
  }
  game::AppCameraCamera* camera = At<game::AppCameraCamera>(OperatorNew(g, sizeof(game::AppCameraCamera)));
  if (camera != nullptr) {
    AppCameraCameraConstruct(g, camera);
  }
  app_camera->camera = camera;
  game::AppCameraList* list = At<game::AppCameraList>(OperatorNew(g, sizeof(game::AppCameraList)));
  if (list != nullptr) {
    AppCameraListConstruct(g, list);
  }
  app_camera->list = AddressOf(list);
  uint32_t entry = OperatorNew(g, 16);
  if (entry != 0) {
    entry = g.Call(sub_820A7568, entry);  // AppCameraEntry::AppCameraEntry
  }
  g.CallVirtual(At<uint8_t>(app_camera->list), 1, entry);  // AppCameraList::Add
  ScalarFloats(g);
  g.ctx.f1.f64 = double(45.0f);
  g.CallVirtual(app_camera->camera.get(), 1);  // Camera::SetFieldOfView
  app_camera->unknown_316 = 0;
  app_camera->unknown_320 = 0;
  app_camera->unknown_340 = 0;
  app_camera->unknown_324 = 1;
  app_camera->unknown_328 = 1;
  app_camera->unknown_332 = 10;
  app_camera->unknown_336 = 10;
  app_camera->unknown_344 = 2;

  // The screen: the services' virtual 1, then that's virtual 3.
  const uint32_t services = set_up->services;
  const uint32_t video = g.CallVirtual(At<uint8_t>(services), 1);
  const DisplaySettings* screen = At<DisplaySettings>(g.CallVirtual(At<uint8_t>(video), 3));
  CameraPass* base_camera = At<CameraPass>(app_camera->camera.address);
  SetVector(base_camera->position, 0.0f, -10.0f, -10.0f, 1.0f);
  SetVector(At<CameraPass>(app_camera->camera.address)->angles, 0.0f, 0.0f, 0.0f, 1.0f);
  g.ctx.f1.f64 = 0.0;
  g.CallVirtual(app_camera->camera.get(), 0, uint32_t(int32_t(screen->width)),
                uint32_t(int32_t(screen->height)));  // Camera::SetViewportSize
  ScalarFloats(g);
  g.ctx.f1.f64 = double(45.0f);
  g.CallVirtual(app_camera->camera.get(), 1);  // Camera::SetFieldOfView

  // The handlers on the app's events. Each delegate but the last is destroyed after its
  // call: its vtable put back to the base.
  StackFrame frame(g.ctx, sizeof(AppCameraFrame));
  AppCameraFrame* f = At<AppCameraFrame>(frame.Local(0));
  static constexpr struct {
    uint32_t slot;
    uint32_t function;
  } kHandlers[3] = {{4, 0x820A87D0}, {3, 0x820A87B0}, {1, 0x820A87C0}};
  for (int i = 0; i < 3; i++) {
    if (i > 0) {
      f->delegates[i - 1].vtable = game::app::MemberDelegate::kBaseVtable;
    }
    game::app::MemberDelegate& delegate = f->delegates[i];
    delegate.vtable = game::app::MemberDelegate::kVtable;
    delegate.object = AddressOf(app_camera);
    delegate.function = kHandlers[i].function;
    delegate.adjustment = 0;
    f->key[0] = 0;
    f->key[1] = 0;
    g.CallVirtual(At<uint8_t>(set_up->events), kHandlers[i].slot, f->key, &delegate);
  }
}



}  // namespace

#define SBX_CAMERAS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();             \
  if (!On()) {                     \
    __imp__##name(ctx, base);      \
    return;                        \
  }                                \
  Guest g(ctx, base);

// CameraPasses::Init: the words are cleared except render target 12's.
extern "C" REX_FUNC(sub_8209FAB0) {
  SBX_CAMERAS_FALLBACK(sub_8209FAB0)
  u32_be* words = &Words()->mode;
  for (int i = 0; i < 16; i++) {
    if (i != 1) {
      words[i] = 0;
    }
  }
  PassesInitPasses(g);
}

// CameraPass::Enable: r3 the pass. Returns it.
extern "C" REX_FUNC(sub_820A0B50) {
  SBX_CAMERAS_FALLBACK(sub_820A0B50)
  PassEnable(At<CameraPass>(ctx.r3.u32));
}

// Viewport::Update: r3 the viewport.
extern "C" REX_FUNC(sub_820AADF8) {
  SBX_CAMERAS_FALLBACK(sub_820AADF8)
  ViewportUpdateEntries(g, At<Viewport>(ctx.r3.u32));
}

// CameraPasses::Mode: r3 which (1). Returns the mode (-1 for others).
extern "C" REX_FUNC(sub_8209F810) {
  SBX_CAMERAS_FALLBACK(sub_8209F810)
  ctx.r3.u64 = uint64_t(int64_t(PassesMode(ctx.r3.s32)));
}

// CameraPasses::SetMode: r3 which (1), r4 the mode.
extern "C" REX_FUNC(sub_8209F830) {
  SBX_CAMERAS_FALLBACK(sub_8209F830)
  PassesSetMode(g, ctx.r3.s32, ctx.r4.s32);
}

// CameraPasses::RenderTarget: r3 the id. Returns the texture.
extern "C" REX_FUNC(sub_8209F8A0) {
  SBX_CAMERAS_FALLBACK(sub_8209F8A0)
  ctx.r3.u64 = RenderTarget(ctx.r3.u32);
}

// RecordClear: r4 the sort key, r5 the flags, r6 the color, r7 the depth.
extern "C" REX_FUNC(sub_8209FB30) {
  SBX_CAMERAS_FALLBACK(sub_8209FB30)
  RecordClear(g, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// CameraPass::RecordViewport: r3 the pass, r4 the sort key.
extern "C" REX_FUNC(sub_820A0B60) {
  SBX_CAMERAS_FALLBACK(sub_820A0B60)
  PassRecordViewport(g, At<CameraPass>(ctx.r3.u32), ctx.r4.u32);
}

// CameraPass::ReleaseSurfaces: r3 the pass.
extern "C" REX_FUNC(sub_820A0F98) {
  SBX_CAMERAS_FALLBACK(sub_820A0F98)
  PassReleaseSurfaces(g, At<CameraPass>(ctx.r3.u32));
}

// CameraPass::RecordBegin and RecordEnd: r3 the pass.
extern "C" REX_FUNC(sub_820A1018) {
  SBX_CAMERAS_FALLBACK(sub_820A1018)
  PassRecordBegin(g, At<CameraPass>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_820A1F88) {
  SBX_CAMERAS_FALLBACK(sub_820A1F88)
  PassRecordEnd(g, At<CameraPass>(ctx.r3.u32));
}

// CameraPasses::InitPasses.
extern "C" REX_FUNC(sub_8209FA58) {
  SBX_CAMERAS_FALLBACK(sub_8209FA58)
  PassesInitPasses(g);
}

// CameraPasses::MakeRenderTarget: r3 the id.
extern "C" REX_FUNC(sub_8209FCE8) {
  SBX_CAMERAS_FALLBACK(sub_8209FCE8)
  MakeRenderTarget(g, ctx.r3.u32);
}

// CameraPass::SetUpSurfaces: r3 the pass.
extern "C" REX_FUNC(sub_820A3160) {
  SBX_CAMERAS_FALLBACK(sub_820A3160)
  PassSetUpSurfaces(g, At<CameraPass>(ctx.r3.u32));
}

// CameraPass::Init: r3 the pass, r4 its type. Returns 0.
extern "C" REX_FUNC(sub_820A3FD8) {
  SBX_CAMERAS_FALLBACK(sub_820A3FD8)
  PassInit(g, At<CameraPass>(ctx.r3.u32), ctx.r4.s32);
  ctx.r3.u64 = 0;
}




extern "C" REX_FUNC(sub_820AA330) {
  SBX_CAMERAS_FALLBACK(sub_820AA330)
  PassSetZoom(g, At<CameraPass>(ctx.r3.u32), ctx.f1.f64);
}

// Viewports::Release.
extern "C" REX_FUNC(sub_820AA3E8) {
  SBX_CAMERAS_FALLBACK(sub_820AA3E8)
  ViewportsRelease(g);
}

// Viewport::UpdateEntries: r3 the viewport.
extern "C" REX_FUNC(sub_820AA508) {
  SBX_CAMERAS_FALLBACK(sub_820AA508)
  ViewportUpdateEntries(g, At<Viewport>(ctx.r3.u32));
}

// Viewport::Set: r3 the viewport, r4-r7 the eye, target, up and reflection center.
extern "C" REX_FUNC(sub_820AAE00) {
  SBX_CAMERAS_FALLBACK(sub_820AAE00)
  ViewportSet(g, At<Viewport>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
              At<Vector>(ctx.r6.u32), At<Vector>(ctx.r7.u32));
}

// Viewport::SetZoom: r3 the viewport, f1 the zoom.
extern "C" REX_FUNC(sub_820AAE48) {
  SBX_CAMERAS_FALLBACK(sub_820AAE48)
  ViewportSetZoom(g, At<Viewport>(ctx.r3.u32), ctx.f1.f64);
}

// Viewport::LookAt: r3 the viewport, r4 the eye, r5 the target.
extern "C" REX_FUNC(sub_820AAF20) {
  SBX_CAMERAS_FALLBACK(sub_820AAF20)
  ViewportLookAt(g, At<Viewport>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}

// Viewport::Init: r3 the viewport.
extern "C" REX_FUNC(sub_820AAFA8) {
  SBX_CAMERAS_FALLBACK(sub_820AAFA8)
  ViewportInit(g, At<Viewport>(ctx.r3.u32));
}

// Viewports::Init.
extern "C" REX_FUNC(sub_820AB310) {
  SBX_CAMERAS_FALLBACK(sub_820AB310)
  ViewportsInit(g);
}

// Camera::SetViewportSize (the camera's virtual 0): r3 the camera, r4, r5 the size.
extern "C" REX_FUNC(sub_82578BD0) {
  SBX_CAMERAS_FALLBACK(sub_82578BD0)
  CameraSetViewportSize(g, At<CameraPass>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// Camera::Update (the camera's virtual 2): r3 the camera.
extern "C" REX_FUNC(sub_82578C38) {
  SBX_CAMERAS_FALLBACK(sub_82578C38)
  CameraUpdate(g, At<CameraPass>(ctx.r3.u32));
}

// Camera::Camera: r3 the camera. Returns it.
extern "C" REX_FUNC(sub_82578EB0) {
  SBX_CAMERAS_FALLBACK(sub_82578EB0)
  CameraPass* camera = At<CameraPass>(ctx.r3.u32);
  CameraConstruct(g, camera);
  ctx.r3.u64 = AddressOf(camera);
}

// AppCamera::AppCamera: r3 the object, r4 its set-up. Returns it.
extern "C" REX_FUNC(sub_820A8B00) {
  SBX_CAMERAS_FALLBACK(sub_820A8B00)
  game::AppCamera* app_camera = At<game::AppCamera>(ctx.r3.u32);
  AppCameraConstruct(g, app_camera, At<game::AppCameraSetUp>(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(app_camera);
}

// WordVector::Erase: r3 the iterator out, r4 the vector, r5 and r6 the
// first and last iterators. Returns the out, set to the first. The
// iterators' checks (a trap) are the original's.
extern "C" REX_FUNC(sub_820A8EF8) {
  SBX_CAMERAS_FALLBACK(sub_820A8EF8)
  const WordIterator first = Unpack(ctx.r5.u64);
  const WordIterator last = Unpack(ctx.r6.u64);
  if (!ErasableRange(first, last)) {
    __imp__sub_820A8EF8(ctx, base);
    return;
  }
  const uint32_t out = ctx.r3.u32;
  const uint64_t first_word = ctx.r5.u64;
  // The iterators kept in the caller's frame, as the original does.
  *At<guest::be<uint64_t>>(ctx.r1.u32 + 32) = first_word;
  *At<guest::be<uint64_t>>(ctx.r1.u32 + 40) = ctx.r6.u64;
  WordVectorErase(g, At<game::WordVector>(ctx.r4.u32), first, last);
  *At<guest::be<uint64_t>>(out) = first_word;
  ctx.r3.u64 = out;
}

// WordVector::InsertN: r3 the vector, r4 where (an iterator: its element in
// the low word), r5 how many, r6 the value's address.
extern "C" REX_FUNC(sub_820A9300) {
  SBX_CAMERAS_FALLBACK(sub_820A9300)
  WordVectorInsertN(g, At<game::WordVector>(ctx.r3.u32), Unpack(ctx.r4.u64).element, ctx.r5.u32,
                    *At<u32_be>(ctx.r6.u32));
}

// WordVector::Insert: r3 the iterator out, r4 the vector, r5 where, r6 the
// value's address. Returns the out.
extern "C" REX_FUNC(sub_820A9650) {
  SBX_CAMERAS_FALLBACK(sub_820A9650)
  const uint32_t out = ctx.r3.u32;
  const WordIterator at = WordVectorInsert(g, At<game::WordVector>(ctx.r4.u32), Unpack(ctx.r5.u64),
                                           *At<u32_be>(ctx.r6.u32));
  *At<guest::be<uint64_t>>(out) = (uint64_t(at.vector) << 32) | at.element;
  ctx.r3.u64 = out;
}

// WordVector::PushBack: r3 the vector, r4 the value's address.
extern "C" REX_FUNC(sub_820A9730) {
  SBX_CAMERAS_FALLBACK(sub_820A9730)
  WordVectorPushBack(g, At<game::WordVector>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// CubeTexture::GetCubeMapSurface: r3 the texture, r4 the face, r5 the
// level. Returns the surface, or 0.
extern "C" REX_FUNC(sub_822A3238) {
  SBX_CAMERAS_FALLBACK(sub_822A3238)
  ctx.r3.u64 = CubeMapSurface(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// WordVector::Clear: r3 the vector. Its first past its last (a trap) runs
// the original.
extern "C" REX_FUNC(sub_820A9110) {
  SBX_CAMERAS_FALLBACK(sub_820A9110)
  game::WordVector* vector = At<game::WordVector>(ctx.r3.u32);
  if (uint32_t(vector->first.address) > uint32_t(vector->last.address)) {
    __imp__sub_820A9110(ctx, base);
    return;
  }
  WordVectorClear(g, vector);
}

// AppCameraList::AppCameraList: r3 the list. Returns it.
extern "C" REX_FUNC(sub_820A97D8) {
  SBX_CAMERAS_FALLBACK(sub_820A97D8)
  game::AppCameraList* list = At<game::AppCameraList>(ctx.r3.u32);
  AppCameraListConstruct(g, list);
  ctx.r3.u64 = AddressOf(list);
}

// AppCameraList::Add (its virtual 1): r3 the list, r4 the entry.
extern "C" REX_FUNC(sub_820A9840) {
  SBX_CAMERAS_FALLBACK(sub_820A9840)
  AppCameraListAdd(g, At<game::AppCameraList>(ctx.r3.u32), ctx.r4.u32);
}

// AppCamera::Camera::Camera: r3 the camera. Returns it.
extern "C" REX_FUNC(sub_820A9DE0) {
  SBX_CAMERAS_FALLBACK(sub_820A9DE0)
  game::AppCameraCamera* camera = At<game::AppCameraCamera>(ctx.r3.u32);
  AppCameraCameraConstruct(g, camera);
  ctx.r3.u64 = AddressOf(camera);
}



// Called by the wrappers in debug/frame_state_diff.cpp and subtick/car_transforms.cpp.

// CameraPasses::RecordBegins (sub_8209F998).
void hooks::NativeCameras_RecordBegins(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_8209F998(ctx, base);
    return;
  }
  Guest g(ctx, base);
  PassesRecordBegins(g);
}

// CameraPasses::RecordEnds (sub_8209F9F8).
void hooks::NativeCameras_RecordEnds(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_8209F9F8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  PassesRecordEnds(g);
}

// CameraPass::Disable (sub_820A0B40): r3 the pass.
void hooks::NativeCameras_Disable(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_820A0B40(ctx, base);
    return;
  }
  Guest g(ctx, base);
  PassDisable(At<CameraPass>(ctx.r3.u32));
}

// CameraPasses::EnableForView (sub_820AA160).
void hooks::NativeCameras_EnableForView(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_820AA160(ctx, base);
    return;
  }
  Guest g(ctx, base);
  EnableForView();
}

// CameraPass::Update (sub_820A3B98): r3 the pass.
void hooks::NativeCameras_PassUpdate(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_820A3B98(ctx, base);
    return;
  }
  Guest g(ctx, base);
  PassUpdate(g, At<CameraPass>(ctx.r3.u32));
}
