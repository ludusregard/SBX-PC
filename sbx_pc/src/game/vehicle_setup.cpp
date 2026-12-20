// The vehicle's set-ups: the car data from a car and
// the vehicle's physics body, box and gearing.
//
// Every tick runs on these numbers, so every float step is the original's, in
// its order. The C runtime, operator new/delete, the rigid body's and
// collision object's set-ups and the step functions stay recompiled.
//
// The original builds its tuning tables on its stack frames and reads them
// unchecked: a level past a table reads what the frames hold there. SetupFromCar,
// ApplyTuning and ApplySettings keep those frames at the original's offsets.

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/matrix_math.h"
#include "game/memory.h"
#include "game/part_catalog.h"
#include "game/physics.h"
#include "game/race_setup.h"
#include "game/tuning_data.h"
#include "game/vehicle.h"
#include "game/vehicle_accessors.h"
#include "launcher/part_tables.h"
#include "renderer/buffers.h"

#include <bit>
#include <climits>
#include <cmath>


namespace {

using game::AeroPart;
using game::AeroPart36;
using game::AxleNumbers;
using game::Car;
using game::CarAxle;
using game::CarData;
using game::CarSettings;
using game::CarSetup;
using game::CarWheelSetup;
using game::EngineStage;
using game::Matrix;
using game::RigidBody;
using game::SpecBlock2;
using game::SpecBlock1;
using game::TireNumbers;
using game::Tire;
using game::Vector;
using game::VehicleAxle;
using game::VehicleDynamics;
using game::VehicleDynamics;
using game::Wheel;
using guest::AddressOf;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::GuestFrame;
using guest::i32_be;
using guest::u32_be;
using u64_be = guest::be<uint64_t>;


// --- Helpers ---

// a * b + c, a * b - c and c - a * b, each rounded once from the double result.
float MulAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
float MulSub(float a, float b, float c) { return float(std::fma(double(a), double(b), -double(c))); }
float NegMulSub(float a, float b, float c) { return -MulSub(a, b, c); }

// A product with a callee's double result, rounded once.
float Product(float a, double b) { return float(double(a) * b); }

// A NaN is kept.
float Clamp01(float v) {
  if (v < 0.0f) {
    return 0.0f;
  }
  return v > 1.0f ? 1.0f : v;
}

// Flush to zero off after a call, as the original sets it.
void Scalar(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

double FloatResult(Guest& g) { return g.ctx.f1.f64; }

// A float function: `f1` in f1, its result left in f1 and flush to zero off
// after, as the original's calls.
template <typename Run>
double FloatCall(Guest& g, double f1, Run run) {
  g.ctx.f1.f64 = f1;
  g.ctx.f1.f64 = run(f1);
  Scalar(g);
  return g.ctx.f1.f64;
}

double Sin(Guest& g, float angle) {
  g.ctx.f1.f64 = double(angle);
  g.ctx.f1.f64 = game::crt::Sin(g, g.ctx.f1.f64);
  Scalar(g);
  return FloatResult(g);
}
double Cos(Guest& g, float angle) {
  g.ctx.f1.f64 = double(angle);
  g.ctx.f1.f64 = game::crt::Cos(g, g.ctx.f1.f64);
  Scalar(g);
  return FloatResult(g);
}

void VectorCopy(Guest& g, Vector* to, const Vector* from) {
  game::Vec4Copy(to, from);  // Vec4::Copy
  Scalar(g);
}

VehicleDynamics& View(VehicleDynamics* d) { return *reinterpret_cast<VehicleDynamics*>(d); }

CarSettings& Settings(Car& car) { return *reinterpret_cast<CarSettings*>(&car.settings); }
CarSetup& Tuning(Car& car) { return *reinterpret_cast<CarSetup*>(&car.setup); }
SpecBlock1& Block1(Car& car) { return *reinterpret_cast<SpecBlock1*>(&car.setup.block1); }
EngineStage& Engine(Car& car) { return *reinterpret_cast<EngineStage*>(&car.setup.engine); }

// The settings screen's offsets are signed bytes.
float SettingOffset(const CarSettings& settings, int index) {
  return float(double(int64_t(int8_t(settings.levels[index]))));
}

// Vehicle::GetRecord1888 (sub_820C4360): the car's spec block 2.
SpecBlock2* SpecBlock2Of(Guest& g, Car& car) {
  SpecBlock2* spec = game::CarSpecSheet(&car);  // Car::Record1888
  Scalar(g);
  return spec;
}

constexpr float kDegreesToRadians = 0.0174532924f;
constexpr float kRadiansToDegrees = 57.2957764f;
constexpr float kGravity = 9.8f;
constexpr uint32_t kZeroVector = game::kZeroVector;
// The wheels' camber axis (writable data, read each time).
constexpr uint32_t kWheelAxis = 0x826281C0;
// A body's speed cap (Vehicle::SetUpPhysics hands its address over).
constexpr uint32_t kBodySpeedCap = 0x82002954;
// Writable data.
constexpr uint32_t kEngineInertiaScale = 0x825F0CA4;

// --- CarData::FillAxle ---

void FillAxle(CarData& data, const TireNumbers& tire, bool front) {
  CarAxle& axle = data.axles[front ? 0 : 1];
  // The slip curves: a height over a width, kept as scales.
  const float inverse_b = 1.0f / tire.grip_b;
  axle.grip_a_scale = inverse_b * tire.grip_a * 2.0f;
  axle.grip_a_curve = inverse_b * inverse_b * tire.grip_a;
  axle.tire_16 = tire.tire_16;
  axle.grip_b = tire.grip_b;
  const float inverse_d = 1.0f / tire.grip_d;
  axle.grip_c_scale = inverse_d * tire.grip_c * 2.0f;
  axle.grip_c_curve = inverse_d * inverse_d * tire.grip_c;
  axle.tire_32 = tire.tire_32;
  axle.grip_d = tire.grip_d;
  axle.radius = tire.radius;
  axle.inverse_radius = 1.0f / tire.radius;
  axle.width = tire.width;
  axle.wheel_mass = tire.mass;
  axle.wear_rate = tire.tire_56;
  axle.wear_grip_loss = tire.tire_60;
  axle.grip_forward = tire.grip_forward;
  axle.grip_lateral = tire.grip_lateral;
  axle.wheel_inertia = tire.mass * tire.radius * tire.radius;
  axle.tire_72 = tire.tire_72;
  axle.tire_76 = tire.tire_76;
}

// --- CarData::ConvertUnits ---

void ConvertUnits(CarData& data) {
  constexpr float kSteeringScale = 0.75f;
  constexpr float kSixth = 0.166666672f;
  constexpr float kLiftScale = 0.000579881656f;

  const float inverse_max_rpm = 1.0f / data.max_rpm;
  data.handbrake_rate = 1.0f / data.handbrake_rate;
  data.reverse_throttle_rate = 1.0f / data.reverse_throttle_rate;
  data.steering_rate = 1.0f / (data.steering_rate * kSteeringScale * kSixth);
  data.steering_return_rate = 1.0f / (data.steering_return_rate * kSteeringScale * kSixth);

  data.max_steering_angle = data.max_steering_angle * kDegreesToRadians;
  for (CarAxle& axle : data.axles) {
    axle.camber = axle.camber * kDegreesToRadians;
    axle.camber_angle = axle.camber_angle * kDegreesToRadians;
    axle.toe = axle.toe * kDegreesToRadians;
  }
  data.front_lift = data.front_lift * kLiftScale;
  data.rear_lift = data.rear_lift * kLiftScale;
  data.downforce_front = data.downforce_front * kLiftScale;
  data.downforce_rear = data.downforce_rear * kLiftScale;

  data.idle_rpm = data.idle_rpm * inverse_max_rpm;
  float curve_sum = 0.0f;
  for (const f32_be& point : data.torque_curve) {
    curve_sum = point + curve_sum;
  }
  data.rev_limit_normalized = Clamp01(data.rev_limit * inverse_max_rpm);
  const float inertia_scale = *At<f32_be>(kEngineInertiaScale);
  data.engine_inertia = data.torque * inertia_scale * curve_sum;
  data.boost_gain = 1.0f / data.boost_gain;
  data.axle_table_184 = 1.0f / data.axle_table_184;
}

// --- CarData::Derive ---

struct DeriveTemporaries {
  Vector center_to_front;  // From the center of mass to the front axle's mount.
  Vector front_x;  // The axle's x alone.
  Vector rear_x;
  Vector wheelbase_line;  // From the front axle to the rear, normalized.
  Vector front_mount;
  Vector axle_line;  // The front to the rear axle.
  Vector rear_mount;
  Vector rear_masses;  // The body's effective mass at each mount.
  Vector roll_line;
  Vector center_to_front_unit;
  Vector front_masses;
  Vector rotations[4];  // The wheels' camber rotations.
  Vector along;  // The center's part along the axle line.
  Vector across;
  uint8_t body[528];  // A rigid body to measure the effective masses with.
};

// A quaternion about kWheelAxis.
void CamberRotation(Guest& g, Vector* out, Vector* rotation, float angle) {
  game::QuaternionFromAxisAngle(g, rotation, At<Vector>(kWheelAxis), double(angle));  // Quaternion::FromAxisAngle
  Scalar(g);
  *out = *rotation;
}

// An axle's contact point at rest.
void PlaceContactPoint(Guest& g, CarAxle& axle, float camber) {
  VectorCopy(g, &axle.point, &axle.position);
  const float camber_cos = float(Cos(g, camber));
  const float camber_sin = float(Sin(g, camber));
  const float lean = std::fabs(axle.width * camber_sin * 0.5f);
  axle.point.y = axle.point.y - MulAdd(camber_cos, axle.radius, lean);
}

// `radius` is the front axle's for every wheel, as the game has it.
void SetUpWheel(Guest& g, CarWheelSetup& setup, const CarAxle& axle, float radius, float camber,
                Vector* rotation) {
  setup.offset = NegMulSub(float(Sin(g, camber)), radius, axle.width);
  setup.camber_sin = float(Sin(g, camber));
  setup.camber_cos = float(Cos(g, camber));
  CamberRotation(g, &setup.camber_rotation, rotation, camber);
}

// Each axle's right wheel as the axle is, the left one mirrored.
void SetUpWheels(Guest& g, CarData& data, DeriveTemporaries* t, float front_camber,
                 float rear_camber) {
  constexpr float kMirror = -1.0f;
  CarAxle& front = data.axles[0];
  CarAxle& rear = data.axles[1];
  CarWheelSetup* wheels = data.wheel_setups;

  // Front: wheel 1 as the axle is, 0 mirrored.
  VectorCopy(g, &wheels[1].axle_position, &front.position);
  VectorCopy(g, &wheels[0].axle_position, &wheels[1].axle_position);
  VectorCopy(g, &wheels[1].point, &front.point);
  VectorCopy(g, &wheels[0].point, &wheels[1].point);
  SetUpWheel(g, wheels[0], front, front.radius, front_camber, &t->rotations[0]);
  wheels[1].offset = -wheels[0].offset;
  wheels[0].axle_position.z = wheels[0].axle_position.z * kMirror;
  wheels[0].point.z = wheels[0].point.z * kMirror;
  wheels[1].camber_sin = float(Sin(g, -front_camber));
  wheels[1].camber_cos = float(Cos(g, -front_camber));
  CamberRotation(g, &wheels[1].camber_rotation, &t->rotations[1], -front_camber);

  // Rear: wheels 3 and 2.
  VectorCopy(g, &wheels[3].axle_position, &rear.position);
  VectorCopy(g, &wheels[2].axle_position, &wheels[3].axle_position);
  VectorCopy(g, &wheels[3].point, &rear.point);
  VectorCopy(g, &wheels[2].point, &wheels[3].point);
  SetUpWheel(g, wheels[2], rear, front.radius, rear_camber, &t->rotations[2]);
  wheels[2].axle_position.z = wheels[2].axle_position.z * kMirror;
  wheels[2].point.z = wheels[2].point.z * kMirror;
  wheels[3].offset = -wheels[2].offset;
  wheels[3].camber_sin = float(Sin(g, -rear_camber));
  wheels[3].camber_cos = float(Cos(g, -rear_camber));
  CamberRotation(g, &wheels[3].camber_rotation, &t->rotations[3], -rear_camber);
}

// Per axis.
void EffectiveMassAt(Guest& g, uint32_t body, f32_be* out, Vector* point) {
  game::RigidBodyEffectiveMassAt(g, At<RigidBody>(body), out, point);  // RigidBody::EffectiveMassAt
  Scalar(g);
}

void Derive(Guest& g, CarData& data) {
  constexpr float kSmallestRadius = 0.3f;
  constexpr float kSmallestDistance = 0.01f;
  constexpr float kInertiaScale = 0.8f;
  constexpr float kHalfGravity = 4.9f;
  constexpr float kSpringScale = 9800.0f;
  CarAxle& front = data.axles[0];
  CarAxle& rear = data.axles[1];
  CarWheelSetup* wheels = data.wheel_setups;
  GuestFrame<DeriveTemporaries> t(g);

  const float front_camber = front.camber;
  const float rear_camber = rear.camber;
  if (front.radius == 0.0f) {
    front.radius = kSmallestRadius;
  }
  if (rear.radius == 0.0f) {
    rear.radius = kSmallestRadius;
  }
  PlaceContactPoint(g, front, front_camber);
  front.point.z = NegMulSub(float(Sin(g, front_camber)), front.radius, front.point.z);
  PlaceContactPoint(g, rear, rear_camber);
  const float rear_camber_sin = float(Sin(g, rear_camber));
  front.inverse_radius = 1.0f / front.radius;
  rear.inverse_radius = 1.0f / rear.radius;
  rear.point.z = NegMulSub(rear_camber_sin, rear.radius, rear.point.z);

  SetUpWheels(g, data, t.get(), front_camber, rear_camber);

  // The wheels' center plus the center of mass offset.
  VectorCopy(g, &data.wheels_center, &wheels[0].point);
  for (int i = 1; i < 4; i++) {
    game::Vec3AddTo(g, &data.wheels_center, &wheels[i].point);  // Vec3::AddTo
    Scalar(g);
  }
  FloatCall(g, double(0.25f), [&](double scale) {  // Vec3::Scale
    game::vec::ScaleBy(data.wheels_center, scale);
    return scale;
  });
  game::Vec3AddTo(g, &data.wheels_center, &data.center_of_mass_offset);  // Vec3::AddTo
  Scalar(g);

  const float total_mass = MulAdd(rear.wheel_mass + front.wheel_mass, 2.0f, data.mass);
  const float front_track = std::fabs(wheels[0].point.z - wheels[1].point.z);
  const float rear_track = std::fabs(wheels[2].point.z - wheels[3].point.z);
  float front_distance = front.position.x - data.wheels_center.x;
  float rear_distance = rear.position.x - data.wheels_center.x;
  float wheelbase = front.position.x - rear.position.x;
  wheels[0].offset = front_track * 0.5f;
  wheels[1].offset = front_track * -0.5f;
  wheels[3].offset = rear_track * -0.5f;
  wheels[2].offset = rear_track * 0.5f;
  data.inertia.x = data.inertia_factors.x * total_mass * kInertiaScale;
  data.inertia.y = data.inertia_factors.y * total_mass * kInertiaScale;
  data.inertia.z = data.inertia_factors.z * total_mass * kInertiaScale;
  if (rear_distance == 0.0f) {
    rear_distance = kSmallestDistance;
  }
  if (front_distance == 0.0f) {
    front_distance = kSmallestDistance;
  }
  if (wheelbase == 0.0f) {
    wheelbase = kSmallestDistance;
  }
  const float inverse_wheelbase = 1.0f / wheelbase;
  rear.center_distance = rear_distance;
  front.center_distance = front_distance;

  const float split = data.brake_split;
  data.handbrake_brake = data.unknown_148;
  data.front_brake_strength = split * 2.0f * data.front_brake;
  data.rear_brake_strength = (1.0f - split) * 2.0f * data.rear_brake;

  // Each axle's weight share is by the other's distance.
  const float front_share = std::fabs(inverse_wheelbase * rear_distance);
  const float rear_share = std::fabs(inverse_wheelbase * front_distance);
  front.weight_share = front_share;
  rear.weight_share = rear_share;
  front.weight = front_share * total_mass * kHalfGravity;
  rear.weight = rear_share * total_mass * kHalfGravity;

  // The roll axis, and the center of mass's height above it.
  const float offset_y = data.center_of_mass_offset.y;
  const float height_change = rear.height - front.height;
  const float axis_height = MulAdd(rear_share, rear.height, front.height * front_share);
  const float axis_length = std::sqrt(MulAdd(height_change, height_change, wheelbase * wheelbase));
  const float center_height = offset_y - axis_height;
  const float roll_scale = center_height / axis_length;
  data.roll_axis.x = roll_scale * height_change;
  data.roll_axis.y = roll_scale * wheelbase;
  t->center_to_front = Vector{MulSub(wheelbase, 0.5f, data.center_of_mass_offset.x),
                              offset_y - front.height, 0.0f, 0.0f};
  t->axle_line = Vector{wheelbase, height_change, 0.0f, 0.0f};
  t->front_masses.w = 0.0f;
  t->rear_masses.w = 0.0f;
  t->rear_mount.w = 0.0f;
  t->front_mount.w = 0.0f;
  VectorCopy(g, &t->center_to_front_unit, &t->center_to_front);
  game::Vec3NormalizeSelf(g, &t->center_to_front_unit);  // Vec3::NormalizeSelf
  Scalar(g);
  VectorCopy(g, &t->wheelbase_line, &t->axle_line);
  game::Vec3NormalizeSelf(g, &t->wheelbase_line);  // Vec3::NormalizeSelf
  Scalar(g);
  const double along = FloatCall(g, g.ctx.f1.f64, [&](double) {  // Vec3::Dot
    return double(game::vec::Dot(t->center_to_front, t->wheelbase_line));
  });
  FloatCall(g, along, [&](double scale) {  // Vec3::ScaledFrom
    game::vec::Scaled(t->along, t->wheelbase_line, scale);
    return scale;
  });
  const uint32_t scaled = AddressOf(&t->along);
  const Vector* across = game::Vec3Difference(g, &t->across, At<Vector>(scaled), &t->center_to_front);  // Vec3::Difference
  Scalar(g);
  VectorCopy(g, &t->roll_line, across);
  data.roll_axis.x = t->roll_line.x;
  data.roll_axis.y = -t->roll_line.y;
  VectorCopy(g, &data.center_of_mass, &data.wheels_center);
  data.roll_axis.z = center_height;

  // A rigid body set up as the car's, to measure the effective masses.
  const uint32_t body = AddressOf(t->body);
  game::RigidBodyConstruct(g, At<RigidBody>(body));  // RigidBody::RigidBody
  Scalar(g);
  game::RigidBodyReset(g, At<RigidBody>(body));  // RigidBody::Reset
  Scalar(g);
  FloatCall(g, double(float(data.mass)), [&](double mass) {  // RigidBody::SetMass
    game::RigidBodySetMass(g, At<RigidBody>(body), mass);
    return g.ctx.f1.f64;
  });
  game::RigidBodySetInertia(g, At<RigidBody>(body), &data.inertia);  // RigidBody::SetInertia
  Scalar(g);
  game::RigidBodySetCenterOfMass(g, At<RigidBody>(body), &data.center_of_mass);  // RigidBody::SetCenterOfMass
  Scalar(g);
  t->front_x = Vector{front.position.x, 0.0f, 0.0f, 0.0f};
  t->rear_x = Vector{rear.position.x, 0.0f, 0.0f, 0.0f};
  EffectiveMassAt(g, body, front.effective_masses, &t->front_x);
  EffectiveMassAt(g, body, rear.effective_masses, &t->rear_x);
  t->front_mount = Vector{front.position.x, front.position.y, front.position.z, 0.0f};
  EffectiveMassAt(g, body, &t->front_masses.x, &t->front_mount);
  // The rear mount at the front's height, as the game has it.
  t->rear_mount = Vector{rear.position.x, front.position.y, rear.position.z, 0.0f};
  EffectiveMassAt(g, body, &t->rear_masses.x, &t->rear_mount);

  // The dampers scale the critical damping.
  CarAxle::Suspension& front_suspension = front.suspension;
  CarAxle::Suspension& rear_suspension = rear.suspension;
  const float front_mass = t->front_masses.y;
  const float rear_mass = t->rear_masses.y;
  front_suspension.effective_mass = front_mass;
  rear_suspension.effective_mass = rear_mass;
  front_suspension.inverse_mass = 1.0f / front_mass;
  rear_suspension.inverse_mass = 1.0f / rear_mass;
  front_suspension.load = front.weight;
  rear_suspension.load = rear.weight;
  const float front_spring = data.front_spring * kSpringScale;
  front_suspension.spring = front_spring;
  const double front_damping = FloatCall(g, double(front_spring * front_mass * 4.0f), [](double x) {
    return double(game::vec::Sqrt(x));
  });  // sqrtf
  const float rear_spring = data.rear_spring * kSpringScale;
  front_suspension.damping_bump = Product(data.front_damping_bump, front_damping);
  front_suspension.damping_rebound = Product(data.front_damping_rebound, front_damping);
  front_suspension.anti_roll = data.front_anti_roll * kSpringScale;
  rear_suspension.spring = rear_spring;
  const double rear_damping = FloatCall(g, double(rear_spring * rear_mass * 4.0f), [](double x) {
    return double(game::vec::Sqrt(x));
  });  // sqrtf
  rear_suspension.anti_roll = data.rear_anti_roll * kSpringScale;
  front_suspension.spring_rate = front_suspension.spring;
  rear_suspension.damping_bump = Product(data.rear_damping_bump, rear_damping);
  rear_suspension.damping_rebound = Product(data.rear_damping_rebound, rear_damping);
  rear_suspension.spring_rate = rear_suspension.spring;
  for (CarAxle::Suspension* suspension : {&front_suspension, &rear_suspension}) {
    // At most 0.0, at least the load's compression; a NaN is kept.
    const float lowest = -(suspension->load / suspension->spring);
    const float preload = suspension->preload;
    if (preload < lowest) {
      suspension->preload = lowest;
    } else if (preload > 0.0f) {
      suspension->preload = 0.0f;
    } else {
      suspension->preload = preload;
    }
  }
  front.ride_offset = front.height - data.center_of_mass_offset.y;
  rear.ride_offset = rear.height - data.center_of_mass_offset.y;

  data.unknown_152 =
      front_suspension.load * 2.0f / ((data.rear_brake + data.front_brake) * data.mass * 0.25f);

  // The aero parts' factors (or 1) times the frontal and side areas.
  const float frontal = data.drag_front == 0.0f ? float(data.dimensions.z)
                                                : data.dimensions.z * data.drag_front;
  data.drag_front = frontal * data.dimensions.y;
  const float side = data.drag_side == 0.0f ? float(data.dimensions.x)
                                            : data.dimensions.x * data.drag_side;
  data.drag_side = side * data.dimensions.y;

  for (int i = 0; i < 9; i++) {
    data.shift_rates[i] = 1.0f / data.shift_times[i];
  }
}

// --- The original's frames ---

// The original builds its tuning tables on its stack frames and indexes them by level
// unchecked, so a level past a table reads whatever its frames hold there: the next
// table, what the frame's prologue saved, SetupFromCar's frame above. SetupFromCar,
// ApplyTuning and ApplySettings therefore keep the original's frames at its offsets,
// with what it writes there and when.

// What the original's frames save of SetupFromCar's caller, which only its adapter
// knows: the values the caller keeps across calls (the save areas' 23rd to 31st words
// and 14th to 31st doubles, as bits) and its return address. With native callers these
// words stay as the stack holds them.
struct SetupCaller {
  uint64_t kept_words[9];
  uint64_t kept_doubles[18];
  uint32_t return_address;
};

// What ApplyTuning's and ApplySettings' prologues save of SetupFromCar: its 26th to 31st
// words (the car data's gear ratios, the car, its spec block 2, rear tire and spec block
// 1, the car data), its 29th double (0.0) and its caller's others.
struct SetupKept {
  const SetupCaller* caller;
  uint64_t words[6];
};
constexpr uint64_t kZeroDouble = 0;  // 0.0's bits.

// Where SetupFromCar's calls return (its prologue-saved return addresses).
constexpr uint32_t kAfterApplyTuning = 0x820C2C64;
constexpr uint32_t kAfterApplySettings = 0x820C2C74;

// A table entry by level, unchecked, as the original's indexed load reads it (address 0
// included).
float Entry(const f32_be* table, int32_t level) {
  const uint32_t address = AddressOf(table) + uint32_t(level) * 4u;
  return *reinterpret_cast<const f32_be*>(guest::Host(address));
}

template <size_t N>
void Fill(f32_be* slots, const float (&values)[N]) {
  for (size_t i = 0; i < N; i++) {
    slots[i] = values[i];
  }
}

// --- Vehicle::ApplyTuning ---

// ApplyTuning's frame (480 bytes). Each part writes its tables into the slots at +96,
// +128, +160 and +208 just before it reads them, as the original does; the kit record
// is copied over the slots at +208.
struct ApplyTuningFrame {
  u32_be back_chain;
  uint8_t unknown_4[76];
  u64_be conversion;  // An integer the original converts to float through memory.
  uint8_t unknown_88[8];
  union {
    f32_be table_96[8];
    i32_be stage_percentages[5];  // Written last; see ApplyTuning.
  };
  f32_be table_128[8];
  f32_be table_160[10];
  uint8_t unknown_200[8];
  union {
    f32_be table_208[10];
    AeroPart36 kit;
  };
  uint8_t unknown_248[8];
  u64_be kept_doubles[18];  // SetupFromCar's 14th to 31st.
  u64_be kept_words[9];  // SetupFromCar's 23rd to 31st.
  u32_be return_address;
  uint8_t unknown_476[4];
};
GUEST_OFFSET(ApplyTuningFrame, conversion, 80);
GUEST_OFFSET(ApplyTuningFrame, table_96, 96);
GUEST_OFFSET(ApplyTuningFrame, table_128, 128);
GUEST_OFFSET(ApplyTuningFrame, table_160, 160);
GUEST_OFFSET(ApplyTuningFrame, table_208, 208);
GUEST_OFFSET(ApplyTuningFrame, kit, 208);
GUEST_OFFSET(ApplyTuningFrame, kept_doubles, 256);
GUEST_OFFSET(ApplyTuningFrame, kept_words, 400);
GUEST_OFFSET(ApplyTuningFrame, return_address, 472);
GUEST_SIZE(ApplyTuningFrame, 480);

// The parts' tables, by level (0 none), from .rdata (launcher/part_tables.h).
using launcher::parts::stock::kTurboStages;
using launcher::parts::stock::kNaturalStages;
using launcher::parts::stock::kStageIdleRise;
using launcher::parts::stock::kStageInertia;
using launcher::parts::stock::kExhaustMass;
using launcher::parts::stock::kComputerTurboTorque;
using launcher::parts::stock::kComputerNaturalTorque;
using launcher::parts::stock::kComputerMass;
using launcher::parts::stock::kIntakeTurboTorque;
using launcher::parts::stock::kIntakeNaturalTorque;
using launcher::parts::stock::kIntakeTurboMass;
using launcher::parts::stock::kIntakeNaturalMass;
using launcher::parts::stock::kTransmissionMass;
using launcher::parts::stock::kShiftTimes;
using launcher::parts::stock::kDrivetrainGearRise;
using launcher::parts::stock::kDrivetrainMass;
using launcher::parts::stock::kDrivetrainBraking;
using launcher::parts::stock::kDrivetrainInertia;
using launcher::parts::stock::kSuspensionMass;
using launcher::parts::stock::kSuspensionStiffness;
using launcher::parts::stock::kBrakeHeat;
using launcher::parts::stock::kBrakeStrength;
using launcher::parts::stock::kBrakeMass;
using launcher::parts::stock::kWeightBraking;
using launcher::parts::stock::kWeightMass;
using launcher::parts::stock::kWeightRideHeight;
using launcher::parts::stock::kDifferentialLocking;

using PartRow = launcher::parts::EffectRow;

// A part's table entry: the original's read of its frame table, or the
// field of the row an addon part or a changed stock level gives
// (game/part_catalog.h; null for none).
float Pick(const f32_be* table, int32_t level, const PartRow* row, int field) {
  return row ? (*row)[size_t(field)] : Entry(table, level);
}

// The mass the parts add or take off at each axle.
struct MassChange {
  float front = 0.0f;
  float rear = 0.0f;
};

// The share of the body's mass ahead of its center.
float ShareAhead(const CarData& data) {
  return MulAdd(data.wheelbase, 0.5f, data.center_of_mass_offset.x) / data.wheelbase;
}

// The share ahead goes to the rear, the rest to the front, as the game has it.
void SplitMass(MassChange& mass, const CarData& data, float factor, float scale) {
  const float change = factor - 1.0f;
  const float share = ShareAhead(data);
  mass.rear = MulAdd(change * data.mass * share, scale, mass.rear);
  mass.front = MulAdd((1.0f - share) * change * data.mass, scale, mass.front);
}

void TuneEngine(ApplyTuningFrame& frame, CarData& data, const SpecBlock2& spec2, int32_t stage,
                MassChange& mass, const PartRow* row) {
  if (stage <= 0) {
    return;
  }
  Fill(frame.table_160, kNaturalStages);
  Fill(frame.table_208, kTurboStages);
  float cylinders;
  switch (spec2.engine_type) {
    case 0: cylinders = 3.0f; break;
    case 2: case 4: case 5: cylinders = 6.0f; break;
    case 6: cylinders = 8.0f; break;
    case 7: cylinders = 2.0f; break;
    default: cylinders = 4.0f; break;
  }
  const bool turbo = spec2.turbo != 0;
  const float stage_factor = Pick(turbo ? frame.table_208 : frame.table_160, stage, row, 0);
  const float mass_scale = turbo ? 20.0f : 17.0f;
  const float cylinder_mass = data.displacement / cylinders * data.mass;
  Fill(frame.table_208, kStageIdleRise);
  const float idle_rise = Pick(frame.table_208, stage, row, 1);
  Fill(frame.table_208, kStageInertia);
  data.engine_inertia = Pick(frame.table_208, stage, row, 2) * data.engine_inertia;
  mass.front = cylinder_mass * mass_scale * 0.00002f * (stage_factor - 1.0f);
  data.idle_rpm = idle_rise + data.idle_rpm;
}

void TuneComputer(ApplyTuningFrame& frame, CarData& data, bool turbo, int32_t level, float torque,
                  MassChange& mass, float& curve_factor, const PartRow* row) {
  if (level <= 0) {
    return;
  }
  Fill(frame.table_128, kComputerNaturalTorque);
  Fill(frame.table_96, kComputerTurboTorque);
  Fill(frame.table_160, kComputerMass);
  data.torque = torque * Pick(turbo ? frame.table_96 : frame.table_128, level, row, 0);
  const float body_mass = data.mass;
  frame.conversion = uint64_t(int64_t(level));
  mass.rear = MulAdd((Pick(frame.table_160, level, row, 1) - 1.0f) * body_mass, 0.04f, mass.rear);
  curve_factor = row ? (*row)[2] : MulAdd(float(double(int64_t(level))), 0.05f, 1.0f);
}

void TuneIntake(ApplyTuningFrame& frame, CarData& data, bool turbo, int32_t level,
                MassChange& mass, const PartRow* row) {
  if (level <= 0) {
    return;
  }
  Fill(frame.table_96, kIntakeNaturalTorque);
  Fill(frame.table_160, kIntakeTurboTorque);
  Fill(frame.table_208, kIntakeNaturalMass);
  Fill(frame.table_128, kIntakeTurboMass);
  const float scale = turbo ? 4.5f : 3.0f;
  const float torque = Pick(turbo ? frame.table_160 : frame.table_96, level, row, 0);
  const float change = Pick(turbo ? frame.table_128 : frame.table_208, level, row, 1) - 1.0f;
  data.torque = data.torque * torque;
  mass.front = MulAdd(change * data.mass * scale, 0.01f, mass.front);
}

void TuneTransmission(ApplyTuningFrame& frame, CarData& data, int32_t level, MassChange& mass,
                      const PartRow* row) {
  if (level <= 0) {
    return;
  }
  Fill(frame.table_208, kTransmissionMass);
  Fill(frame.table_160, kShiftTimes);
  SplitMass(mass, data, Pick(frame.table_208, level, row, 0), 0.08f);
  for (int gear = 1; gear < 9; gear++) {
    const float time = Pick(frame.table_160, level, row, 1);
    data.shift_times[gear] = time;
    if (time < 0.1f) {
      data.shift_times[gear] = 0.1f;
    }
  }
}

void TuneDrivetrain(ApplyTuningFrame& frame, CarData& data, int32_t level, MassChange& mass,
                    const PartRow* row) {
  if (level <= 0) {
    return;
  }
  Fill(frame.table_208, kDrivetrainGearRise);
  Fill(frame.table_160, kDrivetrainMass);
  // The original writes these two entries of the next tables first.
  frame.table_96[0] = kDrivetrainInertia[0];
  frame.table_128[4] = kDrivetrainBraking[4];
  const float rise = Pick(frame.table_208, level, row, 0);
  Fill(frame.table_96, kDrivetrainInertia);
  Fill(frame.table_128, kDrivetrainBraking);
  for (f32_be& value : data.gear_table_1500) {
    value = rise + value;
  }
  const float share = ShareAhead(data);
  const float change = Pick(frame.table_160, level, row, 1) - 1.0f;
  data.torque_factor = Pick(frame.table_128, level, row, 2) + data.torque_factor;
  data.engine_inertia_2 = Pick(frame.table_96, level, row, 3) * data.engine_inertia_2;
  mass.rear = MulAdd(change * data.mass * share, 0.01f, mass.rear);
  mass.front = MulAdd((1.0f - share) * change * data.mass, 0.01f, mass.front);
}

// The springs take the factor from the table at +160, the anti-roll bars from the one
// at +128 (the same numbers, but past the end they read different slots).
void TuneSuspension(ApplyTuningFrame& frame, CarData& data, int32_t level, MassChange& mass,
                    const PartRow* row) {
  if (level <= 0) {
    return;
  }
  Fill(frame.table_208, kSuspensionMass);
  // The original writes both stiffness tables' last entries first.
  frame.table_160[6] = kSuspensionStiffness[6];
  frame.table_128[6] = kSuspensionStiffness[6];
  const float change = data.mass * (Pick(frame.table_208, level, row, 0) - 1.0f);
  Fill(frame.table_160, kSuspensionStiffness);
  const float springs = Pick(frame.table_160, level, row, 1);
  data.front_spring = data.front_spring * springs;
  Fill(frame.table_128, kSuspensionStiffness);
  const float anti_roll = Pick(frame.table_128, level, row, 2);
  data.front_anti_roll = data.front_anti_roll * anti_roll;
  data.rear_spring = springs * data.rear_spring;
  data.rear_anti_roll = anti_roll * data.rear_anti_roll;
  mass.front = MulAdd(change, 0.02f, mass.front);
  mass.rear = MulAdd(change, 0.02f, mass.rear);
}

void TuneBrakes(ApplyTuningFrame& frame, CarData& data, int32_t level, const PartRow* row) {
  if (level <= 0) {
    return;
  }
  Fill(frame.table_208, kBrakeHeat);
  // The original writes two of the strength table's entries first.
  frame.table_160[5] = kBrakeStrength[5];
  frame.table_160[0] = kBrakeStrength[0];
  float heat_start = Pick(frame.table_208, level, row, 0) + data.brake_heat_start;
  data.brake_heat_start = heat_start;
  Fill(frame.table_160, kBrakeStrength);
  const float strength = Pick(frame.table_160, level, row, 1);
  const float inverse = 1.0f / strength;
  data.front_brake = strength * data.front_brake;
  data.rear_brake = data.rear_brake * strength;
  data.front_brake_fade = data.front_brake_fade * inverse;
  data.rear_brake_fade = data.rear_brake_fade * inverse;
  if (heat_start < 0.0f) {
    heat_start = 0.0f;
  } else if (data.brake_heat_limit < heat_start) {
    heat_start = data.brake_heat_limit;
  }
  Fill(frame.table_208, kBrakeMass);
  const float change = data.mass * (Pick(frame.table_208, level, row, 2) - 1.0f);
  data.brake_heat_start = heat_start;
  data.axles[0].wheel_mass = MulAdd(change, 0.04f, data.axles[0].wheel_mass);
  data.axles[1].wheel_mass = MulAdd(change, 0.04f, data.axles[1].wheel_mass);
}

// Both inch-ups go to the front's wheel mass, as the game has it.
// The masses are TuningConstants' (game/tuning_data.h): 3 kg off, 1 kg an inch
// in the stock row (an inch's kilograms times 1 is the original's add).
void TuneWheels(ApplyTuningFrame& frame, CarData& data, const CarSetup& tuning) {
  const game::tuning_data::TuningConstantsRow& c = game::tuning_data::Constants();
  const float wheel_mass_off = c.wheel_mass_off;
  const float mass_per_inch = c.mass_per_inch;
  if (tuning.front_wheel != 0) {
    data.axles[0].wheel_mass = data.axles[0].wheel_mass - wheel_mass_off;
    frame.conversion = uint64_t(int64_t(tuning.front_inch_up));
    data.axles[0].wheel_mass =
        float(double(int64_t(tuning.front_inch_up))) * mass_per_inch + data.axles[0].wheel_mass;
  }
  if (tuning.rear_wheel != 0) {
    data.axles[1].wheel_mass = data.axles[1].wheel_mass - wheel_mass_off;
    frame.conversion = uint64_t(int64_t(tuning.rear_inch_up));
    data.axles[0].wheel_mass =
        float(double(int64_t(tuning.rear_inch_up))) * mass_per_inch + data.axles[0].wheel_mass;
  }
  for (CarAxle& axle : data.axles) {
    axle.wheel_inertia = axle.wheel_mass * axle.radius * axle.radius;
  }
}

void TuneWeight(ApplyTuningFrame& frame, CarData& data, int32_t level, MassChange& mass,
                float& ride_height_change, const PartRow* row) {
  if (level <= 0) {
    return;
  }
  Fill(frame.table_208, kWeightBraking);
  data.torque_factor = Pick(frame.table_208, level, row, 0) + data.torque_factor;
  if (data.torque_factor > 1.0f) {
    data.torque_factor = 1.0f;
  }
  Fill(frame.table_208, kWeightMass);
  const float change = Pick(frame.table_208, level, row, 1) - 1.0f;
  Fill(frame.table_208, kWeightRideHeight);
  ride_height_change = Pick(frame.table_208, level, row, 2);
  const float share = ShareAhead(data);
  mass.rear = MulAdd(data.mass * share * change, 1.0f, mass.rear);
  mass.front = MulAdd((1.0f - share) * data.mass * change, 1.0f, mass.front);
}

// The first part sets the drag factors, the others multiply them.
void AddAeroPart(CarData& data, const AeroPart& part, MassChange& mass, bool first) {
  constexpr float kLiftScale = 1082.55103f;
  mass.front = part.values[0] + mass.front;
  mass.rear = part.values[1] + mass.rear;
  data.drag_front = first ? float(part.scales[0]) : part.scales[0] * data.drag_front;
  data.drag_side = first ? float(part.scales[1]) : part.scales[1] * data.drag_side;
  data.front_lift = NegMulSub(part.values[2], kLiftScale, data.front_lift);
  data.rear_lift = NegMulSub(part.values[3], kLiftScale, data.rear_lift);
}

// Road cars only. Without a body kit, stock parts 0 to 5; with one, parts 3
// and 4 as its flags say. Then the kit's record, which widens the tracks.
void TuneAero(Guest& g, ApplyTuningFrame& frame, CarData& data, Car& car, const SpecBlock2& spec2,
              MassChange& mass) {
  constexpr float kLiftScale = 1082.55103f;
  const float kit_track = game::tuning_data::Constants().kit_track;  // 0.002 in the stock row
  const float no_spoiler_mass = game::tuning_data::Constants().no_spoiler_mass;  // 5
  constexpr uint32_t kHasPart3 = 0x2;
  constexpr uint32_t kHasPart4 = 0x1;
  CarSetup& tuning = Tuning(car);
  data.drag_front = 1.0f;
  data.drag_side = 1.0f;
  if (spec2.uses_car0_parts != 0) {
    return;
  }
  // The kit's record, copied over the frame's last table.
  AeroPart36& kit = frame.kit;
  const bool has_kit = tuning.aero_levels[10] != 0;
  renderer::Memcpy(g, AddressOf(&kit), AddressOf(&tuning.body_kits[has_kit ? 1 : 0]), 36);  // memcpy
  Scalar(g);
  const AeroPart* parts = tuning.aero_parts;
  if (!has_kit) {
    AddAeroPart(data, parts[0], mass, true);
    AddAeroPart(data, parts[1], mass, false);
    AddAeroPart(data, parts[2], mass, false);
  }
  if (!has_kit || (kit.part.unknown_24 & kHasPart3) != 0) {
    if (tuning.aero_levels[3] == -1) {
      mass.rear = mass.rear - no_spoiler_mass;
    } else {
      AddAeroPart(data, parts[3], mass, false);
    }
  }
  if (!has_kit || (kit.part.unknown_24 & kHasPart4) != 0) {
    AddAeroPart(data, parts[4], mass, false);
  }
  if (!has_kit) {
    AddAeroPart(data, parts[5], mass, false);
  }
  const AeroPart& record = kit.part;
  data.drag_front = record.scales[0] * data.drag_front;
  data.drag_side = data.drag_side * record.scales[1];
  mass.front = record.values[0] + mass.front;
  mass.rear = record.values[1] + mass.rear;
  const float front_lift = NegMulSub(record.values[2], kLiftScale, data.front_lift);
  const float rear_lift = NegMulSub(record.values[3], kLiftScale, data.rear_lift);
  const float front_track =
      MulAdd(std::bit_cast<float>(uint32_t(kit.unknown_28)), kit_track, data.front_track);
  const float rear_track =
      MulAdd(std::bit_cast<float>(uint32_t(kit.unknown_32)), kit_track, data.rear_track);
  data.front_lift = front_lift;
  data.rear_lift = rear_lift;
  data.front_track = front_track;
  data.rear_track = rear_track;
}

// Both offsets widen the front track, as the game has it.
void TuneTracks(Guest& g, CarData& data, Car& car) {
  const float kTrackScale = game::tuning_data::Constants().offset_track;  // 0.002 in the stock row
  const CarSetup& tuning = Tuning(car);
  if (tuning.front_wheel > 0) {
    SpecBlock2Of(g, car);
    data.front_track = MulAdd(Block1(car).front_wheel_offset, kTrackScale, data.front_track);
  }
  if (tuning.rear_wheel > 0) {
    SpecBlock2Of(g, car);
    data.front_track = MulAdd(Block1(car).rear_wheel_offset, kTrackScale, data.front_track);
  }
}

// Moves the parts' mass onto the axles, half the wheelbase either side of the center.
void MoveMass(CarData& data, const MassChange& mass, float ride_height_change) {
  const float wheelbase = data.wheelbase;
  const float half_wheelbase = wheelbase * 0.5f;
  const float rear_arm = wheelbase * -0.5f;
  const float old_mass = data.mass;
  data.center_of_mass_offset.y = data.center_of_mass_offset.y + ride_height_change;
  const float moment = MulSub(old_mass, data.center_of_mass_offset.x, old_mass * rear_arm);
  const float front_part = moment * 0.5f / half_wheelbase;
  const float front_mass = front_part + mass.front;
  const float rear_mass = (old_mass - front_part) + mass.rear;
  const float new_mass = rear_mass + front_mass;
  data.mass = new_mass;
  const float balance = MulAdd(front_mass, half_wheelbase, rear_mass * rear_arm);
  data.inertia_factors.y = new_mass / old_mass * data.inertia_factors.y;
  data.center_of_mass_offset.x = balance / new_mass;
}

// Raises each dip after the first exact 1.0 by the factor, up to kDip of the
// point before it as it now is.
void RaiseTorqueCurve(CarData& data, float curve_factor) {
  const float kDip = game::tuning_data::Constants().curve_dip;  // 0.975 in the stock row
  int peak = 0;
  for (int i = 1; i < 32; i++) {
    if (data.torque_curve[i] == 1.0f) {
      peak = i;
      break;
    }
  }
  if (!(curve_factor > 1.0f)) {
    return;
  }
  for (int i = 0; i < 32; i++) {
    if (i <= peak) {
      continue;
    }
    const float limit = data.torque_curve[i - 1] * kDip;
    const float point = data.torque_curve[i];
    if (!(point < limit)) {
      continue;
    }
    const float raised = point * curve_factor;
    data.torque_curve[i] = !(raised < limit) ? limit : raised;  // A NaN gives the limit.
  }
}

void ApplyTuning(Guest& g, CarData& data, Car& car, const SetupKept& kept) {
  guest::StackFrame reserve(g.ctx, sizeof(ApplyTuningFrame));
  ApplyTuningFrame& frame = *At<ApplyTuningFrame>(reserve.Local(0));
  frame.back_chain = reserve.Local(sizeof(ApplyTuningFrame));
  // What the original's prologue saves.
  for (int i = 0; i < 6; i++) {
    frame.kept_words[3 + i] = kept.words[i];
  }
  frame.kept_doubles[15] = kZeroDouble;
  if (kept.caller != nullptr) {
    for (int i = 0; i < 3; i++) {
      frame.kept_words[i] = kept.caller->kept_words[i];
    }
    for (int i = 0; i < 15; i++) {
      frame.kept_doubles[i] = kept.caller->kept_doubles[i];
    }
    frame.kept_doubles[16] = kept.caller->kept_doubles[16];
    frame.kept_doubles[17] = kept.caller->kept_doubles[17];
  }
  frame.return_address = kAfterApplyTuning;

  CarSetup& tuning = Tuning(car);
  const SpecBlock2& spec2 = *SpecBlock2Of(g, car);
  const int32_t stage = int32_t(game::WordAt8(AddressOf(&car.setup)));  // Object::WordAt8
  Scalar(g);
  const float torque = data.torque;
  const bool turbo = spec2.turbo != 0;
  MassChange mass;
  float ride_height_change = 0.0f;
  float curve_factor = 1.0f;

  // Addon parts' and changed stock levels' rows; null for the stock game.
  using launcher::parts::Kind;
  const game::part_catalog::TuningRows* rows = game::part_catalog::RowsFor(car, turbo);
  auto row = [&](Kind kind) -> const PartRow* {
    return rows && rows->rows[size_t(kind)] ? &*rows->rows[size_t(kind)] : nullptr;
  };
  TuneEngine(frame, data, spec2, stage, mass, row(Kind::kEngine));
  Fill(frame.table_96, kExhaustMass);
  mass.rear = Pick(frame.table_96, tuning.nitrous_level, row(Kind::kNitrous), 0);
  TuneComputer(frame, data, turbo, tuning.computer_level, torque, mass, curve_factor, row(Kind::kExhaust));
  TuneIntake(frame, data, turbo, tuning.intake_level, mass, row(Kind::kIntake));
  TuneTransmission(frame, data, tuning.transmission_level, mass, row(Kind::kTransmission));
  TuneDrivetrain(frame, data, tuning.drivetrain_level, mass, row(Kind::kDrivetrain));
  TuneSuspension(frame, data, tuning.suspension_level, mass, row(Kind::kSuspension));
  TuneBrakes(frame, data, tuning.brake_level, row(Kind::kBrakes));
  TuneWheels(frame, data, tuning);
  if (tuning.unknown_152 != 0) {
    mass.front = mass.front - float(game::tuning_data::Constants().word_152_mass);  // 10 in the stock row
  }
  TuneWeight(frame, data, tuning.weight_level, mass, ride_height_change, row(Kind::kWeight));
  TuneAero(g, frame, data, car, spec2, mass);
  TuneTracks(g, data, car);
  MoveMass(data, mass, ride_height_change);

  for (f32_be& value : data.gear_table_1500) {
    if (value > 1.0f) {
      value = 1.0f;
    }
  }
  if (data.torque_factor > 1.0f) {
    data.torque_factor = 1.0f;
  }
  if (data.unknown_1832 > 1.0f) {
    data.unknown_1832 = 1.0f;
  }
  // A list the original fills and never uses: the engine stage as a percentage (at most
  // 100) and four zeros. ApplySettings can read it with a differential level past its table.
  frame.stage_percentages[0] = int32_t(uint32_t(stage) * 100u) / 10;
  for (int i = 1; i < 5; i++) {
    frame.stage_percentages[i] = 0;
  }
  for (i32_be& percentage : frame.stage_percentages) {
    if (percentage > 100) {
      percentage = 100;
    }
  }
  RaiseTorqueCurve(data, curve_factor);
}

// --- CarData::ApplySettings ---

// pow(2^0.2, offset).
float DamperFactor(Guest& g, const CarSettings& settings, int index) {
  constexpr double kDamperStep = 1.148698329925537;
  g.ctx.f1.f64 = kDamperStep;
  g.ctx.f2.f64 = double(SettingOffset(settings, index));
  g.ctx.f1.f64 = game::crt::Pow(g, g.ctx.f1.f64, g.ctx.f2.f64);  // pow
  Scalar(g);
  return float(FloatResult(g));
}

// Each at most 1.0.
void SetDampers(Guest& g, const CarSettings& settings, int index, f32_be& bump,
                f32_be& rebound) {
  bump = DamperFactor(g, settings, index) * bump;
  const float rebound_factor = DamperFactor(g, settings, index);
  const float new_bump = bump;
  const float new_rebound = rebound_factor * rebound;
  rebound = new_rebound;
  if (new_bump > 1.0f) {
    bump = 1.0f;
  }
  if (new_rebound > 1.0f) {
    rebound = 1.0f;
  }
}

// The spec's lower or higher step per offset.
float RideHeightChange(const CarSettings& settings, int index, float lower, float higher) {
  constexpr float kStep = 0.00020000001f;  // The game's 0.0002, a bit over.
  const int8_t offset = int8_t(settings.levels[index]);
  if (offset < 0) {
    return lower * float(double(int64_t(offset))) * kStep;
  }
  if (offset > 0) {
    return higher * float(double(int64_t(offset))) * kStep;
  }
  return 0.0f;
}

// ApplySettings' frame (192 bytes): the differential's locking table at +80, where its
// integer conversions go too. Its words +4 to +79 and +96 to +103 are ApplyTuning's
// leftovers (its saved doubles), read by a differential level past the table.
struct ApplySettingsFrame {
  u32_be back_chain;
  uint8_t unknown_4[76];
  f32_be differential_locking[4];
  uint8_t unknown_96[8];
  u64_be kept_doubles[3];  // SetupFromCar's 29th to 31st.
  u64_be kept_words[7];  // SetupFromCar's 25th to 31st.
  u32_be return_address;
  uint8_t unknown_188[4];
};
GUEST_OFFSET(ApplySettingsFrame, differential_locking, 80);
GUEST_OFFSET(ApplySettingsFrame, kept_doubles, 104);
GUEST_OFFSET(ApplySettingsFrame, kept_words, 128);
GUEST_OFFSET(ApplySettingsFrame, return_address, 184);
GUEST_SIZE(ApplySettingsFrame, 192);

// The settings screen's offsets.
void ApplySettings(Guest& g, CarData& data, Car& car, const SpecBlock2& spec2,
                   const SetupKept& kept) {
  guest::StackFrame reserve(g.ctx, sizeof(ApplySettingsFrame));
  ApplySettingsFrame& frame = *At<ApplySettingsFrame>(reserve.Local(0));
  frame.back_chain = reserve.Local(sizeof(ApplySettingsFrame));
  // What the original's prologue saves.
  for (int i = 0; i < 6; i++) {
    frame.kept_words[1 + i] = kept.words[i];
  }
  frame.kept_doubles[0] = kZeroDouble;
  if (kept.caller != nullptr) {
    frame.kept_words[0] = kept.caller->kept_words[2];
    frame.kept_doubles[1] = kept.caller->kept_doubles[16];
    frame.kept_doubles[2] = kept.caller->kept_doubles[17];
  }
  frame.return_address = kAfterApplySettings;

  enum Setting {
    kDifferentialFront = 0,
    kDifferentialRear = 1,
    kDifferentialFrontAccel = 2,
    kDifferentialRearAccel = 3,
    kAbs = 5,
    kFrontToe = 6,
    kRearToe = 7,
    kFrontCamber = 8,
    kRearCamber = 9,
    kFrontSpring = 10,
    kRearSpring = 11,
    kFrontDamper = 12,
    kRearDamper = 13,
    kFrontAntiRoll = 14,
    kRearAntiRoll = 15,
    kFrontRideHeight = 16,
    kRearRideHeight = 17,
    kFrontBrake = 18,
    kRearBrake = 19,
    kTorqueSplitOn = 20,
    kTorqueSplit = 21,
    kWing = 22,
  };
  constexpr float kToeScale = 2000.0f;
  constexpr float kSpringStep = 0.02f;
  CarSettings& settings = Settings(car);
  CarSetup& tuning = Tuning(car);
  CarAxle& front = data.axles[0];
  CarAxle& rear = data.axles[1];
  auto offset = [&](int index) { return SettingOffset(settings, index); };

  // The rear wing's angle.
  if (tuning.aero_levels[3] > 0) {
    data.rear_lift = NegMulSub(offset(kWing), -10.8255100f, data.rear_lift);
    data.drag_front = MulAdd(offset(kWing), 0.004f, 1.0f) * data.drag_front;
  }

  // Toe is an angle from the offset over the wheel's size.
  const double front_toe = FloatCall(g, double(offset(kFrontToe) * 0.5f / (front.radius * kToeScale)),
                                   [&](double x) { return game::crt::ArcSin(g, x); });  // asin
  front.toe = MulAdd(float(front_toe), kRadiansToDegrees, front.toe);
  const double rear_toe = FloatCall(g, double(offset(kRearToe) * 0.5f / (rear.radius * kToeScale)),
                                  [&](double x) { return game::crt::ArcSin(g, x); });  // asin
  rear.toe = MulAdd(float(rear_toe), kRadiansToDegrees, rear.toe);
  const float front_angle = front.camber_angle;
  const float rear_angle = rear.camber_angle;
  const float front_camber = front.camber;
  const float rear_camber = rear.camber;
  front.camber_angle = offset(kFrontCamber) + front_angle;
  rear.camber_angle = offset(kRearCamber) + rear_angle;
  front.camber = MulAdd(offset(kFrontCamber), 0.25f, front_camber);
  rear.camber = MulAdd(offset(kRearCamber), 0.25f, rear_camber);

  // Each steps by the spring and anti-roll sum, at least 0.0.
  for (bool is_front : {true, false}) {
    f32_be& spring = is_front ? data.front_spring : data.rear_spring;
    f32_be& anti_roll = is_front ? data.front_anti_roll : data.rear_anti_roll;
    const float old_anti_roll = anti_roll;
    const float sum = spring + old_anti_roll;
    float value = MulAdd(offset(is_front ? kFrontSpring : kRearSpring) * kSpringStep, sum, spring);
    spring = value;
    if (value < 0.0f) {
      spring = 0.0f;
    }
    value = MulAdd(offset(is_front ? kFrontAntiRoll : kRearAntiRoll) * kSpringStep, sum,
                   old_anti_roll);
    anti_roll = value;
    if (value < 0.0f) {
      anti_roll = 0.0f;
    }
  }

  SetDampers(g, settings, kFrontDamper, data.front_damping_bump, data.front_damping_rebound);
  SetDampers(g, settings, kRearDamper, data.rear_damping_bump, data.rear_damping_rebound);

  // The center of mass moves by the ride heights' mean.
  const float front_change = RideHeightChange(settings, kFrontRideHeight,
                                              spec2.ride_height_steps[0], spec2.ride_height_steps[1]);
  data.front_height = data.front_height - front_change;
  const float rear_change = RideHeightChange(settings, kRearRideHeight, spec2.ride_height_steps[2],
                                             spec2.ride_height_steps[3]);
  data.rear_height = data.rear_height - rear_change;
  data.brake_split = 0.5f;
  data.center_of_mass_offset.y =
      MulAdd(rear_change + front_change, 0.5f, data.center_of_mass_offset.y);

  // The brakes are +-10 steps of 10%.
  data.unknown_148 = data.unknown_148 * 5.0f;
  data.front_brake = MulAdd(offset(kFrontBrake) - -10.0f, 0.1f, 1.0f) * data.front_brake;
  data.rear_brake = MulAdd(offset(kRearBrake) - -10.0f, 0.1f, 1.0f) * data.rear_brake;
  data.front_abs_threshold = offset(kAbs) * 0.09f;
  data.rear_abs_threshold = offset(kAbs) * 0.09f;

  // The torque split, four-wheel drive only.
  if (data.drive_type != 0 && data.drive_type != 1 && settings.levels[kTorqueSplitOn] != 0) {
    data.front_torque_share = NegMulSub(offset(kTorqueSplit), 0.05f, 1.0f);
    if (data.axle_table_index == 1) {
      const float split = offset(kTorqueSplit);
      data.axle_table_260 = split * (split >= 0.0f ? 0.1f : -0.1f) + 1.0f;
    }
  }

  data.final_drive = settings.final_drive;
  for (int gear = 0; gear < 8; gear++) {
    data.gear_ratios[gear + 1] = settings.gear_ratios[gear];
  }

  // The differential, on the driven axles.
  if (tuning.differential_level > 0) {
    float accel = 1.0f;
    if (tuning.differential_type == 0) {
      accel = 0.0f;
    } else if (tuning.differential_type == 1) {
      accel = 0.5f;
    }
    Fill(frame.differential_locking, kDifferentialLocking);
    const float locking = Entry(frame.differential_locking, tuning.differential_level) * 294.0f;
    if (data.drive_type != 1) {
      front.lock_preload = offset(kDifferentialFront) * locking;
      front.lock_on_throttle = offset(kDifferentialFrontAccel) * 0.25f;
      front.lock_off_throttle = offset(kDifferentialFrontAccel) * accel * 0.25f;
    }
    if (data.drive_type != 0) {
      rear.lock_preload = offset(kDifferentialRear) * locking;
      rear.lock_on_throttle = offset(kDifferentialRearAccel) * 0.25f;
      rear.lock_off_throttle = offset(kDifferentialRearAccel) * accel * 0.25f;
    }
  }
}

// --- Vehicle::SetupFromCar ---

void CopySpecNumbers(CarData& data, const SpecBlock1& spec) {
  CarAxle& front = data.axles[0];
  CarAxle& rear = data.axles[1];
  data.inertia_factors.x = spec.inertia_factors[0];
  data.inertia_factors.y = spec.inertia_factors[1];
  data.inertia_factors.z = spec.inertia_factors[2];
  data.dimensions.x = spec.dimensions[0];
  data.dimensions.y = spec.dimensions[1];
  data.dimensions.z = spec.dimensions[2];
  data.roll_axis.w = spec.roll_axis_w;
  data.mass = spec.mass;
  data.wheelbase = spec.wheelbase;
  data.front_track = spec.front_track;
  data.rear_track = spec.rear_track;
  data.center_of_mass_offset.x = spec.center_of_mass_offset[0];
  data.center_of_mass_offset.y = spec.center_of_mass_offset[1];
  data.center_of_mass_offset.z = spec.center_of_mass_offset[2];
  data.reverse_throttle_rate = spec.reverse_throttle_rate;
  data.front_lift = spec.front_lift;
  data.rear_lift = spec.rear_lift;
  data.aero_1708 = spec.aero_1708;
  data.aero_1704 = spec.aero_1704;
  data.unknown_1760 = Vector{spec.box_low[0], spec.box_low[1], spec.box_low[2], 1.0f};
  data.unknown_1776 = Vector{spec.box_high[0], spec.box_high[1], spec.box_high[2], 1.0f};
  data.box_1792 = spec.box_1792;
  data.box_1796 = spec.box_1796;
  data.steering_rate = spec.steering_rate;
  data.steering_return_rate = spec.steering_return_rate;
  data.max_steering_angle = spec.max_steering_angle;
  data.steering_speed = spec.steering_328;
  data.unknown_332 = spec.unknown_332_value;

  front.unknown_152 = spec.front_152;
  front.unknown_156 = spec.front_156;
  front.camber = spec.front_camber;
  front.camber_angle = spec.front_camber;
  front.toe = spec.front_angle_212;
  front.lock_on_throttle = spec.front_differential[0];
  front.lock_off_throttle = spec.front_differential[1];
  front.lock_preload = spec.front_differential[2];
  front.grip_factor = spec.front_grip_factor;
  front.camber_change = spec.front_tire_48;
  rear.unknown_152 = spec.rear_152;
  rear.unknown_156 = spec.rear_156;
  rear.camber = spec.rear_camber;
  rear.camber_angle = spec.rear_camber;
  rear.toe = spec.rear_angle_212;
  rear.lock_on_throttle = spec.rear_differential[0];
  rear.lock_off_throttle = spec.rear_differential[1];
  rear.lock_preload = spec.rear_differential[2];
  rear.grip_factor = spec.rear_grip_factor;
  rear.camber_change = spec.rear_tire_48;

  data.front_spring = spec.front_suspension[0];
  data.front_damping_bump = spec.front_suspension[1];
  data.front_damping_rebound = spec.front_suspension[2];
  data.front_height = spec.front_ride_height;
  front.suspension.travel_limit = spec.front_suspension_24;
  front.suspension.preload = spec.front_preload;
  front.height = spec.front_height;
  data.front_anti_roll = spec.front_anti_roll;
  data.rear_spring = spec.rear_suspension[0];
  data.rear_damping_bump = spec.rear_suspension[1];
  data.rear_damping_rebound = spec.rear_suspension[2];
  data.rear_height = spec.rear_ride_height;
  rear.suspension.travel_limit = spec.rear_suspension_24;
  rear.suspension.preload = spec.rear_preload;
  rear.height = spec.rear_height;
  data.rear_anti_roll = spec.rear_anti_roll;
  data.load_transfer_front = spec.load_transfer[0];
  data.load_transfer_rear_braking = spec.load_transfer[1];
  data.load_transfer_rear = spec.load_transfer[2];

  data.drive_type = spec.drive_type;
  data.axle_table_index = spec.axle_table_index;
  data.front_torque_share = spec.front_torque_share;
  data.handbrake_rate = spec.handbrake_rate;
  data.front_brake = spec.front_brake;
  data.rear_brake = spec.rear_brake;
  data.unknown_148 = spec.unknown_148_value;
  data.unknown_308_value = spec.unknown_308_value;
  data.front_brake_fade = spec.front_brake_fade;
  data.rear_brake_fade = spec.rear_brake_fade;
  data.front_abs_threshold = spec.front_abs_threshold;
  data.rear_abs_threshold = spec.rear_abs_threshold;
  data.brake_split = spec.brake_split;
  data.unknown_1832 = spec.unknown_1832;
  data.front_mass_share = spec.front_mass_share;
  data.rear_mass_share = spec.rear_mass_share;
  data.brake_heat_limit = spec.brake_heat_limit;
  data.brake_heat_start = spec.brake_heat_start;
  for (int i = 0; i < 8; i++) {
    data.unknown_276[i] = spec.values_276[i];
  }
}

// A negative ratio is made positive.
void CopyGearbox(CarData& data, const SpecBlock1& spec) {
  data.gear_count = spec.gear_count;
  for (int gear = 0; gear < 9; gear++) {
    float ratio = spec.gear_ratios[gear];
    if (ratio < 0.0f) {
      ratio = -ratio;
    }
    data.gear_ratios[gear] = ratio;
    data.gear_table_1464[gear] = spec.gear_table_1464[gear];
    data.gear_table_1500[gear] = spec.gear_table_1500[gear];
    data.shift_times[gear] = spec.shift_times[gear];
  }
  data.final_drive = spec.final_drive;
  data.unknown_1540 = spec.unknown_1540;
  data.unknown_1544 = spec.unknown_1544;
  data.idle_rpm = spec.idle_rpm;
}

// Returns the curve's copy count as last converted (the original leaves it on its frame).
int32_t CopyEngine(CarData& data, const EngineStage& engine, const SpecBlock2& spec2) {
  constexpr float kCurvePointRpm = 0.0025f;  // Points per rpm.
  data.max_rpm = engine.max_rpm;
  data.unknown_1276 = engine.unknown_1276;
  data.rev_limit = engine.rev_limit;
  data.torque = engine.torque;
  data.displacement = float(double(uint64_t(uint32_t(spec2.displacement))));
  for (int i = 0; i < 32; i++) {
    data.torque_curve[i] = engine.torque_curve[i];
  }
  // Copied again up to the rev limit; past 32 it runs on into the next
  // fields, as the game's does.
  if (base::TruncateToInt32(data.rev_limit * kCurvePointRpm) > 0) {
    const uint32_t from = AddressOf(engine.torque_curve);
    const uint32_t to = AddressOf(data.torque_curve);
    int32_t i = 0;
    do {
      *guest::Element<f32_be>(to, uint32_t(i)) = float(*guest::Element<f32_be>(from, uint32_t(i)));
      i++;
    } while (i < base::TruncateToInt32(data.rev_limit * kCurvePointRpm));
  }
  data.engine_inertia = engine.engine_inertia;
  data.torque_factor = engine.torque_factor;
  data.engine_braking = engine.engine_braking;
  data.engine_inertia_2 = engine.engine_inertia_2;
  data.turbo = engine.turbo != 0 ? 1 : 0;
  data.boost_gain = engine.boost_gain;
  data.max_boost = engine.max_boost;
  data.boost_1624 = engine.boost_1624;
  data.boost_torque_loss = engine.boost_torque_loss;
  data.blow_off = engine.blow_off != 0 ? 1 : 0;
  data.unknown_1608 = engine.unknown_1608;
  return base::TruncateToInt32(data.rev_limit * kCurvePointRpm);
}

TireNumbers NumbersOf(const Tire& tire) {
  return TireNumbers{tire.grip_a,  tire.grip_b,  tire.tire_16,      tire.tire_20,      tire.grip_c,
                     tire.grip_d,  tire.tire_32, tire.tire_36,      tire.radius,       tire.width,
                     tire.mass,    tire.tire_56, tire.tire_60,      tire.grip_forward, tire.grip_lateral,
                     tire.tire_72, tire.tire_76};
}

// Unchecked: the game's indices all hold records.
void CopyAxleNumbers(CarData& data) {
  const uint32_t record = *guest::Element<u32_be>(game::kAxleTables, data.axle_table_index);
  const AxleNumbers& numbers = *At<AxleNumbers>(record);
  data.axle_table_184 = numbers.value_4;
  data.axle_table_188 = numbers.value_8;
  for (int i = 0; i < 16; i++) {
    data.axle_table_192[i] = numbers.values_12[i];
  }
  data.axle_table_256 = numbers.value_76;
  data.axle_table_260 = numbers.value_80;
}

// A camber setting moves the axle's mount by the camber's lean.
float CamberShift(Guest& g, bool set, float spec_camber, float camber, const f32_be& radius) {
  if (!set) {
    return 0.0f;
  }
  const float spec_lean = float(Sin(g, spec_camber * kDegreesToRadians)) * radius;
  const float lean = -spec_lean;
  return MulAdd(float(Sin(g, camber * kDegreesToRadians)), radius, lean);
}

void PlaceAxles(Guest& g, CarData& data, Car& car, GuestFrame<Vector[2]>& mounts) {
  const CarSettings& settings = Settings(car);
  const CarSetup& tuning = Tuning(car);
  const SpecBlock1& spec = Block1(car);
  CarAxle& front = data.axles[0];
  CarAxle& rear = data.axles[1];
  enum { kFrontCamber = 8, kRearCamber = 9 };

  const float front_shift = CamberShift(g, settings.levels[kFrontCamber] != 0, spec.front_camber,
                                        front.camber_angle, front.radius);
  Vector& front_mount = (*mounts.get())[0];
  front_mount.y = data.front_height;
  front_mount.w = 0.0f;
  front_mount.x = data.wheelbase * 0.5f;
  front_mount.z = NegMulSub(data.front_track, 0.5f, tuning.front_width_change) + front_shift;
  VectorCopy(g, &front.position, &front_mount);

  const float rear_shift = CamberShift(g, settings.levels[kRearCamber] != 0, spec.rear_camber,
                                       rear.camber_angle, rear.radius);
  Vector& rear_mount = (*mounts.get())[1];
  rear_mount.y = data.rear_height;
  rear_mount.x = data.wheelbase * -0.5f;
  rear_mount.z = NegMulSub(data.rear_track, 0.5f, tuning.rear_width_change) + rear_shift;
  rear_mount.w = 0.0f;
  VectorCopy(g, &rear.position, &rear_mount);
}

// SetupFromCar's frame (368 bytes), as it stands when ApplyTuning and ApplySettings run
// below it: the last integer conversions' words, the tires' numbers it hands
// CarData::FillAxle, and what its prologue saved.
struct SetupFromCarFrame {
  u32_be back_chain;
  uint8_t unknown_4[76];
  u32_be curve_count;  // The torque curve's copy count, converted last.
  u32_be displacement;  // The spec's displacement word, converted before it.
  uint8_t unknown_88[40];
  f32_be front_tire[17];  // TireNumbers' order.
  uint8_t unknown_196[12];
  f32_be rear_tire[17];
  uint8_t unknown_276[12];
  u64_be kept_doubles[3];  // The caller's 29th to 31st.
  u64_be kept_words[6];  // The caller's 26th to 31st.
  u32_be return_address;
  uint8_t unknown_364[4];
};
GUEST_OFFSET(SetupFromCarFrame, curve_count, 80);
GUEST_OFFSET(SetupFromCarFrame, front_tire, 128);
GUEST_OFFSET(SetupFromCarFrame, rear_tire, 208);
GUEST_OFFSET(SetupFromCarFrame, kept_doubles, 288);
GUEST_OFFSET(SetupFromCarFrame, kept_words, 312);
GUEST_OFFSET(SetupFromCarFrame, return_address, 360);
GUEST_SIZE(SetupFromCarFrame, 368);

// The tire's numbers as the original lays them on its frame for FillAxle.
void PutTireNumbers(f32_be (&record)[17], const TireNumbers& tire) {
  const float numbers[17] = {tire.grip_a,  tire.grip_b,     tire.tire_16,      tire.tire_20,
                             tire.grip_c,  tire.grip_d,     tire.tire_32,      tire.tire_36,
                             tire.radius,  tire.width,      tire.mass,         tire.tire_56,
                             tire.tire_60, tire.grip_forward, tire.grip_lateral, tire.tire_72,
                             tire.tire_76};
  Fill(record, numbers);
}

// `caller` is what SetupFromCar's adapter knows of a recompiled caller (null from
// native code).
void SetupFromCar(Guest& g, CarData& data, Car& car, const SetupCaller* caller) {
  constexpr uint32_t kDetuned = 0x2;
  guest::StackFrame reserve(g.ctx, sizeof(SetupFromCarFrame));
  SetupFromCarFrame& frame = *At<SetupFromCarFrame>(reserve.Local(0));
  frame.back_chain = reserve.Local(sizeof(SetupFromCarFrame));
  if (caller != nullptr) {
    for (int i = 0; i < 3; i++) {
      frame.kept_doubles[i] = caller->kept_doubles[15 + i];
    }
    for (int i = 0; i < 6; i++) {
      frame.kept_words[i] = caller->kept_words[3 + i];
    }
    frame.return_address = caller->return_address;
  }

  const SpecBlock2& spec2 = *SpecBlock2Of(g, car);
  CopySpecNumbers(data, Block1(car));
  CopyGearbox(data, Block1(car));
  frame.displacement = uint32_t(spec2.displacement);
  frame.curve_count = uint32_t(CopyEngine(data, Engine(car), spec2));

  const TireNumbers front_tire = NumbersOf(*reinterpret_cast<const Tire*>(&car.setup.front_tire));
  PutTireNumbers(frame.front_tire, front_tire);
  FillAxle(data, front_tire, true);
  const TireNumbers rear_tire = NumbersOf(*reinterpret_cast<const Tire*>(&car.setup.rear_tire));
  PutTireNumbers(frame.rear_tire, rear_tire);
  FillAxle(data, rear_tire, false);
  CopyAxleNumbers(data);

  const SetupKept kept = {caller,
                          {AddressOf(&data.gear_ratios), AddressOf(&car), AddressOf(&spec2),
                           AddressOf(&car.setup.rear_tire), AddressOf(&car.setup.block1),
                           AddressOf(&data)}};
  ApplyTuning(g, data, car, kept);
  ApplySettings(g, data, car, spec2, kept);
  if ((car.unknown_3888 & kDetuned) != 0) {
    data.brake_heat_start = data.brake_heat_limit;
    data.center_of_mass_offset.y = data.center_of_mass_offset.y * 0.8f;
  }

  GuestFrame<Vector[2]> mounts(g);
  PlaceAxles(g, data, car, mounts);

  data.aero_1808 = data.aero_1704;
  data.downforce_front = data.front_lift;
  data.downforce_rear = data.rear_lift;
  data.front_brake_strength = data.front_brake;
  data.rear_brake_strength = data.rear_brake;
  data.handbrake_brake = data.unknown_148;
  for (int gear = 0; gear < 9; gear++) {
    data.gear_ratios_copy[gear] = data.gear_ratios[gear];
  }
  data.peak_torque = data.torque;
  data.final_drive_copy = data.final_drive;
  ConvertUnits(data);
  Derive(g, data);
}

// --- Vehicle::Reset ---

void Reset(Guest& g, VehicleDynamics& v) {
  const Vector* zero = At<Vector>(kZeroVector);
  for (Vector& row : v.body_rows) {
    VectorCopy(g, &row, zero);
  }
  v.speed = 0.0f;
  v.total_mass = 0.0f;
  VectorCopy(g, &v.angular_velocity, zero);
  v.unknown_80 = 0.0f;
  v.unknown_84 = 0.0f;
  v.roll = 0.0f;
  v.slip_term = 0.0f;
  v.ground_up.x = 0.0f;
  v.ground_up.y = 1.0f;
  v.ground_up.z = 0.0f;
  VectorCopy(g, &v.ground_forward, zero);
  VectorCopy(g, &v.ground_side, zero);
  game::MatrixSetIdentity(&v.ground_matrix);  // Matrix::SetIdentity
  game::MatrixSetIdentity(&v.body_matrix);    // Matrix::SetIdentity
  Scalar(g);

  v.car_data = nullptr;
  v.steering_by_speed = 0;
  for (f32_be& input : v.inputs) {
    input = 0.0f;
  }
  v.wheels_down = 0;
  VectorCopy(g, &v.unknown_352_0, zero);
  VectorCopy(g, &v.ground_forces, zero);
  VectorCopy(g, &v.ground_velocity, zero);
  VectorCopy(g, &v.unknown_400, zero);

  game::crt::FillMemory(guest::AddressOf(v.wheels), 0, 1472);  // memset
  game::crt::FillMemory(guest::AddressOf(&v.axles[0]), 0, 128);  // memset
  game::crt::FillMemory(guest::AddressOf(&v.axles[1]), 0, 128);  // memset
  Scalar(g);
  for (int w = 0; w < 4; w++) {
    v.wheel_axles[w] = nullptr;
    v.wheel_axle_data[w] = nullptr;
    v.wheels_by_load[w] = 0;
    game::QuaternionFromAxisAngle(g, &v.wheels[w].rotation, At<Vector>(kWheelAxis), 1.0);  // Quaternion::FromAxisAngle
    Scalar(g);
  }
  v.driven_axle_spin = 0.0f;
  v.engine_spin = 0.0f;
  v.engine_spin_previous = 0.0f;
  game::crt::FillMemory(guest::AddressOf(&v.unknown_2204), 0, 144);  // memset
  Scalar(g);

  constexpr float kStepLength = 0.0166666675f;  // 1/60 s.
  constexpr float kStepRate = 60.0f;
  constexpr float kSubstepLength = 0.00166666671f;
  constexpr uint32_t kSubsteps = 10;
  constexpr uint32_t kSetUpFlag = 0x2;
  v.direction = 1.0f;
  v.traction_limit = 1.0f;
  v.drag_scale = 1.0f;
  v.grip_scale = 1.0f;
  v.torque_scale = 1.0f;
  v.nitrous_factor = 1.0f;
  v.nitrous_left = 0.0f;
  v.step_length = kStepLength;
  v.unknown_2280 = 0;
  v.automatic = 1;
  v.oil_factor = 1.0f;
  v.step_iterations = kSubsteps;
  v.unknown_2360 = kStepRate;
  v.flags = kSetUpFlag;
  v.brake_efficiency = 1.0f;
  v.drive_type = 0;
  v.step_rate = kStepRate;
  v.unknown_2380[0] = 1;
  for (int i = 1; i < 8; i++) {
    v.unknown_2380[i] = 0;
  }
  v.wear_scale = 1.0f;
  v.substep_length = kSubstepLength;
  v.speed_squared = 0.0f;
  v.unknown_2448 = 0.0f;
  v.unknown_2452 = 0.0f;
  v.traction_counter = 0;
  v.traction_active = 0;
  v.abs_active = 0;
  v.nitrous_on = 0;
  v.unknown_2444 = 0;
  v.unknown_2445 = 0;
  v.in_step = 0;
  VectorCopy(g, &v.body_force, zero);
  VectorCopy(g, &v.body_torque, zero);
  v.backfire_charge = 0.0f;
  v.backfire_strength = 0.0f;
  v.tire_wear_mode = 0;
  v.throttle_used = 0.0f;
  v.backfire = 0;
  v.throttle_used_previous = 0.0f;
  v.backfire_on = 0;
  v.unknown_2524 = 0;
  VectorCopy(g, &v.unknown_axis, At<Vector>(kWheelAxis));
  // The wheels' and the body's force sums.
  game::crt::FillMemory(guest::AddressOf(v.wheel_forces), 0, 80);  // memset
  Scalar(g);

  v.grip_blend = 0.0f;
  v.unknown_2624 = 1;
  v.no_wear_grip = 0;
  for (f32_be& speed : v.shift_up_speeds) {
    speed = 0.0f;
  }
  v.has_surfaces = 0;
  for (int i = 0; i < 32; i++) {
    v.front_surfaces[i] = 0;
    v.rear_surfaces[i] = 0;
  }

  v.unknown_2924 = v.step_rate;
  v.at_rest = 0;
  v.wastegate_open = 0;
  v.unknown_2932 = 0.0f;
  v.blow_off = 0;
  v.front_load_split = 1.0f;
  v.route_position = 0;
  v.rear_load_split = 1.0f;
  v.boost = 0.0f;
  v.wastegate = 0.0f;
  v.turbo_torque_factor = 1.0f;
  v.front_downforce = 0.0f;
  v.rear_downforce = 0.0f;
  v.rear_downforce_share = 1.0f;
  v.front_downforce_share = 1.0f;
  for (f32_be& value : v.steering_state) {
    value = 0.0f;
  }
  v.unknown_3128 = 1;
  for (u32_be& value : v.unknown_3132) {
    value = 0;
  }
  v.step_count = 0;
  for (Vector& axis : v.axes_3168) {
    VectorCopy(g, &axis, At<Vector>(kWheelAxis));
  }
  v.brake_fade = 0.0f;
  v.brake_fade_copy = 0.0f;
  v.backfire_latch = 0;
  v.tipped = 0;

  for (Wheel& wheel : v.wheels) {
    wheel.wear = 0.0f;
    wheel.unknown_224[1] = 1.0f;
    wheel.ground_normal.x = 0.0f;
    wheel.ground_normal.y = 1.0f;
    wheel.ground_normal.z = 0.0f;
    wheel.brake_heat = 0.0f;
    wheel.toe = 0.0f;
    wheel.long_impulse = 0.0f;
    wheel.side_impulse = 0.0f;
    wheel.load = 0.0f;
  }
  v.unknown_2320 = 0.0f;
  v.unknown_2324 = 0.0f;
  v.unknown_2224 = 0.0f;
  v.unknown_2204 = 0.0f;
  v.engine_momentum = 0.0f;
  v.unknown_2216 = 0.0f;
  v.unknown_2272 = 0;
  v.shift_down_request = 0;
  v.shift_up_request = 0;
  v.unknown_2286 = 0;

  // Copied from the stack, as the game does.
  GuestFrame<Matrix> identity(g);
  for (Matrix* matrix : {&v.matrix_3248, &v.matrix_3312}) {
    *identity.get() = Matrix{{1.0f, 0.0f, 0.0f, 0.0f},
                             {0.0f, 1.0f, 0.0f, 0.0f},
                             {0.0f, 0.0f, 1.0f, 0.0f},
                             {0.0f, 0.0f, 0.0f, 1.0f}};
    renderer::Memcpy(g, AddressOf(matrix), AddressOf(identity.get()), 64);  // memcpy
    Scalar(g);
  }
  v.engine_shake = 0.0f;
  v.engine_shake_count = 0;
}

// --- Vehicle::SyncFromBody ---

struct SyncTemporaries {
  Vector rows[3];  // w 0.0.
  Vector mounts[4];  // In the body.
  Vector placed[4];  // By the body's matrix.
  Vector transformed;
  Vector position;
  Vector back;
  Vector half;
};

// `with_travel` moves each mount up by the wheel's travel.
void PlaceWheelMounts(Guest& g, VehicleDynamics& v, SyncTemporaries* t, bool with_travel,
                      Vector Wheel::*out) {
  for (int w = 0; w < 4; w++) {
    CarWheelSetup& setup = v.car_data->wheel_setups[w];
    VectorCopy(g, &t->mounts[w], &setup.point);
    if (with_travel) {
      t->mounts[w].y = v.wheels[w].travel + t->mounts[w].y;
    }
    const float offset = v.car_data->wheel_setups[w].offset;
    v.wheels[w].lateral_offset = offset;
    t->mounts[w].z = offset;
  }
  for (int w = 0; w < 4; w++) {
    const Vector* placed = game::MatrixTransformPoint(g, &t->transformed, &v.body_matrix,
                                                      &t->mounts[w]);  // Matrix::TransformPoint
    Scalar(g);
    VectorCopy(g, &t->placed[w], placed);
  }
  for (int w = 0; w < 4; w++) {
    VectorCopy(g, &(v.wheels[w].*out), &t->placed[w]);
  }
}

void SyncAxle(Guest& g, VehicleDynamics& v, SyncTemporaries* t, int axle) {
  Wheel& left = v.wheels[2 * axle];
  Wheel& right = v.wheels[2 * axle + 1];
  v.axles[axle].track = left.lateral_offset - right.lateral_offset;
  const Vector* sum = game::Vec3Sum(g, &t->back, &left.mount_point,
                                    &right.mount_point);  // Vec3::Sum
  Scalar(g);
  FloatCall(g, double(0.5f), [&](double scale) {  // Vec3::Scaled
    game::vec::Scaled(t->position, *sum, scale);
    return scale;
  });
  const uint32_t half = AddressOf(&t->position);
  VectorCopy(g, &v.axles[axle].mounts_midpoint, At<Vector>(half));
}

void SyncFromBody(Guest& g, VehicleDynamics& v) {
  GuestFrame<SyncTemporaries> t(g);
  RigidBody* body = v.body;
  for (int row = 0; row < 3; row++) {
    const Matrix& matrix = *RigidBodyMatrix(body);  // RigidBody::Matrix
    Scalar(g);
    const Vector& axis = row == 0 ? matrix.right : row == 1 ? matrix.up : matrix.forward;
    t->rows[row] = Vector{axis.x, axis.y, axis.z, 0.0f};
    VectorCopy(g, &v.body_rows[row], &t->rows[row]);
  }
  v.speed = game::RigidBodyField160(body)->x;  // RigidBody::Speed
  Scalar(g);
  VectorCopy(g, &v.angular_velocity, &body->angular_velocity);
  game::MatrixCopy(&v.body_matrix, RigidBodyMatrix(body));  // Matrix::CopyRows
  Scalar(g);
  for (int w = 0; w < 4; w++) {
    t->mounts[w].w = 0.0f;
    t->placed[w].w = 0.0f;
  }
  Sin(g, v.roll);  // The result isn't used.

  PlaceWheelMounts(g, v, t.get(), true, &Wheel::position);
  PlaceWheelMounts(g, v, t.get(), false, &Wheel::mount_point);

  // The draw matrix: matrix_3248 about the body's position.
  t->position = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  t->position = *game::RigidBodyPosition(body);  // RigidBody::Position
  Scalar(g);
  t->back = Vector{-t->position.x, -t->position.y, -t->position.z, -t->position.w};
  game::MatrixMultiplyTranslation(g, &v.matrix_3312, &v.body_matrix, &t->back);
  Scalar(g);
  game::MatrixMultiply(g, &v.matrix_3312, &v.matrix_3312, &v.matrix_3248);  // Matrix::Multiply
  Scalar(g);
  game::MatrixMultiplyTranslation(g, &v.matrix_3312, &v.matrix_3312, &t->position);
  Scalar(g);
  reinterpret_cast<game::RigidBody*>(v.body.get())->draw_matrix = AddressOf(&v.matrix_3312);

  SyncAxle(g, v, t.get(), 0);
  SyncAxle(g, v, t.get(), 1);
}

// --- Vehicle::SetUpGearing ---

// Each gear shifts up where the engine nears the rev limit or the next gear
// pulls harder.
void SetUpGearing(Guest& g, VehicleDynamics& v, VehicleDynamics* d) {
  constexpr float kTopSpeed = 130.0f;  // The shift-up speeds' search, and the top gear's.
  constexpr float kSpeedStep = 0.0277777798f;
  constexpr float kRadiansToRpm = 9.54929638f;
  constexpr float kShiftRpm = 0.95f;
  constexpr float kNextGearPull = 0.9f;
  CarData& data = *v.car_data;

  // Four-wheel drive: the rear's radius and both axles' mean inertia.
  if (v.drive_type < 1) {
    v.driven_wheel_radius = data.axles[0].radius;
    v.driven_wheel_inertia = data.axles[0].wheel_inertia;
  } else {
    v.driven_wheel_radius = data.axles[1].radius;
    float inertia = data.axles[1].wheel_inertia;
    if (v.drive_type != 1) {
      inertia = (inertia + data.axles[0].wheel_inertia) * 0.5f;
    }
    v.driven_wheel_inertia = inertia;
  }
  v.engine_inertia = data.unknown_1540 * data.final_drive_copy * data.final_drive_copy;
  game::VehicleSetGearValues(d);  // Vehicle::SetGearValues
  Scalar(g);

  const float rev_limit = data.rev_limit_normalized;
  const float inverse_radius = 1.0f / v.driven_wheel_radius;
  const uint32_t speeds = AddressOf(v.shift_up_speeds);
  v.shift_up_speeds[0] = 0.0f;
  *guest::Element<f32_be>(speeds, data.gear_count) = inverse_radius * kTopSpeed;
  if (data.gear_count > 1) {
    const float shift_rpm = rev_limit * kShiftRpm;
    for (uint32_t gear = 1; gear < data.gear_count; gear++) {
      const float inverse_max_rpm = 1.0f / data.max_rpm;
      const float final_drive = data.final_drive_copy;
      const float scale = data.unknown_1544;
      const float ratio = data.gear_ratios_copy[gear] * final_drive;
      const float pull = data.gear_table_1500[gear] * scale;
      const float next_ratio = data.gear_ratios_copy[gear + 1] * final_drive;
      const float next_pull = data.gear_table_1500[gear + 1] * scale;
      float speed = 0.0f;
      while (true) {
        const float wheel_spin = speed * inverse_radius;
        const float rpm = inverse_max_rpm * wheel_spin * kRadiansToRpm;
        const float engine = rpm * ratio;
        if (shift_rpm < engine) {
          *guest::Element<f32_be>(speeds, gear) = wheel_spin;
          break;
        }
        const double torque = FloatCall(g, double(engine), [&](double rpm) { return double(game::VehicleEngineTorque(*d, float(rpm))); });  // Vehicle::EngineTorque
        const double next_torque =
            FloatCall(g, double(rpm * next_ratio), [&](double rpm) { return double(game::VehicleEngineTorque(*d, float(rpm))); });  // Vehicle::EngineTorque
        const float next = Product(next_pull, next_torque) * next_ratio * kNextGearPull;
        const float now = Product(pull, torque) * ratio;
        if (now < next) {
          *guest::Element<f32_be>(speeds, gear) = wheel_spin;
          break;
        }
        speed = speed + kSpeedStep;
        if (!(speed < kTopSpeed)) {
          break;
        }
      }
    }
  }

  v.unknown_2300 = data.engine_inertia_2 + data.engine_inertia + data.gear_table_1464[1];
  float peak = 0.0f;
  uint32_t peak_index = 0;
  for (uint32_t i = 0; i < 32; i++) {
    const float point = data.torque_curve[i];
    if (peak < point) {
      peak = point;
      peak_index = i;
    }
  }
  const float peak_rpm = float(double(uint64_t(peak_index))) * 0.03125f;
  v.peak_torque_rpm = peak_rpm;
  constexpr float kIdleWeight = 0.399999976f;  // The game's 0.4, a bit under.
  v.unknown_2292 = MulAdd(data.idle_rpm, kIdleWeight, peak_rpm * 0.6f);
}

// --- Vehicle::SetUpPhysics, ResetPhysics, DestroyPhysics ---

void SetGroups(Guest& g, uint32_t object, uint32_t groups) {
  constexpr uint32_t kAll = 0xFFFFFFFF;
  constexpr uint32_t kSharedGroups = 0x07000000;
  constexpr uint32_t kGroup24 = 0x01000000;
  game::CollisionObjectRemoveGroups(g, At<game::CollisionObject>(object), kAll);  // CollisionObject::RemoveGroups
  // CollisionObject::RemoveResponseGroups
  At<game::CollisionObject>(object)->response_groups &= ~kAll;
  game::CollisionObjectRemovePushOutGroups(At<game::CollisionObject>(object), kAll);  // CollisionObject::RemovePushOutGroups
  At<game::CollisionObject>(object)->unknown_252 &= ~kAll;  // CollisionObject::RemoveGroups4 (sub_820B7BB8)
  Scalar(g);
  const uint32_t bits = groups | kSharedGroups;
  game::CollisionObjectAddGroups(g, At<game::CollisionObject>(object), bits);  // CollisionObject::AddGroups
  game::AddResponseGroups(At<game::CollisionObject>(object),
                          bits);  // CollisionObject::AddResponseGroups
  Scalar(g);
  game::CollisionObjectAddPushOutGroups(At<game::CollisionObject>(object), bits);  // CollisionObject::AddPushOutGroups
  Scalar(g);
  At<game::CollisionObject>(object)->unknown_252 &= ~kGroup24;  // CollisionObject::RemoveGroups4
  Scalar(g);
}

void SetUpBody(Guest& g, VehicleDynamics& v) {
  constexpr float kSpinCap = 4.0f;
  constexpr float kGravityY = -9.8f;
  game::RigidBodyReset(g, v.body.get());  // RigidBody::Reset
  Scalar(g);
  FloatCall(g, double(float(v.total_mass)), [&](double mass) {  // RigidBody::SetMass
    game::RigidBodySetMass(g, v.body.get(), mass);
    return g.ctx.f1.f64;
  });
  game::RigidBodySetInertia(g, v.body.get(), &v.car_data->inertia);  // RigidBody::SetInertia
  Scalar(g);
  game::RigidBodySetCenterOfMass(g, v.body.get(), &v.car_data->center_of_mass);  // RigidBody::SetCenterOfMass
  Scalar(g);
  game::RigidBodySetFloat48(v.body.get(), At<f32_be>(kBodySpeedCap));  // RigidBody::SetFloat48
  Scalar(g);
  FloatCall(g, double(kSpinCap), [&](double value) {  // RigidBody::SetSpinCap
    v.body.get()->spin_cap = float(value);
    return value;
  });
  GuestFrame<Vector> gravity(g);
  *gravity.get() = Vector{0.0f, kGravityY, 0.0f, 0.0f};
  game::RigidBodySetGravity(g, v.body.get(), gravity.get());  // RigidBody::SetGravity
  Scalar(g);
}

void SetUpCollision(Guest& g, VehicleDynamics& v, uint32_t groups) {
  constexpr float kFriction = 0.2f;
  uint32_t box = game::memory::OperatorNew(g, 496);  // operator new
  Scalar(g);
  if (box != 0) {
    box = AddressOf(game::BoxShapeConstruct(g, At<game::BoxShape>(box),
                                            &v.car_data->unknown_1760,
                                            &v.car_data->unknown_1776));  // BoxShape::BoxShape
    Scalar(g);
  }
  v.other_object = box;
  g.ctx.fpscr.disableFlushMode();  // Shape::SetValue16
  At<game::BoxShape>(box)->shape.unknown_16 = float(v.car_data->box_1792);
  FloatCall(g, double(float(v.car_data->box_1796)), [&](double value) {  // Shape::SetValue20
    At<game::BoxShape>(v.other_object)->shape.unknown_20 = float(value);
    return value;
  });
  FloatCall(g, double(float(v.car_data->box_1792)), [&](double value) {  // Shape::SetValue24
    At<game::BoxShape>(v.other_object)->shape.unknown_24 = float(value);
    return value;
  });
  FloatCall(g, double(float(v.car_data->box_1796)), [&](double value) {  // Shape::SetFriction
    At<game::BoxShape>(v.other_object)->shape.unknown_28 = float(value);
    return value;
  });
  const uint32_t object = AddressOf(game::CollisionWorldAddObject(
      g, v.body.get(), At<game::Shape>(v.other_object), groups));  // CollisionWorld::AddObject
  Scalar(g);
  v.collision_object = At<game::CollisionObject>(object);
  GuestFrame<Vector> size(g);
  *size.get() = Vector{1.0f, 0.25f, 1.0f, 0.0f};
  game::CollisionObjectSetSize(v.collision_object.get(), size.get());  // CollisionObject::SetSize
  Scalar(g);
  FloatCall(g, double(kFriction), [&](double value) {  // CollisionObject::SetValue224
    v.collision_object.get()->torque_scale = float(value);
    return value;
  });
  SetGroups(g, v.collision_object.address, groups);
}

void SetUpDownforce(VehicleDynamics& v, const CarData& data) {
  constexpr float kTireScale = 0.125f;
  const float mass = v.total_mass;
  const float tires = data.axles[1].tire_76 + data.axles[0].tire_76;
  const float scale = NegMulSub(tires * mass, kTireScale, 1.0f);
  v.front_downforce = data.front_mass_share * mass * kGravity;
  v.rear_downforce = data.rear_mass_share * mass * kGravity;
  float front = std::fabs(data.front_mass_share / scale);
  float rear = std::fabs(data.rear_mass_share / scale);
  v.front_downforce_share = Clamp01(front);
  v.rear_downforce_share = Clamp01(rear);
}

// `keep_body` reuses the body; the collision box and object are always made again.
void SetUpPhysics(Guest& g, VehicleDynamics* d, CarData* data, uint8_t automatic,
                  uint32_t groups, bool keep_body) {
  VehicleDynamics& v = View(d);
  Reset(g, v);
  game::crt::FillMemory(guest::AddressOf(v.wheels), 0, 1472);  // memset
  Scalar(g);
  v.car_data = data;
  v.unknown_2624 = 1;
  for (int w = 0; w < 4; w++) {
    const bool front = w == 0 || w == 1;
    v.wheel_axle_data[w] = &v.car_data->axles[front ? 0 : 1];
    v.wheel_axles[w] = &v.axles[front ? 0 : 1];
  }
  const CarData& car_data = *v.car_data;
  v.total_mass = MulAdd(car_data.axles[1].wheel_mass + car_data.axles[0].wheel_mass, 2.0f,
                        car_data.mass);

  if (!keep_body) {
    uint32_t body = game::memory::OperatorNew(g, 528);  // operator new
    Scalar(g);
    if (body != 0) {
      body = AddressOf(game::RigidBodyConstruct(g, At<RigidBody>(body)));  // RigidBody::RigidBody
      Scalar(g);
    }
    v.body = At<RigidBody>(body);
  }
  SetUpBody(g, v);
  if (keep_body) {
    if (v.collision_object.address != 0) {
      game::CollisionWorldRemoveObject(g, v.collision_object.get());  // CollisionWorld::RemoveObject
      Scalar(g);
    }
    v.collision_object = nullptr;
    if (v.other_object != 0) {
      g.CallVirtual(At<game::Shape>(v.other_object), guest::kDeletingDestructorSlot, 1);
      Scalar(g);
      v.other_object = 0;
    }
  }
  SetUpCollision(g, v, groups);

  v.inputs[0] = 0.0f;
  v.inputs[1] = 0.0f;
  v.inputs[3] = 0.0f;
  v.unknown_3128 = 0;
  v.inputs[4] = 0.0f;
  v.steering_by_speed = 0;
  v.inputs[6] = 0.0f;
  v.inputs[11] = 0.0f;
  if (keep_body) {
    VectorCopy(g, &v.unknown_352_0, At<Vector>(kZeroVector));
    VectorCopy(g, &v.ground_velocity, At<Vector>(kZeroVector));
  }
  game::crt::FillMemory(guest::AddressOf(v.wheels), 0, 1472);  // memset
  game::crt::FillMemory(guest::AddressOf(&v.axles[0]), 0, 128);  // memset
  game::crt::FillMemory(guest::AddressOf(&v.axles[1]), 0, 128);  // memset
  game::crt::FillMemory(guest::AddressOf(&v.unknown_2204), 0, 144);  // memset
  Scalar(g);
  for (Wheel& wheel : v.wheels) {
    wheel.unknown_224[1] = 1.0f;
    wheel.wear = 0.0f;
  }
  v.axles[0].grip = 1.0f;
  v.axles[1].grip = 1.0f;
  SetUpDownforce(v, *v.car_data);

  v.automatic = automatic;
  SetUpGearing(g, v, d);
  SyncFromBody(g, v);
  game::VehicleProbeGround(g, View(d));
  Scalar(g);

  v.drive_type = data->drive_type;
  v.axles[0].torque_share = data->front_torque_share;
  v.axles[1].torque_share = 1.0f - data->front_torque_share;
  v.front_load_split = MulAdd(1.0f - data->unknown_1832, 0.5f, 1.0f);
  v.rear_load_split = NegMulSub(1.0f - data->unknown_1832, 0.25f, 1.0f);
  for (Wheel& wheel : v.wheels) {
    wheel.abs_count = 0;
  }
  v.axles[0].abs_threshold = v.car_data->front_abs_threshold;
  v.axles[1].abs_threshold = v.car_data->rear_abs_threshold;

  // A one-gear car is a CVT.
  const CarData& gearbox = *v.car_data;
  if (int32_t(gearbox.gear_count) == 1) {
    const float ratio = gearbox.gear_ratios_copy[1];
    v.cvt_ratio = ratio;
    const float total = gearbox.final_drive_copy * ratio;
    const float inertia = v.engine_inertia;
    v.unknown_2320 = 0.0f;
    v.unknown_2324 = inertia;
    v.unknown_2312 = v.driven_wheel_inertia + inertia;
    v.gear_value_2304 = std::fabs(total);
    v.gear_value_2308 = gearbox.unknown_1544 * gearbox.gear_table_1500[1];
  }
}

void DestroyPhysics(Guest& g, VehicleDynamics& v) {
  if (v.collision_object.address != 0) {
    game::CollisionWorldRemoveObject(g, v.collision_object.get());  // CollisionWorld::RemoveObject
    Scalar(g);
    v.collision_object = nullptr;
  }
  if (v.other_object != 0) {
    g.CallVirtual(At<game::Shape>(v.other_object), guest::kDeletingDestructorSlot, 1);
    Scalar(g);
    v.other_object = 0;
  }
  if (RigidBody* body = v.body) {
    game::memory::OperatorDelete(g, body);  // operator delete
    Scalar(g);
    v.body = nullptr;
  }
}

}  // namespace

// --- For other native code ---

void game::SetUpCarData(Guest& g, CarData* data, Car* car) { SetupFromCar(g, *data, *car, nullptr); }

void game::ResetVehicle(Guest& g, VehicleDynamics* d) { Reset(g, View(d)); }
void game::SyncVehicleFromBody(Guest& g, VehicleDynamics* d) { SyncFromBody(g, View(d)); }
void game::SetUpVehicleGearing(Guest& g, VehicleDynamics* d) { SetUpGearing(g, View(d), d); }

void game::SetUpVehiclePhysics(Guest& g, VehicleDynamics* d, CarData* data, uint8_t automatic,
                               uint32_t groups) {
  SetUpPhysics(g, d, data, automatic, groups, false);
}

void game::ResetVehiclePhysics(Guest& g, VehicleDynamics* d, CarData* data, uint32_t groups) {
  SetUpPhysics(g, d, data, 1, groups, true);
}

void game::DestroyVehiclePhysics(Guest& g, VehicleDynamics* d) { DestroyPhysics(g, View(d)); }

// --- The adapters ---

#define SBX_VEHICLE_SETUP_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                 \
  Guest g(ctx, base);                    \
  Scalar(g);

// Vehicle::SetupFromCar: r3 the car data, r4 the car.
extern "C" GUEST_FUNC(sub_820C2608) {
  SBX_VEHICLE_SETUP_FALLBACK(sub_820C2608)
  // What the original's frames save of the caller.
  const PPCRegister* words[9] = {&ctx.r23, &ctx.r24, &ctx.r25, &ctx.r26, &ctx.r27,
                                 &ctx.r28, &ctx.r29, &ctx.r30, &ctx.r31};
  const PPCRegister* doubles[18] = {&ctx.f14, &ctx.f15, &ctx.f16, &ctx.f17, &ctx.f18, &ctx.f19,
                                    &ctx.f20, &ctx.f21, &ctx.f22, &ctx.f23, &ctx.f24, &ctx.f25,
                                    &ctx.f26, &ctx.f27, &ctx.f28, &ctx.f29, &ctx.f30, &ctx.f31};
  SetupCaller caller;
  for (int i = 0; i < 9; i++) {
    caller.kept_words[i] = words[i]->u64;
  }
  for (int i = 0; i < 18; i++) {
    caller.kept_doubles[i] = doubles[i]->u64;
  }
  caller.return_address = uint32_t(ctx.lr);
  SetupFromCar(g, *At<CarData>(ctx.r3.u32), *At<Car>(ctx.r4.u32), &caller);
}

// Vehicle::Reset: r3 the vehicle's physics part.
extern "C" GUEST_FUNC(sub_820B0DD0) {
  SBX_VEHICLE_SETUP_FALLBACK(sub_820B0DD0)
  game::ResetVehicle(g, At<VehicleDynamics>(ctx.r3.u32));
}

// Vehicle::SyncFromBody: r3 the vehicle's physics part.
extern "C" GUEST_FUNC(sub_820B12B0) {
  SBX_VEHICLE_SETUP_FALLBACK(sub_820B12B0)
  game::SyncVehicleFromBody(g, At<VehicleDynamics>(ctx.r3.u32));
}

// Vehicle::SetUpGearing: r3 the vehicle's physics part.
extern "C" GUEST_FUNC(sub_820B4940) {
  SBX_VEHICLE_SETUP_FALLBACK(sub_820B4940)
  game::SetUpVehicleGearing(g, At<VehicleDynamics>(ctx.r3.u32));
}

// Vehicle::SetUpPhysics: r3 the vehicle's physics part, r4 its car data, r5
// automatic, r6 its collision groups.
extern "C" GUEST_FUNC(sub_820B5508) {
  SBX_VEHICLE_SETUP_FALLBACK(sub_820B5508)
  game::SetUpVehiclePhysics(g, At<VehicleDynamics>(ctx.r3.u32), At<CarData>(ctx.r4.u32),
                            uint8_t(ctx.r5.u32), ctx.r6.u32);
}

// Vehicle::ResetPhysics: r3 the vehicle's physics part, r4 its car data, r5
// its collision groups.
extern "C" GUEST_FUNC(sub_820B59A0) {
  SBX_VEHICLE_SETUP_FALLBACK(sub_820B59A0)
  game::ResetVehiclePhysics(g, At<VehicleDynamics>(ctx.r3.u32), At<CarData>(ctx.r4.u32),
                            ctx.r5.u32);
}

// Vehicle::DestroyPhysics: r3 the vehicle's physics part.
extern "C" GUEST_FUNC(sub_820B0D58) {
  SBX_VEHICLE_SETUP_FALLBACK(sub_820B0D58)
  game::DestroyVehiclePhysics(g, At<VehicleDynamics>(ctx.r3.u32));
}
