// Front-end type 6 and 7 screens and the garage stage (--native_type67_modes;
// the screens' parts are in type67_lists.cpp and type67_panels.cpp).

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/archive.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/options_load_save.h"
#include "game/options_pages.h"
#include "game/race_camera.h"
#include "game/race_states.h"
#include "game/scene.h"
#include "game/scene_loads.h"
#include "game/scene_models.h"
#include "game/sound_layer.h"
#include "game/stand_models.h"
#include "game/strings.h"
#include "game/type67_screens.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/vector_unit.h"
#include "hooks/kd3_test.h"
#include "hooks/native_calls.h"

#include <bit>
#include <cstring>

SBX_SETTING_BOOL(native_type67_modes, true, "Overrides", "Menus",
                 "Type 6 and 7 modes and their screens.");

namespace {

using game::GaragePose;
using game::StateTable;
using game::vu::Add;
using game::vu::Load;
using game::vu::Make;
using game::vu::Multiply;
using game::vu::MultiplyAdd;
using game::vu::NegativeMultiplySubtract;
using game::vu::Normalize;
using game::vu::RoundNearest;
using game::vu::ScalarFloats;
using game::vu::Splat;
using game::vu::Store;
using game::vu::Vec;
using game::vu::VectorFloats;
using game::Vector;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kMemRelease = 0x8000;

struct CameraPreset {
  uint8_t unknown_0[4];
  f32_be unknown_4[3];
  Vector points[3];
};

constexpr uint32_t kGarageCameraPresets = 0x82609388;

constexpr uint32_t kControllerOptionBuffers = 0x826C7F34;

// Four dialog movie slots and movies, from these.
constexpr uint32_t kDialogMovieSlots = 16;
constexpr uint32_t kDialogMovies = 0x581E;

constexpr uint32_t kControllerOptionsOpenState = 4;
constexpr uint32_t kScreenWaitState = 9;



void ReleaseStandScene(Guest& g);
void LoadCameraPresets(Guest& g, game::GarageCamera* camera);

void FreeBuffer(Guest& g, u32_be& buffer) {
  g.Call(sub_82292D70, buffer, 0u, kMemRelease);  // VirtualFree
}

// The first screens' three buffers freed, then cleared.
void FreeFirstScreenBuffers(Guest& g, game::FirstScreen* screen) {
  FreeBuffer(g, screen->state);
  FreeBuffer(g, screen->pages);
  FreeBuffer(g, screen->cursor);
  screen->state = 0;
  screen->pages = 0;
  screen->cursor = 0;
}

void SetPoint(Vector& v, float y) {
  v = Vector{0.0f, y, 0.0f, 1.0f};
}

void ConstructCameraPreset(CameraPreset* preset) {
  for (f32_be& v : preset->unknown_4) {
    v = 0.0f;
  }
  for (Vector& point : preset->points) {
    SetPoint(point, 0.0f);
  }
}

void ResetGaragePose(GaragePose* pose) {
  pose->lid = 0.0f;
  SetPoint(pose->doors, 0.0f);
  SetPoint(pose->unknown_32, 0.0f);
  SetPoint(pose->angles, -0.704335f);
  pose->doors_folding = 0;
}

float ImageFloat(uint32_t address) { return float(*At<f32_be>(address)); }

double ImageDouble(uint32_t address) {
  return std::bit_cast<double>(uint64_t(*At<guest::be<uint64_t>>(address)));
}

// --- The garage camera's quaternion ---

// Every lane's sine and cosine (XMVectorSinCos): the angle brought into
// -pi..pi by whole turns, then the Taylor series to the 23rd and 22nd powers,
// each power made from two smaller ones as the game makes them.
constexpr uint32_t kSineTerms = 0x820009B0;    // 12 floats: 1, -1/3!, 1/5!, ...
constexpr uint32_t kCosineTerms = 0x820009E0;  // 12 floats: 1, -1/2!, 1/4!, ...
constexpr uint32_t kTurnConstants = 0x82000A10;  // pi, 2 pi, 1 / pi, 1 / (2 pi)

void SinCos(Vec angle, Vec& sine, Vec& cosine) {
  const f32_be* sine_terms = At<f32_be>(kSineTerms);
  const f32_be* cosine_terms = At<f32_be>(kCosineTerms);
  const f32_be* turn = At<f32_be>(kTurnConstants);
  const Vec turns = RoundNearest(Multiply(angle, Splat(turn[3])));
  const Vec x = NegativeMultiplySubtract(Splat(turn[1]), turns, angle);

  Vec power[24];
  power[1] = x;
  power[2] = Multiply(x, x);
  power[3] = Multiply(power[2], x);
  power[4] = Multiply(power[2], power[2]);
  power[5] = Multiply(power[3], power[2]);
  power[6] = Multiply(power[3], power[3]);
  power[7] = Multiply(power[4], power[3]);
  power[8] = Multiply(power[4], power[4]);
  power[9] = Multiply(power[5], power[4]);
  power[10] = Multiply(power[5], power[5]);
  power[11] = Multiply(power[6], power[5]);
  power[12] = Multiply(power[6], power[6]);
  power[13] = Multiply(power[7], power[6]);
  power[14] = Multiply(power[7], power[7]);
  power[15] = Multiply(power[8], power[7]);
  power[16] = Multiply(power[8], power[8]);
  power[17] = Multiply(power[9], power[8]);
  power[18] = Multiply(power[9], power[9]);
  power[19] = Multiply(power[10], power[9]);
  power[20] = Multiply(power[10], power[10]);
  power[21] = Multiply(power[11], power[10]);
  power[22] = Multiply(power[11], power[11]);
  power[23] = Multiply(power[12], power[11]);

  // The series' first terms are x and 1 themselves.
  sine = x;
  cosine = Splat(1.0f);
  for (int term = 1; term < 12; term++) {
    sine = MultiplyAdd(Splat(sine_terms[term]), power[2 * term + 1], sine);
    cosine = MultiplyAdd(Splat(cosine_terms[term]), power[2 * term], cosine);
  }
}

// The quaternion for a pitch, yaw and roll (XMQuaternionRotationRollPitchYaw):
// the half angles' sines and cosines multiplied out in the game's order.
void QuaternionFromAngles(Guest& g, Vector* out, float yaw, float pitch, float roll) {
  VectorFloats(g);
  const Vec half_angles = Multiply(Make(pitch, yaw, roll, 0.0f), Splat(0.5f));
  Vec sine, cosine;
  SinCos(half_angles, sine, cosine);
  alignas(16) float s[4], c[4];
  simde_mm_store_ps(s, sine);
  simde_mm_store_ps(c, cosine);
  // Lane 3 holds the pitch's, lane 2 the yaw's, lane 1 the roll's.
  const float sp = s[3], sy = s[2], sr = s[1];
  const float cp = c[3], cy = c[2], cr = c[1];
  const Vec first = Multiply(Multiply(Make(cp, -sp, -sp, sp), Make(sy, cy, sy, sy)),
                             Make(sr, sr, cr, sr));
  const Vec second = Multiply(Multiply(Make(sp, cp, cp, cp), Make(cy, sy, cy, cy)),
                              Make(cr, cr, sr, cr));
  Store(*out, Add(first, second));
  ScalarFloats(g);
}

// --- GarageLights::Init ---

// The stand's 11 lights, six vectors each, start as the copy at
// kLightDefaults; lights 0 to 2 are the directional ones and 3 to 6 the spot
// lights, whose cone angles sit in their fifth vector. Init hands each to the
// renderer's light tables.
constexpr int kLights = 11;
constexpr int kVectorsPerLight = 6;
constexpr int kDirectionalLights = 3;
constexpr int kFirstSpotLight = 3;
constexpr int kSpotLights = 4;
constexpr uint32_t kLightDefaults = 0x826258B0;
constexpr uint32_t kAmbientColor = 0x8264EA60;
// The directional lights' second to fourth vectors, three slots each.
constexpr uint32_t kDirectionalTables[3] = {0x8296DDB0, 0x8296DDE0, 0x8296DE10};
// The spot lights' tables, eight slots each: their first vector, their
// direction (normalized), their third and fourth vectors, the cone record and
// their sixth vector.
constexpr uint32_t kSpotFirst = 0x8296DE40;
constexpr uint32_t kSpotDirections = 0x8296E040;
constexpr uint32_t kSpotThird = 0x8296DF40;
constexpr uint32_t kSpotFourth = 0x8296DFC0;
constexpr uint32_t kSpotCones = 0x8296E0C0;
constexpr uint32_t kSpotSixth = 0x8296DEC0;

constexpr float kAmbientLevel = 0.08f;          // 0x820029F4
constexpr float kDegreesToRadians = 0.0174532924f;  // 0x82002920
constexpr float kConeFalloff = 1.04719758f;     // 0x82009DF4, pi / 3

Vector* LightVector(game::GarageLights* lights, int light, int part) {
  return reinterpret_cast<Vector*>(lights->colors[light * kVectorsPerLight + part]);
}

Vector* TableSlot(uint32_t table, int slot) { return guest::Element<Vector>(table, uint32_t(slot)); }

double Cos(Guest& g, float angle) {
  g.ctx.f1.f64 = double(angle);
  g.Call(sub_8258E218);  // cos
  return g.ctx.f1.f64;
}

void InitGarageLights(Guest& g, game::GarageLights* lights) {
  std::memcpy(lights->colors, At<uint8_t>(kLightDefaults), kLights * kVectorsPerLight * sizeof(Vector));
  ScalarFloats(g);
  const float ambient[4] = {kAmbientLevel, kAmbientLevel, kAmbientLevel, 1.0f};
  for (int i = 0; i < 4; i++) {
    lights->ambient[i] = ambient[i];
  }
  std::memcpy(At<uint8_t>(kAmbientColor), lights->ambient, sizeof(lights->ambient));

  for (int light = 0; light < kDirectionalLights; light++) {
    for (int part = 0; part < 3; part++) {
      *TableSlot(kDirectionalTables[part], light) = *LightVector(lights, light, part + 1);
    }
  }

  for (int spot = 0; spot < kSpotLights; spot++) {
    const int light = kFirstSpotLight + spot;
    const Vector& cone = *LightVector(lights, light, 4);
    // The cone's two angles (degrees, full width) as the cosines of their
    // halves; the game takes the outer one twice.
    ScalarFloats(g);
    const float outer = float(Cos(g, float(float(cone.x) * 0.5f) * kDegreesToRadians));
    const float inner = float(Cos(g, float(float(cone.y) * 0.5f) * kDegreesToRadians));
    const double inner_again = Cos(g, float(float(cone.y) * 0.5f) * kDegreesToRadians);
    const double outer_again = Cos(g, float(float(cone.x) * 0.5f) * kDegreesToRadians);
    ScalarFloats(g);
    const Vector cone_record = {float(outer_again), float(inner_again), 1.0f / (outer - inner), kConeFalloff};

    VectorFloats(g);
    Vector direction;
    Store(direction, Normalize(Load(*LightVector(lights, light, 1))));
    ScalarFloats(g);

    *TableSlot(kSpotFirst, spot) = *LightVector(lights, light, 0);
    *TableSlot(kSpotDirections, spot) = direction;
    *TableSlot(kSpotThird, spot) = *LightVector(lights, light, 2);
    *TableSlot(kSpotFourth, spot) = *LightVector(lights, light, 3);
    *TableSlot(kSpotCones, spot) = cone_record;
    *TableSlot(kSpotSixth, spot) = *LightVector(lights, light, 5);
  }
}

// GarageCamera::Reset: the eye and target at the origin, the default pitch,
// position and distance, a 60-degree field of view and its zoom, an
// identity rotation and the orientation from zero angles.
void ResetGarageCamera(Guest& g, game::GarageCamera* camera) {
  constexpr uint32_t kZero = 0x82000A24;
  constexpr uint32_t kOne = 0x82000A20;
  constexpr uint32_t kPi = 0x82002200;
  constexpr uint32_t kPositionX = 0x82009E24;     // 1.35
  constexpr uint32_t kPositionY = 0x820029E8;     // 0.4
  constexpr uint32_t kPitch = 0x82009E20;         // 0.401397
  constexpr uint32_t kFieldOfView = 0x82000F0C;   // 60
  constexpr uint32_t kFieldOfViewAngle = 0x82009E18;  // A double: pi / 3.
  constexpr uint32_t kZoomScale = 0x82009DF8;     // 640
  constexpr uint32_t kDistance = 0x82009E10;      // 5.14987
  guest::StackFrame frame(g.ctx, 304);
  const float zero = ImageFloat(kZero);
  const float one = ImageFloat(kOne);
  camera->eye = Vector{zero, zero, zero, one};
  camera->target = Vector{zero, zero, zero, one};
  const Vector eye = camera->eye;
  const Vector target = camera->target;
  camera->eye_offset = Vector{float(double(eye.x) - double(target.x)), float(double(eye.y) - double(target.y)),
                              float(double(eye.z) - double(target.z)), one};
  camera->unknown_64 = Vector{zero, zero, zero, one};
  camera->unknown_80 = Vector{zero, zero, zero, one};
  camera->unknown_240 = zero;
  camera->unknown_244 = ImageFloat(kPi);
  camera->roll = zero;
  camera->unknown_252 = one;
  camera->position = Vector{ImageFloat(kPositionX), ImageFloat(kPositionY), zero, one};
  camera->unknown_96 = zero;
  camera->pitch = ImageFloat(kPitch);
  camera->unknown_104 = zero;
  camera->field_of_view = ImageFloat(kFieldOfView);
  g.ctx.f1.f64 = ImageDouble(kFieldOfViewAngle);
  g.Call(sub_8258E2F0);  // tan
  const float tangent = float(g.ctx.f1.f64);
  camera->zoom = float(double(ImageFloat(kZoomScale)) / double(tangent));
  Vector* rows = At<Vector>(frame.Local(192));
  rows[0] = Vector{1.0f, 0.0f, 0.0f, 0.0f};
  rows[1] = Vector{0.0f, 1.0f, 0.0f, 0.0f};
  rows[2] = Vector{0.0f, 0.0f, 1.0f, 0.0f};
  rows[3] = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  g.Call(sub_8258CB90, camera->rotation, rows, uint32_t(sizeof(camera->rotation)));  // memcpy
  camera->yaw = zero;
  camera->distance = ImageFloat(kDistance);
  QuaternionFromAngles(g, &camera->orientation, zero, zero, zero);
}

// The camera's step, then a clamp (a NaN takes the top).
void StepClamped(f32_be& field, float step, uint32_t low, uint32_t high) {
  float v = float(double(float(field)) + double(step));
  if (v < ImageFloat(low)) {
    v = ImageFloat(low);
  } else if (!(v <= ImageFloat(high))) {
    v = ImageFloat(high);
  }
  field = v;
}

// The camera's step on an angle, wrapped to -pi..pi (a NaN takes pi).
void StepWrapped(f32_be& field, float step) {
  constexpr uint32_t kMinusPi = 0x8200299C;
  constexpr uint32_t kPi = 0x82002200;
  float v = float(double(float(field)) + double(step));
  if (!(v >= ImageFloat(kMinusPi))) {
    v = ImageFloat(kPi);
  } else if (!(v <= ImageFloat(kPi))) {
    v = ImageFloat(kMinusPi);
  }
  field = v;
}

void Step(f32_be& field, float step) { field = float(double(float(field)) + double(step)); }

// GarageCamera::Command: commands 0 to 19 step one value up or down (0-1
// pitch, 2-3 yaw, 4-5 distance (these mark the camera moved), 6-7 the field
// of view, 8-13 three more angles, 14-19 the position's y, x and z); 20
// resets it. Then the orientation and rotation are rebuilt from yaw and
// pitch.
void CommandGarageCamera(Guest& g, game::GarageCamera* camera, uint32_t command) {
  constexpr uint32_t kAngleStep = 0x82002920;     // One degree.
  constexpr uint32_t kTenth = 0x82001F94;         // The pitch's floor, the field of view's step.
  constexpr uint32_t kOne = 0x82000A20;
  constexpr uint32_t kDistanceStep = 0x820021EC;  // 0.01
  constexpr uint32_t kNearest = 0x820021B8;       // 4
  constexpr uint32_t kFarthest = 0x82003590;      // 7
  constexpr uint32_t kNarrowest = 0x82001FB0;     // 10 degrees
  constexpr uint32_t kWidest = 0x82002A10;        // 100 degrees
  constexpr uint32_t kPositionStep = 0x820021C4;  // 0.05
  constexpr uint32_t kZero = 0x82000A24;
  constexpr uint32_t kMoved = 1;
  constexpr uint32_t kResetting = 2;
  guest::StackFrame frame(g.ctx, 176);
  const float angle = ImageFloat(kAngleStep);
  const float distance = ImageFloat(kDistanceStep);
  const float position = ImageFloat(kPositionStep);
  const auto down = [](float step) { return -step; };
  switch (command) {
    case 0:
    case 1:
      StepClamped(camera->pitch, command == 0 ? angle : down(angle), kTenth, kOne);
      camera->mode = kMoved;
      break;
    case 2:
    case 3:
      StepWrapped(camera->yaw, command == 2 ? angle : down(angle));
      camera->mode = kMoved;
      break;
    case 4:
    case 5:
      StepClamped(camera->distance, command == 4 ? down(distance) : distance, kNearest, kFarthest);
      camera->mode = kMoved;
      break;
    case 6:
    case 7:
      StepClamped(camera->field_of_view, command == 6 ? ImageFloat(kTenth) : down(ImageFloat(kTenth)), kNarrowest,
                  kWidest);
      break;
    case 8:
    case 9:
      StepWrapped(camera->unknown_240, command == 8 ? angle : down(angle));
      break;
    case 10:
    case 11:
      StepWrapped(camera->unknown_244, command == 10 ? angle : down(angle));
      break;
    case 12:
    case 13:
      StepWrapped(camera->roll, command == 12 ? angle : down(angle));
      break;
    case 14:
    case 15:
      Step(camera->position.y, command == 14 ? position : down(position));
      break;
    case 16:
    case 17:
      Step(camera->position.x, command == 16 ? position : down(position));
      break;
    case 18:
    case 19:
      Step(camera->position.z, command == 18 ? position : down(position));
      break;
    case 20:
      if (camera->mode == kMoved) {
        camera->mode = kResetting;
      }
      ResetGarageCamera(g, camera);
      camera->mode = 0;
      break;
    default:
      break;
  }
  QuaternionFromAngles(g, &camera->orientation, camera->yaw, camera->pitch, ImageFloat(kZero));
  Vector* rows = At<Vector>(frame.Local(80));
  rows[0] = Vector{1.0f, 0.0f, 0.0f, 0.0f};
  rows[1] = Vector{0.0f, 1.0f, 0.0f, 0.0f};
  rows[2] = Vector{0.0f, 0.0f, 1.0f, 0.0f};
  rows[3] = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  g.Call(sub_8258CB90, camera->rotation, rows, uint32_t(sizeof(camera->rotation)));  // memcpy
  g.ctx.f1.f64 = double(float(camera->pitch));
  g.Call(sub_820A6818, rows);  // Matrix::RotateX
  g.Call(sub_8209BE70, camera->rotation, camera->rotation, rows);  // Matrix::Multiply
}

// GarageCamera::Init: reset, the preset table set, the presets' file read.
void InitGarageCamera(Guest& g, game::GarageCamera* camera) {
  guest::StackFrame frame(g.ctx, 96);  // The original's: Reset's identity rows sit below it.
  ResetGarageCamera(g, camera);
  camera->preset_count = 0;
  camera->preset_table = kGarageCameraPresets;
  camera->shown = 0;
  LoadCameraPresets(g, camera);
}

}  // namespace

