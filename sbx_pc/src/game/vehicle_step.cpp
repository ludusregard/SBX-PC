// Vehicle::PhysicsStep in C++ (game/physics.h), run twice a
// tick per car in the game's order.
//
// Replays depend on every float here: operations run in the game's order, a fused
// multiply-add rounds once from a double fma (MulAdd and its kin), and integer
// conversions saturate. The scalar unit runs without flush to zero: each adapter sets
// that mode, and so does each call back from recompiled code (the vector library turns
// it on). Vector, matrix and quaternion math, the C runtime's math and the ground
// query stay recompiled.

#include <bit>
#include <climits>
#include <cmath>
#include <cstdint>

#include <simde/x86/sse2.h>

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/math.h"
#include "game/matrix_math.h"
#include "game/physics.h"
#include "game/track_collision.h"
#include "game/vehicle.h"

// No multiply and add may be fused unless written so.
#if defined(__clang__)
#pragma clang fp contract(off)
#endif


namespace {

using game::CarAxle;
using game::CarData;
using game::CollisionObject;
using game::Contact;
using game::GroundResult;
using game::Matrix;
using game::RigidBody;
using game::SteerRecord;
using game::Vector;
using game::VehicleAxle;
using game::VehicleDynamics;
using game::Wheel;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::f32_be;
using guest::Guest;
using guest::GuestFrame;
using game::SteerRecordCurve;
using game::SteerRecordFill;


// --- Floats ---

// No flush to zero; set on entry and after each call into recompiled code.
void ScalarMode(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// a * b + c, a * b - c and c - a * b, each rounded once.
float MulAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
float MulSub(float a, float b, float c) { return float(std::fma(double(a), double(b), -double(c))); }
float NegMulSub(float a, float b, float c) { return -MulSub(a, b, c); }

// x * -1.0 as the game's multiply gives it: a NaN keeps its sign (made quiet),
// where a compiler would emit a negation.
float TimesMinusOne(float x) {
  if (std::isnan(x)) {
    return std::bit_cast<float>(std::bit_cast<uint32_t>(x) | 0x00400000u);
  }
  return -x;
}

// --- Recompiled callees that return a float ---

float Sqrt(Guest& g, float x) {
  ScalarMode(g);
  return game::vec::Sqrt(double(x));
}

// Vehicle::SurfaceValue12, 16 or 20 (car_physics.cpp).
float SurfaceValue(Guest& g, Guest::Function* value, game::VehicleDynamics& d, int wheel) {
  g.Call(value, &d, wheel);
  ScalarMode(g);
  return float(g.ctx.f1.f64);
}

// --- The car data ---

const CarData& Numbers(const VehicleDynamics& d) {
  return *reinterpret_cast<const CarData*>(d.car_data.get());
}

bool IsFront(int wheel) { return wheel < 2; }

}  // namespace

namespace {

// --- The step's start ---

// From .rdata.
constexpr float kOne = 1.0f;
constexpr float kZero = 0.0f;
constexpr float kMinusOne = -1.0f;
constexpr float kHalf = 0.5f;

// Vehicle::BeginStep
void BeginStep(Guest& g, VehicleDynamics& d, float step_length) {
  const float rate = kOne / step_length;
  d.step_length = step_length;
  d.step_rate = rate;
  for (Vector& forces : d.wheel_forces) {
    *(&forces) = *At<Vector>(game::kZeroVector);  // Vec4::Copy
  }
  *(&d.body_forces) = *At<Vector>(game::kZeroVector);  // Vec4::Copy
  ScalarMode(g);
  d.unknown_2448 = kZero;
  d.unknown_2452 = kZero;
  for (const auto& axle : d.wheel_axles) {
    axle->locked = 0;
  }
  d.step_count = d.step_count + 1;
}

// Vehicle::WheelLoads
void WheelLoads(VehicleDynamics& d) {
  if (d.wheels_down == 0) {
    for (Wheel& wheel : d.wheels) {
      wheel.load = kZero;
    }
    return;
  }
  for (Wheel& wheel : d.wheels) {
    const float force = wheel.suspension_force;
    wheel.load = wheel.on_ground == 0 || force < kZero ? kZero : force;
  }
}

// Vehicle::TurnWheels: visual wheel rotation, slowed past about 30 degrees a step.
void TurnWheels(VehicleDynamics& d) {
  constexpr float kMaxTurn = 0.52f;
  constexpr float kMinTurn = -0.52f;
  constexpr float kTurnSlowing = 0.032f;
  constexpr float kTurnSlowingNegative = -0.032f;
  constexpr float kPi = 3.1415927f;
  constexpr float kMinusPi = -3.1415927f;
  constexpr float kTwoPi = 6.2831855f;
  constexpr float kOneOverTwoPi = 0.15915494f;
  for (Wheel& wheel : d.wheels) {
    float turn = -(wheel.spin * d.step_length);
    if (turn > kMaxTurn) {
      turn = NegMulSub(turn, kTurnSlowing, kMaxTurn);
    } else if (turn < kMinTurn) {
      turn = MulSub(turn, kTurnSlowingNegative, kMaxTurn);
    }
    float angle = wheel.angle + turn;
    const float turns = float(base::TruncateToInt32(double(angle * kOneOverTwoPi)));
    angle = NegMulSub(turns, kTwoPi, angle);
    wheel.angle = angle;
    if (angle > kPi) {
      wheel.angle = angle - kTwoPi;
    } else if (angle < kMinusPi) {
      wheel.angle = angle + kTwoPi;
    }
  }
}

// Vehicle::EngineTorque: rpm is normalized; the curve has 32 points.
float EngineTorque(const VehicleDynamics& d, float rpm) {
  const CarData& car = Numbers(d);
  if (!(rpm < kOne)) {
    return kZero;
  }
  if (!(rpm > car.idle_rpm)) {
    rpm = car.idle_rpm;
  }
  constexpr float kCurvePoints = 32.0f;
  const float position = rpm * kCurvePoints;
  // Wraps when the truncated position is 0.
  const uint32_t below = uint32_t(base::TruncateToInt64(double(position))) - 1;
  float torque;
  if (below == 32) {
    torque = car.torque;
  } else {
    float from_point = position - kOne;
    if (from_point < kZero) {
      from_point = kZero;
    }
    const uint32_t curve = AddressOf(car.torque_curve);
    const float low = *Element<f32_be>(curve, below);
    const float high = *Element<f32_be>(curve, below + 1);
    const float t = from_point - float(double(below));
    torque = MulAdd(low, kOne - t, high * t);
  }
  return d.turbo_torque_factor * car.peak_torque * torque;
}

// Vehicle::SuspensionSpring: returns the force on the body; `speed` is kept for the
// next step. A wheel dropping faster than the spring can follow returns the axle's
// static load, negated.
float SuspensionSpring(VehicleDynamics& d, int w, float compression, float& speed) {
  constexpr float kGravity = 9.8f;
  constexpr float kStiffeningStart = 0.8f;  // Of the travel limit.
  constexpr float kStiffening = 20.0f;
  Wheel& wheel = d.wheels[w];
  const Wheel& partner = d.wheels[w ^ 1];
  const CarAxle& axle = *d.wheel_axle_data[w];
  const float travel = wheel.travel;
  float x = travel + compression;

  const float anti_roll = (partner.travel_previous - wheel.travel_previous) * kHalf * axle.suspension.anti_roll;
  const float sag = MulAdd(axle.suspension.effective_mass / axle.suspension.spring_rate, kGravity, travel);
  const float reach = MulSub(sag, axle.suspension.spring_rate, anti_roll) / axle.suspension.damping_rebound * d.step_length;
  float damping;
  if (compression > kZero) {
    damping = axle.suspension.damping_bump * compression;
  } else {
    if (reach > kZero && compression < -reach) {
      wheel.travel = travel - reach;
      return -axle.suspension.load;
    }
    damping = axle.suspension.damping_rebound * compression;
  }

  const float start_speed = speed;
  const float substep = d.substep_length;
  float momentum = MulSub(speed, axle.suspension.effective_mass, damping);
  for (uint32_t i = 0; i < d.step_iterations; i++) {
    const float limit = axle.suspension.travel_limit * kStiffeningStart;
    float force;
    if (!(x < limit)) {
      const float spring = axle.suspension.spring_rate * x;
      force = NegMulSub((x - limit) * axle.suspension.spring_rate, kStiffening, -spring);
    } else {
      force = -(x * axle.suspension.spring_rate);
    }
    const float v = speed;
    if (v > kZero) {
      force = NegMulSub(axle.suspension.damping_bump, v, force);
    } else {
      force = NegMulSub(v, axle.suspension.damping_rebound, force);
    }
    momentum = MulAdd(force, substep, momentum);
    const float new_speed = axle.suspension.inverse_mass * momentum;
    speed = new_speed;
    x = MulAdd(new_speed, substep, x);
  }
  wheel.travel = x;
  return (speed - start_speed) * (kMinusOne / d.step_length) * axle.suspension.effective_mass;
}

}  // namespace

namespace game {

// SteerRecord::Fill: the front tires' self-aligning numbers for the steering.
void SteerRecordFill(SteerRecord& record, const CarAxle& front, float load_in, float scale,
                     float factor) {
  constexpr float kScaledLoad = 1.05f;
  constexpr float kPastPeak = 0.2f;
  constexpr float kMinimumStiffness = 0.001f;
  constexpr float kRatioScale = 3.0f;
  const float load = load_in * scale;
  record.tire_numbers = AddressOf(&front.grip_a_scale);
  record.tire_numbers_32 = AddressOf(&front.grip_c_scale);
  record.load = load;
  const float scaled_load = load * kScaledLoad;
  record.scaled_load = scaled_load;
  float x = load_in;
  if (load_in > front.grip_b) {
    x = MulAdd(load_in - front.grip_b, kPastPeak, front.grip_b);
  }
  float stiffness = NegMulSub(front.grip_a_curve, x, front.grip_a_scale);
  if (!(stiffness > kZero)) {
    stiffness = kMinimumStiffness;
  }
  const float value = stiffness * x;
  record.stiffness = value;
  const float peak = value * factor;
  record.peak_force = peak;
  record.ratio_a = value / (load * kRatioScale);
  record.ratio_b = value / (scaled_load * kRatioScale);
  record.ratio_c = peak / value;
}

}  // namespace game

namespace {

}  // namespace

namespace {

// --- The brakes and the tires ---

// Vehicle::AntiLock (each substep)
void AntiLock(Guest& g, VehicleDynamics& d) {
  constexpr float kMetersPerSecondToKmh = 3.6f;
  constexpr float kAbsMinimumKmh = 10.0f;
  d.abs_active = 0;
  for (Wheel& wheel : d.wheels) {
    wheel.brake = d.brake;
  }
  if (d.abs == 0 || d.speed * kMetersPerSecondToKmh < kAbsMinimumKmh || !(d.brake > kZero)) {
    return;
  }
  for (int w = 0; w < 4; w++) {
    Wheel& wheel = d.wheels[w];
    if (wheel.on_ground == 0) {
      continue;
    }
    const float threshold = kOne - d.axles[IsFront(w) ? 0 : 1].abs_threshold;
    const float long_slip = wheel.long_slip;
    if (long_slip < kZero) {
      const float side_slip = wheel.side_slip;
      if (Sqrt(g, MulAdd(side_slip, side_slip, long_slip * long_slip)) > threshold) {
        wheel.brake = kZero;
        wheel.abs_count = wheel.abs_count + 1;
        continue;
      }
    }
    wheel.brake = d.brake;
  }
}

// Vehicle::BrakeTorques (each substep)
void BrakeTorques(VehicleDynamics& d) {
  for (Wheel& wheel : d.wheels) {
    wheel.brake_force = kZero;
    wheel.brake_share = kZero;
    wheel.brake_torque = kZero;
  }
  const float handbrake = d.handbrake;
  if (d.brake + handbrake == kZero) {
    return;
  }
  const CarData& car = Numbers(d);
  const float rear_load = car.axles[1].suspension.load;
  const float front = car.axles[0].suspension.load * car.front_brake_strength;
  const float rear_handbrake = car.handbrake_brake * rear_load * handbrake;
  const float rear = car.rear_brake_strength * rear_load;
  for (int w = 0; w < 4; w++) {
    Wheel& wheel = d.wheels[w];
    const float applied = wheel.brake * d.brake_efficiency;
    if (IsFront(w)) {
      wheel.brake_share = kOne;
      wheel.brake_torque = applied * front;
    } else {
      const float footbrake = applied * rear;
      const float torque = footbrake + rear_handbrake;
      wheel.brake_share = footbrake / torque;
      wheel.brake_torque = torque;
    }
  }
}

// The vector library turns flush to zero on.
Vector* Scaled(Guest& g, Vector* out, const Vector* v, float by) {
  ScalarMode(g);
  game::vec::Scaled(*out, *v, double(by));  // Vec4::Scaled
  return out;
}
Vector* Sum(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  ScalarMode(g);
  game::vec::Sum(*out, *a, *b);  // Vec3::Sum
  return out;
}
void AddTo(Guest& g, Vector* v, const Vector* offset) {
  ScalarMode(g);
  game::vec::AddTo(*v, *offset);  // Vec3::AddTo
}

// Vehicle::AccumulateTireForces (each substep)
void AccumulateTireForces(Guest& g, VehicleDynamics& d) {
  struct Temporaries {
    Vector share;
    Vector side;
    Vector forward;
    Vector both;
  };
  GuestFrame<Temporaries> t(g);
  for (int w = 0; w < 4; w++) {
    Wheel& wheel = d.wheels[w];
    const float long_force = wheel.long_force;
    const float side_force = wheel.side_force;
    wheel.long_impulse = MulAdd(d.substep_length / d.step_length, long_force, wheel.long_impulse);
    wheel.side_impulse = MulAdd(d.substep_length / d.step_length, side_force, wheel.side_impulse);
    Scaled(g, &t->side, &wheel.side_axis, side_force);
    Scaled(g, &t->forward, &wheel.forward_axis, wheel.long_force);
    Sum(g, &t->both, &t->forward, &t->side);
    Scaled(g, &t->share, &t->both, d.substep_length / d.step_length);
    AddTo(g, &d.wheel_forces[w], &t->share);
  }
}

// Magic formula B, C, D, E (stiffness, shape, peak, curvature), in writable data.
struct TireCoefficients {
  f32_be b, c, d, e;
};

double Atan(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.ctx.f1.f64 = game::crt::ArcTan(g, g.ctx.f1.f64);  // atan
  ScalarMode(g);
  return g.ctx.f1.f64;
}
double Sin(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.ctx.f1.f64 = game::crt::Sin(g, g.ctx.f1.f64);  // sin
  ScalarMode(g);
  return g.ctx.f1.f64;
}

// Tire::MagicFormula: Pacejka's, computed as D sin(C atan((E/B atan(Bx) + (1 - E)x) B)),
// each atan and sin rounded to float.
float MagicFormula(Guest& g, const TireCoefficients& k, float x) {
  const float atan_bx = float(Atan(g, double(k.b * x)));
  const float e = k.e;
  const float b = k.b;
  const float inner = MulAdd(e / b, atan_bx, (kOne - e) * x) * b;
  const float angle = float(Atan(g, double(inner)));
  const float sine = float(Sin(g, double(k.c * angle)));
  return k.d * sine;
}

// --- Traction, rolling and the engine ---

// Vehicle::TractionControl: the throttle is cut by a counter's share of 30 steps.
void TractionControl(VehicleDynamics& d) {
  constexpr float kTractionSteps = 30.0f;  // Also the spin it needs (rad/s).
  constexpr float kOneThirtieth = 0.033333335f;
  const CarData& car = Numbers(d);
  const float throttle = d.throttle;
  d.traction_active = 0;
  const int first = car.front_torque_share < kHalf ? 2 : 0;  // Driven pair.
  const Wheel& a = d.wheels[first];
  const Wheel& b = d.wheels[first + 1];
  const float slip = (b.long_slip + a.long_slip) * kHalf;
  const float spin = std::fabs(b.spin + a.spin);
  if (slip > d.traction_limit && spin * kHalf > kTractionSteps) {
    const int32_t counter = d.traction_counter + 1;
    d.traction_counter = counter;
    if (float(counter) > kTractionSteps) {
      d.traction_counter = 30;
    }
  } else {
    const int32_t counter = d.traction_counter - 1;
    d.traction_counter = counter;
    if (counter < 0) {
      d.traction_counter = 0;
    }
  }
  float factor = NegMulSub(float(int32_t(d.traction_counter)), kOneThirtieth, kOne);
  if (factor < kZero) {
    factor = kZero;
  } else if (factor > kOne) {
    factor = kOne;
  }
  const float cut = throttle * factor;
  d.throttle = cut;
  if (!(throttle == cut)) {
    d.traction_active = 1;
  }
}

// Vehicle::RollingResistance (each substep)
void RollingResistance(VehicleDynamics& d) {
  constexpr float kRollingResistance = 0.015f;
  if (d.wheels_down == 0) {
    return;
  }
  for (int w = 0; w < 4; w++) {
    Wheel& wheel = d.wheels[w];
    if (wheel.on_ground == 0) {
      continue;
    }
    const float resistance = wheel.load * kRollingResistance;
    const float half_inertia = d.wheel_axles[w]->inertia * kHalf;
    const float torque = std::fabs(d.wheel_axle_data[w]->radius * resistance);
    const float slowing = d.substep_length / half_inertia * torque;
    const float spin = wheel.spin;
    if (spin < kZero) {
      const float slowed = spin + slowing;
      wheel.spin = slowed;
      if (slowed > kZero) {
        wheel.spin = kZero;
      }
    } else if (spin > kZero) {
      const float slowed = spin - slowing;
      wheel.spin = slowed;
      if (slowed < kZero) {
        wheel.spin = kZero;
      }
    }
  }
}

// Vehicle::UpdateEngineTorque: the throttle is cut by the rev limiter and while the
// clutch is out for an upshift.
void UpdateEngineTorque(VehicleDynamics& d) {
  constexpr float kRevLimiterTime = 0.05f;
  constexpr float kNitrousRpm = 1.2f;  // Of idle.
  const CarData& car = Numbers(d);
  const int32_t gear = d.gear;
  const float limit = car.rev_limit_normalized;
  float throttle = gear == -1 ? d.reverse_throttle : d.throttle;

  const float timer = d.rev_limiter;
  if (timer > kZero) {
    const float left = timer - d.step_length;
    d.rev_limiter = left;
    if (left < kZero) {
      d.rev_limited = 0;
    }
    throttle = kZero;
  } else if (!(d.rpm < limit)) {
    d.rev_limiter = kRevLimiterTime;
    d.rev_limited = 1;
  } else {
    d.rev_limiter = kZero;
    d.rev_limited = 0;
  }

  const float clutch = d.clutch;
  const int32_t previous = d.gear_previous;
  if (!(clutch == kOne) && d.handbrake == kZero && previous != 0 && gear != 0 && previous < gear) {
    throttle = kZero;
  }

  const float rpm = d.rpm;
  d.throttle_used = throttle;
  const float curve = car.torque_factor * EngineTorque(d, rpm);
  float torque = d.torque_scale * curve * throttle;
  if (d.nitrous_on != 0) {
    if (!(car.idle_rpm * kNitrousRpm < rpm)) {
      d.nitrous_on = 0;
    } else if (d.nitrous_left != kZero && throttle > kHalf) {
      const float left = d.nitrous_left - throttle;
      const float factor = d.nitrous_factor * throttle;
      d.nitrous_left = left;
      torque = factor * torque;
      if (!(left > kZero)) {
        d.nitrous_left = kZero;
        d.nitrous_on = 0;
      }
    }
  }
  const float lift = kOne - throttle;
  torque = d.oil_factor * torque;
  const float above_idle = rpm - car.idle_rpm;
  const float range = limit - car.idle_rpm;
  const float braking = above_idle * lift * car.engine_braking * curve / range;
  torque = torque - braking;
  d.engine_torque = torque;
  d.drive_torque = torque;
  if (gear == -1 && !(clutch == kZero)) {
    d.drive_torque = TimesMinusOne(torque);
  }
}

// Vehicle::UpdateTurbo
void UpdateTurbo(VehicleDynamics& d) {
  constexpr float kNoThrottleTarget = 0.6f;
  constexpr float kBoostRate = 0.1f;
  constexpr float kBoostFall = 0.4f;
  constexpr float kBlowOffShare = 0.8f;  // Of the maximum.
  constexpr float kBlowOffStep = 1.3f;
  constexpr float kWastegateShare = 0.65f;
  const CarData& car = Numbers(d);
  const float max_boost = car.turbo != 0 ? float(car.max_boost) : kOne;
  const int32_t gear = d.gear;
  const float boost = d.boost;
  float throttle;
  float cap;
  if (gear == -1) {
    throttle = d.reverse_throttle;
    cap = kOne;
  } else {
    throttle = d.throttle;
    if (gear == 0) {
      cap = kOne;
    } else {
      if (gear != 1 && !(d.shift_timer == kZero)) {
        throttle = kZero;  // While shifting.
      }
      cap = max_boost;
    }
  }

  const float rpm = d.rpm;
  float rise = boost > kOne ? car.boost_gain * rpm * rpm : rpm * car.boost_gain;
  rise = rise * throttle;
  const float target = throttle != kZero ? boost + rise : kNoThrottleTarget;
  float now = MulAdd(target - boost, kBoostRate, boost);
  d.boost = now;
  if (now > cap) {
    now = MulAdd(cap - now, kBoostFall, now);
    d.boost = now;
  }
  if (car.turbo == 0) {
    return;
  }

  d.blow_off = 0;
  if (car.blow_off != 0) {
    // On a lift, when two more steps up would pass the share of the maximum.
    now = d.boost;
    const float share = max_boost * kBlowOffShare;
    if (share > now && (max_boost - kOne) * kHalf < now && throttle == kZero && boost > now &&
        !(d.unknown_2220 < car.rev_limit * kHalf)) {
      float ahead = now;
      for (int i = 0; i < 2; i++) {
        ahead = ahead * kBlowOffStep;
        if (ahead > share) {
          d.blow_off = 1;
          break;
        }
      }
      if (d.blow_off != 0) {
        now = now * kBlowOffStep;
        d.boost = now;
        if (now > cap) {
          d.boost = MulAdd(cap - now, kBoostFall, now);
        }
      }
    }
  } else if (target < kOne && boost - kOne > (max_boost - kOne) * kWastegateShare) {
    float open = (boost - kOne) * kHalf;
    if (open < kZero) {
      open = kZero;
    } else if (open > kOne) {
      open = kOne;
    }
    d.wastegate = open;
    d.wastegate_open = 1;
  } else {
    d.wastegate = kZero;
    d.wastegate_open = 0;
  }

  const float factor =
      NegMulSub((max_boost - d.boost) / (max_boost - kNoThrottleTarget), car.boost_torque_loss, kOne);
  d.turbo_torque_factor = factor;
  if (factor > kOne) {
    d.turbo_torque_factor = kOne;
  }
}

// --- The drivetrain ---

// Vehicle::UpdateFreeAxle (each substep): an undriven axle.
void UpdateFreeAxle(VehicleDynamics& d, int first) {
  const float half_inertia = d.wheel_axles[first]->inertia * kHalf;
  const float radius = d.wheel_axle_data[first]->radius;
  const float inverse = kOne / half_inertia;
  for (int w = first; w < first + 2; w++) {
    Wheel& wheel = d.wheels[w];
    const float brake = std::fabs(wheel.brake_torque);
    const float turned = MulAdd(-(wheel.long_force * radius) * inverse, d.substep_length, wheel.spin);
    wheel.spin = turned;
    const float stop = brake * radius * d.substep_length * inverse;
    if (turned > kZero) {
      wheel.spin = turned > stop ? turned - stop : kZero;
    } else if (turned < kZero && turned < -stop) {
      wheel.spin = turned + stop;
    } else {
      wheel.spin = kZero;
    }
    const float spin = wheel.spin;
    wheel.spin_momentum = spin * half_inertia;
    if (brake > kZero) {
      const float torque = (spin - turned) / d.substep_length * half_inertia / radius;
      wheel.brake_force = std::fabs(torque * wheel.brake_share);
    }
  }
}

// Vehicle::AxleReactionTorque (each substep): returns the sum of both wheels'.
float AxleReactionTorque(VehicleDynamics& d, int first) {
  const CarAxle& data = *d.wheel_axle_data[first];
  float total = kZero;
  for (int w = first; w < first + 2; w++) {
    Wheel& wheel = d.wheels[w];
    const float spin = wheel.spin;
    const float brake = std::fabs(wheel.brake_torque);
    float against;
    if (spin == kZero) {
      against = kZero;
    } else {
      against = spin > kZero ? kMinusOne : kOne;
    }
    const float torque = MulSub(against, brake, wheel.long_force) * data.radius;
    wheel.reaction_torque = torque;
    total = torque + total;
  }
  return total;
}

}  // namespace

// --- The overrides ---

#define SBX_VEHICLE_STEP_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                \
  Guest g(ctx, base);                   \
  ScalarMode(g);

namespace {
VehicleDynamics& Vehicle(PPCContext& ctx) { return *At<VehicleDynamics>(ctx.r3.u32); }
}  // namespace

// Vehicle::BeginStep
extern "C" GUEST_FUNC(sub_820AF9D0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820AF9D0)
  BeginStep(g, Vehicle(ctx), float(ctx.f1.f64));
}

