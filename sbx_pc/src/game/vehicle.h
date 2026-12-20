// A race vehicle: its physics, the car's numbers, and where it and its wheels
// are along the course's route.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"
#include "game/physics.h"
#include "game/race_setup.h"
#include "game/track_route.h"

namespace game {

using guest::f32_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

// Where something is on the course (TrackPosition::Update): its collision
// cell, its place along the route, and the ground under it.
struct RoutePosition {
  static constexpr uint16_t kOnSlowSurface = 0x1;  // Surface kinds 4 and 20.

  u16_be cell_section;  // The collision mesh's section (0xFFFF none) and slice.
  u16_be cell_slice;
  u16_be section;  // The route's section and slice.
  u16_be slice;
  uint8_t unknown_8[8];
  Vector point;  // y is the ground's height last found.
  union {
    Vector unknown_32[3];
    struct {
      Vector color;   // The ground's, 0 to 1 a channel.
      Vector normal;  // The ground's.
      Vector unknown_64;
    };
  };
  u16_be surface_kind;  // The ground's, last found.
  u16_be flags;  // kOnSlowSurface; 2, 4, 8 the cell's kinds 30, 31, 32.
  uint8_t unknown_84[12];

  // RoutePosition::Copy
  void CopyFrom(const RoutePosition& other) {
    cell_section = other.cell_section;
    cell_slice = other.cell_slice;
    section = other.section;
    slice = other.slice;
    point = other.point;
    for (int i = 0; i < 3; i++) {
      unknown_32[i] = other.unknown_32[i];
    }
    surface_kind = other.surface_kind;
    flags = other.flags;
  }
};
GUEST_SIZE(RoutePosition, 96);
GUEST_OFFSET(RoutePosition, section, 4);
GUEST_OFFSET(RoutePosition, point, 16);
GUEST_OFFSET(RoutePosition, color, 32);
GUEST_OFFSET(RoutePosition, normal, 48);
GUEST_OFFSET(RoutePosition, surface_kind, 80);
GUEST_OFFSET(RoutePosition, flags, 82);

// The vehicle's status (VehicleStatus::Update), for the race and the HUD.
// The replay's snapshots copy it whole.
struct VehicleTrackState {
  f32_be speed_kmh;
  u16_be section;  // Its RoutePosition's.
  u16_be slice;
  u32_be wrong_way;  // Facing back along the route, with some slack.
  u32_be unknown_12;
  Vector heading;          // The body's x axis on the ground plane, normalized.
  Vector route_direction;  // The route's direction at its slice, normalized.
  Vector route_point;      // The point on the route's line across from it.
  f32_be across;           // From the route's line, negative to the left.
  f32_be along;            // 0.0 to 1.0 over the slice.
  u32_be landing_air_ticks;     // The ticks in the air before the last landing.
  f32_be track_contact_strength;
  u32_be air_ticks;             // Ticks with no wheel down.
  f32_be trip;      // Kilometers, counted while VehicleStatus::Update's flag is set.
  f32_be odometer;
  f32_be water_temperature;  // Probably: 80.0 at the start, eased toward the engine's load.
  f32_be oil_temperature;
  f32_be power;       // The engine's torque now against its peak, scaled by the heat.
  f32_be peak_torque;  // Set by VehicleStatus::Reset.
  uint8_t unknown_108[4];
};
GUEST_SIZE(VehicleTrackState, 112);
GUEST_OFFSET(VehicleTrackState, section, 4);
GUEST_OFFSET(VehicleTrackState, wrong_way, 8);
GUEST_OFFSET(VehicleTrackState, heading, 16);
GUEST_OFFSET(VehicleTrackState, route_direction, 32);
GUEST_OFFSET(VehicleTrackState, route_point, 48);
GUEST_OFFSET(VehicleTrackState, across, 64);
GUEST_OFFSET(VehicleTrackState, landing_air_ticks, 72);
GUEST_OFFSET(VehicleTrackState, trip, 84);
GUEST_OFFSET(VehicleTrackState, water_temperature, 92);
GUEST_OFFSET(VehicleTrackState, peak_torque, 104);

// What Vehicle::SpeedAndPlace hands out; also VehicleTrackState's first fields.
struct VehicleSpeedRecord {
  f32_be speed_kmh;
  u16_be section;
  u16_be slice;
};
GUEST_SIZE(VehicleSpeedRecord, 8);

// One end of the car's grip on a surface (Vehicle::SetUpSurfaceGrip).
struct SurfaceGrip {
  f32_be values[6];
};
GUEST_SIZE(SurfaceGrip, 24);

// A racer's input for one tick, at [kCarInputs + 4 x index]. Applied by
// Vehicle::ApplyInput; the race camera reads it too.
struct CarInput {
  // Flags. kOneShot ones are cleared by Vehicle::Tick after the first step.
  static constexpr uint32_t kShiftUp = 0x1;
  static constexpr uint32_t kShiftDown = 0x2;
  static constexpr uint32_t kReverse = 0x200;
  static constexpr uint32_t kShift2000 = 0x2000;  // With an automatic gearbox.
  static constexpr uint32_t kNitrous = 0x10000;
  static constexpr uint32_t kDigitalSteering = 0x02000000;
  static constexpr uint32_t kRampedBrake = 0x20000000;
  static constexpr uint32_t kRampedThrottle = 0x08000000;
  static constexpr uint32_t kRampedHandbrake = 0x80000000;
  static constexpr uint32_t kOneShot = kShiftUp | kShiftDown | kNitrous;