// The vector sine and cosine (XMVectorSinCos): the angles in v1, the sines
// stored at r3 and the cosines at r4.
extern "C" REX_FUNC(sub_821769E8) {
  SBX_TYPE67_FALLBACK(sub_821769E8)
  VectorFloats(g);
  Vec sine, cosine;
  SinCos(simde_mm_load_ps(ctx.v1.f32), sine, cosine);
  Store(*At<Vector>(ctx.r3.u32 & ~0xFu), sine);
  Store(*At<Vector>(ctx.r4.u32 & ~0xFu), cosine);
}

// The quaternion from three angles: yaw in f1, pitch in f2, roll in f3.
extern "C" REX_FUNC(sub_8217A170) {
  SBX_TYPE67_FALLBACK(sub_8217A170)
  ScalarFloats(g);
  const float yaw = float(ctx.f1.f64);
  const float pitch = float(ctx.f2.f64);
  const float roll = float(ctx.f3.f64);
  QuaternionFromAngles(g, At<Vector>(ctx.r3.u32 & ~0xFu), yaw, pitch, roll);
}

// GarageLights::Init
extern "C" REX_FUNC(sub_8217B2B0) {
  SBX_TYPE67_FALLBACK(sub_8217B2B0)
  InitGarageLights(g, At<game::GarageLights>(ctx.r3.u32));
}

// GarageStage::ResetPose
extern "C" REX_FUNC(sub_82178328) {
  SBX_TYPE67_FALLBACK(sub_82178328)
  ResetGaragePose(At<GaragePose>(ctx.r3.u32));
}

// CameraPreset::CameraPreset
extern "C" REX_FUNC(sub_82179E58) {
  SBX_TYPE67_FALLBACK(sub_82179E58)
  ConstructCameraPreset(At<CameraPreset>(ctx.r3.u32));
}

// GarageCamera::Reset
extern "C" REX_FUNC(sub_8217B770) {
  SBX_TYPE67_FALLBACK(sub_8217B770)
  ResetGarageCamera(g, At<game::GarageCamera>(ctx.r3.u32));
}

// GarageCamera::Command
extern "C" REX_FUNC(sub_8217E240) {
  SBX_TYPE67_FALLBACK(sub_8217E240)
  CommandGarageCamera(g, At<game::GarageCamera>(ctx.r3.u32), ctx.r4.u32);
}

// GarageCamera::Init
extern "C" REX_FUNC(sub_8217E808) {
  SBX_TYPE67_FALLBACK(sub_8217E808)
  InitGarageCamera(g, At<game::GarageCamera>(ctx.r3.u32));
}

// Dialog::OpenMovies
extern "C" REX_FUNC(sub_82184340) {
  SBX_TYPE67_FALLBACK(sub_82184340)
  for (uint32_t i = 0; i < 4; i++) {
    g.Call(sub_8211E9C8, kDialogMovieSlots + i, kDialogMovies + i);  // UiMovies::Open
  }
}

// ControllerOptions::OnLeft
extern "C" REX_FUNC(sub_821B9708) {
  SBX_TYPE67_FALLBACK(sub_821B9708)
  u32_be* buffers = At<u32_be>(kControllerOptionBuffers);
  FreeBuffer(g, buffers[1]);
  FreeBuffer(g, buffers[0]);
  buffers[1] = 0;
  buffers[0] = 0;
}

// ControllerOptions::Open and ScreenMachine::Wait
extern "C" REX_FUNC(sub_821BABA8) {
  SBX_TYPE67_FALLBACK(sub_821BABA8)
  At<StateTable>(ctx.r3.u32)->state = kControllerOptionsOpenState;
}

extern "C" REX_FUNC(sub_82274630) {
  SBX_TYPE67_FALLBACK(sub_82274630)
  At<StateTable>(ctx.r3.u32)->state = kScreenWaitState;
}

// Type6Dialog::Shown and Type7Dialog::Shown
extern "C" REX_FUNC(sub_8222FA58) {
  SBX_TYPE67_FALLBACK(sub_8222FA58)
  At<game::Type6Dialog>(ctx.r3.u32)->status = game::DialogStatus::kOpened;
}

extern "C" REX_FUNC(sub_8223F558) {
  SBX_TYPE67_FALLBACK(sub_8223F558)
  At<game::Type7Dialog>(ctx.r3.u32)->status = game::DialogStatus::kOpened;
}

// Type6Screen0::OnLeft and Type7Screen0::OnLeft
extern "C" REX_FUNC(sub_82231C80) {
  SBX_TYPE67_FALLBACK(sub_82231C80)
  FreeFirstScreenBuffers(g, &At<game::Type6Screen0>(ctx.r3.u32)->screen);
}

extern "C" REX_FUNC(sub_82241948) {
  SBX_TYPE67_FALLBACK(sub_82241948)
  FreeFirstScreenBuffers(g, &At<game::Type7Screen0>(ctx.r3.u32)->screen);
}

// PanelScreen::InitWords: the car list shows four car rows and nine colors.
extern "C" REX_FUNC(sub_8223DDA8) {
  SBX_TYPE67_FALLBACK(sub_8223DDA8)
  game::PanelScreen* screen = At<game::PanelScreen>(ctx.r3.u32);
  screen->cars.base.rows_shown = 4;
  screen->cars.base.colors_shown = 9;
}

// ---- The screens' state machine Inits: each transition's functor built and
// copied on the original's frame (game_modes.h).

