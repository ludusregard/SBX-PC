// The cameras: the graphics library's camera class, the game's 21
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

#include "base/float_convert.h"
#include "game/cameras.h"
#include "game/command_list.h"
#include "game/memory.h"
#include "game/race_camera.h"
#include "game/matrix_math.h"
#include "game/memory.h"
#include "game/std_types.h"
#include "game/vector_ops.h"

#include "game/app.h"
#include "game/c_runtime.h"
#include "game/course_options.h"
#include "game/input.h"
#include "game/render_services.h"

#include "base/settings.h"
#include "game/vector_unit.h"
#include "game/video_output.h"
#include "game/xapi.h"
#include "game/app_start_up.h"
#include "game/sound_cues.h"
#include "renderer/buffers.h"
#include "renderer/device_calls.h"
#include "renderer/device_resources.h"
#include "renderer/resource_hooks.h"
#include "subtick/car_transforms.h"

#include <simde/x86/sse4.1.h>

#include <bit>
#include <climits>
#include <cmath>


namespace {
using game::SurfaceParameters;
using game::ViewportSetZoom;
using game::PassSetZoom;
using game::ViewportsRelease;
using game::ViewportsInit;
using game::ViewportUpdateEntries;
using game::ViewportSet;
using game::ViewportLookAt;
using game::CameraPassesRenderTarget;
using game::CommandListRecordClear;
using game::CameraPassEnable;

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


// --- Float modes and the game's float steps ---

using game::vu::ScalarFloats;
using game::vu::VectorFloats;

constexpr float kPi = 3.14159274f;             // 0x40490FDB
constexpr float kTwoPi = 6.28318548f;          // 0x82001F80
constexpr float kInverseTwoPi = 0.159154937f;  // 0x82001F7C

// An angle brought into -pi..pi the camera class's way: the nearest whole
// turn taken off (fused, rounded once).
float WrapAngle(float angle) {
  const float shifted = std::copysign(kPi, angle) + angle;
  const float turns = shifted * kInverseTwoPi;
  const float whole_turns = float(double(base::TruncateToInt32(double(turns))));
  return -float(std::fma(double(whole_turns), double(kTwoPi), -double(angle)));
}

// Integers to float through double: words taken as unsigned or signed.
float UnsignedToFloat(uint32_t value) { return float(double(int64_t(value))); }
float SignedToFloat(int32_t value) { return float(double(int64_t(value))); }

// --- The vector unit ---

using game::vu::Cross;
using game::vu::Dot3;
using game::vu::Load;
using game::vu::Normalize;
using game::vu::Store;
using game::vu::Vec;
using game::vu::X;

// The dot of all four in every lane.
Vec Dot4(Vec a, Vec b) { return simde_mm_dp_ps(a, b, 0xFF); }

// The high or low halves of a and b interleaved (a's
// first).
Vec MergeHigh(Vec a, Vec b) {
  return simde_mm_castsi128_ps(simde_mm_unpackhi_epi32(simde_mm_castps_si128(b), simde_mm_castps_si128(a)));
}
Vec MergeLow(Vec a, Vec b) {
  return simde_mm_castsi128_ps(simde_mm_unpacklo_epi32(simde_mm_castps_si128(b), simde_mm_castps_si128(a)));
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

using game::Identity;

// --- The matrix math and the C runtime's (recompiled) ---

using game::MatrixCopy;
using game::MatrixMultiply;

void RotationX(Guest& g, Matrix* out, float angle) {
  g.ctx.fpscr.disableFlushMode();
  game::MatrixRotationX(out, double(angle));
}
void RotationY(Guest& g, Matrix* out, float angle) {
  g.ctx.fpscr.disableFlushMode();
  game::MatrixRotationY(out, double(angle));
}
void RotationZ(Guest& g, Matrix* out, float angle) {
  g.ctx.fpscr.disableFlushMode();
  game::MatrixRotationZ(out, double(angle));
}

double Tangent(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.ctx.f1.f64 = game::crt::Tan(g, g.ctx.f1.f64);  // tan
  return g.ctx.f1.f64;
}

double ArcTangent(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.ctx.f1.f64 = game::crt::ArcTan(g, g.ctx.f1.f64);  // atan
  return g.ctx.f1.f64;
}

// --- The camera class (Camera, vtable 0x82001E98) ---

constexpr uint32_t kCameraVtable = 0x82001E98;

void BuildProjection(Guest& g, CameraPass* camera) {
  // Camera::BuildProjection
  game::CameraBuildProjection(g, camera, &camera->field_of_view, &camera->aspect, &camera->far_plane,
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
  f->view = Identity();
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
  float half_angle_sine, half_angle_cosine;
  game::SinCos(double(float(camera->field_of_view) * 0.5f), &half_angle_sine, &half_angle_cosine);
  f->half_angle_cosine = half_angle_cosine;
  f->half_angle_sine = half_angle_sine;
  ScalarFloats(g);
  camera->view_scale = float(camera->height) * 0.5f / float(f->half_angle_cosine) * float(f->half_angle_sine);
}

}  // namespace

// Camera::Camera
void game::CameraConstruct(Guest& g, CameraPass* camera) {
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

namespace {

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


void ReleaseResource(Guest& g, uint32_t resource) {
  renderer::device::Release(g,
                            At<renderer::device::ResourceHeader>(resource));  // Resource::Release
}

// The display settings, through the video output.
DisplaySettings* VideoOutput(Guest& g) {
  const uint32_t display = *At<u32_be>(game::kDisplay);
  const uint32_t mode = g.CallVirtual(At<uint8_t>(display), game::DisplaySlots::kVideoOutput);
  return At<DisplaySettings>(g.CallVirtual(At<uint8_t>(mode), game::VideoOutputSlots::kSettings));
}

// CameraPass::Disable and Enable.
void PassDisable(CameraPass* pass) { pass->enabled = 0; }

}  // namespace

// CameraPass::ReleaseSurfaces: types 3, 4 and 10-20 release their color and
// depth surfaces (the screen's are the device's, the cube faces' pass 4's).
void game::CameraPassReleaseSurfaces(Guest& g, CameraPass* pass) {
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

namespace {

Viewports* GetViewports() { return At<Viewports>(*At<u32_be>(game::kViewports)); }

// CameraPasses::EnableForView: the mirror (3) only in the cockpit and hood views, the
// reflection's other five faces only in the cube's mode.
void EnableForView() {
  if (GetViewports()->split_screen == 0) {
    for (int index : {0, 10, 11, 12, 19, 20}) {
      CameraPassEnable(Pass(index));
    }
    const int32_t mode = int32_t(uint32_t(GetViewports()->players[0]->mode));
    if (mode == 2 || mode == 1) {
      CameraPassEnable(Pass(3));
    }
  } else {
    for (int index : {1, 2, 13, 14, 15, 16, 17, 18, 20}) {
      CameraPassEnable(Pass(index));
    }
  }
  const int last = uint32_t(PassesMode(1)) == 1 ? 9 : 4;
  for (int index = 4; index <= last; index++) {
    CameraPassEnable(Pass(index));
  }
}

// --- The command list ---

// The render manager's scene.
uint8_t* RenderScene(Guest& g) {
  const uint32_t manager = *At<u32_be>(game::kRenderManager);
  return At<uint8_t>(g.CallVirtual(At<uint8_t>(manager), game::RenderManagerSlots::kScene));
}

// The scene's command list.
uint32_t Commands(Guest& g) { return g.CallVirtual(RenderScene(g), game::RenderSceneSlots::kCommandList); }

// A chunk handed to the render queue with a sort key.
void Submit(Guest& g, const CommandChunkHeader* chunk, uint32_t key) {
  const uint32_t queue = g.CallVirtual(RenderScene(g), game::RenderSceneSlots::kRenderQueue);
  ScalarFloats(g);
  g.ctx.f1.f64 = 0.0;
  g.CallVirtual(At<uint8_t>(queue), game::RenderQueueSlots::kSubmit, chunk, key);
}

// CommandList::OpenChunk, AllocateSlots, AllocateBytes and CloseChunk.
void OpenChunk(Guest& g, uint32_t list) { game::CommandListOpenChunk(g, At<game::CommandList>(list)); }
void CloseChunk(Guest& g, uint32_t list) { game::CommandListCloseChunk(At<game::CommandList>(list)); }
template <typename T>
T* AllocateSlot(Guest& g, uint32_t list) {
  return At<T>(game::CommandListTake(g, At<game::CommandList>(list), 1u));
}
template <typename T>
T* AllocateBytes(Guest& g, uint32_t list, uint32_t bytes) {
  return At<T>(game::CommandListTakeBytes(g, At<game::CommandList>(list), bytes, 0u));
}

// A chunk's header (kind 5).
CommandChunkHeader* AddHeader(Guest& g, uint32_t list) {
  CommandChunkHeader* header = AllocateSlot<CommandChunkHeader>(g, list);
  header->kind = 5;
  header->link = 0;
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
  clear->stencil = 0;
  clear->rect_count = 0;
  clear->unknown_0 = 0;
  clear->z = depth;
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


// CameraPass::RecordViewport
void PassRecordViewport(Guest& g, const CameraPass* pass, uint32_t key) {
  const uint32_t list = Commands(g);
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
  const uint32_t list = Commands(g);
  const int32_t type = pass->type;
  if (type == 3 || type == 4 || type == 19) {
    OpenChunk(g, list);
    CommandChunkHeader* header = AddHeader(g, list);
    AddTargets(g, list, pass, true);
    AddCommand(g, list, 26, 1);
    ClearItem* clear = AllocateBytes<ClearItem>(g, list, sizeof(ClearItem));
    clear->flags = 49;
    clear->color = pass->clear_color;
    clear->stencil = 0;
    clear->rect_count = 0;
    clear->unknown_0 = 0;
    ScalarFloats(g);
    clear->z = UnsignedToFloat(pass->clear_depth);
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
  ResolveItem* resolve = At<ResolveItem>(game::CommandListTakeResolve(g, At<game::CommandList>(list), 0u));  // CommandList::AllocateResolve
  resolve->flags = 2;
  resolve->resolve_flags = mode;
  const uint32_t texture = CameraPassesRenderTarget(id);
  resolve->level = 0;
  resolve->slice = face;
  resolve->unknown_52 = 0;
  resolve->clear_z = 0.0f;
  resolve->texture = texture;
  resolve->clear_color[0] = 0;
  resolve->clear_color[1] = 0;
  resolve->clear_color[2] = 0;
  resolve->clear_color[3] = 255;
  resolve->color_format = 0x18280186;
  resolve->target_index = 0;
  resolve->depth_format = 0x1A220197;
}

// CameraPass::RecordEnd: resolves what the pass drew into its render target; the shadow
// and effect passes then set the render state back.
void PassRecordEnd(Guest& g, CameraPass* pass) {
  const uint32_t list = Commands(g);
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
  const float place_x = X(Dot3(eye, side));
  const float place_y = X(Dot3(eye, up));
  const float place_z = X(Dot3(eye, forward));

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
  return game::VideoOutputLockDevice(g, VideoOutput(g));  // VideoOutput::LockDevice
}
void UnlockDevice(Guest& g, u32_be* device) {
  game::VideoOutputUnlockDevice(g, VideoOutput(g), device);  // VideoOutput::UnlockDevice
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
  const uint32_t old = CameraPassesRenderTarget(id);
  if (old != 0) {
    ReleaseResource(g, old);
  }
  u32_be* word = RenderTargetWord(id);
  if (word != nullptr) {
    const RenderTargetSpec& spec = kRenderTargetSpecs[id];
    const bool cube = id == 1 && Words()->mode == 1;
    // Device::CreateTexture(width, height, depth, levels, usage, format, 0, type).
    *word =
        renderer::device::CreateTextureOfType(g, spec.width, spec.height, cube ? 6u : 1u, 1u, 1u,
                                              spec.format, 0u, cube ? kTextureCube : kTexture2D);
  }
  UnlockDevice(g, &f->device);
}

uint32_t SurfaceLevel(Guest& g, uint32_t texture) {
  return renderer::device::TextureSurfaceLevel(g, texture,
                                               0u);  // Texture::GetSurfaceLevel(texture, 0)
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
  renderer::device::GetTextureLevelPlace(At<renderer::device::TextureHeader>(texture), face, level,
                                         &frame->answers[7], &frame->answers[6], &frame->answers[5],
                                         &frame->answers[4], &frame->answers[3], &frame->answers[2],
                                         &frame->answers[1], &frame->answers[0]);
  TextureSurface* surface = At<TextureSurface>(
      game::memory::AllocateByAttributes(g, uint32_t(sizeof(TextureSurface)), kAllocFlags));
  if (surface == nullptr) {
    return 0;
  }
  surface->texture = texture;
  surface->header = TextureSurface::kSurfaceType |
                    (*At<u32_be>(texture) & TextureSurface::kKeptHeaderBit);
  surface->references = 1;
  surface->unknown_20 = 0xFFFF0000u;
  surface->location = (surface->location & 0x003FFFFFu) | ((level & 0xF) << 28) | ((face & 0x3F) << 22);
  renderer::device::AddRef(At<renderer::device::ResourceHeader>(texture));  // AddRef
  return AddressOf(surface);
}

uint32_t CubeFaceSurface(Guest& g, uint32_t texture, uint32_t face) {
  return CubeMapSurface(g, texture, face, 0);
}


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
  return renderer::device::CreateSurface(g, uint32_t(int32_t(pass->viewport_width)),
                                         uint32_t(int32_t(pass->viewport_height)), format, samples,
                                         AddressOf(parameters));
}

// CameraPass::SetUpSurfaces: the screen's passes (0-2) use the device's own surfaces and
// the cube's other faces (5-9) the cube's face. The render target's first level is
// taken and dropped, as the game does.
void PassSetUpSurfaces(Guest& g, CameraPass* pass) {
  CameraPassReleaseSurfaces(g, pass);
  const int32_t type = pass->type;
  uint32_t color = 0;
  uint32_t depth = 0;
  StackFrame frame(g.ctx, sizeof(SurfacesFrame));
  SurfacesFrame* f = At<SurfacesFrame>(frame.Local(0));
  f->device = 0;
  if (type >= 0 && type <= 2) {
    f->device = LockDevice(g);
    color = renderer::device::calls::GetRenderTarget(g, uint32_t(f->device), 0u);  // Device::GetRenderTarget(0)
    depth = renderer::device::calls::GetDepthStencil(g, uint32_t(f->device));      // Device::GetDepthStencilSurface
    UnlockDevice(g, &f->device);
  } else if (type >= 5 && type <= 9) {
    if (uint32_t(PassesMode(1)) == 1) {
      const uint32_t face = CubeFaceSurface(g, CameraPassesRenderTarget(1), uint32_t(type - 4));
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
        SurfaceLevel(g, CameraPassesRenderTarget(1));
      } else if (mode == 1) {
        CubeFaceSurface(g, CameraPassesRenderTarget(1), 0);
      }
    } else {
      SurfaceLevel(g, CameraPassesRenderTarget(id));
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
  subtick::CameraPassUpdate(g, pass);  // CameraPass::Update (subtick's wrapper)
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




// A vector made once: guard bit set, destructor registered with atexit.
void MakeOnce(Guest& g, uint32_t bit, uint32_t vector, const Vector& value, uint32_t at_exit) {
  u32_be* guard = At<u32_be>(game::kViewportVectorGuard);
  const uint32_t bits = *guard;
  if ((bits & bit) != 0) {
    return;
  }
  *At<Vector>(vector) = value;
  *guard = bits | bit;
  game::crt::AtExit(g, at_exit);  // atexit
}

// Viewport::Init: the zoom is for the display's width at tan(62.5 degrees).
void ViewportInit(Guest& g, Viewport* viewport) {
  const double tangent = Tangent(g, std::bit_cast<double>(0x3FF1740AF8400000ull) /* 0x820027D0 */);
  const int32_t width = VideoOutput(g)->width;
  ScalarFloats(g);
  const float zoom = SignedToFloat(width) * float(tangent) * 0.5f;
  ViewportSetZoom(g, viewport, double(zoom));
  ScalarFloats(g);
  game::ViewportSetRoll(viewport, float(0.0));  // Viewport::SetRoll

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
  return game::memory::AllocateVirtual(g, 0u, size, 0x1000u, 4u);  // VirtualAlloc(0, size, MEM_COMMIT, PAGE_READWRITE)
}

void VirtualFree(Guest& g, uint32_t address) {
  game::memory::FreeVirtual(g, address, 0u, 0x8000u);  // VirtualFree(address, 0, MEM_RELEASE)
}

void MemSet(Guest& g, uint32_t address, uint32_t size) {
  game::xapi::FillMemory(address, 0u, size);  // memset
}



// --- The app's camera (once, at boot) ---

constexpr uint32_t kAppCameraCameraVtable = 0x82002768;
constexpr uint32_t kAppCameraListVtable = 0x82002738;

uint32_t OperatorNew(Guest& g, uint32_t size) {
  return game::memory::OperatorNew(g, size);  // operator new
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

// WordVector::Erase
void WordVectorErase(Guest& g, game::WordVector* vector, WordIterator first, WordIterator last) {
  if (first.element == last.element) {
    return;
  }
  const int32_t count = int32_t(uint32_t(vector->last.address) - last.element) >> 2;
  const uint32_t bytes = uint32_t(count) << 2;
  if (count > 0) {
    game::crt::MoveMemoryChecked(g, first.element, bytes, last.element, bytes);  // memmove_s(dest, size, src, count)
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
    game::crt::MoveMemoryChecked(g, to, n * 4, from, n * 4);  // memmove_s(dest, size, src, count)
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
    game::ThrowLengthError(g);  // The length error.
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
    const uint32_t block = game::app::AllocateMessageWords(g, new_capacity);  // MessageVector::Allocate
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
      game::memory::OperatorDelete(g, old_block);  // operator delete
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
    WordVectorClear(g, vector);  // WordVector::Clear (on no vector: the original's checks)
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
    game::AppCameraEntryConstruct(entry);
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
  const DisplaySettings* screen = At<DisplaySettings>(g.CallVirtual(At<uint8_t>(video), game::VideoOutputSlots::kSettings));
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



// --- The follow camera's smoothing and aim ---

// a * b + c rounded once from double.
float FusedMulAdd(float a, float b, float c) {
  return float(std::fma(double(a), double(b), double(c)));
}

double ArcTangent2(Guest& g, double y, double x) {
  g.ctx.f1.f64 = y;
  g.ctx.f2.f64 = x;
  g.ctx.f1.f64 = game::crt::ArcTan2(g, g.ctx.f1.f64, g.ctx.f2.f64);  // atan2
  return g.ctx.f1.f64;
}
double Sine(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.ctx.f1.f64 = game::crt::Sin(g, g.ctx.f1.f64);  // sin
  return g.ctx.f1.f64;
}
double Cosine(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.ctx.f1.f64 = game::crt::Cos(g, g.ctx.f1.f64);  // cos
  return g.ctx.f1.f64;
}

}  // namespace

namespace game {

// CameraFollow::Step (sub_820A6698): `current` moved toward `target` along
// their direction: by (the target's motion since `previous`, times `rate`,
// along that direction) * `lead` + (`rest` - the gap) * `pull`, all times
// `rate`; the gap held to `most`. A zero gap leaves `current`. Returns `out`.
Vector* CameraFollowStep(Guest& g, Vector* out, const Vector* current, const Vector* target,
                         const Vector* previous, float rate, float pull, float rest, float lead,
                         float most) {
  using namespace v4;
  g.ctx.fpscr.disableFlushMode();
  const float dy = target->y - current->y;
  const float dz = target->z - current->z;
  const float dx = target->x - current->x;
  const Vec4 gap{dx, dy, dz, 1.0f};
  const Vec4 motion{(target->x - previous->x) * rate, (target->y - previous->y) * rate,
                    (target->z - previous->z) * rate, 1.0f};
  float length = std::sqrt(FusedMulAdd(dx, dx, FusedMulAdd(dz, dz, dy * dy)));
  if (!(length <= most)) {
    length = most;
  }
  if (length == 0.0f) {
    *out = *current;
    return out;
  }
  const float spring = (rest - length) * pull;
  out->w = 1.0f;
  g.ctx.fpscr.enableFlushMode();
  const float along_motion = Dot3(gap, motion);
  const Vec4 direction = Normalize(gap);
  g.ctx.fpscr.disableFlushMode();
  const float speed = FusedMulAdd(along_motion / length, lead, spring) * rate;
  out->y = current->y + direction.y * speed;
  out->z = current->z + direction.z * speed;
  out->x = current->x + direction.x * speed;
  return out;
}

// CameraFollow::Aim (sub_820A9CB0): the yaw and pitch that look from `from`
// to `to` (x the pitch, y the yaw, z 0, w 1). Returns `angles`.
Vector* CameraFollowAim(Guest& g, Vector* angles, const Vector* from, const Vector* to) {
  using namespace v4;
  guest::StackFrame frame(g.ctx, 144);  // The runtime's math works below its caller.
  g.ctx.fpscr.disableFlushMode();
  const float dx = to->x - from->x;
  const float dy = to->y - from->y;
  const float dz = to->z - from->z;
  g.ctx.fpscr.enableFlushMode();
  const Vec4 direction = Normalize(Vec4{dx, dy, dz, 1.0f});
  g.ctx.fpscr.disableFlushMode();
  const float yaw = float(ArcTangent2(g, double(dx), double(dz)));
  const float sine = float(Sine(g, double(yaw)));
  const float cosine = float(Cosine(g, double(yaw)));
  const float ahead = FusedMulAdd(cosine, direction.z, sine * direction.x);
  const double pitch = ArcTangent2(g, -double(direction.y), double(ahead));
  angles->y = yaw;
  angles->w = 1.0f;
  angles->z = 0.0f;
  angles->x = float(pitch);
  return angles;
}

}  // namespace game

namespace {

// AppCamera::Camera's follow update (sub_820AA040): its position follows the
// eye and its aim point the target (each from where they were last), then
// the angles look from one to the other.
void FollowCameraUpdate(Guest& g, game::AppCameraCamera* camera) {
  guest::StackFrame frame(g.ctx, 192);
  auto* pass = reinterpret_cast<CameraPass*>(camera->camera);
  Vector* step = At<Vector>(frame.Local(96));
  pass->position = *game::CameraFollowStep(g, step, &pass->position, &camera->eye,
                                           &camera->position, 0.09f, 1.5f, 0.0f, 30.0f, 200.0f);
  camera->unknown_448[1] = *game::CameraFollowStep(g, step, &camera->unknown_448[1], &camera->target,
                                                   &camera->unknown_448[0], 0.09f, 1.5f, 0.0f,
                                                   50.0f, 50.0f);
  game::CameraFollowAim(g, &pass->angles, &pass->position, &camera->unknown_448[1]);
  camera->position = pass->position;
  camera->unknown_448[0] = camera->unknown_448[1];
}

}  // namespace

#define SBX_CAMERAS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();           \
  Guest g(ctx, base);

namespace game {

// AppCamera::AppCamera
void ConstructAppCamera(Guest& g, AppCamera* app_camera, const AppCameraSetUp* set_up) {
  ::AppCameraConstruct(g, app_camera, set_up);
}

// CameraPasses::Init: the words are cleared except render target 12's.
void CameraPassesInit(Guest& g) {
  u32_be* words = &Words()->mode;
  for (int i = 0; i < 16; i++) {
    if (i != 1) {
      words[i] = 0;
    }
  }
  PassesInitPasses(g);
}

void CameraPassEnable(CameraPass* pass) { pass->enabled = 1; }

// CommandList::RecordClear: a clear with no targets.
void CommandListRecordClear(Guest& g, uint32_t key, uint32_t flags, uint32_t color, uint32_t depth) {
  const uint32_t list = Commands(g);
  OpenChunk(g, list);
  CommandChunkHeader* header = AddHeader(g, list);
  ScalarFloats(g);
  AddClear(g, list, flags, color, UnsignedToFloat(depth));
  AddEnd(g, list);
  CloseChunk(g, list);
  Submit(g, header, key);
}

// CameraPasses::RenderTarget
uint32_t CameraPassesRenderTarget(uint32_t id) {
  const u32_be* word = RenderTargetWord(id);
  return word != nullptr ? uint32_t(*word) : 0;
}

// Viewport::LookAt
void ViewportLookAt(Guest& g, Viewport* viewport, const Vector* eye, const Vector* target) {
  viewport->eye = *eye;
  viewport->target = *target;
  SetVector(viewport->up, 0.0f, 1.0f, 0.0f, 1.0f);
  viewport->reflection_center = *target;
  ViewportUpdateEntries(g, viewport);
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
    views[2].eye.y = float(views[2].eye.y) + CourseReflectionLift();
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

// CameraPass::SetZoom: also sets the field of view from the zoom.
void PassSetZoom(Guest& g, CameraPass* pass, double zoom) {
  ScalarFloats(g);
  pass->zoom = float(zoom);
  const float half_height = SignedToFloat(pass->viewport_height) * 0.5f;
  const float angle = float(ArcTangent(g, double(float(double(half_height) / zoom))));
  ScalarFloats(g);
  pass->field_of_view = WrapAngle(angle);
}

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

}  // namespace game

// CameraPasses::Init
extern "C" GUEST_FUNC(sub_8209FAB0) {
  SBX_CAMERAS_FALLBACK(sub_8209FAB0)
  game::CameraPassesInit(g);
}

// CameraPass::Enable: r3 the pass. Returns it.
extern "C" GUEST_FUNC(sub_820A0B50) {
  SBX_CAMERAS_FALLBACK(sub_820A0B50)
  CameraPassEnable(At<CameraPass>(ctx.r3.u32));
}

// Viewport::Update: r3 the viewport.
extern "C" GUEST_FUNC(sub_820AADF8) {
  SBX_CAMERAS_FALLBACK(sub_820AADF8)
  ViewportUpdateEntries(g, At<Viewport>(ctx.r3.u32));
}

// CameraPasses::Mode: r3 which (1). Returns the mode (-1 for others).
extern "C" GUEST_FUNC(sub_8209F810) {
  SBX_CAMERAS_FALLBACK(sub_8209F810)
  ctx.r3.u64 = uint64_t(int64_t(PassesMode(ctx.r3.s32)));
}

// CameraPasses::SetMode: r3 which (1), r4 the mode.
extern "C" GUEST_FUNC(sub_8209F830) {
  SBX_CAMERAS_FALLBACK(sub_8209F830)
  PassesSetMode(g, ctx.r3.s32, ctx.r4.s32);
}

// CameraPasses::RenderTarget: r3 the id. Returns the texture.
extern "C" GUEST_FUNC(sub_8209F8A0) {
  SBX_CAMERAS_FALLBACK(sub_8209F8A0)
  ctx.r3.u64 = CameraPassesRenderTarget(ctx.r3.u32);
}

// RecordClear: r4 the sort key, r5 the flags, r6 the color, r7 the depth.
extern "C" GUEST_FUNC(sub_8209FB30) {
  SBX_CAMERAS_FALLBACK(sub_8209FB30)
  CommandListRecordClear(g, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// CameraPass::RecordViewport: r3 the pass, r4 the sort key.
extern "C" GUEST_FUNC(sub_820A0B60) {
  SBX_CAMERAS_FALLBACK(sub_820A0B60)
  PassRecordViewport(g, At<CameraPass>(ctx.r3.u32), ctx.r4.u32);
}

// CameraPass::ReleaseSurfaces: r3 the pass.
extern "C" GUEST_FUNC(sub_820A0F98) {
  SBX_CAMERAS_FALLBACK(sub_820A0F98)
  game::CameraPassReleaseSurfaces(g, At<CameraPass>(ctx.r3.u32));
}

// CameraPass::RecordBegin and RecordEnd: r3 the pass.
extern "C" GUEST_FUNC(sub_820A1018) {
  SBX_CAMERAS_FALLBACK(sub_820A1018)
  PassRecordBegin(g, At<CameraPass>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820A1F88) {
  SBX_CAMERAS_FALLBACK(sub_820A1F88)
  PassRecordEnd(g, At<CameraPass>(ctx.r3.u32));
}

// CameraPasses::InitPasses.
extern "C" GUEST_FUNC(sub_8209FA58) {
  SBX_CAMERAS_FALLBACK(sub_8209FA58)
  PassesInitPasses(g);
}

// CameraPasses::MakeRenderTarget: r3 the id.
extern "C" GUEST_FUNC(sub_8209FCE8) {
  SBX_CAMERAS_FALLBACK(sub_8209FCE8)
  MakeRenderTarget(g, ctx.r3.u32);
}

// CameraPass::SetUpSurfaces: r3 the pass.
extern "C" GUEST_FUNC(sub_820A3160) {
  SBX_CAMERAS_FALLBACK(sub_820A3160)
  PassSetUpSurfaces(g, At<CameraPass>(ctx.r3.u32));
}

// CameraPass::Init: r3 the pass, r4 its type. Returns 0.
extern "C" GUEST_FUNC(sub_820A3FD8) {
  SBX_CAMERAS_FALLBACK(sub_820A3FD8)
  PassInit(g, At<CameraPass>(ctx.r3.u32), ctx.r4.s32);
  ctx.r3.u64 = 0;
}




extern "C" GUEST_FUNC(sub_820AA330) {
  SBX_CAMERAS_FALLBACK(sub_820AA330)
  PassSetZoom(g, At<CameraPass>(ctx.r3.u32), ctx.f1.f64);
}

// Viewports::Release.
extern "C" GUEST_FUNC(sub_820AA3E8) {
  SBX_CAMERAS_FALLBACK(sub_820AA3E8)
  ViewportsRelease(g);
}

// Viewport::UpdateEntries: r3 the viewport.
extern "C" GUEST_FUNC(sub_820AA508) {
  SBX_CAMERAS_FALLBACK(sub_820AA508)
  ViewportUpdateEntries(g, At<Viewport>(ctx.r3.u32));
}

// Viewport::Set: r3 the viewport, r4-r7 the eye, target, up and reflection center.
extern "C" GUEST_FUNC(sub_820AAE00) {
  SBX_CAMERAS_FALLBACK(sub_820AAE00)
  ViewportSet(g, At<Viewport>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
              At<Vector>(ctx.r6.u32), At<Vector>(ctx.r7.u32));
}

// Viewport::SetZoom: r3 the viewport, f1 the zoom.
extern "C" GUEST_FUNC(sub_820AAE48) {
  SBX_CAMERAS_FALLBACK(sub_820AAE48)
  ViewportSetZoom(g, At<Viewport>(ctx.r3.u32), ctx.f1.f64);
}

// Viewport::LookAt: r3 the viewport, r4 the eye, r5 the target.
extern "C" GUEST_FUNC(sub_820AAF20) {
  SBX_CAMERAS_FALLBACK(sub_820AAF20)
  ViewportLookAt(g, At<Viewport>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}

// Viewport::Init: r3 the viewport.
extern "C" GUEST_FUNC(sub_820AAFA8) {
  SBX_CAMERAS_FALLBACK(sub_820AAFA8)
  ViewportInit(g, At<Viewport>(ctx.r3.u32));
}

// Viewports::Init.
extern "C" GUEST_FUNC(sub_820AB310) {
  SBX_CAMERAS_FALLBACK(sub_820AB310)
  ViewportsInit(g);
}

// Camera::SetViewportSize (the camera's virtual 0): r3 the camera, r4, r5 the size.
extern "C" GUEST_FUNC(sub_82578BD0) {
  SBX_CAMERAS_FALLBACK(sub_82578BD0)
  CameraSetViewportSize(g, At<CameraPass>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// Camera::Update (the camera's virtual 2): r3 the camera.
extern "C" GUEST_FUNC(sub_82578C38) {
  SBX_CAMERAS_FALLBACK(sub_82578C38)
  CameraUpdate(g, At<CameraPass>(ctx.r3.u32));
}

// Camera::Camera: r3 the camera. Returns it.
extern "C" GUEST_FUNC(sub_82578EB0) {
  SBX_CAMERAS_FALLBACK(sub_82578EB0)
  CameraPass* camera = At<CameraPass>(ctx.r3.u32);
  game::CameraConstruct(g, camera);
  ctx.r3.u64 = AddressOf(camera);
}

// AppCamera::AppCamera: r3 the object, r4 its set-up. Returns it.
extern "C" GUEST_FUNC(sub_820A8B00) {
  SBX_CAMERAS_FALLBACK(sub_820A8B00)
  game::AppCamera* app_camera = At<game::AppCamera>(ctx.r3.u32);
  AppCameraConstruct(g, app_camera, At<game::AppCameraSetUp>(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(app_camera);
}

// WordVector::Erase: r3 the iterator out, r4 the vector, r5 and r6 the
// first and last iterators. Returns the out, set to the first. The original's
// check that both iterators are of one vector only logs (a trap), so it isn't
// kept.
extern "C" GUEST_FUNC(sub_820A8EF8) {
  SBX_CAMERAS_FALLBACK(sub_820A8EF8)
  const WordIterator first = Unpack(ctx.r5.u64);
  const WordIterator last = Unpack(ctx.r6.u64);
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
extern "C" GUEST_FUNC(sub_820A9300) {
  SBX_CAMERAS_FALLBACK(sub_820A9300)
  WordVectorInsertN(g, At<game::WordVector>(ctx.r3.u32), Unpack(ctx.r4.u64).element, ctx.r5.u32,
                    *At<u32_be>(ctx.r6.u32));
}

// WordVector::Insert: r3 the iterator out, r4 the vector, r5 where, r6 the
// value's address. Returns the out.
extern "C" GUEST_FUNC(sub_820A9650) {
  SBX_CAMERAS_FALLBACK(sub_820A9650)
  const uint32_t out = ctx.r3.u32;
  const WordIterator at = WordVectorInsert(g, At<game::WordVector>(ctx.r4.u32), Unpack(ctx.r5.u64),
                                           *At<u32_be>(ctx.r6.u32));
  *At<guest::be<uint64_t>>(out) = (uint64_t(at.vector) << 32) | at.element;
  ctx.r3.u64 = out;
}

// WordVector::PushBack: r3 the vector, r4 the value's address.
extern "C" GUEST_FUNC(sub_820A9730) {
  SBX_CAMERAS_FALLBACK(sub_820A9730)
  WordVectorPushBack(g, At<game::WordVector>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// CubeTexture::GetCubeMapSurface: r3 the texture, r4 the face, r5 the
// level. Returns the surface, or 0.
extern "C" GUEST_FUNC(sub_822A3238) {
  SBX_CAMERAS_FALLBACK(sub_822A3238)
  ctx.r3.u64 = CubeMapSurface(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// WordVector::Clear: r3 the vector. The original's check of its first
// against its last only logs (a trap), so it isn't kept.
extern "C" GUEST_FUNC(sub_820A9110) {
  SBX_CAMERAS_FALLBACK(sub_820A9110)
  WordVectorClear(g, At<game::WordVector>(ctx.r3.u32));
}

// AppCameraList::AppCameraList: r3 the list. Returns it.
extern "C" GUEST_FUNC(sub_820A97D8) {
  SBX_CAMERAS_FALLBACK(sub_820A97D8)
  game::AppCameraList* list = At<game::AppCameraList>(ctx.r3.u32);
  AppCameraListConstruct(g, list);
  ctx.r3.u64 = AddressOf(list);
}

// AppCameraList::Add (its virtual 1): r3 the list, r4 the entry.
extern "C" GUEST_FUNC(sub_820A9840) {
  SBX_CAMERAS_FALLBACK(sub_820A9840)
  AppCameraListAdd(g, At<game::AppCameraList>(ctx.r3.u32), ctx.r4.u32);
}

// AppCamera::Camera::Camera: r3 the camera. Returns it.
extern "C" GUEST_FUNC(sub_820A9DE0) {
  SBX_CAMERAS_FALLBACK(sub_820A9DE0)
  game::AppCameraCamera* camera = At<game::AppCameraCamera>(ctx.r3.u32);
  AppCameraCameraConstruct(g, camera);
  ctx.r3.u64 = AddressOf(camera);
}



// Called by the wrappers in debug/frame_state_diff.cpp and subtick/car_transforms.cpp.

// CameraPasses::RecordBegins (sub_8209F998).
void game::CameraPassesRecordBegins(Guest& g) { PassesRecordBegins(g); }

// CameraPasses::RecordEnds (sub_8209F9F8).
void game::CameraPassesRecordEnds(Guest& g) { PassesRecordEnds(g); }

// CameraPass::Disable (sub_820A0B40).
void game::CameraPassDisable(CameraPass* pass) { PassDisable(pass); }

// CameraPasses::EnableForView (sub_820AA160).
void game::CameraPassesEnableForView() { EnableForView(); }

// CameraPass::Update (sub_820A3B98).
void game::CameraPassUpdate(Guest& g, CameraPass* pass) { PassUpdate(g, pass); }

// --- The app camera's effects, its camera's accessors and its list ---

namespace {

constexpr uint32_t kCameraEffectBaseVtable = 0x82002480;
constexpr uint32_t kCameraEffectFieldOfView = 0x8200251C;  // .rdata 45.0

using game::memory::DeleteIfFlagged;

// A camera effect (the app camera list's entries): its base.
struct CameraEffect {
  u32_be vtable;
  u32_be source;  // SetSource's (the services' input manager) while the app camera runs it.
  // The app camera (or its interface at +8 or +12) the effect reads its
  // settings from: the constructor's argument (SetMode writes 0 or 1 here).
  u32_be owner;
  u32_be unknown_12;
};
GUEST_SIZE(CameraEffect, 16);

// The effect with vtable 0x82002590 (sub_820A7670).
struct CameraOrbitEffect {
  static constexpr uint32_t kVtable = 0x82002590;

  CameraEffect base;
  Vector eye;        // (0, 0, 0, 1)
  Vector target;     // (0, 0, 0, 1)
  f32_be distance;   // 50: the eye's distance from the target, across the ground.
  f32_be height;     // 20: the eye's height above the target.
};
GUEST_SIZE(CameraOrbitEffect, 56);

// Its state block (20 bytes).
struct CameraFlagState {
  uint8_t starting;  // 1 until the first update takes the camera's heading.
  uint8_t unknown_1[3];
  f32_be goal;     // The heading it turns to.
  f32_be heading;  // The heading now.
  uint8_t done;    // Set once lined up, or after 60 updates.
  uint8_t unknown_13[3];
  f32_be updates;
};
GUEST_SIZE(CameraFlagState, 20);

// The effect with vtable 0x820025E0 (sub_820A7AE0).
struct CameraFlagEffect {
  static constexpr uint32_t kVtable = 0x820025E0;

  u32_be vtable;
  u32_be source;
  u32_be owner;  // The app camera's interface at +12.
  guest::ptr<CameraFlagState> state;
};
GUEST_SIZE(CameraFlagEffect, 16);

void ConstructOrbitEffect(CameraOrbitEffect* effect, uint32_t mode) {
  effect->base.source = 0;
  effect->base.vtable = CameraOrbitEffect::kVtable;
  effect->base.owner = mode;
  effect->eye = MakeVector(0, 0, 0, 1);
  effect->target = MakeVector(0, 0, 0, 1);
  effect->distance = 50.0f;  // [0x82002534]
  effect->height = 20.0f;    // [0x82002520]
}

void ConstructFlagEffect(Guest& g, CameraFlagEffect* effect, uint32_t mode) {
  effect->vtable = CameraFlagEffect::kVtable;
  effect->source = 0;
  CameraFlagState* state = At<CameraFlagState>(OperatorNew(g, uint32_t(sizeof(CameraFlagState))));
  effect->owner = mode;
  effect->state = state;
  state->starting = 1;
  effect->state->goal = 0.0f;
  effect->state->heading = 0.0f;
  effect->state->done = 0;
  effect->state->updates = 0.0f;
}

void DestroyFlagEffect(Guest& g, CameraFlagEffect* effect) {
  effect->vtable = CameraFlagEffect::kVtable;
  game::memory::OperatorDelete(g, effect->state.address);  // operator delete
  effect->vtable = kCameraEffectBaseVtable;
}

// The effect with vtable 0x820024D0 (kind 10, sub_820A7068): a state block of
// a flag and two floats.
struct CameraPairState {
  uint8_t following;  // 1: each update sets the goal from the target's heading.
  uint8_t unknown_1[3];
  f32_be goal;     // 0: the heading it turns to.
  f32_be heading;  // 0: the heading now.
};
GUEST_SIZE(CameraPairState, 12);

struct CameraPairEffect {
  static constexpr uint32_t kVtable = 0x820024D0;
  static constexpr uint32_t kKind = 10;

  u32_be vtable;
  u32_be source;
  u32_be owner;  // The app camera's interface at +8.
  guest::ptr<CameraPairState> state;
};
GUEST_SIZE(CameraPairEffect, 16);

void ConstructPairEffect(Guest& g, CameraPairEffect* effect, uint32_t mode) {
  guest::StackFrame frame(g.ctx, 112);
  effect->vtable = CameraPairEffect::kVtable;
  effect->source = 0;
  CameraPairState* state = At<CameraPairState>(OperatorNew(g, uint32_t(sizeof(CameraPairState))));
  effect->owner = mode;
  effect->state = state;
  state->following = 1;
  effect->state->goal = 0.0f;  // [0x82000A24]
  effect->state->heading = 0.0f;
}

void DestroyPairEffect(Guest& g, CameraPairEffect* effect) {
  guest::StackFrame frame(g.ctx, 96);
  effect->vtable = CameraPairEffect::kVtable;
  game::memory::OperatorDelete(g, effect->state.address);  // operator delete
  effect->vtable = kCameraEffectBaseVtable;
}

// Camera::Reset (virtual 11): its vectors and settings back to the start.
void ResetAppCameraCamera(game::AppCameraCamera* camera) {
  camera->unknown_480[0] = MakeVector(0, 0, 0, 1);
  camera->unknown_480[1] = MakeVector(0, 0, 0, 1);
  camera->unknown_480[2] = MakeVector(0, 0, 20, 1);
  camera->unknown_528 = 45.0f;
  camera->unknown_532 = 10.0f;
  camera->unknown_548 = 10.0f;
  camera->unknown_624[0] = MakeVector(0, 0, -10, 1);
  camera->unknown_624[1] = MakeVector(0, 0, -10, 1);
  camera->unknown_624[2] = MakeVector(0, 0, 0, 1);
}

// The list's vector of effects.
game::WordVector* ListVector(game::AppCameraList* list) { return At<game::WordVector>(list->vector); }

int32_t WordCount(const game::WordVector* vector) {
  if (vector->first.address == 0) {
    return 0;
  }
  return int32_t(vector->last.address - vector->first.address) >> 2;
}

// WordVector's deleting destructor (sub_820A8F88).
uint32_t DeleteWordVector(Guest& g, game::WordVector* vector, uint32_t flags) {
  if (vector->first.address != 0) {
    game::memory::OperatorDelete(g, vector->first.address);  // operator delete
  }
  vector->first.address = 0;
  vector->last.address = 0;
  vector->end.address = 0;
  return DeleteIfFlagged(g, AddressOf(vector), flags);
}

// WordVector::Erase(where) (sub_820A8E98): the words after it moved down.
void WordVectorEraseAt(Guest& g, game::WordVector* vector, uint32_t where) {
  const int32_t count = int32_t(vector->last.address - (where + 4)) >> 2;
  if (count > 0) {
    const uint32_t bytes = uint32_t(count) << 2;
    game::crt::MoveMemoryChecked(g, where, bytes, where + 4, bytes);  // memmove_s(dest, size, src, count)
  }
  vector->last.address = vector->last.address - 4;
}

// The out of range error (sub_820A91E8): the exception built and dropped as
// the original does.
void SubscriptError(Guest& g) {
  constexpr uint32_t kMessage = 0x820021CC;  // "invalid vector<T> subscript"
  constexpr uint32_t kOutOfRangeVtable = 0x82000CF4;
  guest::StackFrame frame(g.ctx, 160);
  const uint32_t message = frame.Local(80);
  const uint32_t error = frame.Local(112);
  game::ConstructString(g, At<game::String>(message), At<char>(kMessage));  // String::String
  game::LogicError* made = game::ConstructRangeError(g, At<game::LogicError>(error),
                                                     At<game::String>(message));  // logic_error::logic_error
  game::RaiseException(g, &made->base);  // exception::_Raise, of the error the constructor returned
  *At<u32_be>(error) = kOutOfRangeVtable;
  game::DestroyLogicError(g, At<game::LogicError>(error));  // logic_error::~logic_error
  game::StringTidy(g, At<game::String>(message), true, 0);
}

// WordVector::At (sub_820A9248): the word's address.
uint32_t WordVectorAt(Guest& g, game::WordVector* vector, uint32_t index) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so the error's frame sits as it did.
  if (vector->first.address == 0 || uint32_t(WordCount(vector)) <= index) {
    SubscriptError(g);
  }
  return vector->first.address + index * 4;
}

// AppCameraList::Last (virtual 3): the last effect, or 0.
uint32_t ListLast(Guest& g, game::AppCameraList* list) {
  guest::StackFrame frame(g.ctx, 96);  // The original's.
  game::WordVector* vector = ListVector(list);
  if (vector->first.address == 0 || WordCount(vector) == 0) {
    return 0;
  }
  return *At<u32_be>(WordVectorAt(g, vector, uint32_t(WordCount(vector) - 1)));
}

// AppCameraList::PopBack (virtual 2): the last effect deleted and taken off.
void ListPopBack(Guest& g, game::AppCameraList* list) {
  game::WordVector* vector = ListVector(list);
  if (vector->first.address == 0 || WordCount(vector) == 0) {
    return;
  }
  const uint32_t last = vector->first.address + uint32_t(WordCount(vector)) * 4 - 4;
  const uint32_t effect = *At<u32_be>(last);
  if (effect != 0) {
    g.CallVirtual(At<void>(effect), guest::kDeletingDestructorSlot, 1u);
  }
  WordVectorEraseAt(g, ListVector(list), last);
}

}  // namespace

// Camera's deleting destructor (its virtual 4): the base's vtable, then freed
// with r4 bit 0.
extern "C" GUEST_FUNC(sub_8209FC78) {
  SBX_CAMERAS_FALLBACK(sub_8209FC78)
  const uint32_t camera = ctx.r3.u32;
  *At<u32_be>(camera) = kCameraVtable;
  ctx.r3.u64 = DeleteIfFlagged(g, camera, ctx.r4.u32);
}

// The camera effects' base deleting destructor (shared by the effects).
extern "C" GUEST_FUNC(sub_820A75A8) {
  SBX_CAMERAS_FALLBACK(sub_820A75A8)
  const uint32_t effect = ctx.r3.u32;
  At<CameraEffect>(effect)->vtable = kCameraEffectBaseVtable;
  ctx.r3.u64 = DeleteIfFlagged(g, effect, ctx.r4.u32);
}

// CameraEffect::SetMode (0 or 1 only) and SetWord12.
extern "C" GUEST_FUNC(sub_820A7588) {
  SBX_CAMERAS_FALLBACK(sub_820A7588)
  const uint32_t mode = ctx.r4.u32;
  if (mode == 0 || mode == 1) {
    At<CameraEffect>(ctx.r3.u32)->owner = mode;
  }
}

extern "C" GUEST_FUNC(sub_820A75A0) {
  SBX_CAMERAS_FALLBACK(sub_820A75A0)
  At<CameraEffect>(ctx.r3.u32)->unknown_12 = ctx.r4.u32;
}

// AppCameraEntry's virtual 2: r4 the camera, its +272 and +288 set to
// (0, 0, 0, 1).
extern "C" GUEST_FUNC(sub_820A75F0) {
  SBX_CAMERAS_FALLBACK(sub_820A75F0)
  CameraPass* camera = At<CameraPass>(ctx.r4.u32);
  camera->position = MakeVector(0, 0, 0, 1);
  camera->angles = MakeVector(0, 0, 0, 1);
}

// The effects' field of view (virtual 2): r4's virtual 1 with 45 degrees.
extern "C" GUEST_FUNC(sub_820A7650) {
  SBX_CAMERAS_FALLBACK(sub_820A7650)
  ScalarFloats(g);
  ctx.f1.f64 = double(*At<guest::f32_be>(kCameraEffectFieldOfView));
  g.CallVirtual(At<void>(ctx.r4.u32), 1);  // Camera::SetFieldOfView
}

// CameraOrbitEffect::CameraOrbitEffect and CameraFlagEffect::CameraFlagEffect:
// r4 the mode. Return r3.
extern "C" GUEST_FUNC(sub_820A7670) {
  SBX_CAMERAS_FALLBACK(sub_820A7670)
  ConstructOrbitEffect(At<CameraOrbitEffect>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A7AE0) {
  SBX_CAMERAS_FALLBACK(sub_820A7AE0)
  const uint32_t effect = ctx.r3.u32;
  ConstructFlagEffect(g, At<CameraFlagEffect>(effect), ctx.r4.u32);
  ctx.r3.u64 = effect;
}

// CameraPairEffect::CameraPairEffect: r4 the mode. Its kind (10), its
// destructor and deleting destructor.
extern "C" GUEST_FUNC(sub_820A7068) {
  SBX_CAMERAS_FALLBACK(sub_820A7068)
  const uint32_t effect = ctx.r3.u32;
  ConstructPairEffect(g, At<CameraPairEffect>(effect), ctx.r4.u32);
  ctx.r3.u64 = effect;
}

extern "C" GUEST_FUNC(sub_820A70E8) {
  SBX_CAMERAS_FALLBACK(sub_820A70E8)
  ctx.r3.u64 = CameraPairEffect::kKind;
}

extern "C" GUEST_FUNC(sub_820A70F0) {
  SBX_CAMERAS_FALLBACK(sub_820A70F0)
  DestroyPairEffect(g, At<CameraPairEffect>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820A7148) {
  SBX_CAMERAS_FALLBACK(sub_820A7148)
  const uint32_t effect = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  guest::StackFrame frame(g.ctx, 112);
  DestroyPairEffect(g, At<CameraPairEffect>(effect));
  ctx.r3.u64 = DeleteIfFlagged(g, effect, flags);
}

// The effects' shared virtuals (vtables 0x820024D0, 0x82002508, 0x82002570,
// 0x820025C8, 0x82002618): SetSource (virtual 16, +4 set from r4), and
// virtual 1 calling the effect's own virtual 2 (its field of view) with r4
// the camera.
extern "C" GUEST_FUNC(sub_820A7060) {
  SBX_CAMERAS_FALLBACK(sub_820A7060)
  At<CameraEffect>(ctx.r3.u32)->source = ctx.r4.u32;
}

extern "C" GUEST_FUNC(sub_820A7138) {
  SBX_CAMERAS_FALLBACK(sub_820A7138)
  constexpr uint32_t kFieldOfViewSlot = 2;
  g.CallVirtual(At<void>(ctx.r3.u32), kFieldOfViewSlot, ctx.r4.u32);
}

// CameraFlagEffect: its kind (11), its state's flag, its destructor and
// deleting destructor.
extern "C" GUEST_FUNC(sub_820A7B58) {
  SBX_CAMERAS_FALLBACK(sub_820A7B58)
  ctx.r3.u64 = 11;
}

extern "C" GUEST_FUNC(sub_820A7BA8) {
  SBX_CAMERAS_FALLBACK(sub_820A7BA8)
  ctx.r3.u64 = At<CameraFlagEffect>(ctx.r3.u32)->state->done;
}

extern "C" GUEST_FUNC(sub_820A7B60) {
  SBX_CAMERAS_FALLBACK(sub_820A7B60)
  DestroyFlagEffect(g, At<CameraFlagEffect>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820A7BB8) {
  SBX_CAMERAS_FALLBACK(sub_820A7BB8)
  const uint32_t effect = ctx.r3.u32;
  DestroyFlagEffect(g, At<CameraFlagEffect>(effect));
  ctx.r3.u64 = DeleteIfFlagged(g, effect, ctx.r4.u32);
}

// AppCamera's view and the second matrix (its interfaces at +8 and +12):
// r3 where the copy goes, r4 the interface. The rows' w are set first, then
// the 64 bytes copied over them.
extern "C" GUEST_FUNC(sub_820A8A10) {
  SBX_CAMERAS_FALLBACK(sub_820A8A10)
  Matrix* out = At<Matrix>(ctx.r3.u32);
  const uint32_t app_camera = ctx.r4.u32 - 8;
  for (Vector* row : {&out->right, &out->up, &out->forward, &out->position}) {
    row->w = 1.0f;
  }
  const uint32_t view = app_camera + uint32_t(offsetof(game::AppCamera, unknown_96) + 4 * sizeof(Vector));
  renderer::Memcpy(g, AddressOf(out), view, 64u);  // memcpy
  ctx.r3.u64 = AddressOf(out);
}

extern "C" GUEST_FUNC(sub_820A8A60) {
  SBX_CAMERAS_FALLBACK(sub_820A8A60)
  Matrix* out = At<Matrix>(ctx.r3.u32);
  const uint32_t app_camera = ctx.r4.u32 - 12;
  for (Vector* row : {&out->right, &out->up, &out->forward, &out->position}) {
    row->w = 1.0f;
  }
  const uint32_t matrix = app_camera + uint32_t(offsetof(game::AppCamera, unknown_240));
  renderer::Memcpy(g, AddressOf(out), matrix, 64u);  // memcpy
  ctx.r3.u64 = AddressOf(out);
}

// AppCameraList: Clear (virtual 0), PopBack (2), Last (3), Count (4) and its
// deleting destructor (5).
extern "C" GUEST_FUNC(sub_820A9178) {
  SBX_CAMERAS_FALLBACK(sub_820A9178)
  game::WordVector* vector = ListVector(At<game::AppCameraList>(ctx.r3.u32));
  if (vector != nullptr) {
    WordVectorClear(g, vector);
    ctx.r3.u64 = AddressOf(vector);  // As the tail call leaves it.
  } else {
    WordVectorClear(g, vector);  // WordVector::Clear (on no vector: the original's checks)
  }
}

extern "C" GUEST_FUNC(sub_820A8FF0) {
  SBX_CAMERAS_FALLBACK(sub_820A8FF0)
  ListPopBack(g, At<game::AppCameraList>(ctx.r3.u32));
  ctx.r3.u64 = 0;
}

extern "C" GUEST_FUNC(sub_820A95E8) {
  SBX_CAMERAS_FALLBACK(sub_820A95E8)
  ctx.r3.u64 = ListLast(g, At<game::AppCameraList>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820A8E18) {
  SBX_CAMERAS_FALLBACK(sub_820A8E18)
  ctx.r3.u64 = uint64_t(int64_t(WordCount(ListVector(At<game::AppCameraList>(ctx.r3.u32)))));
}

extern "C" GUEST_FUNC(sub_820A9180) {
  SBX_CAMERAS_FALLBACK(sub_820A9180)
  game::AppCameraList* list = At<game::AppCameraList>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  list->vtable = kAppCameraListVtable;
  if (list->vector != 0) {
    DeleteWordVector(g, ListVector(list), 1);
  }
  ctx.r3.u64 = DeleteIfFlagged(g, AddressOf(list), flags);
}

// WordVector's deleting destructor, iterator less n (r4 the iterator's
// address, r5 n), Erase(where) (r4 the vector, r5 the iterator), At (r4
// the index), and the subscript error.
extern "C" GUEST_FUNC(sub_820A8F88) {
  SBX_CAMERAS_FALLBACK(sub_820A8F88)
  ctx.r3.u64 = DeleteWordVector(g, At<game::WordVector>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A8E40) {
  SBX_CAMERAS_FALLBACK(sub_820A8E40)
  const WordIterator it = Unpack(*At<guest::be<uint64_t>>(ctx.r4.u32));
  const uint64_t moved = uint64_t(it.vector) << 32 | uint32_t(it.element - ctx.r5.u32 * 4);
  *At<guest::be<uint64_t>>(ctx.r3.u32) = moved;
}

extern "C" GUEST_FUNC(sub_820A8E98) {
  SBX_CAMERAS_FALLBACK(sub_820A8E98)
  const uint32_t result = ctx.r3.u32;
  const uint64_t where = ctx.r5.u64;
  WordVectorEraseAt(g, At<game::WordVector>(ctx.r4.u32), Unpack(where).element);
  *At<guest::be<uint64_t>>(result) = where;
  ctx.r3.u64 = result;
}

extern "C" GUEST_FUNC(sub_820A9248) {
  SBX_CAMERAS_FALLBACK(sub_820A9248)
  ctx.r3.u64 = WordVectorAt(g, At<game::WordVector>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A91E8) {
  SBX_CAMERAS_FALLBACK(sub_820A91E8)
  SubscriptError(g);
}

// The app camera's camera: its inverse (virtual 6), eye and target (7 to
// 10: set from r4, or copied into r3 from r4's), Reset (11), the word at
// +800 (12, 13), and its settings block (14, 15: memcpy, as tail calls).
extern "C" GUEST_FUNC(sub_820A9FC8) {
  SBX_CAMERAS_FALLBACK(sub_820A9FC8)
  ctx.r3.u64 = AddressOf(At<game::AppCameraCamera>(ctx.r3.u32)->unknown_560);
}

extern "C" GUEST_FUNC(sub_820A9FE0) {
  SBX_CAMERAS_FALLBACK(sub_820A9FE0)
  At<game::AppCameraCamera>(ctx.r3.u32)->eye = *At<Vector>(ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A9FF8) {
  SBX_CAMERAS_FALLBACK(sub_820A9FF8)
  *At<Vector>(ctx.r3.u32) = At<game::AppCameraCamera>(ctx.r4.u32)->eye;
}

extern "C" GUEST_FUNC(sub_820AA010) {
  SBX_CAMERAS_FALLBACK(sub_820AA010)
  At<game::AppCameraCamera>(ctx.r3.u32)->target = *At<Vector>(ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820AA028) {
  SBX_CAMERAS_FALLBACK(sub_820AA028)
  *At<Vector>(ctx.r3.u32) = At<game::AppCameraCamera>(ctx.r4.u32)->target;
}

extern "C" GUEST_FUNC(sub_820A9B90) {
  SBX_CAMERAS_FALLBACK(sub_820A9B90)
  ResetAppCameraCamera(At<game::AppCameraCamera>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820A9FD0) {
  SBX_CAMERAS_FALLBACK(sub_820A9FD0)
  At<game::AppCameraCamera>(ctx.r3.u32)->unknown_800 = ctx.r4.u32;
}

extern "C" GUEST_FUNC(sub_820A9FD8) {
  SBX_CAMERAS_FALLBACK(sub_820A9FD8)
  ctx.r3.u64 = At<game::AppCameraCamera>(ctx.r3.u32)->unknown_800;
}

extern "C" GUEST_FUNC(sub_820A9878) {
  SBX_CAMERAS_FALLBACK(sub_820A9878)
  constexpr uint32_t kSettingsBytes = 128;
  game::AppCameraCamera* camera = At<game::AppCameraCamera>(ctx.r3.u32);
  ctx.r3.u64 = renderer::Memcpy(g, AddressOf(&camera->unknown_672), ctx.r4.u32, kSettingsBytes);  // memcpy
}

extern "C" GUEST_FUNC(sub_820A9888) {
  SBX_CAMERAS_FALLBACK(sub_820A9888)
  constexpr uint32_t kSettingsBytes = 128;
  game::AppCameraCamera* camera = At<game::AppCameraCamera>(ctx.r3.u32);
  ctx.r3.u64 = renderer::Memcpy(g, ctx.r4.u32, AddressOf(&camera->unknown_672), kSettingsBytes);  // memcpy
}

// CameraPasses::RenderTarget's split-off case 0: [0x826AA8C8].
extern "C" GUEST_FUNC(sub_8209F8D4) {
  SBX_CAMERAS_FALLBACK(sub_8209F8D4)
  constexpr uint32_t kTarget0 = 0x826AA8C8;
  ctx.r3.u64 = *At<u32_be>(kTarget0);
}

// The camera effects' blend step (sub_820A6648, from sub_820A7198 and
// sub_820A7C08): f1 to f8 as the callers pass them (doubles). Each step
// rounds to a float as the game's does; the two multiply-adds are fused. With
// the span (f2 - f1, at most f8) 0 the value comes back as it was.
namespace {
double CameraEffectBlend(double f1, double f2, double f3, double f4, double f5, double f6,
                         double f7, double f8) {
  const float gap = float(f2 - f3);
  const float span = float(f2 - f1);
  const float scaled_gap = float(double(gap) * f4);
  double limit = double(span);  // f8 itself when that is less (not rounded).
  if (double(span) > f8) {
    limit = f8;
  }
  if (limit == 0.0) {
    return f1;
  }
  const float a = float(double(scaled_gap) * double(span));
  const float rest = float(f6 - limit);
  const float ratio = float(double(a) / limit);
  const float b = float(double(rest) * f5);
  const float blended = float(std::fma(double(ratio), f7, double(b)));
  const float step = float(double(blended) * f4);
  return double(float(std::fma(double(step), double(span), f1)));
}
}  // namespace

extern "C" GUEST_FUNC(sub_820A6648) {
  SBX_CAMERAS_FALLBACK(sub_820A6648)
  ScalarFloats(g);
  ctx.f1.f64 = CameraEffectBlend(ctx.f1.f64, ctx.f2.f64, ctx.f3.f64, ctx.f4.f64, ctx.f5.f64,
                                 ctx.f6.f64, ctx.f7.f64, ctx.f8.f64);
}

// --- The app camera's virtuals ---

namespace {

using game::AppCamera;
using game::AppCameraCamera;

// AppCamera's virtuals (vtable 0x82002670) that its own code calls.
struct AppCameraSlots {
  static constexpr uint32_t kDeactivate = 8;
  static constexpr uint32_t kPushEffect = 12;
  static constexpr uint32_t kPopEffect = 14;
  static constexpr uint32_t kCurrentEffect = 15;
  static constexpr uint32_t kFollows = 33;  // Its +324 flag.
  static constexpr uint32_t kCreateEffect = 40;
  static constexpr uint32_t kRunEffect = 43;
  static constexpr uint32_t kDefaultEffect = 42;
};

// AppCameraList's virtuals (vtable 0x82002738).
struct AppCameraListSlots {
  static constexpr uint32_t kAdd = 1;
  static constexpr uint32_t kPopBack = 2;
  static constexpr uint32_t kLast = 3;
  static constexpr uint32_t kDelete = 5;
};

// A camera effect's virtuals that the app camera calls.
struct CameraEffectSlots {
  static constexpr uint32_t kSetCamera = 3;  // 3 to 7, each with the camera.
  static constexpr uint32_t kHoldsCamera = 13;
  static constexpr uint32_t kIsDone = 14;
  static constexpr uint32_t kKind = 15;
  static constexpr uint32_t kSetSource = 16;
  static constexpr uint32_t kSetLooping = 20;  // The entry's: 0 kind 4, 1 kind 5.
};

// The camera's virtuals the app camera calls.
struct AppCameraCameraSlots {
  static constexpr uint32_t kBegin = 2;
  static constexpr uint32_t kEnd = 5;
  static constexpr uint32_t kSetEye = 7;
  static constexpr uint32_t kSetTarget = 9;
  static constexpr uint32_t kReset = 11;
  static constexpr uint32_t kHold = 17;
};

// The app camera's controller's virtuals.
struct CameraControllerSlots {
  static constexpr uint32_t kAttach = 1;
  static constexpr uint32_t kUpdate = 8;
};

// --- The camera effects' updates (virtual 7) ---

// The effects' owner interfaces: the app camera itself (the orbit's), and
// its interfaces at +8 (the pair's) and +12 (the flag's).
struct CameraEffectOwnerSlots {
  static constexpr uint32_t kTargetMatrix = 0;  // +8 and +12: the target's matrix (returned in r3's).
  static constexpr uint32_t kClearChanges = 0;  // The app camera: its change bits cleared.
  static constexpr uint32_t kChanged = 2;       // The app camera: change bit r4 set.
  static constexpr uint32_t kEye = 3;           // The app camera's settings since changed (bits 0 to 3).
  static constexpr uint32_t kTarget = 4;
  static constexpr uint32_t kDistance = 5;
  static constexpr uint32_t kHeight = 6;
};

// The effect source's (the input manager's) processor slot, and the entry
// the orbit reads (its x the sideways stick, probably).
constexpr uint32_t kInputProcessorSlot = 1;
constexpr int32_t kOrbitStickEntry = 1;

constexpr float kEffectHalfSpan = 50.0f;      // 0x82002534: the eye's distance from the target.
constexpr float kEffectHeight = 20.0f;        // 0x82002520
constexpr float kEffectRate = 0.04f;          // 0x82002524
constexpr float kEffectPull = 4.5f;           // 0x82002528
constexpr float kEffectLead = 3.5f;           // 0x8200252C
constexpr float kEffectMost = 0.0001f;        // 0x82002530
constexpr float kPairStraight = 0.999999f;    // 0x82002208: a dot this close to 1 is no turn.
constexpr float kFlagStraight = 0.99999f;     // 0x82002630
constexpr float kFlagRate = 0.01f;            // 0x820021EC
constexpr float kFlagPull = 2.5f;             // 0x8200262C
constexpr float kFlagUpdates = 60.0f;         // 0x82000F0C
constexpr float kOrbitStickScale = 10.0f;     // 0x82001FB0
constexpr float kOrbitStickStep = 2.0f;       // 0x820021A8
constexpr float kOrbitNudge = 0.1f;           // 0x82001F94

// The target's matrix (the owner interface's virtual 0, which returns it
// into `out`).
void TargetMatrix(Guest& g, Matrix* out, uint32_t owner) {
  const uint32_t function = *At<u32_be>(*At<u32_be>(owner) + 4 * CameraEffectOwnerSlots::kTargetMatrix);
  g.CallAddress(function, out, owner);
}

// The heading the camera turns to: the direction from the target to the
// eye, the turn from the target's back to that direction (its sign by the
// cross product's y, none when they line up within `straight`), and their
// sum. `on_line` is called when they line up.
struct EffectHeading {
  float heading;  // atan2 of the direction to the eye.
  float goal;     // heading + turn.
};
template <typename OnLine>
EffectHeading TurnTowardEye(Guest& g, const Vector& eye, const Matrix& target, float straight,
                            OnLine on_line) {
  ScalarFloats(g);
  const float tx = target.position.x;
  const float tz = target.position.z;
  const Vector to_eye = MakeVector(eye.x - tx, 0.0f, eye.z - tz, 1.0f);
  // Each step rounded on its own (no fused multiply-add), as the game's.
  const float back_x = -float(target.forward.x) * kEffectHalfSpan;
  const float back_z = -float(target.forward.z) * kEffectHalfSpan;
  const float behind_x = back_x + tx;
  const float behind_z = back_z + tz;
  const Vector behind = MakeVector(behind_x - tx, 0.0f, behind_z - tz, 1.0f);
  VectorFloats(g);
  const Vec direction = Normalize(Load(to_eye));
  const Vec back = Normalize(Load(behind));
  const float dot = X(Dot3(direction, back));
  ScalarFloats(g);
  float turn = 0.0f;
  if (!(dot >= straight)) {
    turn = float(game::crt::ArcCos(g, double(dot)));
    VectorFloats(g);
    Vector cross;
    Store(cross, Cross(direction, back));
    ScalarFloats(g);
    if (!(float(cross.y) >= 0.0f)) {
      turn = -turn;
    }
  } else {
    on_line();
  }
  Vector to = {};
  Store(to, direction);
  const float heading = float(game::crt::ArcTan2(g, double(float(to.x)), double(float(to.z))));
  return {heading, heading + turn};
}

// The eye behind the target at `heading`: 50 out along the turned forward,
// 20 above. Built at the frame's `eye_at` (with the turn at `turned_at`,
// scratch at `scratch_at`), then handed to the camera with the target's
// position.
void PlaceEffectEye(Guest& g, const StackFrame& frame, AppCameraCamera* camera, float heading,
                    Matrix* target, uint32_t turned_at, uint32_t scratch_at, uint32_t eye_at) {
  Matrix* turned = At<Matrix>(frame.Local(turned_at));
  Matrix* turn = At<Matrix>(frame.Local(scratch_at));
  *turned = Identity();
  RotationY(g, turn, WrapAngle(heading));
  MatrixMultiply(g, turned, turned, turn);
  ScalarFloats(g);
  Vector* eye = At<Vector>(frame.Local(eye_at));
  const float out_x = float(turned->forward.x) * kEffectHalfSpan;
  const float out_z = float(turned->forward.z) * kEffectHalfSpan;
  eye->x = out_x + float(target->position.x);
  eye->y = float(target->position.y) + kEffectHeight;
  eye->z = out_z + float(target->position.z);
  eye->w = 1.0f;
}

void SetEyeAndTarget(Guest& g, AppCameraCamera* camera, Vector* eye, Vector* target) {
  g.CallVirtual(camera, AppCameraCameraSlots::kSetEye, eye);
  g.CallVirtual(camera, AppCameraCameraSlots::kSetTarget, target);
}

// CameraPairEffect's update (virtual 7, sub_820A7198): the eye swings round
// behind the target: the heading eases (CameraEffectBlend) from the camera's
// direction from the target toward the target's back, the goal following
// the target while `following` is set.
void PairEffectUpdate(Guest& g, CameraPairEffect* effect, AppCameraCamera* camera) {
  StackFrame frame(g.ctx, 432);
  const Vector eye = reinterpret_cast<CameraPass*>(camera->camera)->position;
  Matrix* target = At<Matrix>(frame.Local(256));
  TargetMatrix(g, target, effect->owner);
  const EffectHeading turn = TurnTowardEye(g, eye, *target, kPairStraight, [] {});
  CameraPairState* state = effect->state;
  if (state->following != 0) {
    state->goal = turn.goal;
  }
  state->heading = float(CameraEffectBlend(double(turn.heading), double(turn.goal), double(turn.goal),
                                           kEffectRate, kEffectPull, kEffectPull, kEffectLead,
                                           kEffectMost));
  PlaceEffectEye(g, frame, camera, state->heading, target, 192, 128, 112);
  effect->state->goal = turn.goal;
  SetEyeAndTarget(g, camera, At<Vector>(frame.Local(112)), &target->position);
}

// CameraFlagEffect's update (virtual 7, sub_820A7C08): as the pair's, the
// heading and goal taken once at the start, eased more slowly; done once the
// camera lines up behind the target or after 60 updates.
void FlagEffectUpdate(Guest& g, CameraFlagEffect* effect, AppCameraCamera* camera) {
  StackFrame frame(g.ctx, 432);
  const Vector eye = reinterpret_cast<CameraPass*>(camera->camera)->position;
  Matrix* target = At<Matrix>(frame.Local(192));
  TargetMatrix(g, target, effect->owner);
  const EffectHeading turn =
      TurnTowardEye(g, eye, *target, kFlagStraight, [effect] { effect->state->done = 1; });
  if (effect->state->starting != 0) {
    effect->state->heading = turn.heading;
    effect->state->goal = turn.goal;
    effect->state->starting = 0;
  }
  CameraFlagState* state = effect->state;
  const float goal = state->goal;
  state->heading = float(CameraEffectBlend(double(float(state->heading)), double(goal), double(goal),
                                           kFlagRate, kFlagPull, kEffectPull, kEffectLead, kEffectMost));
  PlaceEffectEye(g, frame, camera, effect->state->heading, target, 256, 128, 112);
  SetEyeAndTarget(g, camera, At<Vector>(frame.Local(112)), &target->position);
  ScalarFloats(g);
  effect->state->updates = float(effect->state->updates) + 1.0f;
  if (!(float(effect->state->updates) <= kFlagUpdates)) {
    effect->state->done = 1;
  }
}

// CameraOrbitEffect's update (virtual 7, sub_820A7708): the eye and target
// the app camera changed since (then its change bits cleared); the stick
// moves the eye sideways (10 x 2 per full tilt, the eye's w less 1, as the
// game's); then the eye is held at `distance` from the target across the
// ground (nudged 0.1 off a zero distance), `height` above it.
void OrbitEffectUpdate(Guest& g, CameraOrbitEffect* effect, AppCameraCamera* camera) {
  StackFrame frame(g.ctx, 240);
  u32_be* processor_index = At<u32_be>(frame.Local(80));
  *processor_index = 0;
  const uint32_t processor =
      g.CallVirtual(At<void>(effect->base.source), kInputProcessorSlot, processor_index);
  void* owner = At<void>(effect->base.owner);
  auto changed = [&](uint32_t bit) {
    return uint8_t(g.CallVirtual(owner, CameraEffectOwnerSlots::kChanged, bit)) != 0;
  };
  Vector* returned = At<Vector>(frame.Local(112));
  if (changed(0)) {
    const uint32_t function = *At<u32_be>(*At<u32_be>(AddressOf(owner)) + 4 * CameraEffectOwnerSlots::kEye);
    effect->eye = *At<Vector>(g.CallAddress(function, returned, AddressOf(owner)));
  }
  if (changed(1)) {
    const uint32_t function = *At<u32_be>(*At<u32_be>(AddressOf(owner)) + 4 * CameraEffectOwnerSlots::kTarget);
    effect->target = *At<Vector>(g.CallAddress(function, returned, AddressOf(owner)));
  }
  if (changed(2)) {
    g.CallVirtual(owner, CameraEffectOwnerSlots::kDistance);
    effect->distance = float(g.ctx.f1.f64);
  }
  if (changed(3)) {
    g.CallVirtual(owner, CameraEffectOwnerSlots::kHeight);
    effect->height = float(g.ctx.f1.f64);
  }
  g.CallVirtual(owner, CameraEffectOwnerSlots::kClearChanges);

  ScalarFloats(g);
  Vector& eye = effect->eye;
  const Vector& target = effect->target;
  const Vector toward = MakeVector(float(target.x) - float(eye.x), float(target.y) - float(eye.y),
                                   float(target.z) - float(eye.z), 1.0f);
  const Vector up = MakeVector(0.0f, 1.0f, 0.0f, 1.0f);
  VectorFloats(g);
  Vector side;
  Store(side, Cross(Normalize(Load(toward)), Load(up)));
  i32_be* entry = At<i32_be>(frame.Local(84));
  *entry = kOrbitStickEntry;
  game::CopyTableEntry(returned, At<Vector>(processor), entry);
  const float stick = returned->x;
  i32_be* entry_again = At<i32_be>(frame.Local(88));
  *entry_again = kOrbitStickEntry;
  game::CopyTableEntry(returned, At<Vector>(processor), entry_again);
  ScalarFloats(g);
  float shift = stick * kOrbitStickScale;
  if (shift != 0.0f) {
    shift = shift * kOrbitStickStep;
    const Vector step = MakeVector(float(side.x) * shift, float(side.y) * shift, float(side.z) * shift, 1.0f);
    VectorFloats(g);
    Store(eye, simde_mm_sub_ps(Load(eye), Load(step)));
    ScalarFloats(g);
  }
  const float dx = float(target.x) - float(eye.x);
  const float dz = float(target.z) - float(eye.z);
  const float distance = std::sqrt(FusedMulAdd(dz, dz, dx * dx));
  if (distance == 0.0f) {
    eye.x = float(eye.x) + kOrbitNudge;
    eye.z = float(eye.z) + kOrbitNudge;
  }
  const float out = distance - float(effect->distance);
  eye.y = float(effect->height) + float(target.y);
  VectorFloats(g);
  Vector across;
  Store(across, Normalize(Load(MakeVector(dx, 0.0f, dz, 1.0f))));
  ScalarFloats(g);
  const float move_x = float(across.x) * out;
  const float move_z = float(across.z) * out;
  eye.x = float(eye.x) + move_x;
  eye.z = float(eye.z) + move_z;
  SetEyeAndTarget(g, camera, &effect->eye, &effect->target);
}

// The effect kinds CreateEffect makes.
constexpr int32_t kEffectEntry = 4;
constexpr int32_t kEffectLoopingEntry = 5;
constexpr int32_t kEffectOrbit = 9;
constexpr int32_t kEffectPair = 10;
constexpr int32_t kEffectFlag = 11;

void* ListOf(AppCamera* camera) { return At<void>(camera->list); }

// The flag word's bits: 1 << n.
uint32_t FlagBit(uint32_t n) { return (n & 32) != 0 ? 0 : 1u << (n & 31); }

// AppCamera::CreateEffect (virtual 40, sub_820A8180): a new effect of `kind`
// made for this camera; 0 for other kinds or no memory.
uint32_t CreateEffect(Guest& g, AppCamera* camera, int32_t kind) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t self = AddressOf(camera);
  if (kind == kEffectEntry || kind == kEffectLoopingEntry) {
    uint32_t entry = OperatorNew(g, 16);
    if (entry != 0) {
      game::AppCameraEntryConstruct(entry);
    }
    g.CallVirtual(At<void>(entry), CameraEffectSlots::kSetLooping,
                  kind == kEffectLoopingEntry ? 1u : 0u);
    return entry;
  }
  if (kind == kEffectOrbit) {
    const uint32_t effect = OperatorNew(g, 64);
    if (effect == 0) {
      return 0;
    }
    ConstructOrbitEffect(At<CameraOrbitEffect>(effect), self);
    return effect;
  }
  if (kind == kEffectPair || kind == kEffectFlag) {
    const uint32_t effect = OperatorNew(g, 16);
    if (effect == 0) {
      return 0;
    }
    if (kind == kEffectPair) {
      ConstructPairEffect(g, At<CameraPairEffect>(effect), self != 0 ? self + 8 : 0);
    } else {
      ConstructFlagEffect(g, At<CameraFlagEffect>(effect), self != 0 ? self + 12 : 0);
    }
    return effect;
  }
  return 0;
}

// AppCamera::PushEffect (virtual 12, sub_820A82A8): a new effect of `kind`
// (r4 passed on as is) onto the list.
bool PushEffect(Guest& g, AppCamera* camera, uint32_t kind) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t effect = g.CallVirtual(camera, AppCameraSlots::kCreateEffect, kind);
  g.CallVirtual(ListOf(camera), AppCameraListSlots::kAdd, effect);
  return true;
}

// AppCamera::SetEffect (virtual 13, sub_820A8300): nothing when the current
// effect is of `kind` already, otherwise a new one pushed.
uint32_t SetEffect(Guest& g, AppCamera* camera, int32_t kind) {
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t current = g.CallVirtual(camera, AppCameraSlots::kCurrentEffect);
  if (current != 0 &&
      int32_t(g.CallVirtual(At<void>(current), CameraEffectSlots::kKind)) == kind) {
    return 1;
  }
  return g.CallVirtual(camera, AppCameraSlots::kPushEffect, kind);
}

// AppCamera::RunEffect (virtual 43, sub_820A84C8): when it follows (+324),
// the effect gets the services' source and the camera (its virtuals 3 to 7),
// holds the camera if it asks, and, once done, is popped; then the camera's
// begin and end.
void RunEffect(Guest& g, AppCamera* camera, uint32_t effect) {
  constexpr uint32_t kGetSourceSlot = 2;
  guest::StackFrame frame(g.ctx, 112);
  AppCameraCamera* view = camera->camera;
  if (effect != 0 && uint8_t(g.CallVirtual(camera, AppCameraSlots::kFollows)) != 0) {
    void* object = At<void>(effect);
    const uint32_t source = g.CallVirtual(At<void>(camera->services), kGetSourceSlot);
    g.CallVirtual(object, CameraEffectSlots::kSetSource, source);
    for (uint32_t slot = CameraEffectSlots::kSetCamera; slot < CameraEffectSlots::kSetCamera + 5;
         slot++) {
      g.CallVirtual(object, slot, view);
    }
    if (uint8_t(g.CallVirtual(object, CameraEffectSlots::kHoldsCamera)) != 0) {
      g.CallVirtual(view, AppCameraCameraSlots::kHold);
    }
    g.CallVirtual(object, CameraEffectSlots::kSetSource, 0u);
    if (uint8_t(g.CallVirtual(object, CameraEffectSlots::kIsDone)) != 0) {
      g.CallVirtual(camera, AppCameraSlots::kPopEffect);
    }
  }
  g.CallVirtual(view, AppCameraCameraSlots::kBegin);
  g.CallVirtual(view, AppCameraCameraSlots::kEnd);
}

// AppCamera::Activate (virtual 9, sub_820A80C8): with a controller, the
// camera's +536..+544 cleared, the controller attached, and the default
// effect run.
void ActivateAppCamera(Guest& g, AppCamera* camera) {
  guest::StackFrame frame(g.ctx, 96);
  if (camera->controller == 0) {
    return;
  }
  camera->camera->unknown_536 = 0.0f;  // [0x82000A24]
  camera->camera->unknown_540 = 0;
  camera->camera->unknown_544 = 0;
  g.CallVirtual(At<void>(camera->controller), CameraControllerSlots::kAttach, camera->camera.get());
  const uint32_t effect = g.CallVirtual(camera, AppCameraSlots::kDefaultEffect);
  g.CallVirtual(camera, AppCameraSlots::kRunEffect, effect);
}

// AppCamera::OnMessage (virtual 47, sub_820A86C8): on message 6 it takes its
// handlers (key 0) off the app interface: handler, toggled handler, listener.
void AppCameraOnMessage(Guest& g, uint32_t app, const u32_be* message) {
  constexpr uint32_t kRemoveListenerSlot = 5;
  constexpr uint32_t kRemoveToggledHandlerSlot = 7;
  constexpr uint32_t kRemoveHandlerSlot = 8;
  guest::StackFrame frame(g.ctx, 112);
  if (*message != 6) {
    return;
  }
  u32_be* key = At<u32_be>(frame.Local(80));
  for (uint32_t slot : {kRemoveHandlerSlot, kRemoveToggledHandlerSlot, kRemoveListenerSlot}) {
    *key = 0;
    g.CallVirtual(At<void>(app), slot, key);
  }
}

// Deletes the list in *slot (its virtual 5) and clears the slot (sub_820A8760).
void ReleaseList(Guest& g, u32_be* slot) {
  guest::StackFrame frame(g.ctx, 96);
  if (*slot == 0) {
    return;
  }
  g.CallVirtual(At<void>(*slot), AppCameraListSlots::kDelete, 1u);
  *slot = 0;
}

// AppCamera::~AppCamera (sub_820A87E0): its list popped, inactive, the camera
// and the list released.
void DestroyAppCamera(Guest& g, AppCamera* camera) {
  guest::StackFrame frame(g.ctx, 112);
  camera->vtable = 0x82002670;
  camera->vtable_8 = 0x82002660;
  camera->vtable_12 = 0x82002654;
  g.CallVirtual(ListOf(camera), AppCameraListSlots::kPopBack);
  camera->unknown_340 = 0;
  game::app::DeleteGraphicsAndClearSlot(g, &camera->camera.address);  // The camera deleted (its virtual 4), cleared.
  ReleaseList(g, &camera->list);
}

}  // namespace

// AppCamera's flags (virtuals 1 and 2): r4 the bit's number.
extern "C" GUEST_FUNC(sub_820A8010) {
  SBX_CAMERAS_FALLBACK(sub_820A8010)
  At<AppCamera>(ctx.r3.u32)->unknown_4 |= FlagBit(ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A8028) {
  SBX_CAMERAS_FALLBACK(sub_820A8028)
  ctx.r3.u64 = (At<AppCamera>(ctx.r3.u32)->unknown_4 & FlagBit(ctx.r4.u32)) != 0;
}

// The +324 and +328 switches (virtuals 31 and 32 set, 33 and 34 get).
extern "C" GUEST_FUNC(sub_820A8048) {
  SBX_CAMERAS_FALLBACK(sub_820A8048)
  At<AppCamera>(ctx.r3.u32)->unknown_324 = uint8_t(ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A8058) {
  SBX_CAMERAS_FALLBACK(sub_820A8058)
  At<AppCamera>(ctx.r3.u32)->unknown_328 = uint8_t(ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A88D8) {
  SBX_CAMERAS_FALLBACK(sub_820A88D8)
  ctx.r3.u64 = At<AppCamera>(ctx.r3.u32)->unknown_324 != 0;
}

extern "C" GUEST_FUNC(sub_820A88F0) {
  SBX_CAMERAS_FALLBACK(sub_820A88F0)
  ctx.r3.u64 = At<AppCamera>(ctx.r3.u32)->unknown_328 != 0;
}

// AppCamera::Reset (virtual 7): the camera's Reset, then Deactivate.
extern "C" GUEST_FUNC(sub_820A8068) {
  SBX_CAMERAS_FALLBACK(sub_820A8068)
  AppCamera* camera = At<AppCamera>(ctx.r3.u32);
  guest::StackFrame frame(g.ctx, 96);
  g.CallVirtual(camera->camera.get(), AppCameraCameraSlots::kReset);
  g.CallVirtual(camera, AppCameraSlots::kDeactivate);
}

// AppCamera::Deactivate (virtual 8) and IsActive (18).
extern "C" GUEST_FUNC(sub_820A80B8) {
  SBX_CAMERAS_FALLBACK(sub_820A80B8)
  At<AppCamera>(ctx.r3.u32)->unknown_340 = 0;
}

extern "C" GUEST_FUNC(sub_820A8868) {
  SBX_CAMERAS_FALLBACK(sub_820A8868)
  ctx.r3.u64 = At<AppCamera>(ctx.r3.u32)->unknown_340 != 0;
}

extern "C" GUEST_FUNC(sub_820A80C8) {
  SBX_CAMERAS_FALLBACK(sub_820A80C8)
  ActivateAppCamera(g, At<AppCamera>(ctx.r3.u32));
}

// Virtual 10: +316 set to 0 or 1 (other values ignored).
extern "C" GUEST_FUNC(sub_820A8168) {
  SBX_CAMERAS_FALLBACK(sub_820A8168)
  const uint32_t value = ctx.r4.u32;
  if (value == 0 || value == 1) {
    At<AppCamera>(ctx.r3.u32)->unknown_316 = value;
  }
}

// The effects: PushEffect (12), SetEffect (13), PopEffect (14: the list's
// PopBack, true when it answers nonzero), CurrentEffect (15: the list's
// last), CreateEffect (40).
extern "C" GUEST_FUNC(sub_820A82A8) {
  SBX_CAMERAS_FALLBACK(sub_820A82A8)
  ctx.r3.u64 = PushEffect(g, At<AppCamera>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A8300) {
  SBX_CAMERAS_FALLBACK(sub_820A8300)
  ctx.r3.u64 = SetEffect(g, At<AppCamera>(ctx.r3.u32), int32_t(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820A8388) {
  SBX_CAMERAS_FALLBACK(sub_820A8388)
  guest::StackFrame frame(g.ctx, 96);
  ctx.r3.u64 = g.CallVirtual(ListOf(At<AppCamera>(ctx.r3.u32)), AppCameraListSlots::kPopBack) != 0;
}

extern "C" GUEST_FUNC(sub_820A83C8) {
  SBX_CAMERAS_FALLBACK(sub_820A83C8)
  ctx.r3.u64 = g.CallVirtual(ListOf(At<AppCamera>(ctx.r3.u32)), AppCameraListSlots::kLast);
}

extern "C" GUEST_FUNC(sub_820A8180) {
  SBX_CAMERAS_FALLBACK(sub_820A8180)
  ctx.r3.u64 = CreateEffect(g, At<AppCamera>(ctx.r3.u32), int32_t(ctx.r4.u32));
}

// Virtual 35: +320 (a byte), +332 and +336.
extern "C" GUEST_FUNC(sub_820A83E0) {
  SBX_CAMERAS_FALLBACK(sub_820A83E0)
  AppCamera* camera = At<AppCamera>(ctx.r3.u32);
  camera->unknown_332 = ctx.r5.u32;
  camera->unknown_336 = ctx.r6.u32;
  camera->unknown_320 = uint8_t(ctx.r4.u32);
}

// While active, the camera's +696 (36), whether its +736 is set (37), its
// +720 vector into r4 (38) and its +732 (39); 0 otherwise.
extern "C" GUEST_FUNC(sub_820A83F8) {
  SBX_CAMERAS_FALLBACK(sub_820A83F8)
  AppCamera* camera = At<AppCamera>(ctx.r3.u32);
  ctx.f1.f64 = double(camera->unknown_340 != 0 ? float(camera->camera->unknown_696) : 0.0f);
}

extern "C" GUEST_FUNC(sub_820A8420) {
  SBX_CAMERAS_FALLBACK(sub_820A8420)
  AppCamera* camera = At<AppCamera>(ctx.r3.u32);
  ctx.r3.u64 = camera->unknown_340 != 0 && camera->camera->unknown_736 != 0;
}

extern "C" GUEST_FUNC(sub_820A8450) {
  SBX_CAMERAS_FALLBACK(sub_820A8450)
  AppCamera* camera = At<AppCamera>(ctx.r3.u32);
  if (camera->unknown_340 == 0) {
    return;
  }
  f32_be* out = At<f32_be>(ctx.r4.u32);
  for (int i = 0; i < 3; i++) {
    out[i] = camera->camera->unknown_720[i];
  }
}

extern "C" GUEST_FUNC(sub_820A8480) {
  SBX_CAMERAS_FALLBACK(sub_820A8480)
  AppCamera* camera = At<AppCamera>(ctx.r3.u32);
  ctx.f1.f64 = double(camera->unknown_340 != 0 ? float(camera->camera->unknown_732) : 0.0f);
}

// AppCamera::SetController (virtual 41): false for none.
extern "C" GUEST_FUNC(sub_820A84A8) {
  SBX_CAMERAS_FALLBACK(sub_820A84A8)
  const uint32_t controller = ctx.r4.u32;
  if (controller == 0) {
    ctx.r3.u64 = 0;
    return;
  }
  At<AppCamera>(ctx.r3.u32)->controller = controller;
  ctx.r3.u64 = 1;
}

// AppCamera::RunEffect (virtual 43): r4 the effect.
extern "C" GUEST_FUNC(sub_820A84C8) {
  SBX_CAMERAS_FALLBACK(sub_820A84C8)
  RunEffect(g, At<AppCamera>(ctx.r3.u32), ctx.r4.u32);
}

// AppCamera::Update (virtual 44): the controller's update with the camera.
extern "C" GUEST_FUNC(sub_820A8650) {
  SBX_CAMERAS_FALLBACK(sub_820A8650)
  AppCamera* camera = At<AppCamera>(ctx.r3.u32);
  g.CallVirtual(At<void>(camera->controller), CameraControllerSlots::kUpdate,
                camera->camera.get());
}

// Virtuals 45 and 46: the current effect run, if any.
extern "C" GUEST_FUNC(sub_820A8670) {
  SBX_CAMERAS_FALLBACK(sub_820A8670)
  AppCamera* camera = At<AppCamera>(ctx.r3.u32);
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t effect = g.CallVirtual(camera, AppCameraSlots::kCurrentEffect);
  if (effect != 0) {
    g.CallVirtual(camera, AppCameraSlots::kRunEffect, effect);
  }
}

// AppCamera::OnMessage (virtual 47): r4 the app interface, r5 the message.
extern "C" GUEST_FUNC(sub_820A86C8) {
  SBX_CAMERAS_FALLBACK(sub_820A86C8)
  AppCameraOnMessage(g, ctx.r4.u32, At<u32_be>(ctx.r5.u32));
}

// The list released (virtual 5, freed) and its slot cleared: r3 the slot.
extern "C" GUEST_FUNC(sub_820A8760) {
  SBX_CAMERAS_FALLBACK(sub_820A8760)
  ReleaseList(g, At<u32_be>(ctx.r3.u32));
}

// AppCamera::~AppCamera
extern "C" GUEST_FUNC(sub_820A87E0) {
  SBX_CAMERAS_FALLBACK(sub_820A87E0)
  DestroyAppCamera(g, At<AppCamera>(ctx.r3.u32));
}

// Calls to the object's own virtuals 46, 47 and 45 (r3 and the rest passed on).
extern "C" GUEST_FUNC(sub_820A87B0) {
  SBX_CAMERAS_FALLBACK(sub_820A87B0)
  g.CallVirtual(At<void>(ctx.r3.u32), 46);
}

extern "C" GUEST_FUNC(sub_820A87C0) {
  SBX_CAMERAS_FALLBACK(sub_820A87C0)
  g.CallVirtual(At<void>(ctx.r3.u32), 47);
}

extern "C" GUEST_FUNC(sub_820A87D0) {
  SBX_CAMERAS_FALLBACK(sub_820A87D0)
  g.CallVirtual(At<void>(ctx.r3.u32), 45);
}

// The +48 and +64 vectors (virtuals 19 and 20 set them with flags 1 and 2;
// 3 and 4 copy them out to r3, r4 the camera) and the +80 and +84 floats (21
// and 22 set them with flags 4 and 8 from r4's float; 5 and 6 get them).
extern "C" GUEST_FUNC(sub_820A8938) {
  SBX_CAMERAS_FALLBACK(sub_820A8938)
  AppCamera* camera = At<AppCamera>(ctx.r3.u32);
  camera->unknown_4 |= 1;
  camera->unknown_48[0] = *At<Vector>(ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A8958) {
  SBX_CAMERAS_FALLBACK(sub_820A8958)
  AppCamera* camera = At<AppCamera>(ctx.r3.u32);
  camera->unknown_4 |= 2;
  camera->unknown_48[1] = *At<Vector>(ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A8990) {
  SBX_CAMERAS_FALLBACK(sub_820A8990)
  *At<Vector>(ctx.r3.u32) = At<AppCamera>(ctx.r4.u32)->unknown_48[0];
}

extern "C" GUEST_FUNC(sub_820A89A8) {
  SBX_CAMERAS_FALLBACK(sub_820A89A8)
  *At<Vector>(ctx.r3.u32) = At<AppCamera>(ctx.r4.u32)->unknown_48[1];
}

extern "C" GUEST_FUNC(sub_820A8880) {
  SBX_CAMERAS_FALLBACK(sub_820A8880)
  AppCamera* camera = At<AppCamera>(ctx.r3.u32);
  camera->unknown_4 |= 4;
  camera->unknown_80 = *At<f32_be>(ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A8898) {
  SBX_CAMERAS_FALLBACK(sub_820A8898)
  AppCamera* camera = At<AppCamera>(ctx.r3.u32);
  camera->unknown_4 |= 8;
  camera->unknown_84 = *At<f32_be>(ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A8908) {
  SBX_CAMERAS_FALLBACK(sub_820A8908)
  ctx.f1.f64 = double(float(At<AppCamera>(ctx.r3.u32)->unknown_80));
}

extern "C" GUEST_FUNC(sub_820A8910) {
  SBX_CAMERAS_FALLBACK(sub_820A8910)
  ctx.f1.f64 = double(float(At<AppCamera>(ctx.r3.u32)->unknown_84));
}

// The matrices at +96, +160 and +240 set from r4's (virtuals 23, 24, 27).
extern "C" GUEST_FUNC(sub_820A8978) {
  SBX_CAMERAS_FALLBACK(sub_820A8978)
  MatrixCopy(g, At<Matrix>(ctx.r3.u32 + offsetof(AppCamera, unknown_96)), At<Matrix>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820A8980) {
  SBX_CAMERAS_FALLBACK(sub_820A8980)
  MatrixCopy(g, At<Matrix>(ctx.r3.u32 + offsetof(AppCamera, unknown_96) + 4 * sizeof(Vector)),
                   At<Matrix>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820A8988) {
  SBX_CAMERAS_FALLBACK(sub_820A8988)
  MatrixCopy(g, At<Matrix>(ctx.r3.u32 + offsetof(AppCamera, unknown_240)), At<Matrix>(ctx.r4.u32));
}

// Floats set from f1 (virtuals 26, 28, 29).
extern "C" GUEST_FUNC(sub_820A88B8) {
  SBX_CAMERAS_FALLBACK(sub_820A88B8)
  At<AppCamera>(ctx.r3.u32)->unknown_228 = float(ctx.f1.f64);
}

extern "C" GUEST_FUNC(sub_820A88C0) {
  SBX_CAMERAS_FALLBACK(sub_820A88C0)
  At<AppCamera>(ctx.r3.u32)->unknown_304 = float(ctx.f1.f64);
}

extern "C" GUEST_FUNC(sub_820A88C8) {
  SBX_CAMERAS_FALLBACK(sub_820A88C8)
  At<AppCamera>(ctx.r3.u32)->unknown_308 = float(ctx.f1.f64);
}

// The floats virtuals 25, 26, 28 and 29 set, read through the interfaces:
// +8's slots 2 and 3 (+224, +228), +12's slots 1 and 2 (+304, +308).
extern "C" GUEST_FUNC(sub_820A8918) {
  SBX_CAMERAS_FALLBACK(sub_820A8918)
  ctx.f1.f64 = double(float(At<AppCamera>(ctx.r3.u32 - 8)->unknown_224));
}

extern "C" GUEST_FUNC(sub_820A8920) {
  SBX_CAMERAS_FALLBACK(sub_820A8920)
  ctx.f1.f64 = double(float(At<AppCamera>(ctx.r3.u32 - 8)->unknown_228));
}

extern "C" GUEST_FUNC(sub_820A8928) {
  SBX_CAMERAS_FALLBACK(sub_820A8928)
  ctx.f1.f64 = double(float(At<AppCamera>(ctx.r3.u32 - 12)->unknown_304));
}

extern "C" GUEST_FUNC(sub_820A8930) {
  SBX_CAMERAS_FALLBACK(sub_820A8930)
  ctx.f1.f64 = double(float(At<AppCamera>(ctx.r3.u32 - 12)->unknown_308));
}

// The +8 interface's slot 0: the +96 matrix copied out to r3 (the rows' w
// set first, then the 64 bytes copied over them).
extern "C" GUEST_FUNC(sub_820A89C0) {
  SBX_CAMERAS_FALLBACK(sub_820A89C0)
  Matrix* out = At<Matrix>(ctx.r3.u32);
  const uint32_t app_camera = ctx.r4.u32 - 8;
  guest::StackFrame frame(g.ctx, 96);
  for (Vector* row : {&out->right, &out->up, &out->forward, &out->position}) {
    row->w = 1.0f;
  }
  renderer::Memcpy(g, AddressOf(out), app_camera + uint32_t(offsetof(AppCamera, unknown_96)), 64u);  // memcpy
  ctx.r3.u64 = AddressOf(out);
}

// AppCamera's deleting destructor (virtual 48).
extern "C" GUEST_FUNC(sub_820A8AB0) {
  SBX_CAMERAS_FALLBACK(sub_820A8AB0)
  const uint32_t object = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  guest::StackFrame frame(g.ctx, 112);
  DestroyAppCamera(g, At<AppCamera>(object));
  ctx.r3.u64 = DeleteIfFlagged(g, object, flags);
}

// CameraFollow::Step: r3 out, r4 current, r5 target, r6 previous; f1 rate,
// f2 pull, f3 rest, f4 lead, f5 most. Returns r3.
extern "C" GUEST_FUNC(sub_820A6698) {
  SBX_CAMERAS_FALLBACK(sub_820A6698)
  ctx.r3.u64 = AddressOf(game::CameraFollowStep(
      g, At<Vector>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
      At<Vector>(ctx.r6.u32), float(ctx.f1.f64), float(ctx.f2.f64), float(ctx.f3.f64),
      float(ctx.f4.f64), float(ctx.f5.f64)));
}

// CameraFollow::Aim: r3 the angles, r4 from, r5 to. Returns r3.
extern "C" GUEST_FUNC(sub_820A9CB0) {
  SBX_CAMERAS_FALLBACK(sub_820A9CB0)
  ctx.r3.u64 = AddressOf(game::CameraFollowAim(g, At<Vector>(ctx.r3.u32), At<Vector>(ctx.r4.u32),
                                               At<Vector>(ctx.r5.u32)));
}

// AppCamera::Camera's follow update and its aim at the target (r3 the camera).
extern "C" GUEST_FUNC(sub_820AA040) {
  SBX_CAMERAS_FALLBACK(sub_820AA040)
  auto* camera = At<game::AppCameraCamera>(ctx.r3.u32);
  FollowCameraUpdate(g, camera);
  ctx.r3.u64 = AddressOf(&reinterpret_cast<CameraPass*>(camera->camera)->angles);  // As the aim leaves it.
}

extern "C" GUEST_FUNC(sub_820AA150) {
  SBX_CAMERAS_FALLBACK(sub_820AA150)
  auto* camera = At<game::AppCameraCamera>(ctx.r3.u32);
  auto* pass = reinterpret_cast<CameraPass*>(camera->camera);
  ctx.r3.u64 = AddressOf(game::CameraFollowAim(g, &pass->angles, &pass->position, &camera->target));
}

// The camera effects' updates (virtual 7): r3 the effect, r4 the app
// camera's camera.
extern "C" GUEST_FUNC(sub_820A7198) {
  SBX_CAMERAS_FALLBACK(sub_820A7198)
  PairEffectUpdate(g, At<CameraPairEffect>(ctx.r3.u32), At<AppCameraCamera>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820A7708) {
  SBX_CAMERAS_FALLBACK(sub_820A7708)
  OrbitEffectUpdate(g, At<CameraOrbitEffect>(ctx.r3.u32), At<AppCameraCamera>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820A7C08) {
  SBX_CAMERAS_FALLBACK(sub_820A7C08)
  FlagEffectUpdate(g, At<CameraFlagEffect>(ctx.r3.u32), At<AppCameraCamera>(ctx.r4.u32));
}
