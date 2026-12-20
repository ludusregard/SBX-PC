// Car physics types: rigid bodies, collision objects, car data, wheels and
// the vehicle's physics part (the first part of a Vehicle).

#pragma once

#include "game/car_spec.h"
#include "game/collision.h"
#include "game/guest_types.h"
#include "game/math.h"

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

// Only the car's (physics part +336) moves; walls and track are fixed.
struct RigidBody {
  uint8_t fixed;  // Doesn't move (walls, the track).
  uint8_t unknown_1[3];
  f32_be mass;
  f32_be inverse_mass;  // 0.0 when fixed.
  u32_be draw_matrix;
  Vector unknown_16;  // The center of mass in the world (w 0.0).
  Vector velocity;
  f32_be unknown_48;  // The speed cap.
  uint8_t unknown_52[12];
  Vector force;  // Summed over a step.
  Vector rotation;  // A quaternion.
  Vector angular_velocity;
  f32_be spin_cap;  // The angular velocity's cap.
  uint8_t unknown_116[12];
  Vector torque;  // Summed over a step.
  Vector unknown_144;  // The velocity's direction.
  Vector unknown_160;  // x speed, y linear damping.
  Vector momentum;
  Vector unknown_192;  // Center of mass offset from the origin, body space.
  Vector position;  // The origin.
  Matrix orientation;  // Its position row is the center of mass.
  Matrix transform;  // Its position row is the origin.
  Vector inertia;  // Diagonal, body space.
  Vector inverse_inertia;
  f32_be angular_damping;
  uint8_t unknown_388[12];
  Vector unknown_400;  // Angular momentum.
  Matrix world_inverse_inertia;
  Vector unknown_480;  // Gravity.
  Vector unknown_496;  // Weight.
  f32_be effective_mass;  // At the last contact point.
  u32_be flags;  // Bit 0 accelerating, bit 1 wheels on the ground.
  uint8_t unknown_520[8];
};
GUEST_SIZE(RigidBody, 528);
GUEST_OFFSET(RigidBody, fixed, 0);
GUEST_OFFSET(RigidBody, mass, 4);
GUEST_OFFSET(RigidBody, inverse_mass, 8);
GUEST_OFFSET(RigidBody, draw_matrix, 12);
GUEST_OFFSET(RigidBody, unknown_16, 16);
GUEST_OFFSET(RigidBody, velocity, 32);
GUEST_OFFSET(RigidBody, unknown_48, 48);
GUEST_OFFSET(RigidBody, force, 64);
GUEST_OFFSET(RigidBody, rotation, 80);
GUEST_OFFSET(RigidBody, angular_velocity, 96);
GUEST_OFFSET(RigidBody, spin_cap, 112);
GUEST_OFFSET(RigidBody, torque, 128);
GUEST_OFFSET(RigidBody, unknown_144, 144);
GUEST_OFFSET(RigidBody, unknown_160, 160);
GUEST_OFFSET(RigidBody, momentum, 176);
GUEST_OFFSET(RigidBody, unknown_192, 192);
GUEST_OFFSET(RigidBody, position, 208);
GUEST_OFFSET(RigidBody, orientation, 224);
GUEST_OFFSET(RigidBody, transform, 288);
GUEST_OFFSET(RigidBody, inertia, 352);
GUEST_OFFSET(RigidBody, inverse_inertia, 368);
GUEST_OFFSET(RigidBody, angular_damping, 384);
GUEST_OFFSET(RigidBody, unknown_400, 400);
GUEST_OFFSET(RigidBody, world_inverse_inertia, 416);
GUEST_OFFSET(RigidBody, unknown_480, 480);
GUEST_OFFSET(RigidBody, unknown_496, 496);
GUEST_OFFSET(RigidBody, effective_mass, 512);
GUEST_OFFSET(RigidBody, flags, 516);

struct CollisionObject {
  u32_be vtable;
  uint8_t unknown_4[12];
  ptr<RigidBody> body;
  ptr<Shape> template_shape;  // A box.
  uint8_t unknown_24[8];
  CollisionShape shape;
  uint8_t unknown_148[12];
  // [0] largest push per axis, [1] torque summed from this step's impulses.
  Vector unknown_160[2];
  u32_be push_count;  // Impulses this step.
  uint8_t unknown_196[12];
  Vector size;  // Per axis, how much a push-out between two objects counts.
  f32_be torque_scale;
  ptr<CollisionObject> next;  // In the world's active or free list.
  ptr<CollisionObject> previous;
  u32_be unknown_236;
  u32_be contacts;         // This step's first contact; Contact::Next for the rest.
  u32_be groups;
  u32_be collides_with;    // Also used by track queries.
  u32_be unknown_252;
  u32_be response_groups;  // Others' groups that get an impulse from it.
  u32_be push_out_groups;  // Others' groups that push it out.
  u32_be unknown_264;      // First pair.
  u32_be unknown_268;      // An owner: objects with the same nonzero one don't pair.
  u32_be unknown_272;  // Either set: its pairs are looked at every step. Set: no queries.
  u32_be unknown_276;
  u32_be friction_from_shape;  // Track friction is the shape's own.
  u32_be keep_placement;  // The update doesn't place its shape; 0 after a move.
  u32_be moved;   // Its pairs are looked at in this step's solve.
  uint8_t unknown_292[12];
  Vector unknown_304;  // This solve pass's push-out.
};
GUEST_SIZE(CollisionObject, 320);
GUEST_OFFSET(CollisionObject, vtable, 0);
GUEST_OFFSET(CollisionObject, body, 16);
GUEST_OFFSET(CollisionObject, template_shape, 20);
GUEST_OFFSET(CollisionObject, shape, 32);
GUEST_OFFSET(CollisionObject, unknown_160, 160);
GUEST_OFFSET(CollisionObject, push_count, 192);
GUEST_OFFSET(CollisionObject, size, 208);
GUEST_OFFSET(CollisionObject, torque_scale, 224);
GUEST_OFFSET(CollisionObject, next, 228);
GUEST_OFFSET(CollisionObject, previous, 232);
GUEST_OFFSET(CollisionObject, unknown_236, 236);
GUEST_OFFSET(CollisionObject, contacts, 240);
GUEST_OFFSET(CollisionObject, groups, 244);
GUEST_OFFSET(CollisionObject, collides_with, 248);
GUEST_OFFSET(CollisionObject, unknown_252, 252);
GUEST_OFFSET(CollisionObject, response_groups, 256);
GUEST_OFFSET(CollisionObject, push_out_groups, 260);
GUEST_OFFSET(CollisionObject, unknown_264, 264);
GUEST_OFFSET(CollisionObject, unknown_268, 268);
GUEST_OFFSET(CollisionObject, unknown_272, 272);
GUEST_OFFSET(CollisionObject, unknown_276, 276);
GUEST_OFFSET(CollisionObject, friction_from_shape, 280);
GUEST_OFFSET(CollisionObject, keep_placement, 284);
GUEST_OFFSET(CollisionObject, moved, 288);
GUEST_OFFSET(CollisionObject, unknown_304, 304);


