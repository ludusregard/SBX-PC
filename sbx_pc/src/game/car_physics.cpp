// Native car physics set-ups and accessors:
// constructors, collision surface values, vehicle input setters, wheel
// surface values and wheel record copies. The flag also covers
// vehicle_step.cpp, vehicle_setup.cpp, rigid_body.cpp and collision_world.cpp.
//
// The game's vector constructor sets w (0.0 for directions, 1.0 for points);
// the constructors here do the same per member.

#include "base/settings.h"
#include "game/collision.h"
#include "game/math.h"
#include "game/matrix_math.h"
#include "game/physics.h"
#include "game/vehicle.h"

#include <cmath>
#include <cstddef>
#include <cstring>


namespace {
using game::SetCarDataDefaults;
using game::CollisionSurfacesReset;
using game::ConstructCollisionObject;

using game::CarData;
using game::CollisionObject;
using game::CollisionSurfaces;
using game::Matrix;
using game::RigidBody;
using game::Vector;
using game::VehicleDynamics;
using game::Wheel;
using guest::At;
using guest::f32_be;
using guest::Guest;

constexpr uint32_t kCollisionObjectVtable = 0x82002A74;


float Clamp01(float v) {
  // A NaN is kept as it is.
  if (v < 0.0f) {
    return 0.0f;
  }
  return v > 1.0f ? 1.0f : v;
}

void Set(Vector& v, float x, float y, float z, float w) {
  v.x = x;
  v.y = y;
  v.z = z;
  v.w = w;
}

// Vehicle::Vehicle
void ConstructVehicleDynamics(Guest& g, VehicleDynamics* d) {
  for (Vector& v : d->body_rows) {
    v.w = 0.0f;
  }
  d->angular_velocity.w = 0.0f;
  for (Vector& v : d->unknown_96) {
    v.w = 0.0f;
  }
  for (Vector& v : d->unknown_352) {
    v.w = 0.0f;
  }
  d->unknown_400.w = 0.0f;
  for (Wheel& wheel : d->wheels) {
    wheel.mount_point.w = 0.0f;
    wheel.position.w = 0.0f;
    wheel.ground_normal.w = 0.0f;
    wheel.side_axis.w = 0.0f;
    wheel.forward_axis.w = 0.0f;
    wheel.contact_point.w = 0.0f;
    wheel.contact_velocity.w = 0.0f;
  }
  for (Vector& v : d->unknown_1888) {
    v.w = 0.0f;
  }
  for (Vector& v : d->unknown_2016) {
    v.w = 0.0f;
  }
  d->body_force.w = 0.0f;
  d->body_torque.w = 0.0f;
  for (Vector& v : d->unknown_2528) {
    v.w = 0.0f;
  }
  for (Vector& v : d->axes_3168) {
    v.w = 0.0f;
  }
  for (Matrix* m : {&d->matrix_3248, &d->matrix_3312}) {
    m->right.w = 1.0f;
    m->up.w = 1.0f;
    m->forward.w = 1.0f;
    m->position.w = 1.0f;
  }
  d->body = nullptr;
  d->collision_object = nullptr;
  d->other_object = 0;
  game::ResetVehicle(g, d);  // Vehicle::SetUp
  d->unknown_2624 = 0;
}

void ConstructRigidBody(Guest& g, RigidBody* body) {
  for (Vector* v : {&body->unknown_16, &body->velocity, &body->force, &body->angular_velocity,
                    &body->torque, &body->unknown_144, &body->momentum, &body->unknown_192,
                    &body->position, &body->inertia, &body->inverse_inertia,
                    &body->unknown_400, &body->unknown_480, &body->unknown_496}) {
    v->w = 0.0f;
  }
  game::RigidBodyReset(g, body);
}

void InitCollisionShape(game::CollisionShape* shape) {
  shape->bounds_low.w = 0.0f;
  shape->shape = nullptr;
  shape->bounds_high.w = 0.0f;
  shape->previous = nullptr;
  shape->current = nullptr;
}

// Each collision surface value's slots for the three surface kinds and the
// default. Getters and setters use different defaults only for D, as in the
// game.
struct SurfaceValue {
  int kind_slots[3];  // Bits 0x01000000, 0x02000000, 0x04000000.
  int get_default;
  int set_default;
  float reset;  // After CollisionSurfaces::Reset.
};
constexpr SurfaceValue kSurfaceA{{12, 5, 10}, 3, 3, 0.5f};
constexpr SurfaceValue kSurfaceB{{1, 13, 11}, 6, 6, 1.0f};
constexpr SurfaceValue kSurfaceC{{7, 8, 4}, 0, 0, 0.5f};
constexpr SurfaceValue kSurfaceD{{2, 14, 15}, 6, 9, 1.0f};
constexpr uint32_t kKindBits[3] = {0x01000000, 0x02000000, 0x04000000};

CollisionSurfaces* Surfaces() { return At<CollisionSurfaces>(game::kCollisionSurfaces); }

float SurfaceGet(const SurfaceValue& value, uint32_t bits) {
  for (int kind = 0; kind < 3; kind++) {
    if (bits & kKindBits[kind]) {
      return Surfaces()->slots[value.kind_slots[kind]];
    }
  }
  return Surfaces()->slots[value.get_default];
}

void SurfaceSet(const SurfaceValue& value, uint32_t bits, float v) {
  if (bits & (kKindBits[0] | kKindBits[1] | kKindBits[2])) {
    Surfaces()->slots[value.set_default] = v;
  }
  for (int kind = 0; kind < 3; kind++) {
    if (bits & kKindBits[kind]) {
      Surfaces()->slots[value.kind_slots[kind]] = v;
    }
  }
}

// A wheel's surface record; front and rear have their own.
const f32_be* SurfaceRecord(VehicleDynamics* d, uint32_t wheel) {
  if (d->has_surfaces == 0) {
    return nullptr;
  }
  const uint32_t surface = d->wheels[wheel].surface;
  const bool front = wheel == 0 || wheel == 1;
  // The surface's kind indexes past the arrays' ends as the game's does.
  const uint32_t record = *guest::Element<guest::u32_be>(
      guest::AddressOf(front ? d->front_surfaces : d->rear_surfaces), surface);
  return At<f32_be>(record);
}

// Reverse throttle and handbrake ramp: up to 1.0 while held, off at once on
// release.
void Ramp(f32_be& value, float rate, bool held, double step) {
  if (!held) {
    value = 0.0f;
    return;
  }
  value = float(std::fma(double(rate), step, double(float(value))));
  if (value > 1.0f) {
    value = 1.0f;
  }
}

// Skips the blocks the game's copy leaves out (+18, +40, +100) and the last
// two words.
void CopyWheel(Wheel* to, const Wheel* from) {
  to->travel = from->travel;
  to->travel_speed = from->travel_speed;
  to->suspension_force = from->suspension_force;
  to->travel_previous = from->travel_previous;
  to->unknown_16 = from->unknown_16;
  to->on_ground = from->on_ground;
  to->ground_handle = from->ground_handle;
  to->lateral_offset = from->lateral_offset;
  to->angle = from->angle;
  to->camber = from->camber;
  to->toe = from->toe;
  to->rotation = from->rotation;
  to->mount_point = from->mount_point;
  to->position = from->position;
  to->ground_distance = from->ground_distance;
  to->ground_normal = from->ground_normal;
  to->side_axis = from->side_axis;
  to->forward_axis = from->forward_axis;
  to->contact_point = from->contact_point;
  // From the surface to the slip speed.
  std::memcpy(&to->surface, &from->surface,
              offsetof(Wheel, unknown_360) - offsetof(Wheel, surface));
}

// Vehicle::SetGearValues: reverse counts as neutral, neutral as first.
int GearIndex(int32_t gear) {
  if (gear == -1) {
    return 0;
  }
  return gear == 0 ? 1 : gear;
}

}  // namespace

