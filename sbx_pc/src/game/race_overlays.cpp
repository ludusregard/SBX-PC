// Race overlays (--native_race_overlays): the race's overlay list, each car's
// overlays and their views, and the sprites', smoke's, particles' and
// sparks' constructors, resets, inits, setters and destructors, and the
// model sprites' and trails' records.
// subtick/per_frame_logic.cpp wraps the list's update and recording for
// --subtick (RaceOverlays::Run and Record, sub_8215BE00 and sub_8215BE80).

#include "base/float_convert.h"
#include "base/integer_ops.h"
#include "base/settings.h"
#include "game/collision.h"
#include "game/game_modes.h"
#include "game/load_poll.h"
#include "game/model.h"
#include "game/physics.h"
#include "game/race_camera.h"
#include "game/race_overlays.h"
#include "game/race_setup.h"
#include "game/render_services.h"
#include "game/save_data.h"
#include "game/scene_loads.h"
#include "game/scene_models.h"
#include "game/scene_points.h"
#include "game/std_types.h"
#include "game/strings.h"
#include "game/vector_unit.h"
#include "game/vehicle.h"
#include "hooks/native_calls.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <vector>

SBX_SETTING_BOOL(native_race_overlays, true, "Overrides", "Race",
                 "Race overlays: markers, sprites, smoke, particles, sparks and trails.");

namespace {

using game::CarOverlays;
using game::LightSprite;
using game::Marker;
using game::ModelSprite;
using game::Overlay;
using game::OverlayScene;
using game::OverlayView;
using game::Particle;
using game::ParticleSlot;
using game::ParticlesB;
using game::SmokeEmitter;
using game::Smoke;
using game::Sparks;
using game::SpriteState;
using game::Trail;
using game::Contact;
using game::WheelOverlayState;
using game::WheelSmoke;
using game::CarOverlaysParameters;
using game::TrailPoint;
using game::Spark;
using game::SparkSlot;
using game::Matrix;
using game::MarkerParameters;
using game::SingleSprite;
using game::SmokeFrame;
using game::SmokePuff;
using game::EffectParameters;
using guest::f32_be;
using game::Vector;
using game::ViewDesc;
using guest::At;
using guest::Guest;
using guest::ptr;

bool On() { return SBX_GET(native_race_overlays); }

// An empty function.
constexpr uint32_t kParticleDestructor = 0x821611F0;
constexpr uint32_t kParticleConstructor = 0x8212AE38;  // Particle::Particle
constexpr uint32_t kOnTexturesLoaded = 0x82125188;  // CarOverlays::OnTexturesLoaded

void SetW(Vector& v) { v.w = 1.0f; }

void SetOrigin(Vector& v) {
  v.x = 0.0f;
  v.y = 0.0f;
  v.z = 0.0f;
  v.w = 1.0f;
}

// A spark's five points in order.
std::array<Vector*, 5> SparkPoints(game::Spark& spark) {
  return {&spark.points_0[0], &spark.points_0[1], &spark.velocity, &spark.position, &spark.tail};
}

void ResetState(SpriteState& state) {
  for (Vector& point : state.points) {
    SetOrigin(point);
  }
  state.flags[0] = 0;
  state.flags[1] = 0;
  state.flags[2] = 0;
  state.flags[3] = 1;
  state.unknown_96 = 0;
  state.unknown_100 = 0.0f;
  state.unknown_104 = 0.0f;
  state.unknown_108 = 0;
  state.unknown_112 = 0;
}

// Overlay::Overlay (sub_82126068). Destructors call it too, to restore the base vtable.
void ConstructOverlay(Guest& g, void* overlay) { g.Call(sub_82126068, overlay); }

// SmokeEmitter::SmokeEmitter (sub_8212ACC0): every point's w 1.0.
void ConstructSmokeEmitter(SmokeEmitter* emitter) {
  for (Vector& point : emitter->points_0) {
    SetW(point);
  }
  SetW(emitter->frame.right);
  SetW(emitter->frame.up);
  SetW(emitter->frame.forward);
  SetW(emitter->frame.position);
  SetW(emitter->frame_point);
  for (Particle& particle : emitter->particles) {
    SetW(particle.position);
    SetW(particle.velocity);
  }
}

// CarOverlays::ClearViews (sub_82125F38)
void ClearViews(CarOverlays* overlays) {
  for (ptr<OverlayView>& view : overlays->views) {
    view = nullptr;
  }
}

template <typename T, size_t N>
void DestroyArray(Guest& g, T (&array)[N], uint32_t destructor) {
  game::ArrayDestroy(g, array, uint32_t(sizeof(T)), int32_t(N), destructor);
}

}  // namespace

#define SBX_RACE_OVERLAYS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                   \
  if (!On()) {                           \
    __imp__##name(ctx, base);            \
    return;                              \
  }                                      \
  Guest g(ctx, base);

namespace game {

// ParticlesB::~ParticlesB (sub_8212B9F0)
void DestroyParticlesB(Guest& g, ParticlesB* particles) {
  particles->overlay.vtable = ParticlesB::kVtable;
  for (int i = 14; i >= 0; i--) {
    ArrayDestroy(g, &particles->slots[i].particle, uint32_t(sizeof(Particle)), 1,
                 kParticleDestructor);
  }
  ConstructOverlay(g, particles);
}

// LightSprite::LightSprite (sub_8211F220)
void ConstructLightSprite(Guest& g, LightSprite* sprite) {
  ConstructOverlay(g, sprite);
  sprite->overlay.vtable = LightSprite::kVtable;
  for (Vector& point : sprite->state.points) {
    SetW(point);
  }
  SetW(sprite->unknown_272);
}

// ModelSprite::ModelSprite (sub_82122A40)
void ConstructModelSprite(Guest& g, ModelSprite* sprite) {
  ConstructOverlay(g, sprite);
  sprite->overlay.vtable = ModelSprite::kVtable;
  for (Vector& point : sprite->state.points) {
    SetW(point);
  }
  SetW(sprite->unknown_368);
  SetW(sprite->facing);
  for (Vector& point : sprite->points) {
    SetW(point);
  }
}

// Marker::Marker (sub_8212C580)
void ConstructMarker(Guest& g, Marker* marker) {
  ConstructOverlay(g, marker);
  marker->overlay.vtable = Marker::kVtable;
  for (Vector& point : marker->state.points) {
    SetW(point);
  }
  SetW(marker->camera_position);
}

// Sparks::Sparks (sub_8212D6F8)
void ConstructSparks(Guest& g, Sparks* sparks) {
  ConstructOverlay(g, sparks);
  sparks->overlay.vtable = Sparks::kVtable;
  for (SparkSlot& slot : sparks->sparks) {
    for (Vector* point : SparkPoints(slot.spark)) {
      SetW(*point);
    }
    SetW(slot.spark.trail);
  }
  SetW(sparks->position);
  for (Vector& point : sparks->jitter) {
    SetW(point);
  }
}

// OverlayView::OverlayView (sub_82126288)
void ConstructOverlayView(OverlayView* view) {
  view->vtable = OverlayView::kVtable;
  view->desc.vehicle = nullptr;
  view->desc.model = 0;
}

}  // namespace game

// Overlay::Overlay: r3 the overlay.
extern "C" REX_FUNC(sub_82126068) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126068)
  At<Overlay>(ctx.r3.u32)->vtable = Overlay::kVtable;
}

// CarOverlays::SetTextures: r3 the car's overlays, r4 the texture table.
// Particle effect C shares the function (its table is at the same place).
extern "C" REX_FUNC(sub_82123480) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82123480)
  At<CarOverlays>(ctx.r3.u32)->textures = ctx.r4.u32;
}

// LightSprite::LightSprite: r3 the sprite. Returns it.
extern "C" REX_FUNC(sub_8211F220) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F220)
  const uint32_t sprite = ctx.r3.u32;
  game::ConstructLightSprite(g, At<LightSprite>(sprite));
  ctx.r3.u64 = sprite;
}

// LightSprite::Reset: r3 the sprite.
extern "C" REX_FUNC(sub_8211EBB0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211EBB0)
  LightSprite* sprite = At<LightSprite>(ctx.r3.u32);
  SetOrigin(sprite->unknown_272);
  ResetState(sprite->state);
  sprite->state.unknown_116 = 4;
}

// ModelSprite::ModelSprite: r3 the sprite. Returns it.
extern "C" REX_FUNC(sub_82122A40) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82122A40)
  const uint32_t sprite = ctx.r3.u32;
  game::ConstructModelSprite(g, At<ModelSprite>(sprite));
  ctx.r3.u64 = sprite;
}

// ModelSprite::Reset: r3 the sprite.
extern "C" REX_FUNC(sub_8211F5F0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F5F0)
  ModelSprite* sprite = At<ModelSprite>(ctx.r3.u32);
  ResetState(sprite->state);
  sprite->state.unknown_112 = 9;
  sprite->state.unknown_116 = 4;
  sprite->position_index = 9;
  sprite->texture_index = 12;
  sprite->twinkle_lit = 0;
  SetOrigin(sprite->unknown_368);
  SetOrigin(sprite->facing);
  sprite->racer_id = -1;
  sprite->car_kind = -1;
  for (Vector& point : sprite->points) {
    SetOrigin(point);
  }
}

// Marker::Marker: r3 the marker. Returns it.
extern "C" REX_FUNC(sub_8212C580) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212C580)
  const uint32_t marker = ctx.r3.u32;
  game::ConstructMarker(g, At<Marker>(marker));
  ctx.r3.u64 = marker;
}

// Marker::Reset: r3 the marker.
extern "C" REX_FUNC(sub_8212BB98) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212BB98)
  Marker* marker = At<Marker>(ctx.r3.u32);
  SetOrigin(marker->camera_position);
  marker->at_zero_distance = 1;
  ResetState(marker->state);
}

// Marker::SetCameraPosition: r3 the marker, r4 the position.
extern "C" REX_FUNC(sub_8212BD78) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212BD78)
  At<Marker>(ctx.r3.u32)->camera_position = *At<Vector>(ctx.r4.u32);
}

// SmokeEmitter::SmokeEmitter: r3 the emitter.
extern "C" REX_FUNC(sub_8212ACC0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212ACC0)
  ConstructSmokeEmitter(At<SmokeEmitter>(ctx.r3.u32));
}

// Particle::Particle: r3 the particle.
extern "C" REX_FUNC(sub_8212AE38) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212AE38)
  Particle* particle = At<Particle>(ctx.r3.u32);
  SetW(particle->position);
  SetW(particle->velocity);
}

// Smoke::~Smoke: r3 the smoke. Returns it.
extern "C" REX_FUNC(sub_8212AD18) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212AD18)
  Smoke* smoke = At<Smoke>(ctx.r3.u32);
  smoke->overlay.vtable = Smoke::kVtable;
  for (int i = 44; i >= 0; i--) {
    DestroyArray(g, smoke->emitters[i].particles, kParticleDestructor);
  }
  ConstructOverlay(g, smoke);
  ctx.r3.u64 = guest::AddressOf(smoke);
}

// Smoke::SetVelocity: r3 the smoke, r4 the velocity.
extern "C" REX_FUNC(sub_8212A2D0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212A2D0)
  At<Smoke>(ctx.r3.u32)->velocity = *At<Vector>(ctx.r4.u32);
}

// ParticlesB::~ParticlesB: r3 the particles. Returns it.
extern "C" REX_FUNC(sub_8212B9F0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212B9F0)
  const uint32_t particles = ctx.r3.u32;
  game::DestroyParticlesB(g, At<ParticlesB>(particles));
  ctx.r3.u64 = particles;
}

// ParticlesB::SetPosition: r3 the particles, r4 the position.
extern "C" REX_FUNC(sub_8212B4D8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212B4D8)
  At<ParticlesB>(ctx.r3.u32)->position = *At<Vector>(ctx.r4.u32);
}

// Sparks::Sparks: r3 the sparks. Returns them.
extern "C" REX_FUNC(sub_8212D6F8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212D6F8)
  const uint32_t sparks = ctx.r3.u32;
  game::ConstructSparks(g, At<Sparks>(sparks));
  ctx.r3.u64 = sparks;
}

// Sparks::SetPosition: r3 the sparks, r4 the position.
extern "C" REX_FUNC(sub_8212CDC0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212CDC0)
  At<Sparks>(ctx.r3.u32)->position = *At<Vector>(ctx.r4.u32);
}

// Trail::SetLastPosition: r3 the trail, r4 the position.
extern "C" REX_FUNC(sub_82129438) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82129438)
  At<Trail>(ctx.r3.u32)->last_position = *At<Vector>(ctx.r4.u32);
}

// OverlayView::OverlayView: r3 the view.
extern "C" REX_FUNC(sub_82126288) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126288)
  game::ConstructOverlayView(At<OverlayView>(ctx.r3.u32));
}

// OverlayView::Set: r3 the view, r4 its description. Returns the view.
extern "C" REX_FUNC(sub_821262A8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821262A8)
  At<OverlayView>(ctx.r3.u32)->desc = *At<ViewDesc>(ctx.r4.u32);
}

// OverlayView::WheelSlip: r3 the view; other arguments pass through.
extern "C" REX_FUNC(sub_82126478) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126478)
  g.Call(sub_820BFFB8, At<OverlayView>(ctx.r3.u32)->desc.vehicle);
}

// OverlayView::HasPoint: r3 the view; other arguments pass through.
extern "C" REX_FUNC(sub_82126480) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126480)
  g.Call(sub_820D9A78, At<OverlayView>(ctx.r3.u32)->desc.model);
}

// ViewDesc::Clear: r3 the description.
extern "C" REX_FUNC(sub_82126278) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126278)
  ViewDesc* desc = At<ViewDesc>(ctx.r3.u32);
  desc->vehicle = nullptr;
  desc->model = 0;
}

// CarOverlays::ClearViews: r3 the car's overlays.
extern "C" REX_FUNC(sub_82125F38) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82125F38)
  ClearViews(At<CarOverlays>(ctx.r3.u32));
}

// RaceOverlays::Clear: r3 the overlay list.
extern "C" REX_FUNC(sub_8215BDE0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215BDE0)
  ptr<game::CarOverlays>* overlays = At<ptr<game::CarOverlays>>(ctx.r3.u32);
  for (int i = 0; i < game::RaceOverlaysMachine::kOverlays; i++) {
    overlays[i] = nullptr;
  }
}

// ---- The overlay views' vehicle reads --------------------------------------

namespace game {
namespace {

constexpr uint32_t kRandomSeed = 0x826280E0;
constexpr uint32_t kRandomScale = 0x82002BB4;  // 1 / 32767
constexpr uint32_t kZero = 0x82000A24;
constexpr uint32_t kTrackScale = 0x82001F94;  // 0.1
constexpr uint32_t kRacerIdBound = 400;
// The render scene's queue and command list, kept by
// RaceOverlays::SetMarkerWords (sub_82127BF0).
constexpr uint32_t kMarkerWords = 0x826B5A3C;

constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kMemCommitTopDown = 0x801000;
constexpr uint32_t kPageReadWrite = 4;
constexpr uint32_t kMemRelease = 0x8000;

float Constant(uint32_t address) { return *At<f32_be>(address); }

Vehicle* ViewVehicle(const OverlayView* view) { return view->desc.vehicle; }

Wheel& ViewWheel(const OverlayView* view, uint32_t wheel) {
  return *(&ViewVehicle(view)->dynamics.wheels[0] + wheel);
}

RaceData* Race() { return At<RaceData>(*At<u32_be>(kRaceDataPointer)); }

ItemResult& ItemResultOf(uint32_t id) {
  return SaveDataOf(0)->item_results[id];
}

// VirtualFree (sub_82292D70)
void FreePages(Guest& g, uint32_t address) { g.Call(sub_82292D70, address, 0u, kMemRelease); }

// The object's destructor (slot 0) without freeing, then its pages.
void DeleteOverlayObject(Guest& g, u32_be& slot) {
  g.CallVirtual(At<void>(slot), guest::kDeletingDestructorSlot, 0u);
  FreePages(g, slot);
  slot = 0;
}

}  // namespace

// rand (sub_82290FA8): the game's own generator.
int32_t Random() {
  u32_be& seed = *At<u32_be>(kRandomSeed);
  seed = uint32_t(seed) * 1103515245u + 12345u;
  return int32_t((uint32_t(seed) >> 16) & 0x7FFF);
}

// RandomRange (sub_8211F2D8): low + (high - low) x rand() / 32767.
float RandomRange(double low, double high) {
  const int32_t r = Random();
  const float span = float(high - low);
  const float scaled = float(double(span) * double(float(r)));
  return float(std::fma(double(scaled), double(Constant(kRandomScale)), low));
}

// OverlayView::SpeedKmh (sub_821262C8): Vehicle::GetSpeedKmh (sub_820BFF60).
double OverlayViewSpeedKmh(Guest& g, const OverlayView* view) {
  g.Call(sub_820BFF60, ViewVehicle(view));
  return g.ctx.f1.f64;
}

// OverlayView::WheelContact (sub_821262D0): the wheel's ground point.
Vector* OverlayViewWheelContact(const OverlayView* view, uint32_t wheel) {
  return &VehicleWheelRoutePosition(ViewVehicle(view), wheel)->point;
}

// OverlayView::WheelSpin (sub_821262F8)
float OverlayViewWheelSpin(const OverlayView* view, uint32_t wheel) {
  return ViewWheel(view, wheel).spin;
}

// OverlayView::WheelGroundDistance (sub_82126310)
float OverlayViewWheelGroundDistance(const OverlayView* view, uint32_t wheel) {
  return ViewWheel(view, wheel).ground_distance;
}

// OverlayView::WheelRadius (sub_82126328): wheels 0 and 1 the front's, 2
// and 3 the rear's, else 0.
float OverlayViewWheelRadius(const OverlayView* view, uint32_t wheel) {
  if (wheel < 2) {
    return ViewVehicle(view)->car_data.axles[0].radius;
  }
  if (wheel < 4) {
    return ViewVehicle(view)->car_data.axles[1].radius;
  }
  return Constant(kZero);
}

// OverlayView::TrackWidth (sub_82126360): the wheel's axle track x 0.1.
float OverlayViewTrackWidth(const OverlayView* view, uint32_t wheel) {
  float track;
  if (wheel < 2) {
    track = ViewVehicle(view)->car_data.front_track;
  } else if (wheel < 4) {
    track = ViewVehicle(view)->car_data.rear_track;
  } else {
    track = Constant(kZero);
  }
  return track * Constant(kTrackScale);
}

// OverlayView::WheelOnGround (sub_821263A0)
uint8_t OverlayViewWheelOnGround(const OverlayView* view, uint32_t wheel) {
  return ViewWheel(view, wheel).on_ground;
}

namespace {
int16_t WheelSurface(const OverlayView* view, uint32_t wheel) {
  return int16_t(uint16_t(VehicleWheelRoutePosition(ViewVehicle(view), wheel)->surface_kind));
}
}  // namespace

// OverlayView::WheelLeavesMarks (sub_821263B8): not on surfaces 1, 2 and 8.
bool OverlayViewWheelLeavesMarks(const OverlayView* view, uint32_t wheel) {
  const uint32_t kind = uint32_t(int32_t(WheelSurface(view, wheel)));
  if (kind == 0) {
    return true;
  }
  return !(kind <= 2 || kind == 8);
}

// OverlayView::WheelOnSurface8 (sub_82126408)
bool OverlayViewWheelOnSurface8(const OverlayView* view, uint32_t wheel) {
  return WheelSurface(view, wheel) == 8;
}

// OverlayView::WheelOnSurface1Or2 (sub_82126440)
bool OverlayViewWheelOnSurface1Or2(const OverlayView* view, uint32_t wheel) {
  const int16_t kind = WheelSurface(view, wheel);
  return kind == 1 || kind == 2;
}

// OverlayView::Backfire (sub_82126488), BackfireStrength (sub_82126498),
// Gear (sub_821264A8), CollisionObject (sub_821264B8), OilTemperature
// (sub_821264C8), WaterTemperature (sub_821264D8).
uint8_t OverlayViewBackfire(const OverlayView* view) { return ViewVehicle(view)->dynamics.backfire; }
float OverlayViewBackfireStrength(const OverlayView* view) {
  return ViewVehicle(view)->dynamics.backfire_strength;
}
int32_t OverlayViewGear(const OverlayView* view) { return ViewVehicle(view)->dynamics.gear; }
uint32_t OverlayViewCollisionObject(const OverlayView* view) {
  return ViewVehicle(view)->dynamics.collision_object.address;
}
float OverlayViewOilTemperature(const OverlayView* view) {
  return ViewVehicle(view)->track_state.oil_temperature;
}
float OverlayViewWaterTemperature(const OverlayView* view) {
  return ViewVehicle(view)->track_state.water_temperature;
}

// OverlayView::RacerId (sub_821264E8): the id of the racer record the
// vehicle's car is, or -1.
int32_t OverlayViewRacerId(const OverlayView* view) {
  Racers& racers = Race()->racers;
  const uint32_t car = ViewVehicle(view)->car.address;
  for (int32_t i = 0; i < Racers::kRecords; i++) {
    if (guest::AddressOf(&racers.records[i]) == car) {
      return racers.records[i].unknown_3912;
    }
  }
  return -1;
}

// OverlayView::RacerFlags (sub_82126B88): the car's unknown_3888.
uint32_t OverlayViewRacerFlags(const OverlayView* view) {
  return ViewVehicle(view)->car->unknown_3888;
}

// RacerInCurrentStage (sub_82126558): the racer with this id races in the
// current stage.
bool RacerInCurrentStage(uint32_t id) {
  if (id >= kRacerIdBound) {
    return false;
  }
  RaceData* race = Race();
  const int32_t index = race->racers.IndexOf(int32_t(id));
  return race->stages.HasRacer(index, -1);
}

// The save's item results by racer id (sub_821265B8, sub_82126610,
// sub_82126668): 0 above 399.
bool RacerWon(uint32_t id) { return id < kRacerIdBound && ItemResultOf(id).wins != 0; }
bool RacerResult0Set(uint32_t id) {
  return id < kRacerIdBound && ItemResultOf(id).unknown_0 != 0;
}
bool RacerResult4Set(uint32_t id) {
  return id < kRacerIdBound && ItemResultOf(id).unknown_4 != 0;
}

// sub_821266C0
bool RacerResult0Or4Set(uint32_t id) {
  return id < kRacerIdBound && (RacerResult0Set(id) || RacerResult4Set(id));
}

// sub_82126BA8: an id with no result yet.
bool RacerUnmet(uint32_t id) {
  return id < kRacerIdBound && !RacerWon(id) && !RacerResult0Or4Set(id);
}

// RaceOverlays::RaceMode (sub_82126728)
uint32_t OverlaysRaceMode() { return Race()->race_mode; }

// RaceOverlays::SetMarkerWords (sub_82127BF0)
void SetOverlayMarkerWords(uint32_t first, uint32_t second) {
  u32_be* words = At<u32_be>(kMarkerWords);
  words[0] = first;
  words[1] = second;
}

// ---- The sprites' and effects' small methods ---------------------------------

// LightSprite::Init (sub_8211EA68), Marker::Init (sub_8212BB28): the table,
// then Reset (slot 3, the set-up passed on).
void LightSpriteInit(Guest& g, LightSprite* sprite, const OverlaySetUp* setup) {
  sprite->table = setup->table;
  g.CallVirtual(sprite, OverlaySlots::kReset, setup);
}

void MarkerInit(Guest& g, Marker* marker, const OverlaySetUp* setup) {
  marker->table = setup->table;
  g.CallVirtual(marker, OverlaySlots::kReset, setup);
}

// ModelSprite::Init (sub_8211F338)
void ModelSpriteInit(Guest& g, ModelSprite* sprite, const OverlaySetUp* setup, int32_t count) {
  sprite->unknown_104 = float(count);
  sprite->table = setup->table;
  g.CallVirtual(sprite, OverlaySlots::kReset, setup);
}

// Trail::Init and Sparks::Init (sub_82128D28)
void TrailInit(Guest& g, Trail* trail, const OverlaySetUp* setup, int32_t capacity) {
  trail->capacity = capacity;
  trail->table = setup->table;
  g.CallVirtual(trail, OverlaySlots::kReset, setup);
}

// Smoke::Init and ParticlesB::Init (sub_82129C78)
void SmokeInit(Guest& g, Smoke* smoke, const OverlaySetUp* setup, int32_t capacity) {
  smoke->capacity = capacity;
  smoke->unknown_116 = setup->unknown_0;
  smoke->table = setup->smoke_table;
  g.CallVirtual(smoke, OverlaySlots::kReset, setup);
}

// The SetTextures methods store the addresses of the table's consecutive
// entries.
template <size_t N>
void SetTextureEntries(u32_be (&textures)[N], uint32_t table) {
  for (u32_be& texture : textures) {
    texture = table;
    table += 4;
  }
}

// LightSprite::SetPosition (sub_8211EDA0): only while it's shown.
void LightSpriteSetPosition(LightSprite* sprite, const Vector* position) {
  if (sprite->state.unknown_96 == 0) {
    return;
  }
  sprite->state.points[3] = *position;
}

// Marker::Update (sub_8212BB40): while shown, counts unknown_108 up (back to
// 0 when it overflows).
void MarkerUpdate(Marker* marker) {
  if (marker->state.unknown_96 == 0) {
    return;
  }
  const uint32_t count = marker->state.unknown_108 + 1u;
  marker->state.unknown_108 = int32_t(count) < 0 ? 0u : count;
}

// The sprites' destructors (sub_8211F280 and the like): the base vtable back,
// then freed when the flags' bit 0 is set (operator delete, sub_8258C868).
void DestroyOverlay(Guest& g, void* overlay, uint32_t vtable, uint32_t flags) {
  static_cast<Overlay*>(overlay)->vtable = vtable;
  g.Call(sub_82126068, overlay);  // Overlay::~Overlay
  if ((flags & 1) != 0) {
    g.Call(sub_8258C868, overlay);
  }
}

// ---- Each car's views ----------------------------------------------------------

// CarOverlays::ViewportEntry (sub_82125EB0)
const OverlayViewport* OverlayViewportEntry(int32_t index) {
  return guest::Element<OverlayViewport>(kOverlayViewports, uint32_t(index));
}

// CarOverlays::BindViewport (sub_82125EC8): the scene entry and camera pass
// of viewport `index`, and the words of entry `words`.
void BindOverlayViewport(OverlayViewportBinding* out, int32_t index, int32_t words) {
  const OverlayViewport* viewport = OverlayViewportEntry(index);
  const u32_be* word_pair = guest::Element<u32_be>(kOverlayViewportWords, uint32_t(words) * 2);
  const uint32_t scenes = *At<u32_be>(kOverlayScenes);
  const uint32_t scene = *guest::Element<u32_be>(scenes, viewport->scene);
  out->scene_entry = scene + uint32_t(viewport->scene_entry) * 80;
  out->camera_pass = guest::AddressOf(guest::Element<CameraPass>(kCameraPasses,
                                                                 uint32_t(viewport->camera_pass)));
  out->words[0] = word_pair[0];
  out->words[1] = word_pair[1];
}

// CarOverlays::View (sub_82125F58): 25 is none.
OverlayView* CarOverlaysView(CarOverlays* overlays, int32_t slot) {
  if (slot == CarOverlays::kViews) {
    return nullptr;
  }
  return guest::Element<ptr<OverlayView>>(guest::AddressOf(overlays->views), uint32_t(slot))->get();
}

// CarOverlays::FreeView (sub_82125F78): 25 frees them all (set or not).
void CarOverlaysFreeView(Guest& g, CarOverlays* overlays, int32_t slot) {
  if (slot == CarOverlays::kViews) {
    for (ptr<OverlayView>& view : overlays->views) {
      DeleteOverlayObject(g, view.address);
    }
    return;
  }
  DeleteOverlayObject(g, guest::Element<ptr<OverlayView>>(guest::AddressOf(overlays->views),
                                                         uint32_t(slot))->address);
}

// CarOverlays::NewView (sub_82126078): VirtualAlloc (sub_82292DD8).
OverlayView* CarOverlaysNewView(Guest& g, CarOverlays* overlays, int32_t slot) {
  const uint32_t address = g.Call(sub_82292DD8, 0u, uint32_t(sizeof(OverlayView)),
                                  kMemCommitTopDown, kPageReadWrite);
  guest::Element<ptr<OverlayView>>(guest::AddressOf(overlays->views), uint32_t(slot))->address =
      address;
  OverlayView* view = At<OverlayView>(address);
  if (view != nullptr) {
    ConstructOverlayView(view);
  }
  return view;
}

// ---- The race's list of 25 --------------------------------------------------------

// RaceOverlays::SlotOf (sub_8215BFA8): 0 to 24 as they are, others 0.
int32_t RaceOverlaysSlotOf(uint32_t slot) { return slot <= 24 ? int32_t(slot) : 0; }

// RaceOverlays::DeleteAll (sub_8215BEE0)
void RaceOverlaysDeleteAll(Guest& g, ptr<CarOverlays>* list) {
  for (int i = 0; i < RaceOverlaysMachine::kOverlays; i++) {
    if (list[i] != nullptr) {
      DeleteOverlayObject(g, list[i].address);
    }
  }
}

// RaceOverlays::ShareTextures (sub_8215BF60): entries 1 to 24 get the
// first's texture table (an empty first is read at guest 0, as the game).
void RaceOverlaysShareTextures(ptr<CarOverlays>* list) {
  for (int i = 1; i < RaceOverlaysMachine::kOverlays; i++) {
    if (list[i] != nullptr) {
      const auto* first = reinterpret_cast<const CarOverlays*>(guest::Host(list[0].address));
      list[i]->textures = first->textures;
    }
  }
}

// RaceOverlays::FreeViews (sub_8215C0B0)
void RaceOverlaysFreeViews(Guest& g, ptr<CarOverlays>* list) {
  for (int i = 0; i < RaceOverlaysMachine::kOverlays; i++) {
    if (list[i] == nullptr) {
      continue;
    }
    for (uint32_t n = 0; n < CarOverlays::kViews; n++) {
      const int32_t slot = RaceOverlaysSlotOf(n);
      if (CarOverlaysView(list[i], slot) != nullptr) {
        CarOverlaysFreeView(g, list[i], slot);
      }
    }
  }
}

// RaceOverlays::Destroy (sub_8215C120)
void RaceOverlaysDestroy(Guest& g, ptr<CarOverlays>* list) {
  RaceOverlaysFreeViews(g, list);
  RaceOverlaysDeleteAll(g, list);
}

// RaceOverlays::Run (sub_8215BE00): each car's overlays update, then each
// records its draws.
void RaceOverlaysRun(Guest& g, ptr<CarOverlays>* list) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so the overlays' frames sit where they did.
  for (int i = 0; i < RaceOverlaysMachine::kOverlays; i++) {
    if (list[i] != nullptr) {
      g.CallVirtual(list[i].get(), CarOverlaysSlots::kUpdate);
    }
  }
  for (int i = 0; i < RaceOverlaysMachine::kOverlays; i++) {
    if (list[i] != nullptr) {
      g.CallVirtual(list[i].get(), CarOverlaysSlots::kRecord);
    }
  }
}

