// Race camera mode data: TV camera paths, scripted camera animations and the
// modes' small lists. The cameras live in game/game_modes.h, the viewports in
// game/race_camera.h.

#pragma once

#include "game/fixed_list.h"
#include "game/guest_types.h"
#include "game/math.h"
#include "game/vehicle.h"

#include <bit>
#include <initializer_list>

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// The followed car's pose, at the camera's +32 (GameObject::target), with the
// previous update's beside it.
struct CameraTarget {
  Vector position;       // The body matrix's fourth row.
  Vector last_position;
  Vector center;         // Between the rear wheels' mount points.
  Vector last_center;
  Matrix rotation;       // From turn.
  Matrix last_rotation;
  Vector turn;           // Quaternion.
  Vector last_turn;
  RoutePosition route_position;

  // The cameras' constructors set every w to 1.
  void SetW(float w) {
    for (Vector* v : {&position, &last_position, &center, &last_center, &rotation.right,
                      &rotation.up, &rotation.forward, &rotation.position, &last_rotation.right,
                      &last_rotation.up, &last_rotation.forward, &last_rotation.position, &turn,
                      &last_turn, &route_position.point, &route_position.color,
                      &route_position.normal, &route_position.unknown_64}) {
      v->w = w;
    }
  }
};
GUEST_SIZE(CameraTarget, 320);
GUEST_OFFSET(CameraTarget, center, 32);
GUEST_OFFSET(CameraTarget, rotation, 64);
GUEST_OFFSET(CameraTarget, turn, 192);
GUEST_OFFSET(CameraTarget, route_position, 224);

// --- Camera paths (the TV cameras) ---

// A camera path curve key. Kind says how the value goes to the next key;
// kEnd ends the curve.
struct CurveKey {
  enum Kind : uint32_t { kHold = 0, kLinear = 1, kCubic = 2, kEnd = 3 };

  f32_be time;
  f32_be value;         // Arriving value.
  f32_be leave_value;   // Leaving value (held, for kHold).
  f32_be tangent_in;
  f32_be tangent_out;
  u32_be kind;
};
GUEST_SIZE(CurveKey, 24);
GUEST_OFFSET(CurveKey, kind, 20);

// A constant or a curve. The file has curve indexes (kCurveIndex); OnLoaded
// turns them into addresses (kCurve).
struct PathValue {
  enum Kind : uint32_t { kConstant = 0, kCurve = 1, kCurveIndex = 2 };

  u32_be kind;
  u32_be value;  // The float's bits, or the curve.

  float Constant() const { return std::bit_cast<float>(uint32_t(value)); }
};
GUEST_SIZE(PathValue, 8);

struct PathVector {
  PathValue x, y, z;
};
GUEST_SIZE(PathVector, 24);

// The eye or target of a path key.
struct PathPoint {
  PathVector position;
  PathVector route_offset;
  PathValue route_weight;
  PathVector unknown_56;
  PathValue unknown_80;
  PathValue unknown_88;
};
GUEST_SIZE(PathPoint, 96);
GUEST_OFFSET(PathPoint, route_weight, 48);
GUEST_OFFSET(PathPoint, unknown_56, 56);
GUEST_OFFSET(PathPoint, unknown_80, 80);

// CameraPath::Evaluate makes `fov` the view's roll (degrees, negated) and
// `zoom` its zoom (32000 / it).
struct PathKey {
  uint8_t unknown_0[8];
  PathValue fov;
  PathValue zoom;
  PathPoint eye;
  PathPoint target;
};
GUEST_SIZE(PathKey, 216);
GUEST_OFFSET(PathKey, fov, 8);
GUEST_OFFSET(PathKey, eye, 24);
GUEST_OFFSET(PathKey, target, 120);