// Vehicle::WheelLoads
extern "C" GUEST_FUNC(sub_820AFC18) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820AFC18)
  WheelLoads(Vehicle(ctx));
}

// Vehicle::TurnWheels
extern "C" GUEST_FUNC(sub_820AFC90) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820AFC90)
  TurnWheels(Vehicle(ctx));
}

// Vehicle::EngineTorque
extern "C" GUEST_FUNC(sub_820AFFB0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820AFFB0)
  ctx.f1.f64 = double(EngineTorque(Vehicle(ctx), float(ctx.f1.f64)));
}

// Vehicle::SuspensionSpring
extern "C" GUEST_FUNC(sub_820B0080) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B0080)
  f32_be* speed_field = At<f32_be>(ctx.r6.u32);
  float speed = *speed_field;
  const float force = SuspensionSpring(Vehicle(ctx), int(ctx.r4.u32), float(ctx.f1.f64), speed);
  *speed_field = speed;
  ctx.f1.f64 = double(force);
}

// SteerRecord::Fill
extern "C" GUEST_FUNC(sub_820B0550) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B0550)
  SteerRecordFill(*At<SteerRecord>(ctx.r3.u32), *At<CarAxle>(ctx.r7.u32),
                  float(ctx.f1.f64), float(ctx.f2.f64), float(ctx.f3.f64));
}

// Vehicle::AntiLock
extern "C" GUEST_FUNC(sub_820B0600) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B0600)
  AntiLock(g, Vehicle(ctx));
}

// Vehicle::BrakeTorques
extern "C" GUEST_FUNC(sub_820B0720) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B0720)
  BrakeTorques(Vehicle(ctx));
}

// Vehicle::AccumulateTireForces
extern "C" GUEST_FUNC(sub_820B07F0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B07F0)
  AccumulateTireForces(g, Vehicle(ctx));
}

// Tire::MagicFormula
extern "C" GUEST_FUNC(sub_820B08B0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B08B0)
  ctx.f1.f64 = double(MagicFormula(g, *At<TireCoefficients>(ctx.r4.u32), float(ctx.f1.f64)));
}

// Vehicle::TractionControl
extern "C" GUEST_FUNC(sub_820B1678) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B1678)
  TractionControl(Vehicle(ctx));
}

// Vehicle::UpdateEngineTorque
extern "C" GUEST_FUNC(sub_820B21D0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B21D0)
  UpdateEngineTorque(Vehicle(ctx));
}

// Vehicle::UpdateTurbo
extern "C" GUEST_FUNC(sub_820B23A0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B23A0)
  UpdateTurbo(Vehicle(ctx));
}

// Vehicle::RollingResistance
extern "C" GUEST_FUNC(sub_820B25E0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B25E0)
  RollingResistance(Vehicle(ctx));
}

// Vehicle::UpdateFreeAxle
extern "C" GUEST_FUNC(sub_820B2EA8) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B2EA8)
  UpdateFreeAxle(Vehicle(ctx), int(ctx.r4.u32));
}

// Vehicle::AxleReactionTorque
extern "C" GUEST_FUNC(sub_820B2FC8) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B2FC8)
  ctx.f1.f64 = double(AxleReactionTorque(Vehicle(ctx), int(ctx.r4.u32)));
}