// RaceOverlays::Record (sub_8215BE80): each car's overlays record their draws.
void RaceOverlaysRecord(Guest& g, ptr<CarOverlays>* list) {
  for (int i = 0; i < RaceOverlaysMachine::kOverlays; i++) {
    if (list[i] != nullptr) {
      g.CallVirtual(list[i].get(), CarOverlaysSlots::kRecord);
    }
  }
}

}  // namespace game

namespace {

using game::OverlaySetUp;

ptr<CarOverlays>* OverlayList(uint32_t address) { return At<ptr<CarOverlays>>(address); }

// The state handlers get the overlays' machine: its list.
uint32_t MachineList(uint32_t machine) {
  return guest::AddressOf(At<game::RaceOverlaysMachine>(machine)->overlays);
}

}  // namespace

// rand: returns 0 to 32767.
extern "C" REX_FUNC(sub_82290FA8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82290FA8)
  ctx.r3.s64 = game::Random();
}

// RandomRange: f1 low, f2 high.
extern "C" REX_FUNC(sub_8211F2D8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F2D8)
  ctx.f1.f64 = game::RandomRange(ctx.f1.f64, ctx.f2.f64);
}

// The overlay views' reads: r3 the view, r4 a wheel where there is one.
extern "C" REX_FUNC(sub_821262C8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821262C8)
  ctx.f1.f64 = game::OverlayViewSpeedKmh(g, At<OverlayView>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821262D0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821262D0)
  ctx.r3.u64 = guest::AddressOf(game::OverlayViewWheelContact(At<OverlayView>(ctx.r3.u32), ctx.r4.u32));
}

extern "C" REX_FUNC(sub_821262F8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821262F8)
  ctx.f1.f64 = game::OverlayViewWheelSpin(At<OverlayView>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" REX_FUNC(sub_82126310) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126310)
  ctx.f1.f64 = game::OverlayViewWheelGroundDistance(At<OverlayView>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" REX_FUNC(sub_82126328) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126328)
  ctx.f1.f64 = game::OverlayViewWheelRadius(At<OverlayView>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" REX_FUNC(sub_82126360) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126360)
  ctx.f1.f64 = game::OverlayViewTrackWidth(At<OverlayView>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" REX_FUNC(sub_821263A0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821263A0)
  ctx.r3.u64 = game::OverlayViewWheelOnGround(At<OverlayView>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" REX_FUNC(sub_821263B8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821263B8)
  ctx.r3.u64 = game::OverlayViewWheelLeavesMarks(At<OverlayView>(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82126408) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126408)
  ctx.r3.u64 = game::OverlayViewWheelOnSurface8(At<OverlayView>(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82126440) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126440)
  ctx.r3.u64 = game::OverlayViewWheelOnSurface1Or2(At<OverlayView>(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82126488) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126488)
  ctx.r3.u64 = game::OverlayViewBackfire(At<OverlayView>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82126498) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126498)
  ctx.f1.f64 = game::OverlayViewBackfireStrength(At<OverlayView>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821264A8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821264A8)
  ctx.r3.u64 = uint32_t(game::OverlayViewGear(At<OverlayView>(ctx.r3.u32)));
}

extern "C" REX_FUNC(sub_821264B8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821264B8)
  ctx.r3.u64 = game::OverlayViewCollisionObject(At<OverlayView>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821264C8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821264C8)
  ctx.f1.f64 = game::OverlayViewOilTemperature(At<OverlayView>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821264D8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821264D8)
  ctx.f1.f64 = game::OverlayViewWaterTemperature(At<OverlayView>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821264E8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821264E8)
  ctx.r3.s64 = game::OverlayViewRacerId(At<OverlayView>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82126B88) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126B88)
  ctx.r3.u64 = game::OverlayViewRacerFlags(At<OverlayView>(ctx.r3.u32));
}

// The racer id checks: r3 not read, r4 the id.
extern "C" REX_FUNC(sub_82126558) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126558)
  ctx.r3.u64 = game::RacerInCurrentStage(ctx.r4.u32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_821265B8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821265B8)
  ctx.r3.u64 = game::RacerWon(ctx.r4.u32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82126610) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126610)
  ctx.r3.u64 = game::RacerResult0Set(ctx.r4.u32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82126668) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126668)
  ctx.r3.u64 = game::RacerResult4Set(ctx.r4.u32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_821266C0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821266C0)
  ctx.r3.u64 = game::RacerResult0Or4Set(ctx.r4.u32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82126BA8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126BA8)
  ctx.r3.u64 = game::RacerUnmet(ctx.r4.u32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82126728) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126728)
  ctx.r3.u64 = game::OverlaysRaceMode();
}

// An overlay method that answers 1.
extern "C" REX_FUNC(sub_82126774) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126774)
  ctx.r3.u64 = 1;
}

extern "C" REX_FUNC(sub_82127BF0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82127BF0)
  game::SetOverlayMarkerWords(ctx.r3.u32, ctx.r4.u32);
}

// The Inits (slot 6): r3 the overlay, r4 the set-up, r5 a count.
extern "C" REX_FUNC(sub_8211EA68) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211EA68)
  game::LightSpriteInit(g, At<LightSprite>(ctx.r3.u32), At<OverlaySetUp>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_8212BB28) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212BB28)
  game::MarkerInit(g, At<Marker>(ctx.r3.u32), At<OverlaySetUp>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_8211F338) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F338)
  game::ModelSpriteInit(g, At<ModelSprite>(ctx.r3.u32), At<OverlaySetUp>(ctx.r4.u32),
                        ctx.r5.s32);
}

extern "C" REX_FUNC(sub_82128D28) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82128D28)
  game::TrailInit(g, At<Trail>(ctx.r3.u32), At<OverlaySetUp>(ctx.r4.u32), ctx.r5.s32);
}

extern "C" REX_FUNC(sub_82129C78) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82129C78)
  game::SmokeInit(g, At<Smoke>(ctx.r3.u32), At<OverlaySetUp>(ctx.r4.u32), ctx.r5.s32);
}

// The SetTextures: r3 the overlay, r4 the table.
extern "C" REX_FUNC(sub_8211EB88) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211EB88)
  game::SetTextureEntries(At<LightSprite>(ctx.r3.u32)->textures, ctx.r4.u32);
}

extern "C" REX_FUNC(sub_8211F5C8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F5C8)
  game::SetTextureEntries(At<ModelSprite>(ctx.r3.u32)->textures, ctx.r4.u32);
}

extern "C" REX_FUNC(sub_8212BB70) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212BB70)
  game::SetTextureEntries(At<Marker>(ctx.r3.u32)->textures, ctx.r4.u32);
}

// Smoke::SetTextures and the others' (r4 the table).
extern "C" REX_FUNC(sub_82129CA0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82129CA0)
  At<Smoke>(ctx.r3.u32)->textures = ctx.r4.u32;
}

// LightSprite::SetPosition: r3 the sprite, r4 the position.
extern "C" REX_FUNC(sub_8211EDA0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211EDA0)
  game::LightSpriteSetPosition(At<LightSprite>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// Marker::Update (slot 4): r3 the marker.
extern "C" REX_FUNC(sub_8212BB40) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212BB40)
  game::MarkerUpdate(At<Marker>(ctx.r3.u32));
}

// LightSprite::~LightSprite (slot 0): r3 the sprite, r4 the flags. Returns it.
extern "C" REX_FUNC(sub_8211F280) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F280)
  const uint32_t sprite = ctx.r3.u32;
  game::DestroyOverlay(g, At<void>(sprite), LightSprite::kVtable, ctx.r4.u32);
  ctx.r3.u64 = sprite;
}

// The car overlays' views: r3 the car's overlays, r4 the slot.
extern "C" REX_FUNC(sub_82125EB0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82125EB0)
  ctx.r3.u64 = guest::AddressOf(game::OverlayViewportEntry(ctx.r4.s32));
}

// CarOverlays::BindViewport: r4 the binding to fill, r5 the viewport, r6 the
// words' entry.
extern "C" REX_FUNC(sub_82125EC8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82125EC8)
  game::BindOverlayViewport(At<game::OverlayViewportBinding>(ctx.r4.u32), ctx.r5.s32,
                            ctx.r6.s32);
}

extern "C" REX_FUNC(sub_82125F58) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82125F58)
  ctx.r3.u64 = guest::AddressOf(game::CarOverlaysView(At<CarOverlays>(ctx.r3.u32), ctx.r4.s32));
}

extern "C" REX_FUNC(sub_82125F78) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82125F78)
  game::CarOverlaysFreeView(g, At<CarOverlays>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" REX_FUNC(sub_82126078) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126078)
  ctx.r3.u64 = guest::AddressOf(game::CarOverlaysNewView(g, At<CarOverlays>(ctx.r3.u32),
                                                         ctx.r4.s32));
}

// The race's list: r3 the list (sub_8215BFA8: r3 a slot number).
extern "C" REX_FUNC(sub_8215BFA8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215BFA8)
  ctx.r3.s64 = game::RaceOverlaysSlotOf(ctx.r3.u32);
}

// SlotOf's slot 1 (the generated code's own entry point there).
extern "C" REX_FUNC(sub_8215BFD8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215BFD8)
  ctx.r3.u64 = 1;
}

extern "C" REX_FUNC(sub_8215BEE0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215BEE0)
  game::RaceOverlaysDeleteAll(g, OverlayList(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8215BF60) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215BF60)
  game::RaceOverlaysShareTextures(OverlayList(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8215C0B0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215C0B0)
  game::RaceOverlaysFreeViews(g, OverlayList(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8215C120) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215C120)
  game::RaceOverlaysDestroy(g, OverlayList(ctx.r3.u32));
}

// The overlays' state handlers: r3 the machine. Run and Record are wrapped
// (subtick).
extern "C" REX_FUNC(sub_8215C0A0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215C0A0)
  g.Call(sub_8215BE00, MachineList(ctx.r3.u32));  // RaceOverlays::Run
}

extern "C" REX_FUNC(sub_8215C0A8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215C0A8)
  g.Call(sub_8215BE80, MachineList(ctx.r3.u32));  // RaceOverlays::Record
}

// RaceOverlays::Run: r3 the list. Called from subtick's wrapper
// (src/subtick/per_frame_logic.cpp) with --subtick off.
void hooks::NativeRaceOverlays_Run(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_8215BE00(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::RaceOverlaysRun(g, OverlayList(ctx.r3.u32));
}

// RaceOverlays::Record: r3 the list. Called from subtick's wrapper
// (src/subtick/per_frame_logic.cpp).
void hooks::NativeRaceOverlays_Record(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_8215BE80(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::RaceOverlaysRecord(g, OverlayList(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8215C5D0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215C5D0)
  game::RaceOverlaysCreate(g, OverlayList(MachineList(ctx.r3.u32)));
}

extern "C" REX_FUNC(sub_8215C5D8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215C5D8)
  game::RaceOverlaysDestroy(g, OverlayList(MachineList(ctx.r3.u32)));
}

extern "C" REX_FUNC(sub_8215C610) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215C610)
  game::RaceOverlaysBind(g, OverlayList(MachineList(ctx.r3.u32)));
}

// The other sprites' and effects' destructors (slot 0): r3 the overlay, r4
// the flags. Return it.
extern "C" REX_FUNC(sub_82122AC0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82122AC0)
  const uint32_t overlay = ctx.r3.u32;
  game::DestroyOverlay(g, At<void>(overlay), ModelSprite::kVtable, ctx.r4.u32);
  ctx.r3.u64 = overlay;
}

extern "C" REX_FUNC(sub_8212C5E0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212C5E0)
  const uint32_t overlay = ctx.r3.u32;
  game::DestroyOverlay(g, At<void>(overlay), Marker::kVtable, ctx.r4.u32);
  ctx.r3.u64 = overlay;
}

extern "C" REX_FUNC(sub_8212D790) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212D790)
  const uint32_t overlay = ctx.r3.u32;
  game::DestroyOverlay(g, At<void>(overlay), Sparks::kVtable, ctx.r4.u32);
  ctx.r3.u64 = overlay;
}

extern "C" REX_FUNC(sub_82129C20) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82129C20)
  const uint32_t overlay = ctx.r3.u32;
  game::DestroyOverlay(g, At<void>(overlay), Trail::kVtable, ctx.r4.u32);
  ctx.r3.u64 = overlay;
}

// ParticlesB's deleting destructor: r3 the particles, r4 the flags.
extern "C" REX_FUNC(sub_8212BAD8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212BAD8)
  const uint32_t flags = ctx.r4.u32;
  ParticlesB* particles = At<ParticlesB>(ctx.r3.u32);
  game::DestroyParticlesB(g, particles);
  if ((flags & 1) != 0) {
    g.Call(sub_8258C868, particles);  // operator delete
  }
  ctx.r3.u64 = guest::AddressOf(particles);
}

// ---- The model points the overlays sit on -------------------------------------
// Points 0 to 3 are the wheels (the car model's tire positions); 4 to 7 the
// mufflers', 8 to 13 the headlights' and 14 to 21 the tail lights' records.

namespace game {
namespace {

bool SceneModelReady(const SceneModel* model) {
  return model->car_model != nullptr && int32_t(model->car_model_ready) != 0 &&
         model->parts != nullptr && int32_t(model->parts_ready) != 0;
}

// The record of a parts point (4 to 21).
const PointRecord& PartsPointRecord(const SceneParts* parts, int32_t point) {
  if (point <= 7) {
    return parts->points.mufflers.records[point - 4];
  }
  if (point <= 13) {
    return parts->points.headlights.records[point - 7];
  }
  return parts->points.tail_lights[point - 14];
}

}  // namespace

// SceneParts::HasPoint (sub_820DF068): points outside 4 to 21 answer the
// parts' address (nonzero), as the game.
uint32_t ScenePartsHasPoint(const SceneParts* parts, int32_t point) {
  if (point < 4 || point > 21) {
    return guest::AddressOf(parts);
  }
  return PartsPointRecord(parts, point).unknown_4 != 0 ? 1 : 0;
}

// SceneModel::HasPoint (sub_820D9A78)
uint32_t SceneModelHasPoint(const SceneModel* model, int32_t point) {
  if (!SceneModelReady(model)) {
    return 0;
  }
  if (point < 4) {
    return 1;
  }
  return ScenePartsHasPoint(model->parts, point);
}

// SceneParts::PointPosition (sub_820E04B8): nothing outside 4 to 21.
void ScenePartsPointPosition(Vector* out, const SceneParts* parts, int32_t point) {
  if (point < 4 || point > 21) {
    return;
  }
  *out = PartsPointRecord(parts, point).points[8];
}

// SceneModel::PointPosition (sub_820DA650): 0 while the model isn't ready.
void SceneModelPointPosition(Vector* out, const SceneModel* model, int32_t point) {
  if (!SceneModelReady(model)) {
    const float zero = *At<f32_be>(kZero);
    out->w = zero;
    out->z = zero;
    out->y = zero;
    out->x = zero;
    return;
  }
  if (point < 4) {
    CarModel* car = model->car_model->model;
    *out = *guest::Element<Vector>(guest::AddressOf(car->tire_positions), uint32_t(point));
    return;
  }
  ScenePartsPointPosition(out, model->parts, point);
}

SceneModel* OverlayViewModel(const OverlayView* view) { return At<SceneModel>(view->desc.model); }

// OverlayView::PointPosition (sub_82126B50)
void OverlayViewPointPosition(Vector* out, const OverlayView* view, int32_t point) {
  SceneModelPointPosition(out, OverlayViewModel(view), point);
}

// OverlayView::ModelMatrix (sub_82126AF8): the model's transform, through
// memcpy (sub_8258CB90). The game first sets the w column to 1.0, which the
// copy overwrites.
void OverlayViewModelMatrix(Guest& g, Matrix* out, const OverlayView* view) {
  g.Call(sub_8258CB90, out, &OverlayViewModel(view)->transform, uint32_t(sizeof(Matrix)));
}

}  // namespace game

extern "C" REX_FUNC(sub_820DF068) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_820DF068)
  ctx.r3.u64 = game::ScenePartsHasPoint(At<game::SceneParts>(ctx.r3.u32), ctx.r4.s32);
}

// SceneModel::HasPoint: r3 the scene model, r4 the point.
extern "C" REX_FUNC(sub_820D9A78) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_820D9A78)
  ctx.r3.u64 = game::SceneModelHasPoint(At<game::SceneModel>(ctx.r3.u32), ctx.r4.s32);
}

// The PointPositions: r3 the vector to fill (returned), r4 the parts, model or
// view, r5 the point.
extern "C" REX_FUNC(sub_820E04B8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_820E04B8)
  game::ScenePartsPointPosition(At<Vector>(ctx.r3.u32), At<game::SceneParts>(ctx.r4.u32),
                                 ctx.r5.s32);
}

extern "C" REX_FUNC(sub_820DA650) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_820DA650)
  game::SceneModelPointPosition(At<Vector>(ctx.r3.u32), At<game::SceneModel>(ctx.r4.u32),
                                ctx.r5.s32);
}

extern "C" REX_FUNC(sub_82126B50) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126B50)
  const uint32_t out = ctx.r3.u32;
  game::OverlayViewPointPosition(At<Vector>(out), At<OverlayView>(ctx.r4.u32), ctx.r5.s32);
  ctx.r3.u64 = out;
}

// OverlayView::ModelMatrix: r3 the matrix to fill (returned), r4 the view.
extern "C" REX_FUNC(sub_82126AF8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126AF8)
  const uint32_t out = ctx.r3.u32;
  game::OverlayViewModelMatrix(g, At<game::Matrix>(out), At<OverlayView>(ctx.r4.u32));
  ctx.r3.u64 = out;
}

// ---- The children's resets and setters ---------------------------------------

namespace game {
namespace {

// The element `index` of an array that runs past its declared size (the
// counts come from guest memory).
template <typename T>
T& Nth(T* first, uint32_t index) {
  return *guest::Element<T>(guest::AddressOf(first), index);
}

// Stores at the 16-byte-aligned address at or below `at`.
void StoreAligned(void* at, float x, float y, float z, float w) {
  Vector* v = At<Vector>(guest::AddressOf(at) & ~15u);
  v->x = x;
  v->y = y;
  v->z = z;
  v->w = w;
}

// The identity rows, each stored at its 16-byte boundary.
void StoreIdentity(Matrix& m) {
  StoreAligned(&m.right, 1.0f, 0.0f, 0.0f, 0.0f);
  StoreAligned(&m.up, 0.0f, 1.0f, 0.0f, 0.0f);
  StoreAligned(&m.forward, 0.0f, 0.0f, 1.0f, 0.0f);
  StoreAligned(&m.position, 0.0f, 0.0f, 0.0f, 1.0f);
}

void ResetParticle(Particle& particle) {
  SetOrigin(particle.position);
  SetOrigin(particle.velocity);
  particle.unknown_32 = 0;
  particle.unknown_36 = 0;
  particle.visible = 0;
}

}  // namespace

// ModelSprite::PlaceHidden (sub_82121720)
void ModelSpritePlaceHidden(ModelSprite* sprite, const Vector* position) {
  sprite->state.points[3] = *position;
  sprite->state.unknown_112 = 0;
}

// Sprite::ResetStyle2 (sub_82123AE0): the identity matrix (its w column first
// set to 1.0 and then stored over), style 2 and both corners' w 1.0.
void SingleSpriteResetStyle2(SingleSprite* sprite) {
  sprite->matrix.right.w = 1.0f;
  sprite->matrix.up.w = 1.0f;
  sprite->matrix.forward.w = 1.0f;
  sprite->matrix.position.w = 1.0f;
  sprite->hidden = 0;
  sprite->render_mode = 0;
  sprite->style = 2;
  StoreIdentity(sprite->matrix);
  SetW(sprite->corners[0]);
  SetW(sprite->corners[1]);
}

// SmokeEmitter::Reset (sub_82129CA8)
void SmokeEmitterReset(SmokeEmitter* emitter) {
  SetOrigin(emitter->points_0[3]);
  SetOrigin(emitter->points_0[4]);
  SetOrigin(emitter->points_0[2]);
  SetOrigin(emitter->frame_point);
  StoreIdentity(emitter->frame);
  SetOrigin(emitter->points_0[0]);
  SetOrigin(emitter->points_0[1]);
  emitter->flags[0] = 0;
  emitter->flags[1] = 0;
  emitter->flags[2] = 0;
  emitter->flags[3] = 1;
  emitter->unknown_96 = 0;
  emitter->size = 0.0f;
  emitter->alpha = 0.0f;
  emitter->life = 0;
  emitter->amount = std::numeric_limits<float>::max();
  emitter->growth = 0.0f;
  emitter->max_alpha = 0.0f;
  emitter->start_size = 0.0f;
  emitter->particle_count = 10;
  emitter->unknown_224 = std::numeric_limits<float>::max();
  emitter->unknown_228 = 0.0f;
  for (Particle& particle : emitter->particles) {
    ResetParticle(particle);
  }
}

// Smoke::Reset (sub_8212A470)
void SmokeReset(Smoke* smoke) {
  smoke->head = 0;
  smoke->tail = 0;
  smoke->count = 0;
  SetOrigin(smoke->velocity);
  SetOrigin(smoke->unknown_32576);
  SetOrigin(smoke->unknown_32560);
  for (uint32_t i = 0; i < uint32_t(int32_t(smoke->capacity)); i++) {
    SmokeEmitterReset(&Nth(smoke->emitters, i));
  }
}

// Smoke::SetRegion (sub_8212A428)
void SmokeSetRegion(Smoke* smoke, const Vector* a, const Vector* b, uint32_t kind) {
  smoke->region_a = *a;
  smoke->region_b = *b;
  smoke->region_kind = kind;
}

// Smoke::SetFrame (sub_8212AC40): each emitter's frame, through memcpy
// (sub_8258CB90).
void SmokeSetFrame(Guest& g, Smoke* smoke, const SmokeFrame* frame) {
  for (uint32_t i = 0; i < uint32_t(int32_t(smoke->capacity)); i++) {
    SmokeEmitter& emitter = Nth(smoke->emitters, i);
    emitter.frame_point = frame->point;
    g.Call(sub_8258CB90, &emitter.frame, frame, uint32_t(sizeof(Matrix)));
    emitter.unknown_224 = frame->unknown_80;
  }
}

// ParticlesB::ResetEntry (sub_8212AE50): the particle's first two words
// only.
void ParticleSlotReset(ParticleSlot* slot) {
  ResetState(slot->state);
  slot->state.unknown_116 = 1;
  SetOrigin(slot->particle.position);
  SetOrigin(slot->particle.velocity);
  slot->particle.unknown_32 = 0;
  slot->particle.unknown_36 = 0;
}

// ParticlesB::Reset (sub_8212B500)
void ParticlesBReset(ParticlesB* particles) {
  particles->head = 0;
  particles->tail = 0;
  particles->count = 0;
  SetOrigin(particles->position);
  SetOrigin(particles->direction);
  for (uint32_t i = 0; i < uint32_t(int32_t(particles->capacity)); i++) {
    ParticleSlotReset(&Nth(particles->slots, i));
  }
}

// Sparks::Reset (sub_8212C638)
void SparksReset(Sparks* sparks) {
  sparks->head = 0;
  sparks->tail = 0;
  sparks->count = 0;
  SetOrigin(sparks->position);
  sparks->touching = 0;
  for (Vector& point : sparks->jitter) {
    SetOrigin(point);
  }
  for (uint32_t i = 0; i < uint32_t(int32_t(sparks->capacity)); i++) {
    SparkSlot& slot = Nth(sparks->sparks, i);
    for (Vector* point : SparkPoints(slot.spark)) {
      SetOrigin(*point);
    }
    SetOrigin(slot.spark.trail);
    slot.spark.flags[0] = 0;
    slot.spark.flags[1] = 0;
    slot.spark.flags[2] = 0;
    slot.spark.flags[3] = 1;
    slot.spark.active = 0;
    slot.spark.size = 0.0f;
    slot.spark.alpha = 0.0f;
    slot.spark.life = 0;
    slot.kind = 0;
    slot.unknown_132 = 0;
    slot.streak_length = 0.0f;
  }
}

// Trail::Reset (sub_82128EF8)
void TrailReset(Trail* trail) {
  trail->head = 0;
  trail->tail = 0;
  trail->count = 0;
  SetOrigin(trail->last_position);
  for (uint32_t i = 0; i < uint32_t(int32_t(trail->capacity)); i++) {
    TrailPoint& point = Nth(trail->points, i);
    SetOrigin(point.position);
    SetOrigin(point.previous);
    SetOrigin(point.step);
    SetOrigin(point.left);
    SetOrigin(point.right);
    point.flags[0] = 0;
    point.flags[1] = 0;
    point.flags[2] = 0;
    point.flags[3] = 1;
    point.aged = 0;
    point.width = 0.0f;
    point.alpha = 0.0f;
    point.life = 0;
    point.joint = 0;
    point.broken = 0;
    point.texture_coord = 0;
    point.max_alpha = 0.0f;
  }
}

}  // namespace game

// ModelSprite::PlaceHidden: r3 the sprite, r4 the position.
extern "C" REX_FUNC(sub_82121720) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82121720)
  game::ModelSpritePlaceHidden(At<ModelSprite>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// Sprite::ResetStyle2: r3 the sprite.
extern "C" REX_FUNC(sub_82123AE0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82123AE0)
  game::SingleSpriteResetStyle2(At<game::SingleSprite>(ctx.r3.u32));
}

// SmokeEmitter::Reset and ParticlesB::ResetEntry: r3 not read, r4 the entry.
extern "C" REX_FUNC(sub_82129CA8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82129CA8)
  game::SmokeEmitterReset(At<SmokeEmitter>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_8212AE50) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212AE50)
  game::ParticleSlotReset(At<game::ParticleSlot>(ctx.r4.u32));
}

// The Resets (slot 3): r3 the overlay.
extern "C" REX_FUNC(sub_8212A470) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212A470)
  game::SmokeReset(At<Smoke>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8212B500) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212B500)
  game::ParticlesBReset(At<ParticlesB>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_8212C638) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212C638)
  game::SparksReset(At<Sparks>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82128EF8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82128EF8)
  game::TrailReset(At<Trail>(ctx.r3.u32));
}

// Smoke::SetRegion: r3 the smoke, r4 and r5 two points, r6 a kind.
extern "C" REX_FUNC(sub_8212A428) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212A428)
  game::SmokeSetRegion(At<Smoke>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
                       ctx.r6.u32);
}

// Smoke::SetFrame: r3 the smoke, r4 the frame.
extern "C" REX_FUNC(sub_8212AC40) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212AC40)
  game::SmokeSetFrame(g, At<Smoke>(ctx.r3.u32), At<game::SmokeFrame>(ctx.r4.u32));
}

// ---- The children's constructors ---------------------------------------------

namespace game {

// Trail::Trail (sub_82129BA0)
void ConstructTrail(Guest& g, Trail* trail) {
  ConstructOverlay(g, trail);
  trail->overlay.vtable = Trail::kVtable;
  for (TrailPoint& point : trail->points) {
    SetW(point.position);
    SetW(point.previous);
    SetW(point.step);
    SetW(point.left);
    SetW(point.right);
  }
  SetW(trail->last_position);
}

// Smoke::Smoke (sub_8212AD78)
void ConstructSmoke(Guest& g, Smoke* smoke) {
  ConstructOverlay(g, smoke);
  smoke->unknown_116 = 0;
  smoke->overlay.vtable = Smoke::kVtable;
  for (SmokeEmitter& emitter : smoke->emitters) {
    ConstructSmokeEmitter(&emitter);
  }
  SetW(smoke->velocity);
  SetW(smoke->unknown_32560);
  SetW(smoke->unknown_32576);
  SetW(smoke->region_b);
  SetW(smoke->region_a);
}

// ParticlesB::ParticlesB (sub_8212BA50): each slot's particle through the
// array constructor (Particle::Particle, sub_8212AE38).
void ConstructParticlesB(Guest& g, ParticlesB* particles) {
  ConstructOverlay(g, particles);
  particles->overlay.vtable = ParticlesB::kVtable;
  for (ParticleSlot& slot : particles->slots) {
    for (Vector& point : slot.state.points) {
      SetW(point);
    }
    ArrayConstruct(g, &slot.particle, uint32_t(sizeof(Particle)), 1, kParticleConstructor);
  }
  SetW(particles->position);
  SetW(particles->direction);
}

}  // namespace game

// The constructors: r3 the object. Return it.
extern "C" REX_FUNC(sub_82129BA0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82129BA0)
  const uint32_t trail = ctx.r3.u32;
  game::ConstructTrail(g, At<Trail>(trail));
  ctx.r3.u64 = trail;
}

extern "C" REX_FUNC(sub_8212AD78) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212AD78)
  const uint32_t smoke = ctx.r3.u32;
  game::ConstructSmoke(g, At<Smoke>(smoke));
  ctx.r3.u64 = smoke;
}

