// Native race camera modes: chase (mode 0), hood (2),
// race start (3), TV (4) and scripted (5) cameras, the camera director's
// states, camera paths and animations, the rival logo, and the garage and
// parking area cameras. See docs/native-code.md.
//
// The camera cuts (game/camera_cuts.h) are reported here where the views
// switch: the chase camera's reset, a TV camera's zone or path change, the
// scripted camera's shot steps and picks, the garage camera's presets.
// CourseView::Draw keeps subtick/per_frame_logic.cpp's override, which calls
// the function here (camera_modes.h).

#include "game/camera_modes.h"

#include "base/float_convert.h"
#include "base/settings.h"
#include "debug/frame_state_diff.h"
#include "game/archive.h"
#include "game/c_runtime.h"
#include "game/camera_cuts.h"
#include "game/matrix_math.h"
#include "game/memory.h"
#include "game/model.h"
#include "game/vector_unit.h"
#include "game/vehicle.h"
#include "game/vehicle_accessors.h"
#include "game/xapi.h"
#include "game/course_scenery.h"
#include "game/game_modes.h"
#include "game/input.h"
#include "game/location_screen.h"
#include "game/mode_tick.h"
#include "game/physics.h"
#include "game/race_camera.h"
#include "game/race_hud.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/scene.h"
#include "game/scene_models.h"
#include "game/table_refs.h"
#include "game/car_makers.h"
#include "game/car_spec.h"
#include "game/data_tables.h"
#include "game/track_route.h"
#include "game/track_zones.h"
#include "game/vehicle.h"
#include "subtick/game_messages.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/cameras.h"
#include "game/career.h"
#include "hooks/texture_library.h"
#include "renderer/buffers.h"
#include "renderer/resource_hooks.h"
#include "subtick/per_frame_logic.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <random>
#include <unordered_map>

SBX_SETTING_BOOL(replay_filters, false, "Game", "ITC",
                 "Replays and the attract race: each TV camera shot takes a random look "
                 "(none, black and white, bright or sepia).");
SBX_SETTING_BOOL(speed_camera_shake, false, "Game", "ITC",
                 "The chase camera shakes a little above 150 km/h, strongest at 250.");

namespace {
using game::TvCameraTrack;
using game::CameraTargetTrack;
using game::ScriptedPreviousCamera;
using game::ScriptedNextCamera;
using game::TheCameraAnimations;

namespace track_route = game::track_route;
using game::AnimChannel;
using game::AnimObject;
using game::AnimView;
using game::Buffer28;
using game::CameraAnimation;
using game::CameraAnimations;
using game::CurveKey;
using game::FadeCue;
using game::FixedList;
using game::PathFile;
using game::PathKey;
using game::PathPoint;
using game::PathRecord;
using game::PathValue;
using game::PathVector;
using game::RaceData;
using game::RaceModeMember;
using game::MovieTexture;
using game::RivalLogo;
using game::XPRHolder;
using game::RouteRange;
using game::Matrix;
using game::Vector;
using game::Viewport;
using game::Viewports;
using game::ZoneList;
using guest::AddressOf;
using guest::f32_be;
using guest::At;
using guest::Guest;
using guest::i16_be;
using guest::i32_be;
using guest::u32_be;


#define SBX_CAMERA_MODES_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                \
  Guest g(ctx, base);

// Flush-to-zero off for scalar float steps, as the recompiled code sets it.
void Scalar(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// --- Game constants (read-only data) ---

constexpr float kOne = 1.0f;                // 0x82000A20
constexpr float kZero = 0.0f;               // 0x82000A24
constexpr float kMinusOne = -1.0f;          // 0x82001BD8
constexpr float kHermiteThree = 3.0f;       // 0x820021A4
constexpr float kPathValueScale = 12.5f;    // 0x820027EC: path key value units.
constexpr float kNearClip = 0.75f;          // 0x82002934
constexpr float kFarClip = 5000.0f;         // 0x82001FA4: main view.
constexpr float kHalf = 0.5f;               // 0x82001BDC
constexpr float kQuarterTurn = 1.5707964f;  // 0x82001F8C
constexpr float kTwo = 2.0f;                // 0x820021A8
constexpr float kDegreesToRadians = 0.017453292f;  // 0x82002920
constexpr float kTwoPi = 6.2831855f;        // 0x82001F80
constexpr float kInverseTwoPi = 0.15915494f;  // 0x82001F7C
constexpr float kPi = 3.1415927f;           // Built in ZoomFromFov (0x40490FDB).
constexpr float kFilmScale = 25.4f;         // 0x82002CEC: inches to millimeters.
constexpr float kLensZoom = 240.0f;         // 0x82002C10: zoom = this / tan(half angle).
// Camera animation blend ease (sub_8214F200).
constexpr float kEaseOut = 2.994395f;       // 0x820091F0
constexpr float kEaseIn = 0.0052359868f;    // 0x820091EC

// --- Globals (writable data, live in guest memory) ---

constexpr uint32_t kAnimGlobalA = 0x826B7460;  // CameraAnims::SetGlobals.
constexpr uint32_t kAnimGlobalB = 0x826B7464;
constexpr uint32_t kAnimGlobalZero = 0x826B7468;
constexpr uint32_t kAnimGlobalFloat = 0x826B746C;
constexpr uint32_t kAnimGlobalC = 0x826B7470;
// The blend's names for them.
constexpr uint32_t kBlendFrom = kAnimGlobalA;
constexpr uint32_t kBlendTo = kAnimGlobalB;
constexpr uint32_t kBlendTime = kAnimGlobalZero;
constexpr uint32_t kBlendLength = kAnimGlobalFloat;
constexpr uint32_t kBlendAnimation = kAnimGlobalC;

// [0x826AA884] picks an ActionMapperEntry at 0x826AA860; a disabled one has no buttons.
constexpr uint32_t kPads = 0x826AA860;
constexpr uint32_t kPadIndex = 0x826AA884;
constexpr uint32_t kPadNoButtons = 1;
constexpr uint32_t kPadButtonSlot = 12;    // Device vtable slot: button down (a byte).
constexpr uint32_t kButtonNextCamera = 164;
constexpr uint32_t kButtonPreviousCamera = 163;
// RaceData::camera_flags
constexpr uint32_t kScriptedDone = 0x1;

constexpr uint32_t kDirectorState3 = 3;

// The race camera's modes (Viewport::mode, RaceModeMember::camera_mode).
constexpr uint32_t kModeChase = 0;
constexpr uint32_t kModeCockpit = 1;
constexpr uint32_t kModeHood = 2;
constexpr uint32_t kModeIntro = 3;
constexpr uint32_t kModeTv = 4;
constexpr uint32_t kModeScripted = 5;

// RaceData::play_mode
constexpr uint32_t kPlayMode2 = 2;
constexpr uint32_t kPlayMode3 = 3;
// Courses 8 to 10 have no race-start view.
constexpr int32_t kSecondCourseFirst = 8;
constexpr int32_t kSecondCourseLast = 10;

// SaveOptions::camera_view
constexpr uint32_t kSavedHood = 0;
constexpr uint32_t kSavedCockpit = 1;
constexpr uint32_t kSavedChase = 2;

// A racer entry's +3924 for player 2.
constexpr uint32_t kSecondPlayerEntry = 2;

// The chase camera's starting angle (+372).
constexpr uint32_t kChaseStartAngle = 2;

// Archive load callbacks.
constexpr uint32_t kCameraAnimsOnLoaded = 0x8214EEF8;
constexpr uint32_t kCameraPathOnLoaded = 0x82150708;
// The camera path buffer's vtable (CameraPath::~CameraPath in slot 0).
constexpr uint32_t kPathBufferVtable = 0x820092D0;
// Buffer28::state values.
constexpr uint32_t kBufferEmpty = 0;
constexpr uint32_t kBufferAsked = 1;
constexpr uint32_t kBufferLoading = 2;
constexpr uint32_t kBufferLoaded = 3;

constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kPageReadWrite = 4;
constexpr uint32_t kMemRelease = 0x8000;

Viewports* GetViewports() { return At<Viewports>(*At<u32_be>(game::kViewports)); }
RaceData* GetRaceData() { return At<RaceData>(*At<u32_be>(game::kRaceData)); }
// A camera with no car reads guest memory at 0 as the game does, so this
// never returns a host null pointer.
game::Vehicle* VehicleAt(uint32_t address) {
  return reinterpret_cast<game::Vehicle*>(guest::Host(address));
}

// --- Recompiled functions ---

uint32_t VirtualAlloc(Guest& g, uint32_t size) {
  return game::memory::AllocateVirtual(g, 0u, size, kMemCommit, kPageReadWrite);
}
void VirtualFree(Guest& g, uint32_t address) { game::memory::FreeVirtual(g, address, 0u, kMemRelease); }
uint32_t AssetSize(Guest& g, uint32_t asset) { return game::ArchiveAssetSize(asset); }
// Archive::Load: calls `callback(serial, data, size, context)` on the loader
// thread. Returns the request's serial.
uint32_t ArchiveLoad(Guest& g, uint32_t asset, uint32_t buffer, uint32_t callback,
                     uint32_t context) {
  return game::ArchiveLoad(g, asset, buffer, callback, context, 0u, 0u);
}
void Memcpy(Guest& g, uint32_t to, uint32_t from, uint32_t size) {
  renderer::Memcpy(g, to, from, size);
}
// CRT atan and tan.
double Atan(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.ctx.f1.f64 = game::crt::ArcTan(g, g.ctx.f1.f64);
  Scalar(g);
  return g.ctx.f1.f64;
}
double Tan(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.ctx.f1.f64 = game::crt::Tan(g, g.ctx.f1.f64);
  Scalar(g);
  return g.ctx.f1.f64;
}

// --- Matrices and the camera target ---

// Stored at the address aligned down to 16 bytes, as the game's vector stores do.
void StoreIdentity(uint32_t address) {
  Matrix* m = At<Matrix>(address & ~0xFu);
  m->right = Vector{kOne, kZero, kZero, kZero};
  m->up = Vector{kZero, kOne, kZero, kZero};
  m->forward = Vector{kZero, kZero, kOne, kZero};
  m->position = Vector{kZero, kZero, kZero, kOne};
}

// Matrix::FromRows3 (sub_820AB5A8)
void MatrixFromRows3(Matrix* out, const Vector& right, const Vector& up, const Vector& forward) {
  StoreIdentity(AddressOf(out));
  out->right = right;
  out->up = up;
  out->forward = forward;
}

// Matrix::FromQuat (sub_82150BA0): length squared from the vector unit's dot.
void MatrixFromQuat(Guest& g, Matrix* out, const Vector& q) {
  const float x = q.x, y = q.y, z = q.z, w = q.w;
  g.ctx.fpscr.enableFlushModeUnconditional();
  const simde__m128 v = simde_mm_set_ps(x, y, z, w);  // The vector unit's lanes.
  const float dot = simde_mm_cvtss_f32(simde_mm_dp_ps(v, v, 0xFF));
  g.ctx.fpscr.disableFlushModeUnconditional();
  out->right.w = kZero;
  out->up.w = kZero;
  out->forward.w = kZero;
  out->position = Vector{kZero, kZero, kZero, kOne};
  const float scale = kTwo / dot;
  const float z2 = z * scale, y2 = y * scale, x2 = x * scale;
  const float zz = z * z2, yy = y * y2, xx = x * x2;
  const float wy = w * y2, wx = w * x2, xy = y2 * x, wz = w * z2, xz = z2 * x, yz = z2 * y;
  out->right.y = xy + wz;
  out->up.x = xy - wz;
  out->up.z = yz + wx;
  out->forward.x = xz + wy;
  out->forward.y = yz - wx;
  out->right.x = kOne - (zz + yy);
  out->right.z = xz - wy;
  out->up.y = kOne - (zz + xx);
  out->forward.z = kOne - (yy + xx);
}

// CameraAnim::Matrix (sub_8214EC00): turns after a quarter turn about y, then
// the position.
void AnimObjectMatrix(Guest& g, const AnimObject* object, Matrix* out, uint32_t frame_index) {
  constexpr uint32_t kFrameBytes = 304;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  Matrix* step = At<Matrix>(frame.Local(80));
  Matrix* turns = At<Matrix>(frame.Local(144));
  StoreIdentity(AddressOf(step));
  Memcpy(g, AddressOf(out), AddressOf(step), uint32_t(sizeof(Matrix)));
  Scalar(g);
  float x = kZero, y = kZero, z = kZero, turn_x = kZero, turn_y = kZero, turn_z = kZero;
  for (uint32_t i = 0; i < object->channel_count; i++) {
    const AnimChannel* channel = object->channels[i];
    switch (uint32_t(channel->kind)) {
      case AnimChannel::kX: x = channel->At(frame_index); break;
      case AnimChannel::kY: y = channel->At(frame_index); break;
      case AnimChannel::kZ: z = -channel->At(frame_index); break;
      case AnimChannel::kTurnX: turn_x = channel->At(frame_index); break;
      case AnimChannel::kTurnY: turn_y = channel->At(frame_index); break;
      case AnimChannel::kTurnZ: turn_z = -channel->At(frame_index); break;
      default: break;
    }
  }
  StoreIdentity(AddressOf(step));
  *turns = *step;
  auto turn = [&](void (*rotate)(Matrix*, double), float radians) {
    Scalar(g);
    rotate(step, double(radians));
    game::MatrixMultiply(g, turns, turns, step);  // Matrix::Multiply
    Scalar(g);
  };
  turn(game::MatrixRotationY, kQuarterTurn);
  turn(game::MatrixRotationX, -turn_x * kDegreesToRadians);
  turn(game::MatrixRotationY, -turn_y * kDegreesToRadians);
  turn(game::MatrixRotationZ, -turn_z * kDegreesToRadians);
  game::MatrixMultiply(g, out, out, turns);  // Matrix::Multiply
  Scalar(g);
  out->position.x = x;
  out->position.y = y;
  out->position.z = z;
}

// --- Camera paths (TV cameras) ---

// CameraPath::FixValue
void FixValue(PathValue& value, uint32_t curves) {
  if (value.kind == PathValue::kCurveIndex) {
    value.kind = PathValue::kCurve;
    value.value = curves + uint32_t(sizeof(CurveKey)) * value.value;
  }
}

// CameraPath::FixTriple (sub_820ABE20).
void FixVector(PathVector& vector, uint32_t curves) {
  FixValue(vector.x, curves);
  FixValue(vector.y, curves);
  FixValue(vector.z, curves);
}

// CameraPath::FixGroup (sub_820ABE90).
void FixPoint(PathPoint& point, uint32_t curves) {
  FixVector(point.position, curves);
  FixVector(point.route_offset, curves);
  FixValue(point.route_weight, curves);
  FixVector(point.unknown_56, curves);
  FixValue(point.unknown_80, curves);
  FixValue(point.unknown_88, curves);
}

// CameraPath::FixKey (sub_820ABF38).
void FixKey(PathKey& key, uint32_t curves) {
  FixValue(key.fov, curves);
  FixValue(key.zoom, curves);
  FixPoint(key.eye, curves);
  FixPoint(key.target, curves);
}

// CameraPath::FixKeys (sub_820ABFB8)
void FixKeys(PathRecord& path, uint32_t keys, uint32_t curves) {
  path.keys = keys + uint32_t(sizeof(PathKey)) * path.keys;
  for (uint32_t i = 0; i < path.key_count; i++) {
    FixKey(*guest::Element<PathKey>(path.keys, i), curves);
  }
}

// CameraPath::OnLoaded (sub_82150708): archive callback.
void PathOnLoaded(PathFile* file, Buffer28* buffer) {
  const uint32_t paths = AddressOf(file->paths);
  const uint32_t keys = paths + uint32_t(sizeof(PathRecord)) * file->path_count;
  const uint32_t curves = keys + uint32_t(sizeof(PathKey)) * file->key_count;
  for (uint32_t i = 0; i < file->path_count; i++) {
    FixKeys(*guest::Element<PathRecord>(paths, i), keys, curves);
  }
  buffer->first_path = paths;
  buffer->unknown_24 = kBufferLoaded;
  buffer->last_path = paths + uint32_t(sizeof(PathRecord)) * file->path_count -
                      uint32_t(sizeof(PathRecord));
}

// Hermite::Basis (sub_82291488): a curve's time and value at once, t in 0..1.
struct HermitePoint {
  f32_be position[2];
  f32_be tangent[2];
};

float MulAdd(double a, double b, double c) { return float(std::fma(a, b, c)); }
float NegMulSub(double a, double b, double c) { return -float(std::fma(a, b, -c)); }
float MulSub(double a, double b, double c) { return float(std::fma(a, b, -c)); }

void HermiteBasis(f32_be out[2], const HermitePoint& from, const HermitePoint& to, double t) {
  // In the original's order of operations.
  const float t2 = float(t * t);
  const float t3 = float(double(t2) * t);
  const float arrive = float(double(float(double(NegMulSub(t, kTwo, kHermiteThree)) * t)) * t);
  const float three_t2 = t2 * kHermiteThree;
  const float leave_tangent = float(double(NegMulSub(t2, kTwo, t3)) + t);
  const float leave = MulSub(t3, kTwo, three_t2) + kOne;
  const float arrive_tangent = t3 - t2;

  float x = from.tangent[0] * leave_tangent;
  x = MulAdd(to.tangent[0], arrive_tangent, x);
  x = MulAdd(from.position[0], leave, x);
  x = MulAdd(to.position[0], arrive, x);
  out[0] = x;

  float y = to.tangent[1] * arrive_tangent;
  y = MulAdd(to.position[1], arrive, y);
  y = MulAdd(from.tangent[1], leave_tangent, y);
  y = MulAdd(from.position[1], leave, y);
  out[1] = y;
}

// Curve::Evaluate's 144-byte frame: the cubic's two points and its answer.
struct CurveEvaluateFrame {
  uint8_t linkage[80];
  f32_be out[2];
  uint8_t unknown_88[8];
  HermitePoint leave;
  HermitePoint arrive;
  uint8_t unknown_128[16];
};
GUEST_OFFSET(CurveEvaluateFrame, out, 80);
GUEST_OFFSET(CurveEvaluateFrame, leave, 96);
GUEST_OFFSET(CurveEvaluateFrame, arrive, 112);
GUEST_SIZE(CurveEvaluateFrame, 144);

// Curve::Evaluate (sub_820AC018): t is 0..1 over the end key's time. A key
// of no known kind (the end key) gives the frame's answer word as it is: a
// stack word the original doesn't write on that path.
float CurveEvaluate(Guest& g, const CurveKey* curve, double t) {
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(CurveEvaluateFrame)));
  CurveEvaluateFrame* frame = At<CurveEvaluateFrame>(stack.Local(0));
  const CurveKey* end = curve + 1;
  while (end->kind != CurveKey::kEnd) {
    end++;
  }
  const float time = float(double(float(end->time)) * t);
  const CurveKey* from = curve;
  const CurveKey* to = curve + 1;
  while (to->time < time) {
    from++;
    to++;
  }
  const uint32_t kind = from->kind;
  if (kind == CurveKey::kHold) {
    return from->leave_value;
  }
  if (kind == CurveKey::kLinear) {
    const float along = (time - from->time) / (to->time - from->time);
    return MulAdd(kOne - along, from->leave_value, to->value * along);
  }
  if (kind != CurveKey::kCubic) {
    return frame->out[0];
  }
  const float span = to->time - from->time;
  frame->leave = HermitePoint{{from->time, from->leave_value}, {span, from->tangent_out * span}};
  frame->arrive = HermitePoint{{to->time, to->value}, {span, to->tangent_in * span}};
  HermiteBasis(frame->out, frame->leave, frame->arrive, double((time - from->time) / span));
  return frame->out[1];
}

// Key::Value (sub_820AC130)
float PathValueAt(Guest& g, const PathValue& value, double t) {
  guest::StackFrame frame(g.ctx, 96);  // Key::Value's, so Curve::Evaluate's frame sits as it did.
  float result;
  if (value.kind == PathValue::kConstant) {
    result = value.Constant();
  } else if (value.kind == PathValue::kCurve) {
    result = CurveEvaluate(g, At<CurveKey>(value.value), t);
  } else {
    result = kZero;
  }
  Scalar(g);
  return result * kPathValueScale;
}

// Key::Vec3 (sub_820AC188)
void PathVectorAt(Guest& g, const PathVector& vector, Vector* out, double t) {
  constexpr uint32_t kFrameBytes = 112;  // Key::Vec3's.
  guest::StackFrame frame(g.ctx, kFrameBytes);
  out->x = PathValueAt(g, vector.x, t);
  out->y = PathValueAt(g, vector.y, t);
  out->z = PathValueAt(g, vector.z, t);
  out->w = kOne;
}

// --- Camera path buffers (Buffer28) ---

// CameraPath::Load (sub_82150CE8)
void PathLoad(Guest& g, Buffer28* buffer, uint32_t asset) {
  buffer->unknown_24 = kBufferAsked;
  const uint32_t size = AssetSize(g, asset);
  buffer->block = VirtualAlloc(g, size);
  // The loading state is set after the call; OnLoaded sets loaded.
  game::ArchiveCallbackHold hold;
  buffer->unknown_16 = int32_t(ArchiveLoad(g, asset, buffer->block, kCameraPathOnLoaded,
                                       AddressOf(buffer)));
  buffer->unknown_24 = kBufferLoading;
}

// CameraPath::Request (sub_82150ED0): skips a buffer mid-load.
void PathRequest(Guest& g, Buffer28* buffer, int32_t zone) {
  if (zone == -1) {
    return;
  }
  if (buffer->unknown_24 != kBufferEmpty && buffer->unknown_24 != kBufferLoaded) {
    return;
  }
  const uint32_t asset = At<game::TvZoneRecord>(*guest::Element<u32_be>(game::kTvZones, uint32_t(zone)))->path_asset;
  Buffer28Free(g, buffer);
  game::Buffer28Reset(g, buffer);  // Buffer28::Reset
  buffer->unknown_12 = zone;
  PathLoad(g, buffer, asset);
}

// --- Route ranges (TV camera zones) ---

const game::track_route::Section* RouteSection(uint32_t sections, int32_t number) {
  return *guest::Element<guest::ptr<game::track_route::Section>>(sections, uint16_t(number));
}

// RouteRange::Advance (sub_820FE420): takes the range's forks, stops at its
// end section.
game::RoutePoint RangeAdvance(RouteRange* range, int32_t distance) {
  using Section = game::track_route::Section;
  int32_t section = range->start.section;
  const int32_t end = range->end.section;
  if (end != section) {
    const uint32_t sections = At<game::track_route::Route>(game::track_route::kRoute)->file->sections.address;
    do {
      const Section* here = RouteSection(sections, section);
      const int32_t length = here->slice_count;
      if (distance < length) {
        break;
      }
      distance -= length;
      int forward = 0;
      for (int link = Section::kForward; link < Section::kForward + 3; link++) {
        if (uint16_t(int16_t(here->links[link].section)) != 0xFFFF) {
          forward++;
        }
      }
      if (forward == 1) {
        for (int link = Section::kForward; link < Section::kForward + 3; link++) {
          if (uint16_t(int16_t(here->links[link].section)) != 0xFFFF) {
            section = here->links[link].section;
            break;
          }
        }
      } else if (forward > 1) {
        int32_t previous = -1;
        for (int link = Section::kForward; link < Section::kForward + 3; link++) {
          if (section == previous) {
            break;
          }
          previous = here->links[link].section;
          if (range->forks.Contains(previous)) {
            section = previous;
          }
        }
      }
    } while (end != section);
  }
  game::RoutePoint out;
  out.section = int16_t(section);
  out.slice = int16_t(distance);
  return out;
}

// The slices counted along a range's path by the last RouteRange::Test.
constexpr uint32_t kSlicesCounted = 0x825F31FC;

// RouteRange::CameraAt (sub_820FE6B8): -1 off the range.
int32_t RangeCameraAt(Guest& g, RouteRange* range, uint32_t place) {
  const uint32_t state = range->state;
  range->state = RouteRange::kNotOnIt;
  int32_t slice = -1;
  if ((game::RouteRangeTest(range, *At<game::RoutePoint>(place))) == RouteRange::kOnIt) {  // RouteRange::Test
    slice = *At<i32_be>(kSlicesCounted);
  }
  range->state = state;
  return slice;
}

// --- Camera animations (scripted camera) ---

// CameraAnimBlock::Free (sub_8214E660)
void ChannelFree(Guest& g, AnimChannel* channel) {
  if (channel->frames != 0) {
    VirtualFree(g, channel->frames);
  }
  channel->frames = 0;
}

// CameraAnim::Free (sub_8214E708)
void ObjectFree(Guest& g, AnimObject* object) {
  while (object->channel_count != 0) {
    object->channel_count -= 1;
    AnimChannel* channel = object->channels[object->channel_count];
    ChannelFree(g, channel);
    VirtualFree(g, AddressOf(channel));
  }
}

// CameraAnims::Find (sub_8214E970)
CameraAnimation* FindAnimation(uint32_t asset) {
  CameraAnimations* all = TheCameraAnimations();
  for (uint32_t i = 0; i < all->count; i++) {
    if (all->animations[i].asset == asset) {
      return &all->animations[i];
    }
  }
  return nullptr;
}