namespace {

// --- Heat, backfire and wear ---

// Vehicle::UpdateBrakeHeat: brake fade grows while a brake heats faster than it cools.
void UpdateBrakeHeat(VehicleDynamics& d) {
  constexpr float kAmbient = 20.0f;
  constexpr float kFadeRate = 0.2f;
  constexpr float kMaxFade = 100.0f;
  // Rates in writable data.
  const float cooling_by_speed = *At<f32_be>(0x826B2A54);
  const float cooling_at_rest = *At<f32_be>(0x825F0CB0);
  const float speed = d.speed;
  const float cooling = MulAdd(speed * speed, cooling_by_speed, cooling_at_rest) * d.step_length;
  float heating = kZero;  // Kept from the last braking wheel, as the game does.
  for (int w = 0; w < 4; w++) {
    Wheel& wheel = d.wheels[w];
    if (d.brake > kZero) {
      const CarData& car = Numbers(d);
      const float brakes = IsFront(w) ? car.front_brake_strength : car.rear_brake_strength;
      if (brakes > kZero) {
        heating = wheel.spin * car.axles[0].radius * wheel.brake_force * d.step_length *
                  *At<f32_be>(0x825F0CAC);  // Heating rate.
      }
    }
    float heat = heating + wheel.brake_heat;
    wheel.brake_heat = heat;
    const float range = Numbers(d).brake_heat_limit - kAmbient;
    heat = heat - (heat - kAmbient) * cooling / range;
    wheel.brake_heat = heat;
    const float limit = Numbers(d).brake_heat_limit;
    if (heat < kAmbient) {
      heat = kAmbient;
    } else if (limit < heat) {
      heat = limit;
    }
    wheel.brake_heat = heat;
    if (d.brake > kZero && heating > cooling) {
      const CarData& car = Numbers(d);
      if (heat > car.brake_heat_start) {
        float fade = MulAdd((heat - car.brake_heat_start) / car.brake_heat_limit, kFadeRate, d.brake_fade);
        d.brake_fade = fade;
        if (fade < kZero) {
          fade = kZero;
        } else if (fade > kMaxFade) {
          fade = kMaxFade;
        }
        d.brake_fade = fade;
      }
    }
  }
  float fade = NegMulSub(d.step_length, kHalf, d.brake_fade);
  d.brake_fade = fade;
  if (fade < kZero) {
    fade = kZero;
  } else if (fade > kMaxFade) {
    fade = kMaxFade;
  }
  d.brake_fade = fade;
  d.brake_fade_copy = fade;
}

// Vehicle::UpdateBackfire: once charged, a throttle lift or a shift at high rpm backfires.
void UpdateBackfire(VehicleDynamics& d) {
  constexpr float kBackfireRpm = 0.7f;  // Of the limit.
  constexpr float kChargeRate = 0.33333334f;
  constexpr float kChargeThrottle = 0.8f;
  constexpr float kMaxChargePerStep = 4.0f;
  constexpr float kCharged = 5.0f;
  constexpr float kLift = 0.2f;
  const CarData& car = Numbers(d);
  const float fire_rpm = car.rev_limit_normalized * kBackfireRpm;
  const float build_rpm = car.rev_limit_normalized * kHalf;
  if (d.backfire_on == 0) {
    d.backfire_strength = kZero;
    d.backfire = 0;
    d.backfire_charge = kZero;
    return;
  }
  const float throttle = d.throttle_used;
  float charge;
  if (throttle > kChargeThrottle && d.rpm > build_rpm && d.gear > 0 && d.backfire_latch == 0) {
    const float rate = car.turbo != 0 ? car.max_boost * kChargeRate : kChargeRate;
    const float per_gear = float(int32_t(d.unknown_2524)) * d.step_length / float(int32_t(d.gear));
    charge = MulAdd(per_gear, rate, d.backfire_charge);
  } else {
    charge = d.backfire_charge - d.step_length;
  }
  d.backfire_charge = charge;
  const float count = float(int32_t(d.unknown_2524));
  const float most = MulAdd(d.step_length * count, kMaxChargePerStep, kCharged);
  if (charge < kZero) {
    charge = kZero;
  } else if (most < charge) {
    charge = most;
  }
  d.backfire_charge = charge;
  if (charge < kCharged) {
    d.backfire_strength = kZero;
    d.backfire = 0;
    if (d.backfire_latch != 0) {
      d.backfire_charge = kZero;
    }
    d.backfire_latch = 0;
    return;
  }
  const bool lifted = d.throttle_used_previous - throttle > kLift;
  const bool shifted = d.shifted != 0 && d.gear_previous != 0;
  if (!lifted && !shifted && d.backfire_latch == 0) {
    d.backfire_latch = 0;
    d.backfire_strength = kZero;
    d.backfire = 0;
    return;
  }
  const float rpm = d.rpm;
  if (rpm > fire_rpm && d.gear > 0) {
    const float strength = (rpm - fire_rpm) / car.rev_limit_normalized * count / float(int32_t(d.gear));
    d.backfire = 1;
    d.backfire_charge = kZero;
    d.backfire_latch = 0;
    d.backfire_strength = strength;
    return;
  }
  d.backfire_charge = kZero;
  d.backfire_strength = kZero;
  d.backfire = 0;
}

// Vehicle::UpdateTireWear: every wheel wears by the four wheels' mean.
void UpdateTireWear(Guest& g, VehicleDynamics& d) {
  constexpr float kWearScale = 1e-05f;
  constexpr float kWearFactor = 0.1f;
  constexpr float kMaxWear = 0.05f;
  constexpr float kWearMode2 = 0.3125f;
  constexpr float kWearMode1 = 0.15625f;
  constexpr float kQuarter = 0.25f;
  constexpr float kBrakeGrip = 1.25f;
  if (d.tire_wear_mode == 0) {
    for (Wheel& wheel : d.wheels) {
      wheel.wear = kZero;
    }
  } else {
    float shares[4] = {kZero, kZero, kZero, kZero};
    for (int w = 0; w < 4; w++) {
      if (!(d.wheels[w].wear < kOne)) {
        continue;
      }
      const CarAxle& axle = *d.wheel_axle_data[w];
      const float surface = SurfaceValue(g, sub_820B04F8, d, w);  // Vehicle::SurfaceValue16
      const Wheel& wheel = d.wheels[w];
      float share = wheel.load * wheel.slip_speed * kWearScale * d.wear_scale * d.step_length *
                    axle.wear_rate * surface * kWearFactor;
      if (share < kZero) {
        share = kZero;
      } else if (share > kMaxWear) {
        share = kMaxWear;
      }
      if (d.tire_wear_mode == 2) {
        share = share * kWearMode2;
      } else if (d.tire_wear_mode == 1) {
        share = share * kWearMode1;
      }
      shares[w] = share;
    }
    float sum = kZero;
    for (float share : shares) {
      sum = share + sum;
    }
    const float mean = sum * kQuarter;
    for (Wheel& wheel : d.wheels) {
      const float wear = wheel.wear + mean;
      wheel.wear = wear;
      if (wear > kOne) {
        wheel.wear = kOne;
      }
    }
  }

  for (int a = 0; a < 2; a++) {
    const int first = 2 * a;
    const CarAxle& data = *d.wheel_axle_data[first];
    VehicleAxle& axle = *d.wheel_axles[first];
    const float blend = d.grip_blend;
    const float mean_wear = (d.wheels[first + 1].wear + d.wheels[first].wear) * kHalf;
    const float squared = mean_wear * mean_wear;
    float grip = MulAdd(kOne - blend, data.grip_forward, data.grip_lateral * blend);
    const float fourth = d.no_wear_grip != 0 ? kZero : squared * squared;
    axle.grip = grip;
    if (d.unknown_2383 != 0 && d.brake > kOne) {
      axle.grip = grip * kBrakeGrip;
    }
    axle.grip = NegMulSub(data.wear_grip_loss, fourth, kOne) * axle.grip;
  }
}

// --- The steering ---

// Vehicle::SetSteering
void SetSteering(Guest& g, VehicleDynamics& d, float input) {
  constexpr float kOtherSpin = 0.1f;
  float steer;
  if (input < kMinusOne) {
    steer = kMinusOne;
  } else {
    steer = input > kOne ? kOne : input;
  }
  d.steering_by_speed = 1;
  float spin = MulAdd(std::fabs(d.wheels[1].spin), kOtherSpin, std::fabs(d.wheels[0].spin));
  const float inverse = kOne / Numbers(d).axles[0].tire_76;
  if (spin > kOne) {
    spin = kOne;
  }
  const float left = d.wheels[0].side_force * inverse;
  const float right = d.wheels[1].side_force * inverse;
  const double turned = Sin(g, double(Numbers(d).max_steering_angle * steer));
  const double full = Sin(g, double(float(Numbers(d).max_steering_angle)));
  const float forces = right + left;
  d.steering_input = steer;
  d.steering_feedback = MulAdd(float(turned) / float(full), spin, forces * kHalf);
}

double Tan(Guest& g, double x) {
  g.ctx.f1.f64 = x;
  g.ctx.f1.f64 = game::crt::Tan(g, g.ctx.f1.f64);  // tan
  ScalarMode(g);
  return g.ctx.f1.f64;
}

}  // namespace

namespace game {

// SteerRecord::Curve: self-aligning torque at a slip angle, a cubic up to the peak.
float SteerRecordCurve(Guest& g, const SteerRecord& record, float angle) {
  constexpr float kHalfPi = 1.5707964f;
  constexpr float kMinusHalfPi = -1.5707964f;
  constexpr float kPastPeak = 3.0f;
  constexpr float kCubic1 = 0.16666667f;
  constexpr float kCubic2 = 0.055555556f;
  constexpr float kCubic3 = 0.0061728396f;
  if (angle > kHalfPi || angle < kMinusHalfPi) {
    angle = TimesMinusOne(angle);
  }
  const float t = float(Tan(g, double(angle)));
  const float half_peak = record.peak_force * kHalf;
  const float load = record.load;
  float x = kPastPeak;
  const float magnitude = std::fabs(t);
  if (magnitude < load / half_peak * kPastPeak) {
    x = magnitude / load * half_peak;
  }
  const float x2 = x * x;
  const float x3 = x2 * x;
  const float x4 = x3 * x;
  const float linear = NegMulSub(x2, kCubic1, x * kCubic1);
  const float cubic = MulAdd(x3, kCubic2, linear);
  float curve = NegMulSub(x4, kCubic3, cubic);
  if (t < kZero) {
    curve = TimesMinusOne(curve);
  }
  return curve;
}

}  // namespace game

namespace {

}  // namespace

// Vehicle::UpdateBrakeHeat
extern "C" GUEST_FUNC(sub_820B3460) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B3460)
  UpdateBrakeHeat(Vehicle(ctx));
}

// Vehicle::UpdateBackfire
extern "C" GUEST_FUNC(sub_820B3620) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B3620)
  UpdateBackfire(Vehicle(ctx));
}

// Vehicle::UpdateTireWear: r3 kept, since the recompiled Vehicle::PhysicsStep reuses it.
extern "C" GUEST_FUNC(sub_820B3860) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B3860)
  VehicleDynamics& d = Vehicle(ctx);
  UpdateTireWear(g, d);
  ctx.r3.u64 = AddressOf(&d);
}

// Vehicle::SetSteering
extern "C" GUEST_FUNC(sub_820B3BA8) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B3BA8)
  SetSteering(g, Vehicle(ctx), float(ctx.f1.f64));
}

// SteerRecord::Curve
extern "C" GUEST_FUNC(sub_820B3D30) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B3D30)
  ctx.f1.f64 = double(SteerRecordCurve(g, *At<SteerRecord>(ctx.r3.u32), float(ctx.f1.f64)));
}