extern "C" REX_FUNC(sub_8212BA50) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212BA50)
  const uint32_t particles = ctx.r3.u32;
  game::ConstructParticlesB(g, At<ParticlesB>(particles));
  ctx.r3.u64 = particles;
}

// ---- Smoke regions and the marker ----------------------------------------------

namespace game {
namespace {

void ScalarFloats(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

using base::QuietNaN;
using base::TruncateToInt32;

// The ring buffer's next index (a capacity of 0 leaves it).
int32_t NextIndex(int32_t index, int32_t capacity) {
  const int32_t next = int32_t(uint32_t(index) + 1u);
  const int32_t whole = base::Divide(next, capacity);
  return int32_t(uint32_t(next) - uint32_t(whole) * uint32_t(capacity));
}

// Trail::Update: the oldest point dropped once its life is out (the next one
// becomes the oldest); every point's life counted down and its alpha faded
// over the table's last ticks, up to its own maximum.
void TrailUpdate(Trail* trail) {
  const TrailParameters* table = At<TrailParameters>(trail->table);
  if (trail->count == 0) {
    return;
  }
  int32_t index = trail->head;
  TrailPoint* point = &Nth(trail->points, uint32_t(index));
  if (point->life <= 0) {
    point->joint = 0;
    point->aged = 0;
    const int32_t head = NextIndex(trail->head, trail->capacity);
    trail->count = int32_t(uint32_t(int32_t(trail->count)) - 1u);
    trail->head = head;
    index = head;
    if (trail->count == 0) {
      return;
    }
    point = &Nth(trail->points, uint32_t(index));
    point->joint = 1;
  }
  for (int32_t left = trail->count; left > 0; left--) {
    point->life = int32_t(uint32_t(int32_t(point->life)) - 1u);
    if (point->life < 0) {
      point->life = 0;
    }
    const int32_t life = point->life;
    if (uint32_t(table->life) - uint32_t(life) > 1u) {
      point->aged = 1;
    }
    const float max_alpha = point->max_alpha;
    const uint32_t fade_ticks = table->fade_ticks;
    if (fade_ticks > uint32_t(life)) {
      point->alpha = 1.0f / float(double(fade_ticks)) * float(double(life)) * max_alpha;
    } else {
      point->alpha = QuietNaN(max_alpha);
    }
    if (point->alpha < 0.0f) {
      point->alpha = 0.0f;
    }
    if (max_alpha < point->alpha) {
      point->alpha = QuietNaN(max_alpha);
    }
    point->flags[3] = uint32_t(TruncateToInt32(point->alpha));
    index = NextIndex(index, trail->capacity);
    point = &Nth(trail->points, uint32_t(index));
  }
}

Vector Difference(const Vector& a, const Vector& b) {
  Vector out;
  out.x = float(a.x) - float(b.x);
  out.y = float(a.y) - float(b.y);
  out.z = float(a.z) - float(b.z);
  out.w = 1.0f;
  return out;
}

constexpr uint32_t kMarkerFade = 0x82002F90;  // 0.02 a unit of distance
constexpr uint32_t kMarkerAlphaMax = 0x82002C1C;  // 75
constexpr uint32_t kMarkerAlphaMin = 0x82002520;  // 20; below it the marker is clear

}  // namespace

// Smoke::InRegion (sub_8212A2F8): the point is past region_b going from
// region_a and short of region_a going from region_b (the dot products are
// the vector unit's; a NaN first product counts as not past).
bool SmokeInRegion(Guest& g, const Smoke* smoke, const Vector* point) {
  ScalarFloats(g);
  const Vector along = Difference(smoke->region_b, smoke->region_a);
  const Vector from_b = Difference(*point, smoke->region_b);
  const Vector back = Difference(smoke->region_a, smoke->region_b);
  const Vector from_a = Difference(*point, smoke->region_a);
  const float past_b = vec::Dot(from_b, along);
  const float past_a = vec::Dot(from_a, back);
  if (!(past_b < 0.0f)) {
    return false;
  }
  return past_a < 0.0f;
}

// Marker::Set (sub_8212BC40): places the marker, its alpha by distance
// (75 x (1 - 0.02 distance) + 20, 0 below 20, at most 75) and its kind; a
// hidden marker is shown with the table's values. Returns 1.
uint32_t MarkerSet(Guest& g, Marker* marker, const Vector* position, double distance,
                   uint32_t unknown_256, uint32_t kind) {
  ScalarFloats(g);
  const MarkerParameters* parameters = At<MarkerParameters>(marker->table);
  SpriteState& state = marker->state;
  state.points[3] = *position;
  marker->unknown_256 = unknown_256;
  marker->at_zero_distance = distance == double(Constant(kZero)) ? 1 : 0;
  if (marker->at_zero_distance == 1) {
    state.unknown_100 = parameters->alpha;
  } else {
    const double alpha_max = Constant(kMarkerAlphaMax);
    const double alpha_min = Constant(kMarkerAlphaMin);
    float alpha = float(-std::fma(distance, double(Constant(kMarkerFade)), -1.0));
    alpha = float(std::fma(double(alpha), alpha_max, alpha_min));
    state.unknown_100 = alpha;
    if (double(alpha) < alpha_min) {
      state.unknown_100 = Constant(kZero);
    }
    if (double(float(state.unknown_100)) > alpha_max) {
      state.unknown_100 = float(alpha_max);
    }
  }
  if (kind == 1 || kind == 2 || kind == 3) {
    state.unknown_112 = kind;
  } else {
    state.unknown_112 = 0;
  }
  if (state.unknown_96 != 0) {
    return 1;
  }
  state.unknown_96 = 1;
  state.unknown_104 = parameters->unknown_8;
  const int32_t flag3 = TruncateToInt32(double(float(parameters->unknown_8)));
  state.unknown_108 = parameters->unknown_0;
  state.flags[0] = 255;
  state.flags[1] = 255;
  state.flags[2] = 255;
  state.flags[3] = uint32_t(flag3);
  return 1;
}

}  // namespace game

// Smoke::InRegion: r3 the smoke, r4 the point.
extern "C" REX_FUNC(sub_8212A2F8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212A2F8)
  ctx.r3.u64 = game::SmokeInRegion(g, At<Smoke>(ctx.r3.u32), At<Vector>(ctx.r4.u32)) ? 1 : 0;
}

// Marker::Set: r3 the marker, r4 the position, f1 the distance, r6 a word, r7
// the kind.
extern "C" REX_FUNC(sub_8212BC40) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212BC40)
  ctx.r3.u64 = game::MarkerSet(g, At<Marker>(ctx.r3.u32), At<Vector>(ctx.r4.u32), ctx.f1.f64,
                               ctx.r6.u32, ctx.r7.u32);
}

// ---- Each car's overlays: making, textures, children --------------------------

namespace game {
namespace {

// The children's parameter tables.
constexpr uint32_t kTrailTable = 0x82606DE4;
constexpr uint32_t kSmokeTable = 0x82606DF8;
constexpr uint32_t kLightTable = 0x82606E08;
constexpr uint32_t kSparksTable = 0x82606E18;
constexpr uint32_t kParticlesBTable = 0x82606E28;
constexpr uint32_t kMarkerTable = 0x82606E48;
constexpr uint32_t kModelSpriteTable = 0x82606E58;
constexpr uint32_t kCarOverlaysTable = 0x82606EC0;  // CarOverlays::Init's +144.

constexpr uint32_t kOverlayTexturesArchive = 71;
constexpr uint32_t kMaxCarOverlays = 7;

// VirtualAlloc (sub_82292DD8)
uint32_t AllocPages(Guest& g, uint32_t size, uint32_t type) {
  return g.Call(sub_82292DD8, 0u, size, type, kPageReadWrite);
}

// The texture table's entry `index` (4 bytes each).
uint32_t TextureEntry(const CarOverlays* overlays, uint32_t index) {
  return overlays->textures + index * 4;
}

// Allocates a child into `slot`, constructs it and runs its Init (slot 6).
template <typename T, typename Construct>
T* NewChild(Guest& g, ptr<T>& slot, Construct construct, uint32_t setup, int32_t count) {
  slot.address = AllocPages(g, uint32_t(sizeof(T)), kMemCommitTopDown);
  if (slot != nullptr) {
    construct(slot.get());
  }
  g.CallVirtual(slot.get(), OverlaySlots::kInit, setup, count);
  return slot.get();
}

}  // namespace

// CarOverlays::CarOverlays (sub_821234D8): keeps the render scene's queue and
// command list for the markers.
void ConstructCarOverlays(Guest& g, CarOverlays* overlays) {
  ConstructOverlay(g, overlays);
  overlays->parameters = 0;
  overlays->vtable = CarOverlays::kVtable;
  SetW(overlays->unknown_688);
  SetW(overlays->unknown_704);
  SetW(overlays->unknown_720);
  overlays->recorded_view_mode = 6;
  ClearViews(overlays);
  SetOrigin(overlays->unknown_720);
  overlays->xpr = 0;
  overlays->textures = 0;
  overlays->textures_loaded = 0;
  overlays->gear = 0;
  void* scene = At<void>(g.CallVirtual(At<void>(*At<u32_be>(kRenderManager)),
                                       RenderManagerSlots::kScene));
  const uint32_t command_list = g.CallVirtual(scene, RenderSceneSlots::kCommandList);
  scene = At<void>(g.CallVirtual(At<void>(*At<u32_be>(kRenderManager)),
                                 RenderManagerSlots::kScene));
  const uint32_t queue = g.CallVirtual(scene, RenderSceneSlots::kRenderQueue);
  SetOverlayMarkerWords(queue, command_list);
}

// CarOverlays::ReleaseTextures (sub_82125380)
void CarOverlaysReleaseTextures(Guest& g, CarOverlays* overlays) {
  if (overlays->xpr != 0) {
    if (overlays->textures != 0) {
      FreePages(g, overlays->textures);
    }
    ReleaseXpr(g, &overlays->xpr);
  }
  overlays->textures = 0;
  overlays->xpr = 0;
  overlays->textures_loaded = 0;
}

// CarOverlays::DeleteChildren (sub_821253F8), then the textures.
void CarOverlaysDeleteChildren(Guest& g, CarOverlays* overlays) {
  for (int i = 0; i < 4; i++) {
    DeleteOverlayObject(g, overlays->trails[i].address);
    DeleteOverlayObject(g, overlays->smokes[i].address);
  }
  for (int i = 0; i < 4; i++) {
    DeleteOverlayObject(g, overlays->lights[i].address);
    DeleteOverlayObject(g, overlays->particles[i].address);
  }
  for (ptr<Sparks>& sparks : overlays->sparks) {
    DeleteOverlayObject(g, sparks.address);
  }
  for (ptr<ModelSprite>& sprite : overlays->model_sprites) {
    DeleteOverlayObject(g, sprite.address);
  }
  DeleteOverlayObject(g, overlays->marker.address);
  CarOverlaysReleaseTextures(g, overlays);
}

// CarOverlays::~CarOverlays (sub_82125C00): freed when the flags' bit 0 is set.
void DestroyCarOverlays(Guest& g, CarOverlays* overlays, uint32_t flags) {
  overlays->vtable = CarOverlays::kVtable;
  CarOverlaysDeleteChildren(g, overlays);
  ConstructOverlay(g, overlays);
  if ((flags & 1) != 0) {
    g.Call(sub_8258C868, overlays);  // operator delete
  }
}

// CarOverlays::LoadTextures (sub_82125310): the archive file into fresh
// pages, OnTexturesLoaded called when it is in (Archive::GetSize, sub_820A0860;
// Archive::Load, sub_8209DF80). Returns what the load returns.
uint32_t CarOverlaysLoadTextures(Guest& g, CarOverlays* overlays, uint32_t file) {
  const uint32_t size = g.Call(sub_820A0860, file);
  const uint32_t buffer = AllocPages(g, size, kMemCommit);
  return g.Call(sub_8209DF80, file, buffer, kOnTexturesLoaded, overlays, 0u, 0u);
}

// CarOverlays::OnTexturesLoaded (sub_82125188): the XPR made from the file
// (operator new, sub_8258C000; XPR::Create, sub_8257C880), its 41 textures'
// addresses into a table (XPR::Texture, sub_8257CA30), the file freed.
void CarOverlaysOnTexturesLoaded(Guest& g, uint32_t file, CarOverlays* overlays) {
  const uint32_t xpr = g.Call(sub_8258C000, 24u);
  if (xpr != 0) {
    XprConstruct(At<XPR>(xpr));
  }
  overlays->xpr = xpr;
  g.Call(sub_8257C880, xpr, file);
  overlays->textures = AllocPages(g, CarOverlays::kTextureCount * 4, kMemCommitTopDown);
  for (uint32_t i = 0; i < CarOverlays::kTextureCount; i++) {
    const uint32_t texture = g.Call(sub_8257CA30, uint32_t(overlays->xpr), i);
    At<u32_be>(overlays->textures)[i] = texture;
  }
  FreePages(g, file);
  overlays->textures_loaded = 1;
}

// CarOverlays::CreateChildren (sub_821235D8): each child allocated,
// constructed, set up (Init with a record in the original's stack frame: the
// description's first two words, or 1, and the child's table) and given its
// textures. The smoke's and particles' records keep the word at +8 the
// previous record left.
void CarOverlaysCreateChildren(Guest& g, CarOverlays* overlays, const CarOverlaysDesc* desc) {
  guest::StackFrame frame(g.ctx, 160);
  const uint32_t setup_address = frame.Local(80);
  OverlaySetUp* setup = At<OverlaySetUp>(setup_address);
  auto from_desc = [&](uint32_t table) {
    setup->unknown_0 = uint32_t(int32_t(desc->viewport));
    setup->table = table;
    setup->smoke_table = uint32_t(int32_t(desc->viewport_words));
  };
  auto first_one = [&](uint32_t table) {
    setup->unknown_0 = 1;
    setup->smoke_table = table;
  };

  from_desc(kTrailTable);
  for (ptr<Trail>& slot : overlays->trails) {
    NewChild(g, slot, [&](Trail* t) { ConstructTrail(g, t); }, setup_address, 500);
    slot->textures = TextureEntry(overlays, 9);
  }
  first_one(kSmokeTable);
  for (ptr<Smoke>& slot : overlays->smokes) {
    NewChild(g, slot, [&](Smoke* s) { ConstructSmoke(g, s); }, setup_address, 45);
    slot->textures = TextureEntry(overlays, 10);
  }
  for (u32_be& word : overlays->unknown_180) {
    word = 0;
  }
  from_desc(kLightTable);
  for (ptr<LightSprite>& slot : overlays->lights) {
    NewChild(g, slot, [&](LightSprite* l) { ConstructLightSprite(g, l); }, setup_address, 1);
    SetTextureEntries(slot->textures, overlays->textures);
  }
  for (int i = 0; i < 14; i++) {
    overlays->unknown_216[i] = 0;
    overlays->unknown_272[i] = 0;
  }
  from_desc(kSparksTable);
  for (ptr<Sparks>& slot : overlays->sparks) {
    NewChild(g, slot, [&](Sparks* s) { ConstructSparks(g, s); }, setup_address, 200);
    slot->textures = TextureEntry(overlays, 11);
  }
  first_one(kParticlesBTable);
  for (ptr<ParticlesB>& slot : overlays->particles) {
    NewChild(g, slot, [&](ParticlesB* p) { ConstructParticlesB(g, p); }, setup_address, 15);
    slot->textures = TextureEntry(overlays, 10);
  }
  from_desc(kModelSpriteTable);
  for (ptr<ModelSprite>& slot : overlays->model_sprites) {
    NewChild(g, slot, [&](ModelSprite* m) { ConstructModelSprite(g, m); }, setup_address, 1);
    SetTextureEntries(slot->textures, TextureEntry(overlays, 12));
  }
  from_desc(kMarkerTable);
  NewChild(g, overlays->marker, [&](Marker* m) { ConstructMarker(g, m); }, setup_address, 1);
  SetTextureEntries(overlays->marker->textures, TextureEntry(overlays, 37));
}

// CarOverlays::Init (sub_82125230): the description kept, the viewport bound,
// the children made and reset; the view slot's vehicle, and its model looked
// for when the view has none.
void CarOverlaysInit(Guest& g, CarOverlays* overlays, const CarOverlaysDesc* desc) {
  overlays->parameters = kCarOverlaysTable;
  overlays->view_slot = desc->view_slot;
  for (int i = 0; i < 3; i++) {
    overlays->unknown_132[i] = desc->unknown_16[i];
  }
  const int32_t viewport = desc->viewport;
  overlays->viewport = viewport;
  const int32_t words = desc->viewport_words;
  overlays->viewport_words = words;
  BindOverlayViewport(&overlays->viewport_binding, viewport, words);
  CarOverlaysCreateChildren(g, overlays, desc);
  g.CallVirtual(overlays, OverlaySlots::kReset);
  const OverlayView* view = CarOverlaysView(overlays, overlays->view_slot);
  overlays->vehicle = view->desc.vehicle;
  overlays->unknown_772 = 0;
  overlays->racer_id = -1;
  overlays->unknown_776 = 0;
  overlays->unknown_780 = 0;
  if (view->desc.model == 0) {
    CarOverlaysFindModel(g, overlays);
  }
}

// RaceOverlays::Create (sub_8215C158): the list emptied, one car's overlays
// a racer (at least one, at most 7), the textures loaded into the first.
void RaceOverlaysCreate(Guest& g, ptr<CarOverlays>* list) {
  RaceOverlaysFreeViews(g, list);
  RaceOverlaysDeleteAll(g, list);
  for (int i = 0; i < RaceOverlaysMachine::kOverlays; i++) {
    list[i] = nullptr;
  }
  auto make = [&](ptr<CarOverlays>& slot) {
    slot.address = AllocPages(g, uint32_t(sizeof(CarOverlays)), kMemCommitTopDown);
    if (slot != nullptr) {
      ConstructCarOverlays(g, slot.get());
    }
  };
  make(list[0]);
  int32_t count = int32_t(Race()->racers.unknown_444768[0]);
  if (count > int32_t(kMaxCarOverlays)) {
    count = kMaxCarOverlays;
  }
  for (int32_t i = 1; i < count; i++) {
    make(list[i]);
  }
  CarOverlaysLoadTextures(g, list[0], kOverlayTexturesArchive);
}

}  // namespace game

// CarOverlays::CarOverlays: r3 the overlays. Returns them.
extern "C" REX_FUNC(sub_821234D8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821234D8)
  const uint32_t overlays = ctx.r3.u32;
  game::ConstructCarOverlays(g, At<CarOverlays>(overlays));
  ctx.r3.u64 = overlays;
}

// CarOverlays::~CarOverlays (slot 0): r3 the overlays, r4 the flags. Returns them.
extern "C" REX_FUNC(sub_82125C00) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82125C00)
  const uint32_t overlays = ctx.r3.u32;
  game::DestroyCarOverlays(g, At<CarOverlays>(overlays), ctx.r4.u32);
  ctx.r3.u64 = overlays;
}

extern "C" REX_FUNC(sub_821253F8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821253F8)
  game::CarOverlaysDeleteChildren(g, At<CarOverlays>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82125380) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82125380)
  game::CarOverlaysReleaseTextures(g, At<CarOverlays>(ctx.r3.u32));
}

// CarOverlays::LoadTextures: r3 the overlays, r4 the archive file.
extern "C" REX_FUNC(sub_82125310) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82125310)
  ctx.r3.u64 = game::CarOverlaysLoadTextures(g, At<CarOverlays>(ctx.r3.u32), ctx.r4.u32);
}

// CarOverlays::OnTexturesLoaded (the archive's callback): r4 the file, r6 the
// overlays.
extern "C" REX_FUNC(sub_82125188) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82125188)
  game::CarOverlaysOnTexturesLoaded(g, ctx.r4.u32, At<CarOverlays>(ctx.r6.u32));
}

// CarOverlays::CreateChildren and Init: r3 the overlays, r4 the description.
extern "C" REX_FUNC(sub_821235D8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821235D8)
  game::CarOverlaysCreateChildren(g, At<CarOverlays>(ctx.r3.u32),
                                  At<game::CarOverlaysDesc>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_82125230) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82125230)
  game::CarOverlaysInit(g, At<CarOverlays>(ctx.r3.u32), At<game::CarOverlaysDesc>(ctx.r4.u32));
}

// RaceOverlays::Create: r3 the list.
extern "C" REX_FUNC(sub_8215C158) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215C158)
  game::RaceOverlaysCreate(g, OverlayList(ctx.r3.u32));
}

// ---- The car's sprite kind ------------------------------------------------------

namespace game {

// CarSpriteKind (sub_82126740): the car models' sprite set for car ids 1 to
// 71 (the game's jump table), 0 for others.
int32_t CarSpriteKind(uint32_t car_id) {
  static constexpr uint8_t kKinds[71] = {
    1, 18, 19, 2, 4, 3, 10, 9, 21, 5, 8, 7,
    6, 12, 11, 13, 14, 20, 15, 22, 17, 16, 23, 24,
    25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 35,
    35, 35, 35, 35, 35, 35, 35, 35, 35, 35, 41, 42,
    43, 44, 36, 37, 38, 39, 11, 12, 15, 13, 10, 5,
    4, 6, 9, 1, 2, 3, 0, 14, 8, 7, 40,
  };
  const uint32_t index = car_id - 1;
  return index <= 70 ? kKinds[index] : 0;
}

// OverlayView::CarSpriteKind (sub_82126B98): the view's car's.
int32_t OverlayViewCarSpriteKind(const OverlayView* view) {
  return CarSpriteKind(view->desc.vehicle->car->car_id);
}

}  // namespace game

// CarSpriteKind: r3 the car id.
extern "C" REX_FUNC(sub_82126740) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126740)
  ctx.r3.s64 = game::CarSpriteKind(ctx.r3.u32);
}

// OverlayView::CarSpriteKind: r3 the view.
extern "C" REX_FUNC(sub_82126B98) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126B98)
  ctx.r3.s64 = game::OverlayViewCarSpriteKind(At<OverlayView>(ctx.r3.u32));
}

// ---- The overlay views' body and model points -----------------------------------

namespace game {
namespace {

// The vehicle's other object's point lookup (slot 12; the class isn't
// worked out).
constexpr uint32_t kOtherObjectPointSlot = 12;

uint32_t ViewBody(const OverlayView* view) {
  return ViewVehicle(view)->dynamics.body.address;
}

}  // namespace

// OverlayView::BodyPosition (sub_82126990): the body's position
// (sub_82249148, the body + 208).
void OverlayViewBodyPosition(Guest& g, Vector* out, const OverlayView* view) {
  *out = *At<Vector>(g.Call(sub_82249148, ViewBody(view)));
}

// OverlayView::BodyMatrixCopy (sub_82126A00): the body's matrix
// (sub_820B67D0, the body + 288). The game first sets the w column to 1.0,
// which the copy overwrites.
void OverlayViewBodyMatrixCopy(Guest& g, Matrix* out, const OverlayView* view) {
  out->right.w = 1.0f;
  out->up.w = 1.0f;
  out->forward.w = 1.0f;
  out->position.w = 1.0f;
  *out = *At<Matrix>(g.Call(sub_820B67D0, ViewBody(view)));
}

// OverlayView::ModelPoint (sub_821268E0): the point from the vehicle's other
// object with w 1.0, or 0 without one. The point goes in r4 (r5 keeps it, as
// the game's); a signaling NaN in x, y or z comes out quiet.
void OverlayViewModelPoint(Guest& g, Vector* out, const OverlayView* view, uint32_t point) {
  void* object = At<void>(ViewVehicle(view)->dynamics.other_object);
  if (object == nullptr) {
    const float zero = Constant(kZero);
    out->x = zero;
    out->z = zero;
    out->w = zero;
    out->y = zero;
    return;
  }
  const Vector found =
      *At<Vector>(g.CallVirtual(object, kOtherObjectPointSlot, point, point));
  out->x = QuietNaN(found.x);
  out->w = 1.0f;
  out->z = QuietNaN(found.z);
  out->y = QuietNaN(found.y);
}

}  // namespace game

// r3 the vector or matrix to fill (returned), r4 the view (r5 the point).
extern "C" REX_FUNC(sub_82126990) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126990)
  const uint32_t out = ctx.r3.u32;
  game::OverlayViewBodyPosition(g, At<Vector>(out), At<OverlayView>(ctx.r4.u32));
  ctx.r3.u64 = out;
}

extern "C" REX_FUNC(sub_82126A00) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82126A00)
  const uint32_t out = ctx.r3.u32;
  game::OverlayViewBodyMatrixCopy(g, At<Matrix>(out), At<OverlayView>(ctx.r4.u32));
  ctx.r3.u64 = out;
}

extern "C" REX_FUNC(sub_821268E0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821268E0)
  const uint32_t out = ctx.r3.u32;
  game::OverlayViewModelPoint(g, At<Vector>(out), At<OverlayView>(ctx.r4.u32), ctx.r5.u32);
  ctx.r3.u64 = out;
}

// ---- The light sprites' update ---------------------------------------------------

namespace game {

// LightSprite::Update (sub_8211EA80, slot 4): while shown, counts its life
// down (Reset, slot 3, once it is out), fading its alpha over the last
// fade_ticks; flags[3] is the alpha as an integer.
void LightSpriteUpdate(Guest& g, LightSprite* sprite) {
  const LightParameters* parameters = At<LightParameters>(sprite->table);
  SpriteState& state = sprite->state;
  if (int32_t(state.unknown_96) == 0) {
    return;
  }
  const int32_t left = int32_t(state.unknown_108);
  if (left <= 0) {
    g.CallVirtual(sprite, OverlaySlots::kReset);
    return;
  }
  ScalarFloats(g);
  state.unknown_108 = uint32_t(left - 1);
  state.unknown_112 = uint32_t(parameters->life) - uint32_t(left);
  const uint32_t fade_ticks = parameters->fade_ticks;
  const int32_t remaining = int32_t(state.unknown_108);
  if (fade_ticks > uint32_t(remaining)) {
    const float step = 1.0f / float(double(uint64_t(fade_ticks)));
    state.unknown_104 = step * float(double(int64_t(remaining))) * float(parameters->alpha);
  } else {
    // The game holds it as a double across the branch: a signaling NaN comes
    // back quiet.
    state.unknown_104 = QuietNaN(parameters->alpha);
  }
  if (float(state.unknown_104) < Constant(kZero)) {
    state.unknown_104 = Constant(kZero);
  }
  if (float(parameters->alpha) < float(state.unknown_104)) {
    state.unknown_104 = parameters->alpha;
  }
  state.flags[3] = uint32_t(TruncateToInt32(double(float(state.unknown_104))));
}

}  // namespace game

// LightSprite::Update: r3 the sprite.
extern "C" REX_FUNC(sub_8211EA80) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211EA80)
  game::LightSpriteUpdate(g, At<LightSprite>(ctx.r3.u32));
}

// ---- The markers' and model sprites' kinds by racer id ---------------------------

namespace game {
namespace {

// A team's leader (the racer `id`): 0 while unmet, 2 once every member has
// been beaten, else 1.
int32_t TeamKind(uint32_t id, std::initializer_list<int32_t> members) {
  if (RacerUnmet(id)) {
    return 0;
  }
  for (const int32_t member : members) {
    if (!RacerWon(uint32_t(member))) {
      return 1;
    }
  }
  return 2;
}

}  // namespace

// CarOverlays::TeamKind (sub_82122F40): TeamKind with up to four members,
// ended by -1 at the third or fourth. (The game reads the view slot's view
// first and doesn't use it.)
int32_t CarOverlaysTeamKind(uint32_t id, int32_t a, int32_t b, int32_t c, int32_t d) {
  if (c == -1) {
    return TeamKind(id, {a, b});
  }
  if (d == -1) {
    return TeamKind(id, {a, b, c});
  }
  return TeamKind(id, {a, b, c, d});
}

// CarOverlays::MarkerKind (sub_82123030): the team kind for the racers who
// lead a team (ids 67-68, 107-109, 111-114, 248-250, 304-306, 374-375,
// 383-385, 393-395), else `other`.
int32_t CarOverlaysMarkerKind(int32_t id, int32_t other) {
  struct Team {
    int32_t first;
    int32_t last;
  };
  static constexpr Team kTeams[] = {{67, 68},   {107, 109}, {111, 114}, {248, 250},
                                    {304, 306}, {374, 375}, {383, 385}, {393, 395}};
  for (const Team& team : kTeams) {
    if (id < team.first || id > team.last) {
      continue;
    }
    switch (team.last - team.first) {
      case 1:
        return CarOverlaysTeamKind(uint32_t(id), team.first, team.last, -1, -1);
      case 2:
        return TeamKind(uint32_t(id), {team.first, team.first + 1, team.last});
      default:
        return TeamKind(uint32_t(id), {team.first, team.first + 1, team.first + 2, team.last});
    }
  }
  return other;
}

// CarOverlays::ModelSpriteKind (sub_82123310): the model sprite set of some
// racers, else 0. (The game reads the view slot's view first and doesn't use
// it.)
int32_t CarOverlaysModelSpriteKind(int32_t id) {
  switch (id) {
    case 357:
    case 395:
    case 396:
    case 399:
      return 1;
    case 391:
      return 4;
    case 398:
      return 5;
    case 382:
    case 392:
    case 393:
    case 394:
    case 397:
      return 6;
    default:
      return 0;
  }
}

}  // namespace game

// r3 the car's overlays (not read), r4 the racer id; MarkerKind's r5 the kind
// otherwise; TeamKind's r5 the id, r6 to r9 the members.
extern "C" REX_FUNC(sub_82122F40) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82122F40)
  ctx.r3.s64 = game::CarOverlaysTeamKind(ctx.r5.u32, ctx.r6.s32, ctx.r7.s32, ctx.r8.s32,
                                         ctx.r9.s32);
}

extern "C" REX_FUNC(sub_82123030) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82123030)
  ctx.r3.s64 = game::CarOverlaysMarkerKind(ctx.r4.s32, ctx.r5.s32);
}