// --- Car data (filled by Vehicle::SetupFromCar and CarData::FillAxle,
// ConvertUnits, Derive) ---

// Tire +8 to +36 and +44 to +76, as CarData::FillAxle takes them; +40 isn't used.
struct TireNumbers {
  float grip_a;  // +8 and +12: a slip curve's height and width.
  float grip_b;
  float tire_16;
  float tire_20;
  float grip_c;  // +24 and +28: the second curve.
  float grip_d;
  float tire_32;
  float tire_36;
  float radius;  // +44
  float width;
  float mass;
  float tire_56;
  float tire_60;
  float grip_forward;
  float grip_lateral;
  float tire_72;
  float tire_76;
};

// Car data +336 front, +608 rear. Filled in game/vehicle_setup.cpp, read
// by game/vehicle_step.cpp.
struct CarAxle {
  // +96, from CarData::Derive; read by Vehicle::SuspensionSpring.
  struct Suspension {
    f32_be effective_mass;  // Body mass as the wheel's spring feels it.
    f32_be inverse_mass;
    f32_be spring;
    f32_be spring_rate;  // Derive copies `spring` here; the step uses this.
    f32_be damping_bump;  // Travel speed above 0.
    f32_be damping_rebound;  // At 0 or below.
    f32_be travel_limit;  // Past 0.8 of it the spring stiffens.
    f32_be preload;  // Least travel, wheel hanging: at most 0.0, at least -(load / spring).
    f32_be load;     // Axle's share of the weight.
    f32_be anti_roll;
  };

  Vector position;  // Mount, from the body's center.
  // Slip curves, also read by SteerRecord::Fill's self-aligning curve.
  f32_be grip_a_scale;  // 2 / grip_b x grip_a, and grip_a / grip_b squared.
  f32_be grip_a_curve;
  f32_be tire_16;
  f32_be grip_b;
  f32_be grip_c_scale;  // The same for the second curve.
  f32_be grip_c_curve;
  f32_be tire_32;
  f32_be grip_d;
  f32_be camber_change;  // Per unit of travel.
  f32_be radius;  // Wheel.
  f32_be inverse_radius;
  f32_be width;  // Tire.
  f32_be wheel_mass;
  uint8_t unknown_68[12];
  Vector point;  // Contact point at rest.
  Suspension suspension;
  f32_be ride_offset;  // Axle height less the car data's center of mass y.
  f32_be tire_72;  // Tire +72 and +76.
  f32_be tire_76;
  f32_be grip_factor;
  f32_be unknown_152;
  f32_be unknown_156;
  f32_be unknown_160;
  f32_be unknown_164;
  uint8_t unknown_168[12];
  f32_be wear_rate;  // Per load and slip; tire +56.
  f32_be wear_grip_loss;  // At full wear; tire +60.
  f32_be grip_forward;  // The step blends these by the vehicle's grip_blend.
  f32_be grip_lateral;
  uint8_t unknown_196[4];
  f32_be wheel_inertia;
  f32_be camber;  // Degrees in the spec, radians once converted.
  f32_be camber_angle;
  f32_be toe;
  f32_be center_distance;  // Along x from the center of mass.
  f32_be weight;  // Axle's share of the weight.
  uint8_t unknown_224[8];
  f32_be weight_share;
  uint8_t unknown_236[4];
  f32_be effective_masses[3];  // Body mass at the axle, per axis.
  uint8_t unknown_252[4];
  f32_be height;
  // Limited-slip differential; read by UpdateDrivenAxle.
  f32_be lock_on_throttle;
  f32_be lock_off_throttle;
  f32_be lock_preload;
};
GUEST_SIZE(CarAxle, 272);
GUEST_OFFSET(CarAxle, grip_a_scale, 16);
GUEST_OFFSET(CarAxle, camber_change, 48);
GUEST_OFFSET(CarAxle, radius, 52);
GUEST_OFFSET(CarAxle, wheel_mass, 64);
GUEST_OFFSET(CarAxle, point, 80);
GUEST_OFFSET(CarAxle, suspension, 96);
GUEST_OFFSET(CarAxle, ride_offset, 136);
GUEST_OFFSET(CarAxle, tire_72, 140);
GUEST_OFFSET(CarAxle, grip_factor, 148);
GUEST_OFFSET(CarAxle, unknown_152, 152);
GUEST_OFFSET(CarAxle, wear_rate, 180);
GUEST_OFFSET(CarAxle, wheel_inertia, 200);
GUEST_OFFSET(CarAxle, camber, 204);
GUEST_OFFSET(CarAxle, toe, 212);
GUEST_OFFSET(CarAxle, center_distance, 216);
GUEST_OFFSET(CarAxle, weight_share, 232);
GUEST_OFFSET(CarAxle, effective_masses, 240);
GUEST_OFFSET(CarAxle, height, 256);
GUEST_OFFSET(CarAxle, lock_on_throttle, 260);
GUEST_OFFSET(CarAxle, lock_preload, 268);
static_assert(offsetof(CarAxle::Suspension, preload) == 28);

// Car data +880: FL, FR, RL, RR. Left ones are the right ones mirrored in z.
struct CarWheelSetup {
  Vector axle_position;
  Vector point;
  f32_be offset;  // Across: tire width less the camber's lean.
  f32_be camber_sin;
  f32_be camber_cos;
  uint8_t unknown_44[4];
  Vector camber_rotation;  // A quaternion about the forward axis.
  uint8_t unknown_64[32];
};
GUEST_SIZE(CarWheelSetup, 96);
GUEST_OFFSET(CarWheelSetup, offset, 32);
GUEST_OFFSET(CarWheelSetup, camber_rotation, 48);

