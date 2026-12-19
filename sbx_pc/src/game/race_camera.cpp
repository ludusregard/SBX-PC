// Native race camera (--native_race_camera): mode switch, update, start and
// restore views, the cockpit camera and the viewport setters. The other
// modes' updates, Viewport::Update and the matrix building are still
// recompiled. Frame flow: docs/functions.md.
//
// RaceCamera::Update (sub_821573E0) keeps subtick's override
// (per_frame_logic.cpp), which calls the function here (hooks/native_calls.h).
// Every mode switch goes through SetMode, which reports the camera cut.

#include "game/camera_modes.h"
#include "game/game_modes.h"
#include "game/race_camera.h"

#include "base/settings.h"
#include "game/camera_cuts.h"
#include "game/mode_tick.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/save_data.h"
#include "game/track_zones.h"
#include "game/vehicle.h"
#include "hooks/native_calls.h"

#include <cmath>

SBX_SETTING_BOOL(native_race_camera, true, "Overrides", "Race", "Race camera switch and update.");
SBX_SETTING_BOOL(disable_speed_cameras, false, "Game", "ITC",
                 "No speed cameras in the free run: no red flash, no camera shot, nothing recorded.");

namespace {
using game::ViewportSetRoll;
using game::ViewportSetNearClip;
using game::RaceCameraSetMode;

using game::CameraPass;
using game::CarSceneItem;
using game::CockpitCameraObject;
using game::CockpitPoint;
using game::CarInput;
using game::GameObject;
using game::Matrix;
using game::MessageDispatcher;
using game::RaceData;
using game::RaceModeMember;
using game::Vector;
using game::Viewport;
using game::Viewports;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

bool On() { return SBX_GET(native_race_camera); }

// RaceModeMember::camera_mode, Viewport::mode.
enum CameraMode : uint32_t {
  kChase = 0,
  kCockpit = 1,
  kHood = 2,
  kMode3 = 3,  // Not identified.
  kTv = 4,
  kScripted = 5,
};

// RaceData::play_mode values the camera checks.

constexpr uint32_t kViewButton = 0x40;
constexpr uint32_t kChaseResetButton = 0x80;

// RaceData::camera_flags.
constexpr uint32_t kTvInViews = 0x80;
constexpr uint32_t kCameraFlag20 = 0x20;
constexpr uint32_t kCameraFlag40 = 0x40;

constexpr uint32_t kCockpitCameraVtable = 0x82006AC4;

// kSecondCarModel +4 picks the scene's second car model for the cockpit
// in play mode 6.
constexpr uint32_t kPlayerCarScene = 0x826B2B24;
constexpr uint32_t kSecondCarModel = 0x826B72E0;

constexpr float kCockpitFov = 55.0f;  // Before scaling for the screen.
constexpr float kCockpitNearClip = 0.1f;

constexpr float kLookStickScale = 3.0518509447574615e-05f;  // 1 / 32767
constexpr float kLookRange = -1.0471975803375244f;           // -60 degrees

// Posted when camera_flags 0x20/0x40 change state 2 or 4; reader not traced.
constexpr uint32_t kMessage58 = 58;

constexpr float kPi = 3.14159274f;
constexpr float kTwoPi = 6.28318548f;

Viewports* GetViewports() { return At<Viewports>(*At<u32_be>(game::kViewports)); }
RaceData* GetRaceData() { return At<RaceData>(*At<u32_be>(game::kRaceData)); }
CameraPass* MainCameraPass() { return At<CameraPass>(game::kCameraPasses); }

// --- Vector math (row vectors: v * M) ---

struct Vec4 {
  float x, y, z, w;
};

Vec4 Load(const Vector& v) { return {v.x, v.y, v.z, v.w}; }

// Car-space defaults written by the cockpit camera's start.
constexpr Vec4 kCockpitEyeOffset = {-0.32f, 1.0f, -0.3f, 1.0f};
constexpr Vec4 kCockpitTargetOffset = {1.0f, 1.0f, -0.3f, 1.0f};
constexpr Vec4 kCockpitUpOffset = {0.0f, 1.0f, 0.0f, 1.0f};
constexpr Vec4 kCockpitAlternateTargetOffset = {-0.8f, 1.1f, 0.0f, 1.0f};
void Store(Vector& to, const Vec4& v) {
  to.x = v.x;
  to.y = v.y;
  to.z = v.z;
  to.w = v.w;
}

struct Mat4 {
  Vec4 rows[4];
};

float Component(const Vec4& v, int i) {
  switch (i) {
    case 0: return v.x;
    case 1: return v.y;
    case 2: return v.z;
    default: return v.w;
  }
}

Vec4 Transform(const Vec4& v, const Mat4& m) {
  Vec4 out;
  float* o = &out.x;
  for (int c = 0; c < 4; c++) {
    o[c] = v.x * Component(m.rows[0], c) + v.y * Component(m.rows[1], c) +
           v.z * Component(m.rows[2], c) + v.w * Component(m.rows[3], c);
  }
  return out;
}

Mat4 Multiply(const Mat4& a, const Mat4& b) {
  Mat4 out;
  for (int r = 0; r < 4; r++) {
    out.rows[r] = Transform(a.rows[r], b);
  }
  return out;
}

Mat4 Translation(const Vec4& position) {
  return {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {position.x, position.y, position.z, 1}}};
}