#define SBX_CAR_PHYSICS_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();                 \
  Guest g(ctx, base);

namespace game {

void VehicleRampReverseThrottle(VehicleDynamics* d, bool held, double step) {
  Ramp(d->reverse_throttle, d->car_data->reverse_throttle_rate, held, step);
}
void VehicleRampHandbrake(VehicleDynamics* d, bool held, double step) {
  Ramp(d->handbrake, d->car_data->handbrake_rate, held, step);
}

void VehicleSetValue2388(VehicleDynamics* d, double value, uint8_t flag) {
  d->unknown_2388 = Clamp01(float(value));
  d->unknown_2385 = flag;
  d->unknown_2396 = Clamp01(float(std::fma(-value, double(0.9f), 1.0)));
}

// Vehicle::SurfaceValue: 0 off any surface.
float VehicleSurfaceValue(VehicleDynamics* d, uint32_t wheel) {
  const f32_be* record = SurfaceRecord(d, wheel);
  return record != nullptr ? float(record[0]) : 0.0f;
}

// RigidBody::SetInertia
void RigidBodySetInertia(Guest& g, RigidBody* body, const Vector* inertia) {
  body->inertia.x = inertia->x;
  body->inertia.y = inertia->y;
  body->inertia.z = inertia->z;
  body->inverse_inertia.x = 1.0f / body->inertia.x;
  body->inverse_inertia.y = 1.0f / body->inertia.y;
  body->inverse_inertia.z = 1.0f / body->inertia.z;
  game::RigidBodyUpdateOrientation(g, body);  // RigidBody::UpdateOrientation
}

void RigidBodySetCenterOfMassPosition(Guest& g, RigidBody* body, const Vector* position) {
  g.ctx.fpscr.disableFlushMode();
  game::vec::SetTranslation(body->orientation, *position);  // Matrix::SetTranslation
  game::RigidBodyUpdateOrigin(g, body);
}

// RigidBody::SetVelocity: stored as momentum.
void RigidBodySetVelocity(Guest& g, RigidBody* body, const Vector* velocity) {
  g.ctx.fpscr.disableFlushMode();
  Vector scaled;
  game::vec::Scaled(scaled, *velocity, double(float(body->mass)));
  body->momentum = scaled;
  game::RigidBodyUpdateVelocity(g, body);
}

// Vehicle::SetGearValues
void VehicleSetGearValues(VehicleDynamics* d) {
  CarData* data = d->car_data;
  const int gear = GearIndex(d->gear);
  // The gearbox's two tables and their scales.
  const float ratio_a = data->drivetrain[74 + gear] * data->drivetrain[83];
  const float ratio_b = data->drivetrain[58 + gear] * data->drivetrain[69];
  d->unknown_2324 = d->engine_inertia;
  d->unknown_2320 = 0.0f;
  d->unknown_2312 = d->driven_wheel_inertia + d->engine_inertia;
  d->gear_value_2304 = std::fabs(ratio_a);
  d->gear_value_2308 = ratio_b;
}

// CarData::CarData
uint32_t CarDataConstruct(Guest& g, CarData* data) {
  for (Vector& v : data->unknown_32) {
    v.w = 0.0f;
  }
  data->unknown_1760.w = 0.0f;
  data->unknown_1776.w = 0.0f;
  game::SetCarDataDefaults(data);  // CarData::SetDefaults
  return guest::AddressOf(data);
}

// Vehicle::Vehicle
uint32_t VehicleConstruct(Guest& g, VehicleDynamics* d) {
  ConstructVehicleDynamics(g, d);
  return guest::AddressOf(d);
}

// Vehicle::RefreshFromBody: sub_820B12B0 is still recompiled.
void VehicleRefreshFromBody(Guest& g, VehicleDynamics* d) {
  game::SyncVehicleFromBody(g, d);
  game::VehicleProbeGround(g, *d);
  game::VehicleUpdateWheelAxes(g, *d);
}

// RigidBody::SetOrientation
void RigidBodySetOrientation(Guest& g, RigidBody* body, Vector* rotation) {
  body->rotation = *rotation;
  game::QuaternionNormalizeSelf(g, &body->rotation);  // Quaternion::Normalize
  game::RigidBodyUpdateOrientation(g, body);
  game::RigidBodyUpdateOrigin(g, body);
}

// CollisionObject::~CollisionObject
void CollisionObjectDestruct(Guest& g, CollisionObject* object) {
  object->vtable = kCollisionObjectVtable;
  object->unknown_268 = 0;
  game::CollisionShapeDestruct(g, &object->shape);  // CollisionShape::~CollisionShape
}

void ConstructCollisionObject(CollisionObject* object) {
  object->vtable = kCollisionObjectVtable;
  InitCollisionShape(&object->shape);
  object->unknown_160[0].w = 0.0f;
  object->unknown_160[1].w = 0.0f;
  object->size.w = 0.0f;
  object->unknown_304.w = 0.0f;
}

void CollisionSurfacesReset() {
  for (const SurfaceValue* value : {&kSurfaceA, &kSurfaceB, &kSurfaceC, &kSurfaceD}) {
    for (int slot : value->kind_slots) {
      Surfaces()->slots[slot] = value->reset;
    }
    Surfaces()->slots[value->get_default] = value->reset;
    Surfaces()->slots[value->set_default] = value->reset;
  }
}

// CarData::SetDefaults: values before the spec is applied.
void SetCarDataDefaults(CarData* data) {
  Set(data->unknown_0, 1.0f, 1.0f, 1.0f, 1.0f);
  Set(data->unknown_32[0], 1.0f, 1.0f, 1.0f, 0.0f);
  Set(data->unknown_32[2], 1.0f, 1.0f, 1.0f, 0.0f);
  data->unknown_32[3] = *At<Vector>(game::kZeroVector);
  data->unknown_32[5] = *At<Vector>(game::kZeroVector);
  data->handbrake_rate = 0.0f;
  data->unknown_132[0] = 0.0f;
  data->unknown_132[1] = 0.0f;
  data->unknown_180 = 0.0f;
  data->unknown_264[0] = 0.0f;
  data->unknown_264[1] = 0.0f;
  for (f32_be& v : data->unknown_276) {
    v = 0.0f;
  }
  data->unknown_316 = 1.0f;
  data->unknown_320 = 2.8f;
  data->unknown_324 = 0.0f;
  data->unknown_332 = 0.0f;
  for (game::CarAxle& axle : data->axles) {
    std::memset(&axle, 0, sizeof(axle));
    axle.unknown_152 = 1.0f;
    axle.unknown_160 = 1.0f;
    axle.unknown_164 = 1.0f;
  }
  for (f32_be& v : data->unknown_880) {
    v = 0.0f;
  }
  data->reverse_throttle_rate = 0.0f;
  for (f32_be& v : data->drivetrain) {
    v = 0.0f;
  }
  Set(data->unknown_1704, 0.0f, 0.0f, 0.0f, 0.0f);
  for (f32_be& v : data->unknown_1720) {
    v = 0.0f;
  }
  for (f32_be& v : data->unknown_1736) {
    v = 0.0f;
  }
  data->unknown_1748 = 0.0f;
  data->unknown_1756 = 0.0f;
  Set(data->unknown_1760, -0.5f, -0.5f, -0.5f, 0.0f);
  Set(data->unknown_1776, 0.5f, 0.5f, 0.5f, 0.0f);
  data->unknown_1792[0] = 0.0f;
  data->unknown_1792[1] = 0.0f;
  for (f32_be& v : data->unknown_1808) {
    v = 0.0f;
  }
}

void MatrixCopy(Matrix* to, const Matrix* from) { *to = *from; }

void RigidBodySetFloat48(RigidBody* body, const f32_be* value) { body->unknown_48 = *value; }

RigidBody* RigidBodyConstruct(Guest& g, RigidBody* body) {
  ::ConstructRigidBody(g, body);
  return body;
}

}  // namespace game