extern "C" REX_FUNC(sub_82123310) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82123310)
  ctx.r3.s64 = game::CarOverlaysModelSpriteKind(ctx.r4.s32);
}

// ---- CarOverlays::Reset -----------------------------------------------------------

namespace game {

// CarOverlays::Reset (sub_82123988, slot 3): every child's Reset (slot 3), in
// the order DeleteChildren deletes them, then its own state.
void CarOverlaysReset(Guest& g, CarOverlays* overlays) {
  auto reset = [&](void* child) { g.CallVirtual(child, OverlaySlots::kReset); };
  for (int i = 0; i < 4; i++) {
    reset(overlays->trails[i]);
    reset(overlays->smokes[i]);
  }
  for (int i = 0; i < 4; i++) {
    reset(overlays->lights[i]);
    reset(overlays->particles[i]);
  }
  for (ptr<Sparks>& sparks : overlays->sparks) {
    reset(sparks);
  }
  for (ptr<ModelSprite>& sprite : overlays->model_sprites) {
    reset(sprite);
  }
  reset(overlays->marker);
  for (WheelOverlayState& wheel : overlays->wheels) {
    wheel.slip_ticks = 0;
    wheel.smoke_ticks = 0;
    wheel.mark_added = 0;
  }
  for (u32_be& word : overlays->unknown_440) {
    word = 0;
  }
  for (WheelSmoke& smoke : overlays->wheel_smoke) {
    smoke.accumulated = 0.0f;
    for (u32_be& word : smoke.unknown_4) {
      word = 0;
    }
  }
  overlays->recorded_view_mode = 6;
  SetOrigin(overlays->unknown_720);
}

}  // namespace game

// CarOverlays::Reset: r3 the overlays.
extern "C" REX_FUNC(sub_82123988) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82123988)
  game::CarOverlaysReset(g, At<CarOverlays>(ctx.r3.u32));
}

// ---- CarOverlays::FindModel ---------------------------------------------------------

namespace game {
namespace {

constexpr uint32_t kCarScenePointer = 0x826B2B24;  // Holds the car scene's address.

// ScenePools::FindModel (sub_820C5B28): the car scene's nth model of a type.
uint32_t FindSceneModel(Guest& g, uint32_t type, int32_t nth) {
  return g.Call(sub_820C5B28, *At<u32_be>(kCarScenePointer), type, nth);
}

}  // namespace

// CarOverlays::FindModel (sub_82124F68): the view slot's view gets the scene
// model (types 2, 1 and 3, in that order) whose transform is its body's
// matrix byte for byte, else the first of type 2; then Reset (slot 3).
void CarOverlaysFindModel(Guest& g, CarOverlays* overlays) {
  OverlayView* view = CarOverlaysView(overlays, overlays->view_slot);
  std::vector<uint32_t> models;
  for (const uint32_t type : {2u, 1u, 3u}) {
    if (FindSceneModel(g, type, 0) == 0) {
      continue;
    }
    for (int32_t nth = 0;; nth++) {
      models.push_back(FindSceneModel(g, type, nth));
      if (FindSceneModel(g, type, nth + 1) == 0) {
        break;
      }
    }
  }
  uint32_t found = 0;
  for (const uint32_t model : models) {
    Matrix body;
    OverlayViewBodyMatrixCopy(g, &body, view);
    if (std::memcmp(&body, &At<SceneModel>(model)->transform, sizeof(Matrix)) == 0) {
      found = model;
      break;
    }
  }
  if (found == 0) {
    found = FindSceneModel(g, 2, 0);
  }
  view->desc.model = found;
  g.CallVirtual(overlays, OverlaySlots::kReset);
}

}  // namespace game

// CarOverlays::FindModel: r3 the overlays.
extern "C" REX_FUNC(sub_82124F68) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82124F68)
  game::CarOverlaysFindModel(g, At<CarOverlays>(ctx.r3.u32));
}

// ---- The effects' update steps ------------------------------------------------------

namespace game {
namespace {

constexpr uint32_t kPointShift = 0x82001F94;  // 0.1, off a muffler point's x
constexpr uint32_t kMarkWidthScale = 0x820021A8;  // 2.0
constexpr uint32_t kMarkOffset = 0x826B5A20;  // Added to a wheel's contact point.
constexpr uint32_t kMarkLift = 0x82606EB0;  // Then this (vector add).

void VectorFloats(Guest& g) { g.ctx.fpscr.enableFlushMode(); }

// A debug switch (sub_82433058, vehicle_accessors.cpp): always 0. The steps
// do nothing while it's set.
bool EffectsOff(Guest& g, const OverlayView* view) { return g.Call(sub_82433058, view) != 0; }

// OverlayView::HasPoint (sub_82126480)
bool OverlayViewHasPoint(const OverlayView* view, int32_t point) {
  return SceneModelHasPoint(OverlayViewModel(view), point) != 0;
}

// OverlayView::WheelSlip (sub_82126478): Vehicle's sub_820BFFB8 for the
// wheel, f1 `scale`; returns its f1.
double OverlayViewWheelSlip(Guest& g, const OverlayView* view, uint32_t wheel, double scale) {
  g.ctx.f1.f64 = scale;
  g.Call(sub_820BFFB8, ViewVehicle(view), wheel);
  return g.ctx.f1.f64;
}

// A muffler point (4 to 7) in world space: the model point, x less 0.1,
// through the body matrix (Vec4::Transform, sub_820AB518, recompiled). `at`
// and `body` are in the original's frame.
void MufflerPosition(Guest& g, Vector* at, Matrix* body, const OverlayView* view, int32_t point) {
  OverlayViewBodyMatrixCopy(g, body, view);
  Vector position;
  OverlayViewPointPosition(&position, view, point);
  *at = position;
  ScalarFloats(g);
  at->x = float(at->x) - Constant(kPointShift);
  g.Call(sub_820AB518, at, body, at);
}

}  // namespace

// LightSprite::Show (sub_8211EC60): shows the sprite at `position` with the
// table's life, size and alpha, a random frame (rand() % 4) and full color;
// flags[3] the alpha as an integer. Returns 1. Signaling NaNs among
// the floats come out quiet.
uint32_t LightSpriteShow(Guest& g, LightSprite* sprite, const Vector* position) {
  ScalarFloats(g);
  SpriteState& state = sprite->state;
  const LightParameters* parameters = At<LightParameters>(sprite->table);
  state.points[3].x = QuietNaN(position->x);
  state.points[3].y = QuietNaN(position->y);
  state.points[3].z = QuietNaN(position->z);
  state.points[3].w = QuietNaN(position->w);
  state.unknown_96 = 1;
  state.unknown_100 = QuietNaN(parameters->unknown_4);
  state.unknown_104 = QuietNaN(parameters->alpha);
  state.unknown_112 = 0;
  state.unknown_108 = parameters->life;
  const int32_t frame = Random() % 4;
  const int32_t alpha = TruncateToInt32(double(float(state.unknown_104)));
  state.unknown_116 = uint32_t(frame);
  state.flags[0] = 255;
  state.flags[1] = 255;
  state.flags[2] = 255;
  state.flags[3] = uint32_t(alpha);
  return 1;
}

// CarOverlays::UpdateLightSprites (sub_82124D38): each muffler point the
// model has (4 to 7) places its light sprite there, shown first while the
// vehicle backfires; then the gear is kept. (The game also reads the
// backfire's strength and doesn't use it.)
void CarOverlaysUpdateLightSprites(Guest& g, CarOverlays* overlays) {
  guest::StackFrame frame(g.ctx, 256);
  OverlayView* view = CarOverlaysView(overlays, overlays->view_slot);
  const int32_t gear = OverlayViewGear(view);
  if (EffectsOff(g, view)) {
    return;
  }
  Vector* at = At<Vector>(frame.Local(80));
  Matrix* body = At<Matrix>(frame.Local(112));
  for (int32_t i = 0; i < 4; i++) {
    const int32_t point = 4 + i;
    LightSprite* sprite = overlays->lights[i];
    if (!OverlayViewHasPoint(view, point)) {
      continue;
    }
    MufflerPosition(g, at, body, view, point);
    if (OverlayViewBackfire(view) != 0) {
      LightSpriteShow(g, sprite, at);
    }
    LightSpriteSetPosition(sprite, at);
  }
  overlays->gear = uint32_t(gear);
}

// CarOverlays::UpdateParticlesB (sub_82124E48): each muffler point the model
// has (4 to 7) emits its ParticlesB there (with the water and oil
// temperatures and the speed) and moves it there.
void CarOverlaysUpdateParticlesB(Guest& g, CarOverlays* overlays) {
  guest::StackFrame frame(g.ctx, 256);
  OverlayView* view = CarOverlaysView(overlays, overlays->view_slot);
  if (EffectsOff(g, view)) {
    return;
  }
  Vector* at = At<Vector>(frame.Local(80));
  Matrix* body = At<Matrix>(frame.Local(112));
  for (int32_t i = 0; i < 4; i++) {
    const int32_t point = 4 + i;
    ParticlesB* particles = overlays->particles[i];
    if (!OverlayViewHasPoint(view, point)) {
      continue;
    }
    MufflerPosition(g, at, body, view, point);
    // The game also hands Emit the speed and water temperature, which it
    // doesn't read.
    OverlayViewSpeedKmh(g, view);
    const float oil = OverlayViewOilTemperature(view);
    ParticlesBEmit(g, particles, at, double(oil));
    particles->position = *at;
  }
}

// CarOverlays::UpdateTrails (sub_82124A58): the skid marks. Each wheel on
// the ground, on a surface that takes marks and slipping counts its slip
// ticks (to at most twice mark_end; else they go back to 0); from
// mark_start to mark_end ticks a point is added to its trail (Trail::AddPoint)
// at its contact point plus two offsets, facing up. The trail's last
// position is set either way. (The game checks the up vector's length
// against 0.0 each time; it's always 1.)
void CarOverlaysUpdateTrails(Guest& g, CarOverlays* overlays) {
  guest::StackFrame frame(g.ctx, 336);
  const CarOverlaysParameters* parameters = At<CarOverlaysParameters>(overlays->parameters);
  OverlayView* view = CarOverlaysView(overlays, overlays->view_slot);
  if (EffectsOff(g, view)) {
    return;
  }
  // AddPoint's r10: 0 in view modes 1 and 2 until a point is due on wheel 2
  // or 3, else 1.
  uint32_t rear = 1;
  if (overlays->view_mode == 1 || overlays->view_mode == 2) {
    rear = 0;
  }
  Vector* point = At<Vector>(frame.Local(112));
  for (uint32_t wheel = 0; wheel < 4; wheel++) {
    Trail* trail = overlays->trails[wheel];
    WheelOverlayState& state = overlays->wheels[wheel];
    bool add = false;
    const float width = OverlayViewTrackWidth(view, wheel);
    if (OverlayViewWheelOnGround(view, wheel) != 0 && OverlayViewWheelLeavesMarks(view, wheel) &&
        OverlayViewWheelSlip(g, view, wheel, double(float(parameters->slip_scale))) != 0.0) {
      uint32_t ticks = state.slip_ticks;
      if (parameters->mark_start <= ticks && ticks <= parameters->mark_end) {
        add = true;
      }
      ticks++;
      const uint32_t cap = uint32_t(parameters->mark_end) << 1;
      state.slip_ticks = ticks > cap ? cap : ticks;
    } else {
      state.slip_ticks = 0;
    }
    const Vector* contact = OverlayViewWheelContact(view, wheel);
    const Vector* offset = At<Vector>(kMarkOffset);
    const Vector* lift = At<Vector>(kMarkLift);
    ScalarFloats(g);
    Vector at;
    at.x = float(contact->x) + float(offset->x);
    at.y = float(contact->y) + float(offset->y);
    at.z = float(contact->z) + float(offset->z);
    at.w = 1.0f;
    VectorFloats(g);
    point->x = float(at.x) + float(lift->x);
    point->y = float(at.y) + float(lift->y);
    point->z = float(at.z) + float(lift->z);
    point->w = float(at.w) + float(lift->w);
    ScalarFloats(g);
    if (add) {
      const uint32_t joined = state.mark_added != 0 ? 2 : 1;
      if (wheel >= 2) {
        rear = 1;
      }
      const double speed = OverlayViewSpeedKmh(g, view);
      const float mark_width = float(double(width) * double(Constant(kMarkWidthScale)));
      const Vector up{0.0f, 1.0f, 0.0f, 0.0f};
      if (!TrailAddPoint(g, trail, point, speed, double(mark_width), up, joined, rear)) {
        add = false;
      }
    }
    state.mark_added = add ? 1 : 0;
    trail->last_position = *point;
  }
}

}  // namespace game

// LightSprite::Show: r3 the sprite, r4 the position.
extern "C" REX_FUNC(sub_8211EC60) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211EC60)
  ctx.r3.u64 = game::LightSpriteShow(g, At<LightSprite>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// The update steps: r3 the car's overlays.
extern "C" REX_FUNC(sub_82124D38) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82124D38)
  game::CarOverlaysUpdateLightSprites(g, At<CarOverlays>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82124E48) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82124E48)
  game::CarOverlaysUpdateParticlesB(g, At<CarOverlays>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82124A58) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82124A58)
  game::CarOverlaysUpdateTrails(g, At<CarOverlays>(ctx.r3.u32));
}

// ---- The marker's update step ---------------------------------------------------------

namespace game {
namespace {

constexpr uint32_t kMarkerEye = 0x826AAA70;  // Camera pass 0's eye.
constexpr uint32_t kMarkerEyeAxis = 0x826AAAB0;  // And its axis.
constexpr uint32_t kMarkerHeight = 0x820029E8;  // Above the car.

// The vector unit's lanes of a vector (host lane 3 is x).
simde__m128 Lanes(const Vector& v) { return simde_mm_set_ps(v.x, v.y, v.z, v.w); }

float LaneX(simde__m128 lanes) {
  return simde_mm_cvtss_f32(simde_mm_shuffle_ps(lanes, lanes, SIMDE_MM_SHUFFLE(3, 3, 3, 3)));
}

// The length of x, y and z on the vector unit: the reciprocal square root
// refined once by Newton's step, times the square; 0 stays 0.
float VectorLength(Guest& g, const Vector& v) {
  g.ctx.fpscr.enableFlushModeUnconditional();
  const simde__m128 square = simde_mm_dp_ps(Lanes(v), Lanes(v), 0xEF);
  const simde__m128 half = simde_mm_mul_ps(simde_mm_cvtepi32_ps(simde_mm_set1_epi32(1)),
                                           simde_mm_castsi128_ps(simde_mm_set1_epi32(0x3F000000)));
  simde__m128 estimate = simde_mm_div_ps(simde_mm_set1_ps(1), simde_mm_sqrt_ps(square));
  const simde__m128 half_square = simde_mm_mul_ps(square, half);
  const simde__m128 is_zero = simde_mm_cmpeq_ps(square, simde_mm_setzero_ps());
  const simde__m128 estimate_squared = simde_mm_mul_ps(estimate, estimate);
  const simde__m128 step =
      simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(half_square, estimate_squared), half),
                      simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))));
  estimate = simde_mm_add_ps(simde_mm_mul_ps(estimate, step), estimate);
  const simde__m128 length = simde_mm_mul_ps(square, estimate);
  const float out =
      LaneX(simde_mm_or_ps(simde_mm_andnot_ps(is_zero, length), simde_mm_and_ps(is_zero, square)));
  g.ctx.fpscr.disableFlushModeUnconditional();
  return out;
}

// The body's position less camera pass 0's eye, w 1.0.
Vector FromEye(Guest& g, const OverlayView* view) {
  Vector position;
  OverlayViewBodyPosition(g, &position, view);
  const Vector* eye = At<Vector>(kMarkerEye);
  g.ctx.fpscr.disableFlushMode();
  Vector d;
  d.x = float(position.x) - float(eye->x);
  d.y = float(position.y) - float(eye->y);
  d.z = float(position.z) - float(eye->z);
  d.w = 1.0f;
  return d;
}

// The marker's distance from camera pass 0's eye, when the car is on the
// camera's side of the eye (the eye-to-car vector against the axis below
// 0); else 0. The vector unit's dot product and length (the reciprocal
// square root refined once by Newton's step).
float MarkerDistance(Guest& g, const OverlayView* view) {
  Vector d = FromEye(g, view);
  g.ctx.fpscr.enableFlushModeUnconditional();
  const float along =
      LaneX(simde_mm_dp_ps(Lanes(d), Lanes(*At<Vector>(kMarkerEyeAxis)), 0xEF));
  g.ctx.fpscr.disableFlushModeUnconditional();
  if (!(along < 0.0f)) {
    return 0.0f;
  }
  return VectorLength(g, FromEye(g, view));
}

// The racer flags' bits the marker reads.
constexpr uint32_t kRacerFlag1 = 0x1;
constexpr uint32_t kRacerFlag2 = 0x2;
constexpr uint32_t kRacerFlag80 = 0x80;
constexpr uint32_t kRacerFlag400 = 0x400;

}  // namespace

// CarOverlays::UpdateMarker (sub_82123B60): sets the marker above the car
// (its body position plus model point 0 less point 2, plus a height), at
// its distance from camera pass 0 (view mode 0 only), with a kind from the
// racer (MarkerKind; 3 in the cases below), and marker_shown by the racer's
// flags, the second overlay scene, the race mode and the model's points 2
// and 6 (equal: hidden). The camera position is view 0's body position.
void CarOverlaysUpdateMarker(Guest& g, CarOverlays* overlays) {
  guest::StackFrame frame(g.ctx, 256);
  OverlayView* view = CarOverlaysView(overlays, overlays->view_slot);
  OverlayView* player = CarOverlaysView(overlays, 0);
  overlays->marker_shown = 0;
  if (EffectsOff(g, view)) {
    return;
  }
  Marker* marker = overlays->marker;
  float distance = 0.0f;
  if (overlays->view_mode == 0) {
    distance = MarkerDistance(g, view);
  }

  Vector point2;
  OverlayViewModelPoint(g, &point2, view, 2);
  Vector point0;
  OverlayViewModelPoint(g, &point0, view, 0);
  ScalarFloats(g);
  const float dx = float(point0.x) - float(point2.x);
  const float dy = float(point0.y) - float(point2.y);
  const float dz = float(point0.z) - float(point2.z);
  Vector body;
  OverlayViewBodyPosition(g, &body, view);
  ScalarFloats(g);
  Vector* position = At<Vector>(frame.Local(112));
  position->x = float(body.x) + dx;
  position->y = (float(body.y) + dy) + Constant(kMarkerHeight);
  position->z = float(body.z) + dz;
  position->w = 1.0f;

  const uint32_t id = uint32_t(int32_t(overlays->racer_id));
  const uint32_t flags = OverlayViewRacerFlags(view);
  int32_t other = 0;
  if ((flags & kRacerFlag2) != 0) {
    if (RacerWon(id)) {
      other = 2;
    } else {
      other = RacerResult0Or4Set(id) ? 1 : 0;
    }
  }
  int32_t kind = CarOverlaysMarkerKind(int32_t(id), other);
  if (overlays->unknown_772 != 0) {
    if (RacerInCurrentStage(id) || ((flags & kRacerFlag2) != 0 && int32_t(id) == -1)) {
      kind = 3;
    }
  }
  uint32_t shown = 0;
  if ((flags & kRacerFlag2) != 0) {
    shown = 1;
  }
  const u32_be* scenes = At<u32_be>(*At<u32_be>(kOverlayScenes));
  if (scenes[2] != 0) {
    if ((flags & kRacerFlag1) != 0 || (flags & kRacerFlag80) != 0) {
      kind = 3;
      shown = 1;
    } else {
      shown = 0;
    }
  }
  if (OverlaysRaceMode() == 8) {
    if ((flags & kRacerFlag400) != 0) {
      kind = 3;
      shown = 1;
    } else {
      shown = 0;
    }
  }
  if (overlays->unknown_780 != 0 || overlays->unknown_776 != 0) {
    shown = 0;
  }
  Vector* model2 = At<Vector>(frame.Local(144));
  OverlayViewModelPoint(g, model2, view, 2);
  Vector* model6 = At<Vector>(frame.Local(128));
  OverlayViewModelPoint(g, model6, view, 6);
  if (uint8_t(g.Call(sub_82123488, model6, model2)) != 0) {  // Vec4::Equal
    shown = 0;
  }
  overlays->marker_shown = shown;

  Vector camera;
  OverlayViewBodyPosition(g, &camera, player);
  marker->camera_position = camera;
  MarkerSet(g, marker, position, double(distance), overlays->view_mode, uint32_t(kind));
}

}  // namespace game

// CarOverlays::UpdateMarker: r3 the car's overlays.
extern "C" REX_FUNC(sub_82123B60) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82123B60)
  game::CarOverlaysUpdateMarker(g, At<CarOverlays>(ctx.r3.u32));
}

// ---- The sparks' update step ------------------------------------------------------------

namespace game {
namespace {

constexpr uint32_t kSparkSpeedScale = 0x82002F90;  // 0.02 sparks a tick per km/h
constexpr uint32_t kSparkStrength = 0x8200275C;  // 200: a contact's least strength for sparks
constexpr uint32_t kSparkCountScale = 0x820084D0;  // 1/150 a unit of strength
constexpr uint32_t kSparkContactGroups = 0x03000000;
constexpr int32_t kMaxContactSparks = 10;

// Contact::Strength (sub_820B8B98)
double ContactStrength(Guest& g, uint32_t contact) {
  g.Call(sub_820B8B98, contact);
  return g.ctx.f1.f64;
}

bool StrongContact(Guest& g, uint32_t contact) {
  return !(ContactStrength(g, contact) <= double(Constant(kSparkStrength)));
}

// Sparks for a contact's strength: strength / 150, toward zero.
int32_t ContactSparks(Guest& g, uint32_t contact) {
  const double strength = ContactStrength(g, contact);
  ScalarFloats(g);
  return TruncateToInt32(double(float(strength * double(Constant(kSparkCountScale)))));
}

// The contact's point (Contact::Position, sub_820B65A0) as Vector::Copy
// (sub_82291B20) puts it in `scratch`, then into `copy` (a signaling NaN made
// quiet) and on to `out`.
void ContactPoint(Guest& g, Vector* out, Vector* copy, uint32_t scratch, uint32_t contact) {
  const uint32_t point = g.Call(sub_820B65A0, contact);
  g.Call(sub_82291B20, scratch, point);
  ScalarFloats(g);
  const Vector* copied = At<Vector>(scratch);
  copy->x = QuietNaN(copied->x);
  copy->y = QuietNaN(copied->y);
  copy->z = QuietNaN(copied->z);
  copy->w = QuietNaN(copied->w);
  *out = *copy;
}

// Sparks::Emit at the body's position.
void EmitSpark(Guest& g, Sparks* sparks, Vector* direction, const OverlayView* view, Vector* at) {
  OverlayViewBodyPosition(g, at, view);
  const double speed = OverlayViewSpeedKmh(g, view);
  SparksEmit(g, sparks, direction, speed, *at);
}

// Sparks::UpdateStreak, then Sparks::SetPosition to the body's position.
void EndSparks(Guest& g, Sparks* sparks, Vector* direction, uint32_t touching,
               const OverlayView* view, Vector* at) {
  SparksUpdateStreak(g, sparks, direction, touching, OverlayViewSpeedKmh(g, view));
  OverlayViewBodyPosition(g, at, view);
  sparks->position = *at;
}

}  // namespace

// CarOverlays::UpdateSparks (sub_82124710): sparks[0] for the vehicle's first
// contact (CollisionObject::FirstContact with groups 0x03000000), sparks[1]
// for the contact after it. A contact stronger than 200 gives its point as
// the sparks' direction and adds strength / 150 sparks (at most 10) to the
// speed's (km/h x 0.02); each is emitted at the body's position. The second
// side emits the first side's count (the game works the first contact's out
// again and doesn't use it). sparks_on is 1 while this runs (0 again after
// in view modes 1 and 2). (The game also reads the viewport entry and
// doesn't use it.)
void CarOverlaysUpdateSparks(Guest& g, CarOverlays* overlays) {
  guest::StackFrame frame(g.ctx, 288);
  OverlayView* view = CarOverlaysView(overlays, overlays->view_slot);
  const double speed = OverlayViewSpeedKmh(g, view);
  ScalarFloats(g);
  const uint32_t from_speed =
      uint32_t(base::TruncateToInt64(double(float(speed * double(Constant(kSparkSpeedScale))))));
  overlays->sparks_on = 1;
  if (EffectsOff(g, view)) {
    return;
  }
  uint32_t contact = 0;
  const uint32_t object = OverlayViewCollisionObject(view);
  if (object != 0) {
    contact = g.Call(sub_820B7B30, object, kSparkContactGroups);  // CollisionObject::FirstContact
  }
  Vector* at = At<Vector>(frame.Local(160));

  Sparks* sparks = overlays->sparks[0];
  Vector* direction = At<Vector>(frame.Local(96));
  SetOrigin(*direction);
  uint32_t touching = 0;
  uint32_t count = from_speed;
  if (contact != 0 && StrongContact(g, contact)) {
    ContactPoint(g, direction, at, frame.Local(128), contact);
    touching = 1;
    int32_t extra = ContactSparks(g, contact);
    if (extra > kMaxContactSparks) {
      extra = kMaxContactSparks;
    } else {
      extra = ContactSparks(g, contact);
    }
    count = uint32_t(extra) + from_speed;
    for (uint32_t i = count; i != 0; i--) {
      EmitSpark(g, sparks, direction, view, at);
    }
  }
  EndSparks(g, sparks, direction, touching, view, at);

  const uint32_t next = contact != 0 ? uint32_t(At<Contact>(contact)->next.address) : 0u;
  sparks = overlays->sparks[1];
  direction = At<Vector>(frame.Local(112));
  SetOrigin(*direction);
  touching = 0;
  if (next != 0 && StrongContact(g, next)) {
    ContactPoint(g, direction, at, frame.Local(144), next);
    touching = 1;
    if (ContactSparks(g, contact) <= kMaxContactSparks) {
      ContactStrength(g, contact);
    }
    for (uint32_t i = count; i != 0; i--) {
      EmitSpark(g, sparks, direction, view, at);
    }
  }
  EndSparks(g, sparks, direction, touching, view, at);
  if (overlays->view_mode == 1 || overlays->view_mode == 2) {
    overlays->sparks_on = 0;
  }
}

}  // namespace game

// CarOverlays::UpdateSparks: r3 the car's overlays.
extern "C" REX_FUNC(sub_82124710) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82124710)
  game::CarOverlaysUpdateSparks(g, At<CarOverlays>(ctx.r3.u32));
}

// ---- ModelSprite::Entry -----------------------------------------------------------------

namespace game {
namespace {

// The model sprites' entry tables by kind (nine words each; writable data).
constexpr uint32_t kModelSpriteEntries[] = {0x82606C44, 0x82606C68, 0x82606C8C, 0x82606C8C,
                                            0x82606C8C, 0x82606CB0, 0x82606CD4, 0x82606CF8};
constexpr uint32_t kModelSpriteNoEntries = 0x826B59D0;  // Kinds outside 1 to 8.
constexpr uint32_t kModelSpriteEntryCount = 9;

uint32_t EntryOf(uint32_t table, uint32_t index) {
  return index < kModelSpriteEntryCount ? uint32_t(At<u32_be>(table)[index]) : 0u;
}

}  // namespace

// ModelSprite::Entry (sub_8211F4C0): the kind's table entry for sprite
// `index` (0 to 8, else 0); nonzero shows the sprite. Kinds 3 to 5 share a
// table. (The sprite isn't read.)
uint32_t ModelSpriteEntry(uint32_t kind, uint32_t index) {
  const uint32_t table =
      kind - 1 < 8 ? kModelSpriteEntries[kind - 1] : kModelSpriteNoEntries;
  return EntryOf(table, index);
}

}  // namespace game

// ModelSprite::Entry: r4 the kind, r5 the index. sub_8211F4F4 is its kind 1
// case (a separate function in the generated code, reached only from it).
extern "C" REX_FUNC(sub_8211F4C0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F4C0)
  ctx.r3.u64 = game::ModelSpriteEntry(ctx.r4.u32, ctx.r5.u32);
}

extern "C" REX_FUNC(sub_8211F4F4) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F4F4)
  ctx.r3.u64 = game::ModelSpriteEntry(1, ctx.r5.u32);
}

// ModelSprite::Entry's sprite 0 case, reached only from its jump table: r11
// the kind's table.
extern "C" REX_FUNC(sub_8211F574) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F574)
  ctx.r3.u64 = game::EntryOf(ctx.r11.u32, 0);
}

// ---- The model sprites' update step ------------------------------------------------------