Mat4 RotationY(float angle) {
  const float s = std::sin(angle);
  const float c = std::cos(angle);
  return {{{c, 0, -s, 0}, {0, 1, 0, 0}, {s, 0, c, 0}, {0, 0, 0, 1}}};
}

// All 0 for the same point. w is scaled with the rest, as the game leaves
// it; only x, y and z are used.
Vec4 Direction(const Vector& from, const Vector& to) {
  Vec4 d = {to.x - from.x, to.y - from.y, to.z - from.z, 1.0f};
  const float length_squared = d.x * d.x + d.y * d.y + d.z * d.z;
  if (length_squared == 0.0f) {
    return {0, 0, 0, 0};
  }
  const float scale = 1.0f / std::sqrt(length_squared);
  return {d.x * scale, d.y * scale, d.z * scale, d.w * scale};
}

// --- Shared camera mode steps ---

// Filled by CameraTarget::Track (sub_82151358).
Vec4 CarPosition(const GameObject& camera) { return Load(camera.target.position); }
Mat4 CarRotation(const GameObject& camera) {
  const game::Matrix& m = camera.target.rotation;
  return {{Load(m.right), Load(m.up), Load(m.forward), Load(m.position)}};
}

void FollowCar(Guest& g, GameObject* camera) {
  game::CameraTargetTrack(g, &camera->target, At<game::Vehicle>(camera->car));  // CameraMode::FollowCar
}

int32_t ScreenWidth(Guest& g) {
  const uint32_t display = *At<u32_be>(game::kDisplay);
  const uint32_t mode = g.CallVirtual(At<uint8_t>(display), game::DisplaySlots::kVideoOutput);
  const uint32_t settings = g.CallVirtual(At<uint8_t>(mode), game::VideoOutputSlots::kSettings);
  return At<game::DisplaySettings>(settings)->width;
}

// CameraMode::FovForScreen (sub_82150A50)
float FovForScreen(Guest& g, float degrees) {
  return game::CameraZoomFromFov(g, double(degrees), double(float(ScreenWidth(g))));
}

void SetFov(Guest& g, Viewport* viewport, float fov) {
  game::ViewportSetZoom(g, viewport, double(fov));  // Viewport::SetFov
}



// --- Cockpit camera (mode 1) ---

// kCockpitPoints is writable data, so it's read live.
bool FindCockpitPoint(Guest& g, CockpitPoint* point) {
  RaceData* race = GetRaceData();
  int32_t which_model = 0;
  if (race->play_mode == game::RaceData::kPlaySystemLink && race->racers.unknown_444768[1] == 2) {
    which_model = At<u32_be>(kSecondCarModel)[1] == 0 ? 1 : 0;
  }
  const CarSceneItem* item =
      game::CarSceneFindModel(At<game::CarScene>(*At<u32_be>(kPlayerCarScene)), 2, which_model);
  if (item == nullptr) {
    return false;
  }
  *point = *guest::Element<CockpitPoint>(game::kCockpitPoints, item->model_block);
  return true;
}