namespace {

// --- The torque split and the tires' grip ---

// Vehicle::AxleTableShare: the car's axle table (CarData +184, from kAxleTables) as a
// curve of 16 points over 0 to 1. The input is scaled by the table's first number over
// the car's mass and capped at 1; the point below it is interpolated toward the next,
// the last taken as it is, and the result scaled by the table's second number. A
// negative or NaN input gives a point number past the table, read as the original does.
float AxleTableShare(const VehicleDynamics& d, float input) {
  constexpr float kLastPoint = 15.0f;
  const CarData& car = Numbers(d);
  float x = car.axle_table_184 / d.total_mass * input;
  if (x > kOne) {
    x = kOne;
  }
  x = x * kLastPoint;
  const uint32_t point = uint32_t(base::TruncateToInt64(double(x)));
  float value;
  if (point == 15) {
    value = car.axle_table_192[15];
  } else {
    // By guest address, unchecked (address 0 included, as the game reads it).
    const uint32_t points = AddressOf(car.axle_table_192);
    const uint32_t next = point + 1;
    const float upper = *reinterpret_cast<const f32_be*>(guest::Host(points + next * 4u));
    const float lower = *reinterpret_cast<const f32_be*>(guest::Host(points + point * 4u));
    const float fraction = x - float(double(point));
    value = MulAdd(lower, kOne - fraction, upper * fraction);
  }
  return car.axle_table_188 * value;
}

// Vehicle::UpdateTorqueSplit: four-wheel drive mode 2 (the Skyline GT-Rs and the
// Imprezas) moves torque to the front by the axles' spin difference through the axle
// table, at most half; mode 3 splits by axle load, 4 and 5 by the rear's share.
void UpdateTorqueSplit(VehicleDynamics& d) {
  const CarData& car = Numbers(d);
  const float share = car.front_torque_share;
  const float rest = kOne - share;
  d.axles[0].torque_share = share;
  d.axles[1].torque_share = rest;
  if (share == kZero || rest == kZero) {
    return;
  }
  const uint32_t mode = d.drive_type;
  if (mode == 2) {
    float front = share;
    float rear = rest;
    if (d.gear > 0) {
      const float rear_spin = d.wheels[3].spin + d.wheels[2].spin;
      const float front_spin = d.wheels[1].spin + d.wheels[0].spin;
      const float spin_difference = std::fabs(rear_spin - front_spin);
      const float moved =
          AxleTableShare(d, std::fabs(float(d.unknown_80))) * (spin_difference * kHalf);
      front = moved + front;
      rear = rear - moved;
      if (front > kHalf) {
        front = kHalf;
      }
      if (rear < kHalf) {
        rear = kHalf;
      }
    }
    d.axles[0].torque_share = front;
    d.axles[1].torque_share = rear;
  } else if (mode == 3) {
    float front = d.wheels[1].load + d.wheels[0].load;
    float rear = d.wheels[3].load + d.wheels[2].load;
    if (rear + front == kZero) {
      front = kOne;
      rear = kOne;
    }
    const float least = car.front_torque_share;
    float split = kOne - front / (rear + front);
    if (split < least) {
      split = least;
    } else if (split > kHalf) {
      split = kHalf;
    }
    d.axles[0].torque_share = split;
    d.axles[1].torque_share = kOne - split;
  } else if (mode == 4 || mode == 5) {
    float split = car.front_torque_share;
    if (d.gear > 0) {
      const float rear = std::fabs(d.wheels[3].load + d.wheels[2].load) * kHalf;
      const float front = std::fabs(d.wheels[1].load + d.wheels[0].load) * kHalf;
      const float total = std::fabs(rear) + std::fabs(front);
      if (!(total > kZero)) {
        split = kHalf;
      } else {
        split = std::fabs(rear) / total;
        if (split > kHalf) {
          split = kHalf;
        }
      }
    }
    d.axles[0].torque_share = split;
    d.axles[1].torque_share = kOne - split;
  }
}

// Magic formula coefficients for grip by load, in writable data.
constexpr uint32_t kGripByLoad = 0x825F0CD4;

// Vehicle::UpdateTireGrip
void UpdateTireGrip(Guest& g, VehicleDynamics& d) {
  constexpr float kCamberScale = 0.63661975f;  // 2 / pi.
  constexpr float kMaxLoadShare = 0.2f;
  constexpr float kMinLoadShare = -0.2f;
  for (int w = 0; w < 4; w++) {
    Wheel& wheel = d.wheels[w];
    if (wheel.on_ground == 0) {
      wheel.grip = kZero;
      wheel.force_limit = kZero;
      continue;
    }
    const VehicleAxle& axle = *d.wheel_axles[w];
    const CarAxle& data = *d.wheel_axle_data[w];
    const float surface = SurfaceValue(g, sub_820B04A0, d, w);  // Vehicle::SurfaceValue12
    const float camber = std::fabs((d.roll + wheel.camber) * kCamberScale);
    float load = wheel.load / (data.tire_72 * data.tire_76) * kMaxLoadShare;
    const float upright = kOne - camber;
    if (load > kMaxLoadShare) {
      load = kMaxLoadShare;
    } else if (load < kMinLoadShare) {
      load = kMinLoadShare;
    }
    const float formula = MagicFormula(g, *At<TireCoefficients>(kGripByLoad), load);
    float grip = data.grip_factor * formula * upright * surface;
    if (grip < kZero) {
      grip = kZero;
    }
    grip = axle.grip * grip;
    wheel.grip = grip;
    wheel.force_limit = data.tire_72 * data.tire_76 * d.grip_scale * grip;
  }
}

// --- The suspension ---

double Dot(Guest& g, const Vector* a, const Vector* b) {
  ScalarMode(g);
  return double(game::vec::Dot(*a, *b));  // Vec3::Dot
}
void Difference(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  ScalarMode(g);
  game::vec::Difference(*out, *a, *b);  // Vec3::Difference
}
void PointVelocity(Guest& g, Vector* out, game::RigidBody* body, const Vector* point) {
  game::RigidBodyPointVelocity(g, out, body, point);
  ScalarMode(g);
}
void AddTorqueAt(Guest& g, game::RigidBody* body, const Vector* force, const Vector* point) {
  game::RigidBodyAddTorqueAt(g, body, force, point);
  ScalarMode(g);
}

// Vehicle::SuspensionTorques: load transfer from each grounded wheel's tire force.
void SuspensionTorques(Guest& g, VehicleDynamics& d) {
  struct Temporaries {
    Vector unit_y;
    Vector lift;
    Vector torque;
    Vector up;
    Vector along_normal;
    Vector force_up;
  };
  GuestFrame<Temporaries> t(g);
  for (int w = 0; w < 4; w++) {
    Wheel& wheel = d.wheels[w];
    if (wheel.on_ground == 0) {
      continue;
    }
    const float impulse = wheel.long_impulse;
    float lift;
    if (!IsFront(w)) {
      const CarData& car = Numbers(d);
      lift = (impulse < kZero ? car.load_transfer_rear_braking : car.load_transfer_rear) * impulse;
    } else {
      const float along = float(Dot(g, &d.ground_forward, &wheel.forward_axis));
      lift = -(along * impulse * Numbers(d).load_transfer_front);
    }
    Scaled(g, &t->lift, &d.ground_up, lift);
    AddTo(g, &d.wheel_forces[w], &t->lift);
    const float force = wheel.suspension_force + lift;
    t->unit_y.x = kZero;
    t->unit_y.y = kOne;
    t->unit_y.z = kZero;
    t->unit_y.w = kZero;
    wheel.suspension_force = force;
    Scaled(g, &t->up, &t->unit_y, force);
    const float normal_part = float(Dot(g, &wheel.ground_normal, &t->up));
    Scaled(g, &t->along_normal, &wheel.ground_normal, normal_part);
    Scaled(g, &t->force_up, &t->unit_y, wheel.suspension_force);
    Difference(g, &t->torque, &t->force_up, &t->along_normal);
    AddTorqueAt(g, d.body, &t->torque, &wheel.contact_point);
  }
}

// Vehicle::UpdateWheelSuspension: a wheel at full droop or pulling is off the ground.
void UpdateWheelSuspension(Guest& g, VehicleDynamics& d, int w) {
  struct Temporaries {
    Vector velocity;
  };
  GuestFrame<Temporaries> t(g);
  Wheel& wheel = d.wheels[w];
  const CarAxle& data = *d.wheel_axle_data[w];
  const float compression = -wheel.ground_distance;
  wheel.unknown_16 = 0;
  PointVelocity(g, &t->velocity, d.body, &wheel.mount_point);
  float speed = -float(Dot(g, &t->velocity, &d.ground_matrix.up));
  const float spring = SuspensionSpring(d, w, compression, speed);
  wheel.travel_speed = -speed;
  float force = data.suspension.load + spring;
  const float droop = data.suspension.preload;
  if (!(wheel.travel > droop)) {
    wheel.travel = droop;
    force = kZero;
    wheel.on_ground = 0;
  }
  if (!(force > kZero)) {
    force = kZero;
    wheel.on_ground = 0;
  } else {
    wheel.on_ground = 1;
    d.wheels_down = d.wheels_down + 1;
  }
  wheel.suspension_force = force;
}

// Vehicle::UpdateSuspension: the most loaded wheel last.
void UpdateSuspension(Guest& g, VehicleDynamics& d) {
  d.wheels_down = 0;
  for (int w = 0; w < 4; w++) {
    d.wheels_by_load[w] = w;
    d.wheels[w].travel_previous = d.wheels[w].travel;
  }
  // A NaN load doesn't move.
  for (int i = 0; i < 3; i++) {
    for (int k = 2; k >= i; k--) {
      const uint32_t a = d.wheels_by_load[k];
      const uint32_t b = d.wheels_by_load[k + 1];
      if (Element<Wheel>(AddressOf(d.wheels), a)->load > Element<Wheel>(AddressOf(d.wheels), b)->load) {
        d.wheels_by_load[k + 1] = a;
        d.wheels_by_load[k] = b;
      }
    }
  }
  for (int k = 0; k < 4; k++) {
    UpdateWheelSuspension(g, d, int(d.wheels_by_load[k]));
  }
  struct Temporaries {
    Vector force;
  };
  GuestFrame<Temporaries> t(g);
  for (int w = 0; w < 4; w++) {
    Scaled(g, &t->force, &d.ground_up, d.wheels[w].suspension_force);
    AddTo(g, &d.wheel_forces[w], &t->force);
  }
}

// --- The steering ---

// Vehicle::SteerTowards: the return rate applies when steering back toward the body's slip.
float SteerTowards(Guest& g, VehicleDynamics& d, float target, float step, float sensitivity,
                   bool full_left, bool full_right) {
  constexpr float kSpeedOffset = 1.3f;
  const CarData& car = Numbers(d);
  d.steering_by_speed = 1;
  const float rate = car.steering_rate * step;
  const float return_rate = car.steering_return_rate * step;
  if (full_left) {
    target = kMinusOne;
  }
  if (full_right) {
    target = kOne;
  }
  float speed = std::fabs(d.speed) - kSpeedOffset;
  if (speed < kZero) {
    speed = kZero;
  }
  const float slip = (d.wheels[1].side_slip + d.wheels[0].side_slip) * kHalf;
  const float load = (d.wheels[1].load + d.wheels[0].load) * kHalf;
  const float by_speed = kOne / (car.steering_speed * sensitivity / (car.steering_speed + speed));
  float max_move = by_speed * rate;
  const float max_return = by_speed * return_rate;
  SteerRecordFill(d.steer_record, car.axles[0], load, kOne, car.axles[0].grip_factor);
  const float curve = SteerRecordCurve(g, d.steer_record, slip);
  const float toward_slip = d.steering - d.slip_term;
  const float current = d.steering_input;
  float move = target - current;
  d.steering_feedback = curve;
  if (move > kZero) {
    if (toward_slip > kZero) {
      max_move = max_return;
    }
    if (move > max_move) {
      move = max_move;
    }
  } else {
    if (toward_slip < kZero) {
      max_move = max_return;
    }
    if (move < -max_move) {
      move = -max_move;
    }
  }
  float steering = current + move;
  d.steering_input = steering;
  if (steering < kMinusOne) {
    steering = kMinusOne;
  } else if (steering > kOne) {
    steering = kOne;
  }
  d.steering_input = steering;
  return curve;
}

// --- The gearbox ---

// Vehicle::UpdateGearbox's one-gear case, probably a CVT.
void UpdateContinuousRatio(VehicleDynamics& d, const CarData& car) {
  constexpr float kIdleRevs = 2500.0f;            // 0x82002A64
  constexpr float kRevLimitScale = 0.09005899f;   // 0x82002A60
  constexpr float kIdleScale = 0.20943952f;       // 0x82002A5C: 2 pi / 30.
  constexpr float kStepDown = 0.9965403f;         // 0x82002A58
  constexpr float kStepUp = 1.0034717f;           // 0x82002A54
  const float highest = car.gear_ratios_copy[1];
  float ratio = highest;
  if (d.gear > 0) {
    const float lowest = car.gear_ratios_copy[8];
    const float throttle = d.throttle;
    float wanted = highest;
    if (!(throttle == kZero && d.unknown_2220 < kIdleRevs)) {
      wanted = MulAdd(lowest - highest, kOne - throttle, highest);
    }
    float target = highest;
    if (wanted < lowest) {
      target = lowest;
    } else if (!(highest < wanted)) {
      target = wanted;
    }
    const float spin = d.driven_axle_spin;
    if (spin > kOne) {
      const float at_limit = car.rev_limit * kRevLimitScale / (car.final_drive_copy * spin);
      if (!(at_limit > wanted) && !(at_limit < lowest)) {
        target = wanted < at_limit ? wanted : at_limit;
      }
    }
    // Game quirk kept: the target becomes 1.0, where the idle ratio was probably meant.
    const float at_idle =
        car.idle_rpm / std::fabs(car.final_drive_copy * spin) * car.max_rpm * kIdleScale;
    if (at_idle > target) {
      target = kOne;
    }
    const float current = d.cvt_ratio;
    const bool positive = current > kZero;
    const float least = current * (positive ? kStepDown : kStepUp);
    const float most = current * (positive ? kStepUp : kStepDown);
    if (target < least) {
      ratio = least;
    } else if (!(most < target)) {
      ratio = target;
    } else {
      ratio = most;
    }
  }
  d.cvt_ratio = ratio;
  const float final_drive = car.final_drive_copy;
  const float engine_inertia = d.engine_inertia;
  d.unknown_2324 = engine_inertia;
  d.unknown_2312 = d.driven_wheel_inertia + engine_inertia;
  d.unknown_2320 = kZero;
  d.gear_value_2304 = std::fabs(final_drive * ratio);
  d.gear_value_2308 = car.unknown_1544 * car.gear_table_1500[1];
}

// -1.0 marks no slip; 1.0 when no wheel has one.
float DrivenSlip(const VehicleDynamics& d, int first, int count) {
  constexpr float kNoSlip = -1.0f;
  float sum = kZero;
  int counted = 0;
  for (int w = first; w < first + count; w++) {
    const float slip = d.wheels[w].long_slip;
    if (slip != kNoSlip) {
      sum = slip + sum;
      counted++;
    }
  }
  return counted == 0 ? kOne : sum / float(double(counted));
}

void ClutchIn(VehicleDynamics& d) {
  constexpr float kClutchRate = 0.05f;  // 0x820021C4
  const float clutch = d.clutch + kClutchRate;
  d.clutch = clutch;
  if (!(clutch < kOne)) {
    d.clutch = kOne;
  }
}

// Vehicle::UpdateGearbox's shifting, without clearing the requests.
void Shift(Guest& g, VehicleDynamics& d, bool manual) {
  constexpr float kStallRevs = 2000.0f;          // 0x82001FAC
  constexpr float kDownshiftRevs = 0.08377581f;  // 0x82002A4C
  constexpr float kLowestDownshift = 40.3f;      // 0x82002A50
  constexpr float kDownshiftShare = 0.8f;        // 0x82001068
  constexpr float kFourWheelShare = 0.25f;       // 0x82002940
  constexpr float kGripping = 0.1f;              // 0x82001F94
  constexpr float kTwo = 2.0f;                   // 0x820021A8
  constexpr float kStall = 1.5f;                 // 0x82002760
  constexpr float kShiftValue = 0.2f;            // 0x820021C8
  constexpr float kPullAwayTime = 0.3f;          // 0x82002944
  constexpr float kRolledBack = -1.0f;           // 0x82001BD8
  CarData& car = *d.car_data;
  if (d.unknown_2384 != 0) {
    d.clutch = kZero;
    d.gear = 0;
    return;
  }
  const float reverse = d.reverse_throttle;
  if (reverse != kZero && d.gear == -1 && d.clutch == kOne) {
    return;
  }
  const float brake = d.brake;
  if (brake != kZero && d.throttle != kZero && d.gear == 0) {
    d.clutch = kZero;
    return;
  }

  // A shift under way.
  const float timer_before = d.shift_timer;
  if (timer_before > kZero) {
    const float timer = timer_before - d.step_length;
    d.shift_timer = timer;
    if (d.unknown_2220 < kStallRevs && d.throttle == kZero && reverse == kZero &&
        d.gear_previous == 0) {
      // Pulling away given up.
      d.shift_timer = kZero;
      d.pulling_away = 0;
      d.launching = 0;
      d.gear = 0;
      d.clutch = kOne;
      return;
    }
    if (!(timer > kZero)) {
      d.shift_timer = kZero;
      d.pulling_away = 0;
      d.clutch = kOne;
      d.launching = 0;
    } else {
      const int32_t from = d.gear_previous;
      const int32_t to = d.gear;
      if (from == 0) {
        d.clutch = NegMulSub(car.shift_rates[0], timer, kOne);
        return;
      }
      if (from > to) {
        // A downshift ends once the engine's spun up.
        if (d.unknown_2212 > car.rev_limit * kDownshiftRevs) {
          d.shift_timer = kZero;
          d.clutch = kOne;
        }
        return;
      }
      if (from < to) {
        // An upshift ends once the engine's down to the new gear's speed.
        const float ratio = *Element<f32_be>(AddressOf(car.gear_ratios_copy), uint32_t(to));
        if (d.unknown_2212 < d.driven_axle_spin * std::fabs(ratio * car.final_drive_copy)) {
          d.shift_timer = kZero;
          d.clutch = kOne;
        }
        return;
      }
    }
  }

  // Automatic shift points, by the driven wheels' mean spin.
  const int32_t gear = d.gear;
  float up_at = kZero;
  float down_at = kLowestDownshift;
  if (gear > 0) {
    const uint32_t speeds = AddressOf(d.shift_up_speeds);
    up_at = *Element<f32_be>(speeds, uint32_t(gear));
    down_at = *Element<f32_be>(speeds, uint32_t(gear - 1)) * kDownshiftShare;
  }
  const uint32_t drive = d.drive_type;
  float spin;
  float slip;
  if (drive == 0) {
    spin = (d.wheels[1].spin + d.wheels[0].spin) * kHalf;
    slip = DrivenSlip(d, 0, 2);
  } else if (drive == 1) {
    spin = (d.wheels[3].spin + d.wheels[2].spin) * kHalf;
    slip = DrivenSlip(d, 2, 2);
  } else {
    spin = (d.wheels[3].spin + d.wheels[2].spin + d.wheels[1].spin + d.wheels[0].spin) * kFourWheelShare;
    slip = DrivenSlip(d, 0, 4);
  }
  bool shift_up = false;
  bool shift_down = false;
  if (gear > 0 && d.unknown_2286 == 0 && !manual) {
    shift_up = spin > up_at && d.clutch == kOne && slip < kGripping;
    shift_down = spin < down_at && d.clutch == kOne;
  }

  // Clutch out when braking near idle with a manual gearbox or held.
  if (brake != kZero && gear > 1 && !(d.rpm > car.idle_rpm * kTwo) &&
      (manual || d.unknown_2286 != 0)) {
    d.clutch = kZero;
  } else {
    ClutchIn(d);
  }

  bool shifted = false;
  auto change_to = [&](int32_t next) {
    d.gear = next;
    d.shift_2272 = kShiftValue;
    d.gear_previous = gear;
    shifted = true;
    d.shift_2260 = kZero;
  };
  if (shift_up || (d.shift_up_request != 0 && gear > 0)) {
    if (gear < int32_t(uint32_t(car.gear_count))) {
      change_to(gear + 1);
    }
  } else if (shift_down || (d.shift_down_request != 0 && gear > 1)) {
    change_to(gear - 1);
  } else if (gear == 0 && d.throttle != kZero) {
    // Pulling away; a launch past half the rev limit.
    d.shift_2260 = kZero;
    d.gear_previous = 0;
    d.gear = 1;
    shifted = true;
    const bool launch = d.rpm > car.rev_limit_normalized * kHalf;
    d.launching = launch ? 1 : 0;
    d.pulling_away = launch ? 0 : 1;
  } else {
    const float forward = d.ground_velocity.x;
    if ((forward < kOne || gear == 0) && reverse != kZero) {
      if (gear != -1) {
        d.gear = -1;
        d.gear_previous = gear;
        shifted = true;
        d.shift_2260 = kZero;
      }
    } else if (d.clutch == kOne && gear != 0 && d.rpm < car.idle_rpm * kStall &&
               (d.throttle == kZero || (gear == -1 && reverse == kZero))) {
      // Neutral near a stall.
      d.gear = 0;
      d.gear_previous = gear;
      shifted = true;
      d.shift_2260 = kZero;
    } else if (forward < kRolledBack && gear == 1) {
      d.gear_previous = 1;
      d.gear = 0;
      shifted = true;
      d.shift_2260 = kZero;
    }
  }

  if (shifted) {
    // The rate is written back into the car data too.
    if (d.pulling_away != 0 || d.launching != 0) {
      const float time = d.pulling_away != 0 && d.gear_previous == 0 ? kPullAwayTime : float(car.shift_times[0]);
      d.shift_timer = time;
      car.shift_rates[0] = kOne / time;
    } else {
      d.clutch = kZero;
      if (d.gear == 0) {
        d.shift_timer = kZero;
      } else {
        const uint32_t from = uint32_t(int32_t(d.gear_previous));
        const float time = *Element<f32_be>(AddressOf(car.shift_times), from);
        d.shift_timer = time;
        *Element<f32_be>(AddressOf(car.shift_rates), from) = kOne / time;
      }
    }
    game::VehicleSetGearValues(&d);
    ScalarMode(g);
    d.shifted = 1;
    d.shifted_copy = 1;
    return;
  }
  if (drive == 0 || d.gear <= 0) {
    return;
  }
  if (d.handbrake > kZero && d.throttle == kZero) {
    d.clutch = kZero;
  } else {
    ClutchIn(d);
  }
}

// Vehicle::UpdateGearbox
void UpdateGearbox(Guest& g, VehicleDynamics& d, bool manual) {
  const CarData& car = Numbers(d);
  d.shifted = 0;
  d.shifted_copy = 0;
  if (car.gear_count == 1) {
    UpdateContinuousRatio(d, car);
  }
  Shift(g, d, manual);
  d.shift_down_request = 0;
  d.shift_up_request = 0;
  d.unknown_2286 = 0;
}

// Vehicle::ShiftGears
void ShiftGears(Guest& g, VehicleDynamics& d) {
  const bool manual = !(Numbers(d).gear_count == 1 || d.automatic != 0);
  UpdateGearbox(g, d, manual);
  d.direction = d.gear == -1 ? kMinusOne : kOne;
}

}  // namespace