namespace game {
namespace {

constexpr uint32_t kSpriteInset = 0x82002C30;  // 0.15, in from the model's points
constexpr uint32_t kHalf = 0x82001BDC;  // 0.5
constexpr uint32_t kSpriteRise = 0x820029E8;  // 0.4, 0.6 and 0.7 of the car's rear-to-front
constexpr uint32_t kSpriteRiseMiddle = 0x820029EC;
constexpr uint32_t kSpriteRiseFar = 0x82002A18;
constexpr int kModelSprites = 9;

void AddLanes(Vector& v, const Vector& offset) {
  alignas(16) float f[4];
  simde_mm_store_ps(f, simde_mm_add_ps(Lanes(v), Lanes(offset)));
  v.x = f[3];
  v.y = f[2];
  v.z = f[1];
  v.w = f[0];
}

Vector Scaled3(float x, float y, float z, float scale) {
  Vector v;
  v.x = x * scale;
  v.y = y * scale;
  v.z = z * scale;
  v.w = 1.0f;
  return v;
}

Vector ModelPointOf(Guest& g, const OverlayView* view, uint32_t point) {
  Vector v;
  OverlayViewModelPoint(g, &v, view, point);
  ScalarFloats(g);
  return v;
}

}  // namespace

// CarOverlays::UpdateModelSprites (sub_82123F28): nine positions around the
// car from its model points 0, 2, 3, 6 and 7 (corners pulled in by 0.15,
// midpoints), through the body matrix (Vec4::Transform, sub_820AB518), each
// raised by 0.4, 0.6 or 0.7 of the point 0 less point 2 vector; then each
// model sprite shows its entry for the racer's kind there (ModelSprite::Show,
// ModelSpriteShow, facing positions 1 less 7, or (1, 1, 1, 0) when they
// meet) or is placed hidden. The kind (ModelSpriteKind) is 0 unless
// unknown_772 or unknown_780 is set (and, with racer flag 2, the racer is in
// the current stage), and 0 outside view slot 0 with racer flag 1.
void CarOverlaysUpdateModelSprites(Guest& g, CarOverlays* overlays) {
  guest::StackFrame frame(g.ctx, 544);
  OverlayView* view = CarOverlaysView(overlays, overlays->view_slot);
  Vector* points = At<Vector>(frame.Local(144));
  for (int k = 0; k < kModelSprites; k++) {
    points[k].w = 1.0f;
  }
  if (EffectsOff(g, view)) {
    return;
  }
  for (int k = 0; k < kModelSprites; k++) {
    SetOrigin(points[k]);
  }
  Vector p = ModelPointOf(g, view, 2);
  Vector q = ModelPointOf(g, view, 6);
  ScalarFloats(g);
  float ax = float(q.x) - float(p.x);
  float ay = float(q.y) - float(p.y);
  float az = float(q.z) - float(p.z);
  p = ModelPointOf(g, view, 2);
  q = ModelPointOf(g, view, 0);
  ScalarFloats(g);
  const float bx = float(q.x) - float(p.x);
  const float by = float(q.y) - float(p.y);
  const float bz = float(q.z) - float(p.z);
  p = ModelPointOf(g, view, 2);
  q = ModelPointOf(g, view, 3);
  ScalarFloats(g);
  float cx = float(q.x) - float(p.x);
  float cy = float(q.y) - float(p.y);
  float cz = float(q.z) - float(p.z);
  Matrix* body = At<Matrix>(frame.Local(304));
  OverlayViewBodyMatrixCopy(g, body, view);

  Vector* at = At<Vector>(frame.Local(80));
  // The point at x, y, z (floats through registers: a signaling NaN comes
  // back quiet) through the body matrix into points[k].
  auto place = [&](int k, float x, float y, float z) {
    ScalarFloats(g);
    at->x = QuietNaN(x);
    at->y = QuietNaN(y);
    at->z = QuietNaN(z);
    at->w = 1.0f;
    g.Call(sub_820AB518, &points[k], body, at);
  };
  const float inset = Constant(kSpriteInset);
  Vector m = ModelPointOf(g, view, 6);
  place(0, float(m.x) + inset, m.y, float(m.z) + inset);
  ScalarFloats(g);
  const float half = Constant(kHalf);
  ax *= half;
  ay *= half;
  az *= half;
  m = ModelPointOf(g, view, 2);
  place(1, (float(m.x) + inset) + ax, float(m.y) + ay, float(m.z) + az);
  m = ModelPointOf(g, view, 2);
  place(2, float(m.x) + inset, m.y, float(m.z) - inset);
  m = ModelPointOf(g, view, 7);
  place(6, float(m.x) - inset, m.y, float(m.z) + inset);
  m = ModelPointOf(g, view, 3);
  place(7, (float(m.x) - inset) + ax, float(m.y) + ay, float(m.z) + az);
  m = ModelPointOf(g, view, 3);
  place(8, float(m.x) - inset, m.y, float(m.z) - inset);
  ScalarFloats(g);
  cx *= half;
  cy *= half;
  cz *= half;
  m = ModelPointOf(g, view, 6);
  place(3, float(m.x) + cx, float(m.y) + cy, (float(m.z) + inset) + cz);
  m = ModelPointOf(g, view, 2);
  place(4, (float(m.x) + ax) + cx, (float(m.y) + ay) + cy, (float(m.z) + az) + cz);
  m = ModelPointOf(g, view, 2);
  place(5, float(m.x) + cx, float(m.y) + cy, (float(m.z) - inset) + cz);

  ScalarFloats(g);
  const Vector rise = Scaled3(bx, by, bz, Constant(kSpriteRise));
  const Vector rise_middle = Scaled3(bx, by, bz, Constant(kSpriteRiseMiddle));
  const Vector rise_far = Scaled3(bx, by, bz, Constant(kSpriteRiseFar));
  VectorFloats(g);
  for (const int k : {0, 2, 6, 8}) {
    AddLanes(points[k], rise);
  }
  AddLanes(points[4], rise_far);
  for (const int k : {1, 7, 3, 5}) {
    AddLanes(points[k], rise_middle);
  }
  g.ctx.fpscr.disableFlushModeUnconditional();
  Vector facing;
  facing.x = float(points[1].x) - float(points[7].x);
  facing.y = float(points[1].y) - float(points[7].y);
  facing.z = float(points[1].z) - float(points[7].z);
  facing.w = 1.0f;
  if (VectorLength(g, facing) == 0.0f) {
    facing.x = 1.0f;
    facing.y = 1.0f;
    facing.z = 1.0f;
    facing.w = 0.0f;
  }

  for (uint32_t k = 0; k < uint32_t(kModelSprites); k++) {
    ModelSprite* sprite = overlays->model_sprites[k];
    if (sprite == nullptr) {
      continue;
    }
    const int32_t id = overlays->racer_id;
    int32_t kind = CarOverlaysModelSpriteKind(id);
    const uint32_t flags = OverlayViewRacerFlags(view);
    if (overlays->unknown_772 == 0 && overlays->unknown_780 == 0) {
      kind = 0;
    } else if ((flags & kRacerFlag2) != 0 && !RacerInCurrentStage(uint32_t(id))) {
      kind = 0;
    }
    if (overlays->view_slot >= 1 && (flags & kRacerFlag1) != 0) {
      kind = 0;
    }
    if (ModelSpriteEntry(uint32_t(kind), k) != 0) {
      const int32_t car = OverlayViewCarSpriteKind(view);
      ModelSpriteShow(g, sprite, &points[k], facing, uint32_t(kind), k, id, car);
    } else {
      ModelSpritePlaceHidden(sprite, &points[k]);
    }
  }
}

}  // namespace game

// CarOverlays::UpdateModelSprites: r3 the car's overlays.
extern "C" REX_FUNC(sub_82123F28) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82123F28)
  game::CarOverlaysUpdateModelSprites(g, At<CarOverlays>(ctx.r3.u32));
}

// ---- The smoke's update step ----------------------------------------------------------------

namespace game {
namespace {

constexpr uint32_t kSlipCap = 0x820029A8;
constexpr uint32_t kSlipScale = 0x82008000;
constexpr uint32_t kSpinCap = 0x82002C18;
constexpr uint32_t kSpinScale = 0x82007FF8;
constexpr int32_t kMaxSmokeTicks = 25;

// The vector unit's lanes of the 16 bytes at the 16-byte boundary at or
// below `at`.
simde__m128 LanesAt(const void* at) { return Lanes(*At<Vector>(guest::AddressOf(at) & ~15u)); }

// `v` (aligned) plus the vector at `at`.
void AddVectorAt(Vector& v, const void* at) {
  alignas(16) float f[4];
  simde_mm_store_ps(f, simde_mm_add_ps(Lanes(v), LanesAt(at)));
  v.x = f[3];
  v.y = f[2];
  v.z = f[1];
  v.w = f[0];
}

// A slip or spin as a smoke rate: |value| at most `cap`, times `scale`; 0
// below 0 (or NaN).
float SmokeRate(double value, double cap, double scale) {
  double magnitude = std::fabs(value);
  if (magnitude > cap) {
    magnitude = cap;
  }
  const float rate = float(magnitude * scale);
  if (!(double(rate) >= 0.0)) {
    return 0.0f;
  }
  return rate;
}

// A puff's size: a draw from size x rate to rate when it's above the
// table's size, then a second draw; else the table's size (a signaling NaN
// comes back quiet).
float PuffSize(Guest& g, const f32_be& size, float rate) {
  ScalarFloats(g);
  const float first = RandomRange(double(float(double(float(size)) * double(rate))), double(rate));
  if (double(float(size)) >= double(first)) {
    return QuietNaN(size);
  }
  return RandomRange(double(float(double(float(size)) * double(rate))), double(rate));
}

}  // namespace

// CarOverlays::EmitSmoke (sub_821233C8): adds `rate` (unless 0) to the
// wheel's accumulator; once it reaches 1, emits its whole part with
// Smoke::Emit (sub_82129DE0, recompiled: r5 the frame, r7 1 for wheels 4
// and above, r8 `value`, f2 the speed; it doesn't read r4 or r6, which the
// game leaves as they came) and keeps the rest. Returns 0.
uint32_t CarOverlaysEmitSmoke(Guest& g, CarOverlays* overlays, double rate, double speed,
                              uint32_t frame, uint32_t wheel, uint32_t value) {
  Smoke* smoke = Nth(&overlays->smokes[0], wheel);
  f32_be& accumulated = Nth(&overlays->wheel_smoke[0], wheel).accumulated;
  ScalarFloats(g);
  if (rate == double(Constant(kZero))) {
    return 0;
  }
  const float sum = float(double(float(accumulated)) + rate);
  accumulated = sum;
  if (sum < 1.0f) {
    return 0;
  }
  const float whole = float(double(uint32_t(base::TruncateToInt64(double(sum)))));
  SmokeEmit(g, smoke, double(whole), speed, At<SmokePuff>(frame), wheel >= 4 ? 1u : 0u, value);
  ScalarFloats(g);
  accumulated = float(accumulated) - whole;
  return 0;
}

// CarOverlays::UpdateSmoke (sub_821255A8): the tire smoke. The rear and
// front axles' half-widths plus wheels 3 and 1 set each smoke's region;
// each wheel's smoke gets a frame (identity, at the contact point plus the
// marks' offset, raised by the ground distance; the wheel's radius after
// it) and its velocity there. A wheel on the ground smokes by its surface:
// one that takes marks by its slip, surface 8 by the larger of slip and
// spin (and counts smoke ticks, to 25), surfaces 1 and 2 by that rate too;
// while it has smoke ticks and takes marks or is off the ground, it smokes
// more and counts one down. Each puff's size is drawn (PuffSize) into the
// frame for the next wheel. (The game also sums the rates and doesn't use
// the sum.)
void CarOverlaysUpdateSmoke(Guest& g, CarOverlays* overlays) {
  guest::StackFrame frame(g.ctx, 400);
  const CarOverlaysParameters* parameters = At<CarOverlaysParameters>(overlays->parameters);
  OverlayView* view = CarOverlaysView(overlays, overlays->view_slot);
  // 1 unless the debug switch is on (the table's, which nothing then uses).
  const float scale = EffectsOff(g, view) ? float(parameters->unknown_4) : 1.0f;
  SmokeFrame* puff = At<SmokeFrame>(frame.Local(112));
  puff->matrix.right.w = 1.0f;
  puff->matrix.up.w = 1.0f;
  puff->matrix.forward.w = 1.0f;
  puff->matrix.position.w = 1.0f;
  puff->point.w = 1.0f;

  Vector* rear = At<Vector>(frame.Local(80));
  Vector* front = At<Vector>(frame.Local(96));
  const Vector* a = OverlayViewWheelContact(view, 3);
  const Vector* b = OverlayViewWheelContact(view, 2);
  ScalarFloats(g);
  const float half = Constant(kHalf);
  rear->x = (float(b->x) - float(a->x)) * half;
  rear->y = (float(b->y) - float(a->y)) * half;
  rear->z = (float(b->z) - float(a->z)) * half;
  rear->w = 1.0f;
  a = OverlayViewWheelContact(view, 1);
  b = OverlayViewWheelContact(view, 0);
  front->x = (float(b->x) - float(a->x)) * half;
  front->y = (float(b->y) - float(a->y)) * half;
  front->z = (float(b->z) - float(a->z)) * half;
  front->w = 1.0f;
  VectorFloats(g);
  AddVectorAt(*rear, OverlayViewWheelContact(view, 3));
  AddVectorAt(*front, OverlayViewWheelContact(view, 1));
  if (EffectsOff(g, view)) {
    return;
  }
  uint32_t value = 1;
  if (overlays->view_mode == 1 || overlays->view_mode == 2) {
    value = 0;
  }
  StoreIdentity(puff->matrix);
  puff->point.x = 0.0f;
  puff->point.y = 0.0f;
  puff->point.z = 0.0f;
  puff->point.w = 1.0f;
  puff->unknown_80 = 1.0f;
  Vector* at = At<Vector>(frame.Local(208));
  at->w = 1.0f;
  const Vector* offset = At<Vector>(kMarkOffset);
  // The word after the frame (SetFrame doesn't read it): the wheel's radius.
  f32_be* radius_slot = At<f32_be>(frame.Local(196));

  for (uint32_t wheel = 0; wheel < 4; wheel++) {
    const double slip =
        OverlayViewWheelSlip(g, view, wheel, double(float(parameters->smoke_slip_scale)));
    ScalarFloats(g);
    const float slip_rate = SmokeRate(slip, Constant(kSlipCap), Constant(kSlipScale));
    const double spin = OverlayViewWheelSpin(view, wheel);
    float rate = SmokeRate(spin, Constant(kSpinCap), Constant(kSpinScale));
    if (!(slip_rate < rate)) {
      rate = slip_rate;
    }
    Smoke* smoke = overlays->smokes[wheel];
    const float radius = OverlayViewWheelRadius(view, wheel);
    const Vector* contact = OverlayViewWheelContact(view, wheel);
    at->x = float(contact->x) + float(offset->x);
    at->y = float(contact->y) + float(offset->y);
    at->z = float(contact->z) + float(offset->z);
    puff->point = *at;
    const float ground = OverlayViewWheelGroundDistance(view, wheel);
    *radius_slot = QuietNaN(radius);
    puff->point.y = ground + float(puff->point.y);
    SmokeSetFrame(g, smoke, puff);
    SmokeSetRegion(smoke, rear, front, overlays->view_mode);
    u32_be& ticks = overlays->wheels[wheel].smoke_ticks;
    ScalarFloats(g);
    if (OverlayViewWheelOnGround(view, wheel) != 0) {
      float size = 0.0f;
      if (OverlayViewWheelLeavesMarks(view, wheel)) {
        const float amount = float(parameters->smoke_slip) * slip_rate;
        size = PuffSize(g, parameters->smoke_slip_size, slip_rate);
        if (slip_rate != 0.0f) {
          const double speed = OverlayViewSpeedKmh(g, view);
          ScalarFloats(g);
          CarOverlaysEmitSmoke(g, overlays, double(float(parameters->smoke_base) + amount), speed,
                               guest::AddressOf(puff), wheel, value);
        }
      } else if (OverlayViewWheelOnSurface8(view, wheel)) {
        const float amount = (float(parameters->smoke_surface8) * rate) * scale;
        size = PuffSize(g, parameters->smoke_size, rate);
        const double speed = OverlayViewSpeedKmh(g, view);
        CarOverlaysEmitSmoke(g, overlays, double(amount), speed, guest::AddressOf(puff), wheel,
                             value);
        if (int32_t(ticks) < kMaxSmokeTicks) {
          ticks = uint32_t(int32_t(ticks) + 1);
        }
      } else if (OverlayViewWheelOnSurface1Or2(view, wheel)) {
        const float amount = (float(parameters->smoke_surface1) * rate) * scale;
        size = PuffSize(g, parameters->smoke_surface1_size, rate);
        const double speed = OverlayViewSpeedKmh(g, view);
        CarOverlaysEmitSmoke(g, overlays, double(amount), speed, guest::AddressOf(puff), wheel,
                             value);
      }
      puff->unknown_80 = size;
    }
    if (int32_t(ticks) > 0 &&
        (OverlayViewWheelLeavesMarks(view, wheel) || OverlayViewWheelOnGround(view, wheel) == 0)) {
      const float size = PuffSize(g, parameters->smoke_size, rate);
      ScalarFloats(g);
      const float amount = (float(parameters->smoke_trailing) * rate) * scale;
      const double speed = OverlayViewSpeedKmh(g, view);
      const uint32_t emitted = CarOverlaysEmitSmoke(g, overlays, double(amount), speed,
                                                    guest::AddressOf(puff), wheel, value);
      puff->unknown_80 = size;
      int32_t left = int32_t(uint32_t(ticks) - emitted) - 1;
      if (left < 0) {
        left = 0;
      }
      ticks = uint32_t(left);
    }
    smoke->velocity = puff->point;
  }
}

}  // namespace game

// CarOverlays::EmitSmoke: r3 the car's overlays, f1 the rate, f2 the speed,
// r5 the frame, r6 the wheel, r8 a value.
extern "C" REX_FUNC(sub_821233C8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821233C8)
  ctx.r3.u64 = game::CarOverlaysEmitSmoke(g, At<CarOverlays>(ctx.r3.u32), ctx.f1.f64, ctx.f2.f64,
                                          ctx.r5.u32, ctx.r6.u32, ctx.r8.u32);
}

// CarOverlays::UpdateSmoke: r3 the car's overlays.
extern "C" REX_FUNC(sub_821255A8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821255A8)
  game::CarOverlaysUpdateSmoke(g, At<CarOverlays>(ctx.r3.u32));
}

// ---- CarOverlays::Record ------------------------------------------------------------------

namespace game {
namespace {

// The second overlay scene is set (split screen).
bool SplitScreen() { return At<u32_be>(*At<u32_be>(kOverlayScenes))[2] != 0; }

// View modes 1 and 2 also record camera pass 3.
bool WithPass3(const CarOverlays* overlays) {
  return overlays->view_mode == 1 || overlays->view_mode == 2;
}

}  // namespace

// CarOverlays::Record (sub_82122B18, slot 5): while the view slot's view has
// a vehicle and a model, each child records (slot 7) for its camera passes:
// in split screen 1 and 2 (the sparks, model sprites and marker skip the
// pass of their own view slot); else 0, and 3 in view modes 1 and 2 (the
// sparks only while sparks_on and the view mode is the one last recorded;
// the model sprites of view slot 0 only pass 0, and not in modes 1 and 2).
// The marker records while marker_shown. Then keeps the view mode.
void CarOverlaysRecord(Guest& g, CarOverlays* overlays) {
  const OverlayView* view = CarOverlaysView(overlays, overlays->view_slot);
  if (view->desc.vehicle == nullptr || view->desc.model == 0) {
    return;
  }
  auto record = [&](void* child, uint32_t pass) {
    g.CallVirtual(child, OverlaySlots::kRecord, pass);
  };
  auto passes = [&](void* child) {
    if (SplitScreen()) {
      record(child, 1);
      record(child, 2);
      return;
    }
    record(child, 0);
    if (WithPass3(overlays)) {
      record(child, 3);
    }
  };
  auto other_views = [&](void* child) {
    if (overlays->view_slot != 0) {
      record(child, 1);
    }
    if (overlays->view_slot != 1) {
      record(child, 2);
    }
  };
  for (int i = 0; i < 4; i++) {
    passes(overlays->trails[i]);
    passes(overlays->smokes[i]);
  }
  for (int i = 0; i < 4; i++) {
    passes(overlays->lights[i]);
    passes(overlays->particles[i]);
  }
  for (ptr<Sparks>& sparks : overlays->sparks) {
    if (SplitScreen()) {
      other_views(sparks);
      continue;
    }
    if (overlays->sparks_on != 0 && overlays->recorded_view_mode == int32_t(overlays->view_mode)) {
      record(sparks, 0);
    }
    if (WithPass3(overlays)) {
      record(sparks, 3);
    }
  }
  for (ptr<ModelSprite>& sprite : overlays->model_sprites) {
    if (SplitScreen()) {
      other_views(sprite);
    } else if (overlays->view_slot != 0) {
      record(sprite, 0);
      if (WithPass3(overlays)) {
        record(sprite, 3);
      }
    } else if (!WithPass3(overlays)) {
      record(sprite, 0);
    }
  }
  if (overlays->marker_shown != 0) {
    if (SplitScreen()) {
      other_views(overlays->marker);
    } else {
      record(overlays->marker, 0);
      if (WithPass3(overlays)) {
        record(overlays->marker, 3);
      }
    }
  }
  overlays->recorded_view_mode = int32_t(overlays->view_mode);
}

}  // namespace game

// CarOverlays::Record: r3 the car's overlays.
extern "C" REX_FUNC(sub_82122B18) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82122B18)
  game::CarOverlaysRecord(g, At<CarOverlays>(ctx.r3.u32));
}

// ---- CarOverlays::Update ------------------------------------------------------------

namespace game {

// CarOverlays::UpdateEffects (sub_82125BA0): the trails, smoke, light
// sprites, particles, sparks, model sprites and marker.
void CarOverlaysUpdateEffects(Guest& g, CarOverlays* overlays) {
  guest::StackFrame frame(g.ctx, 96);
  CarOverlaysUpdateTrails(g, overlays);
  CarOverlaysUpdateSmoke(g, overlays);
  CarOverlaysUpdateLightSprites(g, overlays);
  CarOverlaysUpdateParticlesB(g, overlays);
  CarOverlaysUpdateSparks(g, overlays);
  CarOverlaysUpdateModelSprites(g, overlays);
  CarOverlaysUpdateMarker(g, overlays);
}

// CarOverlays::Update (sub_82125C60, slot 4): follows the view slot's view
// (reset when its vehicle goes; the model looked for again when the body's
// matrix and the model's differ, or the racer or vehicle changed), updates
// the effects, then every child's Update (slot 4). The two matrices are
// copied into the original's stack frame (the model's through memcpy).
void CarOverlaysUpdate(Guest& g, CarOverlays* overlays) {
  guest::StackFrame frame(g.ctx, 272);
  OverlayView* view = CarOverlaysView(overlays, overlays->view_slot);
  const OverlayViewport* viewport = OverlayViewportEntry(overlays->viewport);
  const uint32_t scenes = *At<u32_be>(kOverlayScenes);
  const uint32_t scene = *guest::Element<u32_be>(scenes, viewport->scene);
  if (view->desc.vehicle == nullptr && overlays->vehicle != nullptr) {
    overlays->vehicle = nullptr;
    g.CallVirtual(overlays, OverlaySlots::kReset);
  }
  if (view->desc.vehicle == nullptr || view->desc.model == 0) {
    return;
  }
  Matrix* body = At<Matrix>(frame.Local(96));
  OverlayViewBodyMatrixCopy(g, body, view);
  Matrix* model = At<Matrix>(frame.Local(160));
  OverlayViewModelMatrix(g, model, view);
  bool find = std::memcmp(model, body, sizeof(Matrix)) != 0;
  if (!find) {
    find = OverlayViewRacerId(view) != int32_t(overlays->racer_id) ||
           view->desc.vehicle.address != overlays->vehicle.address;
  }
  if (find) {
    CarOverlaysFindModel(g, overlays);
    overlays->vehicle = view->desc.vehicle;
  }
  overlays->racer_id = OverlayViewRacerId(view);
  overlays->view_mode = At<OverlayScene>(scene)->unknown_1860;
  const int32_t mode = int32_t(overlays->unknown_132[1]);
  if (mode == 0 || mode == 3) {
    CarOverlaysUpdateEffects(g, overlays);
  }
  auto update = [&](void* child) { g.CallVirtual(child, OverlaySlots::kUpdate); };
  for (int i = 0; i < 4; i++) {
    update(overlays->trails[i]);
    update(overlays->smokes[i]);
  }
  for (int i = 0; i < 4; i++) {
    update(overlays->lights[i]);
    update(overlays->particles[i]);
  }
  for (ptr<Sparks>& sparks : overlays->sparks) {
    update(sparks);
  }
  for (ptr<ModelSprite>& sprite : overlays->model_sprites) {
    update(sprite);
  }
  update(overlays->marker);
}

}  // namespace game

// CarOverlays::UpdateEffects and Update: r3 the overlays.
extern "C" REX_FUNC(sub_82125BA0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82125BA0)
  game::CarOverlaysUpdateEffects(g, At<CarOverlays>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82125C60) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82125C60)
  game::CarOverlaysUpdate(g, At<CarOverlays>(ctx.r3.u32));
}

// ---- RaceOverlays::Bind ---------------------------------------------------------------

namespace game {
namespace {

void ClearViewDesc(ViewDesc* desc) {
  desc->vehicle = nullptr;
  desc->model = 0;
}

// CarOverlays::NewView, then OverlayView::Set on the view it made.
void BindView(Guest& g, CarOverlays* overlays, int32_t slot, const ViewDesc* desc) {
  CarOverlaysNewView(g, overlays, slot);
  CarOverlaysView(overlays, slot)->desc = *desc;
}

// The overlay scenes' table.
const u32_be* OverlayScenes() { return At<u32_be>(*At<u32_be>(kOverlayScenes)); }

int32_t RacerCount() { return int32_t(Race()->racers.unknown_444768[0]); }

// The race data's words that go to every car's overlays (+4, +28, +32).
void SetRaceWords(CarOverlaysDesc* desc) {
  const u32_be* race = At<u32_be>(*At<u32_be>(kRaceDataPointer));
  desc->unknown_16[0] = race[1];
  desc->unknown_16[1] = race[7];
  desc->unknown_16[2] = race[8];
}

}  // namespace

// RaceOverlays::Bind (sub_8215C230): the views (each car's overlays see
// vehicle 0 in slot 0, vehicle 1 in slot 1 and their own vehicle in theirs,
// with the first scene model of type 2 for vehicle 0, and the second for
// vehicle 1 when a second overlay scene is set), then each car's Init (slot
// 6) with its description. The view and description records are built in
// the original's stack frame; a word the game leaves unwritten (the second
// player's view's viewport when list entry 1 is empty) keeps what the stack
// held.
void RaceOverlaysBind(Guest& g, ptr<CarOverlays>* list) {
  RaceOverlaysFreeViews(g, list);
  RaceOverlaysShareTextures(list);
  guest::StackFrame frame(g.ctx, 272);
  ViewDesc* view = At<ViewDesc>(frame.Local(80));
  ViewDesc* player0 = At<ViewDesc>(frame.Local(96));
  ViewDesc* player1 = At<ViewDesc>(frame.Local(112));
  ClearViewDesc(view);
  ClearViewDesc(player0);
  ClearViewDesc(player1);
  view->vehicle = VehicleGet(0);
  const uint32_t model0 = FindSceneModel(g, 2, 0);
  view->model = model0;
  player0->vehicle = view->vehicle;
  player0->model = model0;
  view->viewport = OverlayScenes()[0];
  player0->viewport = view->viewport;
  BindView(g, list[0], 0, view);

  if (RacerCount() > 1) {
    const u32_be* scenes = OverlayScenes();
    if (scenes[2] != 0) {
      view->viewport = scenes[1];
      view->model = FindSceneModel(g, 2, 1);
    } else {
      view->model = 0;
      view->viewport = scenes[0];
    }
    if (list[1] != nullptr) {
      view->vehicle = VehicleGet(1);
      *player1 = *view;
      BindView(g, list[1], 1, view);
      BindView(g, list[0], 1, player1);
      BindView(g, list[1], 0, player0);
    }
    for (uint32_t i = 2; i < RaceOverlaysMachine::kOverlays; i++) {
      if (list[i] == nullptr) {
        continue;
      }
      view->vehicle = VehicleGet(i);
      view->model = 0;
      const int32_t slot = RaceOverlaysSlotOf(i);
      BindView(g, list[i], slot, view);
      BindView(g, list[i], 0, player0);
      BindView(g, list[i], 1, player1);
    }
  }

  CarOverlaysDesc* main = At<CarOverlaysDesc>(frame.Local(128));
  CarOverlaysDesc* other = At<CarOverlaysDesc>(frame.Local(160));
  main->viewport = 0;
  main->viewport_words = 2;
  main->view_slot = 0;
  main->unknown_8 = 0;
  SetRaceWords(main);
  if (RacerCount() > 1) {
    SetRaceWords(other);
    other->unknown_8 = 0;
    if (OverlayScenes()[2] != 0) {
      main->viewport = 2;
      other->viewport = 3;
      other->view_slot = 1;
      other->viewport_words = 3;
      g.CallVirtual(list[1].get(), OverlaySlots::kInit, other);
      other->unknown_8 = 0;
      SetRaceWords(other);
      for (uint32_t i = 2; i < RaceOverlaysMachine::kOverlays; i++) {
        if (list[i] != nullptr) {
          other->view_slot = RaceOverlaysSlotOf(i);
          g.CallVirtual(list[i].get(), OverlaySlots::kInit, other);
        }
      }
    } else {
      other->viewport = 0;
      other->viewport_words = 2;
      for (uint32_t i = 1; i < RaceOverlaysMachine::kOverlays; i++) {
        if (list[i] != nullptr) {
          other->view_slot = RaceOverlaysSlotOf(i);
          g.CallVirtual(list[i].get(), OverlaySlots::kInit, other);
        }
      }
    }
  }
  g.CallVirtual(list[0].get(), OverlaySlots::kInit, main);
}

}  // namespace game

// RaceOverlays::Bind: r3 the list.
extern "C" REX_FUNC(sub_8215C230) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8215C230)
  game::RaceOverlaysBind(g, OverlayList(ctx.r3.u32));
}

// Trail::Update: r3 the trail.
extern "C" REX_FUNC(sub_82128D48) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82128D48)
  game::TrailUpdate(At<Trail>(ctx.r3.u32));
}