void SetCockpitLens(Guest& g, Viewport* viewport) {
  SetFov(g, viewport, FovForScreen(g, kCockpitFov));
  ViewportSetNearClip(kCockpitNearClip);
  ViewportSetRoll(viewport, 0.0f);
}

// CockpitCamera::Start
void StartCockpit(Guest& g, CockpitCameraObject* cockpit, Viewport* viewport, uint32_t car) {
  GameObject& camera = cockpit->camera.object;
  camera.car = 0;
  camera.viewport = 0;
  camera.target.SetW(1.0f);
  camera.vtable = kCockpitCameraVtable;
  cockpit->camera.unknown_1088.w = 1.0f;

  camera.car = car;
  camera.viewport = AddressOf(viewport);
  SetCockpitLens(g, viewport);
  Store(viewport->eye_offset, kCockpitEyeOffset);
  Store(viewport->target_offset, kCockpitTargetOffset);
  Store(viewport->up_offset, kCockpitUpOffset);
  Store(viewport->alternate_target_offset, kCockpitAlternateTargetOffset);
  game::CameraCurveLoad(g, reinterpret_cast<game::CameraCurve*>(cockpit->camera.unknown_352), 0, 30);
  FollowCar(g, &camera);
  cockpit->camera.unknown_1088 = camera.target.turn;
  cockpit->look_angle = 0.0f;
}

// CockpitCamera::Update
void UpdateCockpit(Guest& g, CockpitCameraObject* cockpit) {
  GameObject& camera = cockpit->camera.object;
  FollowCar(g, &camera);
  Viewport* viewport = At<Viewport>(camera.viewport);
  SetCockpitLens(g, viewport);

  // The game doesn't check for a missing car model; use the start's defaults.
  CockpitPoint point;
  if (!FindCockpitPoint(g, &point)) {
    point.eye = viewport->eye_offset;
    point.target = viewport->target_offset;
  }
  const Mat4 rotation = CarRotation(camera);
  const Mat4 world = Multiply(rotation, Translation(CarPosition(camera)));
  Store(viewport->eye, Transform(Load(point.eye), world));
  Store(viewport->target, Transform(Load(point.target), world));
  viewport->alternate_target = viewport->target;
  Store(viewport->up, Transform(Load(viewport->up_offset), rotation));

  const Vec4 turned = Transform(Direction(viewport->eye, viewport->target),
                                RotationY(cockpit->look_angle));
  viewport->target.x = viewport->eye.x + turned.x;
  viewport->target.y = viewport->eye.y + turned.y;
  viewport->target.z = viewport->eye.z + turned.z;

  {
    // Result unused; kept as the game makes the call.
    guest::StackFrame frame(g.ctx, 112);
    Vector* position = At<Vector>(frame.Local(80));
    *position = camera.target.position;
    g.Call(sub_820C2068, position, 1);
  }

  // The reflection cube is built from 1 m in front of the eye.
  const Vec4 ahead = Direction(viewport->eye, viewport->target);
  viewport->reflection_center.x = viewport->eye.x + ahead.x;
  viewport->reflection_center.y = viewport->eye.y + ahead.y;
  viewport->reflection_center.z = viewport->eye.z + ahead.z;
  viewport->reflection_center.w = 1.0f;
}

// --- Race camera ---

// RaceCamera::ResetRolls (sub_821509F8)
void ResetRolls(Guest& g) {
  Viewports* viewports = GetViewports();
  ViewportSetRoll(viewports->players[0], 0.0f);
  ViewportSetRoll(viewports->players[1], 0.0f);
}

// Each mode's Start snaps its camera to the car and returns the camera.
uint32_t StartCamera(Guest& g, RaceModeMember* member, uint32_t mode, Viewport* viewport,
                     uint32_t car, int player) {
  switch (mode) {
    case kChase:
      game::ChaseCameraStart(g, &member->chase_camera, AddressOf(viewport), car);
      return AddressOf(&member->chase_camera);
    case kCockpit:
      return game::CockpitCameraStart(g, &member->cockpit_camera, viewport, car);
    case kHood:
      game::HoodCameraStart(g, &member->hood_cameras[player], AddressOf(viewport), car);
      return AddressOf(&member->hood_cameras[player]);
    case kMode3:
      game::IntroCameraStart(g, &member->unknown_camera, AddressOf(viewport), car);
      return AddressOf(&member->unknown_camera);
    case kTv:
      game::TvCamerasStart(g, &member->tv_cameras, AddressOf(viewport), car);
      return AddressOf(&member->tv_cameras);
    case kScripted:
      return game::camera_modes::ScriptedCameraStart(g, &member->scripted_camera,
                                                     guest::AddressOf(viewport), car);
    default:
      return 0;
  }
}