// CameraAnim::EvalTarget (sub_8214EB50)
void EvalTarget(const AnimObject* object, Vector* out, uint32_t frame) {
  float x = kZero, y = kZero, z = kZero;
  for (uint32_t i = 0; i < object->channel_count; i++) {
    const AnimChannel* channel = object->channels[i];
    switch (uint32_t(channel->kind)) {
      case AnimChannel::kX: x = channel->At(frame); break;
      case AnimChannel::kY: y = channel->At(frame); break;
      case AnimChannel::kZ: z = -channel->At(frame); break;
      default: break;
    }
  }
  out->x = x;
  out->y = y;
  out->z = z;
  out->w = kOne;
}

// Not inlined so 0 / 0 (a camera without a lens) gives the hardware's NaN,
// as the recompiled code does.
[[gnu::noinline]] float Divide(float a, float b) { return a / b; }

// CameraAnim::EvalCamera (sub_8214E9C0): film height in inches, focal length
// in millimeters.
void EvalCamera(Guest& g, const AnimObject* object, AnimView* out, uint32_t frame) {
  float x = kZero, y = kZero, z = kZero, roll = kZero;
  float film_height = kZero, focal_length = kZero;
  for (uint32_t i = 0; i < object->channel_count; i++) {
    const AnimChannel* channel = object->channels[i];
    switch (uint32_t(channel->kind)) {
      case AnimChannel::kX: x = channel->At(frame); break;
      case AnimChannel::kY: y = channel->At(frame); break;
      case AnimChannel::kZ: z = -channel->At(frame); break;
      case AnimChannel::kFilmHeight: film_height = channel->At(frame); break;
      case AnimChannel::kFocalLength: focal_length = channel->At(frame); break;
      case AnimChannel::kRoll: roll = -channel->At(frame); break;
      default: break;
    }
  }
  const float tangent = Divide(focal_length * kFilmScale, film_height * kTwo);
  const float half_angle = float(Atan(g, double(tangent)));
  const float zoom_tangent = float(Tan(g, double((half_angle * kTwo) * kHalf)));
  out->eye = Vector{x, y, z, kOne};
  out->roll = roll;
  out->zoom = kLensZoom / zoom_tangent;
}

// CameraAnims::Evaluate (sub_8214EFE0): false if not loaded.
bool EvaluateAnimation(Guest& g, AnimView* out, uint32_t asset, uint32_t frame) {
  CameraAnimation* animation = FindAnimation(asset);
  if (animation == nullptr) {
    return false;
  }
  for (uint32_t i = 0; i < animation->object_count; i++) {
    const AnimObject* object = animation->objects[i];
    if (object->kind == AnimObject::kEnd) {
      break;
    }
    if (object->kind == AnimObject::kCamera) {
      EvalCamera(g, object, out, frame);
    }
    if (object->kind == AnimObject::kTarget) {
      EvalTarget(object, &out->target, frame);
    }
  }
  return true;
}

// CameraAnims::ObjectMatrix (sub_8214F090): the first transform object; false
// if not loaded.
bool AnimationMatrix(Guest& g, uint32_t out, uint32_t asset, uint32_t frame) {
  CameraAnimation* animation = FindAnimation(asset);
  if (animation == nullptr) {
    return false;
  }
  for (uint32_t i = 0; i < animation->object_count; i++) {
    const AnimObject* object = animation->objects[i];
    if (object->kind == AnimObject::kEnd) {
      break;
    }
    if (object->kind == AnimObject::kTransform) {
      AnimObjectMatrix(g, object, At<Matrix>(out), frame);
      break;
    }
  }
  return true;
}

// sub_8214F200 (front end): eased blend between two animation frames set by
// CameraAnims::SetGlobals; true once the time reaches the length. A frame
// without a target object keeps whatever the stack held, as the original.
float Ease(float s) {
  const float rest = kOne - s;
  const float tail = float(double(s * kEaseIn) * rest) * rest;
  return MulAdd(MulAdd(rest, kEaseOut, s) * s, s, tail);
}
float Blend(float from, float to, float e) { return MulAdd(kOne - e, from, e * to); }

bool BlendAnimationFrames(Guest& g, AnimView* out) {
  constexpr uint32_t kFrameBytes = 208;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  AnimView* to = At<AnimView>(frame.Local(80));
  AnimView* from = At<AnimView>(frame.Local(128));
  from->target.w = kOne;
  from->eye.w = kOne;
  to->target.w = kOne;
  to->eye.w = kOne;
  const uint32_t asset = *At<u32_be>(kBlendAnimation);
  EvaluateAnimation(g, from, asset, *At<u32_be>(kBlendFrom));
  EvaluateAnimation(g, to, *At<u32_be>(kBlendAnimation), *At<u32_be>(kBlendTo));
  Scalar(g);
  f32_be& time = *At<f32_be>(kBlendTime);
  const float e = Ease(time / *At<f32_be>(kBlendLength));
  out->target.x = Blend(from->target.x, to->target.x, e);
  out->eye.x = Blend(from->eye.x, to->eye.x, e);
  out->target.y = Blend(from->target.y, to->target.y, e);
  out->eye.y = Blend(from->eye.y, to->eye.y, e);
  out->target.z = Blend(from->target.z, to->target.z, e);
  out->target.w = kOne;
  out->eye.w = kOne;
  out->roll = to->roll;
  out->zoom = to->zoom;
  out->eye.z = Blend(from->eye.z, to->eye.z, e);
  const float next = time + kOne;
  time = next;
  return !(next < *At<f32_be>(kBlendLength));
}

// CameraAnims::Duration (sub_8214F118)
float AnimationDuration(uint32_t asset) {
  const CameraAnimation* animation = FindAnimation(asset);
  if (animation == nullptr) {
    return kZero;  // The original reads a count at guest address 260 here.
  }
  for (uint32_t i = 0; i < animation->object_count; i++) {
    const AnimObject* object = animation->objects[i];
    if (object->kind == AnimObject::kEnd) {
      break;
    }
    if (object->kind == AnimObject::kTransform || object->kind == AnimObject::kCamera) {
      return object->channels[0]->duration;
    }
  }
  return kZero;
}

// CameraAnims::Load (sub_8214F190): returns the serial.
uint32_t AnimationLoad(Guest& g, uint32_t asset) {
  const uint32_t size = AssetSize(g, asset);
  const uint32_t record = VirtualAlloc(g, 4);
  const uint32_t buffer = VirtualAlloc(g, size);
  *At<u32_be>(record) = asset;
  return ArchiveLoad(g, asset, buffer, kCameraAnimsOnLoaded, record);
}

// CameraAnims::FreeAll (sub_8214EE58): each entry is copied to the stack
// first, as the game does.
void FreeAllAnimations(Guest& g) {
  constexpr uint32_t kFrameBytes = 384;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  const uint32_t copy_address = frame.Local(80);
  CameraAnimations* all = TheCameraAnimations();
  for (uint32_t count = all->count; count != 0; count = all->count) {
    count -= 1;
    all->count = count;
    Memcpy(g, copy_address, AddressOf(&all->animations[count]), uint32_t(sizeof(CameraAnimation)));
    CameraAnimation* copy = At<CameraAnimation>(copy_address);
    while (copy->object_count != 0) {
      copy->object_count -= 1;
      AnimObject* object = copy->objects[copy->object_count];
      ObjectFree(g, object);
      VirtualFree(g, AddressOf(object));
    }
  }
}

// CameraAnim::ParseObject (sub_8214E770)
uint32_t ParseObject(Guest& g, const AnimObject* file_object) {
  AnimObject* object = At<AnimObject>(VirtualAlloc(g, uint32_t(sizeof(AnimObject))));
  Scalar(g);
  object->kind = 0;
  object->header_size = 0;
  object->unknown_8 = 0;
  object->file_channels = 0;
  std::memset(object->unknown_48, 0, sizeof(object->unknown_48));
  object->channel_count = 0;
  object->kind = file_object->kind;
  object->header_size = file_object->header_size;
  object->unknown_8 = file_object->unknown_8;
  object->file_channels = file_object->file_channels;
  for (int i = 0; i < 6; i++) {
    object->unknown_16[i] = file_object->unknown_16[i];
  }
  object->unknown_40 = file_object->unknown_40;
  object->unknown_44 = file_object->unknown_44;
  uint32_t from = AddressOf(file_object) + file_object->header_size;
  for (uint32_t i = 0; i < object->file_channels; i++) {
    const AnimChannel* file_channel = At<AnimChannel>(from);
    AnimChannel* channel = At<AnimChannel>(VirtualAlloc(g, uint32_t(sizeof(AnimChannel))));
    Scalar(g);
    std::memset(channel, 0, sizeof(AnimChannel));
    channel->kind = file_channel->kind;
    channel->header_size = file_channel->header_size;
    channel->data_size = file_channel->data_size;
    channel->unknown_12 = file_channel->unknown_12;
    channel->duration = file_channel->duration;
    channel->frames = VirtualAlloc(g, channel->data_size);
    game::xapi::FillMemory(channel->frames, 0u, uint32_t(channel->data_size));  // XMemSet
    game::xapi::CopyMemory(g, channel->frames, from + file_channel->header_size,
           uint32_t(channel->data_size));  // XMemCpy
    object->channels[object->channel_count] = channel;
    object->channel_count += 1;
    from = from + file_channel->header_size + file_channel->data_size;
  }
  return AddressOf(object);
}

// CameraAnims::OnLoaded's 672-byte frame: the record it adds, and the
// objects' list with its count, built apart and copied into the record.
struct AnimationLoadFrame {
  uint8_t linkage[80];
  CameraAnimation animation;
  uint8_t unknown_344[8];
  game::ptr<AnimObject> objects[CameraAnimation::kObjects];
  u32_be object_count;
  uint8_t unknown_612[60];
};
GUEST_OFFSET(AnimationLoadFrame, animation, 80);
GUEST_OFFSET(AnimationLoadFrame, objects, 352);
GUEST_OFFSET(AnimationLoadFrame, object_count, 608);
GUEST_SIZE(AnimationLoadFrame, 672);

// CameraAnims::OnLoaded (0x8214EEF8): archive callback for CameraAnims::Load.
// The list's slots past the count are the frame's, copied unwritten as the
// original copies them; readers stop at the count.
void AnimationOnLoaded(Guest& g, uint32_t data, uint32_t record) {
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(AnimationLoadFrame)));
  AnimationLoadFrame* frame = At<AnimationLoadFrame>(stack.Local(0));
  frame->animation.asset = 0;
  frame->animation.object_count = 0;
  const uint32_t asset = *At<u32_be>(record);
  uint32_t address = data;
  uint32_t count = 0;
  for (;;) {
    const AnimObject* object = At<AnimObject>(address);
    frame->objects[count] = At<AnimObject>(ParseObject(g, object));
    count += 1;
    frame->object_count = count;
    // Too many objects are cut here; the original writes past its frame.
    if (object->kind == AnimObject::kEnd || count == uint32_t(CameraAnimation::kObjects)) {
      break;
    }
    address += object->unknown_8 + object->header_size;
  }
  frame->animation.asset = asset;
  // The objects and the count after them, as one copy.
  Memcpy(g, AddressOf(&frame->animation.objects), AddressOf(&frame->objects),
         uint32_t(sizeof(frame->objects) + sizeof(frame->object_count)));
  CameraAnimations* all = TheCameraAnimations();
  const uint32_t index = all->count;
  all->count = index + 1;
  Memcpy(g, AddressOf(&all->animations[index]), AddressOf(&frame->animation),
         uint32_t(sizeof(CameraAnimation)));
  VirtualFree(g, record);
  VirtualFree(g, data);
}

void PathEvaluate(Guest& g, const PathKey* key, game::ViewportView* view, RouteRange* range,
                  const game::PathAnchor* anchor, double t);
float SliceFraction(Guest& g, const game::track_route::Place* place, const Vector* point);

// Either direction; the last slice is excluded.
bool PathCovers(const PathRecord& path, uint32_t slice) {
  return (path.first_slice <= slice && slice < path.last_slice) ||
         (slice <= path.first_slice && path.last_slice < slice);
}

const PathRecord* PathCovering(const Buffer28& buffer, uint32_t slice) {
  uint32_t at = buffer.first_path;
  do {
    if (PathCovers(*At<PathRecord>(at), slice)) {
      return At<PathRecord>(at);
    }
    at += uint32_t(sizeof(PathRecord));
  } while (at <= buffer.last_path);
  return nullptr;
}

// As TvCamera::Step does: every free buffer not holding `held` gets it.
void RequestInFreeBuffers(Guest& g, game::Member13360* tv, int32_t zone, int32_t held) {
  for (Buffer28& buffer : tv->buffers) {
    if ((buffer.unknown_24 == kBufferEmpty || buffer.unknown_24 == kBufferLoaded) &&
        held != buffer.unknown_12) {
      PathRequest(g, &buffer, zone);
    }
  }
}

// The zone and path each TV camera last showed (by its address), so a change
// is reported as a cut. Buffers are reused, so a path's address alone doesn't
// tell zones apart.
struct TvShown {
  int32_t zone = -1;
  uint32_t path = 0;
};
std::unordered_map<uint32_t, TvShown> g_tv_shown;

// --replay_filters: each TV camera shot (replays and the attract race) takes
// a random look on the race's color filter (effect 2): none, black and white,
// a bright one or sepia. Visual only: a host generator, not the game's rand,
// so replays and races play the same. Look 0 puts the course's own values
// back (RaceScene::SetEffectParams set them).
constexpr uint32_t kRaceColorFilter = 2;      // PostEffects index (one view)
constexpr uint32_t kFilterColor = 8080;       // ColorFilter: color (3 floats)
constexpr uint32_t kFilterSettings = 8112;    // settings 0 and 1
struct FilterLook {
  float setting0, red, green, blue, setting1;
};
constexpr FilterLook kFilterLooks[4] = {
    {0.0f, 1.0f, 1.0f, 1.0f, 0.0f},        // none (the course's own values instead)
    {0.45f, 1.0f, 1.0f, 1.0f, 1.0f},       // black and white
    {0.975f, 1.5f, 1.5f, 1.5f, 0.0f},      // bright
    {-0.15f, 1.3f, 0.645f, 0.5f, 0.5f},    // sepia
};
struct FilterSaved {
  uint32_t filter = 0;  // the effect the values were taken from
  float color[3] = {};
  float settings[2] = {};
  bool changed = false;  // a look other than the course's is on
};
FilterSaved g_filter_saved;

void SetFilterValues(uint32_t filter, const float color[3], float setting0, float setting1) {
  f32_be* c = At<f32_be>(filter + kFilterColor);
  f32_be* st = At<f32_be>(filter + kFilterSettings);
  c[0] = color[0];
  c[1] = color[1];
  c[2] = color[2];
  st[0] = setting0;
  st[1] = setting1;
}

// At a TV camera shot (`new_shot`) or each step: the look kept or picked.
void StepReplayFilter(Guest& g, bool new_shot) {
  const uint32_t filter = g.Call(sub_821325C0, kRaceColorFilter);  // PostEffects::Get
  if (filter == 0) {
    g_filter_saved = {};
    return;
  }
  FilterSaved& saved = g_filter_saved;
  if (saved.filter != filter) {
    saved = {};
    saved.filter = filter;
    const f32_be* c = At<f32_be>(filter + kFilterColor);
    const f32_be* st = At<f32_be>(filter + kFilterSettings);
    for (int i = 0; i < 3; i++) {
      saved.color[i] = c[i];
    }
    saved.settings[0] = st[0];
    saved.settings[1] = st[1];
  }
  const bool on = SBX_GET(replay_filters);
  if (!on || !new_shot) {
    if (!on && saved.changed) {
      SetFilterValues(filter, saved.color, saved.settings[0], saved.settings[1]);
      saved.changed = false;
    }
    return;
  }
  static std::minstd_rand random{std::random_device{}()};
  const uint32_t look = uint32_t(random() % 4);
  if (look == 0) {
    SetFilterValues(filter, saved.color, saved.settings[0], saved.settings[1]);
    saved.changed = false;
    return;
  }
  const FilterLook& l = kFilterLooks[look];
  const float color[3] = {l.red, l.green, l.blue};
  SetFilterValues(filter, color, l.setting0, l.setting1);
  saved.changed = true;
}

// TvCamera::Step (sub_821542E0): each tick. On a slice change, the path just
// past this one gives the viewport's next eye; with none, the zones beyond
// the section's links are requested.
void TvStep(Guest& g, game::Member13360* tv) {
  struct Frame {
    uint8_t linkage[80];
    track_route::Place place;
    uint8_t unknown_84[4];
    track_route::Place link_place;
    uint8_t unknown_92[4];
    game::ViewportView next_view;
    game::PathAnchor anchor;
    ZoneList zones;
  };
  static_assert(offsetof(Frame, next_view) == 96 && offsetof(Frame, anchor) == 176 &&
                offsetof(Frame, zones) == 256);
  guest::StackFrame stack(g.ctx, (uint32_t(sizeof(Frame)) + 15) & ~15u);
  Frame* frame = At<Frame>(stack.Local(0));
  game::CameraTarget* target = &tv->object.target;
  CameraTargetTrack(g, target, At<game::Vehicle>(tv->object.car));
  frame->place.section = int16_t(target->route_position.section);
  frame->place.slice = int16_t(target->route_position.slice);
  const uint32_t place = AddressOf(&frame->place);
  frame->anchor.position = target->position;
  Memcpy(g, AddressOf(&frame->anchor.rotation), AddressOf(&target->rotation), uint32_t(sizeof(Matrix)));

  // The zone in use is kept while listed.
  ZoneList& zones = frame->zones;
  zones.Reset();
  for (uint32_t i = 0; i < tv->zone_count; i++) {
    if ((game::RouteRangeUpdate(&tv->ranges[i], *At<game::RoutePoint>(place))) != 0) {  // RouteRange::Update
      zones.Insert(i32_be(int32_t(i)), uint32_t(int32_t(zones.count)));
    }
  }
  const int32_t listed = zones.count;
  if (listed == 0) {
    return;
  }
  int32_t zone = -1;
  if (listed > 1) {
    for (int32_t n = 0; n < listed; n++) {
      if (uint32_t(tv->zone) == uint32_t(*zones.ItemAtPosition(uint32_t(n)))) {
        zone = tv->zone;
        break;
      }
    }
  }
  if (zone == -1) {
    zone = *zones.ItemAtPosition(0);
  }
  tv->zone = zone;
  RouteRange* range = &tv->ranges[zone];
  const int32_t slice = RangeCameraAt(g, range, place);

  Buffer28* buffer = nullptr;
  for (Buffer28& b : tv->buffers) {
    if (b.unknown_12 == zone) {
      buffer = &b;
      break;
    }
  }
  if (buffer == nullptr) {
    RequestInFreeBuffers(g, tv, zone, tv->zone);
    return;
  }
  if (buffer->unknown_24 != kBufferLoaded) {
    return;
  }
  const PathRecord* path = PathCovering(*buffer, uint32_t(slice));
  if (path == nullptr) {
    return;
  }
  const uint32_t low = path->last_slice > path->first_slice ? path->first_slice : path->last_slice;
  const uint32_t high = path->last_slice > path->first_slice ? path->last_slice : path->first_slice;
  const float length = float(int32_t(high - low));
  const float into = SliceFraction(g, &frame->place, &target->position) / length;
  float t = into + float(uint32_t(slice) - low) / length;
  if (t < kZero) {
    t = kZero;
  } else if (t > kOne) {
    t = kOne;
  }
  TvShown& shown = g_tv_shown[AddressOf(tv)];
  const bool new_shot = shown.zone != zone || shown.path != AddressOf(path);
  if (shown.path != 0 && new_shot) {
    game::NoteCameraCut(game::CameraCut::kTvCamera);
  }
  StepReplayFilter(g, new_shot);
  shown.zone = zone;
  shown.path = AddressOf(path);
  PathEvaluate(g, At<PathKey>(path->keys), &tv->view, range, &frame->anchor, double(t));

  Viewport* viewport = At<Viewport>(tv->object.viewport);
  game::ViewportSetZoom(g, viewport, float(tv->view.fov));
  Scalar(g);
  viewport = At<Viewport>(tv->object.viewport);
  game::ViewportSetNearClip((viewport->unknown_1868 / viewport->unknown_1864) * tv->view.fov);
  game::ViewportSetRoll(At<Viewport>(tv->object.viewport), float(tv->view.roll));
  Scalar(g);
  At<Viewport>(tv->object.viewport)->eye = tv->view.eye;
  At<Viewport>(tv->object.viewport)->target = tv->view.target;
  viewport = At<Viewport>(tv->object.viewport);
  viewport->up = viewport->up_offset;
  At<Viewport>(tv->object.viewport)->reflection_center = target->position;

  // The coming camera.
  if (slice == tv->last_slice) {
    return;
  }
  if (slice > tv->last_slice) {
    tv->ahead_slice = (path->first_slice > path->last_slice ? path->first_slice : path->last_slice) + 1;
  } else if (slice < tv->last_slice) {
    tv->ahead_slice = (path->first_slice < path->last_slice ? path->first_slice : path->last_slice) - 1;
  }
  const PathRecord* ahead = PathCovering(*buffer, tv->ahead_slice);
  if (ahead != nullptr) {
    frame->next_view.eye.w = kOne;
    frame->next_view.target.w = kOne;
    frame->next_view.up.w = kOne;
    const double at_end = AddressOf(ahead) < AddressOf(path) ? double(kOne) : double(kZero);
    PathEvaluate(g, At<PathKey>(ahead->keys), &frame->next_view, range, &frame->anchor, at_end);
    At<Viewport>(tv->object.viewport)->next_eye = frame->next_view.eye;
    tv->last_slice = slice;
    return;
  }
  const track_route::Section* section =
      At<track_route::Route>(track_route::kRoute)->SectionAt(uint16_t(frame->place.section));
  for (const track_route::Place& link : section->links) {
    frame->link_place = link;
    if (link.section == -1) {
      continue;
    }
    int32_t beyond = -1;
    for (uint32_t i = 0; i < tv->zone_count; i++) {
      if ((game::RouteRangeTest(&tv->ranges[i], *(&frame->link_place))) == RouteRange::kOnIt) {  // RouteRange::Test
        beyond = int32_t(i);
        break;
      }
    }
    bool held = false;
    for (const Buffer28& b : tv->buffers) {
      if (b.unknown_12 == beyond) {
        held = true;
        break;
      }
    }
    if (!held) {
      RequestInFreeBuffers(g, tv, beyond, zone);
    }
  }
  At<Viewport>(tv->object.viewport)->next_eye = tv->view.eye;
  tv->last_slice = slice;
}

// --- The modes' lists ---

// List40::Link (sub_821512F0), List40::Insert (sub_821525B8)
void ZoneListInsert(ZoneList* list, int32_t zone, uint32_t position) {
  list->Insert(i32_be(zone), position);
}

// List16::Copy32 (sub_821523D8)
void CopyItem32(Guest& g, uint32_t out, FixedList<16, FadeCue>* list, uint32_t position) {
  Memcpy(g, out, AddressOf(list->ItemAtPosition(position)), 32);
}

// List16::Insert32, Insert608 (sub_82152450, sub_821524C0)
template <int N, typename T>
void InsertCopied(Guest& g, FixedList<N, T>* list, uint32_t item, uint32_t position) {
  list->Link(int16_t(position));
  Memcpy(g, AddressOf(list->ItemAtPosition(position)), item, uint32_t(sizeof(T)));
}

// --- The camera director (the race mode member's camera states) ---

// CameraDirector::Start (sub_82150840)
void DirectorStart(Guest& g, RaceModeMember* director) {
  game::ViewportsInit(g);  // Viewports::Init
  Viewports* viewports = GetViewports();
  Viewport* first = viewports->players[0];
  Viewport* second = viewports->players[1];
  for (Viewport* viewport : {first, second}) {
    game::ViewportUpdateEntries(g, viewport);  // Viewport::Update
    game::ViewportSetNearClip(kNearClip);
    game::ViewportSetZoom(g, viewport, kOne);
    viewport->views[0].unknown_72 = kFarClip;
  }
  director->followed_racer = 0;
  director->chase_camera.view_angle = kChaseStartAngle;
  director->followed_controller = 0;
  game::TheCameraAnimations()->count = 0;  // CameraAnims::Clear
}

// CameraDirector::ToView4 (sub_82150908): the TV cameras.
void DirectorToTv(Guest& g, RaceModeMember* director) {
  Viewports* viewports = GetViewports();
  viewports->players[0]->mode = kModeTv;
  if (GetViewports()->split_screen != 0) {
    GetViewports()->split_screen = 0;
    const uint32_t entry = AddressOf(game::RaceEntriesAt(&GetRaceData()->entries, -1));
    const bool second = At<game::RaceEntry>(entry)->unknown_3924 == kSecondPlayerEntry;
    director->followed_racer = second ? 1 : 0;
    director->followed_controller = 0;
  }
  director->saved_view = director->camera_mode;
}

// CameraDirector::ToView5 (sub_821509C0): the scripted camera.
void DirectorToScripted(RaceModeMember* director) {
  GetViewports()->players[0]->mode = kModeScripted;
  director->saved_view = director->camera_mode;
}