// Filled from the car spec by Vehicle::SetupFromCar. The unions keep the
// older names (unknown_*, axles, drivetrain) for the files that use them.
struct CarData {
  union {
    Vector unknown_0;
    struct {
      f32_be mass;  // Without the wheels.
      f32_be wheelbase;
      f32_be front_track;
      f32_be rear_track;
    };
  };
  union {
    uint8_t unknown_16[16];
    Vector roll_axis;  // Probably; from CarData::Derive, w from the spec.
  };
  union {
    Vector unknown_32[6];
    struct {
      Vector inertia_factors;
      Vector dimensions;  // Length, height, width.
      Vector inertia;  // Per axis.
      Vector center_of_mass_offset;
      Vector center_of_mass;  // From the body's center.
      Vector wheels_center;  // Mean of the wheel points plus the offset.
    };
  };
  f32_be handbrake_rate;  // Per second.
  union {
    f32_be unknown_132[2];
    struct {
      f32_be front_brake;
      f32_be rear_brake;
    };
  };
  union {
    uint8_t unknown_140[40];
    struct {
      f32_be front_abs_threshold;
      f32_be rear_abs_threshold;
      f32_be unknown_148;
      f32_be unknown_152;
      f32_be front_brake_fade;
      f32_be rear_brake_fade;
      f32_be brake_heat_limit;
      f32_be brake_heat_start;
      u32_be drive_type;  // 0 front, 1 rear, 2 and up all four.
      u32_be axle_table_index;  // kAxleTables
    };
  };
  union {
    f32_be unknown_180;
    f32_be front_torque_share;
  };
  union {
    uint8_t unknown_184[80];
    struct {
      f32_be axle_table_184;  // From kAxleTables.
      f32_be axle_table_188;
      f32_be axle_table_192[16];
      f32_be axle_table_256;
      f32_be axle_table_260;
    };
  };
  union {
    f32_be unknown_264[2];
    struct {
      f32_be front_brake_strength;
      f32_be rear_brake_strength;
    };
  };
  union {
    uint8_t unknown_272[4];
    f32_be handbrake_brake;
  };
  f32_be unknown_276[8];
  union {
    uint8_t unknown_308[8];
    struct {
      f32_be unknown_308_value;
      f32_be brake_split;  // 0.5 once the settings are applied.
    };
  };
  union {
    f32_be unknown_316;
    f32_be steering_rate;
  };
  union {
    f32_be unknown_320;
    f32_be steering_return_rate;
  };
  union {
    f32_be unknown_324;
    f32_be max_steering_angle;
  };
  union {
    f32_be unknown_328;
    f32_be steering_speed;
  };
  f32_be unknown_332;
  CarAxle axles[2];  // Front, rear.
  union {
    f32_be unknown_880[96];
    CarWheelSetup wheel_setups[4];
  };
  f32_be reverse_throttle_rate;
  union {
    f32_be drivetrain[109];  // Includes the gearbox (Vehicle::SetGearValues).
    struct {
      u32_be gear_count;
      f32_be max_rpm;
      f32_be unknown_1276;
      f32_be rev_limit;
      f32_be rev_limit_normalized;
      f32_be displacement;
      f32_be torque_curve[32];
      f32_be torque;
      f32_be peak_torque;
      f32_be gear_ratios[9];  // Reverse first.
      f32_be gear_table_1464[9];
      f32_be gear_table_1500[9];
      f32_be final_drive;
      f32_be unknown_1540;
      f32_be unknown_1544;
      f32_be engine_inertia;
      f32_be torque_factor;
      f32_be engine_braking;
      f32_be engine_inertia_2;
      f32_be gear_ratios_copy[9];
      f32_be final_drive_copy;
      uint8_t turbo;
      uint8_t blow_off;
      uint8_t unknown_1606[2];
      f32_be unknown_1608;
      f32_be boost_torque_loss;
      f32_be boost_gain;
      f32_be max_boost;
      f32_be boost_1624;
      f32_be idle_rpm;
      f32_be shift_times[9];
      f32_be shift_rates[9];
    };
  };
  union {
    Vector unknown_1704;
    struct {
      f32_be aero_1704;
      f32_be aero_1708;
      f32_be front_lift;
      f32_be rear_lift;
    };
  };
  union {
    struct {
      f32_be unknown_1720[3];
      uint8_t unknown_1732[4];
      f32_be unknown_1736[3];
      f32_be unknown_1748;
      uint8_t unknown_1752[4];
      f32_be unknown_1756;
    };
    struct {
      f32_be front_spring;
      f32_be front_damping_bump;
      f32_be front_damping_rebound;
      f32_be front_anti_roll;
      f32_be front_height;
      f32_be rear_spring;
      f32_be rear_damping_bump;
      f32_be rear_damping_rebound;
      f32_be rear_anti_roll;
      f32_be rear_height;
    };
  };
  Vector unknown_1760;
  Vector unknown_1776;
  union {
    f32_be unknown_1792[2];
    struct {
      f32_be box_1792;
      f32_be box_1796;
    };
  };
  union {
    uint8_t unknown_1800[8];
    struct {
      f32_be drag_front;  // Aero part factors x frontal and side areas.
      f32_be drag_side;
    };
  };
  union {
    f32_be unknown_1808[3];
    struct {
      f32_be aero_1808;
      f32_be downforce_front;
      f32_be downforce_rear;
    };
  };
  union {
    uint8_t unknown_1820[36];
    struct {
      // Tire force lift on the body at the wheels.
      f32_be load_transfer_front;
      f32_be load_transfer_rear_braking;
      f32_be load_transfer_rear;
      f32_be unknown_1832;
      f32_be front_mass_share;
      f32_be rear_mass_share;
      uint8_t unknown_1844[12];
    };
  };
};
GUEST_SIZE(CarData, 1856);
GUEST_OFFSET(CarData, roll_axis, 16);
GUEST_OFFSET(CarData, center_of_mass, 96);
GUEST_OFFSET(CarData, handbrake_rate, 128);
GUEST_OFFSET(CarData, front_abs_threshold, 140);
GUEST_OFFSET(CarData, drive_type, 172);
GUEST_OFFSET(CarData, axle_table_index, 176);
GUEST_OFFSET(CarData, axle_table_184, 184);
GUEST_OFFSET(CarData, front_brake_strength, 264);
GUEST_OFFSET(CarData, brake_split, 312);
GUEST_OFFSET(CarData, steering_rate, 316);
GUEST_OFFSET(CarData, axles, 336);
GUEST_OFFSET(CarData, wheel_setups, 880);
GUEST_OFFSET(CarData, reverse_throttle_rate, 1264);
GUEST_OFFSET(CarData, drivetrain, 1268);
GUEST_OFFSET(CarData, torque_curve, 1292);
GUEST_OFFSET(CarData, torque, 1420);
GUEST_OFFSET(CarData, gear_ratios, 1428);
GUEST_OFFSET(CarData, final_drive, 1536);
GUEST_OFFSET(CarData, engine_inertia, 1548);
GUEST_OFFSET(CarData, gear_ratios_copy, 1564);
GUEST_OFFSET(CarData, turbo, 1604);
GUEST_OFFSET(CarData, unknown_1608, 1608);
GUEST_OFFSET(CarData, idle_rpm, 1628);
GUEST_OFFSET(CarData, shift_times, 1632);
GUEST_OFFSET(CarData, shift_rates, 1668);
GUEST_OFFSET(CarData, front_lift, 1712);
GUEST_OFFSET(CarData, front_spring, 1720);
GUEST_OFFSET(CarData, front_height, 1736);
GUEST_OFFSET(CarData, rear_height, 1756);
GUEST_OFFSET(CarData, unknown_1760, 1760);
GUEST_OFFSET(CarData, box_1792, 1792);
GUEST_OFFSET(CarData, drag_front, 1800);
GUEST_OFFSET(CarData, load_transfer_front, 1820);
GUEST_OFFSET(CarData, front_mass_share, 1836);