// TV joins the cycle likely only in replays. Split screen has no view button.
void StepView(Viewport* viewport, bool tv_in_views, bool split_screen) {
  const uint32_t mode = viewport->mode;
  if (tv_in_views) {
    switch (mode) {
      case kChase: viewport->mode = kTv; break;
      case kTv: viewport->mode = kCockpit; break;
      case kCockpit: viewport->mode = kHood; break;
      case kHood: viewport->mode = kChase; break;
      default: break;
    }
    return;
  }
  if (split_screen) {
    return;
  }
  switch (mode) {
    case kChase: viewport->mode = kCockpit; break;
    case kCockpit: viewport->mode = kHood; break;
    case kHood: viewport->mode = kChase; break;
    default: break;
  }
}

using game::QueueMessage;

// A race entry part's factors (+836, count +964), as the race HUD's prize reads them.
struct PartFactor {
  guest::i32_be id;
  guest::f32_be factor;
};

// RaceEntryPart::AddFactor: appends one, unchecked as in the game.
void AddPartFactor(game::RaceEntryPart* part, int16_t id, float factor) {
  PartFactor* factors = reinterpret_cast<PartFactor*>(part->unknown_836);
  const int16_t count = int16_t(uint16_t(part->unknown_964));
  factors[count].id = id;
  factors[count].factor = factor;
  part->unknown_964 = uint16_t(count + 1);
}

// CameraPass::RecordTint: a rectangle over the whole of camera pass `index`,
// `argb` colored, recorded at draw layer `layer`. The rectangle sits in the
// original's frame (+96); its word +76 is left as the stack held it.
void RecordPassTint(Guest& g, uint32_t index, uint32_t layer, uint32_t argb) {
  constexpr float kOne = 1.0f;
  constexpr float kZero = 0.0f;
  guest::StackFrame frame(g.ctx, 224);
  game::ColorRect* rect = At<game::ColorRect>(frame.Local(96));
  CameraPass* pass = At<CameraPass>(game::kCameraPasses + index * uint32_t(sizeof(CameraPass)));
  rect->transform.right = Vector{kOne, kZero, kZero, kZero};
  rect->transform.up = Vector{kZero, kOne, kZero, kZero};
  rect->transform.forward = Vector{kZero, kZero, kOne, kZero};
  rect->transform.position = Vector{kZero, kZero, kZero, kOne};
  rect->kind = 0;
  rect->unknown_68 = 0;
  rect->unknown_72 = 2;
  rect->unknown_80 = 0;
  rect->unknown_84 = 0;
  rect->width = pass->viewport_width;
  rect->height = pass->viewport_height;
  rect->color[0] = (argb >> 16) & 0xFF;
  rect->color[1] = (argb >> 8) & 0xFF;
  rect->color[2] = argb & 0xFF;
  rect->color[3] = argb >> 24;
  g.Call(sub_8217A260, rect, pass, layer);  // ColorRect::Record
}