// CameraDirector::ToView3 (sub_821509E0): the race start's camera.
void DirectorToIntro() { GetViewports()->players[0]->mode = kModeIntro; }

// CameraDirector::SetState3 (sub_82151218).
void DirectorSetState3(RaceModeMember* director) { director->machine.state = kDirectorState3; }

// CameraDirector::ToView3IfCourse (sub_82151228)
void DirectorToIntroIfCourse(RaceModeMember* director) {
  const RaceData* race = GetRaceData();
  if (race->play_mode != game::RaceData::kPlayCareer) {
    return;
  }
  if (race->course >= kSecondCourseFirst && race->course <= kSecondCourseLast) {
    return;
  }
  GetViewports()->players[0]->mode = kModeIntro;
  if (director->camera_mode != kModeIntro) {
    director->saved_view = director->camera_mode;
  }
}

// CameraDirector::Release (sub_82151160): saves the player's view as the
// starting view.
void DirectorRelease(Guest& g, RaceModeMember* director) {
  FreeAllAnimations(g);
  game::SaveData* save = game::SaveDataOf(0);
  const uint32_t play_mode = GetRaceData()->play_mode;
  if (play_mode == game::RaceData::kPlayCareer || play_mode == kPlayMode2 || play_mode == kPlayMode3) {
    uint32_t view = director->camera_mode;
    if (view == kModeTv || view == kModeScripted) {
      view = director->saved_view;
    }
    if (view == kModeChase) {
      save->options.camera_view = kSavedChase;
    } else if (view == kModeCockpit) {
      save->options.camera_view = kSavedCockpit;
    } else if (view == kModeHood) {
      save->options.camera_view = kSavedHood;
    }
    director->start_view = view;
  }
  game::ViewportsRelease(g);  // Viewports::Release
}

// --- Scripted camera pieces ---

// FadeCue::Step (sub_82150798)
void FadeCueStep(Guest& g, FadeCue* cue) {
  if (cue->start == cue->frame) {
    const int32_t length = cue->end - cue->start;
    if (cue->kind == FadeCue::kFadeIn) {
      game::ScreenFadesFadeIn(length, cue->arguments[0], cue->arguments[1], cue->arguments[2], 0);
    } else if (cue->kind == FadeCue::kFadeOut) {
      game::ScreenFadesFadeOut(length, cue->arguments[0], cue->arguments[1], cue->arguments[2], 0);
    }
  }
  if (cue->hold == 0 && cue->end > cue->frame) {
    cue->frame += 1;
  }
}

// RivalLogo::Open (sub_8220F668), below: logo 0 also loads the rival's
// texture. Only a logo never opened since it was made opens.
struct LogoRecord {
  u32_be movie;
  u32_be name;
  u32_be asset;
};
GUEST_SIZE(LogoRecord, 12);
constexpr uint32_t kLogoRecords = 0x8200CA28;   // Read-only, per logo.
constexpr uint32_t kLogoTextures = 0x8200CB58;  // Read-only, per rival.
// ScriptedCamera::Step's return address after RivalLogo::Draw; the redraw
// between ticks calls it as from there.
constexpr uint32_t kRivalLogoDrawReturn = 0x82153BC8;

// --- Rival logo texture (XPRHolder) ---

constexpr uint32_t kMovieTable = 0x826B59AC;  // UI movies by key (writable).
constexpr uint32_t kXprArchiveBuffer = 0x82694E14;  // [it]: archive load buffer
constexpr uint32_t kXprOnLoaded = 0x8220F540;  // XPRHolder::OnLoaded

// XPRHolder::InitXpr (sub_8220F490): textures go to movie slots 3 and 4.
void InitXprHolder(XPRHolder* holder) {
  holder->unknown_0 = -1;
  game::XprConstruct(&holder->xpr);
  holder->flags = XPRHolder::kMade;
  holder->previous[0] = 0;
  holder->previous[1] = 0;
  holder->slots[0] = 3;
  holder->slots[1] = 4;
}

// XPRHolder::ReleaseXpr (sub_8220F4F0)
void ReleaseXprHolder(Guest& g, XPRHolder* holder) {
  holder->unknown_0 = -1;
  game::XprFree(g, &holder->xpr);
  holder->flags = XPRHolder::kReleased;
  holder->previous[0] = 0;
  holder->previous[1] = 0;
}

// MovieTexture::Set (sub_8220F428): the game's memset is given 0 bytes.
void SetMovieTexture(Guest& g, MovieTexture* record, uint32_t texture) {
  struct LevelDescription {
    uint8_t unknown_0[24];
    u32_be width;
    u32_be height;
  };
  guest::StackFrame frame(g.ctx, 144);
  LevelDescription* description = At<LevelDescription>(frame.Local(80));
  game::xapi::FillMemory(AddressOf(description), 32u, 0u);  // memset (0 bytes)
  renderer::device::GetTextureLevelDesc(At<renderer::device::TextureHeader>(texture), 0u,
                                        reinterpret_cast<renderer::device::SurfaceDescription*>(
                                            description));  // Texture::GetLevelDesc
  record->texture = texture;
  record->width = uint32_t(description->width);
  record->height = uint32_t(description->height);
}

// XPRHolder::OnLoaded (sub_8220F540): archive callback.
void XprHolderLoaded(Guest& g, XPRHolder* holder, uint32_t data) {
  holder->flags |= XPRHolder::kCreating;
  texture_library::CreateXpr(g, &holder->xpr, data);  // XPR::Create (wrapped)
  for (int i = 0; i < 2; i++) {
    SetMovieTexture(g, &holder->textures[i], game::XprGetTexture(&holder->xpr, uint32_t(i)));  // XPR::GetTexture
  }
  holder->flags = (holder->flags & ~uint32_t(XPRHolder::kCreating)) | XPRHolder::kLoaded;
}

// XPRHolder::LoadXpr (sub_8220F600)
void LoadXprHolder(Guest& g, XPRHolder* holder, uint32_t asset) {
  // The flags word is changed after the call too; OnLoaded sets its loaded bit.
  game::ArchiveCallbackHold hold;
  holder->flags |= XPRHolder::kRequesting;
  game::ArchiveLoad(g, asset, uint32_t(*At<u32_be>(kXprArchiveBuffer)), kXprOnLoaded,
                    AddressOf(holder), 0u, 0u);  // Archive::Load
  holder->flags &= ~uint32_t(XPRHolder::kRequesting);
}

// --- The rival logo ---

// RivalLogo::RivalLogo (sub_8220F5D0)
void ConstructRivalLogo(RivalLogo* logo) {
  logo->movie_key = 0;
  logo->which = -1;
  logo->flags = RivalLogo::kMade;
  logo->name = 0;
  logo->asset = 0;
  InitXprHolder(&logo->texture);
}

void RivalLogoOpen(Guest& g, RivalLogo* logo, int32_t which, uint32_t texture) {
  if (which == -1) {
    logo->flags = RivalLogo::kClosed;
    return;
  }
  if ((logo->flags & RivalLogo::kMade) == 0) {
    return;
  }
  logo->which = which;
  const LogoRecord* record = guest::Element<LogoRecord>(kLogoRecords, uint32_t(which));
  logo->flags |= RivalLogo::kOpening;
  logo->movie_key = record->movie;
  logo->name = record->name;
  logo->asset = record->asset;
  game::UiMoviesOpen(g, logo->movie_key, logo->asset);
  if (logo->which == 0) {
    const uint32_t asset = *guest::Element<u32_be>(kLogoTextures, texture);
    LoadXprHolder(g, &logo->texture, asset);
  }
}

// UiMovies::Find (sub_8211B5C0) takes the key by address.
uint32_t LogoMovie(Guest& g, RivalLogo* logo, uint32_t frame_bytes) {
  guest::StackFrame frame(g.ctx, frame_bytes);
  u32_be* key = At<u32_be>(frame.Local(80));
  *key = uint32_t(logo->movie_key);
  return *At<u32_be>(game::FindPair(At<game::MoviePairs>(kMovieTable), *key));
}

// RivalLogo::Play (sub_8220F838): logo 0 waits for its texture, the others
// for their movie.
void RivalLogoPlay(Guest& g, RivalLogo* logo) {
  if ((logo->flags & RivalLogo::kOpening) == 0) {
    return;
  }
  const bool movie_loaded = (game::UiMoviesIsLoaded(uint32_t(logo->movie_key))) != 0;  // UiMovies::IsLoaded
  const bool ready = logo->which == 0 ? (logo->texture.flags & XPRHolder::kLoaded) != 0 : movie_loaded;
  if (!ready) {
    return;
  }
  const uint32_t movie = LogoMovie(g, logo, 144);
  if (logo->which == 0) {
    XPRHolder* holder = &logo->texture;
    for (int i = 0; i < 2; i++) {
      holder->previous[i] = game::UiMovieSwapTexture(At<game::UiMovie>(movie), holder->slots[i],
                                                     guest::AddressOf(&holder->textures[i]));
    }
  }
  game::UiMoviePlayNamed(g, At<game::UiMovie>(movie), int32_t(logo->name), 0, 0, 0, 0);
  logo->flags = (logo->flags & ~uint32_t(RivalLogo::kOpening)) | RivalLogo::kShown;
}

// RivalLogo::Close (sub_8220F708)
void RivalLogoClose(Guest& g, RivalLogo* logo) {
  const uint32_t movie = LogoMovie(g, logo, 128);
  if ((logo->flags & RivalLogo::kShown) != 0) {
    game::UiMovieFinishAll(g, At<game::UiMovie>(movie));  // UiMovie::FinishAll
    if (logo->which == 0) {
      XPRHolder* holder = &logo->texture;
      for (int i = 0; i < 2; i++) {
        game::UiMovieSwapTexture(At<game::UiMovie>(movie), holder->slots[i], holder->previous[i]);
      }
      ReleaseXprHolder(g, holder);
    }
    game::UiMoviesDelete(g, uint32_t(logo->movie_key));  // UiMovies::Delete
  }
  logo->movie_key = 0;
  logo->which = -1;
  logo->flags = RivalLogo::kClosed;
  logo->name = 0;
  logo->asset = 0;
}

// --- Camera math ---

// Camera::ZoomFromFov (sub_82150A50): width / 2 x tan(half angle), the angle
// wrapped to -pi..pi the game's way.
float ZoomFromFov(Guest& g, double degrees, double width) {
  Scalar(g);
  const float radians = float(degrees * double(kHalf)) * kDegreesToRadians;
  const float turns = (radians + std::copysign(kPi, radians)) * kInverseTwoPi;
  const int32_t whole = base::TruncateToInt32(turns);
  const float wrapped = NegMulSub(double(float(double(whole))), kTwoPi, radians);
  const float tangent = float(Tan(g, double(wrapped)));
  return float(double(tangent) * width) * kHalf;
}

// Quat::Rotate (sub_82150B00): v (w^2 - |q|^2) + 2 (q.v) q + 2w (v x q), in
// the game's operand order.
void QuatRotate(Vector* out, const Vector& q, const Vector& v) {
  const float qx = q.x, qy = q.y, qz = q.z, qw = q.w;
  const float vx = v.x, vy = v.y, vz = v.z;
  const float cross_y = MulSub(vx, qz, vz * qx);
  const float cross_z = MulSub(vy, qx, vx * qy);
  const float cross_x = MulSub(vz, qy, vy * qz);
  const float dot = MulAdd(vx, qx, MulAdd(vz, qz, vy * qy));
  float scale = MulSub(qw, qw, qx * qx);
  scale = NegMulSub(qy, qy, scale);
  scale = NegMulSub(qz, qz, scale);
  const float two_w = qw * kTwo;
  const float two_dot = dot * kTwo;
  out->w = kOne;
  out->z = MulAdd(qz, two_dot, MulAdd(cross_z, two_w, vz * scale));
  out->y = MulAdd(qy, two_dot, MulAdd(cross_y, two_w, vy * scale));
  out->x = MulAdd(qx, two_dot, MulAdd(cross_x, two_w, vx * scale));
}

void SplinePoint(Guest& g, Vector* out, Matrix* frame_out, track_route::Place place, double t);

// CameraPath::RoutePoint (sub_820ABD60): the spline point plus an offset in
// the route's frame.
void RoutePoint(Guest& g, Vector* out, uint32_t place, const Vector* offset, double t) {
  constexpr uint32_t kFrameBytes = 208;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  const uint32_t clamped = frame.Local(80);
  Vector* turned = At<Vector>(frame.Local(96));
  Matrix* route_frame = At<Matrix>(frame.Local(112));
  Scalar(g);
  route_frame->right.w = kOne;
  route_frame->up.w = kOne;
  route_frame->forward.w = kOne;
  route_frame->position.w = kOne;
  turned->w = kOne;
  *At<track_route::Place>(clamped) = track_route::ClampPlace(track_route::Unpack(place));  // TrackRoute::ClampPosition
  const uint32_t at = clamped;
  SplinePoint(g, out, route_frame, track_route::Unpack(*At<u32_be>(at)), t);
  game::VectorTransform(g, turned, route_frame, offset);  // Vec4::Transform
  Scalar(g);
  out->x = out->x + turned->x;
  const float y = turned->y + out->y;
  const float z = turned->z + out->z;
  out->y = y;
  out->z = z;
}

// --- Race start camera (mode 3) ---

// IntroCamera::StepShot (sub_82150F40): false once done.
constexpr uint32_t kShotDone = 3;
constexpr uint32_t kShotFrames = 29;
constexpr uint32_t kFadeHolds = 0x82694DB4;  // Screen fade word: nonzero holds the shots.

bool IntroStepShot(Guest& g, game::Entry20* shot) {
  constexpr uint32_t kFrameBytes = 272;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  Matrix* car = At<Matrix>(frame.Local(80));
  Vector* target_offset = At<Vector>(frame.Local(144));
  Vector* eye_offset = At<Vector>(frame.Local(160));
  game::Vehicle* vehicle = VehicleAt(shot->vehicle);
  *car = *RigidBodyMatrix(vehicle->dynamics.body);  // RigidBody::Matrix
  Scalar(g);
  Viewport* viewport = At<Viewport>(shot->viewport);
  *eye_offset = viewport->eye_offset;
  *target_offset = viewport->target_offset;
  if (shot->phase == 0 && !(shot->frames < kShotFrames)) {
    shot->phase = kShotDone;
  }
  game::VectorTransform(g, &viewport->eye, car, eye_offset);  // Vec4::Transform
  game::VectorTransform(g, &At<Viewport>(shot->viewport)->target, car, target_offset);
  Scalar(g);
  viewport = At<Viewport>(shot->viewport);
  viewport->up = viewport->up_offset;
  viewport = At<Viewport>(shot->viewport);
  viewport->alternate_target = viewport->alternate_target_offset;
  if (shot->phase == kShotDone) {
    return false;
  }
  if (*At<u32_be>(kFadeHolds) == 0) {
    shot->frames += 1;
  }
  return true;
}

// Shared car-space points: function statics built on first use, destructors
// registered with atexit.
constexpr uint32_t kIntroStatics = 0x826C7CA0;  // Guard bits.
constexpr uint32_t kIntroUp = 0x826C7C90;
constexpr uint32_t kIntroOtherTarget = 0x826C7C80;
constexpr uint32_t kIntroUpDestructor = 0x825C04F0;
constexpr uint32_t kIntroOtherTargetDestructor = 0x825C04E8;
constexpr float kIntroOtherTargetX = 0.75f;  // 0x82002934
constexpr float kIntroOtherTargetY = 1.8f;   // 0x82008230
// The eye's starting orbit.
constexpr float kMillimeters = 0.001f;       // 0x820029B0
constexpr float kIntroDistance = 3.4f;       // 0x820081D0
constexpr float kIntroDrop = 0.2f;           // 0x820021C8
constexpr uint32_t kIntroAngle = 0x820092E0;  // A double, radians.
constexpr float kIntroTimeScale = 0.0005f;   // 0x82002CB0

double Sin(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.ctx.f1.f64 = game::crt::Sin(g, g.ctx.f1.f64);
  Scalar(g);
  return g.ctx.f1.f64;
}
double Cos(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.ctx.f1.f64 = game::crt::Cos(g, g.ctx.f1.f64);
  Scalar(g);
  return g.ctx.f1.f64;
}

const Vector* IntroStatic(Guest& g, uint32_t bit, uint32_t address, float x, float y,
                          uint32_t destructor) {
  u32_be& guard = *At<u32_be>(kIntroStatics);
  if ((guard & bit) == 0) {
    guard |= bit;
    Vector* v = At<Vector>(address);
    v->x = x;
    v->y = y;
    v->z = kZero;
    v->w = kOne;
    game::crt::AtExit(g, destructor);  // atexit
  }
  return At<Vector>(address);
}

// IntroCamera::MakeShot (sub_821521E0)
void IntroMakeShot(Guest& g, game::Entry20* shot, uint32_t viewport, uint32_t car) {
  game::Vehicle* vehicle = VehicleAt(car);
  shot->unknown_12 = kZero;
  shot->viewport = viewport;
  shot->vehicle = car;
  shot->frames = 0;
  shot->phase = 0;
  // Spec block 2 +76 length, +80 height (millimeters), +88 another size.
  const game::SpecBlock2* spec =
      At<game::SpecBlock2>(vehicle->car != nullptr ? AddressOf(&vehicle->car->setup.block2) : 0);  // Car::GetSpecSheet
  Scalar(g);
  const double angle = *At<guest::be<double>>(kIntroAngle);
  const float height = float(double(uint32_t(spec->words_72[2]))) * kHalf;
  const float length = float(double(uint32_t(spec->words_72[1]))) * kHalf;
  const float distance = MulAdd(length, kMillimeters, kIntroDistance);
  const float rise = MulSub(height, kMillimeters, kIntroDrop);
  const float sin_angle = float(Sin(g, angle));
  const float cos_angle = float(Cos(g, angle));
  const float eye_y = MulAdd(sin_angle, distance, rise);
  const float eye_x = cos_angle * distance;
  const Vector* up = IntroStatic(g, 1, kIntroUp, kZero, kOne, kIntroUpDestructor);
  const Vector* other = IntroStatic(g, 2, kIntroOtherTarget, kIntroOtherTargetX,
                                   kIntroOtherTargetY, kIntroOtherTargetDestructor);
  Viewport* view = At<Viewport>(shot->viewport);
  view->eye_offset = Vector{eye_x, eye_y, kZero, kOne};
  view = At<Viewport>(shot->viewport);
  view->target_offset = Vector{kZero, rise, kZero, kOne};
  At<Viewport>(shot->viewport)->up_offset = *up;
  At<Viewport>(shot->viewport)->alternate_target_offset = *other;
  shot->unknown_12 = float(double(uint32_t(spec->words_72[4]))) * kIntroTimeScale;
}

// IntroCamera::IntroCamera (sub_82156F08): racers flagged 0x400 whose item's
// race kind is 1 or 3 go first. The cars are kept in the stack frame, as the
// game does.
constexpr uint32_t kIntroVtable = 0x820092F8;
constexpr uint32_t kRacerInIntro = 0x2;     // Car::unknown_3888.
constexpr uint32_t kRacerShownFirst = 0x400;  // RaceRacer::flags.

void IntroConstruct(Guest& g, game::Member67760* intro, uint32_t viewport, uint32_t vehicle) {
  intro->object.vtable = kIntroVtable;
  intro->object.target.SetW(kOne);
  intro->unknown_748 = 0;
  intro->unknown_752 = 0;
  intro->unknown_756 = 0;
  intro->object.car = vehicle;
  intro->object.viewport = viewport;
  intro->list.Reset();
  constexpr uint32_t kFrameBytes = 368;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  u32_be* cars = At<u32_be>(frame.Local(80));  // Four, then the count (+96).
  game::Entry20* shot = At<game::Entry20>(frame.Local(112));
  game::Stage* stage = At<game::Stage>(frame.Local(144));
  for (int i = 0; i < 5; i++) {
    cars[i] = 0;
  }
  RaceData* race = GetRaceData();
  game::Stages* stages = &race->stages;
  game::StagesCopy(g, stage, stages, int32_t(stages->unknown_804));
  uint32_t next = 0;  // The count, as the game keeps it in a register.
  for (int32_t i = 0; i < int32_t(stage->unknown_76); i++) {
    const int32_t number = stage->pairs[i].unknown_0;
    game::RacerRecord* record = &GetRaceData()->racers.records[number];
    if ((record->car.unknown_3888 & kRacerInIntro) == 0) {
      continue;
    }
    uint32_t car = 0;
    bool first = false;
    game::RaceRacers* racers = *At<guest::ptr<game::RaceRacers>>(game::kRaceRacers);
    for (int32_t k = 0; k < game::RaceRacerCount(); k++) {
      racers = *At<guest::ptr<game::RaceRacers>>(game::kRaceRacers);
      game::RaceRacer* racer = racers->racers[k];
      if (number == racer->record) {
        car = AddressOf(game::VehicleGet(uint32_t(racer->vehicle)));
        first = (racer->flags & kRacerShownFirst) != 0;
        break;
      }
    }
    cars[next] = car;
    uint32_t count;
    bool to_front = false;
    if (first && record->unknown_3912 >= 0) {
      const game::ItemRecord* item =
          At<game::ItemRecord>((AddressOf(game::DataItem(int32_t(record->unknown_3912)))));  // DataTables::Item
      to_front = item->race_kind == 1 || item->race_kind == 3;
    }
    if (to_front) {
      count = cars[4];
      for (int32_t j = int32_t(count); j > 0; j--) {
        cars[j] = cars[j - 1];
      }
      count = cars[4];
      cars[0] = car;
    } else {
      count = cars[4];
    }
    next = count + 1;
    cars[4] = next;
  }
  for (uint32_t j = 0; int32_t(next) > 0 && j < next; j++) {
    IntroMakeShot(g, shot, viewport, cars[j]);
    intro->list.Insert(*shot, uint32_t(int32_t(intro->list.count)));  // List16::Insert20
  }
}

// IntroCamera::Update (vtable slot 0, sub_82153E40): each car's shot
// (phase 0), then a one-second swing from beside the player's car to behind
// it (phases 1 and 2, a quadratic blend of three orbit points).
constexpr uint32_t kIntroSwingStart = 0x826C7D74;  // Frame.
constexpr float kFrameTime = 0.016666668f;  // 0x820029C0
constexpr float kIntroSide = 0.6f;          // 0x820029EC
constexpr uint32_t kPhaseShots = 0;
constexpr uint32_t kPhaseSwing = 1;
constexpr uint32_t kPhaseSwung = 2;
constexpr uint32_t kPhaseIdle = 3;
constexpr uint32_t kIntroDone = 0x1;  // RaceData::camera_flags.

void IntroSwing(Guest& g, game::Member67760* intro) {
  game::Vehicle* vehicle = VehicleAt(intro->object.car);
  const game::SpecBlock2* spec = At<game::SpecBlock2>(vehicle->car != nullptr ? AddressOf(&vehicle->car->setup.block2) : 0);  // Car::GetSpecSheet
  Scalar(g);
  const float width = float(double(uint32_t(spec->words_72[3])));
  const int32_t elapsed = int32_t(intro->unknown_752 - *At<u32_be>(kIntroSwingStart));
  float t = float(double(elapsed)) * kFrameTime;
  const float half_height = float(double(uint32_t(spec->words_72[2]))) * kIntroTimeScale;
  const float distance = MulAdd(float(double(uint32_t(spec->words_72[1]))), kIntroTimeScale, kIntroDistance);
  const float side = MulAdd(width, kIntroTimeScale, kIntroSide);
  if (t < kZero) {
    t = kZero;
  } else if (!(t <= kOne)) {
    t = kOne;
  }
  const double angle = *At<guest::be<double>>(kIntroAngle);
  const float height = MulAdd(float(Sin(g, angle)), distance, half_height);
  const float across = float(Cos(g, angle)) * distance;
  // Weights (1-t)^2, 2t(1-t), t^2.
  const float rest = kOne - t;
  const float t2 = t * t;
  const float mid = (rest * t) * kTwo;
  const float rest2 = rest * rest;
  const float weights = (t2 + mid) + rest2;
  Vector eye;
  eye.x = MulAdd(rest2, across, MulAdd(-across, t2, -across * mid));
  eye.y = weights * height;
  eye.z = MulAdd(t2, kZero, MulAdd(-side, mid, -side * rest2));
  eye.w = kOne;
  constexpr uint32_t kFrameBytes = 320;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  Vector* point = At<Vector>(frame.Local(80));
  Matrix* car = At<Matrix>(frame.Local(112));
  *point = eye;
  *car = *RigidBodyMatrix(vehicle->dynamics.body);  // RigidBody::Matrix
  game::VectorTransform(g, &At<Viewport>(intro->object.viewport)->eye, car, point);  // Vec4::Transform
  Scalar(g);
  *point = Vector{kZero, half_height, kZero, kOne};
  game::VectorTransform(g, &At<Viewport>(intro->object.viewport)->target, car, point);
  Scalar(g);
  if (intro->unknown_756 == kPhaseSwing && !(t < kOne)) {
    intro->unknown_756 = kPhaseSwung;
    GetRaceData()->camera_flags |= kIntroDone;
  }
}