// Vehicle +416, 368 bytes each.
struct Wheel {
  f32_be travel;  // Suspension.
  f32_be travel_speed;
  f32_be suspension_force;
  f32_be travel_previous;
  uint8_t unknown_16;
  uint8_t on_ground;
  uint8_t unknown_18[2];
  u32_be ground_handle;  // Ground probe's track position, kept for its next call.
  f32_be lateral_offset;
  f32_be angle;  // 0 to 2 pi.
  f32_be camber;
  f32_be toe;
  uint8_t unknown_40[8];  // Not copied by Wheel::Copy.
  Vector rotation;  // Camber quaternion.
  Vector mount_point;  // In the world, with no travel.
  Vector position;  // In the world, with the travel.
  f32_be ground_distance;  // Below the mount, plus the surface's offset.
  f32_be unknown_100[3];  // Not copied by Wheel::Copy.
  Vector ground_normal;
  Vector side_axis;
  Vector forward_axis;
  Vector contact_point;
  u32_be surface;  // Road kind.
  f32_be unknown_180;
  f32_be surface_value_12;  // Surface record +12, +16, +20.
  f32_be surface_value_16;
  f32_be unknown_192;
  f32_be surface_value_20;
  f32_be brake;  // After ABS.
  u32_be abs_count;  // Steps ABS released the brake.
  f32_be unknown_208;
  f32_be brake_force;
  f32_be brake_share;  // Of the brake torque.
  f32_be brake_heat;
  f32_be unknown_224[3];
  f32_be grip;
  uint8_t unknown_240[4];
  f32_be unknown_244;
  f32_be spin;  // Radians a second.
  f32_be spin_momentum;  // Spin times the axle's inertia.
  f32_be unknown_256;
  f32_be slip_angle;
  f32_be side_slip;
  f32_be long_slip;  // Along the wheel, -1 to 1.
  f32_be unknown_272[2];
  f32_be load;
  f32_be long_impulse;  // Tire forces over the step, summed by substep.
  f32_be side_impulse;
  f32_be wear;  // 0 new, 1 worn out.
  f32_be unknown_296;
  f32_be brake_torque;
  f32_be side_force;
  f32_be long_force;
  f32_be unknown_312;
  f32_be force_limit;
  f32_be forward_speed;  // Ground speed along the wheel, and the last step's.
  f32_be forward_speed_previous;
  f32_be side_speed;
  f32_be long_force_copy;
  Vector contact_velocity;  // Body velocity at the contact point.
  f32_be reaction_torque;  // Tire and brake torque back on the axle.
  f32_be slip_speed;
  f32_be unknown_360[2];  // Not copied by Wheel::Copy.
};
GUEST_SIZE(Wheel, 368);
GUEST_OFFSET(Wheel, on_ground, 17);
GUEST_OFFSET(Wheel, ground_handle, 20);
GUEST_OFFSET(Wheel, angle, 28);
GUEST_OFFSET(Wheel, rotation, 48);
GUEST_OFFSET(Wheel, mount_point, 64);
GUEST_OFFSET(Wheel, position, 80);
GUEST_OFFSET(Wheel, ground_distance, 96);
GUEST_OFFSET(Wheel, ground_normal, 112);
GUEST_OFFSET(Wheel, contact_point, 160);
GUEST_OFFSET(Wheel, surface, 176);
GUEST_OFFSET(Wheel, surface_value_12, 184);
GUEST_OFFSET(Wheel, surface_value_16, 188);
GUEST_OFFSET(Wheel, surface_value_20, 196);
GUEST_OFFSET(Wheel, brake, 200);
GUEST_OFFSET(Wheel, brake_heat, 220);
GUEST_OFFSET(Wheel, grip, 236);
GUEST_OFFSET(Wheel, spin, 248);
GUEST_OFFSET(Wheel, slip_angle, 260);
GUEST_OFFSET(Wheel, load, 280);
GUEST_OFFSET(Wheel, wear, 292);
GUEST_OFFSET(Wheel, brake_torque, 300);
GUEST_OFFSET(Wheel, long_force, 308);
GUEST_OFFSET(Wheel, force_limit, 316);
GUEST_OFFSET(Wheel, contact_velocity, 336);
GUEST_OFFSET(Wheel, reaction_torque, 352);
GUEST_OFFSET(Wheel, slip_speed, 356);

// Vehicle +1888 front, +2016 rear.
struct VehicleAxle {
  Vector mounts_midpoint;
  Vector contacts_midpoint;
  Vector unknown_32;
  Vector side_axis;
  Vector forward_axis;
  Vector velocity;  // Body velocity at the contacts' midpoint.
  f32_be grip;
  f32_be torque_share;  // Of the engine's (four-wheel drive).
  f32_be track;
  f32_be inertia;  // Both wheels'.
  f32_be abs_threshold;  // ABS releases a brake past 1 less this.
  u32_be locked;  // Differential, this step.
  uint8_t unknown_120[8];
};
GUEST_SIZE(VehicleAxle, 128);
GUEST_OFFSET(VehicleAxle, contacts_midpoint, 16);
GUEST_OFFSET(VehicleAxle, velocity, 80);
GUEST_OFFSET(VehicleAxle, grip, 96);
GUEST_OFFSET(VehicleAxle, inertia, 108);
GUEST_OFFSET(VehicleAxle, locked, 116);

// Steering self-aligning curve, vehicle +2984 (SteerRecord::Fill and Curve).
struct SteerRecord {
  u32_be tire_numbers;  // Guest addresses of front axle +16 and +32.
  u32_be tire_numbers_32;
  f32_be load;
  f32_be scaled_load;
  f32_be peak_force;
  f32_be stiffness;
  f32_be ratio_a;
  f32_be ratio_b;
  f32_be ratio_c;
};
GUEST_SIZE(SteerRecord, 36);