// The speed cameras (camera_flags 0x20/0x40 with race_mode 2, the free run
// and its replays): RaceModeZones::Tick sets one off when the car passes one
// of eight spots above 200 or 250 km/h. Set off, the km/h over is added to
// the player's race entry (part 0's factor list, id = the camera) and the
// first pass is tinted red; in the TV view (replays) the fixed TV camera
// shows the spot for 90 ticks, with message 58 around it.
void Step827892(Guest& g, RaceModeMember* member, MessageDispatcher* dispatcher) {
  g.Call(sub_82290E38, &member->unknown_68528[0]);
  const int32_t block = member->unknown_77360;
  bool post = false;
  switch (member->unknown_77364) {
    case 1: {
      g.Call(sub_820BFF60, member->unknown_77372);  // Vehicle::GetSpeedKmh
      const float speed = float(g.ctx.f1.f64);
      game::RaceProgress* progress = At<game::RaceProgress>(*At<u32_be>(game::kRaceProgress));
      AddPartFactor(&progress->entry.parts[0], int16_t(block),
                    speed - member->unknown_68528[block].unknown_1064);
      break;
    }
    case 2:
      member->tv_cameras.unknown_448 = AddressOf(&member->unknown_68528[block]);
      post = true;
      break;
    case 4:
      member->tv_cameras.unknown_448 = 0;
      post = true;
      break;
    default:
      break;
  }
  if (post) {
    QueueMessage(dispatcher, kMessage58);
  }
  if (member->unknown_77364 != 0) {
    RecordPassTint(g, 0, 667, 0x40FF0000u);  // Translucent red over the first pass.
  }
}

// RaceCamera::Update
void Update(Guest& g, RaceModeMember* member, MessageDispatcher* dispatcher) {
  const uint32_t controller = member->followed_controller & 0xFF;
  const CarInput pad = *At<CarInput>(At<u32_be>(game::kCarInputs)[controller]);
  Viewports* viewports = GetViewports();
  Viewport* player1 = viewports->players[0];
  RaceData* race = GetRaceData();
  const bool tv_in_views = (race->camera_flags & kTvInViews) != 0;

  if ((pad.flags & kViewButton) != 0) {
    StepView(player1, tv_in_views, viewports->split_screen != 0);
  }
  // TV cameras keep tracking while another view is in use.
  if (tv_in_views && player1->mode != kTv && member->active_cameras[0] != nullptr) {
    game::TvCameraTrack(g, &member->tv_cameras,
                        AddressOf(&member->active_cameras[0]->target.route_position.section));
  }
  if (player1->mode != member->camera_mode) {
    game::RaceCameraSetMode(g, member, uint32_t(player1->mode));
  }
  if ((pad.flags & kChaseResetButton) != 0 && member->camera_mode == kChase) {
    member->chase_camera.reset_behind = 1;
  }
  if (member->camera_mode == kCockpit) {
    member->cockpit_camera.look_angle = float(int16_t(pad.look)) * kLookStickScale * kLookRange;
  }
  // --disable_speed_cameras: no new trap starts (one already set off runs
  // to its end, so its fixed camera and pause are undone as usual).
  if (race->race_mode == 2 &&
      (race->camera_flags & (kCameraFlag20 | kCameraFlag40)) != 0 &&
      (!SBX_GET(disable_speed_cameras) || member->unknown_77368 != 0)) {
    Step827892(g, member, dispatcher);
  }

  if (member->active_cameras[0] != nullptr) {
    g.CallVirtual(member->active_cameras[0].get(), 0);  // the camera's Update
  }
  if (viewports->split_screen != 0 && member->active_cameras[1] != nullptr) {
    g.CallVirtual(member->active_cameras[1].get(), 0);
  }
  game::ViewportUpdateEntries(g, viewports->players[0]);  // Viewport::Update
  if (viewports->split_screen != 0) {
    game::ViewportUpdateEntries(g, viewports->players[1]);
  }
}

// Play mode 6 (one of two players). Returns true if this decides it.
bool FollowsSecondRacer(Guest& g, RaceData* race, bool* second) {
  if (race->play_mode != game::RaceData::kPlaySystemLink) {
    return false;
  }
  guest::StackFrame frame(g.ctx, 224);  // The result's size isn't known; the original's frame.
  const uint32_t found = frame.Local(80);
  game::StagesCopy(g, At<game::Stage>(found), &race->stages, -1);
  if (*At<u32_be>(found) == 1) {
    return false;
  }
  *second = At<u32_be>(kSecondCarModel)[1] == 0;
  return true;
}