void IntroUpdate(Guest& g, game::Member67760* intro) {
  CameraTargetTrack(g, &intro->object.target,
              At<game::Vehicle>(intro->object.car));
  if (intro->list.count == 0) {
    GetRaceData()->camera_flags |= kIntroDone;
    intro->unknown_756 = kPhaseSwung;
    return;
  }
  const uint32_t phase = intro->unknown_756;
  if (phase == kPhaseShots) {
    if (!IntroStepShot(g, intro->list.ItemAtPosition(intro->unknown_748))) {
      intro->unknown_748 += 1;
    }
    if (!(intro->unknown_748 < uint32_t(int32_t(intro->list.count)))) {
      intro->unknown_756 = kPhaseSwing;
      *At<u32_be>(kIntroSwingStart) = intro->unknown_752;
    }
  } else if (phase < kPhaseIdle) {
    IntroSwing(g, intro);
  }
  if (*At<u32_be>(kFadeHolds) == 0) {
    intro->unknown_752 += 1;
  }
}

// --- Vector unit steps ---

// Flush-to-zero on, as the recompiled code does around vector instructions.
template <typename Fn>
auto WithVectorMode(Guest& g, Fn fn) {
  g.ctx.fpscr.enableFlushModeUnconditional();
  auto result = fn();
  g.ctx.fpscr.disableFlushModeUnconditional();
  return result;
}

simde__m128 Lanes(const Vector& v) { return simde_mm_set_ps(v.x, v.y, v.z, v.w); }
using game::vu::FromLanes;

// The game's normalize: the 1 / length estimate and one Newton step;
// zero length stays zero. `dot`: 0xFF all four lanes, 0xEF x, y and z.
simde__m128 NormalizedLanes(simde__m128 v, int dot) {
  const simde__m128 half = simde_mm_mul_ps(simde_mm_cvtepi32_ps(simde_mm_set1_epi32(1)),
                                           simde_mm_castsi128_ps(simde_mm_set1_epi32(0x3F000000)));
  const simde__m128 length2 = dot == 0xFF ? simde_mm_dp_ps(v, v, 0xFF) : simde_mm_dp_ps(v, v, 0xEF);
  simde__m128 estimate = simde_mm_div_ps(simde_mm_set1_ps(1), simde_mm_sqrt_ps(length2));
  const simde__m128 half_length2 = simde_mm_mul_ps(length2, half);
  const simde__m128 zero = simde_mm_cmpeq_ps(length2, simde_mm_setzero_ps());
  const simde__m128 estimate2 = simde_mm_mul_ps(estimate, estimate);
  const simde__m128 error = simde_mm_xor_ps(
      simde_mm_sub_ps(simde_mm_mul_ps(half_length2, estimate2), half),
      simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))));
  estimate = simde_mm_add_ps(simde_mm_mul_ps(estimate, error), estimate);
  const simde__m128 scaled = simde_mm_mul_ps(v, estimate);
  return simde_mm_or_ps(simde_mm_andnot_ps(zero, scaled), simde_mm_and_ps(zero, length2));
}

// At the 16-byte aligned address, as vector loads and stores use.
void NormalizeInPlace(Guest& g, Vector* v, int dot) {
  Vector* at = At<Vector>(AddressOf(v) & ~0xFu);
  const simde__m128 lanes = Lanes(*at);
  *at = FromLanes(WithVectorMode(g, [&] { return NormalizedLanes(lanes, dot); }));
}

// The dot of x, y and z, read from lane 3 (x) as the game reads it.
float Dot3(Guest& g, const Vector& a, const Vector& b) {
  return WithVectorMode(g, [&] {
    const simde__m128 dot = simde_mm_dp_ps(Lanes(a), Lanes(b), 0xEF);
    return simde_mm_cvtss_f32(simde_mm_shuffle_ps(dot, dot, SIMDE_MM_SHUFFLE(3, 3, 3, 3)));
  });
}

// --- Route spline (TrackRoute::SplinePoint) ---

// Built on first use (flag bit 0, atexit handler): Catmull-Rom times 2.
constexpr uint32_t kSplineBasis = 0x826B2A10;
constexpr uint32_t kSplineBasisMade = 0x826B2A50;
constexpr uint32_t kSplineBasisExit = 0x825C01A8;  // Does nothing.

// Matrix::FromValues (sub_82090000) takes each value by address.
constexpr uint32_t kValueMinusOne = 0x82001BD8;
constexpr uint32_t kValueZero = 0x82000A24;
constexpr uint32_t kValueOne = 0x82000A20;
constexpr uint32_t kValueTwo = 0x820021A8;
constexpr uint32_t kValueThree = 0x820021A4;
constexpr uint32_t kValueMinusThree = 0x820027E0;
constexpr uint32_t kValueFour = 0x820021B8;
constexpr uint32_t kValueMinusFive = 0x820027DC;

void MakeSplineBasis(Guest& g) {
  constexpr uint32_t kFrameBytes = 160;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  // Rows: -1 3 -3 1; 2 -5 4 -1; -1 0 1 0; 0 2 0 0, each value read from its address.
  const uint32_t addresses[16] = {kValueMinusOne, kValueThree,    kValueMinusThree, kValueOne,
                                  kValueTwo,      kValueMinusFive, kValueFour,      kValueMinusOne,
                                  kValueMinusOne, kValueZero,      kValueOne,       kValueZero,
                                  kValueZero,     kValueTwo,       kValueZero,      kValueZero};
  const guest::f32_be* values[16];
  for (int i = 0; i < 16; i++) {
    values[i] = At<guest::f32_be>(addresses[i]);
  }
  game::MatrixFromValues(At<game::Matrix>(kSplineBasis), values);  // Matrix::FromValues
  game::crt::AtExit(g, kSplineBasisExit);  // atexit
}

struct SplineKnot {
  uint16_t section;
  int16_t slice;
};

// The slice before `place`, `place` and the two after. Repeats until all four
// are found, as the game does (a route that ends there never finishes).
void SplineKnots(const track_route::Route* route, track_route::Place place, SplineKnot knots[4]) {
  using track_route::Section;
  knots[0] = {uint16_t(place.section), int16_t(place.slice - 1)};
  for (int k = 1; k < 4; k++) {
    knots[k] = {0xFFFF, -1};
  }
  if (knots[0].slice < 0) {
    const Section* section = route->SectionAt(knots[0].section);
    for (int i = Section::kBack; i < Section::kBack + 3; i++) {
      if (uint16_t(section->links[i].section) != 0xFFFF) {
        knots[0] = {uint16_t(section->links[i].section), int16_t(section->links[i].slice)};
        break;
      }
    }
  }
  int found = 0;
  while (found < 4) {
    int16_t current = int16_t(knots[0].section);
    found = 1;
    for (int k = 1; k < 4; k++) {
      const SplineKnot before = knots[k - 1];
      const int32_t next = before.slice + 1;
      if (route->SectionAt(before.section)->slice_count > next) {
        knots[k] = {before.section, int16_t(next)};
        found++;
        continue;
      }
      const Section* section = route->SectionAt(uint16_t(current));
      int forward = 0;
      for (int i = Section::kForward; i < Section::kForward + 3; i++) {
        if (uint16_t(section->links[i].section) != 0xFFFF) {
          forward++;
        }
      }
      int link = -1;
      for (int i = Section::kForward; i < Section::kForward + 3 && link < 0 && forward > 0; i++) {
        const int16_t to = section->links[i].section;
        if (to == -1) {
          continue;
        }
        if (forward == 1 || to != int16_t(knots[k].section)) {
          link = i;
        }
      }
      if (link < 0) {
        continue;
      }
      knots[k] = {uint16_t(section->links[link].section), int16_t(section->links[link].slice)};
      current = int16_t(knots[k].section);
      found++;
    }
  }
}

// Not inlined: x * -1 folded to -x would flip a NaN's sign.
[[gnu::noinline]] float MultiplyKeepingNaN(float a, float b) { return a * b; }

// Lanes as the game's permutes and products give them (w: -(aw bw - aw bw)).
simde__m128 VectorCross(simde__m128 a, simde__m128 b) {
  const simde__m128 a_yzx = simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(a), 0x9C));
  const simde__m128 a_zxy = simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(a), 0x78));
  const simde__m128 b_yzx = simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(b), 0x9C));
  const simde__m128 b_zxy = simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(b), 0x78));
  // -(a.zxy b.yzx - a.yzx b.zxy).
  const simde__m128 first = simde_mm_mul_ps(a_yzx, b_zxy);
  return simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(a_zxy, b_yzx), first),
                         simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))));
}

// TrackRoute::SplinePoint (sub_820AB658): the point at t and the route's
// frame there (along, up, across); up and across flip when up points down.
void SplinePoint(Guest& g, Vector* out, Matrix* frame_out, track_route::Place place, double t) {
  using track_route::Route;
  using track_route::Section;
  struct Frame {
    uint8_t linkage[80];
    Vector powers;   // t^3, t^2, t, 1, transformed in place.
    Matrix centers;  // The knots' road centers.
  };
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(Frame)));
  Frame* frame = At<Frame>(stack.Local(0));
  Scalar(g);
  const Route* route = At<Route>(track_route::kRoute);
  SplineKnot knots[4];
  SplineKnots(route, place, knots);
  const Section* sections[4];
  for (int k = 0; k < 4; k++) {
    sections[k] = route->SectionAt(knots[k].section);
  }
  const track_route::Point3& p0 = sections[0]->SliceAt(knots[0].slice).center;
  const track_route::Point3& p1 = sections[1]->SliceAt(knots[1].slice).center;
  const track_route::Point3& p2 = sections[2]->SliceAt(knots[2].slice).center;
  const track_route::Point3& p3 = sections[3]->SliceAt(knots[3].slice).center;
  const track_route::Point3& edge1_here = sections[1]->Edge1(knots[1].slice);
  const track_route::Point3& edge2_here = sections[1]->Edge2(knots[1].slice);
  const track_route::Point3& edge1_next = sections[2]->Edge1(knots[2].slice);
  const track_route::Point3& edge2_next = sections[2]->Edge2(knots[2].slice);

  u32_be& made = *At<u32_be>(kSplineBasisMade);
  if ((made & 1) == 0) {
    made = made | 1;
    MakeSplineBasis(g);
    Scalar(g);
  }

  // (t^3, t^2, t, 1) x basis x centers, halved.
  const float t2 = float(t * t);
  frame->powers = Vector{float(double(t2) * t), t2, float(t), kOne};
  frame->centers.right = Vector{p0.x, p0.y, p0.z, kOne};
  frame->centers.up = Vector{p1.x, p1.y, p1.z, kOne};
  frame->centers.forward = Vector{p2.x, p2.y, p2.z, kOne};
  frame->centers.position = Vector{p3.x, p3.y, p3.z, kOne};
  game::VectorTransform(g, &frame->powers, At<game::Matrix>(kSplineBasis), &frame->powers);  // Vec4::Transform
  game::VectorTransform(g, &frame->powers, &frame->centers, &frame->powers);
  Scalar(g);
  // kHalf undoes the basis' 2.
  out->x = frame->powers.x * kHalf;
  out->y = frame->powers.y * kHalf;
  out->z = frame->powers.z * kHalf;

  // Chords P2 - P0 and P3 - P1 blended by t.
  const float keep = float(double(kOne) - t);
  auto by_t = [t](float x) { return float(double(x) * t); };
  const Vector along{by_t(p3.x - p1.x) + (p2.x - p0.x) * keep, by_t(p3.y - p1.y) + (p2.y - p0.y) * keep,
                     by_t(p3.z - p1.z) + (p2.z - p0.z) * keep, kOne};
  // Edge difference, blended to the next slice.
  const Vector across{(edge1_here.x - edge2_here.x) * keep + by_t(edge1_next.x - edge2_next.x),
                      (edge1_here.y - edge2_here.y) * keep + by_t(edge1_next.y - edge2_next.y),
                      (edge1_here.z - edge2_here.z) * keep + by_t(edge1_next.z - edge2_next.z), kOne};

  Vector right, up, forward;
  float up_dot;
  WithVectorMode(g, [&] {
    const simde__m128 along_n = NormalizedLanes(Lanes(along), 0xEF);
    const simde__m128 across_n = NormalizedLanes(Lanes(across), 0xEF);
    const simde__m128 normal = VectorCross(across_n, along_n);
    const simde__m128 dot = simde_mm_dp_ps(normal, Lanes(Vector{kZero, kOne, kZero, kOne}), 0xEF);
    right = FromLanes(along_n);
    forward = FromLanes(across_n);
    up = FromLanes(normal);
    up_dot = FromLanes(dot).x;
    return 0;
  });
  if (up_dot < kZero) {
    forward.x = MultiplyKeepingNaN(forward.x, kMinusOne);
    forward.y = MultiplyKeepingNaN(forward.y, kMinusOne);
    forward.z = MultiplyKeepingNaN(forward.z, kMinusOne);
    up.x = MultiplyKeepingNaN(up.x, kMinusOne);
    up.y = MultiplyKeepingNaN(up.y, kMinusOne);
    up.z = MultiplyKeepingNaN(up.z, kMinusOne);
  }
  MatrixFromRows3(frame_out, right, up, forward);
}

// The screen's width, from the display settings through the video output:
// the race cameras' lens is set from it (+296, not the height).
int32_t ScreenWidth(Guest& g) {
  void* display = At<uint8_t>(*At<u32_be>(game::kDisplay));
  void* mode = At<uint8_t>(g.CallVirtual(display, game::DisplaySlots::kVideoOutput));
  return At<game::DisplaySettings>(g.CallVirtual(mode, game::VideoOutputSlots::kSettings))->width;
}

// The race cameras' lens. Returns the zoom.
constexpr float kBaseFov = 55.0f;  // 0x82009240
float SetRaceLens(Guest& g, Viewport* viewport) {
  const float width = float(double(ScreenWidth(g)));
  const float zoom = ZoomFromFov(g, double(kBaseFov), double(width));
  game::ViewportSetZoom(g, viewport, zoom);
  Scalar(g);
  game::ViewportSetNearClip((viewport->unknown_1868 / viewport->unknown_1864) * zoom);
  game::ViewportSetRoll(viewport, kZero);
  Scalar(g);
  return zoom;
}

// --- Chase camera (mode 0) ---

constexpr uint32_t kChaseVtable = 0x82006ABC;
constexpr float kChaseRate = 0.07f;      // 0x82002CA0: turn ease rate.
constexpr float kChaseMinRate = 0.1f;    // 0x82001F94
constexpr float kChaseLift = 1.3f;       // 0x820029D0: target above the car's middle.
constexpr float kChaseBehind = 2.6f;     // 0x820081B4
constexpr float kResetBack = 7.2f;       // 0x820092E8: reset eye distance behind
constexpr float kResetUp = 6.0f;         // 0x82002C90: and up the view's line.
constexpr uint32_t kChaseAngles = 0x8200924C;  // Degrees, by GameObject384::view_angle.
constexpr uint32_t kChaseStatics = 0x826C7CD0;
constexpr uint32_t kChaseUp = 0x826C7CC0;
constexpr uint32_t kChaseOtherTarget = 0x826C7CB0;
constexpr uint32_t kChaseUpDestructor = 0x825C04A0;
constexpr uint32_t kChaseOtherTargetDestructor = 0x825C0498;

game::CameraTarget* TargetOf(game::GameObject* camera) {
  return &camera->target;
}

// ChaseCamera::Place (sub_82151540)
void ChasePlace(Guest& g, game::GameObject384* chase, const Vector& eye, const Vector& target,
                const Vector& up, const Vector& other_target) {
  Viewport* viewport = At<Viewport>(chase->object.viewport);
  viewport->eye_offset = eye;
  viewport->target_offset = target;
  viewport->up_offset = up;
  viewport->alternate_target_offset = other_target;
  viewport->alternate_target = viewport->alternate_target_offset;
  chase->unknown_368 = kZero;
  if (chase->object.car == 0) {
    return;
  }
  game::CameraTarget* tracked = TargetOf(&chase->object);
  CameraTargetTrack(g, tracked, At<game::Vehicle>(chase->object.car));
  NormalizeInPlace(g, &tracked->turn, 0xFF);
  tracked->last_turn = tracked->turn;
  viewport->target_offset = Vector{kZero, kZero, kZero, kOne};
  viewport->target_offset.y = viewport->target_offset.y + kChaseLift;
  chase->track_place.section = int16_t(uint16_t(tracked->route_position.section));
  chase->track_place.slice = int16_t(uint16_t(tracked->route_position.slice));
}

// ChaseCamera::Follow (sub_82151708): the turn eases toward the car's at
// `rate` (at least `min_rate`).
void ChaseFollow(Guest& g, game::GameObject384* chase, float rate, float min_rate) {
  constexpr uint32_t kFrameBytes = 320;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  Vector* before = At<Vector>(frame.Local(96));
  Vector* now = At<Vector>(frame.Local(112));
  Vector* offset = At<Vector>(frame.Local(128));
  Vector* moved = At<Vector>(frame.Local(144));
  Matrix* place = At<Matrix>(frame.Local(160));
  Scalar(g);
  place->right.w = kOne;
  place->up.w = kOne;
  place->forward.w = kOne;
  place->position.w = kOne;
  *before = Vector{kZero, kZero, kZero, kOne};
  *now = Vector{kZero, kZero, kZero, kOne};
  *moved = Vector{kZero, kZero, kZero, kOne};
  *offset = Vector{kZero, kZero, kZero, kOne};
  StoreIdentity(AddressOf(place));
  if (chase->object.car == 0) {
    return;
  }
  game::CameraTarget* tracked = TargetOf(&chase->object);
  CameraTargetTrack(g, tracked, At<game::Vehicle>(chase->object.car));
  SetRaceLens(g, At<Viewport>(chase->object.viewport));
  // How far the car turned since the last tick.
  *now = Vector{kOne, kZero, kZero, kOne};
  *before = Vector{kOne, kZero, kZero, kOne};
  game::VectorTransform(g, before, &tracked->last_rotation, before);  // Vec4::Transform
  game::VectorTransform(g, now, &tracked->rotation, now);
  const float d = Dot3(g, *before, *now);
  const float behind = float(double(d < kZero ? 1 : 0));
  const float turned = (((behind * d) * d) * d) * d;
  float ease = (turned == kZero ? kOne : kMinusOne) * rate;
  if (!(ease >= min_rate)) {
    ease = min_rate;
  }
  const float keep = kOne - ease;
  // Written apart so the compiler can't fuse them.
  auto blend = [&](float now_value, float last_value) {
    const float toward = now_value * ease;
    const float kept = last_value * keep;
    return toward + kept;
  };
  Vector turn;
  turn.x = blend(tracked->turn.x, tracked->last_turn.x);
  turn.y = blend(tracked->turn.y, tracked->last_turn.y);
  turn.z = blend(tracked->turn.z, tracked->last_turn.z);
  turn.w = blend(tracked->turn.w, tracked->last_turn.w);
  tracked->turn = turn;
  NormalizeInPlace(g, &tracked->turn, 0xFF);
  Viewport* viewport = At<Viewport>(chase->object.viewport);
  offset->x = viewport->eye_offset.x - viewport->alternate_target.x;
  offset->y = viewport->eye_offset.y - viewport->alternate_target.y;
  offset->z = viewport->eye_offset.z - viewport->alternate_target.z;
  Vector* rotated = At<Vector>(frame.Local(80));
  QuatRotate(rotated, tracked->turn, *offset);
  *offset = *rotated;
  game::MatrixMultiplyTranslation(g, place, &tracked->rotation, &tracked->center);
  game::VectorTransform(g, moved, place, &At<Viewport>(chase->object.viewport)->alternate_target);
  Scalar(g);
  viewport = At<Viewport>(chase->object.viewport);
  viewport->eye.x = offset->x + moved->x;
  viewport->eye.y = offset->y + moved->y;
  viewport->eye.z = offset->z + moved->z;
  At<Viewport>(chase->object.viewport)->eye.w = kOne;
  game::MatrixMultiplyTranslation(g, place, &tracked->rotation, &tracked->center);
  viewport = At<Viewport>(chase->object.viewport);
  game::VectorTransform(g, &viewport->target, place, &viewport->target_offset);
  Scalar(g);
  viewport = At<Viewport>(chase->object.viewport);
  viewport->up = viewport->up_offset;
  At<Viewport>(chase->object.viewport)->reflection_center = tracked->position;
}

// --speed_camera_shake: above 150 km/h the target moves by up to 0.0173 in
// the view's right and up, each tick, scaled to full at 250 km/h. A host
// generator (the game's rand stays as it is), per tick, so frames between
// ticks blend it and replays play the same.
void ChaseShake(game::GameObject384* chase) {
  constexpr float kShakeFrom = 150.0f;    // km/h
  constexpr float kShakePerKmh = 0.01f;   // full at 250 km/h
  constexpr float kShakeStep = 0.000175f; // per random unit (0 to 99)
  const game::Vehicle* vehicle = VehicleAt(chase->object.car);
  if (vehicle == nullptr) {
    return;
  }
  float amount = (std::fabs(game::VehicleSpeedKmh(vehicle)) - kShakeFrom) * kShakePerKmh;
  if (!(amount > 0.0f)) {
    return;
  }
  amount = std::min(amount, 1.0f);
  static std::minstd_rand random{std::random_device{}()};
  const float right_by = float(random() % 100) * kShakeStep * amount;
  const float up_by = float(random() % 100) * kShakeStep * amount;
  Viewport* viewport = At<Viewport>(chase->object.viewport);
  const float dx = viewport->target.x - viewport->eye.x;
  const float dy = viewport->target.y - viewport->eye.y;
  const float dz = viewport->target.z - viewport->eye.z;
  // right = dir x (0, 1, 0), up = right x dir, both normalized.
  float rx = -dz, rz = dx;
  const float rl = std::sqrt(rx * rx + rz * rz);
  if (rl <= 0.0f) {
    return;
  }
  rx /= rl;
  rz /= rl;
  float ux = -rz * dy, uy = rz * dx - rx * dz, uz = rx * dy;
  const float ul = std::sqrt(ux * ux + uy * uy + uz * uz);
  if (ul <= 0.0f) {
    return;
  }
  ux /= ul;
  uy /= ul;
  uz /= ul;
  viewport->target.x = viewport->target.x + rx * right_by + ux * up_by;
  viewport->target.y = viewport->target.y + uy * up_by;
  viewport->target.z = viewport->target.z + rz * right_by + uz * up_by;
}

// ChaseCamera::Update (vtable slot 0, sub_821528E0): the reset button puts the
// eye straight behind the car.
void ChaseUpdate(Guest& g, game::GameObject384* chase) {
  ChaseFollow(g, chase, kChaseRate, kChaseMinRate);
  if (SBX_GET(speed_camera_shake) && !subtick::GameMessages_IsRenderOnlyPass()) {
    ChaseShake(chase);
  }
  if (chase->reset_behind != 0) {
    game::NoteCameraCut(game::CameraCut::kChaseReset);
    constexpr uint32_t kFrameBytes = 112;
    guest::StackFrame frame(g.ctx, kFrameBytes);
    Vector* line = At<Vector>(frame.Local(80));
    Viewport* viewport = At<Viewport>(chase->object.viewport);
    line->w = kOne;
    line->x = viewport->eye.x - viewport->target.x;
    line->y = viewport->eye.y - viewport->target.y;
    line->z = viewport->eye.z - viewport->target.z;
    const float target_x = viewport->target.x;
    NormalizeInPlace(g, line, 0xEF);
    Scalar(g);
    const float back_x = -line->x * kResetBack;
    viewport->eye.x = target_x + back_x;
    const float up = line->y * kResetUp;
    viewport->eye.y = viewport->target.y + up;
    const float back_z = -line->z * kResetBack;
    viewport->eye.z = viewport->target.z + back_z;
    chase->reset_behind = 0;
  }
  chase->unknown_352 = At<Viewport>(chase->object.viewport)->eye;
}

// ChaseCamera::ChaseCamera (sub_82152620)
void ChaseConstruct(Guest& g, game::GameObject384* chase, uint32_t viewport, uint32_t car) {
  game::Vehicle* vehicle = VehicleAt(car);
  chase->object.target.SetW(kOne);
  chase->object.vtable = kChaseVtable;
  chase->unknown_352.w = kOne;
  chase->object.car = car;
  chase->object.viewport = viewport;
  const game::SpecBlock2* spec = At<game::SpecBlock2>(vehicle->car != nullptr ? AddressOf(&vehicle->car->setup.block2) : 0);  // Car::GetSpecSheet
  Scalar(g);
  const float degrees = *guest::Element<f32_be>(kChaseAngles, chase->view_angle);
  const float angle = degrees * kDegreesToRadians;
  const float length = float(double(uint32_t(spec->words_72[1]))) * kHalf;
  const float height = float(double(uint32_t(spec->words_72[2]))) * kHalf;
  const float distance = MulAdd(length, kMillimeters, kChaseBehind);
  const float rise = MulSub(height, kMillimeters, kChaseMinRate);
  const float sin_angle = float(Sin(g, double(angle)));
  const float cos_angle = float(Cos(g, double(angle)));
  const Vector eye{-(cos_angle * distance), MulAdd(sin_angle, distance, rise), kZero, kOne};
  const Vector target{kZero, rise, kZero, kOne};
  u32_be& guard = *At<u32_be>(kChaseStatics);
  if ((guard & 1) == 0) {
    guard |= 1;
    *At<Vector>(kChaseUp) = Vector{kZero, kOne, kZero, kOne};
    game::crt::AtExit(g, kChaseUpDestructor);  // atexit
  }
  if ((*At<u32_be>(kChaseStatics) & 2) == 0) {
    *At<u32_be>(kChaseStatics) |= 2;
    *At<Vector>(kChaseOtherTarget) = Vector{kIntroOtherTargetX, kIntroOtherTargetY, kZero, kOne};
    game::crt::AtExit(g, kChaseOtherTargetDestructor);  // atexit
  }
  SetRaceLens(g, At<Viewport>(chase->object.viewport));
  ChasePlace(g, chase, eye, target, *At<Vector>(kChaseUp), *At<Vector>(kChaseOtherTarget));
  CameraTargetTrack(g, TargetOf(&chase->object), At<game::Vehicle>(chase->object.car));
  ChaseFollow(g, chase, kChaseRate, kChaseMinRate);
  chase->unknown_352 = At<Viewport>(chase->object.viewport)->eye;
}