namespace {

using game::FunctorSlots;
using game::Transition;

constexpr uint32_t kDoNothing = Transition::kDoNothing;

// The dialogs' handlers.
constexpr uint32_t kOpenDialogMovies = 0x82184340;  // Dialog::OpenMovies
constexpr uint32_t kDialogDrawWaiting = 0x8222FCC8;
constexpr uint32_t kType6DialogLeave = 0x82238B00;  // Dialog::Leave
constexpr uint32_t kType7DialogLeave = 0x8223F920;

// The type 6 dialog (messages: 7 open the confirm or reopen, 8 the notice,
// 32 cancel, 3 the wait's end, 4 close).
constexpr Transition kType6DialogTransitions[] = {
    {0, 1, 0x8222FAA8, 0},  // OnEnter
    {1, 1, kOpenDialogMovies, 2},
    {2, 1, 0x822305A0, 0},  // WaitForMovies
    {4, 1, 0x8222FA58, 5},  // Shown
    {5, 1, 0x822303D0, 0},  // Draw
    {5, 0, 0x82230428, 0},  // Update
    {5, 7, 0x8222FA68, 0},  // QueueReopen
    {5, 32, 0x8222FD98, 0},  // Cancel
    {8, 3, 0x8222FB50, 0},  // Wait
    {9, 7, 0x8222FBE8, 0},  // OpenConfirm
    {9, 8, 0x8222FB68, 0},  // OpenNotice
    {9, 1, kDialogDrawWaiting, 0},
    {5, 4, kType6DialogLeave, 0},
    {9, 4, kType6DialogLeave, 0},
    {7, 4, kDoNothing, 6},
};
constexpr FunctorSlots kType6DialogSlots[] = {
    {548, 580}, {452, 932}, {196, 676}, {388, 868}, {260, 740}, {516, 996}, {324, 804}, {132, 612},
    {164, 644}, {228, 708}, {292, 772}, {356, 836}, {420, 900}, {484, 964}, {100, 1028}};

// The type 7 dialog: its messages one lower, and close in state 10 too.
constexpr Transition kType7DialogTransitions[] = {
    {0, 1, 0x8223F5A0, 0},  // OnEnter
    {1, 1, kOpenDialogMovies, 2},
    {2, 1, 0x8223FEF8, 0},  // WaitForMovies
    {4, 1, 0x8223F558, 5},  // Shown
    {5, 1, 0x8223FD30, 0},  // Draw
    {5, 0, 0x8223FD88, 0},  // Update
    {5, 6, 0x8223F568, 0},  // QueueReopen
    {5, 26, 0x8223F7B0, 0},  // Cancel
    {8, 2, 0x8223F648, 0},  // Wait
    {9, 6, 0x8223F6D8, 0},  // OpenConfirm
    {9, 7, 0x8223F660, 0},  // OpenNotice
    {9, 1, kDialogDrawWaiting, 0},
    {5, 3, kType7DialogLeave, 0},
    {9, 3, kType7DialogLeave, 0},
    {10, 3, kType7DialogLeave, 0},
    {7, 3, kDoNothing, 6},
};
constexpr FunctorSlots kType7DialogSlots[] = {
    {580, 612}, {164, 676}, {484, 996}, {228, 740}, {420, 932}, {292, 804}, {548, 1060}, {356, 868},
    {132, 644}, {196, 708}, {260, 772}, {324, 836}, {388, 900}, {452, 964}, {516, 1028}, {100, 1092}};

// The options screens' handlers (shared with the front end's).
constexpr uint32_t kOptionsOnEnter = 0x821B9ED8;
constexpr uint32_t kOptionsOpenMovie = 0x821B8430;
constexpr uint32_t kOptionsWaitForMovie = 0x821BA0D0;
constexpr uint32_t kOptionsStart = 0x821BF6A8;
constexpr uint32_t kOptionsDraw = 0x821C6630;
constexpr uint32_t kOptionsUpdate = 0x821C6728;
constexpr uint32_t kOptionsOnDialogCancel = 0x821B8440;
constexpr uint32_t kOptionsClose = 0x821BB280;
constexpr uint32_t kOptionsOnClosed = 0x821BB390;
constexpr uint32_t kOptionsReenter = 0x821BA140;  // ScreenMachine::Reenter
constexpr uint32_t kOptionsLeave = 0x821BB460;
constexpr uint32_t kOptionsOnLeft = 0x821B8318;

// Messages (type 6, type 7): the dialog's cancel (32, 26), close to the
// controller pages (25, 22), reenter (26, 23), close (4, 3).
#define SBX_TYPE67_OPTIONS(cancel, to_controller, reenter, close)       \
  {0, 1, kOptionsOnEnter, 0}, {1, 1, kOptionsOpenMovie, 2},             \
      {2, 1, kOptionsWaitForMovie, 0}, {4, 1, kOptionsStart, 5},        \
      {5, 1, kOptionsDraw, 0}, {5, 0, kOptionsUpdate, 0},               \
      {5, cancel, kOptionsOnDialogCancel, 0},                           \
      {5, to_controller, kOptionsClose, 8}, {8, 1, kOptionsOnClosed, 0}, \
      {9, reenter, kOptionsReenter, 0}, {5, close, kOptionsLeave, 0},   \
      {9, close, kOptionsLeave, 0}, {7, close, kOptionsOnLeft, 6}

constexpr Transition kType6OptionsTransitions[] = {SBX_TYPE67_OPTIONS(32, 25, 26, 4)};
constexpr Transition kType7OptionsTransitions[] = {SBX_TYPE67_OPTIONS(26, 22, 23, 3)};
constexpr FunctorSlots kOptionsSlots[] = {
    {484, 516}, {324, 740}, {196, 612}, {452, 868}, {260, 676}, {388, 804}, {132, 548},
    {164, 580}, {228, 644}, {292, 708}, {356, 772}, {420, 836}, {100, 900}};

// The controller pages' handlers.
constexpr uint32_t kControllerOnEnter = 0x821B9630;
constexpr uint32_t kControllerShow = 0x821B9770;
constexpr uint32_t kControllerDraw = 0x821C6468;
constexpr uint32_t kControllerUpdate = 0x821C64D8;
constexpr uint32_t kScreenWait = 0x82274630;      // ScreenMachine::Wait
constexpr uint32_t kControllerOpen = 0x821BABA8;  // ControllerOptions::Open
constexpr uint32_t kControllerLeave = 0x821BE080;
constexpr uint32_t kControllerOnLeft = 0x821B9708;

// Messages (type 6, type 7): close (28, 25, to the wait), open (27, 24),
// leave (4, 3).
#define SBX_TYPE67_CONTROLLER(to_wait, open, close)                                    \
  {0, 1, kControllerOnEnter, 9}, {4, 1, kControllerShow, 5}, {5, 1, kControllerDraw, 0}, \
      {5, 0, kControllerUpdate, 0}, {5, to_wait, kDoNothing, 8}, {8, 1, kScreenWait, 0},  \
      {9, open, kControllerOpen, 0}, {5, close, kControllerLeave, 0},                    \
      {9, close, kControllerLeave, 0}, {7, close, kControllerOnLeft, 6}

constexpr Transition kType6ControllerTransitions[] = {SBX_TYPE67_CONTROLLER(28, 27, 4)};
constexpr Transition kType7ControllerTransitions[] = {SBX_TYPE67_CONTROLLER(25, 24, 3)};
constexpr FunctorSlots kControllerSlots[] = {{388, 420}, {164, 484}, {292, 612}, {228, 548}, {356, 676},
                                             {132, 452}, {196, 516}, {260, 580}, {324, 644}, {100, 708}};

// The type 6 save screen (shared handlers with the front end's; its open
// message 29).
constexpr Transition kType6SaveTransitions[] = {
    {0, 1, 0x821A0B28, 0},  // SaveScreen::OnEnter
    {1, 1, 0x821A0230, 2},  // OpenMovie
    {2, 1, 0x821A0C10, 0},  // WaitMovie
    {4, 1, 0x821A4B50, 5},  // Show
    {5, 1, 0x821A5038, 0},  // Draw
    {5, 0, 0x821A49E8, 0},  // Update
    {5, 32, 0x821A0240, 0},  // Cancel
    {8, 3, kDoNothing, 0},
    {9, 29, 0x821A0C80, 0},  // Opens kind 0.
    {5, 4, 0x821A3270, 0},  // Leave
    {9, 4, 0x821A3270, 0},
    {7, 4, 0x821A01C0, 6},  // OnLeft
};
constexpr FunctorSlots kType6SaveSlots[] = {{452, 484}, {164, 548}, {420, 804}, {228, 612},
                                            {356, 740}, {292, 676}, {132, 516}, {196, 580},
                                            {260, 644}, {324, 708}, {388, 772}, {100, 836}};

template <size_t N>
void InitMachine(Guest& g, uint32_t self, const Transition (&transitions)[N], const FunctorSlots (&slots)[N],
                 uint32_t frame_bytes) {
  game::AddTransitionsOnFrame(g, At<StateTable>(self), self, transitions, slots, N, frame_bytes);
}

}  // namespace

// Type6Dialog::Init and Type7Dialog::Init
extern "C" REX_FUNC(sub_82230638) {
  SBX_TYPE67_FALLBACK(sub_82230638)
  InitMachine(g, ctx.r3.u32, kType6DialogTransitions, kType6DialogSlots, 1104);
}

extern "C" REX_FUNC(sub_8223FF90) {
  SBX_TYPE67_FALLBACK(sub_8223FF90)
  InitMachine(g, ctx.r3.u32, kType7DialogTransitions, kType7DialogSlots, 1168);
}

// Type7Options::Init and Type6Options::Init
extern "C" REX_FUNC(sub_821C95D0) {
  SBX_TYPE67_FALLBACK(sub_821C95D0)
  InitMachine(g, ctx.r3.u32, kType7OptionsTransitions, kOptionsSlots, 976);
}

extern "C" REX_FUNC(sub_821C9C28) {
  SBX_TYPE67_FALLBACK(sub_821C9C28)
  InitMachine(g, ctx.r3.u32, kType6OptionsTransitions, kOptionsSlots, 976);
}

// Type7ControllerOptions::Init and Type6ControllerOptions::Init
extern "C" REX_FUNC(sub_821C7970) {
  SBX_TYPE67_FALLBACK(sub_821C7970)
  InitMachine(g, ctx.r3.u32, kType7ControllerTransitions, kControllerSlots, 800);
}

extern "C" REX_FUNC(sub_821C7E58) {
  SBX_TYPE67_FALLBACK(sub_821C7E58)
  InitMachine(g, ctx.r3.u32, kType6ControllerTransitions, kControllerSlots, 800);
}

// Type6SaveScreen::Init
extern "C" REX_FUNC(sub_821A6758) {
  SBX_TYPE67_FALLBACK(sub_821A6758)
  InitMachine(g, ctx.r3.u32, kType6SaveTransitions, kType6SaveSlots, 912);
}

// ---- Dialog and screen handlers

namespace {

using game::DialogStatus;
using game::Type6Dialog;
using game::Type7Dialog;

constexpr uint32_t kDialogHiddenState = 9;
constexpr uint32_t kScreenLoadState = 1;
constexpr uint32_t kScreenStartState = 4;

// IsTakingInput: just opened counts as asked; true while taking input.
uint32_t TakingInput(u32_be& status) {
  if (status == DialogStatus::kOpened) {
    status = DialogStatus::kAsked;
  }
  return status == DialogStatus::kTaking ? 1 : 0;
}

}  // namespace

// Type6Dialog::QueueReopen and Type7Dialog::QueueReopen
extern "C" REX_FUNC(sub_8222FA68) {
  SBX_TYPE67_FALLBACK(sub_8222FA68)
  Type6Dialog* dialog = At<Type6Dialog>(ctx.r3.u32);
  dialog->base.reopen = 1;
  dialog->status = DialogStatus::kReopen;
}

extern "C" REX_FUNC(sub_8223F568) {
  SBX_TYPE67_FALLBACK(sub_8223F568)
  At<Type7Dialog>(ctx.r3.u32)->base.reopen = 1;
}

// Type6Dialog::IsTakingInput and Type7Dialog::IsTakingInput
extern "C" REX_FUNC(sub_8222FA80) {
  SBX_TYPE67_FALLBACK(sub_8222FA80)
  ctx.r3.u64 = TakingInput(At<Type6Dialog>(ctx.r3.u32)->status);
}

extern "C" REX_FUNC(sub_8223F578) {
  SBX_TYPE67_FALLBACK(sub_8223F578)
  ctx.r3.u64 = TakingInput(At<Type7Dialog>(ctx.r3.u32)->status);
}

// Type6Dialog::Wait and Type7Dialog::Wait: hidden until the next open.
extern "C" REX_FUNC(sub_8222FB50) {
  SBX_TYPE67_FALLBACK(sub_8222FB50)
  Type6Dialog* dialog = At<Type6Dialog>(ctx.r3.u32);
  dialog->base.machine.state = kDialogHiddenState;
  dialog->status = DialogStatus::kHidden;
}

extern "C" REX_FUNC(sub_8223F648) {
  SBX_TYPE67_FALLBACK(sub_8223F648)
  Type7Dialog* dialog = At<Type7Dialog>(ctx.r3.u32);
  dialog->base.machine.state = kDialogHiddenState;
  dialog->status = DialogStatus::kHidden;
}

// Screen::Wait and Screen::Reenter (screens with a vtable before their
// machine): reentering starts again, or reloads when the movie isn't loaded.
extern "C" REX_FUNC(sub_8224E2D0) {
  SBX_TYPE67_FALLBACK(sub_8224E2D0)
  At<game::MachineScreen>(ctx.r3.u32)->machine.state = kScreenWaitState;
}

extern "C" REX_FUNC(sub_82239AD0) {
  SBX_TYPE67_FALLBACK(sub_82239AD0)
  game::MachineScreen* screen = At<game::MachineScreen>(ctx.r3.u32);
  screen->machine.state = screen->movie_loaded != 0 ? kScreenStartState : kScreenLoadState;
}

// ---- The dialogs: the confirm (movie 16, yes or no) and the notice (19).

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kConfirmMovie = 16;
constexpr uint32_t kNoticeMovie = 19;
constexpr uint32_t kFirstDialogMovie = 16;
constexpr uint32_t kLastDialogMovie = 19;

constexpr uint32_t kNoQueuedState = 21;
constexpr uint32_t kDialogLoadState = 1;
constexpr uint32_t kDialogShowState = 4;
constexpr uint32_t kDialogClosedState = 7;
constexpr uint32_t kDialogWaitState = 9;  // Hidden, waiting for an open.

// Its pages and steps.
constexpr int32_t kDialogConfirmPage = 0;
constexpr int32_t kDialogNoticePage = 1;
constexpr int32_t kOpenConfirmStep = 0;
constexpr int32_t kCloseConfirmStep = 1;
constexpr int32_t kOpenNoticeStep = 2;
constexpr int32_t kCloseNoticeStep = 3;
constexpr int32_t kMoveCursorStep = 4;

// The movies' named animations: the confirm's opening and closing, its rows'
// loops (yes 1, no 2), the notice's opening and closing.
constexpr int32_t kConfirmOpen = 5;
constexpr int32_t kConfirmClose = 6;
constexpr int32_t kNoticeOpen = 2;
constexpr int32_t kNoticeClose = 3;

constexpr uint32_t kDialogSoundAccept = 0;
constexpr uint32_t kDialogSoundCancel = 2;
constexpr uint32_t kDialogSoundMove = 4;
constexpr uint32_t kDialogSoundOpen = 5;

// The messages a dialog posts (type 7's are one lower).
struct DialogMessages {
  uint32_t yes;
  uint32_t no;
  uint32_t back;
  uint32_t notice_done;
  uint32_t closed;
  uint32_t left;
};
constexpr DialogMessages kType6DialogMessages{9, 10, 12, 11, 13, 4};
constexpr DialogMessages kType7DialogMessages{8, 9, 11, 10, 12, 3};

// The pages' and steps' tables the dialogs build on their frames.
constexpr uint32_t kType6DialogPages[] = {0x8222FF08, 0x822300C8};
constexpr uint32_t kType7DialogPages[] = {0x8223F9C0, 0x8223FB88};
constexpr uint32_t kDialogSteps[] = {0x822301C0, 0x82238EF8, 0x82230288, 0x8223FC88, 0x82230320};

UiMovie* DialogMovie(uint32_t id) { return FindMovie(id); }

uint32_t RunDialogMovie(Guest& g, UiMovie* movie) {
  return g.Call(sub_8211E378, movie, 0u);  // UiMovie::Run
}

// A confirm row's looping animation, from a two-word table on the caller's
// frame (a row past it reads the frame).
int32_t RowAnimation(const guest::StackFrame& frame, int32_t row) {
  u32_be* table = At<u32_be>(frame.Local(80));
  table[0] = 1;
  table[1] = 2;
  return int32_t(*At<u32_be>(frame.Local(80) + uint32_t(row) * 4));
}

}  // namespace

// The dialog shown on `page`: its pages reset there and, with the movies
// loaded, its opening step started (the show state), else loaded first.
void DialogOpenPage(Dialog* dialog, int32_t page, int32_t step) {
  ScreenPages& pages = dialog->pages;
  pages.next = page;
  pages.page = page;
  pages.unknown_8 = page;
  pages.unknown_20 = -1;
  pages.pending = kNoPage;
  pages.unknown_24 = 0;
  dialog->which = uint32_t(page);
  if (dialog->movies_loaded != 0) {
    StartTransition(&pages, step, kNoPage, page);
    dialog->machine.state = kDialogShowState;
  } else {
    dialog->machine.state = kDialogLoadState;
  }
}

// The confirm opened: its movie's pose reset and the cursor on the movie's
// selected button.
void DialogOpenConfirm(Guest& g, Dialog* dialog) {
  dialog->movie = kConfirmMovie;
  UiMovie* movie = DialogMovie(kConfirmMovie);
  ResetPose(g, movie);
  dialog->cursor.previous_row = dialog->cursor.row;
  dialog->cursor.row = int32_t(movie->cursor);
  DialogOpenPage(dialog, kDialogConfirmPage, kOpenConfirmStep);
}

void DialogOpenNotice(Dialog* dialog) {
  dialog->movie = kNoticeMovie;
  DialogOpenPage(dialog, kDialogNoticePage, kOpenNoticeStep);
}