namespace game {
namespace {

constexpr uint32_t kOne = 0x82000A20;  // 1.0
constexpr uint32_t kSparkSlowSpeed = 0x82002520;  // 20 km/h
constexpr uint32_t kSparkRestDistance = 0x82001BDC;  // 0.5
constexpr uint32_t kSparkStreakLengthLow = 0x820021A8;  // 2.0
constexpr uint32_t kSparkStreakLengthHigh = 0x820021A4;  // 3.0
constexpr uint32_t kSparkLift = 0x820021C8;  // 0.2
constexpr uint32_t kSparkDrop = 0x820029E0;  // -0.2
constexpr uint32_t kSparkSpeed = 0x82002C2C;  // 0.03 a tick
constexpr uint32_t kSparkSpeedBack = 0x82008720;  // -0.03
constexpr uint32_t kSparkStreakFall = 0x8200871C;  // -0.05
constexpr uint32_t kSparkFall = 0x82008718;  // -0.04
constexpr uint32_t kSparkSpreadScale = 0x820029BC;  // 1/600 a km/h
constexpr uint32_t kSparkSpreadMax = 0x82002C34;  // 0.35
constexpr int32_t kStreakBoostChance = 20;  // One streak in 20 starts faster.

// The vector at `to` plus the one at `from` into `to`, on the vector unit
// (both at their 16-byte boundaries).
void AddAligned(Guest& g, Vector* to, const Vector* from) {
  Vector* aligned_to = At<Vector>(guest::AddressOf(to) & ~15u);
  const Vector* aligned_from = At<Vector>(guest::AddressOf(from) & ~15u);
  g.ctx.fpscr.enableFlushMode();
  alignas(16) float f[4];
  simde_mm_store_ps(f, simde_mm_add_ps(Lanes(*aligned_to), Lanes(*aligned_from)));
  aligned_to->x = f[3];
  aligned_to->y = f[2];
  aligned_to->z = f[1];
  aligned_to->w = f[0];
}

// a less b in x, y and z, w 1.0 (the vector the length is taken of).
Vector Less(const Vector& a, const Vector& b) {
  Vector out;
  out.x = float(a.x) - float(b.x);
  out.y = float(a.y) - float(b.y);
  out.z = float(a.z) - float(b.z);
  out.w = Constant(kOne);
  return out;
}

// The spark's color: white, orange or yellow, and its alpha.
void SetSparkColor(Spark& spark, int32_t pick) {
  const uint32_t alpha = uint32_t(TruncateToInt32(double(float(spark.alpha))));
  switch (pick) {
    case 0:
      spark.flags[3] = alpha;
      spark.flags[2] = 200;
      spark.flags[1] = 200;
      spark.flags[0] = 200;
      break;
    case 1:
    case 3:
      spark.flags[1] = 200;
      spark.flags[0] = 255;
      spark.flags[2] = 200;
      spark.flags[3] = alpha;
      break;
    case 2:
    case 4:
      spark.flags[3] = alpha;
      spark.flags[2] = 255;
      spark.flags[1] = 255;
      spark.flags[0] = 255;
      break;
    default:
      break;
  }
}

void SetTrail(Spark& spark) {
  spark.trail.x = float(spark.position.x) - float(spark.tail.x);
  spark.trail.y = float(spark.position.y) - float(spark.tail.y);
  spark.trail.z = float(spark.position.z) - float(spark.tail.z);
}

}  // namespace

// Sparks::Emit (sub_8212C760): one spark at `point` when there's room: its
// size, alpha, life, streak length, kind and color drawn at random, then
// its start and velocity. Sparks fly away from `at` (the car's body),
// slightly up or down. A streak starts at the point itself; below 20 km/h
// and away from the last contact point a spark always flies. Returns
// whether it added one.
bool SparksEmit(Guest& g, Sparks* sparks, const Vector* point, double speed, const Vector& at) {
  // The game spills the by-value `at` into its caller's parameter area.
  *At<Vector>(g.ctx.r1.u32 + 48) = at;
  ScalarFloats(g);
  const EffectParameters* table = At<EffectParameters>(sparks->table);
  if (!(sparks->capacity > sparks->count)) {
    return false;
  }
  SparkSlot& slot = Nth(sparks->sparks, uint32_t(int32_t(sparks->tail)));
  Spark& spark = slot.spark;
  const float half = Constant(kSparkRestDistance);
  spark.size = RandomRange(double(float(double(float(table->size)) * double(half))),
                           double(float(table->size)));
  spark.alpha = table->alpha;
  spark.active = 1;
  slot.unknown_132 = 0;
  spark.life = table->life;
  slot.streak_length = RandomRange(double(Constant(kSparkStreakLengthLow)),
                                   double(Constant(kSparkStreakLengthHigh)));
  int32_t kind = Random() % 3;
  slot.kind = uint32_t(kind);
  if (kind > 1) {
    slot.kind = kSparkStreak;
  }

  bool flies = false;
  if (speed < double(Constant(kSparkSlowSpeed))) {
    const Vector from_last = Less(sparks->jitter[0], *point);
    flies = VectorLength(g, from_last) > half;
  }
  if (flies) {
    slot.kind = kSparkFlying;
  }
  SetSparkColor(spark, Random() % 5);

  ScalarFloats(g);
  const float at_x = at.x;
  const float at_z = at.z;
  const float to_x = float(sparks->position.x) - at_x;
  const float to_z = float(sparks->position.z) - at_z;
  const float zero = Constant(kZero);
  if (slot.kind != kSparkFlying) {
    spark.tail = *point;
    spark.position.x = point->x;
    spark.position.y = point->y;
    spark.position.z = point->z;
    if (slot.kind != kSparkStreak) {
      spark.position.w = point->w;
    }
  } else {
    // A flying spark starts between the point and where the body moved to.
    const float dx = RandomRange(double(zero), double(to_x));
    const float dy = RandomRange(double(Constant(kSparkDrop)), double(Constant(kSparkLift)));
    const float dz = RandomRange(double(zero), double(to_z));
    spark.tail = *point;
    spark.position.x = float(point->x) + dx;
    spark.position.y = dy + float(point->y);
    spark.position.z = float(point->z) + dz;
  }
  SetTrail(spark);

  const float away_x = at_x - float(point->x);
  const float away_z = at_z - float(point->z);
  const float forward = Constant(kSparkSpeed);
  const float back = Constant(kSparkSpeedBack);
  const float speed_x = away_x < zero ? back : forward;
  const float speed_z = away_z < zero ? back : forward;
  if (slot.kind == kSparkFlying) {
    float speed_y = forward;
    if (float(spark.position.y) < float(point->y)) {
      speed_y = Constant(kSparkFall);
    }
    const float vz = RandomRange(double(zero), double(speed_z));
    const float vy = RandomRange(double(zero), double(speed_y));
    const float vx = RandomRange(double(zero), double(speed_x));
    spark.velocity = Vector{vx, vy, vz, zero};
  } else if (slot.kind == kSparkStreak) {
    const float vz = RandomRange(double(zero), double(speed_z));
    const float vy = RandomRange(double(Constant(kSparkStreakFall)), double(forward));
    const float vx = RandomRange(double(zero), double(speed_x));
    spark.velocity = Vector{vx, vy, vz, zero};
    if (Random() % kStreakBoostChance == 0) {
      spark.velocity.x = float(spark.velocity.x) + speed_x;
      spark.velocity.y = float(spark.velocity.y) + forward;
      spark.velocity.z = float(spark.velocity.z) + speed_z;
    }
  }
  sparks->tail = NextIndex(sparks->tail, sparks->capacity);
  sparks->count = int32_t(uint32_t(int32_t(sparks->count)) + 1u);
  return true;
}

// Sparks::Update (sub_8212CBF8): each spark's life counted down (the
// oldest dropped once it's out), its alpha faded over the table's last
// ticks up to the table's, its trail set and its velocity added.
void SparksUpdate(Guest& g, Sparks* sparks) {
  const EffectParameters* table = At<EffectParameters>(sparks->table);
  if (sparks->count == 0) {
    return;
  }
  int32_t index = sparks->head;
  int32_t left = sparks->count;
  if (left <= 0) {
    return;
  }
  ScalarFloats(g);
  const float one = Constant(kOne);
  const float zero = Constant(kZero);
  do {
    Spark& spark = Nth(sparks->sparks, uint32_t(index)).spark;
    spark.life = int32_t(uint32_t(int32_t(spark.life)) - 1u);
    if (spark.life < 0) {
      spark.life = 0;
    }
    if (spark.life <= 0) {
      spark.active = 0;
      const int32_t head = NextIndex(sparks->head, sparks->capacity);
      const int32_t count = int32_t(uint32_t(int32_t(sparks->count)) - 1u);
      sparks->head = head;
      sparks->count = count;
    }
    const uint32_t fade_ticks = table->fade_ticks;
    float alpha = QuietNaN(table->alpha);  // Held across the branch: comes back quiet.
    const int32_t life = spark.life;
    if (fade_ticks > uint32_t(life)) {
      alpha = one / float(double(fade_ticks)) * float(double(life)) * float(table->alpha);
    }
    spark.alpha = alpha;
    if (alpha < zero) {
      spark.alpha = zero;
    }
    if (float(table->alpha) < float(spark.alpha)) {
      spark.alpha = table->alpha;
    }
    spark.flags[3] = uint32_t(TruncateToInt32(double(float(spark.alpha))));
    SetTrail(spark);
    spark.position.x = float(spark.position.x) + float(spark.velocity.x);
    spark.position.y = float(spark.position.y) + float(spark.velocity.y);
    spark.position.z = float(spark.position.z) + float(spark.velocity.z);
    index = NextIndex(index, sparks->capacity);
  } while (--left > 0);
}

// Sparks::UpdateStreak (sub_8212D4A0): the contact point kept (as the
// first jitter point and the position), the spread set from the speed and
// 30 jitter offsets drawn within it. Streaks follow the point while
// touching until they grow past their length, then let go; loose sparks'
// tails move with their velocity.
void SparksUpdateStreak(Guest& g, Sparks* sparks, const Vector* point, uint32_t touching,
                        double speed) {
  ScalarFloats(g);
  float spread = float(speed * double(Constant(kSparkSpreadScale)));
  sparks->touching = touching;
  const int32_t head = sparks->head;
  sparks->jitter[0] = *point;
  const float spread_max = Constant(kSparkSpreadMax);
  sparks->position = *point;
  if (spread > spread_max) {
    spread = spread_max;
  }
  sparks->spread = spread;
  for (int i = 1; i < Sparks::kJitter; i++) {
    Vector& offset = sparks->jitter[i];
    offset.x = RandomRange(-double(float(sparks->spread)), double(float(sparks->spread)));
    offset.y = RandomRange(-double(float(sparks->spread)), double(float(sparks->spread)));
    offset.z = RandomRange(-double(float(sparks->spread)), double(float(sparks->spread)));
  }

  SparkSlot* slot = &Nth(sparks->sparks, uint32_t(head));
  for (int32_t i = 0; i < sparks->count; i++) {
    Spark& spark = slot->spark;
    if (slot->kind == kSparkLoose) {
      AddAligned(g, &spark.tail, &spark.velocity);
    }
    if (slot->kind == kSparkStreak) {
      if (sparks->touching != 0) {
        ScalarFloats(g);
        const Vector length = Less(spark.position, spark.tail);
        if (float(slot->streak_length) > VectorLength(g, length)) {
          spark.tail = *point;
        } else {
          slot->kind = kSparkLoose;
        }
        spark.trail.x = float(spark.tail.x) - float(spark.position.x);
        spark.trail.y = float(spark.tail.y) - float(spark.position.y);
        spark.trail.z = float(spark.tail.z) - float(spark.position.z);
      } else {
        AddAligned(g, &spark.tail, &spark.velocity);
      }
    }
    SparkSlot* last = &Nth(sparks->sparks, uint32_t(int32_t(sparks->capacity) - 1));
    slot = slot == last ? &sparks->sparks[0] : slot + 1;
  }
}

}  // namespace game

// Sparks::Emit: r3 the sparks, r4 the point, f1 the speed, r6 and r7 where
// the body is (by value). r3 1 when a spark was added.
extern "C" REX_FUNC(sub_8212C760) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212C760)
  game::Vector at;
  reinterpret_cast<uint64_t*>(&at)[0] = __builtin_bswap64(ctx.r6.u64);
  reinterpret_cast<uint64_t*>(&at)[1] = __builtin_bswap64(ctx.r7.u64);
  ctx.r3.u64 = game::SparksEmit(g, At<Sparks>(ctx.r3.u32), At<Vector>(ctx.r4.u32), ctx.f1.f64, at)
                   ? 1
                   : 0;
}

// Sparks::Update: r3 the sparks.
extern "C" REX_FUNC(sub_8212CBF8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212CBF8)
  game::SparksUpdate(g, At<Sparks>(ctx.r3.u32));
}

// Sparks::UpdateStreak: r3 the sparks, r4 the contact point, r5 1 while
// touching, f1 the speed.
extern "C" REX_FUNC(sub_8212D4A0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212D4A0)
  game::SparksUpdateStreak(g, At<Sparks>(ctx.r3.u32), At<Vector>(ctx.r4.u32), ctx.r5.u32,
                           ctx.f1.f64);
}

namespace game {
namespace {

constexpr uint32_t kPi = 0x82002200;
constexpr uint32_t kMinusPi = 0x8200299C;
constexpr uint32_t kParticleStrengthScale = 0x820084D0;  // 1/150 a unit of strength
constexpr uint32_t kParticleSpeedBase = 0x82002A18;  // 0.7
constexpr uint32_t kParticleSpeedMax = 0x82002A0C;  // 0.95
constexpr uint32_t kSmokeSizeJitter = 0x82002C30;  // 0.15
constexpr uint32_t kSmokeRadiusScale = 0x820021A8;  // 2.0
constexpr uint32_t kSmokeGrowthHigh = 0x820029AC;  // 1.2
constexpr uint32_t kSmokeGrowthPerSpeed = 0x820029BC;  // 1/600 a km/h
constexpr uint32_t kSmokeDriftPerSpeed = 0x82008688;  // 1/30000 a km/h
constexpr uint32_t kSmokeDriftBase = 0x820021EC;  // 0.01
constexpr uint32_t kSmokeCountPerSpeed = 0x820029C4;  // 1/30 a km/h
constexpr uint32_t kSmokeSpreadPerSpeed = 0x82008684;  // 1/300 a km/h
constexpr int32_t kSmokeParticlesMin = 2;
constexpr int32_t kSmokeParticlesMax = 10;
constexpr int32_t kSmokeParticlesApart = 5;  // Puffs more than two ticks apart keep five.

// cos and sin (sub_8258E218, sub_8258E140): the C runtime's, recompiled.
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

// The vector at `to` less the one at `from` into `to`, on the vector unit
// (both at their 16-byte boundaries).
void SubtractAligned(Guest& g, Vector* to, const Vector* from) {
  Vector* aligned_to = At<Vector>(guest::AddressOf(to) & ~15u);
  const Vector* aligned_from = At<Vector>(guest::AddressOf(from) & ~15u);
  g.ctx.fpscr.enableFlushMode();
  alignas(16) float f[4];
  simde_mm_store_ps(f, simde_mm_sub_ps(Lanes(*aligned_to), Lanes(*aligned_from)));
  aligned_to->x = f[3];
  aligned_to->y = f[2];
  aligned_to->z = f[1];
  aligned_to->w = f[0];
}

// SpriteState::unknown_112 as ParticlesB keeps it: the largest alpha.
f32_be& SlotMaxAlpha(SpriteState& state) { return *reinterpret_cast<f32_be*>(&state.unknown_112); }

// The alpha faded over the table's last ticks: the largest alpha x the ticks
// left / fade_ticks, between 0 and the largest.
template <typename Alpha>
void FadeAlpha(Alpha& alpha, const EffectParameters* table, int32_t life, float max_alpha) {
  const float one = Constant(kOne);
  const float zero = Constant(kZero);
  const uint32_t fade_ticks = table->fade_ticks;
  if (fade_ticks > uint32_t(life)) {
    alpha = one / float(double(fade_ticks)) * float(double(life)) * max_alpha;
  } else {
    alpha = max_alpha;
  }
  if (float(alpha) < zero) {
    alpha = zero;
  }
  if (max_alpha < float(alpha)) {
    alpha = max_alpha;
  }
}

// A life counted down to no less than 0.
void CountDown(i32_be& life) {
  life = int32_t(uint32_t(int32_t(life)) - 1u);
  if (life < 0) {
    life = 0;
  }
}

}  // namespace

// ParticlesB::Emit (sub_8212AF10): a slot at `point` when there's room: the
// table's life and size, its alpha the table's x strength / 150, a gray
// color; its direction is the point less the position. Its particle starts
// within 0.1 of the point (x and z) less that direction, moving along it.
// Returns whether it added one.
bool ParticlesBEmit(Guest& g, ParticlesB* particles, const Vector* point, double strength) {
  const EffectParameters* table = At<EffectParameters>(particles->table);
  if (!(particles->capacity > particles->count)) {
    return false;
  }
  ParticleSlot& slot = Nth(particles->slots, uint32_t(int32_t(particles->tail)));
  SpriteState& state = slot.state;
  ScalarFloats(g);
  const float scale = float(strength * double(Constant(kParticleStrengthScale)));
  state.unknown_96 = 1;
  state.unknown_108 = uint32_t(int32_t(table->life));
  state.unknown_100 = table->size;
  state.points[3] = *point;
  state.points[4] = particles->position;
  const float alpha = scale * float(table->alpha);
  SlotMaxAlpha(state) = alpha;
  state.unknown_104 = alpha;
  state.flags[0] = 200;
  state.flags[1] = 200;
  state.flags[2] = 200;
  state.flags[3] = uint32_t(TruncateToInt32(double(alpha)));
  const Vector& at = state.points[3];
  particles->direction = Less(at, state.points[4]);
  state.unknown_116 = 1;
  const float half = Constant(kSparkRestDistance);
  for (int32_t i = 0; i < int32_t(state.unknown_116); i++) {
    Particle& particle = Nth(&slot.particle, uint32_t(i));
    const float angle = RandomRange(double(Constant(kMinusPi)), double(Constant(kPi)));
    const float radius = RandomRange(double(Constant(kSparkDrop)), double(Constant(kSparkLift)));
    const float x = float(float(Cosine(g, angle)) * radius) * half;
    const float sine = float(Sine(g, angle));
    ScalarFloats(g);
    particle.position.x = x + float(at.x);
    particle.position.y = at.y;
    particle.position.z = float(at.z) + float(sine * radius) * half;
    SubtractAligned(g, &particle.position, &particles->direction);
    ScalarFloats(g);
    particle.velocity = particles->direction;
    particle.unknown_32 = uint32_t(Random() % 3);
    particle.unknown_36 = uint32_t(Random() % 4);
  }
  particles->tail = NextIndex(particles->tail, particles->capacity);
  particles->count = int32_t(uint32_t(int32_t(particles->count)) + 1u);
  return true;
}

// ParticlesB::Update (sub_8212B1B0): the oldest slot dropped once its life
// is out; each slot's life counted down, its size grown by half over its
// life and its alpha faded; each particle moves along the direction at 0.7
// + size x the direction's length (at most 0.95).
void ParticlesBUpdate(Guest& g, ParticlesB* particles) {
  const EffectParameters* table = At<EffectParameters>(particles->table);
  if (particles->count == 0) {
    return;
  }
  int32_t index = particles->head;
  int32_t left = particles->count;
  ParticleSlot* slot = &Nth(particles->slots, uint32_t(index));
  if (int32_t(slot->state.unknown_108) <= 0) {
    ParticleSlotReset(slot);
    const int32_t count = int32_t(uint32_t(int32_t(particles->count)) - 1u);
    const int32_t head = NextIndex(particles->head, particles->capacity);
    particles->count = count;
    particles->head = head;
    left = count;
    index = head;
    if (count != 0) {
      slot = &Nth(particles->slots, uint32_t(index));
    }
  }
  if (left <= 0) {
    return;
  }
  ScalarFloats(g);
  const float speed_max = Constant(kParticleSpeedMax);
  const float speed_base = Constant(kParticleSpeedBase);
  do {
    SpriteState& state = slot->state;
    i32_be& life = *reinterpret_cast<i32_be*>(&state.unknown_108);
    CountDown(life);
    const uint32_t table_life = uint32_t(int32_t(table->life));
    const float elapsed = float(double(table_life - uint32_t(int32_t(life))));
    const float twice = float(double(table_life << 1));
    state.unknown_100 = elapsed / twice + float(table->size);
    const float max_alpha = SlotMaxAlpha(state);
    FadeAlpha(state.unknown_104, table, life, max_alpha);
    state.flags[3] = uint32_t(TruncateToInt32(double(float(state.unknown_104))));
    for (int32_t i = 0; i < int32_t(state.unknown_116); i++) {
      Particle& particle = Nth(&slot->particle, uint32_t(i));
      const Vector* direction = At<Vector>(guest::AddressOf(&particles->direction) & ~15u);
      const float length = VectorLength(g, *direction);
      float speed = float(std::fma(double(float(table->size)), double(length), double(speed_base)));
      if (speed > speed_max) {
        speed = speed_max;
      }
      particle.velocity.x = float(particles->direction.x) * speed;
      particle.velocity.y = float(particles->direction.y) * speed;
      particle.velocity.z = float(particles->direction.z) * speed;
      particle.velocity.w = Constant(kOne);
      particle.position.x = float(particle.velocity.x) + float(particle.position.x);
      particle.position.y = float(particle.velocity.y) + float(particle.position.y);
      particle.position.z = float(particle.velocity.z) + float(particle.position.z);
    }
    index = NextIndex(index, particles->capacity);
    slot = &Nth(particles->slots, uint32_t(index));
  } while (--left > 0);
}

// Smoke::Emit (sub_82129DE0): a puff of `amount` when there's room: at the
// frame's point, its size the wheel's radius x 2 plus up to 0.15, growing
// faster with speed. Its particles (speed / 30 of them, 2 to 10) spread
// along the way back to the smoke's velocity word (`along_muffler`: the
// smoke's two muffler points instead) or, when the last puff is more than
// two ticks older, sit at the point (five of them), all drifting the same
// way. Returns whether it added one.
bool SmokeEmit(Guest& g, Smoke* smoke, double amount, double speed, const SmokePuff* puff,
               uint32_t along_muffler, uint32_t value) {
  const EffectParameters* table = At<EffectParameters>(smoke->table);
  if (!(smoke->capacity > smoke->count)) {
    return false;
  }
  const int32_t tail = smoke->tail;
  SmokeEmitter& emitter = Nth(smoke->emitters, uint32_t(tail));
  const SmokeEmitter* previous;
  if (&emitter == &smoke->emitters[0]) {
    previous = &Nth(smoke->emitters, uint32_t(int32_t(smoke->capacity) - 1));
  } else {
    // The index modulo the capacity (a capacity of 0 leaves it).
    const int32_t before = int32_t(uint32_t(tail) - 1u);
    const int32_t capacity = smoke->capacity;
    const int32_t whole = base::Divide(before, capacity);
    previous = &Nth(smoke->emitters, uint32_t(before) - uint32_t(whole) * uint32_t(capacity));
  }
  ScalarFloats(g);
  emitter.amount = float(amount);
  emitter.unknown_96 = value;
  emitter.alpha = table->alpha;
  emitter.max_alpha = table->alpha;
  const float zero = Constant(kZero);
  const float one = Constant(kOne);
  emitter.life = table->life;
  const float jitter = RandomRange(double(zero), double(Constant(kSmokeSizeJitter)));
  const float size = float(std::fma(double(float(puff->radius)),
                                    double(Constant(kSmokeRadiusScale)), double(jitter)));
  emitter.size = size;
  emitter.start_size = size;
  const float growth = RandomRange(double(one), double(Constant(kSmokeGrowthHigh)));
  emitter.growth = float(std::fma(speed, double(Constant(kSmokeGrowthPerSpeed)), double(growth)));
  Vector& start = emitter.points_0[3];
  Vector& back = emitter.points_0[4];
  start = puff->frame.point;
  back = smoke->velocity;
  emitter.flags[0] = 255;
  const uint32_t alpha = uint32_t(TruncateToInt32(double(float(emitter.alpha))));
  emitter.flags[1] = 255;
  emitter.flags[2] = 255;
  emitter.flags[3] = alpha;

  // The way the puff drifts: along the muffler or the start less the back,
  // scaled by a small draw, plus up to (drift, 0, drift) either way.
  float way_x, way_y, way_z;
  if (along_muffler != 0) {
    way_x = float(smoke->unknown_32576.x) - float(smoke->unknown_32560.x);
    way_y = float(smoke->unknown_32576.y) - float(smoke->unknown_32560.y);
    way_z = float(smoke->unknown_32576.z) - float(smoke->unknown_32560.z);
  } else {
    way_x = float(start.x) - float(back.x);
    way_y = float(start.y) - float(back.y);
    way_z = float(start.z) - float(back.z);
  }
  const float drift_draw =
      RandomRange(double(zero), double(float(speed * double(Constant(kSmokeDriftPerSpeed)))));
  const float drift = drift_draw + Constant(kSmokeDriftBase);
  const float scale = RandomRange(double(zero), double(Constant(kSparkSpeed)));
  const Vector way{way_x * scale, way_y * scale, way_z * scale, one};
  const float drift_z = RandomRange(-double(drift), double(drift));
  const float drift_x = RandomRange(-double(drift), double(drift));
  const float count_from_speed = float(speed * double(Constant(kSmokeCountPerSpeed)));
  g.ctx.fpscr.enableFlushMode();
  alignas(16) float f[4];
  simde_mm_store_ps(f, simde_mm_add_ps(Lanes(way), Lanes(Vector{drift_x, zero, drift_z, one})));
  const Vector velocity{f[3], f[2], f[1], f[0]};
  ScalarFloats(g);

  int32_t count = TruncateToInt32(double(count_from_speed));
  if (count < kSmokeParticlesMin) {
    count = kSmokeParticlesMin;
  } else if (count > kSmokeParticlesMax) {
    count = kSmokeParticlesMax;
  }
  emitter.particle_count = count;
  const float spread_from_speed = float(speed * double(Constant(kSmokeSpreadPerSpeed)));
  for (int32_t i = 0; i < emitter.particle_count; i++) {
    const float spread = spread_from_speed > one ? one : spread_from_speed;
    const int32_t particles = emitter.particle_count;
    const float step_x = float(back.x) - float(start.x);
    const float step_z = float(back.z) - float(start.z);
    const float step_y = float(back.y) - float(start.y);
    const float part = one / float(double(particles));
    const float along_x = step_x * part;
    const float along_y = step_y * part;
    const float along_z = step_z * part;
    const float angle = RandomRange(double(Constant(kMinusPi)), double(Constant(kPi)));
    // The game draws an offset's angle and radius and doesn't use them.
    RandomRange(-double(spread), double(spread));
    Cosine(g, angle);
    Sine(g, angle);
    ScalarFloats(g);
    Particle& particle = Nth(emitter.particles, uint32_t(i));
    particle.velocity = velocity;
    particle.unknown_32 = uint32_t(Random() % 3);
    const int32_t pick = Random();
    particle.visible = 1;
    particle.unknown_36 = uint32_t(pick % 4);
    if (int32_t(uint32_t(int32_t(emitter.life)) - uint32_t(int32_t(previous->life))) > 2) {
      particle.position = start;
      if (uint32_t(i) >= uint32_t(kSmokeParticlesApart)) {
        emitter.particle_count = kSmokeParticlesApart;
        break;
      }
    } else {
      const float n = float(double(i));
      particle.position.x = along_x * n + float(start.x);
      particle.position.y = float(start.y) + along_y * n;
      particle.position.z = float(start.z) + along_z * n;
    }
  }
  smoke->tail = NextIndex(smoke->tail, smoke->capacity);
  smoke->count = int32_t(uint32_t(int32_t(smoke->count)) + 1u);
  return true;
}

// Smoke::Update (sub_8212A508): the oldest puff dropped once its life is
// out; each puff's life counted down, its size grown and its alpha faded;
// its particles move and are hidden inside the smoke's region (region kind
// 1).
void SmokeUpdate(Guest& g, Smoke* smoke) {
  const EffectParameters* table = At<EffectParameters>(smoke->table);
  if (smoke->count == 0) {
    return;
  }
  int32_t index = smoke->head;
  int32_t left = smoke->count;
  SmokeEmitter* emitter = &Nth(smoke->emitters, uint32_t(index));
  if (emitter->life <= 0) {
    SmokeEmitterReset(emitter);
    const int32_t head = NextIndex(smoke->head, smoke->capacity);
    const int32_t count = int32_t(uint32_t(int32_t(smoke->count)) - 1u);
    smoke->count = count;
    smoke->head = head;
    left = count;
    index = head;
    if (count != 0) {
      emitter = &Nth(smoke->emitters, uint32_t(index));
    }
  }
  if (left <= 0) {
    return;
  }
  ScalarFloats(g);
  do {
    CountDown(emitter->life);
    const int32_t life = emitter->life;
    const uint32_t table_life = uint32_t(int32_t(table->life));
    if (table_life - uint32_t(life) > 1u) {
      emitter->unknown_96 = 1;
    }
    const float start_size = emitter->start_size;
    const float grown = float(emitter->growth) * start_size *
                        float(double(table_life - uint32_t(life))) / float(double(table_life));
    emitter->size = grown + start_size;
    FadeAlpha(emitter->alpha, table, life, emitter->max_alpha);
    emitter->flags[3] = uint32_t(TruncateToInt32(double(float(emitter->alpha))));
    for (int32_t i = 0; i < emitter->particle_count; i++) {
      Particle& particle = Nth(emitter->particles, uint32_t(i));
      particle.position.x = float(particle.velocity.x) + float(particle.position.x);
      particle.position.y = float(particle.velocity.y) + float(particle.position.y);
      particle.position.z = float(particle.velocity.z) + float(particle.position.z);
      particle.visible = 1;
      if (smoke->region_kind == 1 && SmokeInRegion(g, smoke, &particle.position)) {
        particle.visible = 0;
      }
    }
    index = NextIndex(index, smoke->capacity);
    emitter = &Nth(smoke->emitters, uint32_t(index));
  } while (--left > 0);
}

}  // namespace game