// --- Hood camera (mode 2) ---

constexpr uint32_t kHoodVtable = 0x82006ACC;
constexpr uint32_t kHoodStatics = 0x826C7D70;
// Car-space statics: eye, target, up, other target.
struct HoodStatic {
  uint32_t bit, address, destructor;
  float x, y;
};
constexpr float kHoodHeight = 1.1f;     // 0x82002C94
constexpr float kHoodAhead = 10.0f;     // 0x82001FB0
constexpr float kHoodBehind = -0.8f;    // 0x820029A0
constexpr HoodStatic kHoodStaticPoints[4] = {
    {1, 0x826C7D60, 0x825C04E0, kOne, kHoodHeight},
    {2, 0x826C7D50, 0x825C04D8, kHoodAhead, kHoodHeight},
    {4, 0x826C7D40, 0x825C04D0, kZero, kOne},
    {8, 0x826C7D30, 0x825C04C8, kHoodBehind, kHoodHeight},
};

// ViewCamera2::ViewCamera2 (sub_82152D30)
void HoodConstruct(Guest& g, game::GameObject1104* hood, uint32_t viewport, uint32_t vehicle) {
  hood->object.car = 0;
  hood->object.viewport = 0;
  hood->object.target.SetW(kOne);
  hood->object.vtable = kHoodVtable;
  hood->unknown_1088.w = kOne;
  for (const HoodStatic& point : kHoodStaticPoints) {
    u32_be& guard = *At<u32_be>(kHoodStatics);
    if ((guard & point.bit) == 0) {
      guard |= point.bit;
      *At<Vector>(point.address) = Vector{point.x, point.y, kZero, kOne};
      game::crt::AtExit(g, point.destructor);  // atexit
    }
  }
  hood->object.car = vehicle;
  hood->object.viewport = viewport;
  SetRaceLens(g, At<Viewport>(hood->object.viewport));
  At<Viewport>(hood->object.viewport)->eye_offset = *At<Vector>(kHoodStaticPoints[0].address);
  At<Viewport>(hood->object.viewport)->target_offset = *At<Vector>(kHoodStaticPoints[1].address);
  At<Viewport>(hood->object.viewport)->up_offset = *At<Vector>(kHoodStaticPoints[2].address);
  At<Viewport>(hood->object.viewport)->alternate_target_offset = *At<Vector>(kHoodStaticPoints[3].address);
  if (hood->object.car != 0) {
    game::Vehicle* car = VehicleAt(hood->object.car);
    const game::SpecBlock2* spec = At<game::SpecBlock2>(car->car != nullptr ? AddressOf(&car->car->setup.block2) : 0);  // Car::GetSpecSheet
    Scalar(g);
    const uint32_t length = spec->words_72[1];
    const uint32_t height = spec->words_72[2];
    Viewport* view = At<Viewport>(hood->object.viewport);
    view->eye_offset.x = (float(double(length / 10)) * kMinusOne) * kMillimeters;
    view = At<Viewport>(hood->object.viewport);
    view->eye_offset.y = float(double(height >> 1)) * kMillimeters;
    view = At<Viewport>(hood->object.viewport);
    view->target_offset.x = float(double(uint32_t(spec->words_72[1]) >> 1)) * kMillimeters;
    view = At<Viewport>(hood->object.viewport);
    view->target_offset.y = float(double(uint32_t(spec->words_72[2]) >> 1)) * kMillimeters;
  }
  game::CameraCurveLoad(g, reinterpret_cast<game::CameraCurve*>(hood->unknown_352), 0, 30);
  game::CameraTarget* tracked = TargetOf(&hood->object);
  CameraTargetTrack(g, tracked, At<game::Vehicle>(hood->object.car));
  hood->unknown_1088 = tracked->turn;
}

// ViewCamera2::Update (vtable slot 0, sub_82151F30): the nearest human car's
// position is read but not used, as the game does.
void HoodUpdate(Guest& g, game::GameObject1104* hood) {
  constexpr uint32_t kFrameBytes = 240;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  Vector* line = At<Vector>(frame.Local(80));
  Vector* place = At<Vector>(frame.Local(96));
  Matrix* moved = At<Matrix>(frame.Local(112));
  Scalar(g);
  moved->right.w = kOne;
  moved->up.w = kOne;
  moved->forward.w = kOne;
  moved->position.w = kOne;
  StoreIdentity(AddressOf(moved));
  game::CameraTarget* tracked = TargetOf(&hood->object);
  CameraTargetTrack(g, tracked, At<game::Vehicle>(hood->object.car));
  SetRaceLens(g, At<Viewport>(hood->object.viewport));
  game::MatrixMultiplyTranslation(g, moved, &tracked->rotation, &tracked->position);
  Viewport* view = At<Viewport>(hood->object.viewport);
  game::VectorTransform(g, &view->eye, moved, &view->eye_offset);  // Vec4::Transform
  view = At<Viewport>(hood->object.viewport);
  game::VectorTransform(g, &view->target, moved, &view->target_offset);
  view = At<Viewport>(hood->object.viewport);
  game::VectorTransform(g, &view->alternate_target, moved, &view->alternate_target_offset);
  view = At<Viewport>(hood->object.viewport);
  game::VectorTransform(g, &view->up, &tracked->rotation, &view->up_offset);
  Scalar(g);
  *place = tracked->position;
  const uint32_t nearest =
      AddressOf(game::NearestHumanVehicleTo(g, place, 1));  // Racers::NearestHumanVehicle
  const game::Vehicle* human = reinterpret_cast<const game::Vehicle*>(guest::Host(nearest));
  game::RigidBodyPosition(human->dynamics.body);  // RigidBody::Position
  Scalar(g);
  view = At<Viewport>(hood->object.viewport);
  line->w = kOne;
  const float eye_x = view->eye.x;
  line->x = view->target.x - eye_x;
  line->z = view->target.z - view->eye.z;
  line->y = view->target.y - view->eye.y;
  NormalizeInPlace(g, line, 0xEF);
  Scalar(g);
  view->reflection_center.x = eye_x + line->x;
  view->reflection_center.y = view->eye.y + line->y;
  view->reflection_center.z = view->eye.z + line->z;
  At<Viewport>(hood->object.viewport)->reflection_center.w = kOne;
}

// --- TV cameras (mode 4) ---

constexpr uint32_t kTvVtable = 0x820092F0;
constexpr uint32_t kTvChaseAngle = 2;  // The inner chase camera's.

// Each zone range's forks, read from the game's set-up code (one call each).
struct ZoneForks {
  uint32_t zone;
  std::initializer_list<int32_t> sections;
};
const ZoneForks kZoneForks[] = {
    {8, {247, 253, 258, 261, 269, 272, 277, 278, 285, 288, 280, 282}},
    {9, {181, 188, 194, 195, 205, 207, 210, 213, 217, 220, 221, 225}},
    {13, {103, 106}},
    {14, {91}},
    {16, {9, 11, 12, 15, 17, 19}},
    {17, {26}},
    {19, {2, 6}},
    {20, {152}},
    {21, {139, 142, 143, 146}},
    {22, {113, 116, 118}},
    {25, {31, 35, 37, 44, 42, 46}},
    {28, {57, 69, 71, 73, 74}},
};

// TvCamera::TvCamera (sub_82153280)
void TvConstruct(Guest& g, game::Member13360* tv, uint32_t viewport, uint32_t car) {
  tv->object.car = 0;
  tv->object.viewport = 0;
  tv->object.target.SetW(kOne);
  tv->object.vtable = kTvVtable;
  tv->view.eye.w = kOne;
  tv->view.target.w = kOne;
  tv->view.up.w = kOne;
  for (Buffer28& buffer : tv->buffers) {
    buffer.unknown_12 = -1;
    buffer.vtable = kPathBufferVtable;
    buffer.unknown_16 = -1;
    buffer.block = 0;
    buffer.unknown_24 = 0;
  }
  game::GameObject384* chase = &tv->unknown_43136;
  chase->object.car = 0;
  chase->object.viewport = 0;
  chase->object.target.SetW(kOne);
  chase->object.vtable = kChaseVtable;
  chase->unknown_352.w = kOne;
  tv->object.car = car;
  tv->object.viewport = viewport;
  const float width = float(double(ScreenWidth(g)));
  const float zoom = ZoomFromFov(g, double(kBaseFov), double(width));
  Viewport* view = At<Viewport>(tv->object.viewport);
  game::ViewportSetZoom(g, view, zoom);
  Scalar(g);
  view = At<Viewport>(tv->object.viewport);
  game::ViewportSetNearClip((view->unknown_1868 / view->unknown_1864) * zoom);
  CameraTargetTrack(g, TargetOf(&tv->object), At<game::Vehicle>(car));
  tv->unknown_448 = 0;
  chase->view_angle = kTvChaseAngle;
  ChaseConstruct(g, chase, viewport, car);
  constexpr uint32_t kFrameBytes = 160;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  game::RoutePoint* ends = At<game::RoutePoint>(frame.Local(80));  // Start, then end.
  for (uint32_t i = 0; i < tv->zone_count; i++) {
    const game::TvZoneRecord* record =
        At<game::TvZoneRecord>(*guest::Element<u32_be>(game::kTvZones, i));
    RouteRange* range = &tv->ranges[i];
    ends[0].slice = 0;
    ends[0].section = int16_t(record->first_section);
    ends[1].section = int16_t(record->last_section);
    const uint32_t sections =
        At<game::track_route::Route>(game::track_route::kRoute)->file->sections.address;
    ends[1].slice = int16_t(RouteSection(sections, int32_t(record->last_section))->slice_count - 1);
    game::RouteRangeInit(range, ends[0], ends[1]);  // RouteRange::Init
    for (const ZoneForks& forks : kZoneForks) {
      if (forks.zone == i) {
        for (int32_t section : forks.sections) {
          game::RouteRangeAddBranch(range, int32_t(section));  // RouteRange::AddBranch
        }
      }
    }
  }
}

// --- Scripted camera (mode 5) ---

// ScriptedShot::Init (sub_82154B00): the asset table is built in the stack
// frame as the original does; a kind past it reads on in the frame.
void ShotInit(Guest& g, game::ScriptedShot* shot, game::ShotScript* script) {
  constexpr uint32_t kFrameBytes = 192;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  const uint32_t table = frame.Local(80);
  for (uint32_t kind = 0; kind < game::kShotKinds; kind++) {
    *guest::Element<u32_be>(table, kind) = game::kFirstShotAsset + kind;
  }
  shot->kind = script->kind;
  shot->asset = *guest::Element<u32_be>(table, script->kind);
  shot->vehicle = script->vehicle;
  shot->fades.Reset();
  shot->time = 0;
  shot->flags = game::ScriptedShot::kStarted;
  const uint32_t cue = frame.Local(80);
  for (uint32_t i = 0; i < uint32_t(int32_t(script->fades.count)); i++) {
    CopyItem32(g, cue, &script->fades, i);
    InsertCopied(g, &shot->fades, cue, uint32_t(int32_t(shot->fades.count)));
  }
  AnimationLoad(g, shot->asset);
}

// --- ScriptedCamera::Start ---