// OnEnter: everything reset (the cursor two rows, wrapping); true when the
// movies load at once.
bool DialogEnter(Dialog* dialog) {
  dialog->movies_loaded = 0;
  ScreenPages& pages = dialog->pages;
  pages.next = 0;
  pages.page = 0;
  pages.unknown_8 = 0;
  pages.unknown_20 = -1;
  pages.pending = kNoPage;
  pages.unknown_24 = 0;
  dialog->which = 0;
  MenuCursor& cursor = dialog->cursor;
  cursor.first_row = 0;
  cursor.last_row = 1;
  cursor.wraps = 1;
  cursor.row = 0;
  cursor.previous_row = 0;
  cursor.moved = 0;
  cursor.wrapped = 0;
  cursor.unknown_48 = 0;
  cursor.unknown_52 = 0;
  cursor.side = 0;
  cursor.player = 0;
  cursor.up_down_locked = 0;
  cursor.left_right_step_rows = 0;
  cursor.shoulders_step_rows = 0;
  dialog->movies_ready = 0;
  dialog->queued_state = kNoQueuedState;
  dialog->movie = 0;
  dialog->reopen = 0;
  const bool load = dialog->opens_at_start != 0;
  dialog->machine.state = load ? kDialogLoadState : kDialogWaitState;
  return load;
}

// WaitForMovies: the four movies' loads checked; once loaded, the next call
// hides the dialog (true).
bool DialogWaitForMovies(Dialog* dialog) {
  if (dialog->movies_loaded == 0) {
    for (uint32_t id = kFirstDialogMovie; id <= kLastDialogMovie; id++) {
      if (!MovieLoaded(id)) {
        return false;
      }
    }
    dialog->movies_loaded = 1;
    return false;
  }
  dialog->movies_ready = 1;
  dialog->machine.state = kDialogWaitState;
  return true;
}

// Dialog::DrawWaiting: a queued reopen opens the confirm.
void DialogDrawWaiting(Guest& g, Dialog* dialog) {
  if (dialog->reopen == 0) {
    return;
  }
  dialog->reopen = 0;
  DialogOpenConfirm(g, dialog);
}

// Draw: the page from the table on its frame (r4 passed on).
void DialogDraw(Guest& g, Dialog* dialog, uint32_t r4, const uint32_t (&table)[2]) {
  guest::StackFrame frame(g.ctx, 96);
  u32_be* pages = At<u32_be>(frame.Local(80));
  pages[0] = table[0];
  pages[1] = table[1];
  const int32_t page = dialog->pages.page;
  if (page != kNoPage) {
    g.CallAddress(*At<u32_be>(frame.Local(80) + uint32_t(page) * 4), AddressOf(dialog), r4);
  }
}

// Update: the step from the table on its frame (or the movie run); a step
// done ends its transition.
void DialogUpdate(Guest& g, Dialog* dialog) {
  guest::StackFrame frame(g.ctx, 160);
  u32_be* steps = At<u32_be>(frame.Local(96));
  for (size_t i = 0; i < 5; i++) {
    steps[i] = kDialogSteps[i];
  }
  UiMovie* movie = DialogMovie(dialog->movie);
  const int32_t step = dialog->pages.pending;
  if (step == kNoPage) {
    RunDialogMovie(g, movie);
  } else {
    uint32_t done = 1;
    if (step >= 0) {
      done = g.CallAddress(*At<u32_be>(frame.Local(96) + uint32_t(step) * 4), AddressOf(dialog));
    }
    if (done != 0) {
      FinishTransition(&dialog->pages);
    }
  }
}

// The queued state entered after Update's step (true when one was).
bool DialogEnterQueued(Dialog* dialog, MessageDispatcher* messages, const DialogMessages& ids) {
  const uint32_t state = dialog->queued_state;
  if (state == kNoQueuedState) {
    return false;
  }
  if (state == kDialogWaitState) {
    QueueMessage(messages, ids.closed);
  }
  dialog->machine.state = dialog->queued_state;
  dialog->queued_state = kNoQueuedState;
  return true;
}

// The confirm's page: yes or no posted, back posted, or the cursor moved.
// The first call after IsTakingInput only marks it taking input. Answers
// whether a message was posted.
bool DialogConfirmPage(Guest& g, Dialog* dialog, MessageDispatcher* messages, const DialogMessages& ids,
                       u32_be& status) {
  dialog->which = 0;
  if (status == DialogStatus::kAsked) {
    status = DialogStatus::kTaking;
    return false;
  }
  status = DialogStatus::kTaking;
  MenuCursor* cursor = &dialog->cursor;
  MenuCursorUpdate(g, cursor);
  if (MenuCursorPressed(g, cursor, kMenuAccept)) {
    PlayMenuSound(g, kDialogSoundAccept);
    StartTransition(&dialog->pages, kCloseConfirmStep, kNoPage, kDialogConfirmPage);
    QueueMessage(messages, cursor->row == 0 ? ids.yes : ids.no);
    return true;
  }
  if (MenuCursorPressed(g, cursor, kMenuCancel)) {
    PlayMenuSound(g, kDialogSoundCancel);
    StartTransition(&dialog->pages, kCloseConfirmStep, kNoPage, kDialogConfirmPage);
    QueueMessage(messages, ids.back);
    return true;
  }
  if (cursor->moved != 0) {
    PlayMenuSound(g, kDialogSoundMove);
    StartTransition(&dialog->pages, kMoveCursorStep, kNoPage, kDialogConfirmPage);
  }
  return false;
}

// The notice's page: accept or back closes it.
bool DialogNoticePage(Guest& g, Dialog* dialog, MessageDispatcher* messages, const DialogMessages& ids,
                      u32_be& status) {
  dialog->which = 1;
  const uint32_t before = status;
  status = DialogStatus::kTaking;
  if (before == DialogStatus::kAsked) {
    return false;
  }
  MenuCursor* cursor = &dialog->cursor;
  MenuCursorUpdate(g, cursor);
  if (!MenuCursorPressed(g, cursor, kMenuAccept) && !MenuCursorPressed(g, cursor, kMenuCancel)) {
    return false;
  }
  PlayMenuSound(g, MenuCursorPressed(g, cursor, kMenuAccept) ? kDialogSoundAccept : kDialogSoundCancel);
  StartTransition(&dialog->pages, kCloseNoticeStep, kNoPage, kDialogNoticePage);
  QueueMessage(messages, ids.notice_done);
  return true;
}

// Cancel: the confirm closed with its back message, the notice with its own.
void DialogCancel(Dialog* dialog, MessageDispatcher* messages, const DialogMessages& ids) {
  const bool on_confirm = dialog->pages.page == kDialogConfirmPage;
  if (on_confirm) {
    StartTransition(&dialog->pages, kCloseConfirmStep, kNoPage, kDialogConfirmPage);
  }
  if (on_confirm || dialog->which == 0) {
    QueueMessage(messages, ids.back);
  }
  if (dialog->pages.page == kDialogNoticePage) {
    StartTransition(&dialog->pages, kCloseNoticeStep, kNoPage, kDialogNoticePage);
    QueueMessage(messages, ids.notice_done);
  } else if (dialog->which == 1) {
    QueueMessage(messages, ids.notice_done);
  }
}

// Leave: closed, the four movies deleted, the left message posted.
void DialogLeave(Guest& g, Dialog* dialog, MessageDispatcher* messages, const DialogMessages& ids) {
  dialog->machine.state = kDialogClosedState;
  for (uint32_t id = kFirstDialogMovie; id <= kLastDialogMovie; id++) {
    DeleteMovie(g, id);
  }
  QueueMessage(messages, ids.left);
}

// The steps: the confirm's opening (then its row's loop) and closing, the
// notice's, and the cursor's move.
uint32_t DialogOpenConfirmStep(Guest& g, Dialog* dialog) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = DialogMovie(kConfirmMovie);
  if (dialog->pages.unknown_24 == 0) {
    PlayMenuSound(g, kDialogSoundOpen);
    PlayNamed(g, movie, kConfirmOpen);
    dialog->pages.unknown_24 = 1;
  }
  const bool done = RunDialogMovie(g, movie) == 0;
  if (done) {
    PlayNamed(g, movie, RowAnimation(frame, dialog->cursor.row), 1);
    LoopLastStarted(g, movie);
  }
  return done ? 1 : 0;
}

uint32_t DialogCloseConfirmStep(Guest& g, Dialog* dialog) {
  UiMovie* movie = DialogMovie(kConfirmMovie);
  if (dialog->pages.unknown_24 == 0) {
    PlayMenuSound(g, kDialogSoundOpen);
    PlayNamed(g, movie, kConfirmClose);
    dialog->pages.unknown_24 = 1;
  }
  const bool done = RunDialogMovie(g, movie) == 0;
  if (done) {
    UiMovieFinishAll(g, movie);
    dialog->queued_state = kDialogWaitState;
  }
  return done ? 1 : 0;
}

uint32_t DialogOpenNoticeStep(Guest& g, Dialog* dialog) {
  UiMovie* movie = DialogMovie(kNoticeMovie);
  if (dialog->pages.unknown_24 == 0) {
    PlayMenuSound(g, kDialogSoundOpen);
    PlayNamed(g, movie, kNoticeOpen);
    dialog->pages.unknown_24 = 1;
  }
  return RunDialogMovie(g, movie) == 0 ? 1 : 0;
}

uint32_t DialogCloseNoticeStep(Guest& g, Dialog* dialog) {
  UiMovie* movie = DialogMovie(kNoticeMovie);
  if (dialog->pages.unknown_24 == 0) {
    PlayMenuSound(g, kDialogSoundOpen);
    PlayNamed(g, movie, kNoticeClose);
    dialog->pages.unknown_24 = 1;
  }
  const bool done = RunDialogMovie(g, movie) == 0;
  if (done) {
    dialog->queued_state = kDialogWaitState;
  }
  return done ? 1 : 0;
}

uint32_t DialogMoveCursorStep(Guest& g, Dialog* dialog) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = DialogMovie(kConfirmMovie);
  if (dialog->pages.unknown_24 == 0) {
    UiMovieFinishNamed(g, movie, RowAnimation(frame, dialog->cursor.previous_row));
    PlayNamed(g, movie, RowAnimation(frame, dialog->cursor.row), 1);
    LoopLastStarted(g, movie);
    dialog->pages.unknown_24 = 1;
  }
  RunDialogMovie(g, movie);
  return 1;
}

}  // namespace game

using game::Dialog;
using game::MessageDispatcher;

// Type6Dialog::OnEnter and Type7Dialog::OnEnter
extern "C" REX_FUNC(sub_8222FAA8) {
  SBX_TYPE67_FALLBACK(sub_8222FAA8)
  Type6Dialog* dialog = At<Type6Dialog>(ctx.r3.u32);
  dialog->status = game::DialogEnter(&dialog->base) ? uint32_t(-1) : DialogStatus::kHidden;
}

extern "C" REX_FUNC(sub_8223F5A0) {
  SBX_TYPE67_FALLBACK(sub_8223F5A0)
  Type7Dialog* dialog = At<Type7Dialog>(ctx.r3.u32);
  dialog->status = game::DialogEnter(&dialog->base) ? uint32_t(-1) : DialogStatus::kHidden;
}

// Type6Dialog::OpenNotice and OpenConfirm (an open queued while closing
// marked); Type7Dialog's.
extern "C" REX_FUNC(sub_8222FB68) {
  SBX_TYPE67_FALLBACK(sub_8222FB68)
  Type6Dialog* dialog = At<Type6Dialog>(ctx.r3.u32);
  game::DialogOpenNotice(&dialog->base);
  dialog->status = DialogStatus::kReopen;
}

extern "C" REX_FUNC(sub_8222FBE8) {
  SBX_TYPE67_FALLBACK(sub_8222FBE8)
  Type6Dialog* dialog = At<Type6Dialog>(ctx.r3.u32);
  game::DialogOpenConfirm(g, &dialog->base);
  dialog->status = DialogStatus::kReopen;
}

extern "C" REX_FUNC(sub_8223F660) {
  SBX_TYPE67_FALLBACK(sub_8223F660)
  game::DialogOpenNotice(&At<Type7Dialog>(ctx.r3.u32)->base);
}

extern "C" REX_FUNC(sub_8223F6D8) {
  SBX_TYPE67_FALLBACK(sub_8223F6D8)
  game::DialogOpenConfirm(g, &At<Type7Dialog>(ctx.r3.u32)->base);
}

// Dialog::DrawWaiting
extern "C" REX_FUNC(sub_8222FCC8) {
  SBX_TYPE67_FALLBACK(sub_8222FCC8)
  game::DialogDrawWaiting(g, At<Dialog>(ctx.r3.u32));
}

// Type6Dialog::WaitForMovies and Type7Dialog's.
extern "C" REX_FUNC(sub_822305A0) {
  SBX_TYPE67_FALLBACK(sub_822305A0)
  Type6Dialog* dialog = At<Type6Dialog>(ctx.r3.u32);
  if (game::DialogWaitForMovies(&dialog->base)) {
    dialog->status = DialogStatus::kHidden;
  }
}

extern "C" REX_FUNC(sub_8223FEF8) {
  SBX_TYPE67_FALLBACK(sub_8223FEF8)
  Type7Dialog* dialog = At<Type7Dialog>(ctx.r3.u32);
  if (game::DialogWaitForMovies(&dialog->base)) {
    dialog->status = DialogStatus::kHidden;
  }
}

// Type6Dialog::Draw and Type7Dialog's.
extern "C" REX_FUNC(sub_822303D0) {
  SBX_TYPE67_FALLBACK(sub_822303D0)
  game::DialogDraw(g, At<Dialog>(ctx.r3.u32), ctx.r4.u32, game::kType6DialogPages);
}

extern "C" REX_FUNC(sub_8223FD30) {
  SBX_TYPE67_FALLBACK(sub_8223FD30)
  game::DialogDraw(g, At<Dialog>(ctx.r3.u32), ctx.r4.u32, game::kType7DialogPages);
}

// Type6Dialog::Update (a queued reopen keeps its status) and Type7Dialog's.
extern "C" REX_FUNC(sub_82230428) {
  SBX_TYPE67_FALLBACK(sub_82230428)
  Type6Dialog* dialog = At<Type6Dialog>(ctx.r3.u32);
  MessageDispatcher* messages = At<MessageDispatcher>(ctx.r4.u32);
  game::DialogUpdate(g, &dialog->base);
  if (game::DialogEnterQueued(&dialog->base, messages, game::kType6DialogMessages) &&
      dialog->status != DialogStatus::kReopen) {
    dialog->status = DialogStatus::kHidden;
  }
}

extern "C" REX_FUNC(sub_8223FD88) {
  SBX_TYPE67_FALLBACK(sub_8223FD88)
  Type7Dialog* dialog = At<Type7Dialog>(ctx.r3.u32);
  MessageDispatcher* messages = At<MessageDispatcher>(ctx.r4.u32);
  game::DialogUpdate(g, &dialog->base);
  if (game::DialogEnterQueued(&dialog->base, messages, game::kType7DialogMessages)) {
    dialog->status = DialogStatus::kHidden;
  }
}