// The first 3376 bytes of a Vehicle (game/vehicle.h).
struct VehicleDynamics {
  Vector body_rows[3];
  f32_be speed;  // m/s
  f32_be total_mass;  // Body and wheels.
  uint8_t unknown_56[8];
  Vector angular_velocity;
  f32_be unknown_80;
  f32_be unknown_84;
  f32_be roll;
  f32_be slip_term;
  union {
    Vector unknown_96[3];
    struct {
      Vector ground_up;  // Ground frame from Vehicle::ProbeGround.
      Vector ground_forward;
      Vector ground_side;
    };
  };
  Matrix ground_matrix;  // +96 to +128 as a matrix.
  Matrix body_matrix;
  ptr<CarData> car_data;
  uint8_t steering_by_speed;  // The steering limit narrows with speed.
  uint8_t unknown_277[3];
  union {
    f32_be inputs[14];  // Cleared as one by Vehicle::Reset.
    struct {
    f32_be steering_input;  // -1.0 to 1.0.
    f32_be throttle;  // 0.0 to 1.0.
    f32_be reverse_throttle;
    f32_be brake;
    f32_be handbrake;
    f32_be unknown_300;
    f32_be steering;  // Angle, from Vehicle::UpdateSteering.
    f32_be wheel_steering[2];  // Left, right; the inner one turns more.
    f32_be steering_low;  // This step's limits; counter-steer widens them.
    f32_be steering_high;
    f32_be steering_smoothed;  // Eased toward the angle within the car's limit.
    f32_be steering_previous;
    f32_be unknown_332;
    };
  };
  ptr<RigidBody> body;
  ptr<CollisionObject> collision_object;
  u32_be other_object;  // Has a virtual destructor; not worked out.
  u32_be wheels_down;  // Read by the track's collision tick.
  union {
    Vector unknown_352[3];
    struct {
      Vector unknown_352_0;
      Vector ground_forces;  // Wheel forces in the ground frame.
      Vector ground_velocity;  // x forward, z sideways.
    };
  };
  Vector unknown_400;
  Wheel wheels[4];
  union {
    struct {
      Vector unknown_1888[6];
      uint8_t unknown_1984[32];
      Vector unknown_2016[6];
      uint8_t unknown_2112[32];
    };
    VehicleAxle axles[2];  // Front and rear.
  };
  ptr<VehicleAxle> wheel_axles[4];
  ptr<CarAxle> wheel_axle_data[4];
  u32_be wheels_by_load[4];
  f32_be driven_axle_spin;
  f32_be engine_spin;
  f32_be engine_spin_previous;
  f32_be unknown_2204;
  f32_be engine_momentum;
  f32_be unknown_2212;
  f32_be unknown_2216;
  f32_be unknown_2220;
  f32_be unknown_2224;  // Smoothed rpm for the tachometer.
  f32_be rpm;  // Normalized between the car data's idle and limit.
  f32_be unknown_2232;
  f32_be drive_torque;  // At the gearbox; negated in reverse.
  f32_be engine_torque;
  f32_be rev_limiter;  // Cut time left.
  uint8_t rev_limited;
  uint8_t automatic;
  uint8_t unknown_2250[2];
  i32_be gear;  // -1 reverse, 0 neutral.
  i32_be gear_previous;  // Before the last shift.
  union {
    u32_be unknown_2260;
    f32_be shift_2260;  // Cleared on each shift (Vehicle::UpdateGearbox; not worked out).
  };
  f32_be clutch;  // 1.0 in.
  f32_be shift_timer;
  union {
    u32_be unknown_2272;
    f32_be shift_2272;  // 0.2 on a change up or down (not worked out).
  };
  union {
    uint8_t unknown_2276[4];
    struct {
      uint8_t pulling_away;  // Gentle shift from neutral; the clutch comes in faster.
      uint8_t launching;     // Shift from neutral with revs past half the limit.
      uint8_t unknown_2278[2];
    };
  };
  uint8_t unknown_2280;
  uint8_t shifted;  // This step.
  uint8_t shifted_copy;  // Set and cleared with it.
  uint8_t unknown_2283;
  uint8_t shift_up_request;
  uint8_t shift_down_request;
  uint8_t unknown_2286;
  uint8_t unknown_2287;
  f32_be cvt_ratio;  // With one gear, its ratio.
  f32_be unknown_2292;  // From the torque curve's peak.
  f32_be peak_torque_rpm;  // Probably.
  f32_be unknown_2300;
  f32_be gear_value_2304;
  f32_be gear_value_2308;
  f32_be unknown_2312;
  uint8_t unknown_2316[4];
  f32_be unknown_2320;
  f32_be unknown_2324;
  f32_be engine_inertia;
  f32_be driven_wheel_radius;
  f32_be driven_wheel_inertia;
  f32_be engine_shake;  // Phase; a push at 1.0.
  i32_be engine_shake_count;
  f32_be direction;  // -1.0 in reverse, else 1.0.
  f32_be step_length;  // Seconds; step_rate is 1 over it.
  f32_be step_rate;
  f32_be unknown_2360;
  f32_be substep_length;
  u32_be step_iterations;  // Substeps per step.
  u32_be flags;
  u32_be drive_type;  // From the car data; 2 to 5 are four-wheel drive modes.
  uint8_t unknown_2380[3];
  uint8_t unknown_2383;
  uint8_t unknown_2384;
  uint8_t unknown_2385;
  uint8_t abs;  // The car has ABS.
  uint8_t unknown_2387;
  f32_be unknown_2388;
  i32_be traction_counter;  // 0 to 30 steps.
  union {
    f32_be unknown_2396;
    f32_be traction_limit;  // Slip limit.
  };
  uint8_t traction_active;  // Cut the throttle this step.
  uint8_t abs_active;
  uint8_t unknown_2402[2];
  f32_be drag_scale;
  f32_be grip_scale;
  f32_be torque_scale;
  f32_be nitrous_factor;
  f32_be nitrous_left;
  uint8_t nitrous_on;
  uint8_t unknown_2425[3];
  f32_be oil_factor;  // Scales engine torque.
  f32_be brake_efficiency;
  f32_be wear_scale;
  f32_be speed_squared;
  uint8_t unknown_2444;
  uint8_t unknown_2445;
  uint8_t unknown_2446[2];
  f32_be unknown_2448;
  f32_be unknown_2452;
  uint8_t in_step;  // Set by Vehicle::PhysicsStep.
  uint8_t unknown_2457[7];
  Vector body_force;  // This step's.
  Vector body_torque;
  u32_be tire_wear_mode;  // 0 off, 1 and 2 gentler than 3.
  f32_be backfire_charge;
  uint8_t backfire;  // This step.
  uint8_t unknown_2505[3];
  f32_be backfire_strength;
  uint8_t backfire_on;  // The car's engine can backfire.
  uint8_t unknown_2513[3];
  f32_be throttle_used;  // After the rev limiter and clutch.
  f32_be throttle_used_previous;
  i32_be unknown_2524;  // Scales the backfire (6 by default).
  union {
    Vector unknown_2528[6];
    struct {
      Vector unknown_axis;
      Vector wheel_forces[4];  // Summed over the step, in the world.
      Vector body_forces;
    };
  };
  uint8_t unknown_2624;
  uint8_t no_wear_grip;  // Wear doesn't cost grip.
  uint8_t unknown_2626[2];
  f32_be grip_blend;  // Between the tires' two grips.
  f32_be shift_up_speeds[8];
  uint8_t has_surfaces;
  uint8_t unknown_2665[3];
  u32_be front_surfaces[32];  // Surface records by kind.
  u32_be rear_surfaces[32];
  f32_be unknown_2924;
  uint8_t at_rest;  // Vehicle::UpdateAtRest
  uint8_t unknown_2929[3];
  f32_be unknown_2932;
  f32_be front_load_split;
  f32_be rear_load_split;
  f32_be boost;  // Turbo; 1.0 at none.
  uint8_t wastegate_open;
  uint8_t unknown_2949[3];
  f32_be wastegate;
  f32_be turbo_torque_factor;  // Scales engine torque (Vehicle::EngineTorque).
  uint8_t blow_off;  // The blow-off valve vented boost this step.
  uint8_t unknown_2961[3];
  f32_be front_downforce;
  f32_be rear_downforce;
  f32_be front_downforce_share;
  f32_be rear_downforce_share;
  u32_be route_position;  // Vehicle::LinkTrackPositions
  SteerRecord steer_record;
  uint8_t unknown_3020[84];
  union {
    f32_be steering_state[6];  // Cleared as one by Vehicle::Reset.
    struct {
      f32_be steering_feedback;  // Vehicle::SetSteering
      f32_be yaw_rate;  // About the ground's up (Vehicle::ProbeGround).
      f32_be steering_yaw_rate;  // What the steering asks for at this speed.
      f32_be unknown_3116[3];
    };
  };
  union {
    uint8_t unknown_3128;
    uint8_t airborne_center;  // Using the in-air center of mass; no wheel down.
  };
  uint8_t unknown_3129[3];
  u32_be unknown_3132[5];
  u32_be step_count;
  uint8_t unknown_3156[12];
  Vector axes_3168[4];
  f32_be brake_fade;  // 0 to 100.
  f32_be brake_fade_copy;
  uint8_t backfire_latch;
  uint8_t tipped;
  uint8_t unknown_3242[6];
  Matrix matrix_3248;
  Matrix matrix_3312;  // Draw matrix: matrix_3248 about the body's position.
};
GUEST_SIZE(VehicleDynamics, 3376);
GUEST_OFFSET(VehicleDynamics, speed, 48);
GUEST_OFFSET(VehicleDynamics, ground_up, 96);
GUEST_OFFSET(VehicleDynamics, ground_matrix, 144);
GUEST_OFFSET(VehicleDynamics, drive_type, 2376);
GUEST_OFFSET(VehicleDynamics, grip_scale, 2408);
GUEST_OFFSET(VehicleDynamics, car_data, 272);
GUEST_OFFSET(VehicleDynamics, steering_input, 280);
GUEST_OFFSET(VehicleDynamics, throttle, 284);
GUEST_OFFSET(VehicleDynamics, reverse_throttle, 288);
GUEST_OFFSET(VehicleDynamics, brake, 292);
GUEST_OFFSET(VehicleDynamics, handbrake, 296);
GUEST_OFFSET(VehicleDynamics, steering, 304);
GUEST_OFFSET(VehicleDynamics, body, 336);
GUEST_OFFSET(VehicleDynamics, collision_object, 340);
GUEST_OFFSET(VehicleDynamics, wheels_down, 348);
GUEST_OFFSET(VehicleDynamics, other_object, 344);
GUEST_OFFSET(VehicleDynamics, ground_velocity, 384);
GUEST_OFFSET(VehicleDynamics, unknown_400, 400);
GUEST_OFFSET(VehicleDynamics, engine_shake, 2340);
GUEST_OFFSET(VehicleDynamics, wheels, 416);
GUEST_OFFSET(VehicleDynamics, axles, 1888);
GUEST_OFFSET(VehicleDynamics, unknown_2016, 2016);
GUEST_OFFSET(VehicleDynamics, wheel_axles, 2144);
GUEST_OFFSET(VehicleDynamics, wheel_axle_data, 2160);
GUEST_OFFSET(VehicleDynamics, wheels_by_load, 2176);
GUEST_OFFSET(VehicleDynamics, driven_axle_spin, 2192);
GUEST_OFFSET(VehicleDynamics, unknown_2224, 2224);
GUEST_OFFSET(VehicleDynamics, rpm, 2228);
GUEST_OFFSET(VehicleDynamics, drive_torque, 2236);
GUEST_OFFSET(VehicleDynamics, rev_limiter, 2244);
GUEST_OFFSET(VehicleDynamics, gear, 2252);
GUEST_OFFSET(VehicleDynamics, clutch, 2264);
GUEST_OFFSET(VehicleDynamics, gear_value_2304, 2304);
GUEST_OFFSET(VehicleDynamics, gear_value_2308, 2308);
GUEST_OFFSET(VehicleDynamics, driven_wheel_inertia, 2336);
GUEST_OFFSET(VehicleDynamics, step_length, 2352);
GUEST_OFFSET(VehicleDynamics, step_rate, 2356);
GUEST_OFFSET(VehicleDynamics, substep_length, 2364);
GUEST_OFFSET(VehicleDynamics, step_iterations, 2368);
GUEST_OFFSET(VehicleDynamics, abs, 2386);
GUEST_OFFSET(VehicleDynamics, unknown_2388, 2388);
GUEST_OFFSET(VehicleDynamics, traction_limit, 2396);
GUEST_OFFSET(VehicleDynamics, abs_active, 2401);
GUEST_OFFSET(VehicleDynamics, torque_scale, 2412);
GUEST_OFFSET(VehicleDynamics, nitrous_on, 2424);
GUEST_OFFSET(VehicleDynamics, brake_efficiency, 2432);
GUEST_OFFSET(VehicleDynamics, in_step, 2456);
GUEST_OFFSET(VehicleDynamics, body_force, 2464);
GUEST_OFFSET(VehicleDynamics, throttle_used, 2516);
GUEST_OFFSET(VehicleDynamics, wheel_forces, 2544);
GUEST_OFFSET(VehicleDynamics, body_forces, 2608);
GUEST_OFFSET(VehicleDynamics, has_surfaces, 2664);
GUEST_OFFSET(VehicleDynamics, front_surfaces, 2668);
GUEST_OFFSET(VehicleDynamics, rear_surfaces, 2796);
GUEST_OFFSET(VehicleDynamics, at_rest, 2928);
GUEST_OFFSET(VehicleDynamics, boost, 2944);
GUEST_OFFSET(VehicleDynamics, turbo_torque_factor, 2956);
GUEST_OFFSET(VehicleDynamics, steer_record, 2984);
GUEST_OFFSET(VehicleDynamics, step_count, 3152);
GUEST_OFFSET(VehicleDynamics, shifted, 2281);
GUEST_OFFSET(VehicleDynamics, direction, 2348);
GUEST_OFFSET(VehicleDynamics, unknown_2383, 2383);
GUEST_OFFSET(VehicleDynamics, wear_scale, 2436);
GUEST_OFFSET(VehicleDynamics, tire_wear_mode, 2496);
GUEST_OFFSET(VehicleDynamics, backfire_on, 2512);
GUEST_OFFSET(VehicleDynamics, unknown_2524, 2524);
GUEST_OFFSET(VehicleDynamics, grip_blend, 2628);
GUEST_OFFSET(VehicleDynamics, steering_feedback, 3104);
GUEST_OFFSET(VehicleDynamics, brake_fade, 3232);
GUEST_OFFSET(VehicleDynamics, tipped, 3241);
GUEST_OFFSET(VehicleDynamics, axes_3168, 3168);
GUEST_OFFSET(VehicleDynamics, wheel_steering, 308);
GUEST_OFFSET(VehicleDynamics, steering_previous, 328);
GUEST_OFFSET(VehicleDynamics, shift_2260, 2260);
GUEST_OFFSET(VehicleDynamics, shift_2272, 2272);
GUEST_OFFSET(VehicleDynamics, pulling_away, 2276);
GUEST_OFFSET(VehicleDynamics, shifted_copy, 2282);
GUEST_OFFSET(VehicleDynamics, yaw_rate, 3108);
GUEST_OFFSET(VehicleDynamics, steering_yaw_rate, 3112);
GUEST_OFFSET(VehicleDynamics, airborne_center, 3128);