// View i goes to camera pass i: 0 main, 1 rear-view mirror, 2-7 reflection
// cube faces, 8-16 and 19 shadow and effect passes (at the main eye), 17 the
// eye as the camera mode set it, 18 overhead.
struct ViewportView {
  u32_be unknown_0;  // 0 (Viewport::Init).
  uint8_t unknown_4[12];
  Vector eye;
  Vector target;
  Vector up;
  f32_be roll;
  f32_be fov;        // The zoom; CameraPass::SetZoom makes the field of view.
  f32_be unknown_72;  // Far plane, copied to the camera pass.
  uint8_t unknown_76[4];
};
GUEST_SIZE(ViewportView, 80);
GUEST_OFFSET(ViewportView, eye, 16);
GUEST_OFFSET(ViewportView, roll, 64);
GUEST_OFFSET(ViewportView, fov, 68);
GUEST_OFFSET(ViewportView, unknown_72, 72);

// What a TV camera's path is evaluated against (the followed car's pose).
struct PathAnchor {
  Vector position;
  Matrix rotation;
};
GUEST_SIZE(PathAnchor, 80);

// A path of a course's camera path file. `keys` is an index in the file;
// OnLoaded makes it an address.
struct PathRecord {
  u32_be first_slice;
  u32_be last_slice;
  u32_be key_count;
  u32_be unknown_12;
  u32_be keys;
};
GUEST_SIZE(PathRecord, 20);
GUEST_OFFSET(PathRecord, keys, 16);

// Layout: paths, then their keys, then curve keys.
struct PathFile {
  u32_be path_count;
  u32_be key_count;
  uint8_t unknown_8[8];
  PathRecord paths[1];  // path_count of them.
};
GUEST_OFFSET(PathFile, paths, 16);

// kTvZones holds a pointer to each (writable data: read live).
struct TvZoneRecord {
  u32_be path_asset;
  u32_be first_section;
  u32_be last_section;
};
GUEST_SIZE(TvZoneRecord, 12);
constexpr uint32_t kTvZones = 0x82608C90;

// --- Camera animations (the scripted camera) ---

// One value per frame.
struct AnimChannel {
  enum Kind : uint32_t {
    kX = 0, kY = 1, kZ = 2,           // The position (z negated).
    kTurnX = 3, kTurnY = 4, kTurnZ = 5,  // Degrees.
    kFilmHeight = 101, kFocalLength = 102, kRoll = 109,
  };

  u32_be kind;
  u32_be header_size;  // Frames follow it in the file.
  u32_be data_size;    // Of its frames.
  f32_be unknown_12;
  f32_be duration;
  uint8_t unknown_20[40];
  u32_be frames;  // Floats.

  // Read even with no frames, as the game does.
  float At(uint32_t frame) const {
    return *reinterpret_cast<const f32_be*>(guest::Host(frames + 4 * frame));
  }
};
GUEST_SIZE(AnimChannel, 64);
GUEST_OFFSET(AnimChannel, duration, 16);
GUEST_OFFSET(AnimChannel, frames, 60);

// kEnd ends the file.
struct AnimObject {
  enum Kind : uint32_t { kTransform = 1, kCamera = 6, kTarget = 7, kEnd = 14 };
  static constexpr int kChannels = 64;

  u32_be kind;
  u32_be header_size;  // Channels follow it in the file.
  u32_be unknown_8;
  u32_be file_channels;
  u32_be unknown_16[6];
  f32_be unknown_40;
  f32_be unknown_44;
  uint8_t unknown_48[32];  // Cleared by ParseObject.
  ptr<AnimChannel> channels[kChannels];
  u32_be channel_count;
};
GUEST_SIZE(AnimObject, 340);
GUEST_OFFSET(AnimObject, channels, 80);
GUEST_OFFSET(AnimObject, channel_count, 336);

struct CameraAnimation {
  static constexpr int kObjects = 64;

  u32_be asset;
  ptr<AnimObject> objects[kObjects];
  u32_be object_count;
};
GUEST_SIZE(CameraAnimation, 264);
GUEST_OFFSET(CameraAnimation, object_count, 260);

struct CameraAnimations {
  static constexpr int kAnimations = 256;