  // Its kind (byte +17).
  static constexpr uint32_t kPad = 0;
  static constexpr uint32_t kWheel = 1;
  static constexpr uint32_t kAiDriver = 2;

  u32_be flags;
  i16_be throttle;   // 0 to 32,767.
  i16_be brake;
  i16_be steering;   // -32,767 to 32,767.
  i16_be handbrake;
  i16_be look;       // The look stick.
  int8_t throttle_feel;  // The player's response settings.
  int8_t brake_feel;
  int8_t steering_feel;
  int8_t kind;
  uint8_t unknown_18[2];
};
GUEST_SIZE(CarInput, 20);
GUEST_OFFSET(CarInput, throttle, 4);
GUEST_OFFSET(CarInput, look, 12);
GUEST_OFFSET(CarInput, throttle_feel, 14);
GUEST_OFFSET(CarInput, kind, 17);
constexpr uint32_t kCarInputs = 0x826B5810;  // A pointer a racer.

struct Vehicle {
  static constexpr int kWheels = 4;

  VehicleDynamics dynamics;
  CarData car_data;
  RoutePosition route_position;  // The body's.
  RoutePosition wheel_route_positions[kWheels];
  ptr<Car> car;  // The racer's car it was set up from.
  SurfaceGrip front_grip[9];  // By surface (Vehicle::SetUpSurfaceGrip).
  SurfaceGrip rear_grip[9];
  u32_be owner_flags;  // Who drives it: 0x1 this console's player, 0x80 the second (or the other console's), 0x8 traffic, 0x100 hidden; 0 out of the collision world.
  u32_be contact_flags;  // This tick's contacts (kTouched..., kLanded; TrackCollision::Tick).
  uint8_t unknown_6156[4];
  VehicleTrackState track_state;  // Kept by the replay's snapshots.

  static constexpr uint32_t kTouchedObject = 0x1;  // Another collision object.
  static constexpr uint32_t kTouchedTrack = 0x2;
  static constexpr uint32_t kLanded = 0x4;
};
GUEST_SIZE(Vehicle, 6272);
GUEST_OFFSET(Vehicle, car_data, 3376);
GUEST_OFFSET(Vehicle, route_position, 5232);
GUEST_OFFSET(Vehicle, wheel_route_positions, 5328);
GUEST_OFFSET(Vehicle, car, 5712);
GUEST_OFFSET(Vehicle, front_grip, 5716);
GUEST_OFFSET(Vehicle, rear_grip, 5932);
GUEST_OFFSET(Vehicle, owner_flags, 6148);
GUEST_OFFSET(Vehicle, track_state, 6160);

struct PowerCurvePoint {
  f32_be rpm;
  f32_be torque;
  f32_be power;
  f32_be unknown_12;
};
GUEST_SIZE(PowerCurvePoint, 16);

// An engine's power curve, built to find the torque's peak (PowerCurve::FromEngine,
// Build, ShiftPeak; on VehicleStatus::Reset's stack).
struct PowerCurve {
  static constexpr int kPoints = 32;