// Vehicle::AxleTableShare: f1 the input (a float).
extern "C" GUEST_FUNC(sub_820B0228) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B0228)
  ctx.f1.f64 = double(AxleTableShare(Vehicle(ctx), float(ctx.f1.f64)));
}

// Vehicle::UpdateTorqueSplit
extern "C" GUEST_FUNC(sub_820B1FF8) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B1FF8)
  UpdateTorqueSplit(Vehicle(ctx));
}

// Vehicle::UpdateTireGrip
extern "C" GUEST_FUNC(sub_820B1EB0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B1EB0)
  UpdateTireGrip(g, Vehicle(ctx));
}

// Vehicle::SuspensionTorques
extern "C" GUEST_FUNC(sub_820AFAC0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820AFAC0)
  SuspensionTorques(g, Vehicle(ctx));
}

// Vehicle::UpdateWheelSuspension: r3 kept, as the original does.
extern "C" GUEST_FUNC(sub_820B5420) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B5420)
  VehicleDynamics& d = Vehicle(ctx);
  UpdateWheelSuspension(g, d, int(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(&d);
}

// Vehicle::UpdateSuspension
extern "C" GUEST_FUNC(sub_820B61C0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B61C0)
  UpdateSuspension(g, Vehicle(ctx));
}

// Vehicle::SteerTowards
extern "C" GUEST_FUNC(sub_820B5E70) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B5E70)
  ctx.f1.f64 = double(SteerTowards(g, Vehicle(ctx), float(ctx.f1.f64), float(ctx.f2.f64),
                                   float(ctx.f3.f64), (ctx.r4.u32 & 0xFF) != 0,
                                   (ctx.r5.u32 & 0xFF) != 0));
}

// Vehicle::ShiftGears: r3 kept, since the recompiled Vehicle::PhysicsStep reuses it.
extern "C" GUEST_FUNC(sub_820B62C8) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B62C8)
  VehicleDynamics& d = Vehicle(ctx);
  ShiftGears(g, d);
  ctx.r3.u64 = AddressOf(&d);
}