namespace cutscene {

// `color` is used for each of red, green and blue.
struct ScriptCue {
  int32_t start;
  int32_t end;
  uint32_t kind;
  uint32_t color;
};
constexpr uint32_t kBlack = 0;
constexpr uint32_t kWhite = 255;

struct ScriptShot {
  uint32_t kind;  // ScriptedShot::kind
  uint32_t car;   // The cutscene's racer, 0 to 3.
  const ScriptCue* cues;
  size_t cue_count;
};

struct CameraScript {
  const ScriptShot* shots;
  size_t shot_count;
};

// Animation 0.
constexpr ScriptCue kScript0Shot0Cues[] = {
    {0, 29, FadeCue::kFadeIn, kBlack},
    {120, 149, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript0Shots[] = {
    {9, 0, kScript0Shot0Cues, std::size(kScript0Shot0Cues)},
};

// Animation 1.
constexpr ScriptCue kScript1Shot0Cues[] = {
    {0, 39, FadeCue::kFadeIn, kBlack},
    {90, 104, FadeCue::kFadeIn, kWhite},
    {105, 119, FadeCue::kFadeIn, kWhite},
    {120, 134, FadeCue::kFadeIn, kWhite},
    {210, 249, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript1Shots[] = {
    {8, 0, kScript1Shot0Cues, std::size(kScript1Shot0Cues)},
};

// Animation 2.
constexpr ScriptCue kScript2Shot0Cues[] = {
    {0, 39, FadeCue::kFadeIn, kBlack},
    {110, 124, FadeCue::kFadeIn, kWhite},
    {125, 139, FadeCue::kFadeIn, kWhite},
    {140, 155, FadeCue::kFadeIn, kWhite},
    {240, 269, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript2Shots[] = {
    {10, 0, kScript2Shot0Cues, std::size(kScript2Shot0Cues)},
};

// Animation 3, 6, 7.
constexpr ScriptCue kScript3Shot0Cues[] = {
    {0, 29, FadeCue::kFadeIn, kBlack},
    {50, 64, FadeCue::kFadeIn, kWhite},
    {65, 79, FadeCue::kFadeIn, kWhite},
    {80, 125, FadeCue::kFadeIn, kWhite},
};
constexpr ScriptCue kScript3Shot1Cues[] = {
    {30, 44, FadeCue::kFadeIn, kWhite},
    {45, 59, FadeCue::kFadeIn, kWhite},
    {60, 75, FadeCue::kFadeIn, kWhite},
    {210, 239, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript3Shots[] = {
    {11, 0, kScript3Shot0Cues, std::size(kScript3Shot0Cues)},
    {14, 1, kScript3Shot1Cues, std::size(kScript3Shot1Cues)},
};

// Animation 4, 19.
constexpr ScriptCue kScript4Shot0Cues[] = {
    {0, 29, FadeCue::kFadeIn, kBlack},
    {50, 64, FadeCue::kFadeIn, kWhite},
    {65, 79, FadeCue::kFadeIn, kWhite},
    {80, 125, FadeCue::kFadeIn, kWhite},
};
constexpr ScriptCue kScript4Shot1Cues[] = {
    {30, 44, FadeCue::kFadeIn, kWhite},
    {45, 59, FadeCue::kFadeIn, kWhite},
    {60, 75, FadeCue::kFadeIn, kWhite},
};
constexpr ScriptCue kScript4Shot2Cues[] = {
    {30, 44, FadeCue::kFadeIn, kWhite},
    {45, 59, FadeCue::kFadeIn, kWhite},
    {60, 75, FadeCue::kFadeIn, kWhite},
    {240, 269, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript4Shots[] = {
    {11, 0, kScript4Shot0Cues, std::size(kScript4Shot0Cues)},
    {12, 1, kScript4Shot1Cues, std::size(kScript4Shot1Cues)},
    {15, 2, kScript4Shot2Cues, std::size(kScript4Shot2Cues)},
};

// Animation 5.
constexpr ScriptCue kScript5Shot0Cues[] = {
    {0, 29, FadeCue::kFadeIn, kBlack},
    {50, 64, FadeCue::kFadeIn, kWhite},
    {65, 79, FadeCue::kFadeIn, kWhite},
    {80, 125, FadeCue::kFadeIn, kWhite},
};
constexpr ScriptCue kScript5Shot1Cues[] = {
    {30, 44, FadeCue::kFadeIn, kWhite},
    {45, 59, FadeCue::kFadeIn, kWhite},
    {60, 75, FadeCue::kFadeIn, kWhite},
};
constexpr ScriptCue kScript5Shot2Cues[] = {
    {30, 44, FadeCue::kFadeIn, kWhite},
    {45, 59, FadeCue::kFadeIn, kWhite},
    {60, 75, FadeCue::kFadeIn, kWhite},
};
constexpr ScriptCue kScript5Shot3Cues[] = {
    {30, 44, FadeCue::kFadeIn, kWhite},
    {45, 59, FadeCue::kFadeIn, kWhite},
    {60, 75, FadeCue::kFadeIn, kWhite},
    {240, 269, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript5Shots[] = {
    {11, 0, kScript5Shot0Cues, std::size(kScript5Shot0Cues)},
    {12, 1, kScript5Shot1Cues, std::size(kScript5Shot1Cues)},
    {13, 2, kScript5Shot2Cues, std::size(kScript5Shot2Cues)},
    {15, 3, kScript5Shot3Cues, std::size(kScript5Shot3Cues)},
};

// Animation 8, 9, 10, 16, 17, 18.
constexpr ScriptCue kScript8Shot0Cues[] = {
    {0, 39, FadeCue::kFadeIn, kBlack},
    {145, 154, FadeCue::kFadeIn, kWhite},
    {155, 164, FadeCue::kFadeIn, kWhite},
    {310, 319, FadeCue::kFadeIn, kWhite},
    {320, 329, FadeCue::kFadeIn, kWhite},
    {330, 344, FadeCue::kFadeIn, kWhite},
    {450, 509, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript8Shots[] = {
    {0, 0, kScript8Shot0Cues, std::size(kScript8Shot0Cues)},
};

// Animation 11, 12, 13, 23, 24, 25.
constexpr ScriptCue kScript11Shot0Cues[] = {
    {0, 39, FadeCue::kFadeIn, kBlack},
    {330, 344, FadeCue::kFadeIn, kWhite},
    {345, 359, FadeCue::kFadeIn, kWhite},
    {360, 374, FadeCue::kFadeIn, kWhite},
    {450, 509, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript11Shots[] = {
    {1, 0, kScript11Shot0Cues, std::size(kScript11Shot0Cues)},
};

// Animation 14, 15.
constexpr ScriptCue kScript14Shot0Cues[] = {
    {0, 39, FadeCue::kFadeIn, kBlack},
    {90, 99, FadeCue::kFadeOut, kWhite},
    {100, 109, FadeCue::kFadeIn, kWhite},
    {160, 169, FadeCue::kFadeOut, kWhite},
    {170, 179, FadeCue::kFadeIn, kWhite},
    {230, 239, FadeCue::kFadeOut, kWhite},
    {240, 249, FadeCue::kFadeIn, kWhite},
    {280, 289, FadeCue::kFadeOut, kWhite},
    {290, 299, FadeCue::kFadeIn, kWhite},
    {330, 339, FadeCue::kFadeOut, kWhite},
    {340, 349, FadeCue::kFadeIn, kWhite},
    {450, 509, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript14Shots[] = {
    {3, 0, kScript14Shot0Cues, std::size(kScript14Shot0Cues)},
};

// Animation 20, 21, 22.
constexpr ScriptCue kScript20Shot0Cues[] = {
    {0, 39, FadeCue::kFadeIn, kBlack},
    {145, 154, FadeCue::kFadeIn, kWhite},
    {155, 164, FadeCue::kFadeIn, kWhite},
    {310, 319, FadeCue::kFadeIn, kWhite},
    {320, 329, FadeCue::kFadeIn, kWhite},
    {330, 354, FadeCue::kFadeIn, kWhite},
    {450, 509, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript20Shots[] = {
    {5, 0, kScript20Shot0Cues, std::size(kScript20Shot0Cues)},
};

// Animation 26.
constexpr ScriptCue kScript26Shot0Cues[] = {
    {0, 39, FadeCue::kFadeIn, kBlack},
    {110, 119, FadeCue::kFadeOut, kWhite},
    {120, 129, FadeCue::kFadeIn, kWhite},
    {230, 239, FadeCue::kFadeOut, kWhite},
    {240, 249, FadeCue::kFadeIn, kWhite},
    {280, 289, FadeCue::kFadeOut, kWhite},
    {290, 299, FadeCue::kFadeIn, kWhite},
    {330, 339, FadeCue::kFadeOut, kWhite},
    {340, 349, FadeCue::kFadeIn, kWhite},
    {450, 509, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript26Shots[] = {
    {2, 0, kScript26Shot0Cues, std::size(kScript26Shot0Cues)},
};

// Animation 27.
constexpr ScriptCue kScript27Shot0Cues[] = {
    {0, 39, FadeCue::kFadeIn, kBlack},
    {240, 329, FadeCue::kFadeOut, kWhite},
    {330, 349, FadeCue::kFadeIn, kWhite},
    {450, 509, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript27Shots[] = {
    {4, 0, kScript27Shot0Cues, std::size(kScript27Shot0Cues)},
};

// Animation 28.
constexpr ScriptCue kScript28Shot0Cues[] = {
    {0, 39, FadeCue::kFadeIn, kBlack},
    {60, 84, FadeCue::kFadeOut, kBlack},
    {100, 149, FadeCue::kFadeIn, kBlack},
    {150, 174, FadeCue::kFadeOut, kBlack},
    {190, 209, FadeCue::kFadeIn, kBlack},
    {480, 509, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript28Shots[] = {
    {6, 0, kScript28Shot0Cues, std::size(kScript28Shot0Cues)},
};

// Animation 29.
constexpr ScriptCue kScript29Shot0Cues[] = {
    {0, 39, FadeCue::kFadeIn, kBlack},
    {70, 79, FadeCue::kFadeIn, kWhite},
    {80, 89, FadeCue::kFadeIn, kWhite},
    {120, 129, FadeCue::kFadeIn, kWhite},
    {130, 139, FadeCue::kFadeIn, kWhite},
    {140, 149, FadeCue::kFadeIn, kWhite},
    {180, 189, FadeCue::kFadeIn, kWhite},
    {190, 199, FadeCue::kFadeIn, kWhite},
    {210, 219, FadeCue::kFadeIn, kWhite},
    {220, 229, FadeCue::kFadeIn, kWhite},
    {230, 239, FadeCue::kFadeIn, kWhite},
    {240, 249, FadeCue::kFadeIn, kWhite},
    {340, 349, FadeCue::kFadeIn, kWhite},
    {355, 364, FadeCue::kFadeIn, kWhite},
    {480, 509, FadeCue::kFadeOut, kBlack},
};
constexpr ScriptShot kScript29Shots[] = {
    {7, 0, kScript29Shot0Cues, std::size(kScript29Shot0Cues)},
};

// By animation.
constexpr CameraScript kScripts[] = {
    {kScript0Shots, std::size(kScript0Shots)},  // 0
    {kScript1Shots, std::size(kScript1Shots)},  // 1
    {kScript2Shots, std::size(kScript2Shots)},  // 2
    {kScript3Shots, std::size(kScript3Shots)},  // 3
    {kScript4Shots, std::size(kScript4Shots)},  // 4
    {kScript5Shots, std::size(kScript5Shots)},  // 5
    {kScript3Shots, std::size(kScript3Shots)},  // 6
    {kScript3Shots, std::size(kScript3Shots)},  // 7
    {kScript8Shots, std::size(kScript8Shots)},  // 8
    {kScript8Shots, std::size(kScript8Shots)},  // 9
    {kScript8Shots, std::size(kScript8Shots)},  // 10
    {kScript11Shots, std::size(kScript11Shots)},  // 11
    {kScript11Shots, std::size(kScript11Shots)},  // 12
    {kScript11Shots, std::size(kScript11Shots)},  // 13
    {kScript14Shots, std::size(kScript14Shots)},  // 14
    {kScript14Shots, std::size(kScript14Shots)},  // 15
    {kScript8Shots, std::size(kScript8Shots)},  // 16
    {kScript8Shots, std::size(kScript8Shots)},  // 17
    {kScript8Shots, std::size(kScript8Shots)},  // 18
    {kScript4Shots, std::size(kScript4Shots)},  // 19
    {kScript20Shots, std::size(kScript20Shots)},  // 20
    {kScript20Shots, std::size(kScript20Shots)},  // 21
    {kScript20Shots, std::size(kScript20Shots)},  // 22
    {kScript11Shots, std::size(kScript11Shots)},  // 23
    {kScript11Shots, std::size(kScript11Shots)},  // 24
    {kScript11Shots, std::size(kScript11Shots)},  // 25
    {kScript26Shots, std::size(kScript26Shots)},  // 26
    {kScript27Shots, std::size(kScript27Shots)},  // 27
    {kScript28Shots, std::size(kScript28Shots)},  // 28
    {kScript29Shots, std::size(kScript29Shots)},  // 29
};

// -1: none.
int32_t AnimationForItem(int32_t item) {
  constexpr int32_t kItems386[14] = {19, 19, 19, 14, 15, 27, 20, 23, 24, 25, 21, 22, 28, 29};
  constexpr int32_t kItems376[10] = {8, 9, 10, 11, 12, 13, 26, 16, 17, 18};
  if (item == -1) {
    return 0;
  }
  if (item == 27 || item == 28) {
    return 6;
  }
  if (item == 181 || item == 182) {
    return 7;
  }
  if (item >= 376 && item <= 385) {
    return kItems376[item - 376];
  }
  if (item >= 386 && item <= 399) {
    return kItems386[item - 386];
  }
  return -1;
}

// RivalLogo::Open's logo per animation (-1 none). Animation 1's logo 0
// shows the rival's texture.
constexpr int32_t kLogos[30] = {-1, 0, 3,  -1, -1, -1, 1,  2,  4,  5,  6,  7,  8,  9,  18,
                                19, 15, 16, 17, 20, 10, 11, 12, 22, 23, 24, 13, 21, 14, -1};
// Items whose rival has a logo texture, by texture.
constexpr int32_t kTextureItems[] = {
    0,   5,   12,  20,  23,  29,  36,  44,  47,  53,  58,  65,  72,  78,  83,  92,
    96,  104, 115, 119, 126, 133, 142, 150, 156, 159, 168, 175, 186, 195, 200, 210,
    217, 222, 228, 232, 241, 245, 253, 262, 272, 277, 282, 289, 297, 304};

struct CutsceneRacer {
  int16_t item = -1;
  int8_t item_kind = -1;
  uint32_t car = 0;  // A vehicle's address.
};

}  // namespace cutscene

// ScriptedCamera::Start (Cutscene::Cutscene, sub_82154C58): the first
// racer's item (else its item kind) picks the animation.
uint32_t ScriptedStart(Guest& g, game::Member56896* scripted, uint32_t viewport, uint32_t car) {
  constexpr int kMostRacers = 4;
  // The original's frame, reserved first so the callees' records sit as they
  // did: the shot built at +784 keeps the frame's words where ScriptedShot::Init
  // leaves them (its unused fade slots), and List16::Insert608 copies them.
  guest::StackFrame frame(g.ctx, 1632);
  game::ConstructScriptedCamera(scripted);  // Member56896::Member56896
  scripted->object.car = car;
  scripted->object.viewport = viewport;
  const float width = float(double(ScreenWidth(g)));
  const float zoom = ZoomFromFov(g, double(kBaseFov), double(width));
  Viewport* view = At<Viewport>(scripted->object.viewport);
  game::ViewportSetZoom(g, view, zoom);
  Scalar(g);
  view = At<Viewport>(scripted->object.viewport);
  game::ViewportSetNearClip((view->unknown_1868 / view->unknown_1864) * zoom);
  CameraTargetTrack(g, TargetOf(&scripted->object), At<game::Vehicle>(car));
  scripted->animation = -1;
  scripted->shot_frame = 0;
  scripted->shot = 0;
  scripted->fades.Reset();
  scripted->shots.Reset();
  scripted->pad_lock = 0;
  FreeAllAnimations(g);
  TheCameraAnimations()->count = 0;  // CameraAnims::Clear

  cutscene::CutsceneRacer racers[kMostRacers];
  int count = 0;
  const uint32_t save = AddressOf(game::SaveDataOf(0));
  game::CareerStage(At<game::SaveData>(save));  // Its answer isn't read.
  game::Stage* stage = At<game::Stage>(frame.Local(1392));
  game::Stages* stages = &GetRaceData()->stages;
  game::StagesCopy(g, stage, stages, int32_t(stages->unknown_804));
  for (int32_t i = 0; i < int32_t(stage->unknown_76); i++) {
    const int32_t number = stage->pairs[i].unknown_0;
    const game::RacerRecord* record = &GetRaceData()->racers.records[number];
    if ((record->car.unknown_3888 & kRacerInIntro) == 0) {
      continue;
    }
    cutscene::CutsceneRacer racer;
    int16_t race_kind = -1;
    bool shown_first = false;
    for (int32_t k = 0; k < game::RaceRacerCount(); k++) {
      const game::RaceRacer* entry = (*At<guest::ptr<game::RaceRacers>>(game::kRaceRacers))->racers[k];
      if (number == entry->record) {
        racer.car = AddressOf(game::VehicleGet(uint32_t(entry->vehicle)));
        shown_first = (entry->flags & kRacerShownFirst) != 0;
        break;
      }
    }
    const int32_t item = record->unknown_3912;
    if (item >= 0) {
      const game::ItemRecord* data =
          game::DataItem(item);  // DataTables::Item
      racer.item_kind = data->kind;
      race_kind = data->race_kind;
    }
    racer.item = int16_t(item);
    // More than four: the original writes past its table; they're left out.
    if (count == kMostRacers) {
      continue;
    }
    if (shown_first && (race_kind == 1 || race_kind == 3)) {
      for (int j = count; j > 0; j--) {
        racers[j] = racers[j - 1];
      }
      racers[0] = racer;
    } else {
      racers[count] = racer;
    }
    count += 1;
  }

  int32_t animation = cutscene::AnimationForItem(racers[0].item);
  if (animation == -1) {
    const uint32_t kind = uint32_t(int32_t(racers[0].item_kind));
    animation = kind == 0 ? 0 : kind == 1 ? 2 : kind == 2 ? 1 : -1;
  }
  scripted->animation = animation;
  if (animation == -1) {
    return AddressOf(scripted);
  }

  // Unused fade slots hold what the frame held, as in the original; the
  // lists are read by their count.
  const cutscene::CameraScript& script = cutscene::kScripts[animation];
  const uint32_t cue_address = frame.Local(80);
  game::ShotScript* shot_script = At<game::ShotScript>(frame.Local(112));
  game::ScriptedShot* shot = At<game::ScriptedShot>(frame.Local(784));
  for (size_t s = 0; s < script.shot_count; s++) {
    const cutscene::ScriptShot& script_shot = script.shots[s];
    shot_script->kind = script_shot.kind;
    shot_script->vehicle = racers[script_shot.car].car;
    shot_script->fades.Reset();
    for (size_t c = 0; c < script_shot.cue_count; c++) {
      const cutscene::ScriptCue& cue = script_shot.cues[c];
      FadeCue* fade = At<FadeCue>(cue_address);
      fade->start = cue.start;
      fade->end = cue.end;
      fade->kind = cue.kind;
      fade->arguments[0] = cue.color;
      fade->arguments[1] = cue.color;
      fade->arguments[2] = cue.color;
      fade->frame = 0;
      fade->hold = 0;
      InsertCopied(g, &shot_script->fades, cue_address,
                   uint32_t(int32_t(shot_script->fades.count)));  // List16::Insert32
    }
    ShotInit(g, shot, shot_script);
    InsertCopied(g, &scripted->shots, AddressOf(shot),
                 uint32_t(int32_t(scripted->shots.count)));  // List16::Insert608
  }

  int32_t texture = -1;
  if (animation == 1) {
    for (size_t t = 0; t < std::size(cutscene::kTextureItems); t++) {
      if (cutscene::kTextureItems[t] == racers[0].item) {
        texture = int32_t(t);
        break;
      }
    }
  }
  ConstructRivalLogo(&scripted->logo);
  RivalLogoOpen(g, &scripted->logo, cutscene::kLogos[animation], uint32_t(texture));
  return AddressOf(scripted);
}

// ScriptedShot::Step (sub_821537E8): returns the shot's flags. The
// animation's x and z are swapped onto the car's body matrix. With no target
// object the target is whatever the stack holds, as the game does.
uint32_t ShotStep(Guest& g, game::ScriptedShot* shot, game::ViewportView* view) {
  constexpr uint32_t kFrameBytes = 304;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  Matrix* car = At<Matrix>(frame.Local(80));
  AnimView* camera = At<AnimView>(frame.Local(144));
  Scalar(g);
  camera->target.w = kOne;
  camera->eye.w = kOne;
  if (!EvaluateAnimation(g, camera, shot->asset, uint32_t(int32_t(shot->time)))) {
    shot->flags = game::ScriptedShot::kLoading;
    return shot->flags;
  }
  shot->flags = (shot->flags & ~uint32_t(game::ScriptedShot::kStarted | game::ScriptedShot::kLoading |
                                         game::ScriptedShot::kEnded)) |
                game::ScriptedShot::kPlaying;
  game::Vehicle* vehicle = VehicleAt(shot->vehicle);
  *car = *RigidBodyMatrix(vehicle->dynamics.body);  // RigidBody::Matrix
  Scalar(g);
  camera->target.z = camera->target.z * kMinusOne;
  camera->eye.z = camera->eye.z * kMinusOne;
  game::Vec3SwapXZ(&camera->eye);
  game::Vec3SwapXZ(&camera->target);
  game::VectorTransform(g, &view->eye, car, &camera->eye);  // Vec4::Transform
  game::VectorTransform(g, &view->target, car, &camera->target);
  Scalar(g);
  view->roll = camera->roll * kDegreesToRadians;
  view->fov = camera->zoom;
  for (uint32_t i = 0; i < uint32_t(int32_t(shot->fades.count)); i++) {
    FadeCueStep(g, shot->fades.ItemAtPosition(i));
  }
  if ((shot->flags & game::ScriptedShot::kPaused) == 0) {
    shot->time += 1;
  }
  const float duration = AnimationDuration(shot->asset);
  if (!(duration > float(int32_t(shot->time)))) {
    shot->flags = game::ScriptedShot::kEnded;
  }
  return shot->flags;
}

// Scripted cameras whose view switches at their next update (by address):
// a shot ended (its last frame is written on the tick the index steps), or a
// next/previous camera pick (shown by the next update).
std::unordered_map<uint32_t, bool> g_scripted_cut_pending;

// ScriptedCamera::Step (sub_82153A10): false once the last shot ends. The
// view lives in the original's stack frame: the shot's frame below it reads
// what the logo's calls left on the stack.
bool ScriptedStep(Guest& g, game::Member56896* scripted) {
  constexpr uint32_t kFrameBytes = 192;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  game::ViewportView* view = At<game::ViewportView>(frame.Local(80));
  bool running = true;
  Scalar(g);
  view->eye.w = kOne;
  view->target.w = kOne;
  view->up.w = kOne;
  RivalLogo* logo = &scripted->logo;
  if ((logo->flags & RivalLogo::kClosed) == 0) {
    RivalLogoPlay(g, logo);
    if ((logo->flags & RivalLogo::kShown) == 0) {
      return true;
    }
  }
  if (!(uint32_t(int32_t(scripted->shots.count)) > scripted->shot) || scripted->pad_lock != 0) {
    return running;
  }
  game::ScriptedShot* shot = scripted->shots.ItemAtPosition(scripted->shot);
  const uint32_t flags = ShotStep(g, shot, view);
  if ((flags & game::ScriptedShot::kEnded) != 0) {
    scripted->shot += 1;
    g_scripted_cut_pending[AddressOf(scripted)] = true;
    if (!(uint32_t(int32_t(scripted->shots.count)) > scripted->shot)) {
      running = false;
      RivalLogoClose(g, logo);
    }
  }
  if ((flags & game::ScriptedShot::kLoading) != 0) {
    return running;
  }
  Viewport* viewport = At<Viewport>(scripted->object.viewport);
  game::ViewportSetZoom(g, viewport, float(view->fov));
  Scalar(g);
  game::ViewportSetNearClip((viewport->unknown_1868 / viewport->unknown_1864) * view->fov);
  game::ViewportSetRoll(viewport, float(view->roll));
  Scalar(g);
  viewport->eye = view->eye;
  viewport->target = view->target;
  viewport->up = viewport->up_offset;
  viewport->reflection_center = scripted->object.target.position;
  if ((logo->flags & RivalLogo::kShown) != 0) {
    guest::ReturnAddress from(g, kRivalLogoDrawReturn);
    subtick::PerFrameLogic_DrawRivalLogo(g, AddressOf(logo));  // RivalLogo::Draw
  }
  scripted->shot_frame += 1;
  return running;
}

// ScriptedCamera::NextCamera, PreviousCamera (sub_82153BE0, sub_82153CA8)
game::ScriptedShot* CurrentShot(game::Member56896* scripted) {
  if (!(uint32_t(int32_t(scripted->shots.count)) > scripted->shot)) {
    return nullptr;
  }
  game::ScriptedShot* shot = scripted->shots.ItemAtPosition(scripted->shot);
  if ((shot->flags & game::ScriptedShot::kPlaying) == 0) {
    return nullptr;
  }
  return shot;
}

void StepShotFades(game::ScriptedShot* shot, int32_t step) {
  for (uint32_t i = 0; i < uint32_t(int32_t(shot->fades.count)); i++) {
    shot->fades.ItemAtPosition(i)->frame += step;
  }
}

// ScriptedCamera::OnPad (vtable slot 1, sub_82154230): calls through the
// guest functions, as the game does.
void ScriptedOnPad(Guest& g, game::Member56896* scripted) {
  const game::ActionMapperEntry* pad = guest::Element<game::ActionMapperEntry>(kPads, *At<u32_be>(kPadIndex));
  scripted->pad_lock = 1;
  const uint32_t buttons[] = {kButtonNextCamera, kButtonPreviousCamera};
  for (uint32_t button : buttons) {
    if (pad->disabled == kPadNoButtons) {
      continue;
    }
    void* device = pad->mapper.get();
    if ((g.CallVirtual(device, kPadButtonSlot, button) & 0xFF) == 0) {
      continue;
    }
    if (button == kButtonNextCamera) {
      game::ScriptedNextCamera(scripted);  // ScriptedCamera::NextCamera
    } else {
      game::ScriptedPreviousCamera(scripted);  // ScriptedCamera::PreviousCamera
    }
    scripted->pad_lock = 0;
  }
}

// ScriptedCamera::Update (vtable slot 0, sub_821541E0)
void ScriptedUpdate(Guest& g, game::Member56896* scripted) {
  bool& cut_pending = g_scripted_cut_pending[AddressOf(scripted)];
  if (cut_pending) {
    cut_pending = false;
    game::NoteCameraCut(game::CameraCut::kScriptedShot);
  }
  if (scripted->animation != -1) {
    // Keeps Step's frame where the original's call puts it.
    constexpr uint32_t kFrameBytes = 96;
    guest::StackFrame frame(g.ctx, kFrameBytes);
    if (ScriptedStep(g, scripted)) {
      return;
    }
  }
  GetRaceData()->camera_flags |= kScriptedDone;
}

// --- TV camera route steps ---

// Unscaled, unlike Key::Value.
float RawPathValue(Guest& g, const PathValue& value, double t) {
  float result = kZero;
  if (value.kind == PathValue::kConstant) {
    result = value.Constant();
  } else if (value.kind == PathValue::kCurve) {
    result = CurveEvaluate(g, At<CurveKey>(value.value), t);
  }
  Scalar(g);
  return result;
}

// CameraPath::Evaluate's stack frame.
struct PathEvaluateFrame {
  uint8_t linkage[96];
  Vector route_point;
  Vector eye_offset;
  Vector target_offset;
  Vector direction;
  uint8_t unknown_160[112];
};
GUEST_OFFSET(PathEvaluateFrame, route_point, 96);
GUEST_OFFSET(PathEvaluateFrame, direction, 144);
GUEST_SIZE(PathEvaluateFrame, 272);

constexpr float kNegativeDegreesToRadians = std::bit_cast<float>(0xBC8EFA35u);  // 0x820027F4
constexpr float kPathZoom = 32000.0f;                                            // 0x820027F0
constexpr float kFlipZ = -1.0f;                                                  // 0x82001BD8

// `to` is scaled in place first.
void BlendToward(Vector* point, Vector* to, float weight) {
  const float keep = kOne - weight;
  point->x = point->x * keep;
  point->y = point->y * keep;
  point->z = point->z * keep;
  to->x = to->x * weight;
  to->y = to->y * weight;
  to->z = to->z * weight;
  point->x = point->x + to->x;
  point->y = point->y + to->y;
  point->z = point->z + to->z;
}

// Part of CameraPath::Evaluate: blends an eye or target toward its offset
// from the anchor.
bool BlendRouteOffset(Guest& g, const PathPoint& path, Vector* point, Vector* offset,
                      const game::PathAnchor* anchor, double t) {
  const float weight = RawPathValue(g, path.route_weight, t);
  if (weight == kZero) {
    return false;
  }
  offset->w = kOne;
  PathVectorAt(g, path.route_offset, offset, t);
  game::Vec3SwapXZ(offset);
  game::VectorTransform(g, offset, &anchor->rotation, offset);  // Vec4::Transform
  Scalar(g);
  offset->x = anchor->position.x + offset->x;
  offset->y = anchor->position.y + offset->y;
  offset->z = anchor->position.z + offset->z;
  BlendToward(point, offset, weight);
  return true;
}

// Part of CameraPath::Evaluate: blends an eye or target toward a spline
// point along the range. The target's multiplies in the other order (w x).
bool BlendSplinePoint(Guest& g, const PathPoint& path, Vector* point, PathEvaluateFrame* frame,
                      RouteRange* range, double t, bool weight_first) {
  const float weight = RawPathValue(g, path.unknown_80, t);
  if (weight == kZero) {
    return false;
  }
  PathVectorAt(g, path.unknown_56, &frame->direction, t);
  game::Vec3SwapXZ(&frame->direction);
  const float distance = RawPathValue(g, path.unknown_88, t);
  const int32_t slices = base::TruncateToInt32(distance);
  const game::RoutePoint at = RangeAdvance(range, slices);
  const float rest = distance - float(double(int64_t(slices)));
  RoutePoint(g, &frame->route_point, game::track_route::Pack(at), &frame->direction, double(rest));
  Scalar(g);
  if (!weight_first) {
    BlendToward(point, &frame->route_point, weight);
    return true;
  }
  const float keep = kOne - weight;
  const float px = weight * frame->route_point.x;
  const float py = frame->route_point.y * weight;
  const float pz = frame->route_point.z * weight;
  point->x = point->x * keep;
  point->y = point->y * keep;
  point->z = point->z * keep;
  point->x = point->x + px;
  point->y = point->y + py;
  point->z = point->z + pz;
  return true;
}

// CameraPath::Evaluate (sub_820AC200): t is clamped, NaN kept. An eye or
// target not blended keeps its key's point with z flipped.
void PathEvaluate(Guest& g, const PathKey* key, game::ViewportView* view, RouteRange* range,
                  const game::PathAnchor* anchor, double t) {
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(PathEvaluateFrame)));
  PathEvaluateFrame* frame = At<PathEvaluateFrame>(stack.Local(0));
  Scalar(g);
  frame->route_point.w = kOne;
  frame->direction.w = kOne;
  if (t < double(kZero)) {
    t = double(kZero);
  } else if (t > double(kOne)) {
    t = double(kOne);
  }
  view->roll = RawPathValue(g, key->fov, t) * kNegativeDegreesToRadians;
  view->fov = kPathZoom / RawPathValue(g, key->zoom, t);
  PathVectorAt(g, key->eye.position, &view->eye, t);
  PathVectorAt(g, key->target.position, &view->target, t);
  bool eye_moved = BlendRouteOffset(g, key->eye, &view->eye, &frame->eye_offset, anchor, t);
  bool target_moved = BlendRouteOffset(g, key->target, &view->target, &frame->target_offset, anchor, t);
  eye_moved |= BlendSplinePoint(g, key->eye, &view->eye, frame, range, t, false);
  target_moved |= BlendSplinePoint(g, key->target, &view->target, frame, range, t, true);
  if (!eye_moved) {
    view->eye.z = MultiplyKeepingNaN(view->eye.z, kFlipZ);
  }
  if (!target_moved) {
    view->target.z = MultiplyKeepingNaN(view->target.z, kFlipZ);
  }
}

// The dot of x, y and z, read from element 0 (lane 3) as the game does: the hardware
// can leave a different NaN in lanes 0 and 1 than in 2 and 3.
float RouteDot(Guest& g, float ax, float ay, float az, float bx, float by, float bz) {
  g.ctx.fpscr.enableFlushModeUnconditional();
  const simde__m128 a = simde_mm_set_ps(ax, ay, az, 1.0f);
  const simde__m128 b = simde_mm_set_ps(bx, by, bz, 1.0f);
  const simde__m128 sum = simde_mm_dp_ps(a, b, 0xEF);
  const float dot = simde_mm_cvtss_f32(simde_mm_shuffle_ps(sum, sum, 0xFF));
  g.ctx.fpscr.disableFlushModeUnconditional();
  return dot;
}

// Projects a point onto the line through a slice's two edge points.
struct RoutePoint3 {
  float x, y, z;
};
RoutePoint3 ProjectOnEdges(Guest& g, const game::track_route::Section* section, int32_t slice,
                           float px, float py, float pz) {
  const game::track_route::Point3& a = section->Edge1(slice);
  const game::track_route::Point3& b = section->Edge2(slice);
  const float ax = a.x, ay = a.y, az = a.z;
  const float dx = px - ax, dy = py - ay, dz = pz - az;
  const float ex = b.x - ax, ey = b.y - ay, ez = b.z - az;
  const float along = RouteDot(g, ex, ey, ez, dx, dy, dz);
  const float length = RouteDot(g, ex, ey, ez, ex, ey, ez);
  const float t = along / length;
  const float sx = ex * t, sy = ey * t, sz = ez * t;
  return {sx + ax, sy + ay, sz + az};
}

// TrackRoute::SliceFraction (sub_820F9A28): 0 at `place`'s slice, 1 at the
// next (across a section end by link 0).
float SliceFraction(Guest& g, const game::track_route::Place* place, const Vector* point) {
  namespace route = game::track_route;
  const route::Route* track = At<route::Route>(route::kRoute);
  const uint16_t section = uint16_t(place->section);
  const int16_t slice = place->slice;
  const float px = point->x, py = point->y, pz = point->z;
  const route::Section* here = track->SectionAt(section);
  const bool last_slice = !(here->slice_count > slice + 1);
  g.ctx.fpscr.disableFlushModeUnconditional();
  const RoutePoint3 from = ProjectOnEdges(g, here, slice, px, py, pz);

  uint16_t next_section = section;
  int16_t next_slice = int16_t(slice + 1);
  if (last_slice) {
    next_section = uint16_t(route::Link(track, section, 0));
    next_slice = 0;
  }
  const RoutePoint3 to = ProjectOnEdges(g, track->SectionAt(next_section), next_slice, px, py, pz);
  const float sx = to.x - from.x, sy = to.y - from.y, sz = to.z - from.z;
  const float qx = px - from.x, qy = py - from.y, qz = pz - from.z;
  const float along = RouteDot(g, sx, sy, sz, qx, qy, qz);
  const float length = RouteDot(g, sx, sy, sz, sx, sy, sz);
  return along / length;
}

// --- Front end cameras ---

// Draw state the front end views set (writable).
constexpr uint32_t kCommandList = 0x8296DD78;
constexpr uint32_t kDrawRenderer = 0x8296DD7C;
constexpr uint32_t kDrawFloat = 0x8296DD54;
constexpr uint32_t kMainPass = 0x826AA8E0;  // Camera pass 0.
constexpr uint32_t kSceneEye = 0x8264EA40;  // Vector: the eye the scene's lights use.
constexpr float kFrontEndNearClip = std::bit_cast<float>(0x3C23D70Au);  // 0x820021EC, 0.01
constexpr float kZoomWidth = 640.0f;                                     // 0x82009DF8
constexpr float kCourseViewFar = 5000.0f;                                // 0x82001FA4

const Matrix kIdentity{{1.0f, 0.0f, 0.0f, 0.0f},
                       {0.0f, 1.0f, 0.0f, 0.0f},
                       {0.0f, 0.0f, 1.0f, 0.0f},
                       {0.0f, 0.0f, 0.0f, 1.0f}};

void SetDrawTargets(Guest& g) {
  const uint32_t scene = g.CallVirtual(At<void>(*At<u32_be>(game::kRenderManager)), game::RenderManagerSlots::kScene);
  const uint32_t renderer = g.CallVirtual(At<void>(scene), game::RenderSceneSlots::kRenderQueue);
  const uint32_t scene_2 = g.CallVirtual(At<void>(*At<u32_be>(game::kRenderManager)), game::RenderManagerSlots::kScene);
  const uint32_t commands = g.CallVirtual(At<void>(scene_2), game::RenderSceneSlots::kCommandList);
  *At<u32_be>(kCommandList) = commands;
  *At<u32_be>(kDrawRenderer) = renderer;
  *At<f32_be>(kDrawFloat) = 0.0f;
}

// CRT sin, cos or tan.
float Trig(Guest& g, double (*function)(Guest&, double), float angle) {
  g.ctx.f1.f64 = double(angle);
  g.ctx.f1.f64 = function(g, g.ctx.f1.f64);
  Scalar(g);
  return float(g.ctx.f1.f64);
}

// GarageCamera::Update's stack frame.
struct GarageCameraFrame {
  uint8_t linkage[80];
  Vector eye;
  Vector target;
  Matrix identity;
  Matrix placement;
  uint8_t unknown_240[32];
};
GUEST_OFFSET(GarageCameraFrame, eye, 80);
GUEST_OFFSET(GarageCameraFrame, placement, 176);
GUEST_SIZE(GarageCameraFrame, 272);

// GarageCamera::Update (sub_82179EE8)
void GarageCameraUpdate(Guest& g, game::GarageCamera* camera) {
  SetDrawTargets(g);
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(GarageCameraFrame)));
  GarageCameraFrame* frame = At<GarageCameraFrame>(stack.Local(0));
  frame->target = camera->target;
  frame->eye = camera->eye;
  Viewport* viewport = GetViewports()->players[0];
  frame->eye.y = Trig(g, game::crt::Sin, camera->pitch) * camera->distance;  // sin
  frame->eye.z = Trig(g, game::crt::Cos, camera->pitch) * camera->distance;  // cos
  frame->eye.x = Trig(g, game::crt::Sin, camera->yaw) * frame->eye.z;
  const float cos_yaw = Trig(g, game::crt::Cos, camera->yaw);
  frame->eye.z = cos_yaw * frame->eye.z;
  const float zoom = kZoomWidth / Trig(g, game::crt::Tan, camera->field_of_view * kDegreesToRadians);  // tan
  camera->zoom = zoom;
  game::ViewportSetZoom(g, viewport, zoom);
  game::ViewportSetNearClip(kFrontEndNearClip);
  game::ViewportSetRoll(viewport, float(camera->roll));
  frame->identity = kIdentity;
  frame->placement = frame->identity;
  frame->placement.position.x = camera->position.x;
  frame->placement.position.y = camera->position.y;
  frame->placement.position.z = camera->position.z;
  game::VectorTransform(g, &frame->eye, &frame->placement, &frame->eye);  // Vec4::Transform
  game::VectorTransform(g, &frame->target, &frame->placement, &frame->target);
  game::ViewportLookAt(g, viewport, &frame->eye, &frame->target);  // Viewport::LookAt
  game::CameraPassSetFromViewport(g, At<game::CameraPass>(kMainPass), 0, 0);
  game::CameraPassEnable(At<game::CameraPass>(kMainPass));          // CameraPass::Enable
  *At<Vector>(kSceneEye) = frame->eye;
}

// A garage camera preset, copied in by GarageStage::SetCameraPreset.
struct GarageCameraPreset {
  uint8_t unknown_0[4];
  f32_be pitch;
  f32_be distance;
  f32_be field_of_view;  // Degrees.
  Vector turn;           // To the camera's +240 (its z the roll).
  Vector position;       // Where the camera orbits.
  Vector stage_point;    // To the stage's pose angles.
};
GUEST_OFFSET(GarageCameraPreset, turn, 16);
GUEST_SIZE(GarageCameraPreset, 64);

constexpr uint32_t kCarScene = 0x826B2B24;  // [it] the car scene (writable)
constexpr uint32_t kStagePool = 7;          // The car scene's pool the stage's model is in.
constexpr uint32_t kGarageCameraTurn = 240;  // GarageCamera's +240: 16 bytes, roll at +248.

// GarageStage::SetCameraPreset (sub_8217B198): `preset` is a stage command
// minus 14. Held until the camera shows. The camera snaps to the preset: a
// camera cut. A preset missing for the car's block reads from address 0, as
// the game does.
void GarageSetCameraPreset(Guest& g, game::GarageStage* stage, int32_t preset,
                           uint32_t scene_model) {
  game::GarageCamera* camera = &stage->camera;
  if (camera->shown == 0) {
    stage->pending_camera_preset = preset;
    return;
  }
  const game::SceneModel* model =
      At<game::SceneModel>((AddressOf(game::CarScenePoolObject(At<game::CarScene>(*At<u32_be>(kCarScene)), kStagePool, scene_model))));
  const uint32_t block = uint32_t(int32_t(model->record.car.unknown_0));  // The car's model block.
  // The block's presets (GarageCameraPresets; preset_table holds the stock rows' address).
  const uint32_t loaded =
      *guest::Element<u32_be>(game::tables::kGarageCameraPresets.Address(block), uint32_t(preset));
  const uint32_t address = loaded < stage->camera.preset_count ? uint32_t(stage->camera.presets[loaded]) : 0u;
  const GarageCameraPreset* source = At<GarageCameraPreset>(address);
  camera->pitch = source->pitch;
  camera->distance = source->distance;
  camera->field_of_view = source->field_of_view;
  camera->zoom = kZoomWidth / Trig(g, game::crt::Tan, source->field_of_view * kDegreesToRadians);  // tan
  camera->position = source->position;
  std::memcpy(reinterpret_cast<uint8_t*>(camera) + kGarageCameraTurn, &source->turn, sizeof(Vector));
  stage->pose.angles = source->stage_point;
  stage->pending_camera_preset = -1;
  game::NoteCameraCut(game::CameraCut::kGaragePreset);
}

// The TV cameras' fixed camera (Member13360's +448): its eye at +1072 and a
// divisor for the zoom at +1088.
struct TvFixedCamera {
  uint8_t unknown_0[1072];
  Vector eye;
  f32_be zoom_divisor;
};
GUEST_OFFSET(TvFixedCamera, eye, 1072);
GUEST_OFFSET(TvFixedCamera, zoom_divisor, 1088);

// TvCameras::StepFixed (sub_82150D70): the fixed camera's view: no roll, its
// zoom, its eye, looking at the car half a unit up; the viewport set from it
// as TvCamera::Step sets it.
void TvStepFixed(Guest& g, game::Member13360* tv) {
  constexpr float kZoomScale = 32000.0f;  // 0x820027F0
  constexpr float kLookUp = 0.5f;         // 0x82001BDC
  const TvFixedCamera* fixed = At<TvFixedCamera>(tv->unknown_448);
  Scalar(g);
  tv->view.roll = kZero;
  tv->view.fov = kZoomScale / float(fixed->zoom_divisor);
  tv->view.eye = fixed->eye;
  const game::CameraTarget* target = &tv->object.target;
  const float y = float(target->position.y) + kLookUp;
  tv->view.target.x = target->position.x;
  tv->view.target.y = y;
  tv->view.target.z = target->position.z;
  tv->view.target.w = target->position.w;

  Viewport* viewport = At<Viewport>(tv->object.viewport);
  game::ViewportSetZoom(g, viewport, float(tv->view.fov));
  Scalar(g);
  viewport = At<Viewport>(tv->object.viewport);
  game::ViewportSetNearClip((viewport->unknown_1868 / viewport->unknown_1864) * tv->view.fov);
  game::ViewportSetRoll(At<Viewport>(tv->object.viewport), float(tv->view.roll));
  Scalar(g);
  At<Viewport>(tv->object.viewport)->eye = tv->view.eye;
  At<Viewport>(tv->object.viewport)->target = tv->view.target;
  viewport = At<Viewport>(tv->object.viewport);
  viewport->up = viewport->up_offset;
  At<Viewport>(tv->object.viewport)->reflection_center = target->position;
}

// CourseView::Draw (sub_82225DE0)
void CourseViewDraw(Guest& g, game::LocationScreen* screen) {
  struct Frame {
    uint8_t linkage[80];
    Vector origin;
    Vector up;
    uint8_t unknown_112[32];
  };
  SetDrawTargets(g);
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(Frame)));
  Frame* frame = At<Frame>(stack.Local(0));
  Viewport* viewport = GetViewports()->players[0];
  frame->up = {0.0f, 1.0f, 0.0f, 1.0f};
  frame->origin = {0.0f, 0.0f, 0.0f, 1.0f};
  game::CameraPassEnable(At<game::CameraPass>(kMainPass));  // CameraPass::Enable
  game::ViewportSet(g, viewport, &screen->view.eye, &screen->view.target, &frame->up, &frame->origin);
  game::ViewportSetNearClip(kFrontEndNearClip);
  viewport->views[0].unknown_72 = kCourseViewFar;
  game::ViewportSetRoll(viewport, float(screen->view.roll));
  game::ViewportSetZoom(g, viewport, float(screen->view.zoom));
  debug::FrameStateDiff_RecordCameraPassBegins(g);
  debug::CameraPassesRecordEnds(g);
  game::SceneryUpdate(g, At<game::SceneryManager>(uint32_t(screen->scenery)));
  debug::SceneryDraw(g, guest::At<game::SceneryManager>(uint32_t(screen->scenery)));  // Scenery::Draw (wrapped)
}

// --- CameraDirector::InitStates ---

namespace director {

using game::RaceMessage;
using game::RaceState;
using game::Transition;

// Handlers, native in this file.
constexpr uint32_t kStart = 0x82150840;            // CameraDirector::Start
constexpr uint32_t kToView4 = 0x82150908;          // CameraDirector::ToView4
constexpr uint32_t kToView5 = 0x821509C0;          // CameraDirector::ToView5
constexpr uint32_t kToView3 = 0x821509E0;          // CameraDirector::ToView3
constexpr uint32_t kRelease = 0x82151160;          // CameraDirector::Release
constexpr uint32_t kSetState3 = 0x82151218;        // CameraDirector::SetState3
constexpr uint32_t kToView3IfCourse = 0x82151228;  // CameraDirector::ToView3IfCourse
constexpr uint32_t kCameraUpdate = 0x821573E0;     // RaceCamera::Update
constexpr uint32_t kCameraStart = 0x82157728;      // RaceCamera::Start
constexpr uint32_t kCameraRestore = 0x82157868;    // RaceCamera::Restore
constexpr uint32_t kUpdateThunk = 0x82157948;      // CameraDirector::UpdateThunk

constexpr Transition kTransitions[] = {
    {RaceState::kStart, RaceMessage::kTick, kStart, RaceState::kWaiting},
    {RaceState::kWaiting, RaceMessage::kCourseReady, kCameraStart, RaceState::kState4},
    {RaceState::kState4, RaceMessage::kTick, kCameraUpdate, RaceState::kStay},
    {RaceState::kState4, RaceMessage::kFreeStart, Transition::kNoHandler, RaceState::kFreeStart},
    {RaceState::kState4, RaceMessage::kRollingStart, Transition::kNoHandler, RaceState::kRollingStart},
    {RaceState::kState4, RaceMessage::kReplayStart, kToView4, RaceState::kRunning},
    {RaceState::kState4, RaceMessage::kDemoStart, kToView4, RaceState::kRunning},
    {RaceState::kState4, RaceMessage::kAbort, Transition::kNoHandler, RaceState::kAborting},
    {RaceState::kState4, RaceMessage::kStageLoad, Transition::kNoHandler, RaceState::kRunning},
    {RaceState::kFreeStart, RaceMessage::kTick, kCameraUpdate, RaceState::kStay},
    {RaceState::kFreeStart, RaceMessage::kFreeRun, Transition::kNoHandler, RaceState::kRunning},
    {RaceState::kRollingStart, RaceMessage::kTick, kCameraUpdate, RaceState::kStay},
    {RaceState::kRollingStart, RaceMessage::kRollingStart2, kToView5, RaceState::kRollingLoad},
    {RaceState::kRollingLoad, RaceMessage::kTick, kUpdateThunk, RaceState::kStay},
    {RaceState::kRollingLoad, RaceMessage::kRollingLoaded, kToView3, RaceState::kRunning},
    {RaceState::kRunning, RaceMessage::kTick, kCameraUpdate, RaceState::kStay},
    {RaceState::kRunning, RaceMessage::kLeftPause, Transition::kNoHandler, RaceState::kPaused},
    {RaceState::kRunning, RaceMessage::kLeaveRace, Transition::kNoHandler, RaceState::kLeaving},
    {RaceState::kRunning, RaceMessage::kAfterReplayDone, kCameraRestore, RaceState::kStay},
    {RaceState::kRunning, RaceMessage::kRollingStart, Transition::kNoHandler, RaceState::kRollingStart},
    {RaceState::kRunning, RaceMessage::kStageEnd, Transition::kNoHandler, RaceState::kRollingStart},
    {RaceState::kRunning, RaceMessage::kAbort, Transition::kNoHandler, RaceState::kAborting},
    {RaceState::kRunning, RaceMessage::kReplayStart, kToView4, RaceState::kStay},
    {RaceState::kRunning, RaceMessage::kStandingStart, kToView3IfCourse, RaceState::kStandingStart},
    {RaceState::kPaused, RaceMessage::kLeftPause, Transition::kNoHandler, RaceState::kRunning},
    {RaceState::kPaused, RaceMessage::kLeaveRace, Transition::kNoHandler, RaceState::kLeaving},
    {RaceState::kPaused, RaceMessage::kTick, Transition::kDoNothing, RaceState::kStay},
    {RaceState::kPaused, RaceMessage::kAbort, Transition::kNoHandler, RaceState::kAborting},
    {RaceState::kStandingStart, RaceMessage::kTick, kCameraUpdate, RaceState::kStay},
    {RaceState::kStandingStart, RaceMessage::kCountdownStart, kCameraRestore, RaceState::kRunning},
    {RaceState::kStandingStart, RaceMessage::kCalledOff, kCameraRestore, RaceState::kRunning},
    {RaceState::kAborting, RaceMessage::kTick, kSetState3, RaceState::kStay},
    {RaceState::kLeaving, RaceMessage::kTick, Transition::kDoNothing, RaceState::kStay},
    {RaceState::kLeaving, RaceMessage::kDone, kRelease, RaceState::kUnloaded},
};

}  // namespace director

}  // namespace

uint32_t game::camera_modes::ScriptedCameraStart(Guest& g, Member56896* scripted,
                                                 uint32_t viewport, uint32_t car) {
  return ScriptedStart(g, scripted, viewport, car);
}

// CameraDirector::InitStates: handlers are member functions with adjustment 0.
void game::camera_modes::InitDirectorStates(Guest& g, RaceModeMember* director) {
  static constexpr game::FunctorSlots kSlots[] = {
      {580, 836}, {452, 1348}, {196, 900}, {1956, 1604}, {2212, 772}, {708, 1412}, {260, 1028},
      {2020, 1732}, {2148, 1092}, {516, 1476}, {1892, 1156}, {324, 1668}, {644, 1220}, {388, 1540},
      {100, 1284}, {132, 1796}, {1924, 804}, {1988, 868}, {164, 932}, {2052, 996}, {2116, 1060},
      {2180, 1124}, {228, 1188}, {292, 1252}, {2244, 1316}, {2084, 1380}, {356, 1444},
      {1860, 1508}, {420, 1572}, {484, 1636}, {548, 1700}, {612, 1764}, {676, 1828}, {740, 964}};
  director->machine.state = RaceState::kStart;
  AddTransitionsOnFrame(g, &director->machine, AddressOf(director), director::kTransitions, kSlots,
                        std::size(director::kTransitions), 2368, HandlerVtables::kAdjusted);
  director->camera_mode = 0;
  director->saved_view = 0;
  director->start_view = 0;
}

// --- Overrides ---

namespace game {

CameraAnimations* TheCameraAnimations() { return At<CameraAnimations>(game::kCameraAnimations); }

void ScriptedNextCamera(game::Member56896* scripted) {
  g_scripted_cut_pending[AddressOf(scripted)] = true;
  game::ScriptedShot* shot = CurrentShot(scripted);
  if (shot == nullptr) {
    return;
  }
  shot->time += 1;
  StepShotFades(shot, 1);
}

void ScriptedPreviousCamera(game::Member56896* scripted) {
  g_scripted_cut_pending[AddressOf(scripted)] = true;
  game::ScriptedShot* shot = CurrentShot(scripted);
  if (shot == nullptr || shot->time <= 0) {
    return;
  }
  shot->time -= 1;
  StepShotFades(shot, -1);
}

// CameraTarget::Track (sub_82151358)
void CameraTargetTrack(Guest& g, game::CameraTarget* target, game::Vehicle* vehicle) {
  if (vehicle == nullptr) {
    return;
  }
  target->last_position = target->position;
  target->last_center = target->center;
  game::MatrixCopy(g, &target->last_rotation, &target->rotation);  // Matrix::Copy
  target->last_turn = target->turn;
  game::RigidBody* body = vehicle->dynamics.body;
  const Matrix body_matrix = *RigidBodyMatrix(body);  // RigidBody::Matrix
  Scalar(g);
  target->position.x = body_matrix.position.x;
  target->position.y = body_matrix.position.y;
  target->position.z = body_matrix.position.z;
  target->position.w = kOne;
  // Rear wheel mount points, read through the guest Vec4::Copy.
  constexpr uint32_t kFrameBytes = 256;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  Vector* copy = At<Vector>(frame.Local(80));
  copy->w = kZero;
  float sum_x = kZero, sum_y = kZero, sum_z = kZero;
  for (int wheel = 2; wheel < 4; wheel++) {
    *copy = *(&vehicle->dynamics.wheels[wheel].mount_point);  // Vec4::Copy
    Scalar(g);
    sum_x = sum_x + copy->x;
    sum_y = sum_y + copy->y;
    sum_z = sum_z + copy->z;
  }
  target->center.w = kOne;
  target->center.x = sum_x * kHalf;
  target->center.y = sum_y * kHalf;
  target->center.z = sum_z * kHalf;
  const Vector turn = *game::RigidBodyRotation(vehicle->dynamics.body);  // RigidBody::Field80
  Scalar(g);
  target->turn = turn;
  StoreIdentity(AddressOf(&target->rotation));
  MatrixFromQuat(g, &target->rotation, target->turn);
  const uint32_t position = AddressOf(game::VehicleRoutePosition(vehicle));  // Vehicle::Identity
  (&target->route_position)->CopyFrom(*At<RoutePosition>(position));   // RoutePosition::Copy
}

// TvCamera::Track (sub_82154918): while another view shows. Once one listed
// zone is held, no more are requested, as the game does.
void TvCameraTrack(Guest& g, game::Member13360* tv, uint32_t place) {
  constexpr uint32_t kFrameBytes = 496;
  guest::StackFrame frame(g.ctx, kFrameBytes);
  ZoneList& zones = *At<ZoneList>(frame.Local(96));
  zones.Reset();
  for (uint32_t i = 0; i < tv->zone_count; i++) {
    if ((game::RouteRangeUpdate(&tv->ranges[i], *At<RoutePoint>(place))) != 0) {  // RouteRange::Update
      zones.Insert(i32_be(int32_t(i)), uint32_t(int32_t(zones.count)));  // List40::Insert
    }
  }
  bool held = false;
  const uint32_t listed = uint32_t(int32_t(zones.count));
  for (uint32_t n = 0; n < listed; n++) {
    const uint32_t zone = *zones.ItemAtPosition(n);
    for (const Buffer28& buffer : tv->buffers) {
      if (uint32_t(int32_t(buffer.unknown_12)) == zone) {
        held = true;
        break;
      }
    }
    if (held) {
      continue;
    }
    for (Buffer28& buffer : tv->buffers) {
      if (buffer.unknown_24 == kBufferEmpty || buffer.unknown_24 == kBufferLoaded) {
        PathRequest(g, &buffer, int32_t(zone));
        break;
      }
    }
  }
}

float CameraZoomFromFov(Guest& g, double degrees, double width) {
  return ::ZoomFromFov(g, degrees, width);
}

void ChaseCameraStart(Guest& g, GameObject384* chase, uint32_t viewport, uint32_t car) {
  ::ChaseConstruct(g, chase, viewport, car);
}
void HoodCameraStart(Guest& g, GameObject1104* hood, uint32_t viewport, uint32_t car) {
  ::HoodConstruct(g, hood, viewport, car);
}
void IntroCameraStart(Guest& g, Member67760* intro, uint32_t viewport, uint32_t car) {
  ::IntroConstruct(g, intro, viewport, car);
}
void TvCamerasStart(Guest& g, Member13360* tv, uint32_t viewport, uint32_t car) {
  ::TvConstruct(g, tv, viewport, car);
}

}  // namespace game

// CameraPath::FixTriple: r3 three values, r4 the curves.
extern "C" GUEST_FUNC(sub_820ABE20) {
  SBX_CAMERA_MODES_FALLBACK(sub_820ABE20)
  FixVector(*At<PathVector>(ctx.r3.u32), ctx.r4.u32);
}

// CameraPath::FixGroup: r3 a key's point, r4 the curves.
extern "C" GUEST_FUNC(sub_820ABE90) {
  SBX_CAMERA_MODES_FALLBACK(sub_820ABE90)
  FixPoint(*At<PathPoint>(ctx.r3.u32), ctx.r4.u32);
}

// CameraPath::FixKey: r3 the key, r4 the curves.
extern "C" GUEST_FUNC(sub_820ABF38) {
  SBX_CAMERA_MODES_FALLBACK(sub_820ABF38)
  FixKey(*At<PathKey>(ctx.r3.u32), ctx.r4.u32);
}

// CameraPath::FixKeys: r3 the path, r4 the keys, r5 the curves.
extern "C" GUEST_FUNC(sub_820ABFB8) {
  SBX_CAMERA_MODES_FALLBACK(sub_820ABFB8)
  FixKeys(*At<PathRecord>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// CameraPath::OnLoaded: r4 the file, r6 the buffer.
extern "C" GUEST_FUNC(sub_82150708) {
  SBX_CAMERA_MODES_FALLBACK(sub_82150708)
  PathOnLoaded(At<PathFile>(ctx.r4.u32), At<Buffer28>(ctx.r6.u32));
}

// Hermite::Basis: r3 out (two floats), r4 and r5 the keys, f1 t.
extern "C" GUEST_FUNC(sub_82291488) {
  SBX_CAMERA_MODES_FALLBACK(sub_82291488)
  Scalar(g);
  HermiteBasis(At<f32_be>(ctx.r3.u32), *At<HermitePoint>(ctx.r4.u32),
               *At<HermitePoint>(ctx.r5.u32), ctx.f1.f64);
}

// Curve::Evaluate: r4 the curve, f1 t. f1 the value.
extern "C" GUEST_FUNC(sub_820AC018) {
  SBX_CAMERA_MODES_FALLBACK(sub_820AC018)
  Scalar(g);
  ctx.f1.f64 = double(CurveEvaluate(g, At<CurveKey>(ctx.r4.u32), ctx.f1.f64));
}

// Key::Value: r3 the value, f1 t. f1 the value.
extern "C" GUEST_FUNC(sub_820AC130) {
  SBX_CAMERA_MODES_FALLBACK(sub_820AC130)
  ctx.f1.f64 = double(PathValueAt(g, *At<PathValue>(ctx.r3.u32), ctx.f1.f64));
}

// Key::Vec3: r3 three values, r4 out, f1 t.
extern "C" GUEST_FUNC(sub_820AC188) {
  SBX_CAMERA_MODES_FALLBACK(sub_820AC188)
  PathVectorAt(g, *At<PathVector>(ctx.r3.u32), At<Vector>(ctx.r4.u32), ctx.f1.f64);
}

// CameraPath::Load: r3 the buffer, r4 the asset.
extern "C" GUEST_FUNC(sub_82150CE8) {
  SBX_CAMERA_MODES_FALLBACK(sub_82150CE8)
  PathLoad(g, At<Buffer28>(ctx.r3.u32), ctx.r4.u32);
}

// CameraPath::Request: r4 the buffer, r5 the zone (-1 none).
extern "C" GUEST_FUNC(sub_82150ED0) {
  SBX_CAMERA_MODES_FALLBACK(sub_82150ED0)
  PathRequest(g, At<Buffer28>(ctx.r4.u32), ctx.r5.s32);
}

// CameraPath::~CameraPath (vtable slot 0): r3 the buffer, r4 bit 0 deletes.
// Returns the buffer.
extern "C" GUEST_FUNC(sub_82152188) {
  SBX_CAMERA_MODES_FALLBACK(sub_82152188)
  Buffer28* buffer = At<Buffer28>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  buffer->vtable = kPathBufferVtable;
  Buffer28Free(g, buffer);
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, buffer);  // operator delete
  }
  ctx.r3.u64 = AddressOf(buffer);
}

// RouteRange::Advance: r3 out (a place), r4 the range, r5 the distance.
extern "C" GUEST_FUNC(sub_820FE420) {
  SBX_CAMERA_MODES_FALLBACK(sub_820FE420)
  *At<game::RoutePoint>(ctx.r3.u32) = RangeAdvance(At<RouteRange>(ctx.r4.u32), ctx.r5.s32);
}

// RouteRange::CameraAt: r3 the range, r4 &the place. r3 the slice.
extern "C" GUEST_FUNC(sub_820FE6B8) {
  SBX_CAMERA_MODES_FALLBACK(sub_820FE6B8)
  ctx.r3.u64 = uint64_t(int64_t(RangeCameraAt(g, At<RouteRange>(ctx.r3.u32), ctx.r4.u32)));
}

// CameraAnimBlock::Free: r3 the channel.
extern "C" GUEST_FUNC(sub_8214E660) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214E660)
  ChannelFree(g, At<AnimChannel>(ctx.r3.u32));
}

// CameraAnims::SetGlobals: the blend's two frames, its animation and its
// length.
void game::CameraAnimsSetGlobals(Guest& g, uint32_t from, uint32_t to, uint32_t animation,
                                 float length) {
  *At<u32_be>(kAnimGlobalA) = from;
  Scalar(g);
  *At<f32_be>(kAnimGlobalZero) = kZero;
  *At<u32_be>(kAnimGlobalB) = to;
  *At<f32_be>(kAnimGlobalFloat) = length;
  *At<u32_be>(kAnimGlobalC) = animation;
}

// r3, r4, r5 and f1.
extern "C" GUEST_FUNC(sub_8214E6B0) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214E6B0)
  game::CameraAnimsSetGlobals(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, float(ctx.f1.f64));
}

// CameraAnim::Free: r3 the object.
extern "C" GUEST_FUNC(sub_8214E708) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214E708)
  ObjectFree(g, At<AnimObject>(ctx.r3.u32));
}

// CameraAnims::Clear
extern "C" GUEST_FUNC(sub_8214E6E8) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214E6E8)
  TheCameraAnimations()->count = 0;
}

// CameraAnims::Find: the asset's objects, or nullptr.
guest::ptr<game::AnimObject>* game::CameraAnimsFind(uint32_t asset) {
  CameraAnimation* animation = FindAnimation(asset);
  return animation != nullptr ? animation->objects : nullptr;
}

extern "C" GUEST_FUNC(sub_8214E970) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214E970)
  ctx.r3.u64 = AddressOf(game::CameraAnimsFind(ctx.r3.u32));
}

// CameraAnim::EvalTarget: r4 the object, r5 out, r6 the frame.
extern "C" GUEST_FUNC(sub_8214EB50) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214EB50)
  Scalar(g);
  EvalTarget(At<AnimObject>(ctx.r4.u32), At<Vector>(ctx.r5.u32), ctx.r6.u32);
}

// CameraAnims::Duration: r3 the asset. f1 its length.
extern "C" GUEST_FUNC(sub_8214F118) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214F118)
  Scalar(g);
  ctx.f1.f64 = double(AnimationDuration(ctx.r3.u32));
}

// CameraAnims::Load: the load's serial.
uint32_t game::CameraAnimsLoad(Guest& g, uint32_t asset) { return AnimationLoad(g, asset); }

extern "C" GUEST_FUNC(sub_8214F190) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214F190)
  ctx.r3.u64 = game::CameraAnimsLoad(g, ctx.r3.u32);
}

// CameraAnims::FreeAll.
void game::CameraAnimsFreeAll(Guest& g) { FreeAllAnimations(g); }

extern "C" GUEST_FUNC(sub_8214EE58) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214EE58)
  game::CameraAnimsFreeAll(g);
}

// List40::Link: r3 the list, r4 the position.
extern "C" GUEST_FUNC(sub_821512F0) {
  SBX_CAMERA_MODES_FALLBACK(sub_821512F0)
  At<ZoneList>(ctx.r3.u32)->Link(int16_t(ctx.r4.u32));
}

// List40::Insert: r3 the list, r4 the zone (a word), r5 the position.
extern "C" GUEST_FUNC(sub_821525B8) {
  SBX_CAMERA_MODES_FALLBACK(sub_821525B8)
  ZoneListInsert(At<ZoneList>(ctx.r3.u32), *At<i32_be>(ctx.r4.u32), ctx.r5.u32);
}

// List16::Copy32: r3 out, r4 the list, r5 the position. Returns out.
extern "C" GUEST_FUNC(sub_821523D8) {
  SBX_CAMERA_MODES_FALLBACK(sub_821523D8)
  const uint32_t out = ctx.r3.u32;
  CopyItem32(g, out, At<FixedList<16, FadeCue>>(ctx.r4.u32), ctx.r5.u32);
  ctx.r3.u64 = out;
}

// List16::Insert32: r3 the list, r4 the item, r5 the position.
extern "C" GUEST_FUNC(sub_82152450) {
  SBX_CAMERA_MODES_FALLBACK(sub_82152450)
  InsertCopied(g, At<FixedList<16, FadeCue>>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// List16::Insert608: r3 the list, r4 the item, r5 the position.
extern "C" GUEST_FUNC(sub_821524C0) {
  SBX_CAMERA_MODES_FALLBACK(sub_821524C0)
  InsertCopied(g, At<FixedList<16, game::ScriptedShot>>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// List16::Insert20: r3 the list, r4 the item (five words), r5 the position.
extern "C" GUEST_FUNC(sub_82152530) {
  SBX_CAMERA_MODES_FALLBACK(sub_82152530)
  At<FixedList<16, game::Entry20>>(ctx.r3.u32)->Insert(*At<game::Entry20>(ctx.r4.u32), ctx.r5.u32);
}

// CameraDirector::Start: r3 the director.
extern "C" GUEST_FUNC(sub_82150840) {
  SBX_CAMERA_MODES_FALLBACK(sub_82150840)
  DirectorStart(g, At<RaceModeMember>(ctx.r3.u32));
}

// CameraDirector::ToView4: r3 the director.
extern "C" GUEST_FUNC(sub_82150908) {
  SBX_CAMERA_MODES_FALLBACK(sub_82150908)
  DirectorToTv(g, At<RaceModeMember>(ctx.r3.u32));
}

// CameraDirector::ToView5: r3 the director.
extern "C" GUEST_FUNC(sub_821509C0) {
  SBX_CAMERA_MODES_FALLBACK(sub_821509C0)
  DirectorToScripted(At<RaceModeMember>(ctx.r3.u32));
}

// CameraDirector::ToView3.
extern "C" GUEST_FUNC(sub_821509E0) {
  SBX_CAMERA_MODES_FALLBACK(sub_821509E0)
  DirectorToIntro();
}

// CameraAnims::OnLoaded: r4 the file's data, r6 the load's record.
extern "C" GUEST_FUNC(sub_8214EEF8) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214EEF8)
  AnimationOnLoaded(g, ctx.r4.u32, ctx.r6.u32);
}

// CameraDirector::InitStates: r3 the director.
extern "C" GUEST_FUNC(sub_82157950) {
  SBX_CAMERA_MODES_FALLBACK(sub_82157950)
  game::camera_modes::InitDirectorStates(g, At<RaceModeMember>(ctx.r3.u32));
}

// CameraDirector::SetState3: r3 the director.
extern "C" GUEST_FUNC(sub_82151218) {
  SBX_CAMERA_MODES_FALLBACK(sub_82151218)
  DirectorSetState3(At<RaceModeMember>(ctx.r3.u32));
}

// CameraDirector::ToView3IfCourse: r3 the director.
extern "C" GUEST_FUNC(sub_82151228) {
  SBX_CAMERA_MODES_FALLBACK(sub_82151228)
  DirectorToIntroIfCourse(At<RaceModeMember>(ctx.r3.u32));
}

// CameraDirector::Release: r3 the director.
extern "C" GUEST_FUNC(sub_82151160) {
  SBX_CAMERA_MODES_FALLBACK(sub_82151160)
  DirectorRelease(g, At<RaceModeMember>(ctx.r3.u32));
}

// CameraDirector::UpdateThunk: a branch to RaceCamera::Update, so its wrapper
// runs.
extern "C" GUEST_FUNC(sub_82157948) {
  SBX_CAMERA_MODES_FALLBACK(sub_82157948)
  subtick::PerFrameLogic_UpdateRaceCamera(g, ctx.r3.u32, ctx.r4.u32);  // RaceCamera::Update
}

// FadeCue::Step: r3 the cue.
extern "C" GUEST_FUNC(sub_82150798) {
  SBX_CAMERA_MODES_FALLBACK(sub_82150798)
  FadeCueStep(g, At<FadeCue>(ctx.r3.u32));
}

// RivalLogo::RivalLogo: r3 the logo.
extern "C" GUEST_FUNC(sub_8220F5D0) {
  SBX_CAMERA_MODES_FALLBACK(sub_8220F5D0)
  ConstructRivalLogo(At<RivalLogo>(ctx.r3.u32));
}

// CameraPath::Evaluate: r3 the key, r4 the view out, r5 the zone's range,
// r6 the anchor, f1 t.
extern "C" GUEST_FUNC(sub_820AC200) {
  SBX_CAMERA_MODES_FALLBACK(sub_820AC200)
  PathEvaluate(g, At<PathKey>(ctx.r3.u32), At<game::ViewportView>(ctx.r4.u32),
               At<RouteRange>(ctx.r5.u32), At<game::PathAnchor>(ctx.r6.u32), ctx.f1.f64);
}

// TrackRoute::SliceFraction: r3 the place, r4 the point. Returns f1.
extern "C" GUEST_FUNC(sub_820F9A28) {
  SBX_CAMERA_MODES_FALLBACK(sub_820F9A28)
  ctx.f1.f64 = double(SliceFraction(g, At<game::track_route::Place>(ctx.r3.u32), At<Vector>(ctx.r4.u32)));
}

// GarageCamera::Update: the camera is the garage stage's +112.
void game::UpdateGarageCamera(Guest& g, GarageCamera* camera) { GarageCameraUpdate(g, camera); }

extern "C" GUEST_FUNC(sub_82179EE8) {
  SBX_CAMERA_MODES_FALLBACK(sub_82179EE8)
  game::UpdateGarageCamera(g, At<game::GarageCamera>(ctx.r3.u32));
}

// GarageStage::SetCameraPreset
void game::SetGarageCameraPreset(Guest& g, GarageStage* stage, int32_t preset,
                                 uint32_t scene_model) {
  GarageSetCameraPreset(g, stage, preset, scene_model);
}

// r3 the stage's +5600 (unused), r4 the preset, r5 the stage, r6 its scene
// model.
extern "C" GUEST_FUNC(sub_8217B198) {
  SBX_CAMERA_MODES_FALLBACK(sub_8217B198)
  game::SetGarageCameraPreset(g, At<game::GarageStage>(ctx.r5.u32), ctx.r4.s32, ctx.r6.u32);
}

// CourseView::Draw. Called from subtick/per_frame_logic.cpp's wrapper.
void game::DrawCourseView(Guest& g, LocationScreen* screen) { CourseViewDraw(g, screen); }

// RivalLogo::Play and Close: r3 the logo.
extern "C" GUEST_FUNC(sub_8220F838) {
  SBX_CAMERA_MODES_FALLBACK(sub_8220F838)
  RivalLogoPlay(g, At<RivalLogo>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8220F708) {
  SBX_CAMERA_MODES_FALLBACK(sub_8220F708)
  RivalLogoClose(g, At<RivalLogo>(ctx.r3.u32));
}

// XPRHolder::InitXpr and ReleaseXpr: r3 the holder.
extern "C" GUEST_FUNC(sub_8220F490) {
  SBX_CAMERA_MODES_FALLBACK(sub_8220F490)
  InitXprHolder(At<XPRHolder>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8220F4F0) {
  SBX_CAMERA_MODES_FALLBACK(sub_8220F4F0)
  ReleaseXprHolder(g, At<XPRHolder>(ctx.r3.u32));
}

// XPRHolder::OnLoaded: r4 the data, r6 the holder.
extern "C" GUEST_FUNC(sub_8220F540) {
  SBX_CAMERA_MODES_FALLBACK(sub_8220F540)
  XprHolderLoaded(g, At<XPRHolder>(ctx.r6.u32), ctx.r4.u32);
}

// XPRHolder::LoadXpr: r3 the holder, r4 the asset.
extern "C" GUEST_FUNC(sub_8220F600) {
  SBX_CAMERA_MODES_FALLBACK(sub_8220F600)
  LoadXprHolder(g, At<XPRHolder>(ctx.r3.u32), ctx.r4.u32);
}

// MovieTexture::Set: r3 the record, r4 the texture.
extern "C" GUEST_FUNC(sub_8220F428) {
  SBX_CAMERA_MODES_FALLBACK(sub_8220F428)
  SetMovieTexture(g, At<MovieTexture>(ctx.r3.u32), ctx.r4.u32);
}

// RivalLogo::Open: r3 the logo, r4 which logo (-1 none), r5 the rival's
// texture.
extern "C" GUEST_FUNC(sub_8220F668) {
  SBX_CAMERA_MODES_FALLBACK(sub_8220F668)
  RivalLogoOpen(g, At<RivalLogo>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32);
}

// CameraAnim::EvalCamera: r4 the object, r5 out, r6 the frame.
extern "C" GUEST_FUNC(sub_8214E9C0) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214E9C0)
  Scalar(g);
  EvalCamera(g, At<AnimObject>(ctx.r4.u32), At<AnimView>(ctx.r5.u32), ctx.r6.u32);
}

// CameraAnims::Evaluate: false when the asset isn't loaded.
bool game::CameraAnimsEvaluate(Guest& g, AnimView* out, uint32_t asset, uint32_t frame) {
  Scalar(g);
  return EvaluateAnimation(g, out, asset, frame);
}

// r3 out, r4 the asset, r5 the frame.
extern "C" GUEST_FUNC(sub_8214EFE0) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214EFE0)
  ctx.r3.u64 =
      game::CameraAnimsEvaluate(g, At<AnimView>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32) ? 1 : 0;
}

// CameraAnims::ObjectMatrix: out a matrix's address; false when the asset
// isn't loaded.
bool game::CameraAnimsObjectMatrix(Guest& g, uint32_t out, uint32_t asset, uint32_t frame) {
  return AnimationMatrix(g, out, asset, frame);
}

extern "C" GUEST_FUNC(sub_8214F090) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214F090)
  ctx.r3.u64 = game::CameraAnimsObjectMatrix(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32) ? 1 : 0;
}