// ParticlesB::Emit: r3 the particles, r4 the point, f1 the strength. r3 1
// when one was added.
extern "C" REX_FUNC(sub_8212AF10) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212AF10)
  ctx.r3.u64 =
      game::ParticlesBEmit(g, At<ParticlesB>(ctx.r3.u32), At<Vector>(ctx.r4.u32), ctx.f1.f64) ? 1
                                                                                              : 0;
}

// ParticlesB::Update: r3 the particles.
extern "C" REX_FUNC(sub_8212B1B0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212B1B0)
  game::ParticlesBUpdate(g, At<ParticlesB>(ctx.r3.u32));
}

// Smoke::Emit: r3 the smoke, f1 the amount, f2 the speed, r5 the puff, r7
// 1 along the muffler, r8 a value it keeps. r3 1 when one was added.
extern "C" REX_FUNC(sub_82129DE0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82129DE0)
  ctx.r3.u64 = game::SmokeEmit(g, At<Smoke>(ctx.r3.u32), ctx.f1.f64, ctx.f2.f64,
                               At<game::SmokePuff>(ctx.r5.u32), ctx.r7.u32, ctx.r8.u32)
                   ? 1
                   : 0;
}

// Smoke::Update: r3 the smoke.
extern "C" REX_FUNC(sub_8212A508) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8212A508)
  game::SmokeUpdate(g, At<Smoke>(ctx.r3.u32));
}

namespace game {
namespace {

constexpr uint32_t kMarkAlphaPerSpeed = 0x82001F94;  // 0.1 a km/h
constexpr uint32_t kMarkAlphaMax = 0x82000C54;  // 255

// A shuffle of the four lanes.
template <int Order>
simde__m128 Permute(simde__m128 v) {
  return simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(v), Order));
}

using game::vu::FromLanes;

}  // namespace

// Trail::AddPoint (sub_82128FF8): a skid mark point at `point` when there's
// room, `joint` isn't 0 and the point moved from the trail's last position
// (the first point always starts a mark). Its alpha is the table's plus
// speed / 10, at most 255; its edges lie half the width either side, across
// the step and `up`. Returns whether it added one.
bool TrailAddPoint(Guest& g, Trail* trail, const Vector* point, double speed, double width,
                   const Vector& up, uint32_t joint, uint32_t rear) {
  // The game spills the by-value `up` into its caller's parameter area.
  *At<Vector>(g.ctx.r1.u32 + 32) = up;
  const EffectParameters* table = At<EffectParameters>(trail->table);
  if (!(trail->capacity > trail->count) || joint == 0) {
    return false;
  }
  ScalarFloats(g);
  if (VectorLength(g, Less(*point, trail->last_position)) == Constant(kZero)) {
    return false;
  }
  if (trail->count == 0 && joint == 2) {
    joint = 1;
  }
  TrailPoint& mark = Nth(trail->points, uint32_t(int32_t(trail->tail)));
  ScalarFloats(g);
  mark.position = *point;
  mark.position.x = QuietNaN(point->x);  // Held from the length check: comes back quiet.
  mark.previous = trail->last_position;
  mark.step.x = float(point->x) - float(trail->last_position.x);
  mark.step.y = float(point->y) - float(trail->last_position.y);
  mark.step.z = float(point->z) - float(trail->last_position.z);
  mark.width = float(width);
  mark.joint = joint;
  float alpha =
      float(std::fma(speed, double(Constant(kMarkAlphaPerSpeed)), double(float(table->alpha))));
  if (alpha > Constant(kMarkAlphaMax)) {
    alpha = Constant(kMarkAlphaMax);
  }
  mark.max_alpha = alpha;
  mark.alpha = alpha;
  mark.life = table->life;
  mark.aged = rear;
  mark.texture_coord = 0;
  mark.flags[0] = 255;
  mark.flags[1] = 255;
  mark.flags[2] = 255;
  mark.flags[3] = uint32_t(TruncateToInt32(double(alpha)));

  // Across: the step crossed with up, scaled to the width, halved.
  const simde__m128 up_lanes = Lanes(up);
  const simde__m128 step = Lanes(*At<Vector>(guest::AddressOf(&mark.step) & ~15u));
  g.ctx.fpscr.enableFlushModeUnconditional();
  const simde__m128 product = simde_mm_mul_ps(Permute<0x9C>(step), Permute<0x78>(up_lanes));
  const simde__m128 across = simde_mm_xor_ps(
      simde_mm_sub_ps(simde_mm_mul_ps(Permute<0x78>(step), Permute<0x9C>(up_lanes)), product),
      simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))));
  const Vector across_vector = FromLanes(across);
  const float length = VectorLength(g, across_vector);
  const float scale = float(mark.width) / length;
  g.ctx.fpscr.enableFlushModeUnconditional();
  const Vector scaled =
      FromLanes(simde_mm_mul_ps(across, Lanes(Vector{scale, scale, scale, Constant(kZero)})));
  ScalarFloats(g);
  const float half = Constant(kSparkRestDistance);
  const float half_x = float(scaled.x) * half;
  const float half_y = float(scaled.y) * half;
  const float half_z = float(scaled.z) * half;
  mark.right.x = float(mark.position.x) + half_x;
  mark.right.y = half_y + float(mark.position.y);
  mark.right.z = half_z + float(mark.position.z);
  mark.left.x = float(mark.position.x) - half_x;
  mark.left.y = float(mark.position.y) - half_y;
  mark.left.z = float(mark.position.z) - half_z;
  trail->tail = NextIndex(trail->tail, trail->capacity);
  trail->count = int32_t(uint32_t(int32_t(trail->count)) + 1u);
  return true;
}

}  // namespace game

// Trail::AddPoint: r3 the trail, r4 the point, f1 the speed, f2 the width,
// r5 and r6 the up vector (by value), r7 the joint, r10 1 for a rear wheel.
// r3 1 when it added one.
extern "C" REX_FUNC(sub_82128FF8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82128FF8)
  game::Vector up;
  reinterpret_cast<uint64_t*>(&up)[0] = __builtin_bswap64(ctx.r5.u64);
  reinterpret_cast<uint64_t*>(&up)[1] = __builtin_bswap64(ctx.r6.u64);
  ctx.r3.u64 = game::TrailAddPoint(g, At<Trail>(ctx.r3.u32), At<Vector>(ctx.r4.u32), ctx.f1.f64,
                                   ctx.f2.f64, up, ctx.r7.u32, ctx.r10.u32)
                   ? 1
                   : 0;
}

// ---- Model sprites: show and update ------------------------------------------------------------

namespace game {
namespace {

constexpr uint32_t kMinusOne = 0x82001BD8;  // -1.0
constexpr uint32_t kTenth = 0x82001F94;  // 0.1
constexpr uint32_t kTwentieth = 0x820021C4;  // 0.05
constexpr uint32_t kRise = 0x82002F90;  // 0.02 a tick, kind 8's trail

// The colors: the default, and rivals' own by racer id (writable data).
constexpr uint32_t kDefaultSpriteColor = 0x826B5A00;
constexpr uint32_t kWhiteSpriteColor = 0x82606D30;  // Kinds 2, 7, 8 and the rest.
constexpr uint32_t kKind3SpriteColor = 0x82606DB0;

// Life added for each position (Show's position index 0-8), so the sprites
// around a car don't fade together: kinds 1 and 4, then kind 2.
constexpr uint32_t kLifeOffsets[9] = {0x82008474, 0x82002520, 0x82001FB0, 0x82000D54, 0x82008470,
                                      0x8200846C, 0x82008468, 0x82008464, 0x82008460};
constexpr uint32_t kKind2LifeOffsets[9] = {0x82008474, 0x82002520, 0x82008470,
                                           0x82000D54, 0x82001FB0, 0x8200846C,
                                           0x82008468, 0x82008464, 0x82008460};

void SetColor(SpriteState& state, const Vector& color) {
  std::memcpy(state.flags, &color, sizeof(Vector));
}

// The state's alpha, as an integer, into the color's last word.
void StoreAlpha(SpriteState& state) {
  state.flags[3] = uint32_t(TruncateToInt32(double(float(state.unknown_104))));
}

// Counts the state's ticks up by `step`; past the largest it starts at 0.
void CountTicks(SpriteState& state, int32_t step) {
  state.unknown_108 = uint32_t(state.unknown_108) + uint32_t(step);
  if (int32_t(state.unknown_108) < 0) {
    state.unknown_108 = 0;
  }
}

int32_t Ticks(const SpriteState& state) { return int32_t(state.unknown_108); }

ModelSpriteParameters* ParametersOf(const ModelSprite* sprite) {
  return At<ModelSpriteParameters>(sprite->table);
}

// The sprite's color: a rival's own, by racer id, or the default.
Vector ModelSpriteColorFor(int32_t racer_id) {
  uint32_t color = kDefaultSpriteColor;
  switch (racer_id) {
    case 357:
    case 382:
      color = 0x82606D90;
      break;
    case 391:
    case 396:
      color = 0x82606D40;
      break;
    case 392:
      color = 0x82606DA0;
      break;
    case 393:
    case 397:
    case 399:
      color = 0x82606D70;
      break;
    case 394:
      color = kWhiteSpriteColor;
      break;
    case 395:
      color = 0x82606D80;
      break;
    case 398:
      color = 0x82606D60;
      break;
    default:
      break;
  }
  return *At<Vector>(color);
}

// Kinds 1, 4, 5 and 6: the rival's color, or the default when there's no racer.
Vector RacerColor(const ModelSprite* sprite, bool no_racer) {
  if (no_racer) {
    return *At<Vector>(kDefaultSpriteColor);
  }
  return ModelSpriteColorFor(sprite->racer_id);
}

// The life plus the position's offset (when the position index is 0-8).
void AddLifeOffset(ModelSprite* sprite, const uint32_t (&offsets)[9]) {
  const uint32_t index = uint32_t(int32_t(sprite->position_index));
  if (index > 8) {
    return;
  }
  const float life = float(Ticks(sprite->state));
  sprite->state.unknown_108 = uint32_t(TruncateToInt32(double(life + Constant(offsets[index]))));
}

}  // namespace

// ModelSprite::Show (sub_82121920): places the sprite and, unless it's
// already shown, starts it as `kind` from its table entry: size, alpha,
// color, life (offset by its position for kinds 1, 2 and 4) and points.
bool ModelSpriteShow(Guest& g, ModelSprite* sprite, const Vector* position, const Vector& facing,
                     uint32_t kind, uint32_t position_index, int32_t racer_id, int32_t car_kind) {
  // The game spills the by-value facing into its caller's parameter area.
  *At<Vector>(g.ctx.r1.u32 + 32) = facing;
  SpriteState& state = sprite->state;
  ModelSpriteParameters* parameters = ParametersOf(sprite);
  state.points[3] = *position;
  sprite->facing = facing;
  sprite->racer_id = racer_id;
  sprite->car_kind = car_kind;
  state.unknown_112 = kind;
  sprite->position_index = int32_t(position_index);
  sprite->twinkle_lit = 1;
  if (state.unknown_96 == 1) {
    return true;
  }
  ScalarFloats(g);
  const bool no_racer = sprite->racer_id == -1;
  state.unknown_108 = uint32_t(int32_t(parameters->life));
  for (Vector& point : sprite->points) {
    point = *position;
  }
  auto start = [&](int entry, uint32_t style, const Vector& color) {
    state.unknown_104 = parameters->kinds[entry].alpha;
    state.unknown_100 = parameters->kinds[entry].unknown_0;
    sprite->texture_index = style;
    SetColor(state, color);
    StoreAlpha(state);
  };
  switch (kind) {
    case 1:
    case 4:
      start(1, 0, RacerColor(sprite, no_racer));
      AddLifeOffset(sprite, kLifeOffsets);
      break;
    case 2:
      start(2, 1, *At<Vector>(kWhiteSpriteColor));
      AddLifeOffset(sprite, kKind2LifeOffsets);
      break;
    case 3:
      start(3, 3, *At<Vector>(kKind3SpriteColor));
      break;
    case 5:
    case 6:
      start(4, 0, RacerColor(sprite, no_racer));
      break;
    case 7:
      start(5, 2, *At<Vector>(kWhiteSpriteColor));
      break;
    case 8:
      start(6, 0, *At<Vector>(kWhiteSpriteColor));
      break;
    default:
      start(0, 0, *At<Vector>(kWhiteSpriteColor));
      break;
  }
  state.unknown_96 = 1;
  return true;
}

namespace {

// The bits of kinds 1, 2 and 4: every `period` ticks four bits start again
// at the origin with random velocities; they move each tick. The alpha
// rises by `fade_in` x the table's over the period's first 10 ticks and
// falls by `fade_out` x it after, held from 0 to the table's.
struct BitsMotion {
  int32_t period;
  uint32_t rise_high;  // The velocity's y is 0 to this (before the scale).
  uint32_t speed;  // The velocity's scale.
  uint32_t fade_in;
  uint32_t fade_out;
  bool marks_style;  // Kind 2: one more draw and texture_index set to 1 on each start.
};

void UpdateBits(Guest& g, ModelSprite* sprite, const BitsMotion& motion, double alpha_max) {
  SpriteState& state = sprite->state;
  CountTicks(state, 1);
  ScalarFloats(g);
  const float max = float(alpha_max);
  const float zero = Constant(kZero);
  const float one = Constant(kOne);
  const float minus_one = Constant(kMinusOne);
  const float rise_high = Constant(motion.rise_high);
  const float speed = Constant(motion.speed);
  for (int i = 0; i < 4; i++) {
    Vector& bit = sprite->points[i];
    Vector& velocity = sprite->points[4 + i];
    if (Ticks(state) % motion.period == 0) {
      bit.x = zero;
      bit.y = zero;
      bit.z = zero;
      bit.w = one;
      velocity.x = RandomRange(minus_one, one) * speed;
      velocity.y = RandomRange(zero, rise_high) * speed;
      velocity.z = RandomRange(minus_one, one) * speed;
      state.unknown_116 = uint32_t(Random() % 4);
      if (motion.marks_style) {
        Random();
        sprite->texture_index = 1;
      }
    }
    // The game checks the tick against the period again here; it always passes.
    bit.z = float(velocity.z) + float(bit.z);
    bit.x = float(velocity.x) + float(bit.x);
    bit.y = float(velocity.y) + float(bit.y);
  }
  const float alpha = state.unknown_104;
  if (Ticks(state) % motion.period < 10) {
    state.unknown_104 = float(std::fma(double(max), double(Constant(motion.fade_in)), double(alpha)));
  } else {
    state.unknown_104 =
        float(-std::fma(double(max), double(Constant(motion.fade_out)), -double(alpha)));
  }
  // The compares as the game branches (a NaN alpha stays).
  if (float(state.unknown_104) < zero) {
    state.unknown_104 = zero;
  }
  if (max < float(state.unknown_104)) {
    state.unknown_104 = max;
  }
  StoreAlpha(state);
}

}  // namespace

// ModelSprite::UpdateBits (sub_8211F6F0): kinds 1 and 4, every 30 ticks.
void ModelSpriteUpdateBits(Guest& g, ModelSprite* sprite) {
  const ModelSpriteParameters* parameters = ParametersOf(sprite);
  if (sprite->state.unknown_96 == 0) {
    return;
  }
  const BitsMotion motion{30, 0x82008230, 0x820029C4, kTenth, kTwentieth, false};  // 1.8, 1/30
  UpdateBits(g, sprite, motion, parameters->kinds[1].alpha);
}

// ModelSprite::UpdateBits2 (sub_8211F8B8): kind 2, every 20 ticks.
void ModelSpriteUpdateBits2(Guest& g, ModelSprite* sprite) {
  const ModelSpriteParameters* parameters = ParametersOf(sprite);
  if (sprite->state.unknown_96 == 0) {
    return;
  }
  const BitsMotion motion{20, 0x820021A8, kTwentieth, kTenth, kTenth, true};  // 2.0, 0.05
  UpdateBits(g, sprite, motion, parameters->kinds[2].alpha);
}

// ModelSprite::Twinkle (sub_8211F388): kinds 3, 4 and 5 while shown: the
// ticks count up and each tick draws a variant (0-3), a size (3-24) and
// twinkle_lit (1 one time in 7).
void ModelSpriteTwinkle(ModelSprite* sprite) {
  if (sprite->state.unknown_96 == 0) {
    return;
  }
  sprite->twinkle_ticks = int32_t(uint32_t(int32_t(sprite->twinkle_ticks)) + 1u);
  if (sprite->twinkle_ticks < 0) {
    sprite->twinkle_ticks = 0;
  }
  const int32_t variant = Random();
  sprite->twinkle_lit = 1;
  sprite->twinkle_variant = variant % 4;
  if (Random() % 7 != 0) {
    sprite->twinkle_lit = 0;
  }
  sprite->twinkle_texture = Random() % 22 + 3;
}

// ModelSprite::Pulse (sub_8211F438): kinds 5 and 6 while shown: the alpha
// rises by 1 a tick for 20 ticks, holds one, then falls by 1 for 20.
void ModelSpritePulse(Guest& g, ModelSprite* sprite) {
  SpriteState& state = sprite->state;
  if (state.unknown_96 == 0) {
    return;
  }
  CountTicks(state, 1);
  ScalarFloats(g);
  const int32_t phase = Ticks(state) % 41 - 20;
  float step;
  if (phase < 0) {
    step = Constant(kMinusOne);
  } else if (phase > 0) {
    step = Constant(kOne);
  } else {
    step = Constant(kZero);
  }
  state.unknown_104 = float(state.unknown_104) + step;
  StoreAlpha(state);
}

// ModelSprite::UpdateTrail (sub_821200E0): kind 8 while shown: the trail's
// points 1-9 rise by 0.02 a tick, except the one the tick count (mod 150)
// names, which starts again at the sprite's position, as point 0 does.
void ModelSpriteUpdateTrail(Guest& g, ModelSprite* sprite) {
  SpriteState& state = sprite->state;
  if (state.unknown_96 == 0) {
    return;
  }
  CountTicks(state, 1);
  ScalarFloats(g);
  StoreAlpha(state);
  const float rise = Constant(kRise);
  const float zero = Constant(kZero);
  for (int i = ModelSprite::kPoints - 1; i >= 1; i--) {
    if (i == Ticks(state) % 150) {
      ScalarFloats(g);
      sprite->points[i] = state.points[3];
    } else {
      // On the vector unit, at the point's 16-byte boundary.
      Vector* aligned = At<Vector>(guest::AddressOf(&sprite->points[i]) & ~15u);
      g.ctx.fpscr.enableFlushModeUnconditional();
      AddLanes(*aligned, Vector{zero, rise, zero, zero});
    }
  }
  ScalarFloats(g);
  sprite->points[0] = state.points[3];
}

namespace {

constexpr uint32_t kDegreesToRadians = 0x82002920;  // pi / 180
constexpr uint32_t kTwo = 0x820021A8;  // 2.0
constexpr uint32_t kEight = 0x82000C44;  // 8.0

// `facing` crossed with `up`, as Trail::AddPoint's across (vector unit).
simde__m128 CrossLanes(Guest& g, simde__m128 facing, simde__m128 up) {
  g.ctx.fpscr.enableFlushModeUnconditional();
  const simde__m128 product = simde_mm_mul_ps(Permute<0x9C>(facing), Permute<0x78>(up));
  return simde_mm_xor_ps(
      simde_mm_sub_ps(simde_mm_mul_ps(Permute<0x78>(facing), Permute<0x9C>(up)), product),
      simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))));
}

// `v` times (scale, scale, scale, w) on the vector unit.
Vector ScaledLanes(Guest& g, simde__m128 v, float scale, float w) {
  g.ctx.fpscr.enableFlushModeUnconditional();
  const Vector scaled = FromLanes(simde_mm_mul_ps(v, Lanes(Vector{scale, scale, scale, w})));
  ScalarFloats(g);
  return scaled;
}

}  // namespace

// ModelSprite::Orbit (sub_8211FA80): kind 7 while shown: the sprite circles
// 8 degrees a tick, from a start angle by its position (0, 2, 4, 6 and 8).
// Positions 0, 2, 6 and 8 swing across the facing direction (0 and 6 the
// other way), position 4 along it; all rise and fall with the angle's
// sine. The trail's points move down one and point 0 takes the position.
// Other positions add the words their frame's stack held (the game never
// writes them).
void ModelSpriteOrbit(Guest& g, ModelSprite* sprite) {
  guest::StackFrame frame(g.ctx, 176);
  SpriteState& state = sprite->state;
  if (state.unknown_96 == 0) {
    return;
  }
  CountTicks(state, 8);
  ScalarFloats(g);
  StoreAlpha(state);
  const float zero = Constant(kZero);
  const float one = Constant(kOne);

  int32_t start;
  bool swing_back = false;
  const int32_t position_index = sprite->position_index;
  switch (position_index) {
    case 0:
      start = 60;
      swing_back = true;
      break;
    case 2:
      start = 180;
      break;
    case 4:
      start = 360;
      break;
    case 6:
      start = 120;
      swing_back = true;
      break;
    case 8:
      start = 240;
      break;
    default:
      start = -1;
      break;
  }

  float offset_x;
  float rise;
  float offset_z;
  if (start < 0) {
    const Vector* unwritten = At<Vector>(frame.Local(96));
    offset_x = unwritten->x;
    rise = unwritten->y;
    offset_z = unwritten->z;
  } else {
    const int32_t degrees = int32_t(uint32_t(Ticks(state)) + uint32_t(start)) % 360;
    const float angle = float(double(degrees)) * Constant(kDegreesToRadians);
    const float cosine = float(Cosine(g, angle));
    ScalarFloats(g);
    Vector offset;
    if (position_index == 4) {
      // Along the facing direction, 8 x the size x cos over its length.
      const Vector facing = sprite->facing;
      const float length = VectorLength(g, facing);
      const float along = (cosine * float(state.unknown_100)) / length * Constant(kEight);
      offset = ScaledLanes(g, Lanes(facing), along, zero);
      const float sine = float(Sine(g, angle));
      ScalarFloats(g);
      rise = sine * float(state.unknown_100) * Constant(kTwo);
    } else {
      // Across it (facing x up), 2 x the size x cos over its length.
      const float reach = cosine * float(state.unknown_100) * Constant(kTwo);
      const simde__m128 across =
          CrossLanes(g, LanesAt(&sprite->facing), Lanes(Vector{zero, one, zero, zero}));
      const float length = VectorLength(g, FromLanes(across));
      const float scale = swing_back ? -(reach / length) : reach / length;
      offset = ScaledLanes(g, across, scale, zero);
      const float sine = float(Sine(g, angle));
      ScalarFloats(g);
      rise = sine * float(state.unknown_100);
    }
    offset_x = offset.x;
    offset_z = offset.z;
  }
  Vector& position = state.points[3];
  position.x = float(position.x) + offset_x;
  position.y = float(position.y) + rise;
  position.z = float(position.z) + offset_z;
  for (int i = ModelSprite::kPoints - 1; i >= 1; i--) {
    sprite->points[i] = sprite->points[i - 1];
  }
  sprite->points[0] = position;
}

// ModelSprite::Update (sub_82121E80): by the kind.
void ModelSpriteUpdate(Guest& g, ModelSprite* sprite) {
  guest::StackFrame frame(g.ctx, 96);
  switch (sprite->state.unknown_112) {
    case 1:
      ModelSpriteUpdateBits(g, sprite);
      break;
    case 2:
      ModelSpriteUpdateBits2(g, sprite);
      break;
    case 3:
      ModelSpriteTwinkle(sprite);
      break;
    case 4:
      ModelSpriteUpdateBits(g, sprite);
      ModelSpriteTwinkle(sprite);
      break;
    case 5:
      ModelSpritePulse(g, sprite);
      ModelSpriteTwinkle(sprite);
      break;
    case 6:
      ModelSpritePulse(g, sprite);
      break;
    case 7:
      ModelSpriteOrbit(g, sprite);
      break;
    case 8:
      ModelSpriteUpdateTrail(g, sprite);
      break;
    default:
      break;
  }
}

}  // namespace game

// ModelSprite::Show: r3 the sprite, r4 the position, r5 and r6 the facing
// (by value), r7 the kind, r8 the position index, r9 the racer id, r10 the
// car's sprite kind. r3 1.
extern "C" REX_FUNC(sub_82121920) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82121920)
  game::Vector facing;
  reinterpret_cast<uint64_t*>(&facing)[0] = __builtin_bswap64(ctx.r5.u64);
  reinterpret_cast<uint64_t*>(&facing)[1] = __builtin_bswap64(ctx.r6.u64);
  ctx.r3.u64 = game::ModelSpriteShow(g, At<ModelSprite>(ctx.r3.u32), At<Vector>(ctx.r4.u32), facing,
                                     ctx.r7.u32, ctx.r8.u32, int32_t(ctx.r9.u32),
                                     int32_t(ctx.r10.u32))
                   ? 1
                   : 0;
}

// ModelSprite::ColorFor: r3 where the color goes, r5 the racer id.
extern "C" REX_FUNC(sub_82121750) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82121750)
  *At<game::Vector>(ctx.r3.u32) = game::ModelSpriteColorFor(int32_t(ctx.r5.u32));
}

// ModelSprite::Update: r3 the sprite.
extern "C" REX_FUNC(sub_82121E80) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82121E80)
  game::ModelSpriteUpdate(g, At<ModelSprite>(ctx.r3.u32));
}

// ModelSprite::Twinkle: r3 the sprite.
extern "C" REX_FUNC(sub_8211F388) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F388)
  game::ModelSpriteTwinkle(At<ModelSprite>(ctx.r3.u32));
}

// ModelSprite::Pulse: r3 the sprite.
extern "C" REX_FUNC(sub_8211F438) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F438)
  game::ModelSpritePulse(g, At<ModelSprite>(ctx.r3.u32));
}

// ModelSprite::UpdateBits: r3 the sprite.
extern "C" REX_FUNC(sub_8211F6F0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F6F0)
  game::ModelSpriteUpdateBits(g, At<ModelSprite>(ctx.r3.u32));
}

// ModelSprite::UpdateBits2: r3 the sprite.
extern "C" REX_FUNC(sub_8211F8B8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211F8B8)
  game::ModelSpriteUpdateBits2(g, At<ModelSprite>(ctx.r3.u32));
}

// ModelSprite::Orbit: r3 the sprite.
extern "C" REX_FUNC(sub_8211FA80) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_8211FA80)
  game::ModelSpriteOrbit(g, At<ModelSprite>(ctx.r3.u32));
}

// ModelSprite::UpdateTrail: r3 the sprite.
extern "C" REX_FUNC(sub_821200E0) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821200E0)
  game::ModelSpriteUpdateTrail(g, At<ModelSprite>(ctx.r3.u32));
}

// ---- ModelSprite::Record ----------------------------------------------------------------