namespace {

// --- The ground, the wheels' axes, the steering, the rest and the forces ---

void Copy(Guest& g, Vector* to, const Vector* from) {
  *to = *from;  // Vec4::Copy
  ScalarMode(g);
}
double Length(Guest& g, const Vector* v) {
  ScalarMode(g);
  return double(game::vec::Length(*v));  // Vec3::Length
}
// Vec3::Dot itself; Dot above is Vec3::DotOf, which tail-calls it.
double DotProduct(Guest& g, const Vector* a, const Vector* b) {
  ScalarMode(g);
  return double(game::vec::Dot(*a, *b));  // Vec3::Dot
}
Vector* Cross(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  ScalarMode(g);
  game::vec::Cross(*out, *a, *b);  // Vec3::Cross
  return out;
}
void NormalizeSelf(Guest& g, Vector* v) {
  ScalarMode(g);
  game::vec::NormalizeSelf(*v);  // Vec3::NormalizeSelf
}
// By the rotation's transpose.
Vector* InverseRotate(Guest& g, Vector* out, const Matrix* matrix, const Vector* v) {
  Vector* result = game::MatrixInverseRotate(g, out, matrix, v);  // Matrix::InverseRotate
  ScalarMode(g);
  return result;
}
void SetIdentity(Guest& g, Matrix* matrix) {
  game::MatrixSetIdentity(matrix);
  ScalarMode(g);
}
void QuaternionFromAxisAngle(Guest& g, Vector* out, const Vector* axis, float angle) {
  game::QuaternionFromAxisAngle(g, out, axis, double(angle));  // Quaternion::FromAxisAngle
  ScalarMode(g);
}
double Atan2(Guest& g, double y, double x) {
  g.ctx.f1.f64 = y;
  g.ctx.f2.f64 = x;
  g.ctx.f1.f64 = game::crt::ArcTan2(g, g.ctx.f1.f64, g.ctx.f2.f64);  // atan2
  ScalarMode(g);
  return g.ctx.f1.f64;
}
// SinCos (sub_820B0CF8): the C runtime's sine and cosine, each rounded to
// float. The original's frame is kept: the runtime's math works below its
// caller's stack.
void SinCos(Guest& g, double angle, f32_be* sine, f32_be* cosine) {
  guest::StackFrame frame(g.ctx, 112);
  g.ctx.f1.f64 = angle;
  g.ctx.f1.f64 = game::crt::Sin(g, g.ctx.f1.f64);  // sin
  ScalarMode(g);
  *sine = float(g.ctx.f1.f64);
  g.ctx.f1.f64 = angle;
  g.ctx.f1.f64 = game::crt::Cos(g, g.ctx.f1.f64);  // cos
  ScalarMode(g);
  *cosine = float(g.ctx.f1.f64);
}

// The callback takes r3 the result, r4 the point and r5 the track position
// (the original loads them before CollisionWorld::Callback).
void GroundBelow(Guest& g, GroundResult* result, const Vector* point, uint32_t track_position) {
  g.ctx.r3.u64 = AddressOf(result);
  g.ctx.r4.u64 = AddressOf(point);
  g.ctx.r5.u64 = track_position;
  game::CollisionWorldCallback(g);
  ScalarMode(g);
}

// car_physics.cpp
float SurfaceOffset(Guest& g, VehicleDynamics& d, int wheel) {
  const float value = game::VehicleSurfaceValue(&d, uint32_t(wheel));
  ScalarMode(g);
  return value;
}

Vector WithW(const Vector& v, float w) { return Vector{v.x, v.y, v.z, w}; }

// In writable data.
constexpr uint32_t kUp = 0x826281D0;
constexpr uint32_t kCamberAxis = 0x826281C0;

// Vehicle::ProbeGround: the ground under each wheel, the ground frame, the body's
// slip term, yaw rate, axle velocities and roll.
void ProbeGround(Guest& g, VehicleDynamics& d) {
  constexpr float kHalf = 0.5f;
  constexpr float kMaxSpeedSquared = 10.0f;  // 0x82001FB0
  constexpr float kSmallSlip = 0.3f;          // 0x82002944: below it the ratio, else atan2.
  constexpr float kSlipScale = -0.1f;         // 0x820029D8
  struct Locals {
    Vector scratch;   // +80
    Vector velocity;  // +96
    Vector rows[3];   // +112
    Vector sum;       // +160
    GroundResult ground;  // +176
  };
  GuestFrame<Locals, 304> t(g);
  d.ground_up.x = kZero;
  d.ground_up.y = kZero;
  d.ground_up.z = kZero;
  for (int w = 0; w < 4; w++) {
    Wheel& wheel = d.wheels[w];
    t->ground.normal.w = kZero;
    t->ground.normal_again.w = kZero;
    GroundBelow(g, &t->ground, &wheel.position, wheel.ground_handle);
    wheel.ground_distance = t->ground.normal.y * t->ground.depth;
    Copy(g, &wheel.ground_normal, &t->ground.normal);
    wheel.ground_handle = t->ground.position.address;
    wheel.surface = t->ground.surface;
    wheel.ground_distance = wheel.ground_distance + SurfaceOffset(g, d, w);
    Copy(g, &wheel.contact_point, &wheel.mount_point);
    wheel.contact_point.y = wheel.contact_point.y - wheel.ground_distance;
    AddTo(g, &d.ground_up, &wheel.ground_normal);
  }
  Copy(g, &d.axles[0].contacts_midpoint,
       Scaled(g, &t->scratch, Sum(g, &t->sum, &d.wheels[0].contact_point, &d.wheels[1].contact_point), kHalf));
  Copy(g, &d.axles[1].contacts_midpoint,
       Scaled(g, &t->sum, Sum(g, &t->scratch, &d.wheels[2].contact_point, &d.wheels[3].contact_point), kHalf));

  // Ground frame.
  NormalizeSelf(g, &d.ground_up);
  Copy(g, &d.ground_forward, Cross(g, &t->scratch, &d.ground_up, &d.body_rows[2]));
  NormalizeSelf(g, &d.ground_forward);
  Copy(g, &d.ground_side, Cross(g, &t->scratch, &d.ground_forward, &d.ground_up));
  NormalizeSelf(g, &d.ground_side);
  t->rows[0] = WithW(d.ground_forward, kOne);
  Copy(g, &d.ground_matrix.right, &t->rows[0]);
  t->rows[1] = WithW(d.ground_up, kOne);
  Copy(g, &d.ground_matrix.up, &t->rows[1]);
  t->rows[2] = WithW(d.ground_side, kOne);
  Copy(g, &d.ground_matrix.forward, &t->rows[2]);

  // Body slip.
  t->velocity = d.body->velocity;
  d.slip_term = kZero;
  float speed_squared = float(DotProduct(g, &t->velocity, &t->velocity));
  if (speed_squared > kMaxSpeedSquared) {
    speed_squared = kMaxSpeedSquared;
  }
  const double forward = Dot(g, &t->velocity, &d.ground_forward);
  const double side = Dot(g, &t->velocity, &d.ground_side);
  const double forward_speed = std::fabs(forward);
  float slip;
  if (std::fabs(side) < double(float(forward_speed * double(kSmallSlip)))) {
    slip = float(side / forward_speed);
  } else {
    slip = float(Atan2(g, side, forward_speed));
  }
  d.slip_term = slip * speed_squared * kSlipScale;

  d.yaw_rate = float(Dot(g, &d.angular_velocity, &d.ground_up));
  Copy(g, &d.axles[0].velocity, RigidBodyPointVelocity(g, &t->scratch, d.body, &d.axles[0].mounts_midpoint));
  ScalarMode(g);
  Copy(g, &d.axles[1].velocity, RigidBodyPointVelocity(g, &t->scratch, d.body, &d.axles[1].mounts_midpoint));
  ScalarMode(g);
  Copy(g, &d.ground_velocity, InverseRotate(g, &t->scratch, &d.ground_matrix, &d.body->velocity));
  d.roll = float(Dot(g, Cross(g, &t->sum, &d.ground_up, &d.body_rows[1]), &d.ground_forward));
}

// Vehicle::UpdateWheelAxes: toe, wheel axes, contact speeds and camber.
void UpdateWheelAxes(Guest& g, VehicleDynamics& d) {
  constexpr float kLeanToe = -0.1f;           // 0x820029D8
  constexpr float kLeanToeOther = 0.1f;       // 0x82001F94
  constexpr float kFrontImpulseToe = 3.5618966e-06f;  // 0x820029DC
  constexpr float kRearImpulseToe = 1.7809483e-06f;   // 0x820029D4
  struct Locals {
    f32_be sine;      // +80
    f32_be cosine;    // +84
    uint8_t unknown_88[8];
    Vector a;  // +96
    Vector b;  // +112
    Vector c;  // +128
  };
  GuestFrame<Locals, 256> t(g);
  const CarData& car = Numbers(d);
  Vector& forward = d.ground_forward;
  Vector& side = d.ground_side;
  // The temporaries rotate as in the original.
  auto turn = [&](Wheel& wheel, float angle, Vector* first, Vector* second, Vector* sum) {
    SinCos(g, angle, &t->sine, &t->cosine);
    const float sine = t->sine;
    const float cosine = t->cosine;
    Vector* across = Scaled(g, first, &side, -sine);
    Copy(g, &wheel.forward_axis, Sum(g, sum, Scaled(g, &t->b, &forward, cosine), across));
    Vector* side_part = Scaled(g, &t->c, &side, cosine);
    Copy(g, &wheel.side_axis, Sum(g, second, Scaled(g, &t->b, &forward, sine), side_part));
  };

  {
    Wheel& left = d.wheels[0];
    Wheel& right = d.wheels[1];
    const float steer_left = d.wheel_steering[0];
    const float steer_right = d.wheel_steering[1];
    const float car_toe = car.axles[0].toe;
    const float left_lean = float(Atan2(g, left.travel, left.lateral_offset));
    const double right_lean = Atan2(g, right.travel, -right.lateral_offset);
    float toe = MulAdd(left.side_impulse, kFrontImpulseToe, left_lean * kLeanToe) + car_toe;
    left.toe = toe;
    const float left_angle = toe + steer_left;
    toe = MulAdd(right.side_impulse, kFrontImpulseToe, float(right_lean) * kLeanToeOther) - car_toe;
    right.toe = toe;
    turn(left, left_angle, &t->a, &t->a, &t->c);
    turn(right, right.toe + steer_right, &t->c, &t->a, &t->a);
  }

  // Rear wheels don't steer.
  const float rear_steer = d.steering * kZero;
  Copy(g, &d.axles[1].forward_axis, &forward);
  Copy(g, &d.axles[1].side_axis, &side);
  {
    Wheel& left = d.wheels[2];
    Wheel& right = d.wheels[3];
    const float car_toe = car.axles[1].toe;
    const float left_lean = float(Atan2(g, left.travel, left.lateral_offset));
    const double right_lean = Atan2(g, right.travel, -right.lateral_offset);
    const float left_impulse = left.side_impulse * kRearImpulseToe;
    const float right_impulse = right.side_impulse * kRearImpulseToe;
    float toe = MulSub(left_lean, kLeanToeOther, left_impulse) + car_toe;
    left.toe = toe;
    const float left_angle = toe + rear_steer;
    toe = MulSub(float(right_lean), kLeanToe, right_impulse) - car_toe;
    right.toe = toe;
    turn(left, left_angle, &t->c, &t->a, &t->a);
    turn(right, rear_steer + right.toe, &t->c, &t->a, &t->a);
  }

  for (int w = 0; w < 4; w++) {
    Wheel& wheel = d.wheels[w];
    const CarAxle& axle = *d.wheel_axle_data[w];
    wheel.forward_speed_previous = wheel.forward_speed;
    Copy(g, &wheel.contact_velocity,
         RigidBodyPointVelocity(g, &t->c, d.body, &wheel.contact_point));
    ScalarMode(g);
    wheel.forward_speed = float(Dot(g, &wheel.contact_velocity, &wheel.forward_axis));
    wheel.side_speed = float(Dot(g, &wheel.contact_velocity, &wheel.side_axis));
    float angle;
    if (w == 0 || w == 2) {  // Left wheels lean the other way.
      const float lean = float(Atan2(g, wheel.travel, wheel.lateral_offset));
      wheel.camber = NegMulSub(lean, axle.camber_change, axle.camber);
      const float again = float(Atan2(g, wheel.travel, wheel.lateral_offset));
      angle = NegMulSub(again, axle.camber_change, axle.camber_angle);
    } else {
      const float lean = float(Atan2(g, wheel.travel, -wheel.lateral_offset));
      wheel.camber = MulSub(lean, axle.camber_change, axle.camber);
      const float again = float(Atan2(g, wheel.travel, -wheel.lateral_offset));
      angle = MulSub(again, axle.camber_change, axle.camber_angle);
    }
    QuaternionFromAxisAngle(g, &wheel.rotation, At<Vector>(kCamberAxis), angle);
  }
}

// Vehicle::UpdateSteering: limits narrow with speed and widen for counter-steer; the
// inner wheel turns more, per the wheelbase and track.
void UpdateSteering(Guest& g, VehicleDynamics& d) {
  constexpr float kSlowSpeed = 1.3f;                 // 0x820029D0
  constexpr float kLeastCounterSteer = -1.3962635f;  // 0x820029CC (80 degrees)
  constexpr float kMostCounterSteer = 1.3962635f;    // 0x820029C8
  constexpr float kQuarterTurn = 1.5707964f;         // 0x82001F8C
  // Counter-steer weights, in writable data.
  constexpr uint32_t kCounterSteerSpin = 0x825F0CE8;
  constexpr uint32_t kCounterSteerSlip = 0x825F0CEC;
  struct Locals {
    Vector up;  // +80
  };
  GuestFrame<Locals, 160> t(g);
  const CarData& car = Numbers(d);
  const float max_angle = car.max_steering_angle;
  float over_slow = std::fabs(d.speed) - kSlowSpeed;
  d.steering_previous = d.steering;
  if (over_slow < kZero) {
    over_slow = kZero;
  }
  float high = max_angle;
  if (d.steering_by_speed == 1) {
    const float speed_factor = car.steering_speed;
    high = speed_factor / (speed_factor + over_slow) * max_angle;
  }
  if (high < kZero) {
    high = kZero;
  } else if (max_angle < high) {
    high = max_angle;
  }
  float low = -high;

  // Counter-steer.
  t->up = WithW(d.body->transform.up, kZero);
  const double spin = Dot(g, &t->up, &d.body->angular_velocity);
  const float spin_part = float(double(float(*At<f32_be>(kCounterSteerSpin))) * spin);
  const float counter = MulSub(d.slip_term, *At<f32_be>(kCounterSteerSlip), spin_part);
  if (counter < low) {
    low = counter;
    if (counter < kLeastCounterSteer) {
      low = kLeastCounterSteer;
    }
  } else if (counter > high) {
    high = counter;
    if (counter > kMostCounterSteer) {
      high = kMostCounterSteer;
    }
  }

  const float input = d.steering_input;
  const bool to_low = !(input < kZero);
  const float angle = to_low ? input * low : -(input * high);
  d.steering = angle;
  float other = angle;  // Outer wheel.
  if (angle != kZero) {
    const float tangent = float(Tan(g, double(angle)));
    const float turn_radius = car.wheelbase / std::fabs(tangent) - car.front_track;
    if (turn_radius > kZero) {
      other = float(Atan(g, double(car.wheelbase / turn_radius)));
    } else {
      other = kQuarterTurn;
    }
    if (angle < kZero) {
      other = -other;
    }
  }
  if (to_low) {
    d.wheel_steering[1] = angle;
    d.wheel_steering[0] = other;
  } else {
    d.wheel_steering[1] = other;
    d.wheel_steering[0] = angle;
  }

  float within = -max_angle;
  const float steering = d.steering;
  d.steering_low = low;
  d.steering_high = high;
  if (!(steering < within)) {
    within = max_angle < steering ? max_angle : steering;
  }
  d.steering_smoothed = (d.steering_smoothed + within) * kHalf;
  d.steering_yaw_rate = d.ground_velocity.x / Numbers(d).wheelbase * steering;
}

// RigidBody::AngularMomentum, SetAngularMomentum
Vector* AngularMomentum(RigidBody* body) { return &body->unknown_400; }
void SetAngularMomentum(RigidBody* body, const Vector* momentum) {
  body->unknown_400 = *momentum;
}

// Vehicle::UpdateAtRest: a slow car with no throttle is held by a weak track or wall
// contact on the ground side of its center. Held, only the fall is kept.
void UpdateAtRest(Guest& g, VehicleDynamics& d) {
  constexpr float kSlow = 1.0f;               // 0x82000A20
  constexpr float kWeakContact = 70.0f;       // 0x820029F8
  constexpr float kStopped = 0.08f;           // 0x820029F4
  constexpr uint32_t kTrackAndWalls = 0x03000000;
  struct Locals {
    Vector center;    // +80
    Vector momentum;  // +96
    Vector spin;      // +112
    Vector offset;    // +128
  };
  GuestFrame<Locals, 192> t(g);
  if (d.unknown_2384 != 0) {
    d.at_rest = 1;
  } else {
    CollisionObject* object = d.collision_object;
    if (object == nullptr) {
      return;
    }
    if (d.speed < kSlow && d.throttle == kZero && d.reverse_throttle == kZero) {
      if (Contact* contact = game::CollisionObjectFirstContact(object, kTrackAndWalls)) {
        if (contact->strength < kWeakContact) {
          t->center = WithW(d.body->orientation.position, kZero);
          Difference(g, &t->offset, &contact->point, &t->center);
          t->offset.y = kZero;
          d.at_rest = Dot(g, &t->offset, &d.ground_up) < kZero ? 0 : 1;
        }
      }
    } else {
      d.at_rest = 0;
    }
  }

  const float speed = std::fabs(d.speed);
  const bool no_throttle = d.reverse_throttle == kZero && d.throttle == kZero;
  if ((no_throttle || d.gear == 0) && d.wheels_down != 0 && std::fabs(speed) < kStopped) {
    d.at_rest = 1;
  }
  if (d.at_rest == 0) {
    return;
  }

  const int32_t gear = d.gear;
  d.gear = 0;
  d.gear_previous = gear;
  for (Wheel& wheel : d.wheels) {
    wheel.spin = kZero;
    wheel.spin_momentum = kZero;
    wheel.long_force = kZero;
    wheel.side_force = kZero;
  }
  RigidBody* body = d.body;
  t->offset = body->velocity;
  t->offset.x = kZero;
  t->offset.z = kZero;
  game::RigidBodySetVelocity(g, body, &t->offset);
  ScalarMode(g);
  t->momentum = body->unknown_400;
  t->momentum.x = kZero;
  t->momentum.y = kZero;
  t->momentum.z = kZero;
  SetAngularMomentum(body, &t->momentum);
  ScalarMode(g);
  t->spin = body->angular_velocity;
  t->spin.x = kZero;
  t->spin.y = kZero;
  t->spin.z = kZero;
  game::RigidBodySetAngularVelocity(g, body, &t->spin);
  ScalarMode(g);
}

// Vehicle::Unflip: a slow car on its side or roof is put back on its wheels. The
// matrix's first row is the game's cross of a row with itself, normalized.
void Unflip(Guest& g, VehicleDynamics& d) {
  constexpr float kSlow = 2.0f;      // 0x820021A8
  constexpr float kTipped = -0.8f;   // 0x820029A0
  struct Locals {
    Vector row0;        // +80
    Vector normal;      // +96
    Vector row2_a;      // +112
    Vector row2_b;      // +128
    Vector row2;        // +144
    Vector row1;        // +160
    Vector center;      // +176
    Matrix matrix;      // +192
    Vector cross;       // +256
    Vector rotation;    // +272
    GroundResult ground;  // +288
  };
  if (!(d.speed < kSlow)) {
    return;
  }
  if (!(Dot(g, &d.body_rows[1], &d.ground_up) < kTipped)) {
    return;
  }
  GuestFrame<Locals, 384> t(g);
  RigidBody* body = d.body;
  t->ground.normal.w = kZero;
  t->ground.normal_again.w = kZero;
  GroundBelow(g, &t->ground, &body->unknown_16, d.route_position);
  SetIdentity(g, &t->matrix);
  t->normal = WithW(t->ground.normal, kOne);
  Copy(g, &t->matrix.up, &t->normal);
  t->row1 = WithW(t->matrix.up, kZero);
  t->row2 = WithW(*Cross(g, &t->cross, &t->row1, &d.unknown_axis), kOne);
  Copy(g, &t->matrix.forward, &t->row2);
  NormalizeSelf(g, &t->matrix.forward);
  t->row2_a = WithW(t->matrix.forward, kZero);
  t->row2_b = t->row2_a;
  t->row0 = WithW(*Cross(g, &t->cross, &t->row2_b, &t->row2_a), kOne);
  Copy(g, &t->matrix.right, &t->row0);
  NormalizeSelf(g, &t->matrix.right);
  QuaternionFromMatrix(g, &t->rotation, &t->matrix);
  t->center = body->unknown_16;
  t->center.y = t->center.y - t->ground.depth;
  game::RigidBodySetCenterOfMass(g, body, &Numbers(d).center_of_mass);
  ScalarMode(g);
  game::RigidBodySetCenterOfMassPosition(g, body, &t->center);
  ScalarMode(g);
  game::RigidBodySetOrientation(g, body, &t->rotation);
  ScalarMode(g);
  d.airborne_center = 0;
}

// Vehicle::ApplyForces: the center of mass moves to the in-air one with no wheel down.
// Body flags: 1 accelerating, 2 a wheel down.
void ApplyForces(Guest& g, VehicleDynamics& d) {
  constexpr float kTipDown = 0.9f;     // 0x82002A04: with a wheel down.
  constexpr float kTipInAir = 0.99f;   // 0x82002A08
  constexpr float kTipped = 0.95f;     // 0x82002A0C: once tipped in the air.
  constexpr float kPressed = 0.5f;
  struct Locals {
    Vector zero;      // +80
    Vector cancel;    // +96
    Vector rotated;   // +112
    Vector point;     // +128
    Vector stop;      // +144
    Vector spin_down;  // +160
    Vector spin_air;  // +176
    Vector spin_cross;  // +192
  };
  GuestFrame<Locals, 352> t(g);
  const CarData& car = Numbers(d);
  RigidBody* body = d.body;
  d.speed_squared = d.speed * d.speed;
  if (d.wheels_down != 0) {
    if (d.airborne_center != 0) {
      d.airborne_center = 0;
      game::RigidBodySetCenterOfMass(g, body, &car.center_of_mass);
      ScalarMode(g);
    }
  } else if (d.airborne_center == 0) {
    d.airborne_center = 1;
    game::RigidBodySetCenterOfMass(g, body, &car.wheels_center);
    ScalarMode(g);
  }

  t->zero = Vector{kZero, kZero, kZero, kZero};
  Copy(g, &d.ground_forces, &t->zero);
  // Two dot products whose results the game doesn't use.
  Dot(g, &d.body_rows[0], &d.ground_forward);
  Dot(g, &d.body_rows[2], &d.ground_side);

  const Vector* up = At<Vector>(kUp);
  for (int w = 0; w < 4; w++) {
    Vector& force = d.wheel_forces[w];
    AddTo(g, &d.ground_forces, InverseRotate(g, &t->rotated, &d.ground_matrix, &force));
    t->point = d.wheels[w].contact_point;
    game::RigidBodyAddForceAt(g, body, &force, &t->point);
    ScalarMode(g);

    // Tipping: spin back toward the ground's up.
    const Vector* spin = nullptr;
    if (d.wheels_down != 0) {
      d.tipped = 0;
      if (Dot(g, &d.body_rows[1], up) < kTipDown) {
        spin = Cross(g, &t->spin_down, &d.body_rows[1], &d.ground_up);
      }
    } else if (d.tipped == 0) {
      if (Dot(g, &d.body_rows[1], up) < kTipInAir) {
        spin = Cross(g, &t->spin_air, &d.body_rows[1], &d.ground_up);
      } else {
        d.tipped = 1;
      }
    } else {
      const double upright = Dot(g, &d.body_rows[1], up);
      if (upright < kTipped) {
        t->stop = *At<Vector>(game::kZeroVector);
        const Vector* turning = Cross(g, &t->spin_cross, &body->angular_velocity, &d.body_rows[1]);
        if (upright > Dot(g, turning, up)) {
          spin = &t->stop;
        }
      }
    }
    if (spin != nullptr) {
      game::RigidBodySetAngularVelocity(g, body, spin);
      ScalarMode(g);
    }
  }

  d.unknown_80 = d.front_downforce_share * d.ground_forces.z;
  d.unknown_84 = d.rear_downforce_share * d.ground_forces.x;
  Copy(g, &d.body_force, &body->force);
  AddTo(g, &body->force, &d.body_forces);  // RigidBody::AddForce
  t->rotated = body->force;
  if (d.at_rest != 0) {
    t->cancel.x = -t->rotated.x;
    t->cancel.y = kZero;
    t->cancel.z = -t->rotated.z;
    t->cancel.w = kZero;
    AddTo(g, &body->force, &t->cancel);  // RigidBody::AddForce
    d.body_force.x = kZero;
    d.body_force.z = kZero;
  }
  Copy(g, &d.body_torque, &body->torque);
  game::RigidBodyIntegrate(g, body, double(float(d.step_length)));
  ScalarMode(g);

  const int32_t gear = d.gear;
  const bool accelerating = (gear > 0 && d.throttle > kPressed) || (gear < 0 && d.reverse_throttle > kPressed);
  body->flags = accelerating ? body->flags | 1u : body->flags & ~1u;
  body->flags = d.wheels_down != 0 ? body->flags | 2u : body->flags & ~2u;
}

}  // namespace