// CarData::SetDefaults
extern "C" GUEST_FUNC(sub_820AEBA0) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820AEBA0)
  SetCarDataDefaults(At<CarData>(ctx.r3.u32));
}

// CarData::CarData
extern "C" GUEST_FUNC(sub_820AEE68) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820AEE68)
  ctx.r3.u64 = game::CarDataConstruct(g, At<CarData>(ctx.r3.u32));
}

// Vehicle::Vehicle
extern "C" GUEST_FUNC(sub_820B4160) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B4160)
  ctx.r3.u64 = game::VehicleConstruct(g, At<VehicleDynamics>(ctx.r3.u32));
}

// CollisionSurfaces::Reset: r3 the table's owner. Returns it.
extern "C" GUEST_FUNC(sub_820BC280) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820BC280)
  CollisionSurfacesReset();
}

// CollisionWorld::ResetSurfaces
extern "C" GUEST_FUNC(sub_820BC398) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820BC398)
  game::CollisionSurfacesReset();  // CollisionSurfaces::Reset
}

// CollisionShape::Init: returns r3.
extern "C" GUEST_FUNC(sub_820BA8D0) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820BA8D0)
  InitCollisionShape(At<game::CollisionShape>(ctx.r3.u32));
}

// CollisionObject::CollisionObject: returns r3.
extern "C" GUEST_FUNC(sub_820B7988) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B7988)
  ConstructCollisionObject(At<CollisionObject>(ctx.r3.u32));
}