// The game keeps this Vector at zero.
constexpr uint32_t kZeroVector = 0x82955D00;

// Four values (A to D) for each of three surface kinds (bits 0x01000000,
// 0x02000000, 0x04000000) and a default.
struct CollisionSurfaces {
  f32_be slots[16];
};
constexpr uint32_t kCollisionSurfaces = 0x826B2AD0;
constexpr uint32_t kCollisionSurfacesOwner = 0x826B2B10;

// --- Set-up records ---

// CarData::axle_table_index picks one of six from kAxleTables.
struct AxleNumbers {
  uint8_t unknown_0[4];
  f32_be value_4;
  f32_be value_8;
  f32_be values_12[16];
  f32_be value_76;
  f32_be value_80;
  uint8_t unknown_84[4];
};
GUEST_SIZE(AxleNumbers, 88);
GUEST_OFFSET(AxleNumbers, values_12, 12);
GUEST_OFFSET(AxleNumbers, value_80, 80);

// --- Collision world (game/rigid_body.cpp, game/collision_world.cpp) ---

struct CollisionHit;  // game/track_collision.h

struct CollisionWorld {
  u32_be buffer;  // Caller memory for the blocks; 0 in play.
  f32_be step;    // 1/30 s.
  u32_be callback;
  u32_be object_count;
  ptr<CollisionObject> objects;  // new[] block; count 16 bytes before.
  ptr<CollisionObject> active;
  ptr<CollisionObject> free;
  u32_be active_count;
  u32_be pair_capacity;  // Never checked.
  ptr<CollisionPair> pairs;
  u32_be pair_count;
  u32_be contact_capacity;
  ptr<Contact> contacts;
  u32_be contacts_used;
  u32_be updating;  // 1 during CollisionWorld::Update.
  u32_be query_capacity;  // Hits per query.
  ptr<CollisionHit> hits;  // Twice the capacity: raw hits,
  ptr<CollisionHit> merged_hits;  // then merged ones in the second half.
};
GUEST_SIZE(CollisionWorld, 72);
constexpr uint32_t kCollisionWorld = 0x826B2A68;  // Holds the world's address.
GUEST_OFFSET(CollisionWorld, step, 4);
GUEST_OFFSET(CollisionWorld, callback, 8);
GUEST_OFFSET(CollisionWorld, object_count, 12);
GUEST_OFFSET(CollisionWorld, objects, 16);
GUEST_OFFSET(CollisionWorld, active, 20);
GUEST_OFFSET(CollisionWorld, free, 24);
GUEST_OFFSET(CollisionWorld, active_count, 28);
GUEST_OFFSET(CollisionWorld, pair_capacity, 32);
GUEST_OFFSET(CollisionWorld, pairs, 36);
GUEST_OFFSET(CollisionWorld, pair_count, 40);
GUEST_OFFSET(CollisionWorld, contact_capacity, 44);
GUEST_OFFSET(CollisionWorld, contacts, 48);
GUEST_OFFSET(CollisionWorld, contacts_used, 52);
GUEST_OFFSET(CollisionWorld, updating, 56);
GUEST_OFFSET(CollisionWorld, query_capacity, 60);
GUEST_OFFSET(CollisionWorld, hits, 64);
GUEST_OFFSET(CollisionWorld, merged_hits, 68);