// RaceCamera::Start: options view 0 hood, 1 cockpit, 2 chase; hood for both
// in split screen.
void Start(Guest& g, RaceModeMember* member) {
  Viewports* viewports = GetViewports();
  Viewport* player1 = viewports->players[0];
  Viewport* player2 = viewports->players[1];
  const uint32_t save = AddressOf(game::SaveDataOf(0));  // GameData::Get: the save
  const uint32_t option = At<game::SaveData>(save)->options.camera_view;
  RaceData* race = GetRaceData();
  if (race->play_mode == game::RaceData::kPlaySplitScreen) {
    viewports->split_screen = 1;
  }
  bool second = false;
  if (FollowsSecondRacer(g, race, &second)) {
    member->followed_racer = second ? 1 : 0;
    member->followed_controller = second ? 1 : 0;
  }
  if (viewports->split_screen == 0) {
    switch (option) {
      case 0: member->start_view = kHood; break;
      case 1: member->start_view = kCockpit; break;
      default: member->start_view = kChase; break;
    }
    player1->mode = member->start_view;
  } else {
    member->start_view = kHood;
    player1->mode = kHood;
    player2->mode = member->start_view;
  }
  game::RaceCameraSetMode(g, member, uint32_t(member->start_view));
  member->saved_view = member->start_view;
}

// RaceCamera::Restore: the next Update applies the saved view.
void Restore(Guest& g, RaceModeMember* member) {
  Viewports* viewports = GetViewports();
  Viewport* player1 = viewports->players[0];
  Viewport* player2 = viewports->players[1];
  RaceData* race = GetRaceData();
  bool second = false;
  if (!FollowsSecondRacer(g, race, &second)) {
    second = false;
  }
  member->followed_racer = second ? 1 : 0;
  member->followed_controller = second ? 1 : 0;
  if (race->play_mode == game::RaceData::kPlaySplitScreen) {
    viewports->split_screen = 1;
    player1->mode = kHood;
    player2->mode = kHood;
    game::RaceCameraSetMode(g, member, uint32_t(kHood));
    return;
  }
  player1->mode = member->saved_view;
}

}  // namespace