  union {
    uint8_t unknown_0[1044];
    struct {
      PowerCurvePoint points[kPoints];   // Every 400 rpm (Build).
      PowerCurvePoint shifted[kPoints];  // With the peak moved (ShiftPeak).
      i32_be peak;          // The point with the most torque.
      i32_be point_count;   // The torque curve's points of 0.01 or more.
      i32_be shift_down_most;  // In 100 rpm steps, -20 to 20.
      i32_be shift_up_most;
      f32_be lowest_rpm;    // The lowest the peak may move to (800).
    };
  };
  f32_be rev_limit;    // The engine's +12.
  union {
    f32_be peak_torque;
    f32_be torque_scale;  // The torque curve's 33rd number (its points' scale).
  };
  union {
    uint8_t unknown_1052[12];
    struct {
      f32_be peak_rpm;  // Where ShiftPeak moved the peak.
      f32_be most_power;
      f32_be most_power_rpm;
    };
  };
};
GUEST_SIZE(PowerCurve, 1064);
GUEST_OFFSET(PowerCurve, rev_limit, 1044);
GUEST_OFFSET(PowerCurve, peak_torque, 1048);
GUEST_OFFSET(PowerCurve, shifted, 512);
GUEST_OFFSET(PowerCurve, peak, 1024);
GUEST_OFFSET(PowerCurve, lowest_rpm, 1040);
GUEST_OFFSET(PowerCurve, most_power_rpm, 1060);

// CameraCurve::Load copies one of the four curves at kCameraCurves.
struct CameraCurve {
  static constexpr int kValues = 90;
  f32_be values[kValues];
  f32_be state[kValues];  // Zeroed on a load.
  u32_be unknown_720;
};
GUEST_SIZE(CameraCurve, 724);
constexpr uint32_t kCameraCurves = 0x825F0E98;
// CameraCurve::Load (sub_820BFB20): curve `index` of kCameraCurves.
void CameraCurveLoad(guest::Guest& g, CameraCurve* curve, uint32_t index, uint32_t word);

// Vehicles::Create
struct Vehicles {
  static constexpr int kCount = 7;
  Vehicle vehicles[kCount];
};
GUEST_SIZE(Vehicles, 43904);
constexpr uint32_t kVehicles = 0x826B2B14;  // Holds the block's address (0 without one).

// game/vehicle_accessors.cpp
void RigidBodySetGravity(guest::Guest& g, RigidBody* body, const Vector* gravity);
void RigidBodySetMass(guest::Guest& g, RigidBody* body, double mass);
void RigidBodySetCenterOfMass(guest::Guest& g, RigidBody* body, const Vector* offset);
float RigidBodyMaxSpeed(const RigidBody* body);
float RigidBodyMaxSpeed(guest::Guest& g, const RigidBody* body);  // RigidBody::MaxSpeed (sub_820B6740), flush off
Matrix* RigidBodyMatrix(RigidBody* body);                          // RigidBody::Matrix (sub_820B67D0)
Vector* RigidBodyPointVelocity(guest::Guest& g, Vector* out, const RigidBody* body,
                               const Vector* point);
// RigidBody::AddForce (sub_820B67F8), AddTorque (sub_820B6800) and
// SetCenterOfMassPosition (sub_820B7050).
void RigidBodyAddForce(guest::Guest& g, RigidBody* body, const Vector* force);
void RigidBodyAddTorque(guest::Guest& g, RigidBody* body, const Vector* torque);
void RigidBodySetCenterOfMassPosition(guest::Guest& g, RigidBody* body, const Vector* position);
void RigidBodyAddForceAt(guest::Guest& g, RigidBody* body, const Vector* force,
                         const Vector* point);
uint32_t RigidBodyAddTorqueAt(guest::Guest& g, RigidBody* body, const Vector* force,
                              const Vector* point);
void CollisionObjectLink(CollisionObject* object, guest::ptr<CollisionObject>* head);
void CollisionObjectUnlink(CollisionObject* object, guest::ptr<CollisionObject>* head);
Contact* CollisionObjectFirstContact(CollisionObject* object, uint32_t groups);
void CollisionObjectAddGroups(guest::Guest& g, CollisionObject* object, uint32_t groups);
void CollisionObjectRemoveGroups(guest::Guest& g, CollisionObject* object, uint32_t groups);
void CollisionObjectRemovePushOutGroups(CollisionObject* object, uint32_t groups);  // sub_820B7BF8
Vector* CollisionObjectSetSize(CollisionObject* object, const Vector* size);  // sub_820B7C08: the size's address back
CollisionWorld* TheCollisionWorld();
Contact* CollisionWorldNewContact();
CollisionObject* ContactObject(const Contact* contact);
CollisionObject* ContactOtherObject(const Contact* contact);
Contact* ContactNext(const Contact* contact, uint32_t groups);
Vehicle* VehicleGet(uint32_t index);
float VehicleDistancePerFrame(guest::Guest& g, const Vehicle* vehicle);
float VehicleSpeedKmh(const Vehicle* vehicle);  // Vehicle::GetSpeedKmh, sub_820BFF60
float VehicleSpeedKmh(guest::Guest& g, const Vehicle* vehicle);  // The same with flush off, as the game's
double VehicleWheelSlipSpeed(guest::Guest& g, VehicleDynamics* vehicle, uint32_t wheel, uint32_t frame_size);
float VehicleWheelSlip(guest::Guest& g, VehicleDynamics* vehicle, uint32_t wheel, double threshold);  // sub_820BFFB8
float VehicleMaxWheelSlip(guest::Guest& g, VehicleDynamics* vehicle, double threshold);  // sub_820C00C8
RoutePosition* VehicleWheelRoutePosition(Vehicle* vehicle, uint32_t wheel);
void VehicleSpeedAndPlace(guest::Guest& g, VehicleSpeedRecord* out, const Vehicle* vehicle);
void QuaternionToMatrix3(guest::Guest& g, Matrix* out, const Vector* q);
void QuaternionToMatrix(guest::Guest& g, Matrix* out, const Vector* q);
struct PoolNode;
struct PoolNodeList;
PoolNode* ListAt(const PoolNodeList* list, int32_t n);
// Car::GetSpecSheet (sub_820C4360): the car's working copy of its spec's block 2, or null.
SpecBlock2* CarSpecSheet(Car* car);
void Vec4Copy(Vector* to, const Vector* from);  // Vector::Copy (sub_82291B20)
// Two debug switches (sub_82432A68 always on, sub_82433058 always off).
bool DebugSwitchOn();
bool DebugSwitchOff();

// game/car_physics.cpp
// Vehicle::SetHandbrake (sub_820B3CD0): the input clamped to 0..1, kept and given back.
float VehicleSetHandbrake(VehicleDynamics* vehicle, float input);

// game/vehicle.cpp
void MatrixFromRows(Matrix* out, const Vector* row0, const Vector* row1, const Vector* row2,
                    const Vector* row3);
void RoutePositionStep(guest::Guest& g, track_route::Place* place, int32_t slices,
                       int16_t branch_kind);
void VehicleApplyInput(guest::Guest& g, Vehicle* vehicle, CarInput* input);
void VehicleStatusUpdate(guest::Guest& g, VehicleTrackState* status, Vehicle* vehicle, Car* car,
                         bool count_distance);
void VehicleTick(guest::Guest& g, Vehicle* vehicle, uint32_t racer, Car* car, bool count_distance);
// PowerCurve::FromEngineStage (sub_820CE5B0)
// PowerCurve::ShiftPeak (sub_820CDF98): `shift` is in 100 rpm steps.
void PowerCurveFromStage(guest::Guest& g, PowerCurve* curve, const EngineStage* stage);
void PowerCurveShift(guest::Guest& g, PowerCurve* curve, int32_t shift);
void VehiclesCreate(guest::Guest& g);
void VehiclesDestroy(guest::Guest& g);
void LinkTrackPositions(guest::Guest& g, Vehicle* vehicle);
void VehicleRemoveFromWorld(guest::Guest& g, Vehicle* vehicle);

// Vehicle::SetUp (sub_820C2F70) and ResetForCar (sub_820C31D0)
void VehicleSetUp(guest::Guest& g, Vehicle* vehicle, Car* car);
void VehicleResetForCar(guest::Guest& g, Vehicle* vehicle, Car* car);
// Vehicle::PlaceOnRoute (sub_820C3418): `distance` back from the route's end
// (0.0: at the place).
void PlaceVehicleOnRoute(guest::Guest& g, Vehicle* vehicle, const track_route::Place* place,
                         double speed_kmh, double distance, int32_t lane, bool along);
// Racers::NearestHumanVehicle (sub_820C2068)
Vehicle* NearestHumanVehicleTo(guest::Guest& g, const Vector* point, int32_t n);
// Vehicle::SlipWheelValue (sub_820C0148)
double VehicleSlipWheel(guest::Guest& g, Vehicle* vehicle, double speed);
// PowerCurve::ShiftPeak (sub_820CDF98) and FromEngine (sub_820CE598): the
// engine's torque numbers.
void ShiftPowerCurvePeak(guest::Guest& g, PowerCurve* curve, int32_t shift);
void PowerCurveForEngine(guest::Guest& g, PowerCurve* curve, const guest::f32_be* engine);

}  // namespace game