// CameraAnims::Blend (sub_8214F200): true once the blend is done.
bool game::CameraAnimsBlend(Guest& g, AnimView* out) {
  Scalar(g);
  return BlendAnimationFrames(g, out);
}

extern "C" GUEST_FUNC(sub_8214F200) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214F200)
  ctx.r3.u64 = game::CameraAnimsBlend(g, At<AnimView>(ctx.r3.u32)) ? 1 : 0;
}

// Camera::ZoomFromFov: f1 the angle in degrees, f2 the screen's width. f1
// the zoom.
extern "C" GUEST_FUNC(sub_82150A50) {
  SBX_CAMERA_MODES_FALLBACK(sub_82150A50)
  ctx.f1.f64 = double(ZoomFromFov(g, ctx.f1.f64, ctx.f2.f64));
}

// Quat::Rotate: r3 out, r4 the quaternion, r5 the vector.
extern "C" GUEST_FUNC(sub_82150B00) {
  SBX_CAMERA_MODES_FALLBACK(sub_82150B00)
  Scalar(g);
  QuatRotate(At<Vector>(ctx.r3.u32), *At<Vector>(ctx.r4.u32), *At<Vector>(ctx.r5.u32));
}

// ScriptedCamera::Start (Cutscene::Cutscene): r3 the scripted camera, r4 the
// viewport, r5 the car. Returns the camera.
extern "C" GUEST_FUNC(sub_82154C58) {
  SBX_CAMERA_MODES_FALLBACK(sub_82154C58)
  ctx.r3.u64 = ScriptedStart(g, At<game::Member56896>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// ScriptedShot::Init: r3 the shot, r4 its script.
extern "C" GUEST_FUNC(sub_82154B00) {
  SBX_CAMERA_MODES_FALLBACK(sub_82154B00)
  ShotInit(g, At<game::ScriptedShot>(ctx.r3.u32), At<game::ShotScript>(ctx.r4.u32));
}

// ScriptedCamera::OnPad (vtable slot 1): r3 the scripted camera.
extern "C" GUEST_FUNC(sub_82154230) {
  SBX_CAMERA_MODES_FALLBACK(sub_82154230)
  ScriptedOnPad(g, At<game::Member56896>(ctx.r3.u32));
}

// Matrix::FromRows3: r3 out, r4 to r6 its first three rows.
extern "C" GUEST_FUNC(sub_820AB5A8) {
  SBX_CAMERA_MODES_FALLBACK(sub_820AB5A8)
  Scalar(g);
  MatrixFromRows3(At<Matrix>(ctx.r3.u32), *At<Vector>(ctx.r4.u32), *At<Vector>(ctx.r5.u32),
                  *At<Vector>(ctx.r6.u32));
}

// Matrix::FromQuat: r3 out, the quaternion by value in r4 and r5 (x, y; z, w).
extern "C" GUEST_FUNC(sub_82150BA0) {
  SBX_CAMERA_MODES_FALLBACK(sub_82150BA0)
  Scalar(g);
  Vector q;
  q.x.raw = std::byteswap(uint32_t(ctx.r4.u64 >> 32));
  q.y.raw = std::byteswap(uint32_t(ctx.r4.u64));
  q.z.raw = std::byteswap(uint32_t(ctx.r5.u64 >> 32));
  q.w.raw = std::byteswap(uint32_t(ctx.r5.u64));
  MatrixFromQuat(g, At<Matrix>(ctx.r3.u32), q);
}

// CameraTarget::Track: r3 the camera's target, r4 the car (0 none).
extern "C" GUEST_FUNC(sub_82151358) {
  SBX_CAMERA_MODES_FALLBACK(sub_82151358)
  CameraTargetTrack(g, At<game::CameraTarget>(ctx.r3.u32), At<game::Vehicle>(ctx.r4.u32));
}

// CameraAnim::Matrix: r4 the object, r5 out, r6 the frame.
extern "C" GUEST_FUNC(sub_8214EC00) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214EC00)
  AnimObjectMatrix(g, At<AnimObject>(ctx.r4.u32), At<Matrix>(ctx.r5.u32), ctx.r6.u32);
}