void RigidBodyReset(guest::Guest& g, RigidBody* body);
void RigidBodySetPosition(guest::Guest& g, RigidBody* body, const Vector* position);
void RigidBodySetAngularVelocity(guest::Guest& g, RigidBody* body, const Vector* angular_velocity);
void RigidBodyUpdateOrigin(guest::Guest& g, RigidBody* body);
void RigidBodyUpdateOrientation(guest::Guest& g, RigidBody* body);
void RigidBodyUpdateVelocity(guest::Guest& g, RigidBody* body);
void RigidBodyUpdateAngularVelocity(guest::Guest& g, RigidBody* body);
void RigidBodyEffectiveMassAt(guest::Guest& g, RigidBody* body, f32_be out[3], const Vector* point);
float RigidBodyContactImpulse(guest::Guest& g, RigidBody* body, const Vector* point,
                              const Vector* normal);
const Vector* RigidBodyFrictionImpulse(guest::Guest& g, Vector* out, RigidBody* body,
                                       const Vector* point, const Vector* normal, double friction,
                                       double normal_impulse);
float RigidBodyContactImpulseWith(guest::Guest& g, RigidBody* a, const Vector* point,
                                  const Vector* normal, RigidBody* b);
void RigidBodyApplyImpulses(guest::Guest& g, RigidBody* body, double step);
void RigidBodyIntegrate(guest::Guest& g, RigidBody* body, double dt);

void CollisionObjectInit(guest::Guest& g, CollisionObject* object, RigidBody* body, Shape* shape,
                         uint32_t groups, uint32_t memory);
void CollisionObjectResetTransform(guest::Guest& g, CollisionObject* object);
void CollisionObjectTranslate(guest::Guest& g, CollisionObject* object, const Vector* offset);
Contact* CollisionObjectAddContact(guest::Guest& g, CollisionObject* object);
void CollisionObjectAccumulateForce(guest::Guest& g, CollisionObject* object, const Vector* point,
                                    const Vector* force);
uint32_t CollisionRecordsMerge(guest::Guest& g, CollisionHit* out, CollisionHit* summary,
                               const CollisionHit* hits, uint32_t count);
void CollisionObjectRespond(guest::Guest& g, CollisionObject* object, const CollisionHit* hits,
                            uint32_t count, bool first_query);
void CollisionObjectCollide(guest::Guest& g, CollisionObject* object);
uint32_t CollisionObjectDeletingDestructor(guest::Guest& g, CollisionObject* object,
                                           uint32_t flags);

void CollisionWorldCreate(guest::Guest& g, uint32_t objects, uint32_t pairs, uint32_t contacts,
                          uint32_t buffer);
void CollisionWorldSetQueryCapacity(guest::Guest& g, uint32_t n);
void CollisionWorldSetup(guest::Guest& g);
void CollisionWorldReset(guest::Guest& g);
void CollisionWorldDestroy(guest::Guest& g);
CollisionObject* CollisionWorldAddObject(guest::Guest& g, RigidBody* body, Shape* shape,
                                         uint32_t groups);