  CameraAnimation animations[kAnimations];
  u32_be count;
};
GUEST_SIZE(CameraAnimations, 67588);
constexpr uint32_t kCameraAnimations = 0x826B7478;

// A camera animation's camera at a frame.
struct AnimView {
  Vector target;
  Vector eye;
  f32_be roll;  // Radians.
  f32_be zoom;
};
GUEST_SIZE(AnimView, 40);
GUEST_OFFSET(AnimView, eye, 16);
GUEST_OFFSET(AnimView, roll, 32);

// A scripted shot's screen fade.
struct FadeCue {
  enum Kind : uint32_t { kFadeIn = 0, kFadeOut = 1 };

  i32_be start;
  i32_be end;
  u32_be kind;
  u32_be arguments[3];
  i32_be frame;
  u32_be hold;  // Nonzero: frame doesn't advance.
};
GUEST_SIZE(FadeCue, 32);
GUEST_OFFSET(FadeCue, frame, 24);

// A camera animation played on a car, with its screen fades.
struct ScriptedShot {
  enum Flags : uint32_t {
    kStarted = 0x1,
    kLoading = 0x4,    // Its animation isn't loaded yet.
    kPlaying = 0x8,    // Pad next/previous camera steps the time.
    kPaused = 0x10,
    kEnded = 0x20,
  };

  u32_be kind;     // Asset is kFirstShotAsset + kind.
  u32_be asset;
  u32_be vehicle;  // Vehicle handle.
  FixedList<16, FadeCue> fades;
  i32_be time;     // Frames.
  u32_be flags;
};
GUEST_SIZE(ScriptedShot, 608);
GUEST_OFFSET(ScriptedShot, fades, 12);
GUEST_OFFSET(ScriptedShot, time, 600);

// ScriptedShot::Init copies it in.
struct ShotScript {
  u32_be kind;
  u32_be vehicle;
  FixedList<16, FadeCue> fades;
};
GUEST_OFFSET(ShotScript, fades, 8);

constexpr uint32_t kFirstShotAsset = 22822;
constexpr uint32_t kShotKinds = 16;

// --- The front end's views ---

// The zones a TV camera is in (in its frame).
using ZoneList = FixedList<40, i32_be>;
GUEST_OFFSET(ZoneList, free_head, 160);
GUEST_OFFSET(ZoneList, items, 172);

CameraAnimations* TheCameraAnimations();
void CameraTargetTrack(guest::Guest& g, game::CameraTarget* target, game::Vehicle* vehicle);

// Camera::ZoomFromFov (sub_82150A50)
float CameraZoomFromFov(guest::Guest& g, double degrees, double width);

// The camera animations (CameraAnims), by asset: SetGlobals sets the blend
// that Blend runs (sub_8214E6B0, sub_8214F200); Find gives an asset's
// objects or nullptr (sub_8214E970); Evaluate and ObjectMatrix are false when
// the asset isn't loaded (sub_8214EFE0, sub_8214F090; out a matrix's
// address); Load returns the load's serial (sub_8214F190).
void CameraAnimsSetGlobals(guest::Guest& g, uint32_t from, uint32_t to, uint32_t animation,
                           float length);
ptr<AnimObject>* CameraAnimsFind(uint32_t asset);
bool CameraAnimsEvaluate(guest::Guest& g, AnimView* out, uint32_t asset, uint32_t frame);
bool CameraAnimsObjectMatrix(guest::Guest& g, uint32_t out, uint32_t asset, uint32_t frame);
bool CameraAnimsBlend(guest::Guest& g, AnimView* out);
uint32_t CameraAnimsLoad(guest::Guest& g, uint32_t asset);
void CameraAnimsFreeAll(guest::Guest& g);  // sub_8214EE58

struct LocationScreen;  // location_screen.h
// CourseView::Draw (sub_82225DE0), from subtick's wrapper.
void DrawCourseView(guest::Guest& g, LocationScreen* screen);

}  // namespace game