// CollisionObject::~CollisionObject
extern "C" GUEST_FUNC(sub_820B79E0) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B79E0)
  game::CollisionObjectDestruct(g, At<CollisionObject>(ctx.r3.u32));
}

// RigidBody::RigidBody: returns r3.
extern "C" GUEST_FUNC(sub_820B77C8) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B77C8)
  ctx.r3.u64 = guest::AddressOf(game::RigidBodyConstruct(g, At<RigidBody>(ctx.r3.u32)));
}

// Vehicle::RefreshFromBody
extern "C" GUEST_FUNC(sub_820B6180) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B6180)
  game::VehicleRefreshFromBody(g, At<VehicleDynamics>(ctx.r3.u32));
}

// Collision surface getters (r3 bits, value in f1) and setters (r4 bits, f1
// value). OfA to OfD are the getters again.
#define SBX_SURFACE_GET(address, value)                       \
  extern "C" GUEST_FUNC(sub_##address) {                      \
    SBX_CAR_PHYSICS_FALLBACK(sub_##address)                   \
    ctx.f1.f64 = double(SurfaceGet(value, ctx.r3.u32));       \
  }
#define SBX_SURFACE_SET(address, value)                       \
  extern "C" GUEST_FUNC(sub_##address) {                      \
    SBX_CAR_PHYSICS_FALLBACK(sub_##address)                   \
    SurfaceSet(value, ctx.r4.u32, float(ctx.f1.f64));         \
  }

SBX_SURFACE_GET(820BC040, kSurfaceA)  // CollisionSurface::A
SBX_SURFACE_SET(820BC160, kSurfaceA)  // CollisionSurface::SetA
SBX_SURFACE_GET(820BC088, kSurfaceB)  // CollisionSurface::B
SBX_SURFACE_SET(820BC1A8, kSurfaceB)  // CollisionSurface::SetB
SBX_SURFACE_GET(820BC0D0, kSurfaceC)  // CollisionSurface::C
SBX_SURFACE_SET(820BC1F0, kSurfaceC)  // CollisionSurface::SetC
SBX_SURFACE_GET(820BC118, kSurfaceD)  // CollisionSurface::D
SBX_SURFACE_SET(820BC238, kSurfaceD)  // CollisionSurface::SetD
SBX_SURFACE_GET(820BC378, kSurfaceC)  // CollisionSurface::OfC
SBX_SURFACE_GET(820BC380, kSurfaceD)  // CollisionSurface::OfD
SBX_SURFACE_GET(820BC388, kSurfaceA)  // CollisionSurface::OfA
SBX_SURFACE_GET(820BC390, kSurfaceB)  // CollisionSurface::OfB

#undef SBX_SURFACE_GET
#undef SBX_SURFACE_SET

// Vehicle::SetBrake, SetHandbrake and SetThrottle: the clamped input is left
// in f1.
#define SBX_INPUT_SETTER(address, field)                                  \
  extern "C" GUEST_FUNC(sub_##address) {                                  \
    SBX_CAR_PHYSICS_FALLBACK(sub_##address)                               \
    const float input = Clamp01(float(ctx.f1.f64));                       \
    At<VehicleDynamics>(ctx.r3.u32)->field = input;                       \
    ctx.f1.f64 = double(input);                                           \
  }

SBX_INPUT_SETTER(820B3CA0, brake)

float game::VehicleSetHandbrake(VehicleDynamics* vehicle, float input) {
  input = Clamp01(input);
  vehicle->handbrake = input;
  return input;
}

extern "C" GUEST_FUNC(sub_820B3CD0) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B3CD0)
  ctx.f1.f64 = double(game::VehicleSetHandbrake(At<VehicleDynamics>(ctx.r3.u32),
                                                float(ctx.f1.f64)));
}

SBX_INPUT_SETTER(820B3D00, throttle)

#undef SBX_INPUT_SETTER

// Vehicle::SetValue2388: f1 value, r4 flag.
extern "C" GUEST_FUNC(sub_820B3AB8) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B3AB8)
  game::VehicleSetValue2388(At<VehicleDynamics>(ctx.r3.u32), ctx.f1.f64, uint8_t(ctx.r4.u32));
}