void CollisionWorldRemoveObject(guest::Guest& g, CollisionObject* object);
bool CollisionWorldHasPair(CollisionObject* a, CollisionObject* b);
void CollisionWorldAddPairs(guest::Guest& g, CollisionObject* object, uint32_t groups);
void CollisionWorldLinkPair(guest::Guest& g, CollisionPair* pair, CollisionObject* a,
                            CollisionObject* b);
void CollisionWorldUnlinkPair(guest::Guest& g, CollisionPair* pair);
void CollisionWorldMovePair(guest::Guest& g, CollisionPair* pair, CollisionPair* slot);
void CollisionWorldRemovePair(guest::Guest& g, uint32_t index);
void CollisionWorldRemovePairsOf(guest::Guest& g, CollisionObject* object);
void CollisionWorldRemovePairsByGroups(guest::Guest& g, CollisionObject* object, uint32_t groups);
void CollisionWorldSolvePairs(guest::Guest& g, double step);
void CollisionWorldCollideAll(guest::Guest& g);
void CollisionWorldUpdate(guest::Guest& g, double step);


// Six pointers to AxleNumbers.
constexpr uint32_t kAxleTables = 0x825F17CC;

// --- Vehicle set-up (game/vehicle_setup.cpp) ---

// Vehicle::SetupFromCar (sub_820C2608): takes a car with a tuning level past
// its table, as the original does.
void SetUpCarData(guest::Guest& g, CarData* data, Car* car);
// Vehicle::Reset (sub_820B0DD0), SyncFromBody (sub_820B12B0), SetUpGearing
// (sub_820B4940).
void ResetVehicle(guest::Guest& g, VehicleDynamics* d);
void SyncVehicleFromBody(guest::Guest& g, VehicleDynamics* d);
// game/vehicle_step.cpp
void VehicleProbeGround(guest::Guest& g, VehicleDynamics& d);
void VehicleUpdateWheelAxes(guest::Guest& g, VehicleDynamics& d);
// Vehicle::EngineTorque (sub_820AFFB0), SetSteering (sub_820B3BA8) and
// SteerTowards (sub_820B5E70).
float VehicleEngineTorque(const VehicleDynamics& d, float rpm);
void VehicleSetSteering(guest::Guest& g, VehicleDynamics& d, float input);
float VehicleSteerTowards(guest::Guest& g, VehicleDynamics& d, float target, float step,
                          float sensitivity, bool full_left, bool full_right);
// Vehicle::RampReverseThrottle (sub_820B0360) and RampHandbrake (sub_820B03A8).
void VehicleRampReverseThrottle(VehicleDynamics* d, bool held, double step);
void VehicleRampHandbrake(VehicleDynamics* d, bool held, double step);
// Vehicle::SetValue2388 (sub_820B3AB8) and RigidBody::SetVelocity (sub_820B70D8).
void VehicleSetValue2388(VehicleDynamics* d, double value, uint8_t flag);
void RigidBodySetVelocity(guest::Guest& g, RigidBody* body, const Vector* velocity);
void RigidBodySetInertia(guest::Guest& g, RigidBody* body, const Vector* inertia);  // sub_820B7120
float VehicleSurfaceValue(VehicleDynamics* d, uint32_t wheel);  // sub_820B03F0
// Matrix::MultiplyTranslation
void MatrixMultiplyTranslation(guest::Guest& g, Matrix* out, const Matrix* a, const Vector* v);
void SetUpVehicleGearing(guest::Guest& g, VehicleDynamics* d);
// Vehicle::SetUpPhysics (sub_820B5508), ResetPhysics (sub_820B59A0, keeps the
// body) and DestroyPhysics (sub_820B0D58).
void SetUpVehiclePhysics(guest::Guest& g, VehicleDynamics* d, CarData* data, uint8_t automatic,
                         uint32_t groups);
void ResetVehiclePhysics(guest::Guest& g, VehicleDynamics* d, CarData* data, uint32_t groups);
void DestroyVehiclePhysics(guest::Guest& g, VehicleDynamics* d);
void VehicleSetGearValues(VehicleDynamics* d);  // sub_820B3B28
// Matrix::CopyRows (sub_820AFA60), RigidBody::SetFloat48 (sub_820B6730) and
// RigidBody::RigidBody (sub_820B77C8: the body back).
void MatrixCopy(Matrix* to, const Matrix* from);
void RigidBodySetFloat48(RigidBody* body, const f32_be* value);
RigidBody* RigidBodyConstruct(guest::Guest& g, RigidBody* body);
// vehicle_accessors.cpp: RigidBody::Field160, Position and Mass (sub_820B6728,
// sub_82249148, sub_825741C0) and CollisionObject::AddPushOutGroups (sub_820B7BE8).
Vector* RigidBodyField160(RigidBody* body);
Vector* RigidBodyPosition(RigidBody* body);
float RigidBodyMass(guest::Guest& g, const RigidBody* body);
void CollisionObjectAddPushOutGroups(CollisionObject* object, uint32_t groups);
// collision.cpp: BoxShape::BoxShape (sub_820BAFD0: the box back) and the
// linker-shared WordAt8 (sub_822B8A90: the word at +8).
BoxShape* BoxShapeConstruct(guest::Guest& g, BoxShape* box, const Vector* low, const Vector* high);
uint32_t WordAt8(uint32_t object);
uint32_t CarDataConstruct(guest::Guest& g, CarData* data);  // sub_820AEE68
uint32_t VehicleConstruct(guest::Guest& g, VehicleDynamics* d);  // sub_820B4160
void VehicleRefreshFromBody(guest::Guest& g, VehicleDynamics* d);  // sub_820B6180
void RigidBodySetOrientation(guest::Guest& g, RigidBody* body, Vector* rotation);  // sub_820B7088
void CollisionObjectDestruct(guest::Guest& g, CollisionObject* object);  // sub_820B79E0
void ConstructCollisionObject(CollisionObject* object);
void SetCarDataDefaults(CarData* data);

void CollisionSurfacesReset();  // sub_820BC280

// vehicle_step.cpp
// Vehicle::PhysicsStep (sub_820B6330) and SinCos (sub_820B0CF8: the C runtime's
// sine and cosine, each rounded to float).
void VehiclePhysicsStep(guest::Guest& g, VehicleDynamics* d, float step_length);
void RuntimeSinCos(guest::Guest& g, double angle, f32_be* sine, f32_be* cosine);
// SteerRecord::Fill (sub_820B0550): the front tires' self-aligning numbers.
void SteerRecordFill(SteerRecord& record, const CarAxle& front, float load_in, float scale,
                     float factor);
// SteerRecord::Curve (sub_820B3D30): self-aligning torque at a slip angle.
float SteerRecordCurve(guest::Guest& g, const SteerRecord& record, float angle);

}  // namespace game