// CameraAnim::ParseObject: r3 the object in the file. r3 its copy.
extern "C" GUEST_FUNC(sub_8214E770) {
  SBX_CAMERA_MODES_FALLBACK(sub_8214E770)
  ctx.r3.u64 = ParseObject(g, At<AnimObject>(ctx.r3.u32));
}

// TvCamera::Step: r3 the TV cameras.
extern "C" GUEST_FUNC(sub_821542E0) {
  SBX_CAMERA_MODES_FALLBACK(sub_821542E0)
  TvStep(g, At<game::Member13360>(ctx.r3.u32));
}

// TvCamera::Track: r3 the TV cameras, r4 &the place (the shown camera's).
extern "C" GUEST_FUNC(sub_82154918) {
  SBX_CAMERA_MODES_FALLBACK(sub_82154918)
  TvCameraTrack(g, At<game::Member13360>(ctx.r3.u32), ctx.r4.u32);
}

// ScriptedShot::Step: r3 the shot, r4 the view out. r3 its flags.
extern "C" GUEST_FUNC(sub_821537E8) {
  SBX_CAMERA_MODES_FALLBACK(sub_821537E8)
  ctx.r3.u64 = ShotStep(g, At<game::ScriptedShot>(ctx.r3.u32), At<game::ViewportView>(ctx.r4.u32));
}

// ScriptedCamera::Step: r3 the scripted camera. r3 1 while it runs.
extern "C" GUEST_FUNC(sub_82153A10) {
  SBX_CAMERA_MODES_FALLBACK(sub_82153A10)
  ctx.r3.u64 = ScriptedStep(g, At<game::Member56896>(ctx.r3.u32)) ? 1 : 0;
}

// CameraPath::RoutePoint: r3 out, r4 &the place, r6 the offset, f1 t.
extern "C" GUEST_FUNC(sub_820ABD60) {
  SBX_CAMERA_MODES_FALLBACK(sub_820ABD60)
  RoutePoint(g, At<Vector>(ctx.r3.u32), ctx.r4.u32, At<Vector>(ctx.r6.u32), ctx.f1.f64);
}

// TrackRoute::SplinePoint: r3 the point, r4 the frame, r5 the place (section
// in the high half), f1 t.
extern "C" GUEST_FUNC(sub_820AB658) {
  SBX_CAMERA_MODES_FALLBACK(sub_820AB658)
  SplinePoint(g, At<Vector>(ctx.r3.u32), At<Matrix>(ctx.r4.u32), game::track_route::Unpack(ctx.r5.u32),
              ctx.f1.f64);
}

// IntroCamera::StepShot: r3 the shot. r3 1 while it shows.
extern "C" GUEST_FUNC(sub_82150F40) {
  SBX_CAMERA_MODES_FALLBACK(sub_82150F40)
  ctx.r3.u64 = IntroStepShot(g, At<game::Entry20>(ctx.r3.u32)) ? 1 : 0;
}

// IntroCamera::MakeShot: r3 the shot, r4 the viewport, r5 the car.
extern "C" GUEST_FUNC(sub_821521E0) {
  SBX_CAMERA_MODES_FALLBACK(sub_821521E0)
  IntroMakeShot(g, At<game::Entry20>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// IntroCamera::IntroCamera: r3 the camera, r4 the viewport, r5 the car.
// Returns the camera.
extern "C" GUEST_FUNC(sub_82156F08) {
  SBX_CAMERA_MODES_FALLBACK(sub_82156F08)
  const uint32_t camera = ctx.r3.u32;
  IntroConstruct(g, At<game::Member67760>(camera), ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = camera;
}

// IntroCamera::Update (vtable slot 0): r3 the camera.
extern "C" GUEST_FUNC(sub_82153E40) {
  SBX_CAMERA_MODES_FALLBACK(sub_82153E40)
  IntroUpdate(g, At<game::Member67760>(ctx.r3.u32));
}

// ChaseCamera::Place: r3 the camera, r4 to r7 its car-space eye, target,
// up and other target.
extern "C" GUEST_FUNC(sub_82151540) {
  SBX_CAMERA_MODES_FALLBACK(sub_82151540)
  Scalar(g);
  ChasePlace(g, At<game::GameObject384>(ctx.r3.u32), *At<Vector>(ctx.r4.u32), *At<Vector>(ctx.r5.u32),
             *At<Vector>(ctx.r6.u32), *At<Vector>(ctx.r7.u32));
}

// ChaseCamera::Follow: r3 the camera, f1 the rate, f2 the slowest rate.
extern "C" GUEST_FUNC(sub_82151708) {
  SBX_CAMERA_MODES_FALLBACK(sub_82151708)
  ChaseFollow(g, At<game::GameObject384>(ctx.r3.u32), float(ctx.f1.f64), float(ctx.f2.f64));
}

// ChaseCamera::ChaseCamera: r3 the camera, r4 the viewport, r5 the car.
// Returns the camera.
extern "C" GUEST_FUNC(sub_82152620) {
  SBX_CAMERA_MODES_FALLBACK(sub_82152620)
  const uint32_t camera = ctx.r3.u32;
  ChaseConstruct(g, At<game::GameObject384>(camera), ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = camera;
}

// ViewCamera2::ViewCamera2: r3 the camera, r4 the viewport, r5 the car.
// Returns the camera.
extern "C" GUEST_FUNC(sub_82152D30) {
  SBX_CAMERA_MODES_FALLBACK(sub_82152D30)
  const uint32_t camera = ctx.r3.u32;
  HoodConstruct(g, At<game::GameObject1104>(camera), ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = camera;
}

// ViewCamera2::Update (vtable slot 0): r3 the camera.
extern "C" GUEST_FUNC(sub_82151F30) {
  SBX_CAMERA_MODES_FALLBACK(sub_82151F30)
  HoodUpdate(g, At<game::GameObject1104>(ctx.r3.u32));
}

// TvCamera::TvCamera: r3 the TV cameras, r4 the viewport, r5 the car.
// Returns them.
extern "C" GUEST_FUNC(sub_82153280) {
  SBX_CAMERA_MODES_FALLBACK(sub_82153280)
  const uint32_t camera = ctx.r3.u32;
  TvConstruct(g, At<game::Member13360>(camera), ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = camera;
}

// ChaseCamera::Update (vtable slot 0): r3 the chase camera.
extern "C" GUEST_FUNC(sub_821528E0) {
  SBX_CAMERA_MODES_FALLBACK(sub_821528E0)
  ChaseUpdate(g, At<game::GameObject384>(ctx.r3.u32));
}

// ScriptedCamera::Update (vtable slot 0): r3 the scripted camera.
extern "C" GUEST_FUNC(sub_821541E0) {
  SBX_CAMERA_MODES_FALLBACK(sub_821541E0)
  ScriptedUpdate(g, At<game::Member56896>(ctx.r3.u32));
}

// ScriptedCamera::NextCamera (pad code 164): r3 the scripted camera.
extern "C" GUEST_FUNC(sub_82153BE0) {
  SBX_CAMERA_MODES_FALLBACK(sub_82153BE0)
  ScriptedNextCamera(At<game::Member56896>(ctx.r3.u32));
}

// ScriptedCamera::PreviousCamera (pad code 163): r3 the scripted camera.
extern "C" GUEST_FUNC(sub_82153CA8) {
  SBX_CAMERA_MODES_FALLBACK(sub_82153CA8)
  ScriptedPreviousCamera(At<game::Member56896>(ctx.r3.u32));
}

// TvCameras::Update (slot 0): the chase camera inside runs (its slot 0),
// then the trackside step, or the fixed camera's when +448 is set.
extern "C" GUEST_FUNC(sub_82157380) {
  SBX_CAMERA_MODES_FALLBACK(sub_82157380)
  game::Member13360* tv = At<game::Member13360>(ctx.r3.u32);
  guest::StackFrame frame(g.ctx, 96);  // The original's.
  g.CallVirtual(&tv->unknown_43136, 0);
  if (tv->unknown_448 != 0) {
    TvStepFixed(g, tv);
  } else {
    TvStep(g, tv);
  }
}

// TvCameras::StepFixed: r3 the TV cameras.
extern "C" GUEST_FUNC(sub_82150D70) {
  SBX_CAMERA_MODES_FALLBACK(sub_82150D70)
  TvStepFixed(g, At<game::Member13360>(ctx.r3.u32));
}