// Vehicle::SetGearValues
extern "C" GUEST_FUNC(sub_820B3B28) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B3B28)
  game::VehicleSetGearValues(At<VehicleDynamics>(ctx.r3.u32));
}

// Vehicle::RampReverseThrottle and RampHandbrake: r4 held, f1 step length.
extern "C" GUEST_FUNC(sub_820B0360) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B0360)
  VehicleDynamics* d = At<VehicleDynamics>(ctx.r3.u32);
  Ramp(d->reverse_throttle, d->car_data->reverse_throttle_rate, (ctx.r4.u32 & 0xFF) != 0,
       ctx.f1.f64);
}

extern "C" GUEST_FUNC(sub_820B03A8) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B03A8)
  VehicleDynamics* d = At<VehicleDynamics>(ctx.r3.u32);
  Ramp(d->handbrake, d->car_data->handbrake_rate, (ctx.r4.u32 & 0xFF) != 0, ctx.f1.f64);
}

// Vehicle::SurfaceValue: r4 the wheel.
extern "C" GUEST_FUNC(sub_820B03F0) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B03F0)
  ctx.f1.f64 = double(game::VehicleSurfaceValue(At<VehicleDynamics>(ctx.r3.u32), ctx.r4.u32));
}

// Surface values a wheel keeps; also returned in f1.
#define SBX_SURFACE_VALUE(address, index, fallback, field)                     \
  extern "C" GUEST_FUNC(sub_##address) {                                       \
    SBX_CAR_PHYSICS_FALLBACK(sub_##address)                                    \
    VehicleDynamics* d = At<VehicleDynamics>(ctx.r3.u32);                      \
    const uint32_t wheel = ctx.r4.u32;                                         \
    const f32_be* record = SurfaceRecord(d, wheel);                            \
    const float value = record != nullptr ? float(record[index]) : (fallback); \
    guest::Element<Wheel>(guest::AddressOf(d->wheels), wheel)->field = value;  \
    ctx.f1.f64 = double(value);                                                \
  }

SBX_SURFACE_VALUE(820B0448, 5, 0.0f, surface_value_20)  // Vehicle::SurfaceValue20
SBX_SURFACE_VALUE(820B04A0, 3, 1.0f, surface_value_12)  // Vehicle::SurfaceValue12
SBX_SURFACE_VALUE(820B04F8, 4, 1.0f, surface_value_16)  // Vehicle::SurfaceValue16

#undef SBX_SURFACE_VALUE

// Wheel::Copy: r4 into r3. Returns r3.
extern "C" GUEST_FUNC(sub_820B0938) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B0938)
  CopyWheel(At<Wheel>(ctx.r3.u32), At<Wheel>(ctx.r4.u32));
}