namespace game {
namespace {

// The quads' widths (times half the right axis) and heights (of up).
constexpr float kBitsQuadWidth = 1.3f;      // 0x820029D0
constexpr float kBitsQuadStep = 0.25f;      // 0x82002940: along the facing, per copy
constexpr float kWideQuadScale = 1.5f;     // 0x82002760 (kinds 5 and 6)
constexpr float kWideQuadStep = 1.0f / 6;  // 0x82002930: along the facing, per copy
constexpr float kTwinkleWidth = 1.2f;       // 0x820029AC
constexpr float kTwinkleDrop = 0.8f;        // 0x82001068: of half of up, below the position
constexpr float kTwinkleHeight = 0.9f;      // 0x82002A04: of up, above the bottom
constexpr uint32_t kTwinkleColor = 0x82606DB0;       // Four color words.
constexpr uint32_t kTwinkleColorKind4 = 0x82606DC0;  // The same, for kind 4.

CameraPass* ModelSpritePass(const ModelSprite* sprite) {
  return guest::Element<CameraPass>(kCameraPasses, sprite->view);
}

// Sprite::Reset (sub_8211ED20).
void ResetSingleSprite(Guest& g, SingleSprite* sprite) {
  g.Call(sub_8211ED20, guest::AddressOf(sprite));
}

// The texture at `index` in the sprite's textures (each the address of a
// word holding it).
uint32_t ModelSpriteTexture(const ModelSprite* sprite, uint32_t index) {
  const uint32_t holder = sprite->textures[index];
  return *At<u32_be>(holder);
}

// Texture coordinates by variant: 1 flips u, 2 both, 3 v; others neither.
void SetSpriteFlip(SingleSprite* sprite, uint32_t variant) {
  const bool flip_u = variant == 1 || variant == 2;
  const bool flip_v = variant == 2 || variant == 3;
  sprite->u0 = flip_u ? 1.0f : 0.0f;
  sprite->u1 = flip_u ? 0.0f : 1.0f;
  sprite->v0 = flip_v ? 1.0f : 0.0f;
  sprite->v1 = flip_v ? 0.0f : 1.0f;
}

// Every corner's color: the four words at `color`.
void SetSpriteColors(SingleSprite* sprite, const u32_be* color) {
  for (auto& corner : sprite->colors) {
    for (uint32_t i = 0; i < 4; i++) {
      corner[i] = uint32_t(color[i]);
    }
  }
}

// Draws the sprite at the sprite's view's layer (Overlay::LayerFor, then
// Sprite::Draw).
void DrawModelSpriteQuad(Guest& g, const ModelSprite* owner, SingleSprite* sprite, CameraPass* pass) {
  const uint32_t layer = g.Call(sub_82126038, guest::AddressOf(owner), uint32_t(owner->view));
  g.Call(sub_82128CF8, guest::AddressOf(sprite), guest::AddressOf(pass), layer);  // Sprite::Draw
}

// A quad's bottom corners and its top corners before they're moved.
struct QuadCorners {
  float left_x, left_y, left_z;
  float right_x, right_y, right_z;
  Vector top_left, top_right;
};

// Moves the top corners by two of the sprite's points on the vector unit
// (each read at its 16-byte boundary), then stores the quad.
void StoreMovedQuad(Guest& g, SingleSprite* sprite, QuadCorners& quad, const Vector& left_offset,
                    const Vector& right_offset) {
  g.ctx.fpscr.enableFlushMode();
  AddVectorAt(quad.top_left, &left_offset);
  AddVectorAt(quad.top_right, &right_offset);
  g.ctx.fpscr.disableFlushModeUnconditional();
  sprite->corners[0] = Vector{quad.left_x, quad.left_y, quad.left_z, 1.0f};
  sprite->corners[1] = Vector{quad.right_x, quad.right_y, quad.right_z, 1.0f};
  sprite->corners[2] = quad.top_left;
  sprite->corners[3] = quad.top_right;
}

// The bits' quads (kinds 1, 2 and 4): while shown, the sprite as a quad 1.3
// times as wide, its top corners moved by the bits' positions (points 2 and
// 3). At positions 3 and 5 it's drawn as `copies` steps along the facing, a
// quarter apart: one at the position, then one behind and one ahead for
// each further step, the odd steps' top corners moved by points 2 and 3 and
// the even steps' by points 0 and 1. The stack's top corners keep their w
// between quads (each gets the bit's w added).
void RecordBitsQuads(Guest& g, ModelSprite* owner, int32_t copies) {
  guest::StackFrame frame(g.ctx, 560);
  SpriteState& state = owner->state;
  if (state.unknown_96 == 0) {
    return;
  }
  CameraPass* pass = ModelSpritePass(owner);
  SingleSprite* sprite = At<SingleSprite>(frame.Local(112));
  ResetSingleSprite(g, sprite);
  sprite->texture = ModelSpriteTexture(owner, owner->texture_index);
  sprite->render_mode = 2;
  SetSpriteFlip(sprite, state.unknown_116);
  QuadCorners quad;
  quad.top_left.w = 1.0f;
  quad.top_right.w = 1.0f;

  g.ctx.fpscr.disableFlushMode();
  if (owner->position_index != 3 && owner->position_index != 5) {
    const Vector& right = state.points[0];
    const Vector& up = state.points[1];
    const Vector& position = state.points[3];
    const float half_rx = right.x * 0.5f, half_ry = right.y * 0.5f, half_rz = right.z * 0.5f;
    const float wide_x = half_rx * kBitsQuadWidth;
    const float wide_y = half_ry * kBitsQuadWidth;
    const float wide_z = half_rz * kBitsQuadWidth;
    const float left_x = position.x - wide_x, left_y = position.y - wide_y, left_z = position.z - wide_z;
    const float right_x = position.x + wide_x, right_y = position.y + wide_y, right_z = position.z + wide_z;
    quad.left_x = left_x - up.x * 0.5f;
    quad.left_y = left_y - up.y * 0.5f;
    quad.left_z = left_z - up.z * 0.5f;
    quad.right_x = right_x - up.x * 0.5f;
    quad.right_y = right_y - up.y * 0.5f;
    quad.right_z = right_z - up.z * 0.5f;
    quad.top_left.x = up.x + quad.left_x;
    quad.top_left.y = up.y + quad.left_y;
    quad.top_left.z = up.z + quad.left_z;
    quad.top_right.x = quad.right_x + up.x;
    quad.top_right.y = up.y + quad.right_y;
    quad.top_right.z = up.z + quad.right_z;
    StoreMovedQuad(g, sprite, quad, owner->points[2], owner->points[3]);
    SetSpriteColors(sprite, state.flags);
    DrawModelSpriteQuad(g, owner, sprite, pass);
    return;
  }

  // The quad around `center`, the top corners moved by points `first` and
  // `first + 1`.
  auto record_at = [&](float center_x, float center_y, float center_z, int first) {
    const Vector& right = state.points[0];
    const Vector& up = state.points[1];
    const float wide_x = right.x * 0.5f * kBitsQuadWidth;
    const float wide_y = right.y * 0.5f * kBitsQuadWidth;
    const float wide_z = right.z * 0.5f * kBitsQuadWidth;
    quad.left_x = (center_x - wide_x) - up.x * 0.5f;
    quad.left_y = (center_y - wide_y) - up.y * 0.5f;
    quad.left_z = (center_z - wide_z) - up.z * 0.5f;
    quad.right_x = (wide_x + center_x) - up.x * 0.5f;
    quad.right_y = (wide_y + center_y) - up.y * 0.5f;
    quad.right_z = (wide_z + center_z) - up.z * 0.5f;
    quad.top_left.x = quad.left_x + up.x;
    quad.top_left.y = up.y + quad.left_y;
    quad.top_left.z = up.z + quad.left_z;
    quad.top_right.x = up.x + quad.right_x;
    quad.top_right.y = up.y + quad.right_y;
    quad.top_right.z = up.z + quad.right_z;
    StoreMovedQuad(g, sprite, quad, owner->points[first], owner->points[first + 1]);
    SetSpriteColors(sprite, state.flags);
    DrawModelSpriteQuad(g, owner, sprite, pass);
    g.ctx.fpscr.disableFlushMode();
  };
  for (int32_t copy = 0; copy < copies; copy++) {
    const Vector& facing = owner->facing;
    const Vector& position = state.points[3];
    const float distance = float(copy);
    const float step_x = facing.x * kBitsQuadStep * distance;
    const float step_y = facing.y * kBitsQuadStep * distance;
    const float step_z = facing.z * kBitsQuadStep * distance;
    const float ahead_x = position.x + step_x;
    const float ahead_y = step_y + position.y;
    const float ahead_z = position.z + step_z;
    const int first = copy % 2 == 0 ? 0 : 2;
    record_at(position.x - step_x, position.y - step_y, position.z - step_z, first);
    if (copy != 0) {
      record_at(ahead_x, ahead_y, ahead_z, first);
    }
  }
}

}  // namespace

// sub_82121F38 (kinds 1 and 4): the bits' quads, two steps at positions 3
// and 5.
void ModelSpriteRecordBits(Guest& g, ModelSprite* owner) { RecordBitsQuads(g, owner, 2); }

// sub_821201C8 (kind 2): the bits' quads, three steps at positions 3 and 5.
void ModelSpriteRecordBits3(Guest& g, ModelSprite* owner) { RecordBitsQuads(g, owner, 3); }

// sub_82120A28 (the twinkle; kinds 3-5): while lit and shown, a quad 1.2
// times as wide with the twinkle's texture and variant, its bottom 0.8 of
// half of up below the position and its top 0.9 of up above that, in the
// twinkle's color (kind 4's own).
void ModelSpriteRecordTwinkle(Guest& g, ModelSprite* owner) {
  guest::StackFrame frame(g.ctx, 448);
  SpriteState& state = owner->state;
  if (owner->twinkle_lit == 0 || state.unknown_96 == 0) {
    return;
  }
  CameraPass* pass = ModelSpritePass(owner);
  SingleSprite* sprite = At<SingleSprite>(frame.Local(96));
  ResetSingleSprite(g, sprite);
  sprite->texture = ModelSpriteTexture(owner, uint32_t(int32_t(owner->twinkle_texture)));
  sprite->render_mode = 2;
  u32_be color[4];
  std::memcpy(color, At<u32_be>(state.unknown_112 == 4 ? kTwinkleColorKind4 : kTwinkleColor),
              sizeof(color));
  SetSpriteFlip(sprite, uint32_t(int32_t(owner->twinkle_variant)));

  g.ctx.fpscr.disableFlushMode();
  const Vector& right = state.points[0];
  const Vector& up = state.points[1];
  const Vector& position = state.points[3];
  const float wide_x = right.x * 0.5f * kTwinkleWidth;
  const float wide_y = right.y * 0.5f * kTwinkleWidth;
  const float wide_z = right.z * 0.5f * kTwinkleWidth;
  const float drop_x = up.x * 0.5f * kTwinkleDrop;
  const float drop_y = up.y * 0.5f * kTwinkleDrop;
  const float drop_z = up.z * 0.5f * kTwinkleDrop;
  const float left_x = (position.x - wide_x) - drop_x;
  const float left_y = (position.y - wide_y) - drop_y;
  const float left_z = (position.z - wide_z) - drop_z;
  const float right_x = (position.x + wide_x) - drop_x;
  const float right_y = (position.y + wide_y) - drop_y;
  const float right_z = (position.z + wide_z) - drop_z;
  const float rise_x = up.x * kTwinkleHeight;
  const float rise_y = up.y * kTwinkleHeight;
  const float rise_z = up.z * kTwinkleHeight;
  sprite->corners[0] = Vector{left_x, left_y, left_z, 1.0f};
  sprite->corners[1] = Vector{right_x, right_y, right_z, 1.0f};
  sprite->corners[2] = Vector{rise_x + left_x, rise_y + left_y, rise_z + left_z, 1.0f};
  sprite->corners[3] = Vector{rise_x + right_x, rise_y + right_y, rise_z + right_z, 1.0f};
  SetSpriteColors(sprite, color);
  DrawModelSpriteQuad(g, owner, sprite, pass);
}

// sub_82120D78 (kinds 5 and 6): while shown, the sprite as a quad 1.5 times
// as wide. At positions 3 and 5 it's drawn as copies along the facing, a
// sixth apart and 1.5 times as tall: one at the position, then one behind
// and one ahead for each of two steps.
void ModelSpriteRecordWide(Guest& g, ModelSprite* owner) {
  guest::StackFrame frame(g.ctx, 544);
  SpriteState& state = owner->state;
  if (state.unknown_96 == 0) {
    return;
  }
  CameraPass* pass = ModelSpritePass(owner);
  SingleSprite* sprite = At<SingleSprite>(frame.Local(96));
  ResetSingleSprite(g, sprite);
  sprite->texture = ModelSpriteTexture(owner, owner->texture_index);
  sprite->render_mode = 2;
  SetSpriteFlip(sprite, 0);

  g.ctx.fpscr.disableFlushMode();
  if (owner->position_index != 3 && owner->position_index != 5) {
    const Vector& right = state.points[0];
    const Vector& up = state.points[1];
    const Vector& position = state.points[3];
    const float wide_x = right.x * 0.5f * kWideQuadScale;
    const float wide_y = right.y * 0.5f * kWideQuadScale;
    const float wide_z = right.z * 0.5f * kWideQuadScale;
    const float left_x = (position.x - wide_x) - up.x * 0.5f;
    const float left_y = (position.y - wide_y) - up.y * 0.5f;
    const float left_z = (position.z - wide_z) - up.z * 0.5f;
    const float right_x = (wide_x + position.x) - up.x * 0.5f;
    const float right_y = (position.y + wide_y) - up.y * 0.5f;
    const float right_z = (position.z + wide_z) - up.z * 0.5f;
    sprite->corners[0] = Vector{left_x, left_y, left_z, 1.0f};
    sprite->corners[1] = Vector{right_x, right_y, right_z, 1.0f};
    sprite->corners[2] = Vector{left_x + up.x, up.y + left_y, up.z + left_z, 1.0f};
    sprite->corners[3] = Vector{up.x + right_x, up.y + right_y, up.z + right_z, 1.0f};
    SetSpriteColors(sprite, state.flags);
    DrawModelSpriteQuad(g, owner, sprite, pass);
    return;
  }

  // The tall quad around `center`.
  auto record_at = [&](float center_x, float center_y, float center_z) {
    const Vector& right = state.points[0];
    const Vector& up = state.points[1];
    const float wide_x = right.x * 0.5f * kWideQuadScale;
    const float wide_y = right.y * 0.5f * kWideQuadScale;
    const float wide_z = right.z * 0.5f * kWideQuadScale;
    const float left_x = (center_x - wide_x) - up.x * 0.5f * kWideQuadScale;
    const float left_y = (center_y - wide_y) - up.y * 0.5f * kWideQuadScale;
    const float left_z = (center_z - wide_z) - up.z * 0.5f * kWideQuadScale;
    const float right_x = (wide_x + center_x) - up.x * 0.5f * kWideQuadScale;
    const float right_y = (wide_y + center_y) - up.y * 0.5f * kWideQuadScale;
    const float right_z = (wide_z + center_z) - up.z * 0.5f * kWideQuadScale;
    const float tall_x = up.x * kWideQuadScale;
    const float tall_y = up.y * kWideQuadScale;
    const float tall_z = up.z * kWideQuadScale;
    sprite->corners[0] = Vector{left_x, left_y, left_z, 1.0f};
    sprite->corners[1] = Vector{right_x, right_y, right_z, 1.0f};
    sprite->corners[2] = Vector{tall_x + left_x, tall_y + left_y, tall_z + left_z, 1.0f};
    sprite->corners[3] = Vector{tall_x + right_x, tall_y + right_y, tall_z + right_z, 1.0f};
    SetSpriteColors(sprite, state.flags);
    DrawModelSpriteQuad(g, owner, sprite, pass);
    g.ctx.fpscr.disableFlushMode();
  };
  for (int32_t copy = 0; copy < 3; copy++) {
    const Vector& facing = owner->facing;
    const Vector& position = state.points[3];
    const float distance = float(copy);
    const float step_x = facing.x * kWideQuadStep * distance;
    const float step_y = facing.y * kWideQuadStep * distance;
    const float step_z = facing.z * kWideQuadStep * distance;
    const float ahead_x = position.x + step_x;
    const float ahead_y = step_y + position.y;
    const float ahead_z = step_z + position.z;
    record_at(position.x - step_x, position.y - step_y, position.z - step_z);
    if (copy != 0) {
      record_at(ahead_x, ahead_y, ahead_z);
    }
  }
}

namespace {

// A quad hanging `drop` below the edge from `left` to `right`.
void SetHangingQuad(SingleSprite* sprite, float left_x, float right_x, float y, float left_z,
                    float right_z, float drop) {
  const float bottom = y - drop;
  sprite->corners[0] = Vector{left_x, y, left_z, 1.0f};
  sprite->corners[1] = Vector{right_x, y, right_z, 1.0f};
  sprite->corners[2] = Vector{left_x, bottom, left_z, 1.0f};
  sprite->corners[3] = Vector{right_x, bottom, right_z, 1.0f};
}

}  // namespace

// sub_82121440 (kinds 7 and 8): while shown, the sprite as a quad hanging
// its size below the position, as wide as the right axis across (x and z),
// in the state's color; then the same at each of the trail's first nine
// points, white and fading from 255 by 30 a point.
void ModelSpriteRecordTrail(Guest& g, ModelSprite* owner) {
  guest::StackFrame frame(g.ctx, 416);
  SpriteState& state = owner->state;
  if (state.unknown_96 == 0) {
    return;
  }
  CameraPass* pass = ModelSpritePass(owner);
  SingleSprite* sprite = At<SingleSprite>(frame.Local(80));
  ResetSingleSprite(g, sprite);

  g.ctx.fpscr.disableFlushMode();
  {
    const Vector& right = state.points[0];
    const Vector& position = state.points[3];
    const float half_x = right.x * 0.5f;
    const float half_z = right.z * 0.5f;
    sprite->texture = ModelSpriteTexture(owner, owner->texture_index);
    sprite->render_mode = 2;
    SetHangingQuad(sprite, position.x - half_x, half_x + position.x, position.y,
                   position.z - half_z, position.z + half_z, state.unknown_100);
    SetSpriteFlip(sprite, 0);
    SetSpriteColors(sprite, state.flags);
    DrawModelSpriteQuad(g, owner, sprite, pass);
  }

  constexpr uint32_t kWhite = 255;
  constexpr int32_t kTrailFade = 30;
  constexpr int kTrailQuads = 9;
  int32_t alpha = 255;
  for (int i = 0; i < kTrailQuads; i++, alpha -= kTrailFade) {
    g.ctx.fpscr.disableFlushMode();
    const Vector& right = state.points[0];
    const Vector& point = owner->points[i];
    const float half_x = right.x * 0.5f;
    const float half_z = right.z * 0.5f;
    sprite->texture = ModelSpriteTexture(owner, owner->texture_index);
    sprite->render_mode = 2;
    SetHangingQuad(sprite, point.x - half_x, point.x + half_x, point.y, point.z - half_z,
                   point.z + half_z, state.unknown_100);
    SetSpriteFlip(sprite, 0);
    const u32_be color[4] = {kWhite, kWhite, kWhite, uint32_t(alpha)};
    SetSpriteColors(sprite, color);
    DrawModelSpriteQuad(g, owner, sprite, pass);
  }
}

namespace {

using game::vu::LengthFromSquare;

// The 16 bytes at the 16-byte boundary at or below `at`, x in host lane 3
// and moved as bits.
simde__m128 LoadAtBoundary(const void* at) {
  const u32_be* words = At<u32_be>(guest::AddressOf(at) & ~15u);
  return simde_mm_castsi128_ps(simde_mm_set_epi32(int(uint32_t(words[0])), int(uint32_t(words[1])),
                                                  int(uint32_t(words[2])), int(uint32_t(words[3]))));
}

void StoreAtBoundary(void* at, simde__m128 v) {
  u32_be* words = At<u32_be>(guest::AddressOf(at) & ~15u);
  uint32_t lanes[4];
  simde_mm_storeu_si128(reinterpret_cast<simde__m128i*>(lanes), simde_mm_castps_si128(v));
  for (uint32_t i = 0; i < 4; i++) {
    words[i] = lanes[3 - i];
  }
}

// `axis` scaled to `size` over its length (x, y, z; w 0): the length on the
// vector unit, the division in scalar floats. Leaves flushing on.
simde__m128 SizedAxis(Guest& g, simde__m128 axis, float size) {
  g.ctx.fpscr.enableFlushModeUnconditional();
  const float length = LaneX(LengthFromSquare(simde_mm_dp_ps(axis, axis, 0xEF)));
  g.ctx.fpscr.disableFlushModeUnconditional();
  const uint32_t scale = std::bit_cast<uint32_t>(size / length);
  g.ctx.fpscr.enableFlushModeUnconditional();
  const simde__m128 splat = simde_mm_castsi128_ps(
      simde_mm_set_epi32(int(scale), int(scale), int(scale), 0));
  return simde_mm_mul_ps(axis, splat);
}

// Turns a sprite's axes to face along the vector at `forward` on the vector
// unit: right = forward x (0, 1, 0, 0) and up = right x forward, each scaled
// to the size over its own length.
void FaceForward(Guest& g, SpriteState& state, const Vector* forward) {
  const simde__m128 world_up =
      simde_mm_castsi128_ps(simde_mm_set_epi32(0, int(std::bit_cast<uint32_t>(1.0f)), 0, 0));
  const simde__m128 right = CrossLanes(g, LoadAtBoundary(forward), world_up);
  StoreAtBoundary(&state.points[0], right);
  StoreAtBoundary(&state.points[0], SizedAxis(g, right, state.unknown_100));
  const simde__m128 up = CrossLanes(g, LoadAtBoundary(&state.points[0]), LoadAtBoundary(forward));
  StoreAtBoundary(&state.points[1], up);
  StoreAtBoundary(&state.points[1], SizedAxis(g, LoadAtBoundary(&state.points[1]), state.unknown_100));
  g.ctx.fpscr.disableFlushModeUnconditional();
}

}  // namespace

// ModelSprite::Record (sub_82122798, slot 7; `view` the camera pass index):
// stores the view, then, unless the sprite is behind the pass's eye (its
// offset from the eye along the view direction below 0), turns its axes to
// face the view (kept while the view has no length; the state's points 0
// and 1). Then each kind's quads: 1 the bits, 2 the bits in three steps, 3
// the twinkle, 4 the bits and the twinkle, 5 the wide quad and the twinkle,
// 6 the wide quad, 7 and 8 the hanging quad and its trail.
void ModelSpriteRecord(Guest& g, ModelSprite* sprite, uint32_t view) {
  guest::StackFrame frame(g.ctx, 128);
  sprite->view = view;
  SpriteState& state = sprite->state;
  const CameraPass* pass = guest::Element<CameraPass>(kCameraPasses, view);
  g.ctx.fpscr.disableFlushMode();
  const float dx = state.points[3].x - pass->eye.x;
  const float dy = state.points[3].y - pass->eye.y;
  const float dz = state.points[3].z - pass->eye.z;
  const Vector offset{dx, dy, dz, 1.0f};
  g.ctx.fpscr.enableFlushModeUnconditional();
  const float ahead = LaneX(simde_mm_dp_ps(Lanes(offset), LoadAtBoundary(&pass->forward), 0xEF));
  g.ctx.fpscr.disableFlushModeUnconditional();
  if (ahead < 0.0f) {
    return;
  }
  g.ctx.fpscr.enableFlushModeUnconditional();
  const simde__m128 forward = LoadAtBoundary(&pass->forward);
  const float forward_length = LaneX(LengthFromSquare(simde_mm_dp_ps(forward, forward, 0xEF)));
  g.ctx.fpscr.disableFlushModeUnconditional();
  if (forward_length != 0.0f) {
    FaceForward(g, state, &pass->forward);
  }
  switch (state.unknown_112) {
    case 1:
      ModelSpriteRecordBits(g, sprite);
      break;
    case 2:
      ModelSpriteRecordBits3(g, sprite);
      break;
    case 3:
      ModelSpriteRecordTwinkle(g, sprite);
      break;
    case 4:
      ModelSpriteRecordBits(g, sprite);
      ModelSpriteRecordTwinkle(g, sprite);
      break;
    case 5:
      ModelSpriteRecordWide(g, sprite);
      ModelSpriteRecordTwinkle(g, sprite);
      break;
    case 6:
      ModelSpriteRecordWide(g, sprite);
      break;
    case 7:
    case 8:
      ModelSpriteRecordTrail(g, sprite);
      break;
    default:
      break;
  }
}

}  // namespace game

// ModelSprite::Record: r3 the sprite, r4 the camera pass index.
extern "C" REX_FUNC(sub_82122798) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82122798)
  game::ModelSpriteRecord(g, At<ModelSprite>(ctx.r3.u32), ctx.r4.u32);
}

// ModelSprite::RecordBits (kinds 1 and 4): r3 the sprite.
extern "C" REX_FUNC(sub_82121F38) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82121F38)
  game::ModelSpriteRecordBits(g, At<ModelSprite>(ctx.r3.u32));
}

// ModelSprite::RecordBits3 (kind 2): r3 the sprite.
extern "C" REX_FUNC(sub_821201C8) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_821201C8)
  game::ModelSpriteRecordBits3(g, At<ModelSprite>(ctx.r3.u32));
}

// ModelSprite::RecordTwinkle (kinds 3-5): r3 the sprite.
extern "C" REX_FUNC(sub_82120A28) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82120A28)
  game::ModelSpriteRecordTwinkle(g, At<ModelSprite>(ctx.r3.u32));
}

// ModelSprite::RecordWide (kinds 5 and 6): r3 the sprite.
extern "C" REX_FUNC(sub_82120D78) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82120D78)
  game::ModelSpriteRecordWide(g, At<ModelSprite>(ctx.r3.u32));
}

// ModelSprite::RecordTrail (kinds 7 and 8): r3 the sprite.
extern "C" REX_FUNC(sub_82121440) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82121440)
  game::ModelSpriteRecordTrail(g, At<ModelSprite>(ctx.r3.u32));
}

// ---- Trail::Record ----------------------------------------------------------------------

namespace game {
namespace {

constexpr uint32_t kTrailFrame = 136656;
constexpr uint32_t kMarksAt = 288;     // The two sprite lists in the frame.
constexpr uint32_t kJoinsAt = 68384;
constexpr uint32_t kTrailTextureCoord = 4;  // Every quad's first texture coordinate word.

// SpriteList::Reset (sub_82129320).
void ResetSpriteList(Guest& g, OverlaySpriteList* list) { g.Call(sub_82129320, guest::AddressOf(list)); }

// One of a vector's two doublewords as a by-value argument (ld).
uint64_t Doubleword(const Vector& v, int half) {
  const u32_be* words = reinterpret_cast<const u32_be*>(&v) + half * 2;
  return (uint64_t(uint32_t(words[0])) << 32) | uint32_t(words[1]);
}

// The x, y, z dot product of two vectors on the vector unit.
float Dot3(Guest& g, simde__m128 a, simde__m128 b) {
  g.ctx.fpscr.enableFlushModeUnconditional();
  const float dot = LaneX(simde_mm_dp_ps(a, b, 0xEF));
  g.ctx.fpscr.disableFlushModeUnconditional();
  return dot;
}

// `edge` moved back by `delta` (x, y, z), w 1.
Vector MovedBack(const Vector& edge, float dx, float dy, float dz) {
  return Vector{edge.x - dx, edge.y - dy, edge.z - dz, 1.0f};
}

// Adds a quad to the list with the point's color and texture coordinate.
void AddTrailQuad(OverlaySpriteList* list, uint32_t index, const TrailPoint* point, const Vector& a,
                  const Vector& b, const Vector& c, const Vector& d) {
  Vector* corners = &list->corners[index * 4];
  corners[0] = a;
  corners[1] = b;
  corners[2] = c;
  corners[3] = d;
  for (uint32_t k = 0; k < 4; k++) {
    for (uint32_t w = 0; w < 4; w++) {
      list->colors[index * 4 + k][w] = uint32_t(point->flags[w]);
    }
  }
  list->texture_coords[0][index] = kTrailTextureCoord;
  list->texture_coords[1][index] = uint32_t(point->texture_coord);
}

}  // namespace

// Trail::Record (sub_82129468, slot 7; `view` the camera pass index): with
// two points or more, two sprite lists on the stack (render mode 1, the
// trail's first texture): the marks and the joins. From the oldest point,
// each point and the next (wrapping after the capacity's last) make a quad
// when the next is a tick younger and the first is joined (else the next is
// marked broken), the next is not behind the pass's eye, has aged and turns
// less than a right angle from the first. Trail::TurnSide picks the quad:
// straight on, the four edges; turning, the next's edges with the side on
// the inside moved back by its own step, the outer corner then also joined
// to the first's edges in the joins. At most 500 quads a list; then both
// lists drawn at the trail's layer.
void TrailRecord(Guest& g, Trail* trail, uint32_t view) {
  guest::StackFrame frame(g.ctx, kTrailFrame);  // Sprite lists: the stack probe's pages too.
  if (trail->count < 2) {
    return;
  }
  const CameraPass* pass = guest::Element<CameraPass>(kCameraPasses, view);
  const uint32_t base = guest::AddressOf(trail);
  uint32_t next_at = base + ((uint32_t(int32_t(trail->head)) + 1) << 7);
  OverlaySpriteList* marks = At<OverlaySpriteList>(frame.Local(kMarksAt));
  OverlaySpriteList* joins = At<OverlaySpriteList>(frame.Local(kJoinsAt));
  ResetSpriteList(g, marks);
  ResetSpriteList(g, joins);
  marks->render_mode = 1;
  marks->count = 0;
  marks->texture = *At<u32_be>(trail->textures);
  joins->render_mode = 1;
  joins->count = 0;
  joins->texture = *At<u32_be>(trail->textures);

  uint32_t mark_count = 0;
  uint32_t join_count = 0;
  for (int32_t i = 0; i < trail->count; i++) {
    const TrailPoint* first = At<TrailPoint>(next_at);
    const uint32_t last = base + (uint32_t(int32_t(trail->capacity)) << 7);
    next_at = next_at == last ? guest::AddressOf(trail->points) : next_at + sizeof(TrailPoint);
    TrailPoint* next = At<TrailPoint>(next_at);
    if (uint32_t(int32_t(next->life)) - uint32_t(int32_t(first->life)) != 1 || first->joint == 0) {
      next->broken = 1;
      continue;
    }
    g.ctx.fpscr.disableFlushMode();
    const Vector from_eye{next->position.x - pass->eye.x, next->position.y - pass->eye.y,
                          next->position.z - pass->eye.z, 1.0f};
    if (Dot3(g, Lanes(from_eye), LoadAtBoundary(&pass->forward)) < 0.0f || next->aged == 0 ||
        Dot3(g, LoadAtBoundary(&next->step), LoadAtBoundary(&first->step)) < 0.0f) {
      continue;
    }
    const int32_t side = int32_t(g.Call(sub_821293A0, Doubleword(next->step, 0),  // Trail::TurnSide
                                        Doubleword(next->step, 1), Doubleword(first->step, 0),
                                        Doubleword(first->step, 1)));
    g.ctx.fpscr.disableFlushMode();
    Vector corners[4];
    bool joined = true;
    if (side == -1) {
      const float dx = next->left.x - first->left.x;
      const float dy = next->left.y - first->left.y;
      const float dz = next->left.z - first->left.z;
      corners[0] = next->left;
      corners[1] = MovedBack(next->left, dx, dy, dz);
      corners[2] = next->right;
      corners[3] = MovedBack(next->right, dx, dy, dz);
    } else if (side == 1) {
      const float dx = next->right.x - first->right.x;
      const float dy = next->right.y - first->right.y;
      const float dz = next->right.z - first->right.z;
      corners[0] = next->right;
      corners[1] = MovedBack(next->right, dx, dy, dz);
      corners[2] = next->left;
      corners[3] = MovedBack(next->left, dx, dy, dz);
    } else {
      corners[0] = next->left;
      corners[1] = first->left;
      corners[2] = next->right;
      corners[3] = first->right;
      joined = false;
    }
    AddTrailQuad(marks, mark_count, next, corners[0], corners[1], corners[2], corners[3]);
    mark_count++;
    if (joined) {
      AddTrailQuad(joins, join_count, next, corners[3], first->left, corners[3], first->right);
      join_count++;
    }
    if (mark_count > OverlaySpriteList::kSprites - 1 || join_count > OverlaySpriteList::kSprites - 1) {
      break;
    }
  }
  marks->count = mark_count;
  joins->count = join_count;
  uint32_t layer = g.Call(sub_82126038, base, view);  // Overlay::LayerFor
  g.Call(sub_82128D10, guest::AddressOf(marks), guest::AddressOf(pass), layer);  // SpriteList::Draw
  layer = g.Call(sub_82126038, base, view);
  g.Call(sub_82128D10, guest::AddressOf(joins), guest::AddressOf(pass), layer);
}

}  // namespace game

// Trail::Record: r3 the trail, r4 the camera pass index.
extern "C" REX_FUNC(sub_82129468) {
  SBX_RACE_OVERLAYS_FALLBACK(sub_82129468)
  game::TrailRecord(g, At<Trail>(ctx.r3.u32), ctx.r4.u32);
}