namespace {

void UpdateTireForces(Guest& g, VehicleDynamics& d);
void UpdateDrivetrain(VehicleDynamics& d);
void UpdateAero(Guest& g, VehicleDynamics& d);

// --- The step ---

// Vehicle::PhysicsStep
void PhysicsStep(Guest& g, VehicleDynamics& d, float step_length) {
  constexpr float kFarthest = 1000.0f;
  BeginStep(g, d, step_length);
  d.in_step = 1;
  game::SyncVehicleFromBody(g, &d);
  ScalarMode(g);
  ProbeGround(g, d);
  UpdateSuspension(g, d);

  // The collision box reaches the lowest wheel; a NaN keeps the lowest so far.
  float lowest = kFarthest;
  for (const Wheel& wheel : d.wheels) {
    if (lowest > wheel.travel) {
      lowest = wheel.travel;
    }
  }
  d.collision_object->shape.bottom_lowering = -lowest;

  TractionControl(d);
  ShiftGears(g, d);
  UpdateSteering(g, d);
  UpdateWheelAxes(g, d);
  SuspensionTorques(g, d);
  WheelLoads(d);
  UpdateTireGrip(g, d);
  UpdateTorqueSplit(d);
  UpdateEngineTorque(d);
  UpdateTurbo(d);
  UpdateAtRest(g, d);

  for (Wheel& wheel : d.wheels) {
    wheel.long_impulse = kZero;
    wheel.side_impulse = kZero;
  }
  for (Wheel& wheel : d.wheels) {
    wheel.abs_count = 0;
  }
  const CarData& car = Numbers(d);
  d.axles[0].abs_threshold = car.front_abs_threshold;
  d.axles[1].abs_threshold = car.rear_abs_threshold;
  for (uint32_t i = 0; i < d.step_iterations; i++) {
    AntiLock(g, d);
    BrakeTorques(d);
    UpdateTireForces(g, d);
    AccumulateTireForces(g, d);
    RollingResistance(d);
    UpdateDrivetrain(d);
  }

  UpdateAero(g, d);
  ApplyForces(g, d);
  game::SyncVehicleFromBody(g, &d);
  ScalarMode(g);
  ProbeGround(g, d);
  UpdateWheelAxes(g, d);
  UpdateBrakeHeat(d);
  UpdateBackfire(d);
  UpdateTireWear(g, d);
  TurnWheels(d);
  Unflip(g, d);
  d.throttle_used_previous = d.throttle_used;
  d.unknown_2444 = 0;
  d.unknown_2445 = 0;
}

}  // namespace

// Vehicle::PhysicsStep
extern "C" GUEST_FUNC(sub_820B6330) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B6330)
  game::VehiclePhysicsStep(g, &Vehicle(ctx), float(ctx.f1.f64));
}

namespace game {

void VehiclePhysicsStep(Guest& g, VehicleDynamics* d, float step_length) {
  ::PhysicsStep(g, *d, step_length);
}

void RuntimeSinCos(Guest& g, double angle, f32_be* sine, f32_be* cosine) {
  ::SinCos(g, angle, sine, cosine);
}

// Matrix::MultiplyTranslation: via the recompiled Matrix::Multiply. Flush to zero
// stays on after it, as the original leaves it.
void MatrixMultiplyTranslation(Guest& g, Matrix* out, const Matrix* a, const Vector* v) {
  struct Locals {
    uint8_t unknown_80[32];
    Matrix translation;  // +112
  };
  GuestFrame<Locals, 192> t(g);
  t->translation.right = Vector{kOne, kZero, kZero, kZero};
  t->translation.up = Vector{kZero, kOne, kZero, kZero};
  t->translation.forward = Vector{kZero, kZero, kOne, kZero};
  t->translation.position = Vector{v->x, v->y, v->z, kOne};
  game::MatrixMultiply(g, out, a, &t->translation);  // Matrix::Multiply
}

void VehicleProbeGround(Guest& g, VehicleDynamics& d) { ProbeGround(g, d); }
void VehicleUpdateWheelAxes(Guest& g, VehicleDynamics& d) { UpdateWheelAxes(g, d); }
float VehicleEngineTorque(const VehicleDynamics& d, float rpm) { return ::EngineTorque(d, rpm); }
void VehicleSetSteering(Guest& g, VehicleDynamics& d, float input) { ::SetSteering(g, d, input); }
float VehicleSteerTowards(Guest& g, VehicleDynamics& d, float target, float step,
                          float sensitivity, bool full_left, bool full_right) {
  return ::SteerTowards(g, d, target, step, sensitivity, full_left, full_right);
}

}  // namespace game

// Matrix::MultiplyTranslation: r3 as Matrix::Multiply leaves it.
extern "C" GUEST_FUNC(sub_820B0C50) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B0C50)
  game::MatrixMultiplyTranslation(g, At<Matrix>(ctx.r3.u32), At<Matrix>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}

// Vehicle::ProbeGround, UpdateWheelAxes, UpdateSteering, UpdateAtRest, ApplyForces
// and Unflip.
extern "C" GUEST_FUNC(sub_820B42B8) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B42B8)
  ProbeGround(g, Vehicle(ctx));
}

extern "C" GUEST_FUNC(sub_820B19F8) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B19F8)
  UpdateWheelAxes(g, Vehicle(ctx));
}

extern "C" GUEST_FUNC(sub_820B17A0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B17A0)
  UpdateSteering(g, Vehicle(ctx));
}

extern "C" GUEST_FUNC(sub_820B26A0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B26A0)
  UpdateAtRest(g, Vehicle(ctx));
}

// RigidBody::SetAngularMomentum, AngularMomentum
extern "C" GUEST_FUNC(sub_820B67D8) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B67D8)
  SetAngularMomentum(At<RigidBody>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820B67E0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B67E0)
  ctx.r3.u64 = AddressOf(AngularMomentum(At<RigidBody>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_820B2B58) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B2B58)
  ApplyForces(g, Vehicle(ctx));
}

extern "C" GUEST_FUNC(sub_820AFD78) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820AFD78)
  Unflip(g, Vehicle(ctx));
}

// Vehicle::UpdateGearbox: r3 kept for the recompiled Vehicle::ShiftGears.
extern "C" GUEST_FUNC(sub_820B4B88) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B4B88)
  VehicleDynamics& d = Vehicle(ctx);
  UpdateGearbox(g, d, (ctx.r4.u32 & 0xFF) != 0);
  ctx.r3.u64 = AddressOf(&d);
}

namespace {

// --- The driven axles and the engine ---

// Vehicle::UpdateDrivenAxle (each substep): the limited-slip differential. The axle
// turns as one when the wheels' torques differ by less than the locking torque.
void UpdateDrivenAxle(VehicleDynamics& d, int first, float drive) {
  constexpr float kNoDrive = 0.01f;
  constexpr float kSpinDecay = 0.25f;
  constexpr float kTwo = 2.0f;
  VehicleAxle& axle = *d.wheel_axles[first];
  const CarAxle& data = *d.wheel_axle_data[first];
  Wheel* wheels[2] = {&d.wheels[first], &d.wheels[first + 1]};
  Wheel& a = *wheels[0];
  Wheel& b = *wheels[1];
  const float half_inertia = axle.inertia * kHalf;
  const float radius = data.radius;
  uint32_t locked[2] = {0, 0};

  if (!(std::fabs(drive) > kNoDrive)) {
    // No drive.
    for (Wheel* wheel : wheels) {
      if (wheel->brake_torque == kZero) {
        continue;
      }
      wheel->spin = kZero;
      wheel->spin_momentum = kZero;
      const float spin = d.driven_axle_spin;
      d.driven_axle_spin = spin == kZero ? kZero : spin * kSpinDecay;
    }
    return;
  }

  const float lock_rate = d.throttle > kZero ? data.lock_on_throttle : data.lock_off_throttle;
  const float a_grip = std::fabs(a.long_force_copy);
  const float b_grip = std::fabs(b.long_force_copy);
  const float lock = MulAdd(std::fabs(half_inertia * drive), lock_rate, data.lock_preload);

  // Shared by tire grip.
  float a_drive;
  float b_drive;
  if (a_grip == kZero && b_grip == kZero) {
    a_drive = drive * kHalf;
    b_drive = a_drive;
  } else {
    const float grips = b_grip + a_grip;
    const float balanced = MulAdd(a.reaction_torque, a_grip, b_grip * half_inertia * drive);
    a_drive = NegMulSub(b.reaction_torque, b_grip, balanced) / half_inertia / grips;
    b_drive = drive - a_drive;
  }
  const float a_reaction = a.reaction_torque;
  const float b_reaction = b.reaction_torque;
  float a_net = MulSub(a_drive, half_inertia, a_reaction);
  float b_net = MulSub(b_drive, half_inertia, b_reaction);
  const bool a_larger = std::fabs(a_net) > std::fabs(b_net);
  const float larger = a_larger ? std::fabs(a_net) : std::fabs(b_net);
  const float smaller = a_larger ? std::fabs(b_net) : std::fabs(a_net);

  float accel[2];
  if (larger - smaller < lock) {
    axle.locked = 1;
    const float substep = d.substep_length;
    const float spread = (MulAdd(substep, drive, a.spin) - b.spin) / (substep * kTwo);
    accel[1] = spread;
    accel[0] = drive - spread;
  } else {
    const float half_lock = lock * kHalf;
    if (a_larger == (a_net > kZero)) {
      a_net = a_net - half_lock;
      b_net = half_lock + b_net;
    } else {
      a_net = half_lock + a_net;
      b_net = b_net - half_lock;
    }
    const float inverse = kOne / half_inertia;
    accel[0] = (a_reaction + a_net) * inverse;
    accel[1] = (b_reaction + b_net) * inverse;
  }

  // A braked wheel that would turn back is held and gives its torque to the other;
  // twice, so a second held wheel passes its share back.
  for (int pass = 0; pass < 2; pass++) {
    for (int k = 0; k < 2; k++) {
      if (locked[k] == 1) {
        continue;
      }
      const Wheel& wheel = *wheels[k];
      const float substep = d.substep_length;
      const float t = accel[k];
      const float spin = wheel.spin;
      const float brake = std::fabs(wheel.brake_torque);
      float turned = MulAdd(substep, t, spin);
      if (turned * spin < kZero ||
          (spin == kZero && std::fabs(t) < brake * radius / half_inertia)) {
        locked[k] = 1;
        turned = kZero;
      }
      if (locked[k] == 0) {
        continue;
      }
      const float left = t - (turned - spin) / substep;
      const int other = (k + 1) % 2;
      const float before = accel[other];
      float given = before * left > kZero ? before - left : before + left;
      if (!(given * before > kZero)) {
        given = kZero;
      }
      accel[other] = given;
    }
  }

  for (int k = 0; k < 2; k++) {
    Wheel& wheel = *wheels[k];
    const float brake = std::fabs(wheel.brake_torque) * radius;
    const float spin = wheel.spin;
    if (locked[k] != 0) {
      wheel.spin = kZero;
    } else {
      wheel.spin = MulAdd(accel[k], d.substep_length, wheel.spin);
    }
    wheel.spin_momentum = wheel.spin * half_inertia;
    const float torque = std::fabs(accel[k] * half_inertia);
    if (brake > kZero && spin != kZero) {
      const float stopping = (wheel.spin - spin) / d.substep_length;
      const float force = MulSub(stopping, half_inertia, torque - brake) / radius * wheel.brake_share;
      wheel.brake_force = std::fabs(force);
    }
  }

  const float axle_spin = d.driven_axle_spin;
  float mean;
  if (axle_spin != kZero) {
    mean = MulAdd(b.spin + a.spin, kHalf, axle_spin);
  } else {
    mean = b.spin + a.spin;
  }
  d.driven_axle_spin = mean * kHalf;
}

// Vehicle::UpdateDrivetrain (each substep): the engine and driven axles solved together
// through the clutch and gear ratio.
void UpdateDrivetrain(VehicleDynamics& d) {
  constexpr float kTwo = 2.0f;
  constexpr float kFour = 4.0f;
  constexpr float kRadiansToRpm = 9.549296f;  // 60 / 2 pi.
  constexpr float kRpmToRadians = 0.10471976f;
  constexpr double kTachometer = 0.2;
  const CarData& car = Numbers(d);
  d.engine_spin_previous = d.engine_spin;
  const int32_t gear = d.gear;
  float ratio = d.gear_value_2304;
  float clutch = kZero;  // Squared.
  if (gear != 0 && d.clutch != kZero) {
    if (gear == -1) {
      ratio = -ratio;
    }
    clutch = d.clutch * d.clutch;
  }

  const uint32_t drive_type = d.drive_type;
  const bool four_wheel = drive_type > 1;
  float front_reaction = kZero;
  float rear_reaction = kZero;
  float reaction = kZero;
  float half_inertia = kZero;
  float front_half = kZero;
  float rear_half = kZero;
  if (drive_type == 0) {
    reaction = AxleReactionTorque(d, 0);
    UpdateFreeAxle(d, 2);
    half_inertia = d.wheel_axles[0]->inertia * kHalf;
  } else if (drive_type == 1) {
    UpdateFreeAxle(d, 0);
    reaction = AxleReactionTorque(d, 2);
    half_inertia = d.wheel_axles[2]->inertia * kHalf;
  } else {
    front_reaction = AxleReactionTorque(d, 0);
    rear_reaction = AxleReactionTorque(d, 2);
    front_half = d.wheel_axles[0]->inertia * kHalf;
    rear_half = d.wheel_axles[2]->inertia * kHalf;
  }

  const float engine_inertia = car.engine_inertia_2 + car.engine_inertia;
  const float axle_speed = d.driven_axle_spin * kTwo;
  const float torque = d.engine_torque;
  const float substep = d.substep_length;
  const float engine_speed = d.unknown_2212;
  d.driven_axle_spin = kZero;
  const float slipping = kOne - clutch;
  float solved;  // Engine speed change with the clutch in.
  if (four_wheel) {
    const float rear_inverse = kOne / rear_half;
    const float rear_share = d.wheel_axles[2]->torque_share;
    const float front_share = d.wheel_axles[0]->torque_share;
    const float front_inverse = kOne / front_half;
    float rear_drive = MulAdd(rear_share * torque, ratio, rear_reaction);
    const float front_alone = front_inverse * front_reaction * slipping;
    const float front_drive = MulAdd(front_share * torque, ratio, front_reaction);
    float shares = MulAdd(front_inverse, front_share, rear_inverse * rear_share);
    rear_drive = rear_drive * rear_inverse;
    shares = shares * engine_inertia;
    const float both = MulAdd(front_drive, front_inverse, rear_drive);
    shares = shares * ratio;
    const float speeds = MulAdd(both, substep, axle_speed * kTwo);
    const float weight = MulAdd(shares, ratio, kFour);
    solved = MulSub(speeds, ratio, engine_speed * kFour) / (weight * substep);
    const float through = NegMulSub(solved, engine_inertia, torque) * ratio;
    const float front = MulAdd(through, front_share, front_reaction) * front_inverse;
    UpdateDrivenAxle(d, 0, MulAdd(front, clutch, front_alone));
    const float rear_alone = rear_inverse * rear_reaction * slipping;
    const float rear = MulAdd(through, rear_share, rear_reaction) * rear_inverse;
    UpdateDrivenAxle(d, 2, MulAdd(rear, clutch, rear_alone));
  } else {
    const float axle_inertia = half_inertia * kTwo;
    const float geared_inertia = engine_inertia * ratio;
    const float total_inertia = MulAdd(geared_inertia, ratio, axle_inertia);
    solved = MulSub(axle_speed * ratio, kHalf, engine_speed) / substep;
    const float alone = reaction / axle_inertia;
    const float through =
        MulAdd(NegMulSub(solved, engine_inertia, torque), ratio, reaction) / total_inertia;
    const float drive = MulAdd(alone, slipping, through * clutch);
    solved = MulAdd(through, ratio, solved);
    UpdateDrivenAxle(d, drive_type == 0 ? 0 : 2, drive);
  }

  // Engine.
  float speed =
      MulAdd(MulAdd(torque / engine_inertia, slipping, solved * clutch), d.substep_length, d.unknown_2212);
  d.engine_momentum = speed * engine_inertia;
  const float lowest = car.max_rpm * car.idle_rpm * kRpmToRadians;
  const float highest = car.max_rpm * kRpmToRadians;
  if (speed < lowest) {
    speed = lowest;
  } else if (highest < speed) {
    speed = highest;
  }
  float rpm = speed / car.max_rpm * kRadiansToRpm;
  d.rpm = rpm;
  if (rpm < car.idle_rpm) {
    rpm = car.idle_rpm;
  } else if (car.rev_limit_normalized < rpm) {
    rpm = car.rev_limit_normalized;
  }
  d.rpm = rpm;
  const float at_rpm = car.max_rpm * rpm;
  d.unknown_2220 = at_rpm;
  const float tachometer = MulAdd(d.unknown_2220, kFour, d.unknown_2224);
  d.unknown_2212 = at_rpm * kRpmToRadians;
  d.unknown_2224 = float(double(tachometer) * kTachometer);
}

}  // namespace