// WheelRecord2::Copy: r4's 120 bytes into r3. Returns r3.
extern "C" GUEST_FUNC(sub_820B0BA8) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B0BA8)
  struct WheelRecord2 {
    guest::u32_be words[30];
  };
  *At<WheelRecord2>(ctx.r3.u32) = *At<WheelRecord2>(ctx.r4.u32);
}

// RigidBody::SetCenterOfMassPosition
extern "C" GUEST_FUNC(sub_820B7050) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B7050)
  game::RigidBodySetCenterOfMassPosition(g, At<RigidBody>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// RigidBody::SetOrientation
extern "C" GUEST_FUNC(sub_820B7088) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B7088)
  game::RigidBodySetOrientation(g, At<RigidBody>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// RigidBody::SetVelocity: stored as momentum.
extern "C" GUEST_FUNC(sub_820B70D8) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B70D8)
  RigidBody* body = At<RigidBody>(ctx.r3.u32);
  ctx.f1.f64 = double(float(body->mass));  // Left in f1, as the original.
  game::RigidBodySetVelocity(g, body, At<Vector>(ctx.r4.u32));
}

// RigidBody::SetInertia
extern "C" GUEST_FUNC(sub_820B7120) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B7120)
  game::RigidBodySetInertia(g, At<RigidBody>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// Matrix::Copy, the physics' own: r4 into r3. Returns r3.
extern "C" GUEST_FUNC(sub_820AFA60) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820AFA60)
  game::MatrixCopy(At<Matrix>(ctx.r3.u32), At<Matrix>(ctx.r4.u32));
}

// RigidBody::SetFloat48: r4 the value's address. Returns r3.
extern "C" GUEST_FUNC(sub_820B6730) {
  SBX_CAR_PHYSICS_FALLBACK(sub_820B6730)
  game::RigidBodySetFloat48(At<RigidBody>(ctx.r3.u32), At<f32_be>(ctx.r4.u32));
}