// Type6Dialog::Cancel and Type7Dialog's.
extern "C" REX_FUNC(sub_8222FD98) {
  SBX_TYPE67_FALLBACK(sub_8222FD98)
  Type6Dialog* dialog = At<Type6Dialog>(ctx.r3.u32);
  dialog->status = 2;
  game::DialogCancel(&dialog->base, At<MessageDispatcher>(ctx.r4.u32), game::kType6DialogMessages);
}

extern "C" REX_FUNC(sub_8223F7B0) {
  SBX_TYPE67_FALLBACK(sub_8223F7B0)
  Type7Dialog* dialog = At<Type7Dialog>(ctx.r3.u32);
  dialog->status = 2;
  game::DialogCancel(&dialog->base, At<MessageDispatcher>(ctx.r4.u32), game::kType7DialogMessages);
}

// Type6Dialog::ConfirmPage and NoticePage; Type7Dialog's (its status 2 once
// answered).
extern "C" REX_FUNC(sub_8222FF08) {
  SBX_TYPE67_FALLBACK(sub_8222FF08)
  Type6Dialog* dialog = At<Type6Dialog>(ctx.r3.u32);
  game::DialogConfirmPage(g, &dialog->base, At<MessageDispatcher>(ctx.r4.u32), game::kType6DialogMessages,
                          dialog->status);
}

extern "C" REX_FUNC(sub_822300C8) {
  SBX_TYPE67_FALLBACK(sub_822300C8)
  Type6Dialog* dialog = At<Type6Dialog>(ctx.r3.u32);
  game::DialogNoticePage(g, &dialog->base, At<MessageDispatcher>(ctx.r4.u32), game::kType6DialogMessages,
                         dialog->status);
}

extern "C" REX_FUNC(sub_8223F9C0) {
  SBX_TYPE67_FALLBACK(sub_8223F9C0)
  Type7Dialog* dialog = At<Type7Dialog>(ctx.r3.u32);
  if (game::DialogConfirmPage(g, &dialog->base, At<MessageDispatcher>(ctx.r4.u32), game::kType7DialogMessages,
                              dialog->status)) {
    dialog->status = 2;
  }
}

extern "C" REX_FUNC(sub_8223FB88) {
  SBX_TYPE67_FALLBACK(sub_8223FB88)
  Type7Dialog* dialog = At<Type7Dialog>(ctx.r3.u32);
  if (game::DialogNoticePage(g, &dialog->base, At<MessageDispatcher>(ctx.r4.u32), game::kType7DialogMessages,
                             dialog->status)) {
    dialog->status = 2;
  }
}

// Dialog::Leave (type 6) and Type7Dialog::Leave
extern "C" REX_FUNC(sub_82238B00) {
  SBX_TYPE67_FALLBACK(sub_82238B00)
  game::DialogLeave(g, At<Dialog>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32), game::kType6DialogMessages);
}

extern "C" REX_FUNC(sub_8223F920) {
  SBX_TYPE67_FALLBACK(sub_8223F920)
  game::DialogLeave(g, At<Dialog>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32), game::kType7DialogMessages);
}