// Vehicle::UpdateDrivenAxle
extern "C" GUEST_FUNC(sub_820B3068) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B3068)
  UpdateDrivenAxle(Vehicle(ctx), int(ctx.r4.u32), float(ctx.f1.f64));
}

// Vehicle::UpdateDrivetrain: r3 must stay the vehicle; the recompiled
// Vehicle::PhysicsStep reads it.
extern "C" GUEST_FUNC(sub_820B4610) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B4610)
  UpdateDrivetrain(Vehicle(ctx));
}

namespace {

// --- The air and the engine's shake ---

// Vehicle::UpdateAero: drag, downforce, and the engine's shake (a push at the front
// wheels every few turns).
void UpdateAero(Guest& g, VehicleDynamics& d) {
  constexpr float kDragScale = 0.6f;
  constexpr float kShakeRate = 5.0f;
  constexpr float kShakeBase = 0.1f;
  constexpr float kShakeForce = 250.0f;
  constexpr float kFirstPush = -12.0f;
  struct Temporaries {
    Vector push;
    Vector down;
    Vector side;
    Vector front;
    Vector rear;
    Vector drag;
    Vector forward;
  };
  GuestFrame<Temporaries> t(g);
  const CarData& car = Numbers(d);
  const float forward_speed = d.ground_velocity.x;
  const float forward_squared = forward_speed * forward_speed;
  const float scale = car.aero_1808 * d.drag_scale;
  float forward_drag = car.drag_front * forward_squared * scale * kDragScale;
  if (forward_speed > kZero) {
    forward_drag = TimesMinusOne(forward_drag);
  }
  const float side_speed = d.ground_velocity.z;
  float side_drag = side_speed * side_speed * car.drag_side * scale * kDragScale;
  if (side_speed > kZero) {
    side_drag = TimesMinusOne(side_drag);
  }
  Scaled(g, &t->side, &d.ground_side, side_drag);
  Scaled(g, &t->forward, &d.ground_forward, forward_drag);
  Sum(g, &t->drag, &t->forward, &t->side);
  AddTo(g, &d.body_forces, &t->drag);

  if (d.ground_velocity.x > kZero) {
    t->down.w = kZero;
    t->down.y = -d.ground_up.y;
    t->down.x = -d.ground_up.x;
    t->down.z = -d.ground_up.z;
    Scaled(g, &t->side, &t->down, forward_squared * kHalf);
    Scaled(g, &t->front, &t->side, Numbers(d).downforce_front);
    Scaled(g, &t->rear, &t->side, Numbers(d).downforce_rear);
    AddTo(g, &d.wheel_forces[1], &t->front);
    AddTo(g, &d.wheel_forces[0], &t->front);
    AddTo(g, &d.wheel_forces[3], &t->rear);
    AddTo(g, &d.wheel_forces[2], &t->rear);
  }

  // Engine shake.
  const float rpm = d.rpm;
  const CarData& numbers = Numbers(d);
  t->push.w = kZero;
  const float torque = EngineTorque(d, rpm) / numbers.peak_torque;
  const float strength = MulAdd(kOne - numbers.torque_factor, kShakeRate, kShakeBase);
  const float phase = MulAdd(rpm, kShakeRate, d.engine_shake);
  d.engine_shake = phase;
  const float push = strength * torque * kShakeForce;
  if (phase < kOne) {
    return;
  }
  t->push.x = kZero;
  t->push.z = kZero;
  t->push.w = kOne;
  const int32_t turn = d.engine_shake_count % 4;
  if (turn == 0 || turn == 2) {
    t->push.y = turn == 0 ? push * kFirstPush : push * kShakeRate;
    AddTo(g, &d.wheel_forces[0], &t->push);
    AddTo(g, &d.wheel_forces[1], &t->push);
  }
  const int32_t count = d.engine_shake_count;
  d.engine_shake = kZero;
  d.engine_shake_count = count > 4 ? 0 : count + 1;
}

}  // namespace

// Vehicle::UpdateAero
extern "C" GUEST_FUNC(sub_820B28E0) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B28E0)
  UpdateAero(g, Vehicle(ctx));
}

namespace {

// --- The tires' forces ---

// Magic formula coefficients, in writable data.
constexpr uint32_t kLongForce = 0x825F0CB4;
constexpr uint32_t kSideForce = 0x825F0CC4;

// Vehicle::UpdateTireForces (each substep): forces kept within the grip circle.
void UpdateTireForces(Guest& g, VehicleDynamics& d) {
  constexpr float kLeastSlip = 0.0006f;  // Over the substep.
  struct Temporaries {
    Vector ground;   // x along the wheel, z across.
    Vector rolling;  // x
    Vector slip;
    Vector velocity;
    Vector point_velocity;
  };
  GuestFrame<Temporaries> t(g);
  const CarData& car = Numbers(d);
  const float engine_share = (kOne - d.clutch) * d.unknown_2320 * kHalf;
  const uint32_t mode = d.drive_type;
  if (mode == 0) {
    d.axles[0].inertia = MulAdd(d.axles[0].torque_share, engine_share, car.axles[0].wheel_inertia);
    d.axles[1].inertia = car.axles[1].wheel_inertia;
  } else if (mode == 1) {
    d.axles[0].inertia = car.axles[0].wheel_inertia;
    d.axles[1].inertia = MulAdd(d.axles[1].torque_share, engine_share, car.axles[1].wheel_inertia);
  } else {
    d.axles[0].inertia = MulAdd(d.axles[0].torque_share, engine_share, car.axles[0].wheel_inertia);
    d.axles[1].inertia = MulAdd(d.axles[1].torque_share, engine_share, car.axles[1].wheel_inertia);
  }

  for (int w = 0; w < 4; w++) {
    Wheel& wheel = d.wheels[w];
    const float rolling = wheel.spin * d.wheel_axle_data[w]->radius;
    t->velocity.w = kZero;
    t->rolling.w = kZero;
    t->ground.w = kZero;
    t->rolling.y = kZero;
    t->rolling.z = kZero;
    t->rolling.x = rolling;
    PointVelocity(g, &t->point_velocity, d.body, &wheel.position);
    Copy(g, &t->velocity, &t->point_velocity);
    t->ground.x = float(Dot(g, &t->velocity, &wheel.forward_axis));
    t->ground.y = kZero;
    t->ground.z = float(Dot(g, &t->velocity, &wheel.side_axis));
    const double rolling_length = Length(g, &t->rolling);
    const double ground_length = Length(g, &t->ground);
    float faster = float(Length(g, rolling_length < ground_length ? &t->ground : &t->rolling));
    Difference(g, &t->slip, &t->rolling, &t->ground);
    float slip_speed = float(Length(g, &t->slip));
    wheel.slip_speed = slip_speed;
    if (slip_speed == kZero) {
      wheel.side_force = kZero;
      wheel.long_slip = kZero;
      wheel.side_slip = kZero;
      wheel.long_force_copy = kZero;
      wheel.long_force = kZero;
    } else {
      const float least = kLeastSlip / d.substep_length;
      if (least > slip_speed) {
        slip_speed = least;
      }
      if (least > faster) {
        faster = least;
      }
      const float inverse = kOne / faster;
      float long_slip = inverse * t->slip.x;
      if (long_slip < kMinusOne) {
        long_slip = kMinusOne;
      } else if (long_slip > kOne) {
        long_slip = kOne;
      }
      float side_slip = inverse * t->slip.z;
      if (side_slip < kMinusOne) {
        side_slip = kMinusOne;
      } else if (side_slip > kOne) {
        side_slip = kOne;
      }
      const double rolling_angle = Atan2(g, t->rolling.z, t->rolling.x);
      const double ground_angle = Atan2(g, t->ground.z, t->ground.x);
      wheel.long_slip = long_slip;
      wheel.slip_angle = float(rolling_angle) - float(ground_angle);
      if (t->ground.x < kZero) {
        wheel.long_slip = TimesMinusOne(long_slip);  // Rolling backward.
      }
      wheel.side_slip = side_slip;

      const float long_formula = MagicFormula(g, *At<TireCoefficients>(kLongForce), long_slip);
      const float over_speed = kOne / slip_speed;
      float long_share = over_speed * std::fabs(t->slip.x) * long_formula;
      const float side_formula = MagicFormula(g, *At<TireCoefficients>(kSideForce), side_slip);
      float side_share = over_speed * std::fabs(t->slip.z) * side_formula;
      const float within = kOne / Sqrt(g, MulAdd(side_share, side_share, long_share * long_share));
      if (!(within > kOne)) {
        long_share = within * long_share;
        side_share = within * side_share;
      }
      const float loaded = NegMulSub(wheel.load, kZero, kOne);  // Load factor, effectively 1.
      float long_force = loaded * wheel.force_limit * long_share;
      const float side_force = loaded * wheel.force_limit * side_share;
      const float along = t->ground.x;
      const float long_drag = SurfaceValue(g, sub_820B0448, d, w) * wheel.force_limit;  // SurfaceValue20
      long_force = NegMulSub(long_drag * along, along, long_force);
      const float across = t->ground.z;
      const float drag = SurfaceValue(g, sub_820B0448, d, w) * wheel.force_limit;  // SurfaceValue20
      wheel.long_force = long_force;
      wheel.side_force = NegMulSub(drag * across, across, side_force);
    }
    wheel.long_force_copy = wheel.long_force;
  }
}

}  // namespace

// Vehicle::UpdateTireForces
extern "C" GUEST_FUNC(sub_820B3E18) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B3E18)
  UpdateTireForces(g, Vehicle(ctx));
}

// SinCos: f1 the angle, r4 and r5 where the sine and cosine go (r3 not read).
extern "C" GUEST_FUNC(sub_820B0CF8) {
  SBX_VEHICLE_STEP_FALLBACK(sub_820B0CF8)
  game::RuntimeSinCos(g, ctx.f1.f64, At<f32_be>(ctx.r4.u32), At<f32_be>(ctx.r5.u32));
}