#define SBX_RACE_CAMERA_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                 \
  if (!On()) {                         \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

namespace game {

// CockpitCamera::Start
uint32_t CockpitCameraStart(Guest& g, CockpitCameraObject* cockpit, Viewport* viewport, uint32_t car) {
  StartCockpit(g, cockpit, viewport, car);
  return AddressOf(cockpit);
}

// RaceCamera::SetMode: in split screen, hood mode starts one per player.
// Every call snaps the camera to the car: a cut.
void RaceCameraSetMode(Guest& g, RaceModeMember* member, uint32_t mode) {
  game::NoteCameraCut(game::CameraCut::kModeChange);
  uint32_t cars[2];
  cars[0] = (game::RacerVehicle(g, 0));  // Racers::Vehicle
  cars[1] = (game::RacerVehicle(g, 1));
  Viewports* viewports = GetViewports();
  Viewport* player1 = viewports->players[0];
  Viewport* player2 = viewports->players[1];
  member->camera_mode = mode;
  player1->mode = mode;
  player2->mode = member->camera_mode;
  g.Call(sub_82290970, &member->unknown_68528[0], cars[0]);
  ResetRolls(g);
  member->active_cameras[0] = nullptr;
  member->active_cameras[1] = nullptr;

  const uint32_t followed = cars[member->followed_racer & 1];
  uint32_t last = 0;
  if (mode == kHood && viewports->split_screen != 0) {
    last = StartCamera(g, member, kHood, player1, cars[0], 0);
    member->active_cameras[0].address = last;
    last = StartCamera(g, member, kHood, player2, cars[1], 1);
    member->active_cameras[1].address = last;
  } else if (mode <= kScripted) {
    last = StartCamera(g, member, mode, player1, followed, 0);
    member->active_cameras[0].address = last;
  }
  g.ctx.r3.u64 = last;
}

// Viewport::SetNearClip: every viewport shares pass 0.
void ViewportSetNearClip(float value) { MainCameraPass()->near_plane = value; }

// Viewport::SetRoll: skips view 18; the mirror (view 1) rolls the other way.
void ViewportSetRoll(Viewport* viewport, float angle) {
  float roll = angle + kPi;
  if (std::isfinite(roll)) {
    while (roll > kTwoPi) {
      roll -= kTwoPi;
    }
    while (roll < 0.0f) {
      roll += kTwoPi;
    }
  }
  roll -= kPi;
  for (int view = 0; view < Viewport::kViews; view++) {
    if (view == 18) {
      continue;
    }
    viewport->views[view].roll = view == 1 ? -roll : roll;
  }
}

// CameraPass::SetFromViewport: a player's viewport view's eye, target, up, zoom, far plane and roll.
void CameraPassSetFromViewport(Guest& g, CameraPass* pass, uint32_t player, uint32_t view_index) {
  const ViewportView& view = GetViewports()->players[player]->views[view_index];
  pass->eye = view.eye;
  pass->target = view.target;
  pass->up = view.up;
  PassSetZoom(g, pass, double(float(view.fov)));
  pass->far_plane = view.unknown_72;
  pass->roll = view.roll;
  g.Call(sub_820A3B98, pass);  // CameraPass::Update
}

}  // namespace game

// RaceCamera::SetMode: r3 the race mode's member, r4 the mode.
extern "C" REX_FUNC(sub_82157188) {
  SBX_RACE_CAMERA_FALLBACK(sub_82157188)
  RaceCameraSetMode(g, At<RaceModeMember>(ctx.r3.u32), ctx.r4.u32);
}

// RaceCamera::Update (sub_821573E0), from subtick/per_frame_logic.cpp's override.
void hooks::NativeRaceCamera_Update(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_821573E0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  Update(g, At<RaceModeMember>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

// RaceCamera::Start
extern "C" REX_FUNC(sub_82157728) {
  SBX_RACE_CAMERA_FALLBACK(sub_82157728)
  Start(g, At<RaceModeMember>(ctx.r3.u32));
}

// RaceCamera::Restore
extern "C" REX_FUNC(sub_82157868) {
  SBX_RACE_CAMERA_FALLBACK(sub_82157868)
  Restore(g, At<RaceModeMember>(ctx.r3.u32));
}

// RaceCamera::ResetRolls
extern "C" REX_FUNC(sub_821509F8) {
  SBX_RACE_CAMERA_FALLBACK(sub_821509F8)
  ResetRolls(g);
}

// CockpitCamera::Start
extern "C" REX_FUNC(sub_82152A28) {
  SBX_RACE_CAMERA_FALLBACK(sub_82152A28)
  ctx.r3.u64 = game::CockpitCameraStart(g, At<CockpitCameraObject>(ctx.r3.u32), At<Viewport>(ctx.r4.u32), ctx.r5.u32);
}

// CockpitCamera::Update (vtable slot 0)
extern "C" REX_FUNC(sub_82151B18) {
  SBX_RACE_CAMERA_FALLBACK(sub_82151B18)
  UpdateCockpit(g, At<CockpitCameraObject>(ctx.r3.u32));
}

// Viewport::SetRoll: f1 in radians.
extern "C" REX_FUNC(sub_820AA288) {
  SBX_RACE_CAMERA_FALLBACK(sub_820AA288)
  ViewportSetRoll(At<Viewport>(ctx.r3.u32), float(ctx.f1.f64));
}

// Viewport::SetNearClip
extern "C" REX_FUNC(sub_820AA320) {
  SBX_RACE_CAMERA_FALLBACK(sub_820AA320)
  ViewportSetNearClip(float(ctx.f1.f64));
}

// CameraPass::SetFromViewport: r4 player, r5 view.
extern "C" REX_FUNC(sub_820AA460) {
  SBX_RACE_CAMERA_FALLBACK(sub_820AA460)
  game::CameraPassSetFromViewport(g, At<CameraPass>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// CameraPass::RecordTint: r3 the pass, r4 the layer, r5 the color.
extern "C" REX_FUNC(sub_820A00B0) {
  SBX_RACE_CAMERA_FALLBACK(sub_820A00B0)
  RecordPassTint(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// RaceEntryPart::AddFactor: r4 the id (its halfword), f1 the factor.
extern "C" REX_FUNC(sub_82101AE0) {
  SBX_RACE_CAMERA_FALLBACK(sub_82101AE0)
  AddPartFactor(At<game::RaceEntryPart>(ctx.r3.u32), int16_t(ctx.r4.u32), float(ctx.f1.f64));
}