// Dialog's steps: OpenConfirmStep, CloseConfirmStep, OpenNoticeStep,
// CloseNoticeStep and MoveCursorStep.
extern "C" REX_FUNC(sub_822301C0) {
  SBX_TYPE67_FALLBACK(sub_822301C0)
  ctx.r3.u64 = game::DialogOpenConfirmStep(g, At<Dialog>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82238EF8) {
  SBX_TYPE67_FALLBACK(sub_82238EF8)
  ctx.r3.u64 = game::DialogCloseConfirmStep(g, At<Dialog>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82230288) {
  SBX_TYPE67_FALLBACK(sub_82230288)
  ctx.r3.u64 = game::DialogOpenNoticeStep(g, At<Dialog>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8223FC88) {
  SBX_TYPE67_FALLBACK(sub_8223FC88)
  ctx.r3.u64 = game::DialogCloseNoticeStep(g, At<Dialog>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82230320) {
  SBX_TYPE67_FALLBACK(sub_82230320)
  ctx.r3.u64 = game::DialogMoveCursorStep(g, At<Dialog>(ctx.r3.u32));
}

// ---- The modes' screen blocks' destructors

namespace {

using game::Type6Screens;
using game::Type7Screens;

constexpr uint32_t kType6ScreensVtable = 0x82010730;
constexpr uint32_t kType7ScreensVtable = 0x82010C94;
constexpr uint32_t kPowerGraphScreenBaseVtable = 0x820106E4;  // The power graph screen's base.

// Type6Screens::~Type6Screens: the power graph screen to its base, then the
// panel, node and list screens and the first screen (an empty destructor).
void DestroyType6Screens(Guest& g, Type6Screens* screens) {
  screens->vtable = kType6ScreensVtable;
  screens->screen_52692.vtable = kPowerGraphScreenBaseVtable;
  game::DestroyType6PanelScreen(g, At<game::PanelScreen>(guest::AddressOf(screens->panel_screen)));
  game::DestroyType6NodeScreen(g, &screens->node_screen);
  game::DestroyType6ListScreen(g, At<game::Type6ListScreen>(guest::AddressOf(screens->list_screen)));
  g.Call(sub_821611F0, &screens->screen_0);  // Type6Screen0's (does nothing)
}

void DestroyType7Screens(Guest& g, Type7Screens* screens) {
  screens->vtable = kType7ScreensVtable;
  screens->screen_42352.vtable = kPowerGraphScreenBaseVtable;
  game::DestroyType7PanelScreen(g, At<game::PanelScreen>(guest::AddressOf(screens->panel_screen)));
  game::DestroyType7ListScreen(g, At<game::ColorListScreen>(guest::AddressOf(screens->list_screen)));
  g.Call(sub_822426A0, &screens->screen_0);  // Type7Screen0's (NodeBase's destructor)
}

}  // namespace

// Type6Screens::~Type6Screens and DeletingDestructor; Type7Screens'.
extern "C" REX_FUNC(sub_82234C20) {
  SBX_TYPE67_FALLBACK(sub_82234C20)
  DestroyType6Screens(g, At<Type6Screens>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82234C90) {
  SBX_TYPE67_FALLBACK(sub_82234C90)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyType6Screens(g, At<Type6Screens>(self));
  if (flags & 1) {
    g.Call(sub_8258C868, self);  // operator delete
  }
  ctx.r3.u64 = self;
}

extern "C" REX_FUNC(sub_82244780) {
  SBX_TYPE67_FALLBACK(sub_82244780)
  DestroyType7Screens(g, At<Type7Screens>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_822447E0) {
  SBX_TYPE67_FALLBACK(sub_822447E0)
  const uint32_t self = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyType7Screens(g, At<Type7Screens>(self));
  if (flags & 1) {
    g.Call(sub_8258C868, self);  // operator delete
  }
  ctx.r3.u64 = self;
}

// ---- The garage stage's slot and the stand mode

namespace {

using game::GarageCamera;
using game::GarageStage;
using game::GarageStageHolder;

constexpr uint32_t kGarageStageBytes = 6208;
constexpr uint32_t kCameraOnlyCommandMode = 2;
constexpr uint32_t kCameraOnlyCommand = 20;
constexpr uint32_t kStandStrings = 3;  // Strings::Release's file mask.

GarageStage* StageOf(GarageStageHolder* slot) { return slot->stage.get(); }

// GarageCamera::FreePresets: the loaded presets freed, last first.
void FreeCameraPresets(Guest& g, GarageCamera* camera) {
  while (camera->preset_count != 0) {
    camera->preset_count = camera->preset_count - 1;
    game::FreePages(g, camera->presets[camera->preset_count]);
  }
}

void InitGarageStage(Guest& g, GarageStage* stage, uint32_t argument) {
  guest::StackFrame frame(g.ctx, 144);  // The original's (Reset's rows below it).
  stage->unknown_0 = argument;
  stage->has_model = 0;
  stage->next_model_block = -1;
  stage->reflection = 1;
  stage->draw_word = 1;
  stage->unknown_12 = 0.0f;
  stage->plates = 1;
  stage->model_index = uint32_t(-1);
  stage->dark = 0;
  for (u32_be& word : stage->unknown_6064) {
    word = 0;
  }
  stage->pending_camera_preset = -1;
  for (int i = 0; i < 2; i++) {
    stage->heights[i] = 0.0f;
    stage->axle_heights[i] = 0.0f;
    stage->axle_angles[i] = 0.0f;
    stage->axle_values_212[i] = 0.0f;
    stage->angle_offsets[i] = 0.0f;
    stage->height_differences[i] = 0.0f;
    stage->mid_height_pitch[i] = 0.0f;
  }
  for (f32_be& d : stage->dimensions) {
    d = 0.0f;
  }
  SetPoint(stage->axle_positions[0], 0.0f);
  SetPoint(stage->axle_positions[1], 0.0f);
  ResetGaragePose(&stage->pose);
  InitGarageCamera(g, &stage->camera);
  InitGarageLights(g, &stage->lights);
  stage->anims.count = 0;
}

// StandSlot::Free: the stage's presets and the stage freed.
void FreeStandSlot(Guest& g, GarageStageHolder* slot) {
  if (uint32_t(slot->stage.address) == 0) {
    return;
  }
  FreeCameraPresets(g, &StageOf(slot)->camera);
  game::FreePages(g, uint32_t(slot->stage.address));
  slot->stage.address = 0;
}

// StandSlot::Init (sub_8217E990): the stage made (once) and initialized.
void InitStandSlot(Guest& g, GarageStageHolder* slot, uint32_t argument) {
  if (uint32_t(slot->stage.address) != 0) {
    return;
  }
  guest::StackFrame frame(g.ctx, 112);  // The original's (Reset's rows below it).
  slot->stage.address = game::AllocPages(g, kGarageStageBytes);
  InitGarageStage(g, StageOf(slot), argument);
}

}  // namespace

// GarageStage::SetPlates
extern "C" REX_FUNC(sub_82176E38) {
  SBX_TYPE67_FALLBACK(sub_82176E38)
  StageOf(At<GarageStageHolder>(ctx.r3.u32))->plates = ctx.r4.u32;
}

// GarageStage::CameraCommand: the camera's command (in mode 2 only 20).
extern "C" REX_FUNC(sub_8217E7E0) {
  SBX_TYPE67_FALLBACK(sub_8217E7E0)
  GarageStage* stage = StageOf(At<GarageStageHolder>(ctx.r3.u32));
  if (stage->camera.mode == kCameraOnlyCommandMode && ctx.r4.u32 != kCameraOnlyCommand) {
    return;
  }
  CommandGarageCamera(g, &stage->camera, ctx.r4.u32);
}

// GarageCamera::FreePresets
extern "C" REX_FUNC(sub_8217B648) {
  SBX_TYPE67_FALLBACK(sub_8217B648)
  FreeCameraPresets(g, At<GarageCamera>(ctx.r3.u32));
}

// StandSlot::Free: the stage's presets and the stage freed.
extern "C" REX_FUNC(sub_8217DF98) {
  SBX_TYPE67_FALLBACK(sub_8217DF98)
  FreeStandSlot(g, At<GarageStageHolder>(ctx.r3.u32));
}

// StandSlot::Init: the stage made (once) and initialized.
extern "C" REX_FUNC(sub_8217E990) {
  SBX_TYPE67_FALLBACK(sub_8217E990)
  InitStandSlot(g, At<GarageStageHolder>(ctx.r3.u32), ctx.r4.u32);
}

// GarageStage::Init: no model, the draw word and plates set, the fit values
// cleared, the axles at the origin; the pose, the camera and the lights set
// up.
extern "C" REX_FUNC(sub_8217E858) {
  SBX_TYPE67_FALLBACK(sub_8217E858)
  InitGarageStage(g, At<GarageStage>(ctx.r3.u32), ctx.r4.u32);
}

// StandMode::Release: the stand scene released, the screen block freed, the
// mode's strings and every UI movie released.
extern "C" REX_FUNC(sub_82234018) {
  SBX_TYPE67_FALLBACK(sub_82234018)
  game::StandMode* mode = At<game::StandMode>(ctx.r3.u32);
  ReleaseStandScene(g);
  game::FreePages(g, mode->screens);
  mode->screens = 0;
  g.Call(sub_8210A668, *At<u32_be>(game::kStringTable), kStandStrings);  // Strings::Release
  g.Call(sub_8211E530);  // UiMovies::DeleteAll
}

// ---- The stand scene and the garage camera's presets

namespace {

using game::StandScreens;

constexpr uint32_t kCarScene = 0x826B2B24;  // Holds the car scene.
constexpr uint32_t kStagePool = 7;          // The stage models' pool.
constexpr uint32_t kStandSlots = 3;
constexpr int32_t kTeardownFrames = 10;
constexpr int32_t kNoModel = -1;
constexpr uint32_t kCameraPresetsAsset = 22599;
constexpr uint32_t kOnPresetsLoaded = 0x8217DAD0;  // GarageCamera::OnPresetsLoaded

StandScreens* TheStandScreens() { return At<StandScreens>(*At<u32_be>(game::kStandScreens)); }
game::CarScene* TheCarScene() { return At<game::CarScene>(*At<u32_be>(kCarScene)); }

guest::ptr<GarageStageHolder>& StandSlot(StandScreens* screens, uint32_t i) {
  return i == 0 ? screens->holder : screens->other_holders[i - 1];
}

// StandScene::PollTeardown: true once the car scene's teardown has run its
// frames. Until its loads are done (with a model made) the stands' models are
// kept drawn; then the teardown starts.
bool PollStandTeardown(Guest& g) {
  StandScreens* screens = TheStandScreens();
  if (screens->tearing_down != 0) {
    screens->teardown_frames = screens->teardown_frames - 1;
    if (screens->teardown_frames > 0) {
      g.Call(sub_820C93A8);  // CarScene::Update
      return false;
    }
    screens->tearing_down = 0;
    return true;
  }
  if (!game::CarSceneLoadsDone(g, *TheCarScene()) && screens->unknown_20 != 0) {
    for (uint32_t i = 0; i < kStandSlots; i++) {
      GarageStageHolder* holder = At<GarageStageHolder>(StandSlot(TheStandScreens(), i).address);
      const int32_t index = int32_t(At<GarageStage>(holder->stage.address)->model_index);
      if (index == kNoModel) {
        continue;
      }
      game::CarScene* scene = TheCarScene();
      At<game::SceneModel>(guest::AddressOf(game::CarScenePoolObject(scene, kStagePool, index)))->unknown_4296 = 0;
      g.Call(sub_820C93A8);  // CarScene::Update
      g.Call(sub_820C5BA0, scene, 0u);  // CarScene::DrawObjects
    }
    return false;
  }
  screens = TheStandScreens();
  screens->tearing_down = 1;
  screens->teardown_frames = kTeardownFrames;
  game::CarSceneStartTeardown(g);
  return false;
}

// StandScene::Release: the viewports released, the three stand slots and
// the stand screens' state freed.
void ReleaseStandScene(Guest& g) {
  game::ViewportsRelease(g);
  for (uint32_t i = 0; i < kStandSlots; i++) {
    guest::ptr<GarageStageHolder>& slot = StandSlot(TheStandScreens(), i);
    if (uint32_t(slot.address) == 0) {
      continue;
    }
    FreeStandSlot(g, slot.get());
    game::FreePages(g, uint32_t(StandSlot(TheStandScreens(), i).address));
    StandSlot(TheStandScreens(), i).address = 0;
  }
  game::FreePages(g, *At<u32_be>(game::kStandScreens));
  *At<u32_be>(game::kStandScreens) = 0;
}

using base::QuietNaN;

// CameraPreset::Copy: a new preset (64 bytes) with the source's values.
CameraPreset* CopyCameraPreset(Guest& g, const CameraPreset* source) {
  CameraPreset* preset = At<CameraPreset>(game::AllocPages(g, sizeof(CameraPreset)));
  ConstructCameraPreset(preset);
  for (int i = 0; i < 3; i++) {
    preset->unknown_4[i] = QuietNaN(source->unknown_4[i]);
  }
  for (int i = 0; i < 3; i++) {
    preset->points[i].x = QuietNaN(source->points[i].x);
    preset->points[i].y = QuietNaN(source->points[i].y);
    preset->points[i].z = QuietNaN(source->points[i].z);
    preset->points[i].w = QuietNaN(source->points[i].w);
  }
  return preset;
}

// The camera presets' file: a count and the presets' offset.
struct CameraPresetsFile {
  uint8_t unknown_0[4];
  u32_be count;
  u32_be offset;
};

// GarageCamera::OnPresetsLoaded: each preset copied into the camera's list,
// the camera marked ready, the file freed.
void OnCameraPresetsLoaded(Guest& g, CameraPresetsFile* file, GarageCamera* camera) {
  uint32_t preset = guest::AddressOf(file) + file->offset;
  for (uint32_t left = file->count; left != 0; left--) {
    const uint32_t copy = guest::AddressOf(CopyCameraPreset(g, At<CameraPreset>(preset)));
    const uint32_t n = camera->preset_count;
    camera->preset_count = n + 1;
    camera->presets[n] = copy;
    preset += sizeof(CameraPreset);
  }
  camera->shown = 1;
  game::FreePages(g, guest::AddressOf(file));
}

// GarageCamera::LoadPresets: the presets' file read into a cleared buffer.
void LoadCameraPresets(Guest& g, GarageCamera* camera) {
  const uint32_t toc = g.Call(sub_8209D988, kCameraPresetsAsset);  // Archive::Toc
  const uint32_t size = game::AssetSize(toc, kCameraPresetsAsset);
  const uint32_t buffer = game::AllocPages(g, size);
  g.Call(sub_82293CF8, buffer, 0u, size);  // memset
  g.Call(sub_8209DF80, kCameraPresetsAsset, buffer, kOnPresetsLoaded, camera, 0u, 0u);  // Archive::Load
}

// StandScene::Create (GarageStage::SetUpCarScene, sub_8217E9F0): the
// viewports and the car scene made; the first time, the stand screens'
// state and its three stand slots, and the car scene set up for `cars` of
// each (model set 0). The set-up record sits on the original's 176-byte frame
// at +80 (its last word is never written). The original's empty call
// (sub_821611F0) at the end is left out.
void CreateStandScene(Guest& g, uint32_t cars) {
  guest::StackFrame frame(g.ctx, 176);
  game::ViewportsInit(g);
  g.Call(sub_820C8808);  // CarScene::Create
  if (*At<u32_be>(game::kStandScreens) != 0) {
    return;
  }
  *At<u32_be>(game::kStandScreens) = game::AllocPages(g, sizeof(StandScreens));
  StandScreens* screens = TheStandScreens();
  screens->tearing_down = 0;
  TheStandScreens()->teardown_frames = 0;
  TheStandScreens()->unknown_20 = 0;
  for (uint32_t i = 0; i < kStandSlots; i++) {
    StandSlot(TheStandScreens(), i).address = game::AllocPages(g, sizeof(GarageStageHolder));
    InitStandSlot(g, StandSlot(TheStandScreens(), i).get(), i);
  }
  game::CarSceneRecord* record = At<game::CarSceneRecord>(frame.Local(80));
  record->model_set = 0;
  record->car_models = int32_t(cars);
  record->car_parts = int32_t(cars);
  record->interiors = int32_t(cars);
  record->cockpits = 0;
  record->pool4_objects = int32_t(cars);
  record->wheels = int32_t(cars);
  record->unknown_28 = int32_t(cars);
  record->traffic_cars = 0;
  record->load_buffer = 0;
  record->load_buffer_size = 0;
  g.Call(sub_820C8B88, *At<u32_be>(kCarScene), record, 0u);  // CarScene::SetUp
}

}  // namespace

// StandScene::Create: r3 the cars of each kind. Called from
// src/hooks/parking_area_wheels.cpp's wrapper.
void hooks::NativeType67Modes_CreateStandScene(PPCContext& ctx, uint8_t* base) {
  if (!SBX_GET(native_type67_modes)) {
    __imp__sub_8217E9F0(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  CreateStandScene(g, ctx.r3.u32);
}

// StandScene::PollTeardown
extern "C" REX_FUNC(sub_82177B38) {
  SBX_TYPE67_FALLBACK(sub_82177B38)
  ctx.r3.u64 = PollStandTeardown(g) ? 1 : 0;
}

// StandScene::Release
extern "C" REX_FUNC(sub_8217E628) {
  SBX_TYPE67_FALLBACK(sub_8217E628)
  ReleaseStandScene(g);
}

// CameraPreset::Copy
extern "C" REX_FUNC(sub_8217B6B8) {
  SBX_TYPE67_FALLBACK(sub_8217B6B8)
  ctx.r3.u64 = guest::AddressOf(CopyCameraPreset(g, At<CameraPreset>(ctx.r3.u32)));
}

// GarageCamera::OnPresetsLoaded: r4 the file, r6 the camera.
extern "C" REX_FUNC(sub_8217DAD0) {
  SBX_TYPE67_FALLBACK(sub_8217DAD0)
  OnCameraPresetsLoaded(g, At<CameraPresetsFile>(ctx.r4.u32), At<GarageCamera>(ctx.r6.u32));
}

// GarageCamera::LoadPresets
extern "C" REX_FUNC(sub_8217E1C0) {
  SBX_TYPE67_FALLBACK(sub_8217E1C0)
  LoadCameraPresets(g, At<GarageCamera>(ctx.r3.u32));
}

// ---- The type 6 and 7 modes (StandMode): loading, running, leaving and
// tearing down, with the +32 member's Interrupt, ForceExit and Resume.

namespace {

using game::FirstScreen;
using game::FrontEndScreen;
using game::ListScreen;
using game::MachineScreen;
using game::NextMode;
using game::NodeScreen;
using game::StandMode;
using game::StandModeState;

constexpr uint32_t kSoundManager = 0x826B5960;
constexpr uint32_t kBankLoadingSlot = 6;  // AudioManager::IsBankLoading (the bank's address)
constexpr uint32_t kMenuBank = 1;
constexpr uint32_t kMenuCue0 = 0;
constexpr uint32_t kMusicCue = 2;
constexpr uint32_t kFadeInPasses = 0x82001BE4;
constexpr uint32_t kNextModeThunk = 0x8214F480;  // Mode::NextModeThunk
constexpr uint32_t kStandStringFiles = 3;
constexpr uint32_t kOneCar = 1;  // StandScene::Create's: one car's pools.
constexpr uint32_t kType6BlockBytes = 91272;
constexpr uint32_t kType7BlockBytes = 71292;
constexpr int32_t kNoTab = -1;

constexpr uint32_t kMessageUpdate = 0;
constexpr uint32_t kMessageDraw = 1;
constexpr uint32_t kStateSaveRunning = 5;
constexpr uint32_t kStateDone = 6;
constexpr uint32_t kStateLeave = 10;
constexpr uint32_t kStateRace = 11;
constexpr uint32_t kTitleMode = 4;
constexpr uint32_t kRaceMode = 1;
constexpr uint32_t kMode12 = 12;

// What differs between the two modes.
struct StandModeIds {
  uint32_t cancel;  // The dialog's cancel message.
  uint32_t leave;   // Every screen's leave message.
  uint32_t loaded;  // Everything loaded (the first screen sets up its car).
  uint32_t wait_for_loads;
  uint32_t leaving;
  uint32_t tear_down;
  uint32_t car;  // The mode's Type67Car.
};
constexpr StandModeIds kType6Ids = {32, 4, 34, 0x82234388, 0x82234560, 0x82234078, game::kType6Car};
constexpr StandModeIds kType7Ids = {26, 3, 28, 0x82243F78, 0x82244130, 0x82243BE8, game::kType7Car};

// A screen block's screens (type 7 has no node or save screen).
struct StandScreensView {
  FirstScreen* screen0;
  game::Dialog* dialog;
  u32_be* dialog_status;
  ListScreen* list;
  NodeScreen* node;
  MachineScreen* panel;
  MachineScreen* power_graph;
  FrontEndScreen* options;
  FrontEndScreen* controller;
  FrontEndScreen* save;
  StandModeState* state;
};

StandScreensView Type6View(uint32_t block) {
  Type6Screens* s = At<Type6Screens>(block);
  game::Type6Dialog* dialog = At<game::Type6Dialog>(guest::AddressOf(&s->machine_9672));
  return {At<FirstScreen>(guest::AddressOf(&s->screen_0)), &dialog->base, &dialog->status,
          At<ListScreen>(guest::AddressOf(s->list_screen)), &s->node_screen,
          At<MachineScreen>(guest::AddressOf(s->panel_screen)), At<MachineScreen>(guest::AddressOf(&s->screen_52692)),
          At<FrontEndScreen>(guest::AddressOf(&s->screens[0])), At<FrontEndScreen>(guest::AddressOf(&s->screens[1])),
          At<FrontEndScreen>(guest::AddressOf(&s->screens[2])),
          At<StandModeState>(guest::AddressOf(&s->unknown_91256))};
}

StandScreensView Type7View(uint32_t block) {
  Type7Screens* s = At<Type7Screens>(block);
  game::Type7Dialog* dialog = At<game::Type7Dialog>(guest::AddressOf(&s->machine_9664));
  return {&At<game::Type7Screen0>(guest::AddressOf(&s->screen_0))->screen, &dialog->base, &dialog->status,
          At<ListScreen>(guest::AddressOf(s->list_screen)), nullptr,
          At<MachineScreen>(guest::AddressOf(s->panel_screen)), At<MachineScreen>(guest::AddressOf(&s->screen_42352)),
          At<FrontEndScreen>(guest::AddressOf(&s->screens[0])), At<FrontEndScreen>(guest::AddressOf(&s->screens[1])),
          nullptr, At<StandModeState>(guest::AddressOf(&s->unknown_71276))};
}

StandScreensView ViewOf(StandMode* mode, bool type7) {
  return type7 ? Type7View(mode->screens) : Type6View(mode->screens);
}

StandMode* ModeOfMember(uint32_t member) {
  return At<StandMode>(member - uint32_t(offsetof(game::Mode, member2_vtable)));
}

game::MessageDispatcher* Messages(StandMode* mode) { return mode->base.dispatcher(); }

// The mode's delegate pointed at `function` (on the mode, no adjustment).
void SetModeFunction(StandMode* mode, uint32_t function) {
  game::Mode& base = mode->base;
  base.delegate_object = guest::AddressOf(mode);
  base.member_vtable = game::ModeDelegate::kVtable;
  base.delegate_function = function;
  base.delegate_adjustment = 0;
  base.member = guest::AddressOf(&base.member_vtable);
}

void ClearAnswer(NextMode* answer) {
  answer->mode = 0;
  answer->change = 0;
}

// The answer built on a frame: the change byte and the mode written, the
// three bytes between left as the frame holds them.
void SetAnswer(StandModeState* state, uint32_t at, uint32_t mode) {
  NextMode* built = At<NextMode>(at);
  built->change = 1;
  built->mode = mode;
  state->answer = *built;
}

uint32_t StateOf(const game::StateTable& machine) { return machine.state; }

void DispatchMessages(Guest& g, StandMode* mode) {
  g.Call(sub_82106478, Messages(mode));  // GameMessages::Dispatch (wrapped)
}

// Type6Mode::WaitForLoads and Type7Mode's: the loading screen until every
// screen's movie and the menu bank are in; then the stage drawn, the menu
// music started and the mode running.
void WaitForLoads(Guest& g, NextMode* answer, StandMode* mode, bool type7) {
  const StandModeIds& ids = type7 ? kType7Ids : kType6Ids;
  guest::StackFrame frame(g.ctx, 160);
  StandScreensView v = ViewOf(mode, type7);
  ClearAnswer(answer);
  v.state->phase = StandModeState::kLoading;
  game::LoadingScreenRun(g, -1);
  v = ViewOf(mode, type7);
  uint32_t loaded;
  if (type7) {
    loaded = v.power_graph->movie_loaded & v.options->movie_loaded & v.list->movie_loaded &
             v.dialog->movies_loaded & v.panel->movie_loaded & v.screen0->movie_loaded;
  } else {
    loaded = v.power_graph->movie_loaded & v.save->movie_loaded & v.list->movie_loaded & v.dialog->movies_loaded &
             v.panel->movie_loaded & v.screen0->movie_loaded & v.node->movie_loaded & v.options->movie_loaded;
  }
  uint32_t message = kMessageDraw;
  if ((loaded & 1) != 0) {
    u32_be* bank = At<u32_be>(frame.Local(80));
    *bank = kMenuBank;
    const uint32_t loading = g.CallVirtual(At<u32_be>(*At<u32_be>(kSoundManager)), kBankLoadingSlot, bank);
    if (uint8_t(loading) == 0) {
      game::LoadingScreenFinish(g, -1);
      g.Call(sub_82176B90, uint32_t(TheStandScreens()->holder.address), 0u);  // GarageStage::SetDrawWord
      g.Call(sub_8217DD48, uint32_t(TheStandScreens()->holder.address), 0u, 0u);  // GarageStage::Step (wrapped)
      u32_be* play_bank = At<u32_be>(frame.Local(88));
      u32_be* play_cue = At<u32_be>(frame.Local(84));
      *play_bank = kMenuBank;
      *play_cue = kMusicCue;
      g.Call(sub_82173710, play_bank, play_cue);  // Sound::Play
      ViewOf(mode, type7).state->phase = StandModeState::kRunning;
      SetModeFunction(mode, kNextModeThunk);
      message = ids.loaded;
    }
  }
  game::QueueMessage(Messages(mode), message);
  DispatchMessages(g, mode);
}

// Temporary (until the addon course registry): F4's KD3 tab's free run
// (hooks/kd3_test.h) from the Free Run menu (type 7): every screen settled
// (shown or waiting) and no dialog or options page open, the race set up and
// every screen told to leave as when the list picks a race.
bool StartKd3FreeRun(Guest& g, StandMode* mode) {
  constexpr uint32_t kShown = 5, kWaiting = 9;
  const StandScreensView v = ViewOf(mode, true);
  const auto settled = [](const game::StateTable& machine) {
    return StateOf(machine) == kShown || StateOf(machine) == kWaiting;
  };
  const char* busy = nullptr;
  if (v.state->phase != StandModeState::kRunning) {
    busy = "the menu is loading";
  } else if (*v.dialog_status != game::DialogStatus::kHidden) {
    busy = "a dialog is open";
  } else if (At<game::OptionsScreen>(*At<u32_be>(game::kOptionsScreen))->page_closing == 0) {
    busy = "the options are open";
  } else if (!settled(v.screen0->machine) || !settled(v.list->machine) ||
             !settled(v.panel->machine) || !settled(v.power_graph->machine) ||
             !settled(v.options->machine) || !settled(v.controller->machine)) {
    busy = "a menu is opening or closing";
  }
  if (!kd3_test::TakeInFreeRunMenu(g, busy == nullptr, busy != nullptr ? busy : "")) {
    return false;
  }
  guest::StackFrame frame(g.ctx, 96);
  SetAnswer(ViewOf(mode, true).state, frame.Local(80), kRaceMode);
  SetModeFunction(mode, kType7Ids.leaving);
  *At<u32_be>(game::kTitleOpened) = 0;
  ViewOf(mode, true).state->phase = StandModeState::kLeaving;
  return true;
}

// Type6Mode::NextMode and Type7Mode's: a draw and an update dispatched; a
// screen in its leave state starts the mode's leaving.
void NextModeStep(Guest& g, NextMode* answer, StandMode* mode, bool type7) {
  const StandModeIds& ids = type7 ? kType7Ids : kType6Ids;
  game::QueueMessage(Messages(mode), kMessageDraw);
  game::QueueMessage(Messages(mode), kMessageUpdate);
  DispatchMessages(g, mode);
  ClearAnswer(answer);
  if (type7 && StartKd3FreeRun(g, mode)) {
    return;
  }
  const StandScreensView v = ViewOf(mode, type7);
  bool leave;
  if (type7) {
    leave = StateOf(v.screen0->machine) == kStateLeave || StateOf(v.list->machine) == kStateLeave ||
            StateOf(v.panel->machine) == kStateLeave || StateOf(v.dialog->machine) == kStateLeave ||
            StateOf(v.power_graph->machine) == kStateLeave || StateOf(v.options->machine) == kStateLeave ||
            StateOf(v.controller->machine) == kStateLeave;
  } else {
    leave = StateOf(v.screen0->machine) == kStateLeave || StateOf(v.list->machine) == kStateLeave ||
            StateOf(v.dialog->machine) == kStateLeave || StateOf(v.node->machine) == kStateLeave ||
            StateOf(v.panel->machine) == kStateLeave || StateOf(v.options->machine) == kStateLeave ||
            StateOf(v.controller->machine) == kStateLeave || StateOf(v.save->machine) == kStateLeave;
  }
  if (!leave) {
    return;
  }
  SetModeFunction(mode, ids.leaving);
  *At<u32_be>(game::kTitleOpened) = 0;  // Also the stand modes' "leaving at once" (ForceExit sets it).
  ViewOf(mode, type7).state->phase = StandModeState::kLeaving;
}

// Type6Mode::Leaving and Type7Mode's: every screen told to leave; once all
// are done the mode tears down, answering a race when the list picked one
// (its car kept), else the title (the car made again next time).
void Leaving(Guest& g, NextMode* answer, StandMode* mode, bool type7) {
  const StandModeIds& ids = type7 ? kType7Ids : kType6Ids;
  guest::StackFrame frame(g.ctx, 128);
  ClearAnswer(answer);
  game::QueueMessage(Messages(mode), ids.leave);
  DispatchMessages(g, mode);
  const StandScreensView v = ViewOf(mode, type7);
  bool done;
  if (type7) {
    done = StateOf(v.screen0->machine) == kStateDone && StateOf(v.panel->machine) == kStateDone &&
           StateOf(v.dialog->machine) == kStateDone && StateOf(v.power_graph->machine) == kStateDone &&
           StateOf(v.options->machine) == kStateDone && StateOf(v.controller->machine) == kStateDone;
  } else {
    done = StateOf(v.screen0->machine) == kStateDone && StateOf(v.dialog->machine) == kStateDone &&
           StateOf(v.node->machine) == kStateDone && StateOf(v.panel->machine) == kStateDone &&
           StateOf(v.power_graph->machine) == kStateDone && StateOf(v.options->machine) == kStateDone &&
           StateOf(v.controller->machine) == kStateDone && StateOf(v.save->machine) == kStateDone;
  }
  if (!done) {
    return;
  }
  const uint32_t list = StateOf(v.list->machine);
  if (list == kStateDone) {
    v.state->phase = StandModeState::kTearingDown;
    At<game::Type67Car>(ids.car)->tab = kNoTab;
  } else if (list == kStateRace) {
    v.state->phase = StandModeState::kTearingDown;
    SetAnswer(ViewOf(mode, type7).state, frame.Local(80), kRaceMode);
  } else {
    return;
  }
  SetModeFunction(mode, ids.tear_down);
}

// A cue of the menu bank stopped if playing (its records on the caller's
// frame at `at`: the cue, the bank, then the stop's).
void StopMenuCue(Guest& g, uint32_t at, uint32_t cue) {
  const auto manager = [] { return At<u32_be>(*At<u32_be>(kSoundManager)); };
  u32_be* words = At<u32_be>(at);
  words[0] = cue;
  words[1] = kMenuBank;
  if (uint8_t(g.CallVirtual(manager(), game::AudioManagerSlots::kIsCuePlaying, &words[1], &words[0])) == 0) {
    return;
  }
  words[2] = cue;
  words[3] = kMenuBank;
  g.CallVirtual(manager(), game::AudioManagerSlots::kStopCue, &words[3], &words[2]);
}

// Type6Mode::TearDown and Type7Mode's: the stand scene's teardown polled
// (then the menu bank's cues 0 and 2 stopped); once torn down and not held,
// the mode's answer. Type 7 queues a draw each call (never dispatched).
void TearDown(Guest& g, NextMode* answer, StandMode* mode, bool type7) {
  guest::StackFrame frame(g.ctx, 176);
  ClearAnswer(answer);
  if (ViewOf(mode, type7).state->phase == StandModeState::kTearingDown && PollStandTeardown(g)) {
    ViewOf(mode, type7).state->phase = StandModeState::kTornDown;
    StopMenuCue(g, frame.Local(80), kMenuCue0);
    StopMenuCue(g, frame.Local(96), kMusicCue);
  }
  StandModeState* state = ViewOf(mode, type7).state;
  if (state->phase == StandModeState::kTornDown && state->hold == 0) {
    *answer = state->answer;
  }
  if (type7) {
    game::QueueMessage(Messages(mode), kMessageDraw);
  }
}

// Type6Mode::Interrupt and Type7Mode's: held; while running, the dialog
// cancelled (answers 0), or the list part asked whether it can leave.
// Otherwise 1 once leaving.
uint32_t Interrupt(Guest& g, StandMode* mode, bool type7) {
  const StandModeIds& ids = type7 ? kType7Ids : kType6Ids;
  StandScreensView v = ViewOf(mode, type7);
  v.state->hold = 1;
  v = ViewOf(mode, type7);
  if (v.state->phase != StandModeState::kRunning) {
    return int32_t(uint32_t(v.state->phase)) > int32_t(StandModeState::kRunning) ? 1 : 0;
  }
  bool cancel = (!type7 && StateOf(v.save->machine) == kStateSaveRunning) ||
                At<game::OptionsScreen>(*At<u32_be>(game::kOptionsScreen))->page_closing == 0;
  if (!cancel) {
    if (*v.dialog_status == game::DialogStatus::kHidden) {
      const uint32_t part = v.list->unknown_9676;
      return g.CallVirtual(At<u32_be>(part), game::ListPartBaseSlots::kCanLeave) != 0 ? 1 : 0;
    }
    cancel = TakingInput(*v.dialog_status) != 0;
  }
  if (cancel) {
    game::QueueMessage(Messages(mode), ids.cancel);
  }
  return 0;
}

// Type6Mode::ForceExit and Type7Mode's: reasons 0 and 1 answer the title, 2
// and 3 mode 12 (built below the stack pointer, the three bytes between as
// the stack holds them); the mode leaves (or goes on tearing down).
void ForceExit(Guest& g, StandMode* mode, int32_t reason, bool type7) {
  const StandModeIds& ids = type7 ? kType7Ids : kType6Ids;
  StandModeState* state = ViewOf(mode, type7).state;
  state->hold = 0;
  if (reason >= 0 && reason <= 3) {
    guest::StackFrame below(g.ctx, 16);  // The original's words at r1 - 16 (a leaf).
    SetAnswer(ViewOf(mode, type7).state, below.Local(0), reason <= 1 ? kTitleMode : kMode12);
  }
  const uint32_t phase = ViewOf(mode, type7).state->phase;
  const bool tearing = phase == StandModeState::kTearingDown || phase == StandModeState::kTornDown;
  SetModeFunction(mode, tearing ? ids.tear_down : ids.leaving);
  *At<u32_be>(game::kTitleOpened) = 1;
}

// Type6Mode::Init and Type7Mode's: the stand scene made, the screen block
// with its screens' machines added to the dispatcher (every screen opening
// at once, keeping its movie), the answer the title; then the loading
// screen and the fade in.
void InitStandMode(Guest& g, StandMode* mode, bool type7) {
  const StandModeIds& ids = type7 ? kType7Ids : kType6Ids;
  guest::StackFrame frame(g.ctx, type7 ? 144 : 160);
  g.Call(sub_8211AED0, mode);  // UiMovies::Reset
  game::StringsLoad(g, At<game::StringTable>(uint32_t(*At<u32_be>(game::kStringTable))), kStandStringFiles);  // Strings::Load
  g.Call(sub_8217E9F0, kOneCar);  // StandScene::Create (wrapped)
  mode->screens = game::AllocPages(g, type7 ? kType7BlockBytes : kType6BlockBytes);
  if (mode->screens != 0) {
    if (type7) {
      g.Call(sub_822446C8, uint32_t(mode->screens));  // Type7Screens::Type7Screens
    } else {
      g.Call(sub_82234B50, uint32_t(mode->screens));  // Type6Screens::Type6Screens
    }
  }
  if (mode->screens != 0) {
    const StandScreensView v = ViewOf(mode, type7);
    const auto power_graph_init = [&] {
      g.CallVirtual(v.power_graph, 0);  // Its InitMachine
    };
    if (type7) {
      Type7Screens* s = At<Type7Screens>(mode->screens);
      game::InitType7Screen0(g, At<game::Type7Screen0>(guest::AddressOf(&s->screen_0)));
      InitMachine(g, guest::AddressOf(v.dialog), kType7DialogTransitions, kType7DialogSlots, 1168);
      game::InitListScreen(g, v.list);
      game::InitPanelScreen(g, At<game::PanelScreen>(guest::AddressOf(v.panel)));
      power_graph_init();
      InitMachine(g, guest::AddressOf(v.options), kType7OptionsTransitions, kOptionsSlots, 976);
      InitMachine(g, guest::AddressOf(v.controller), kType7ControllerTransitions, kControllerSlots, 800);
    } else {
      game::InitType6Screen0(g, At<game::Type6Screen0>(guest::AddressOf(v.screen0)));
      InitMachine(g, guest::AddressOf(v.dialog), kType6DialogTransitions, kType6DialogSlots, 1104);
      game::InitListScreen(g, v.list);
      game::InitPanelScreen(g, At<game::PanelScreen>(guest::AddressOf(v.panel)));
      game::InitNodeScreen(g, v.node);
      power_graph_init();
      InitMachine(g, guest::AddressOf(v.options), kType6OptionsTransitions, kOptionsSlots, 976);
      InitMachine(g, guest::AddressOf(v.controller), kType6ControllerTransitions, kControllerSlots, 800);
      InitMachine(g, guest::AddressOf(v.save), kType6SaveTransitions, kType6SaveSlots, 912);
    }
    game::MessageDispatcher* messages = Messages(mode);
    game::StateTable* const machines[] = {
        &v.screen0->machine, &v.list->machine, &v.dialog->machine,
        type7 ? nullptr : &v.node->machine, &v.panel->machine, &v.power_graph->machine,
        &v.options->machine, &v.controller->machine, type7 ? nullptr : &v.save->machine};
    for (game::StateTable* machine : machines) {
      if (machine != nullptr) {
        game::AddMessageHandler(messages, machine);
      }
    }
    v.screen0->opens_at_start = 1;
    v.screen0->deletes_movie = 0;
    v.list->opens_at_start = 1;
    v.list->deletes_movie = 0;
    if (!type7) {
      v.node->opens_at_start = 1;
      v.node->deletes_movie = 0;
    }
    v.panel->opens_at_start = 1;
    v.panel->deletes_movie = 0;
    v.dialog->opens_at_start = 1;
    v.dialog->deletes_movies = 0;
    v.power_graph->opens_at_start = 1;
    v.power_graph->deletes_movie = 0;
    for (FrontEndScreen* screen : {v.options, v.controller, v.save}) {
      if (screen != nullptr) {
        screen->open_at_start = 1;
        screen->deletes_movie = 0;
      }
    }
    SetAnswer(v.state, frame.Local(80), kTitleMode);
    v.state->phase = 0;
    v.state->hold = 0;
  }
  g.Call(sub_82245470, 1u, 0u, -1);  // LoadingScreen::Show
  game::ScreenFadesFadeIn(int32_t(*At<guest::i32_be>(kFadeInPasses)), 0, 0, 0, 0);
  SetModeFunction(mode, ids.wait_for_loads);
}

}  // namespace

// Type6Mode::TearDown, WaitForLoads, Leaving, NextMode (r3 the answer, r4 the
// mode; the answer returned) and Type7Mode's.
#define SBX_STAND_MODE_STEP(addr, step, type7)                       \
  extern "C" REX_FUNC(sub_##addr) {                                   \
    SBX_TYPE67_FALLBACK(sub_##addr)                                   \
    const uint32_t answer = ctx.r3.u32;                               \
    step(g, At<NextMode>(answer), At<StandMode>(ctx.r4.u32), type7); \
    ctx.r3.u64 = answer;                                              \
  }

SBX_STAND_MODE_STEP(82234078, TearDown, false)
SBX_STAND_MODE_STEP(82243BE8, TearDown, true)
SBX_STAND_MODE_STEP(82234388, WaitForLoads, false)
SBX_STAND_MODE_STEP(82243F78, WaitForLoads, true)
SBX_STAND_MODE_STEP(82234560, Leaving, false)
SBX_STAND_MODE_STEP(82244130, Leaving, true)
SBX_STAND_MODE_STEP(82234818, NextModeStep, false)
SBX_STAND_MODE_STEP(822443A0, NextModeStep, true)

// Type6Mode::Interrupt, ForceExit and Resume (r3 the mode's +32 member);
// Type7Mode's.
extern "C" REX_FUNC(sub_822341C0) {
  SBX_TYPE67_FALLBACK(sub_822341C0)
  ctx.r3.u64 = Interrupt(g, ModeOfMember(ctx.r3.u32), false);
}

extern "C" REX_FUNC(sub_82243D78) {
  SBX_TYPE67_FALLBACK(sub_82243D78)
  ctx.r3.u64 = Interrupt(g, ModeOfMember(ctx.r3.u32), true);
}

extern "C" REX_FUNC(sub_82234A68) {
  SBX_TYPE67_FALLBACK(sub_82234A68)
  ForceExit(g, ModeOfMember(ctx.r3.u32), ctx.r4.s32, false);
}

extern "C" REX_FUNC(sub_822445E0) {
  SBX_TYPE67_FALLBACK(sub_822445E0)
  ForceExit(g, ModeOfMember(ctx.r3.u32), ctx.r4.s32, true);
}

extern "C" REX_FUNC(sub_82234370) {
  SBX_TYPE67_FALLBACK(sub_82234370)
  ViewOf(ModeOfMember(ctx.r3.u32), false).state->hold = 0;
}

extern "C" REX_FUNC(sub_82243F10) {
  SBX_TYPE67_FALLBACK(sub_82243F10)
  ViewOf(ModeOfMember(ctx.r3.u32), true).state->hold = 0;
}

// Type6Mode::Init and Type7Mode::Init
extern "C" REX_FUNC(sub_82234CE0) {
  SBX_TYPE67_FALLBACK(sub_82234CE0)
  InitStandMode(g, At<StandMode>(ctx.r3.u32), false);
}

extern "C" REX_FUNC(sub_82244830) {
  SBX_TYPE67_FALLBACK(sub_82244830)
  InitStandMode(g, At<StandMode>(ctx.r3.u32), true);
}

// ---- The InitMachines of the node, list, panel and power graph screens:
// adjusted-kind transitions on the screen (its vtable before the machine),
// built on the original's frames.

namespace {

// Type6NodeScreen (the course records; machine at +460).
constexpr Transition kType6NodeScreenTransitions[] = {
    {0, 1, 0x82256B28, 0}, {1, 1, 0x82256A48, 2}, {2, 1, 0x82256B80, 0}, {4, 1, 0x82257618, 5},
    {5, 1, 0x82257B30, 0}, {5, 0, 0x82257C38, 0}, {5, 17, 0x821611F0, 8}, {8, 3, 0x821611F0, 0},
    {9, 16, 0x82256C90, 0}, {5, 4, 0x82256C50, 0}, {9, 4, 0x82256C50, 0}, {10, 4, 0x82256C50, 0},
    {7, 4, 0x82256C10, 6}};
constexpr FunctorSlots kType6NodeScreenSlots[] = {
    {484, 516}, {324, 740}, {196, 612}, {452, 868}, {260, 676}, {388, 804}, {132, 548}, {164, 580}, {228, 644},
    {292, 708}, {356, 772}, {420, 836}, {100, 900}};

// Type7ListScreen (the color list).
constexpr Transition kType7ListScreenTransitions[] = {
    {0, 1, 0x8224EF90, 0}, {1, 1, 0x8224EE80, 2}, {2, 1, 0x8224EFF0, 0}, {4, 1, 0x8224F910, 5},
    {5, 1, 0x8224EE98, 0}, {5, 0, 0x8224F130, 0}, {5, 14, 0x8224EEF8, 8}, {8, 2, 0x8224EF08, 0},
    {9, 13, 0x8224F118, 0}, {5, 3, 0x8224F0D8, 0}, {9, 3, 0x8224F0D8, 0}, {10, 3, 0x8224F0D8, 0},
    {7, 3, 0x8224F088, 0}};
constexpr FunctorSlots kType7ListScreenSlots[] = {
    {484, 516}, {324, 740}, {196, 612}, {452, 868}, {260, 676}, {388, 804}, {132, 548}, {164, 580}, {228, 644},
    {292, 708}, {356, 772}, {420, 836}, {100, 900}};

// Type6ListScreen (its messages one higher than Type7ListScreen's; slot 13 of
// the vtables at 0x82010640 and 0x82010AB0).
constexpr Transition kType6ListScreenTransitions[] = {
    {0, 1, 0x8224EF90, 0}, {1, 1, 0x8224EE80, 2}, {2, 1, 0x8224EFF0, 0}, {4, 1, 0x8224F910, 5},
    {5, 1, 0x8224EE98, 0}, {5, 0, 0x8224F130, 0}, {5, 15, 0x8224EEF8, 8}, {8, 3, 0x8224EF08, 0},
    {9, 14, 0x8224F118, 0}, {5, 4, 0x8224F0D8, 0}, {9, 4, 0x8224F0D8, 0}, {10, 4, 0x8224F0D8, 0},
    {7, 4, 0x8224F088, 0}};

// Type6PanelScreen (the car pick).
constexpr Transition kType6PanelScreenTransitions[] = {
    {0, 1, 0x822478A8, 0}, {1, 1, 0x82246888, 2}, {2, 1, 0x82247918, 0}, {4, 1, 0x82246898, 5},
    {5, 1, 0x8222E9A0, 0}, {5, 0, 0x82246800, 0}, {5, 24, 0x822469B0, 0}, {5, 11, 0x821611F0, 0},
    {5, 9, 0x821611F0, 0}, {5, 10, 0x821611F0, 0}, {5, 12, 0x821611F0, 0}, {5, 19, 0x82246998, 8},
    {8, 3, 0x8224E2D0, 0}, {9, 18, 0x82247988, 0}, {9, 20, 0x8223E070, 0}, {5, 4, 0x822479C8, 0},
    {9, 4, 0x822479C8, 0}, {7, 4, 0x822466C0, 6}, {10, 4, 0x822479C8, 0}, {5, 9, 0x8225E340, 0},
    {5, 10, 0x8225E330, 0}, {5, 12, 0x8222E1E8, 0}, {5, 13, 0x8223DD48, 0}};
constexpr FunctorSlots kType6PanelScreenSlots[] = {
    {804, 836}, {644, 1380}, {196, 932}, {516, 1252}, {260, 996}, {772, 1508}, {324, 1060}, {580, 1316},
    {388, 1124}, {708, 1444}, {452, 1188}, {132, 868}, {164, 900}, {228, 964}, {292, 1028}, {356, 1092},
    {420, 1156}, {484, 1220}, {548, 1284}, {612, 1348}, {676, 1412}, {740, 1476}, {100, 1540}};

// Type7PanelScreen (its messages one lower).
constexpr Transition kType7PanelScreenTransitions[] = {
    {0, 1, 0x822478A8, 0}, {1, 1, 0x82246888, 2}, {2, 1, 0x82247918, 0}, {4, 1, 0x82246898, 5},
    {5, 1, 0x8223E4F0, 0}, {5, 0, 0x82246800, 0}, {5, 21, 0x822469B0, 0}, {5, 10, 0x821611F0, 0},
    {5, 8, 0x821611F0, 0}, {5, 9, 0x821611F0, 0}, {5, 11, 0x821611F0, 0}, {5, 16, 0x82246998, 8},
    {8, 2, 0x8224E2D0, 0}, {9, 15, 0x82247988, 0}, {9, 17, 0x8223E070, 0}, {5, 3, 0x822479C8, 0},
    {9, 3, 0x822479C8, 0}, {7, 3, 0x822466C0, 6}, {10, 3, 0x822479C8, 0}, {5, 8, 0x8225E340, 0},
    {5, 9, 0x8225E330, 0}, {5, 11, 0x8222E1E8, 0}, {5, 12, 0x8223DD48, 0}};
constexpr FunctorSlots kType7PanelScreenSlots[] = {
    {804, 836}, {644, 1380}, {196, 932}, {516, 1252}, {260, 996}, {772, 1508}, {324, 1060}, {580, 1316},
    {388, 1124}, {708, 1444}, {452, 1188}, {132, 868}, {164, 900}, {228, 964}, {292, 1028}, {356, 1092},
    {420, 1156}, {484, 1220}, {548, 1284}, {612, 1348}, {676, 1412}, {740, 1476}, {100, 1540}};

// PowerGraphScreen6.
constexpr Transition kPowerGraphScreen6Transitions[] = {
    {0, 1, 0x8224E158, 0}, {1, 1, 0x8224DCF8, 2}, {2, 1, 0x8224E7E0, 0}, {4, 1, 0x8224DD08, 5},
    {5, 1, 0x8224E400, 0}, {5, 0, 0x8224ED30, 0}, {5, 24, 0x821611F0, 8}, {8, 3, 0x8224E2D0, 0},
    {9, 21, 0x8224E270, 0}, {9, 21, 0x8224E270, 0}, {5, 4, 0x8224E2E0, 0}, {9, 4, 0x8224E2E0, 0},
    {10, 4, 0x8224E2E0, 0}, {7, 4, 0x8224DC90, 6}};
constexpr FunctorSlots kPowerGraphScreen6Slots[] = {
    {516, 548}, {164, 612}, {356, 804}, {228, 676}, {484, 932}, {292, 740}, {420, 868}, {132, 580}, {196, 644},
    {260, 708}, {324, 772}, {388, 836}, {452, 900}, {100, 964}};

// PowerGraphScreen7 (its messages lower).
constexpr Transition kPowerGraphScreen7Transitions[] = {
    {0, 1, 0x8224E158, 0}, {1, 1, 0x8224DCF8, 2}, {2, 1, 0x8224E7E0, 0}, {4, 1, 0x8224DD08, 5},
    {5, 1, 0x8224E400, 0}, {5, 0, 0x8224ED30, 0}, {5, 21, 0x821611F0, 8}, {8, 2, 0x8224E2D0, 0},
    {9, 18, 0x8224E270, 0}, {9, 18, 0x8224E270, 0}, {5, 3, 0x8224E2E0, 0}, {9, 3, 0x8224E2E0, 0},
    {10, 3, 0x8224E2E0, 0}, {7, 3, 0x8224DC90, 6}};
constexpr FunctorSlots kPowerGraphScreen7Slots[] = {
    {516, 548}, {164, 612}, {356, 804}, {228, 676}, {484, 932}, {292, 740}, {420, 868}, {132, 580}, {196, 644},
    {260, 708}, {324, 772}, {388, 836}, {452, 900}, {100, 964}};

template <size_t N>
void InitMemberMachine(Guest& g, StateTable* machine, uint32_t screen, const Transition (&transitions)[N],
                       const FunctorSlots (&slots)[N], uint32_t frame_bytes) {
  game::AddMemberTransitions(g, machine, screen, transitions, slots, N, frame_bytes);
}

}  // namespace

// Type6NodeScreen::InitMachine
extern "C" REX_FUNC(sub_82235780) {
  SBX_TYPE67_FALLBACK(sub_82235780)
  const uint32_t self = ctx.r3.u32;
  InitMemberMachine(g, &At<game::NodeScreen>(self)->machine, self, kType6NodeScreenTransitions,
                    kType6NodeScreenSlots, 992);
}

// Type7ListScreen::InitMachine
extern "C" REX_FUNC(sub_822411E0) {
  SBX_TYPE67_FALLBACK(sub_822411E0)
  const uint32_t self = ctx.r3.u32;
  InitMemberMachine(g, &At<game::ListScreen>(self)->machine, self, kType7ListScreenTransitions,
                    kType7ListScreenSlots, 992);
}

// Type6ListScreen::InitMachine (sub_82231518)
extern "C" REX_FUNC(sub_82231518) {
  SBX_TYPE67_FALLBACK(sub_82231518)
  const uint32_t self = ctx.r3.u32;
  InitMemberMachine(g, &At<game::ListScreen>(self)->machine, self, kType6ListScreenTransitions,
                    kType7ListScreenSlots, 992);
}

// Type6PanelScreen::InitMachine
extern "C" REX_FUNC(sub_8222E9E0) {
  SBX_TYPE67_FALLBACK(sub_8222E9E0)
  const uint32_t self = ctx.r3.u32;
  InitMemberMachine(g, &At<game::MachineScreen>(self)->machine, self, kType6PanelScreenTransitions,
                    kType6PanelScreenSlots, 1648);
}

// Type7PanelScreen::InitMachine
extern "C" REX_FUNC(sub_8223E530) {
  SBX_TYPE67_FALLBACK(sub_8223E530)
  const uint32_t self = ctx.r3.u32;
  InitMemberMachine(g, &At<game::MachineScreen>(self)->machine, self, kType7PanelScreenTransitions,
                    kType7PanelScreenSlots, 1648);
}

// PowerGraphScreen6::InitMachine
extern "C" REX_FUNC(sub_82235FD8) {
  SBX_TYPE67_FALLBACK(sub_82235FD8)
  const uint32_t self = ctx.r3.u32;
  InitMemberMachine(g, &At<game::MachineScreen>(self)->machine, self, kPowerGraphScreen6Transitions,
                    kPowerGraphScreen6Slots, 1056);
}

// PowerGraphScreen7::InitMachine
extern "C" REX_FUNC(sub_82244C48) {
  SBX_TYPE67_FALLBACK(sub_82244C48)
  const uint32_t self = ctx.r3.u32;
  InitMemberMachine(g, &At<game::MachineScreen>(self)->machine, self, kPowerGraphScreen7Transitions,
                    kPowerGraphScreen7Slots, 1056);
}
