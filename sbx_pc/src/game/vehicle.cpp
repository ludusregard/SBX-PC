// Vehicles: the per-tick input, physics steps and status,
// placing on the route, and construction and teardown.
//
// The physics step, the route positions' own update, the collision world,
// the vector library and the set-ups stay recompiled. Every float step is
// the original's, in its order (fused steps from a double fma, the vector
// unit's steps as simde operations under flush to zero), so replays play
// back the same.

#include "base/float_convert.h"
#include "game/ai_drivers.h"
#include "game/c_runtime.h"
#include "game/math.h"
#include "game/matrix_math.h"
#include "game/memory.h"
#include "game/minimap.h"
#include "game/part_catalog.h"
#include "game/physics.h"
#include "game/std_types.h"
#include "game/track_collision.h"
#include "game/track_route.h"
#include "game/vector_unit.h"
#include "game/vehicle.h"
#include "launcher/part_tables.h"

#include "base/settings.h"
#include "game/c_runtime.h"
#include "renderer/buffers.h"

#include <climits>
#include <cmath>
#include <utility>

#include <simde/x86/sse4.1.h>


namespace {
using game::VehicleRemoveFromWorld;
using game::LinkTrackPositions;
using game::VehiclesDestroy;
using game::VehiclesCreate;

using game::Car;
using game::CarInput;
using game::Matrix;
using game::RoutePosition;
using game::Vector;
using game::vu::VectorMode;
using game::Vehicle;
using game::Shape;
using game::VehicleDynamics;
using game::VehicleTrackState;
using game::Vehicles;
using game::track_route::Place;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::f32_be;
using guest::Guest;
using guest::GuestFrame;
using guest::i32_be;
using guest::u32_be;


// 1/60 s; writable data, read each time.
constexpr uint32_t kStepLength = 0x825F17E8;
// A placed vehicle's orientation row 4, (0, 0, 0, 1).
constexpr uint32_t kOrientationRow = 0x82628220;

// Read-only data.
constexpr float kZero = 0.0f;
constexpr float kOne = 1.0f;
constexpr float kHalf = 0.5f;
constexpr float kOneAndHalf = 1.5f;
constexpr float kTwo = 2.0f;
constexpr float kMinusOne = -1.0f;
constexpr float kFeelStep = 0.05f;            // A settings step of the input's response.
constexpr float kInputScale = 1.0f / 32767.0f;  // An input halfword to -1.0 to 1.0.
constexpr float kKmhPerMs = 3.6f;
constexpr float kFrameTime = 1.0f / 30.0f;
constexpr float kKilometer = 0.001f;
constexpr float kHundredth = 0.01f;
constexpr float kMetersPerKm = 1000.0f;
constexpr float kPerHour = 1.0f / 3600.0f;
constexpr float kPlacingHeight = 0.3f;        // How far above the road a vehicle is placed.
// The wrong way flag's angles: set past 45 degrees off the reverse
// direction, cleared within 60 (cos of each).
constexpr double kWrongWaySet = 0.785398185253143310546875;
constexpr double kWrongWayClear = 1.0471975803375244140625;
// Engine temperatures (VehicleStatus::Update).
constexpr float kWaterBase = 70.0f;
constexpr float kWaterRise = 50.0f;
constexpr float kOilRise = 80.0f;
constexpr float kStageOffset = 6.0f;
constexpr float kWaterRate = 0.0004f;
constexpr float kOilRate = 0.0005f;
constexpr float kRateBase = 0.0001f;
constexpr float kLoadScale = 100.0f;
constexpr float kRpmScale = 10000.0f;
constexpr float kPowerHeat = 200.0f;
constexpr float kPowerScale = 0.09f;
constexpr float kBrakeFade = 0.00001f;
constexpr float kOilFade = 1.0000000656873453e-05f;
constexpr float kBrakeFloor = 0.5f;
constexpr float kOilFloor = 0.7f;

// Flush to zero off, as the original sets it before each scalar step and
// after every call.
void Scalar(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// a * b + c and c - a * b, each rounded once. Elsewhere never write a product and a
// sum in one expression: the compiler may fuse them, and each of the game's
// steps rounds on its own.
float MulAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
float MulSub(float a, float b, float c) { return float(std::fma(double(a), double(b), -double(c))); }
float NegMulSub(float a, float b, float c) {
  return -float(std::fma(double(a), double(b), -double(c)));
}

// Through a double, as the game does.
float ToFloat(int64_t value) { return float(double(value)); }

// --- Recompiled functions

void ConstructDynamics(Guest& g, game::VehicleDynamics* d) { (game::VehicleConstruct(g, d)); }
void DestroyDynamics(Guest& g, game::VehicleDynamics* d) { game::DestroyVehiclePhysics(g, d); }
void ConstructCarData(Guest& g, game::CarData* data) { (game::CarDataConstruct(g, data)); }
const Vector* BodyPosition(Guest& g, game::RigidBody* body) {
  return game::RigidBodyPosition(body);
}
void UpdateRoutePosition(Guest& g, RoutePosition* position) { game::RoutePositionUpdate(g, position); }
void RemoveFromCollisionWorld(Guest& g, game::CollisionObject* object) {
  game::CollisionWorldRemoveObject(g, object);
}
template <typename T, size_t N>
void DestroyArray(Guest& g, T (&array)[N], uint32_t destructor) {
  game::ArrayDestroy(g, array, uint32_t(sizeof(T)), int32_t(N), destructor);
}
constexpr uint32_t kRoutePositionDestructor = 0x821611F0;
void Memcpy(Guest& g, void* to, const void* from, uint32_t size) {
  renderer::Memcpy(g, AddressOf(to), AddressOf(from), size);
}
// The route's point of a slice: 0 its center, 1 and 2 its edges (x, y, z).
void SlicePoint(Guest& g, Vector* out, uint32_t which, const Place& place) {
  game::track_route::SlicePoint(g, reinterpret_cast<game::track_route::Point3*>(out), which,
                                uint16_t(place.section), int16_t(place.slice));
}

// The vector library (out, then the inputs).
// w 1.0.
void Sub(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::Sub(*out, *a, *b);
}
void Add(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::Add(*out, *a, *b);
}
// w 1.0; returns the length.
double Normalize(Guest& g, Vector* out, const Vector* v) {
  Scalar(g);
  return double(game::vec::Normalize(*out, *v));
}
double Dot(Guest& g, const Vector* a, const Vector* b) {
  Scalar(g);
  return double(game::vec::Dot(*a, *b));
}
void ScaleTo(Guest& g, Vector* out, const Vector* v, double by) {
  Scalar(g);
  game::vec::ScaleTo(*out, *v, by);
}
// w first set to 0.0.
Vector* Scaled(Guest& g, Vector* out, const Vector* v, double by) {
  Scalar(g);
  game::vec::Scaled(*out, *v, by);
  return out;
}
// (a - b) normalized, w 1.0; returns the distance.
double Direction(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  return double(game::vec::Direction(*out, *a, *b));
}
void CrossW1(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  Scalar(g);
  game::vec::CrossW1(*out, *a, *b);
}
void QuaternionXAxis(Guest& g, Vector* out, const Vector* q) {
  game::QuaternionXAxis(g, out, q);
  Scalar(g);
}
double Cos(Guest& g, double angle) {
  g.ctx.f1.f64 = angle;
  g.ctx.f1.f64 = game::crt::Cos(g, g.ctx.f1.f64);
  Scalar(g);
  return g.ctx.f1.f64;
}

// --- The vector unit (flush to zero)

// x in the last lane, as the recompiled code holds it.
simde__m128 Lanes(const Vector& v) { return simde_mm_set_ps(v.x, v.y, v.z, v.w); }
using game::vu::FromLanes;
using game::vu::Cross;
using game::vu::Normalize;

}  // namespace

namespace game {

// --- Small pieces

void MatrixFromRows(Matrix* out, const Vector* row0, const Vector* row1, const Vector* row2,
                    const Vector* row3) {
  out->right = *row0;
  out->up = *row1;
  out->forward = *row2;
  out->position = *row3;
}

// branch_kind -1 takes any branch.
void RoutePositionStep(Guest& g, Place* place, int32_t slices, int16_t branch_kind) {
  struct Locals {
    i32_be branch_kind;
  };
  GuestFrame<Locals> t(g, 112);
  t->branch_kind = int32_t(branch_kind);
  const uint32_t masks = game::BranchMasksFor(*(&t->branch_kind));  // AiPath::BranchMasksFor
  place->slice = int16_t(uint16_t(int16_t(place->slice)) + uint16_t(slices));
  track_route::Normalize(At<track_route::Route>(track_route::kRoute), place, At<u32_be>(masks));
}

}  // namespace game

namespace {

using game::RoutePositionStep;

void LoadCameraCurve(game::CameraCurve* curve, uint32_t index, uint32_t word) {
  const f32_be* table = Element<f32_be>(game::kCameraCurves, game::CameraCurve::kValues * index);
  for (int i = 0; i < game::CameraCurve::kValues; i++) {
    curve->state[i] = kZero;
    curve->values[i] = table[i];
  }
  curve->unknown_720 = word;
}

// w is left as it is.
void SetPoint(Vector& to, const Vector& from) {
  to.x = from.x;
  to.y = from.y;
  to.z = from.z;
}

void Construct(Guest& g, Vehicle* vehicle) {
  ConstructDynamics(g, &vehicle->dynamics);
  ConstructCarData(g, &vehicle->car_data);
  auto init = [](RoutePosition& position) {
    position.point.w = 1.0f;
    for (Vector& v : position.unknown_32) {
      v.w = 1.0f;
    }
  };
  init(vehicle->route_position);
  for (RoutePosition& position : vehicle->wheel_route_positions) {
    init(position);
  }
}

void UpdateRoutePositions(Guest& g, Vehicle* vehicle) {
  SetPoint(vehicle->route_position.point, *BodyPosition(g, vehicle->dynamics.body));
  UpdateRoutePosition(g, &vehicle->route_position);
  for (int i = 0; i < Vehicle::kWheels; i++) {
    RoutePosition& position = vehicle->wheel_route_positions[i];
    SetPoint(position.point, vehicle->dynamics.wheels[i].mount_point);
    UpdateRoutePosition(g, &position);
  }
}



void DestroyAll(Guest& g, Vehicles* all) {
  for (int i = Vehicles::kCount - 1; i >= 0; i--) {
    Vehicle& vehicle = all->vehicles[i];
    DestroyArray(g, vehicle.wheel_route_positions, kRoutePositionDestructor);
    DestroyDynamics(g, &vehicle.dynamics);
  }
}



// --- The power curve

constexpr float kCurveStep = 400.0f;             // 0x820032F4: rpm between the curve's points.
constexpr float kPeakShiftStep = 100.0f;         // 0x82002A10
constexpr float kPowerFactor = 0.00014247585f;   // 0x82003360: torque times rpm to power.
constexpr float kLowestPeakRpm = 800.0f;         // 0x82003364
constexpr float kLeastPoint = 0.01f;             // 0x820021EC

// A negative point reaches the words before the curve, as the game does.
const f32_be* TorqueOfPoint(const game::PowerCurve* curve, int32_t point) {
  return At<f32_be>(AddressOf(curve->points) + uint32_t(point) * 16 + 4);
}

// PowerCurve::ShiftPeak's table of the remapped rpm axis: the game's leaf
// keeps it below the stack pointer (from -528), 16 bytes a point.
struct RemappedPoint {
  f32_be rpm;
  f32_be torque;
  uint8_t unknown_8[8];
};
GUEST_SIZE(RemappedPoint, 16);

// PowerCurve::ShiftPeak: moves the torque peak by `shift` steps of 100 rpm and
// remaps the rpm axis around it. Nothing is checked, as in the game: past 32
// points the table runs over the stack above the pointer and the points and
// shifted points run on through the curve (the shifted points over its peak
// and count, which the loops read again).
void PowerCurveShiftPeak(Guest& g, game::PowerCurve* curve, int32_t shift) {
  // The table starts 528 bytes below the stack pointer: reserved here as a
  // frame of that size (the leaf calls nothing).
  constexpr uint32_t kTableBelowStack = 528;
  guest::StackFrame below(g.ctx, kTableBelowStack);
  const uint32_t table = below.Local(0);
  auto remapped = [&](int32_t i) { return Element<RemappedPoint>(table, uint32_t(i)); };
  auto point = [&](int32_t i) {
    return Element<game::PowerCurvePoint>(AddressOf(curve->points), uint32_t(i));
  };
  auto shifted = [&](int32_t i) {
    return Element<game::PowerCurvePoint>(AddressOf(curve->shifted), uint32_t(i));
  };
  const int32_t peak = curve->peak;
  float peak_rpm = MulAdd(ToFloat(int32_t(uint32_t(peak) + 1)), kCurveStep, ToFloat(shift) * kPeakShiftStep);
  curve->peak_rpm = peak_rpm;
  if (peak_rpm < curve->lowest_rpm) {
    peak_rpm = curve->lowest_rpm;
  } else if (peak_rpm > curve->rev_limit) {
    peak_rpm = curve->rev_limit;
  }
  curve->peak_rpm = peak_rpm;
  const float to_peak = peak_rpm - kCurveStep;
  curve->most_power = kZero;
  curve->most_power_rpm = kZero;

  // The rpm axis remapped about the new peak.
  const int32_t count = curve->point_count;
  for (int32_t i = 0; i < count; i++) {
    float rpm;
    if (i < peak) {
      rpm = ToFloat(i) * to_peak / ToFloat(peak);
    } else if (i > peak) {
      const float rest = MulSub(ToFloat(count), kCurveStep, to_peak);
      rpm = rest * ToFloat(int32_t(uint32_t(i) - uint32_t(peak))) /
                ToFloat(int32_t(uint32_t(count) - uint32_t(peak))) + to_peak;
    } else {
      rpm = to_peak;
    }
    RemappedPoint* entry = remapped(i);
    entry->rpm = rpm;
    const float stored = entry->rpm;
    const float torque = point(i)->torque;
    entry->rpm = stored + kCurveStep;
    entry->torque = torque;
  }

  // Each point's torque at its rpm along the remapped axis.
  if (count <= 0) {
    return;
  }
  int32_t j = 0;
  do {
    const float rpm = point(j)->rpm;
    float torque = point(j)->torque;
    for (int32_t k = 1; k < curve->point_count; k++) {
      const RemappedPoint& low = *remapped(k - 1);
      const RemappedPoint& high = *remapped(k);
      if (!(low.rpm > rpm) && rpm < high.rpm) {
        const float along = (rpm - low.rpm) / (high.rpm - low.rpm);
        torque = MulAdd(along, high.torque - low.torque, low.torque);
        break;
      }
    }
    game::PowerCurvePoint* to = shifted(j);
    const float product = torque * rpm;
    to->torque = torque;
    to->rpm = rpm;
    const float power = product * kPowerFactor;
    to->power = power;
    if (curve->most_power < power) {
      curve->most_power = power;
      curve->most_power_rpm = to->rpm;
    }
    j++;
  } while (j < curve->point_count);
}

// PowerCurve::Build: a point every 400 rpm. Points below 0.01 are carried on
// from the two before. The engine's numbers (Build) have the scale after the
// points, an engine stage's (FromEngineStage) before them.
void PowerCurveBuildFrom(Guest& g, game::PowerCurve* curve, const f32_be* torque_curve,
                         const f32_be& scale) {
  constexpr float kTwo = 2.0f;  // 0x820021A8
  constexpr int32_t kMostShift = 20;
  for (int i = 0; i < game::PowerCurve::kPoints; i++) {
    curve->points[i] = game::PowerCurvePoint{kZero, kZero, kZero, kZero};
    curve->shifted[i] = game::PowerCurvePoint{kZero, kZero, kZero, kZero};
  }
  curve->torque_scale = scale;
  curve->lowest_rpm = kLowestPeakRpm;
  curve->point_count = 0;
  float most = kZero;
  for (int32_t i = 0; i < game::PowerCurve::kPoints; i++) {
    game::PowerCurvePoint& point = curve->points[i];
    if (torque_curve[i] < kLeastPoint) {
      const float two_before = *TorqueOfPoint(curve, i - 2);
      float torque = MulSub(*TorqueOfPoint(curve, i - 1), kTwo, two_before);
      const float rpm = ToFloat(i + 1) * kCurveStep;
      point.rpm = rpm;
      if (!(torque > kZero)) {
        torque = kZero;
      }
      point.torque = torque;
      point.power = rpm * torque * kPowerFactor;
    } else {
      curve->point_count = curve->point_count + 1;
      const float rpm = ToFloat(i + 1) * kCurveStep;
      point.rpm = rpm;
      const float torque = curve->torque_scale * torque_curve[i];
      point.torque = torque;
      point.power = torque * rpm * kPowerFactor;
      if (most < torque) {
        most = torque;
        curve->peak = i;
      }
    }
  }
  const game::PowerCurvePoint& peak = *Element<game::PowerCurvePoint>(AddressOf(curve->points), uint32_t(int32_t(curve->peak)));
  curve->shift_down_most = base::TruncateToInt32(double((curve->lowest_rpm - peak.rpm) * kLeastPoint));
  curve->shift_up_most = base::TruncateToInt32(double((curve->rev_limit - peak.rpm) * kLeastPoint));
  if (curve->shift_down_most < -kMostShift) {
    curve->shift_down_most = -kMostShift;
  }
  if (curve->shift_up_most > kMostShift) {
    curve->shift_up_most = kMostShift;
  }
  PowerCurveShiftPeak(g, curve, 0);
}

void PowerCurveBuild(Guest& g, game::PowerCurve* curve, const f32_be* torque_curve) {
  PowerCurveBuildFrom(g, curve, torque_curve, torque_curve[game::PowerCurve::kPoints]);
}

// PowerCurve::FromEngineStage
void PowerCurveFromEngineStage(Guest& g, game::PowerCurve* curve, const game::EngineStage* stage) {
  curve->rev_limit = stage->rev_limit;
  PowerCurveBuildFrom(g, curve, stage->torque_curve, stage->torque);
}

// --- Tire grip on the surfaces

// Writable data. Each tire type has two pairs (factors at grade 0 and 4) and
// nine grips, one per surface.
constexpr uint32_t kGripPairsA = 0x825F1450;
constexpr uint32_t kGripPairsB = 0x825F1510;
constexpr uint32_t kSurfaceGrips = 0x825F1530;
constexpr uint32_t kSurfaceGripScale = 0x825F1438;

// Vehicle::SetUpSurfaceGrip: surfaces 1 and 8 take the second factor. Tire
// wear is off when the car's flags have 0x2 or 0x4. Returns the last record.
game::SurfaceGrip* SetUpSurfaceGrip(Guest& g, Vehicle* vehicle, const Car* car) {
  constexpr float kQuarter = 0.25f;     // 0x82002940
  constexpr float kFactorScale = 0.04f;  // 0x82002524
  constexpr float kFactorBase = 0.8f;   // 0x82001068
  constexpr float kHundredthGrip = 0.01f;  // 0x820021EC
  // Read-only data the original builds into its frame.
  constexpr float k0_02 = 0.02f;      // 0x82002B94
  constexpr float k0_0075 = 0x1.eb851cp-8f;  // 0x82002CA4 (0.0075, a bit below)
  constexpr float k0_07 = 0.07f;      // 0x82002CA0
  constexpr float k0_005 = 0.005f;    // 0x82002C28
  constexpr float k0_1 = 0.1f;        // 0x82002B9C
  constexpr float k0_9 = 0.9f;        // 0x82002A04
  constexpr float k0_0002 = 0.0002f;  // 0x82002CA8
  constexpr float kFirst[9] = {k0_02, k0_02, k0_02, k0_02, k0_0075, k0_02, k0_02, k0_02, k0_07};
  constexpr float kSecond[9] = {kOne, kOne, kOne, kOne, kFactorBase, k0_9, k0_1, k0_9, kFactorBase};
  constexpr float kThird[9] = {k0_005, k0_005, k0_005, k0_005, k0_005, k0_005, k0_005, kHundredthGrip, k0_02};
  constexpr float kSixth[9] = {kZero, kZero, kZero, kZero, kZero, kZero, kZero, kZero, k0_0002};
  struct Locals {
    game::SurfaceGrip record;  // +80
  };
  GuestFrame<Locals> t(g, 480);
  game::VehicleDynamics& d = vehicle->dynamics;
  d.tire_wear_mode = (car->unknown_3888 & 0x6) != 0 ? 0 : 1;
  game::SurfaceGrip* record = nullptr;
  for (int axle = 0; axle < 2; axle++) {
    const bool front = axle == 0;
    const int32_t type = front ? car->setup.front_tire_type : car->setup.rear_tire_type;
    int32_t grade = int32_t(uint32_t(front ? car->setup.front_tire_grade : car->setup.rear_tire_grade));
    if (type == 0) {
      grade = 0;
    }
    const float level = ToFloat(grade) * kQuarter;
    game::SurfaceGrip* records = front ? vehicle->front_grip : vehicle->rear_grip;
    u32_be* pointers = front ? d.front_surfaces : d.rear_surfaces;
    const float divisor = level + kOne;
    const f32_be* a = At<f32_be>(kGripPairsA + uint32_t(type) * 8);
    const f32_be* b = At<f32_be>(kGripPairsB + uint32_t(type) * 8);
    const float a_low = a[0];
    const float b_low = b[0];
    const float a_level = MulAdd(a[1] - a_low, level, a_low);
    const float b_level = MulAdd(b[1] - b_low, level, b_low);
    const float factor = MulAdd(a_level, kFactorScale, kFactorBase);
    const float factor_b = MulAdd(b_level, kFactorScale, kFactorBase);
    for (uint32_t s = 0; s < 9; s++) {
      const float base = *At<f32_be>(kSurfaceGrips + (uint32_t(type) * 9 + s) * 4);
      const float raw = base * (s == 1 || s == 8 ? factor_b : factor);
      const float grip = raw * *At<f32_be>(kSurfaceGripScale);
      game::SurfaceGrip& r = t->record;
      r.values[3] = grip;
      const float squared = grip * grip;
      r.values[1] = kSecond[s] * kHundredthGrip;
      r.values[0] = kFirst[s];
      r.values[2] = kThird[s];
      r.values[5] = kSixth[s];
      r.values[4] = squared / divisor * kQuarter;
      record = &records[s];
      renderer::Memcpy(g, AddressOf(record), AddressOf(&r), uint32_t(sizeof(game::SurfaceGrip)));  // memcpy
      Scalar(g);
      pointers[s] = AddressOf(record);
    }
  }
  return record;
}

// --- Wheel slip

// Set on the first call (writable data).
constexpr uint32_t kSlipThresholdSet = 0x826B2B1C;
constexpr uint32_t kSlipThreshold = 0x826B2B18;

// Vehicle::SlipWheelValue: the long slip of the grounded wheel slipping most
// past the threshold (km/h, from the first call).
float VehicleSlipWheelValue(Guest& g, Vehicle* vehicle, double speed) {
  constexpr float kMsPerKmh = 0.27777779f;  // 0x82002BB8
  u32_be& set = *At<u32_be>(kSlipThresholdSet);
  if ((set & 1u) == 0) {
    set = set | 1u;
    *At<f32_be>(kSlipThreshold) = float(speed * double(kMsPerKmh));
  }
  float value = kZero;
  float most = kZero;
  for (uint32_t w = 0; w < 4; w++) {
    const game::Wheel& wheel = vehicle->dynamics.wheels[w];
    if (wheel.on_ground == 0) {
      continue;
    }
    const double slip = game::VehicleWheelSlipSpeed(g, &vehicle->dynamics, w, 240);
    Scalar(g);
    if (double(float(*At<f32_be>(kSlipThreshold))) < slip && double(most) < slip) {
      value = wheel.long_slip;
      most = float(slip);
    }
  }
  return value;
}

// `engine` is the car data's +1268 on, or a spec's engine.
void PowerCurveFromEngine(Guest& g, game::PowerCurve* curve, const f32_be* engine) {
  curve->rev_limit = engine[3];
  Scalar(g);
  PowerCurveBuild(g, curve, &engine[6]);
}

// At the start of a race.
void ResetStatus(Guest& g, VehicleTrackState* status, Vehicle* vehicle) {
  struct Locals {
    game::PowerCurve curve;
  };
  GuestFrame<Locals> t(g, 1168);
  Scalar(g);
  status->track_contact_strength = kZero;
  status->speed_kmh = kZero;
  status->landing_air_ticks = 0;
  status->trip = kZero;
  status->air_ticks = 0;
  status->odometer = kZero;
  status->wrong_way = 0;
  status->water_temperature = 80.0f;
  status->unknown_12 = 0;
  status->oil_temperature = 80.0f;
  status->section = 0xFFFF;
  status->slice = 0xFFFF;
  status->power = kOne;
  PowerCurveFromEngine(g, &t->curve, vehicle->car_data.drivetrain);
  PowerCurveShiftPeak(g, &t->curve, 0);
  status->peak_torque = t->curve.peak_torque;
}

}  // namespace

namespace game {

// CameraCurve::Load (sub_820BFB20)
void CameraCurveLoad(Guest& g, CameraCurve* curve, uint32_t index, uint32_t word) {
  g.ctx.fpscr.disableFlushMode();
  ::LoadCameraCurve(curve, index, word);
}

void PowerCurveFromStage(Guest& g, PowerCurve* curve, const EngineStage* stage) {
  g.ctx.fpscr.disableFlushMode();
  ::PowerCurveFromEngineStage(g, curve, stage);
}

void PowerCurveShift(Guest& g, PowerCurve* curve, int32_t shift) {
  g.ctx.fpscr.disableFlushMode();
  ::PowerCurveShiftPeak(g, curve, shift);
}

// --- The input

namespace {

// Vehicle::RequestShiftUp, RequestShiftDown: a manual gearbox's shift, taken by the
// next gearbox update.
void RequestShiftUp(VehicleDynamics* d) { d->shift_up_request = 1; }
void RequestShiftDown(VehicleDynamics* d) { d->shift_down_request = 1; }

// Vehicle::HoldGear: an automatic gearbox doesn't change gear in the next gearbox
// update (+2286; cleared there).
void HoldGear(VehicleDynamics* d) { d->unknown_2286 = 1; }

// A setting below -10 wraps to a huge value, as in the game.
float Feel(int8_t setting) { return ToFloat(int64_t(uint32_t(int32_t(setting) + 10))); }

float SteeringRate(int8_t setting) {
  return MulAdd(NegMulSub(Feel(setting), kFeelStep, kOne), kOneAndHalf, kHalf);
}

// x^2 + (2x - 2x^2) x (setting + 10) x 0.05.
float PedalCurve(int16_t input, int8_t setting) {
  const float x = ToFloat(input) * kInputScale;
  const float feel = Feel(setting) * kFeelStep;
  const float squared = x * x;
  const float twice_linear = ((x - squared) + x) - squared;
  return MulAdd(twice_linear, feel, squared);
}

float PedalRate(int8_t setting, float step) {
  return MulAdd(Feel(setting) * kFeelStep, kHalf, kOne) * step;
}

// Vehicle::SteerWheel: a steering wheel's input, as the pad's Vehicle::SteerTowards
// without the digital full lock. The move toward the target is limited by speed; the
// return rate applies when steering back toward the body's slip.
void SteerWheel(Guest& g, VehicleDynamics& d, float target, float step, float sensitivity) {
  constexpr float kSpeedOffset = 1.3f;
  Scalar(g);
  const game::CarData& car = *d.car_data;
  d.steering_by_speed = 1;
  const float rate = car.steering_rate * step;
  const float return_rate = car.steering_return_rate * step;
  float speed = std::fabs(float(d.speed)) - kSpeedOffset;
  if (!(speed >= kZero)) {
    speed = kZero;
  }
  const float slip = (d.wheels[1].side_slip + d.wheels[0].side_slip) * kHalf;
  const float load = (d.wheels[1].load + d.wheels[0].load) * kHalf;
  const float by_speed = kOne / (car.steering_speed * sensitivity / (car.steering_speed + speed));
  float max_move = by_speed * rate;
  const float max_return = by_speed * return_rate;

  game::SteerRecordFill(d.steer_record, car.axles[0], load, kOne, car.axles[0].grip_factor);
  const float feedback = game::SteerRecordCurve(g, d.steer_record, slip);
  Scalar(g);
  d.steering_feedback = feedback;

  const float toward_slip = d.steering - d.slip_term;
  const float current = d.steering_input;
  float move = target - current;
  if (!(move <= kZero)) {
    if (!(toward_slip <= kZero)) {
      max_move = max_return;
    }
    if (!(move <= max_move)) {
      move = max_move;
    }
  } else {
    if (!(toward_slip >= kZero)) {
      max_move = max_return;
    }
    if (!(move >= -max_move)) {
      move = -max_move;
    }
  }
  float steering = current + move;
  if (steering < kMinusOne) {
    steering = kMinusOne;
  } else if (!(steering <= kOne)) {
    steering = kOne;
  }
  d.steering_input = steering;
}

// The value a held pedal ramps to this step: up to 1.0.
float RampedPedal(float value, float rate, float step) {
  const float ramped = MulAdd(rate, step, value);
  return ramped <= kOne ? ramped : kOne;
}

// Vehicle::RampBrake: up while held (at the handbrake's rate), off at once on release.
void RampBrake(VehicleDynamics& d, bool held, float step) {
  d.brake = held ? RampedPedal(d.brake, d.car_data->handbrake_rate, step) : kZero;
}

// Vehicle::RampThrottle: as the brake (at the reverse throttle's rate), and off in reverse.
void RampThrottle(VehicleDynamics& d, bool held, float step) {
  d.throttle = held && d.gear >= 0
                   ? RampedPedal(d.throttle, d.car_data->reverse_throttle_rate, step)
                   : kZero;
}

void Steer(Guest& g, Vehicle* vehicle, const CarInput* input, float step) {
  const uint32_t kind = uint32_t(int32_t(input->kind));
  if (kind == CarInput::kPad) {
    const float rate = SteeringRate(input->steering_feel);
    bool full_left = false;
    bool full_right = false;
    float steering = kZero;
    if (input->flags & CarInput::kDigitalSteering) {
      full_left = input->steering == -32767;
      full_right = !full_left && input->steering == 32767;
    } else {
      steering = ToFloat(input->steering) * kInputScale;
    }
    game::VehicleSteerTowards(g, vehicle->dynamics, steering, step, rate, full_left, full_right);
  } else if (kind == CarInput::kWheel) {
    SteerWheel(g, vehicle->dynamics, ToFloat(input->steering) * kInputScale, step,
               SteeringRate(input->steering_feel));
  } else if (kind == CarInput::kAiDriver) {
    game::VehicleSetSteering(g, vehicle->dynamics, ToFloat(input->steering) * kInputScale);
  }
  Scalar(g);
}

void Pedal(Guest& g, Vehicle* vehicle, bool ramped, int16_t value, int8_t setting, float step,
           void (*ramp)(VehicleDynamics&, bool, float), PPCFunc* set) {
  if (ramped) {
    ramp(vehicle->dynamics, uint16_t(value) == 32767, PedalRate(setting, step));
  } else {
    g.ctx.f1.f64 = double(PedalCurve(value, setting));
    g.Call(set, vehicle);
  }
  Scalar(g);
}

}  // namespace

// Per physics step.
void VehicleApplyInput(Guest& g, Vehicle* vehicle, CarInput* input) {
  Scalar(g);
  const float step = *At<f32_be>(kStepLength);
  Steer(g, vehicle, input, step);

  Pedal(g, vehicle, input->flags & CarInput::kRampedBrake, input->brake, input->brake_feel, step,
        RampBrake, sub_820B3CA0);  // Vehicle::SetBrake
  Pedal(g, vehicle, input->flags & CarInput::kRampedThrottle, input->throttle,
        input->throttle_feel, step, RampThrottle, sub_820B3D00);  // Vehicle::SetThrottle

  if (input->flags & CarInput::kRampedHandbrake) {
    game::VehicleRampHandbrake(&vehicle->dynamics, uint16_t(input->handbrake) == 32767,
                               double(step * kTwo));
  } else {
    game::VehicleSetHandbrake(&vehicle->dynamics, ToFloat(input->handbrake));  // Vehicle::SetHandbrake
  }
  Scalar(g);

  game::VehicleRampReverseThrottle(&vehicle->dynamics, (input->flags & CarInput::kReverse) != 0,
                                   double(step));
  Scalar(g);

  if (vehicle->dynamics.automatic) {
    if (input->flags & CarInput::kShift2000) {
      HoldGear(&vehicle->dynamics);
    }
  } else if (input->flags & CarInput::kShiftUp) {
    RequestShiftUp(&vehicle->dynamics);
  } else if (input->flags & CarInput::kShiftDown) {
    RequestShiftDown(&vehicle->dynamics);
  }

  if (input->flags & CarInput::kNitrous) {
    Scalar(g);
    vehicle->dynamics.nitrous_on =
        vehicle->dynamics.nitrous_on == 0 && vehicle->dynamics.nitrous_left > kZero ? 1 : 0;
  }
}

// --- The status

namespace {

// Laid out as the original's frame.
struct StatusLocals {
  Place next;                 // +80: one slice on.
  uint8_t unknown_84[12];
  Vector cross;               // +96
  Vector slice_point;         // +112: the route's line at the slice (y 0.0).
  Vector position;            // +128: the body's (y 0.0).
  uint8_t unknown_144[16];
  Vector route_line;          // +160: from the slice's point to the next's.
  Vector next_point;          // +176
  Vector offset;              // +192: the body from the slice's point.
  RoutePosition here;         // +208: the vehicle's route position.
};

void FollowRoute(Guest& g, VehicleTrackState* status, Vehicle* vehicle, StatusLocals* t) {
  Memcpy(g, &t->here, &vehicle->route_position, uint32_t(sizeof(RoutePosition)));
  t->next.section = int16_t(t->here.section);
  t->next.slice = int16_t(t->here.slice);
  t->position = *BodyPosition(g, vehicle->dynamics.body);
  RoutePositionStep(g, &t->next, 1, -1);
  Place here;
  here.section = int16_t(t->here.section);
  here.slice = int16_t(t->here.slice);
  SlicePoint(g, &t->slice_point, 0, here);
  SlicePoint(g, &t->next_point, 0, t->next);
  Scalar(g);
  t->position.y = kZero;
  t->slice_point.y = kZero;
  t->next_point.y = kZero;

  Sub(g, &t->route_line, &t->next_point, &t->slice_point);
  const double length = Normalize(g, &status->route_direction, &t->route_line);
  Sub(g, &t->offset, &t->position, &t->slice_point);
  if (length == 0.0) {
    status->along = kZero;
  } else {
    status->along = float(Dot(g, &t->route_line, &t->offset) / length);
  }
  ScaleTo(g, &status->route_point, &status->route_direction, double(float(status->along)));
  Add(g, &status->route_point, &status->route_point, &t->slice_point);
  status->across = float(Direction(g, &t->cross, &status->route_point, &t->position));
  CrossW1(g, &t->cross, &t->route_line, &t->offset);
  if (t->cross.y < kZero) {
    status->across = status->across * kMinusOne;
  }
}

// Set past 45 degrees from facing back along the route, cleared within 60;
// a NaN leaves it.
void CheckWrongWay(Guest& g, VehicleTrackState* status, Vehicle* vehicle) {
  QuaternionXAxis(g, &status->heading, &vehicle->dynamics.body->rotation);
  status->heading.y = kZero;
  Normalize(g, &status->heading, &status->heading);
  const double facing = Dot(g, &status->heading, &status->route_direction);
  if (status->wrong_way != 0) {
    const float limit = -float(Cos(g, kWrongWayClear));
    if (facing > double(limit)) {
      status->wrong_way = 0;
    }
  } else {
    const float limit = -float(Cos(g, kWrongWaySet));
    if (facing < double(limit)) {
      status->wrong_way = 1;
    }
  }
}

// Power drops as the oil heats.
void UpdateEngineHeat(Guest& g, VehicleTrackState* status, Vehicle* vehicle, Car* car) {
  // An addon part heats as its From level (game/part_catalog.h).
  using launcher::parts::Kind;
  const int32_t id = int32_t(uint32_t(car->car_id));
  const int32_t stage = game::part_catalog::ShownLevel(id, Kind::kEngine, car->setup.engine_stage);
  const int32_t heat_setting = game::part_catalog::ShownLevel(id, Kind::kIntake, car->setup.intake_level);
  const float load = vehicle->dynamics.unknown_2224 / vehicle->car_data.drivetrain[1];
  const float water = status->water_temperature;
  const float oil = status->oil_temperature;
  const float load_squared = (load * kLoadScale) * (load * kLoadScale);
  const float stage_heat = (ToFloat(stage) - ToFloat(heat_setting)) + kStageOffset;
  const float heat = (load_squared * kHundredth) * kHundredth;
  const float water_rate = MulAdd(stage_heat, kWaterRate, kRateBase);
  const float oil_rate = MulAdd(stage_heat, kOilRate, kRateBase);
  const float water_target = MulAdd(heat, kWaterRise, kWaterBase);
  const float oil_target = MulAdd(heat, kOilRise, kWaterBase);
  status->water_temperature = MulAdd((water_target - water) * water_rate, kFrameTime, water);
  status->oil_temperature = MulAdd((oil_target - oil) * oil_rate, kFrameTime, oil);

  const float rpm = vehicle->dynamics.rpm;
  const float revs = NegMulSub(rpm, rpm, rpm) + rpm;
  const float rev_factor = std::sqrt(revs * kRpmScale);
  const double torque = double(game::VehicleEngineTorque(vehicle->dynamics, rpm));
  Scalar(g);
  const float cooling = kPowerHeat - status->oil_temperature;
  const float share = std::sqrt(float(torque / double(float(status->peak_torque))));
  status->power = (((share * rev_factor) * kPowerScale) * cooling) * kHundredth;
}

void UpdateFade(VehicleTrackState* status, Vehicle* vehicle) {
  game::VehicleDynamics& d = vehicle->dynamics;
  const float distance = d.speed * kFrameTime;
  const float heat_range = vehicle->car_data.brake_heat_limit - vehicle->car_data.brake_heat_start;
  const float wear = ((((heat_range * kHundredth) * kBrakeFade) * distance) * d.brake) * kHundredth;
  float brakes = d.brake_efficiency - wear;
  if (brakes < kBrakeFloor) {  // A NaN is kept.
    brakes = kBrakeFloor;
  }
  d.brake_efficiency = brakes;
  const float thinning = (status->oil_temperature * kOilFade) * kHundredth;
  float oil = d.oil_factor - thinning;
  if (oil < kOilFloor) {
    oil = kOilFloor;
  }
  d.oil_factor = oil;
}

}  // namespace

void VehicleStatusUpdate(Guest& g, VehicleTrackState* status, Vehicle* vehicle, Car* car,
                         bool count_distance) {
  GuestFrame<StatusLocals> t(g, 384);
  FollowRoute(g, status, vehicle, t.operator->());
  CheckWrongWay(g, status, vehicle);
  if (count_distance) {
    const float driven = (vehicle->dynamics.speed * kFrameTime) * kKilometer;
    status->odometer = status->odometer + driven;
    status->trip = status->trip + driven;
  }
  if (car != nullptr) {
    UpdateEngineHeat(g, status, vehicle, car);
  }
  UpdateFade(status, vehicle);
}

// --- The tick

// Two physics steps. Gear changes and the nitrous toggle act on the first
// step only.
void VehicleTick(Guest& g, Vehicle* vehicle, uint32_t racer, Car* car, bool count_distance) {
  VehicleTrackState* status = &vehicle->track_state;
  CarInput* input = At<CarInput>(*Element<u32_be>(kCarInputs, racer & 0xFF));
  Scalar(g);
  status->speed_kmh = vehicle->dynamics.speed * kKmhPerMs;
  status->section = vehicle->route_position.section;
  status->slice = vehicle->route_position.slice;
  for (int step = 0; step < 2; step++) {
    VehicleApplyInput(g, vehicle, input);
    input->flags = input->flags & ~CarInput::kOneShot;
    g.ctx.f1.f64 = double(float(*At<f32_be>(kStepLength)));
    VehiclePhysicsStep(g, reinterpret_cast<VehicleDynamics*>(vehicle), float(g.ctx.f1.f64));  // Vehicle::PhysicsStep
    UpdateRoutePositions(g, vehicle);
  }
  VehicleStatusUpdate(g, status, vehicle, car, count_distance);
}

// Each vehicle is constructed, then the block cleared, as the game does.
void VehiclesCreate(Guest& g) {
  Vehicles* all = At<Vehicles>(memory::OperatorNew(g, uint32_t(sizeof(Vehicles))));  // operator new
  if (all != nullptr) {
    for (Vehicle& vehicle : all->vehicles) {
      Construct(g, &vehicle);
    }
  }
  *At<u32_be>(game::kVehicles) = AddressOf(all);
  game::crt::FillMemory(guest::AddressOf(all), 0u, uint32_t(sizeof(Vehicles)));  // memset
}

void VehiclesDestroy(Guest& g) {
  if (Vehicles* all = At<Vehicles>(*At<u32_be>(game::kVehicles))) {
    DestroyAll(g, all);
    memory::OperatorDelete(g, all);  // operator delete
  }
  *At<u32_be>(game::kVehicles) = 0;
}

// Each wheel's route position also goes to the collision box's placed copy
// (its slot 20).
void LinkTrackPositions(Guest& g, Vehicle* vehicle) {
  game::CollisionObject* object = vehicle->dynamics.collision_object;
  void* box = game::CollisionShapeCurrent(g, &object->shape);
  vehicle->dynamics.route_position = AddressOf(&vehicle->route_position);
  for (uint32_t i = 0; i < Vehicle::kWheels; i++) {
    RoutePosition* position = &vehicle->wheel_route_positions[i];
    vehicle->dynamics.wheels[i].ground_handle = AddressOf(position);
    g.CallVirtual(box, game::kShapeSetTrackPosition, i, position);
  }
}

void VehicleRemoveFromWorld(Guest& g, Vehicle* vehicle) {
  vehicle->owner_flags = 0;
  if (game::CollisionObject* object = vehicle->dynamics.collision_object) {
    RemoveFromCollisionWorld(g, object);
    vehicle->dynamics.collision_object = nullptr;
  }
  if (void* other = At<void>(vehicle->dynamics.other_object)) {
    g.CallVirtual(other, guest::kDeletingDestructorSlot, 1);
  }
  vehicle->dynamics.other_object = 0;
}

}  // namespace game

// --- Placing on the route

namespace {

// Vehicle::PlaceOnRoute's frame.
struct PlaceLocals {
  Place back;               // +80: a slice back.
  uint8_t unknown_84[12];
  Vector side;              // +96
  Vector third_row;         // +112
  Vector up_row;            // +128
  Place on;                 // +144: a slice on.
  uint8_t unknown_148[12];
  Vector forward_row;       // +160
  Place place;              // +176
  uint8_t unknown_180[12];
  Vector edge_1;            // +192
  Vector edge_2;            // +208
  Vector position;          // +224
  Vector back_point;        // +240
  Vector on_point;          // +256
  Vector forward;           // +272
  Vector body_position;     // +288
  Vector no_spin;           // +304
  Vector rotation;          // +320
  Vector velocity;          // +336
  union {
    Matrix orientation;     // +352
    RoutePosition copy;
  };
};

// Made orthonormal on the vector unit, as the original does.
void RoadFrame(Guest& g, PlaceLocals* t, bool along) {
  Scalar(g);
  Vector forward;
  Vector across;
  if (along) {
    forward = Vector{t->on_point.x - t->back_point.x, t->on_point.y - t->back_point.y,
                     t->on_point.z - t->back_point.z, kOne};
    across = Vector{t->edge_1.x - t->edge_2.x, t->edge_1.y - t->edge_2.y,
                    t->edge_1.z - t->edge_2.z, kOne};
  } else {
    forward = Vector{t->back_point.x - t->on_point.x, t->back_point.y - t->on_point.y,
                     t->back_point.z - t->on_point.z, kOne};
    across = Vector{t->edge_2.x - t->edge_1.x, t->edge_2.y - t->edge_1.y,
                    t->edge_2.z - t->edge_1.z, kOne};
  }
  VectorMode mode(g);
  const simde__m128 f = Lanes(forward);
  const simde__m128 up = Cross(Lanes(across), f);
  const simde__m128 third = Cross(f, up);
  t->forward_row = FromLanes(Normalize(f));
  t->up_row = FromLanes(Normalize(up));
  t->third_row = FromLanes(Normalize(third));
}

// The point `distance` meters back from the route's last slice (sub_820FA7D8):
// a slice back for each 500 m, then along the line from that slice's point
// `which` (as SlicePoint) toward the one before it by what is left. Only x, y
// and z are written.
void RoutePointAlong(Guest& g, Vector* out, uint32_t which, double distance) {
  constexpr float kSliceSpan = 500.0f;
  namespace route = game::track_route;
  const auto* track = At<route::Route>(route::kRoute);
  int32_t index = int32_t(track->slice_total) - 1;
  double left = distance;
  while (left > double(kSliceSpan)) {
    left = double(float(left - double(kSliceSpan)));
    index--;
  }
  Vector here{0.0f, 0.0f, 0.0f, kOne};
  Vector before{0.0f, 0.0f, 0.0f, kOne};
  Vector toward;
  SlicePoint(g, &here, which, route::FromIndex(index));
  SlicePoint(g, &before, which, route::FromIndex(index - 1));
  route::UnitToward(g, &toward, *reinterpret_cast<const route::Point3*>(&before),
                    *reinterpret_cast<const route::Point3*>(&here));
  Scalar(g);
  out->x = here.x + float(double(toward.x) * left);
  out->y = here.y + float(double(toward.y) * left);
  out->z = here.z + float(double(toward.z) * left);
}

// Vehicle::PlaceOnRoute: `distance` nonzero places the car that far back from
// the route's end (RoutePointAlong) in place of at `at`'s slice.
void PlaceOnRoute(Guest& g, Vehicle* vehicle, const Place* at, double speed_kmh, double distance,
                  int32_t lane, bool along) {
  GuestFrame<PlaceLocals> t(g, 560);
  game::RigidBody* body = vehicle->dynamics.body;
  t->place = *at;
  t->back = *at;
  t->on = *at;
  RoutePositionStep(g, &t->back, -1, -1);
  RoutePositionStep(g, &t->on, 1, -1);
  vehicle->route_position.section = uint16_t(int16_t(at->section));
  vehicle->route_position.slice = uint16_t(int16_t(at->slice));
  game::RoutePositionInit(g, &vehicle->route_position);
  if (distance != 0.0) {
    RoutePointAlong(g, &vehicle->route_position.point, 3, distance);
  }

  Scalar(g);
  t->back_point.w = kOne;
  t->on_point.w = kOne;
  t->edge_1.w = kOne;
  t->edge_2.w = kOne;
  if (distance == 0.0) {
    SlicePoint(g, &t->back_point, 0, t->back);
    SlicePoint(g, &t->on_point, 0, t->on);
    SlicePoint(g, &t->edge_1, 1, t->place);
    SlicePoint(g, &t->edge_2, 2, t->place);
  } else {
    constexpr float kHalfLength = 2.5f;  // The back and front points, either side.
    RoutePointAlong(g, &t->back_point, 3, double(float(distance + double(kHalfLength))));
    RoutePointAlong(g, &t->on_point, 3, double(float(distance - double(kHalfLength))));
    RoutePointAlong(g, &t->edge_1, 1, distance);
    RoutePointAlong(g, &t->edge_2, 2, distance);
  }
  RoadFrame(g, t.operator->(), along);

  game::MatrixFromRows(&t->orientation, &t->forward_row, &t->up_row, &t->third_row,
                       At<Vector>(kOrientationRow));
  game::QuaternionFromMatrix(g, &t->rotation, &t->orientation);  // Quaternion::FromMatrix
  game::RigidBodySetOrientation(g, body, &t->rotation);             // RigidBody::SetRotation
  game::SyncVehicleFromBody(g, &vehicle->dynamics);
  game::CollisionObjectResetTransform(g, vehicle->dynamics.collision_object.get());

  Scalar(g);
  t->forward = Vector{t->forward_row.x, t->forward_row.y, t->forward_row.z, kOne};
  Vector* v = Scaled(g, &t->side, Scaled(g, &t->forward_row, &t->forward, speed_kmh),
                     double(kMetersPerKm));
  Scaled(g, &t->velocity, v, double(kPerHour));
  game::RigidBodySetVelocity(g, body, &t->velocity);

  Scalar(g);
  t->position.w = kZero;
  if (lane >= 0) {
    game::track_route::LanePoint(g, At<game::track_route::Route>(game::track_route::kRoute),
                                 &t->position, &t->back, lane);
  } else {
    const auto* route = At<game::track_route::Route>(game::track_route::kRoute);
    const game::track_route::Point3& center = route->SliceAt(t->back).center;
    t->position.x = center.x;
    t->position.y = center.y;
    t->position.z = center.z;
    t->position.w = kOne;
  }
  Scalar(g);
  t->body_position.x = t->position.x;
  t->body_position.w = kZero;
  t->body_position.y = t->position.y + kPlacingHeight;
  t->body_position.z = t->position.z;
  game::RigidBodySetPosition(g, body, &t->body_position);
  game::SyncVehicleFromBody(g, &vehicle->dynamics);
  game::CollisionObjectResetTransform(g, vehicle->dynamics.collision_object.get());

  for (RoutePosition& wheel : vehicle->wheel_route_positions) {
    Memcpy(g, &t->copy, &vehicle->route_position, uint32_t(sizeof(RoutePosition)));
    wheel.CopyFrom(t->copy);
  }
  Scalar(g);
  t->no_spin = Vector{kZero, kZero, kZero, kZero};
  game::RigidBodySetAngularVelocity(g, body, &t->no_spin);
}

}  // namespace

// --- Setting a vehicle up for a car

namespace {

// Shape::SetGroups: the vehicle's box gets the car's collision groups (+112).
void ShapeSetGroups(Shape* shape, uint32_t groups) { shape->unknown_112 = groups; }

// By the car's nitrous level.
using launcher::parts::stock::kNitrousLevels;
using launcher::parts::stock::kNitrousAmounts;
using launcher::parts::stock::kNitrousFactors;

// The original builds both tables on its frame (+96 and +128) and indexes
// them by the level unchecked: a level past them reads the frame's other
// words, as it does.
struct NitrousTables {
  guest::i32_be amounts[kNitrousLevels];
  uint8_t unknown_28[4];
  f32_be factors[kNitrousLevels];
};
GUEST_OFFSET(NitrousTables, factors, 32);
constexpr float kSettingStep = 0.1f;  // The car's byte +76 to the vehicle's value 2388.

// A reset keeps the body.
void SetUpForCar(Guest& g, Vehicle* vehicle, Car* car, bool reset) {
  guest::StackFrame frame(g.ctx, 224);  // The original's, for the nitrous tables.
  game::VehicleDynamics& d = vehicle->dynamics;
  const game::SpecBlock2* sheet = &car->setup.block2;
  vehicle->contact_flags = 0;
  vehicle->car = car;
  vehicle->owner_flags = car->unknown_3888;
  game::SetUpCarData(g, &vehicle->car_data, car);  // Vehicle::SetupFromCar
  ResetStatus(g, &vehicle->track_state, vehicle);
  if (reset) {
    game::ResetVehiclePhysics(g, &vehicle->dynamics, &vehicle->car_data, 7u);
  } else {
    game::SetUpVehiclePhysics(g, &vehicle->dynamics, &vehicle->car_data, 1, 7u);
  }
  LinkTrackPositions(g, vehicle);
  d.has_surfaces = 1;

  const int8_t value = int8_t(car->settings.levels[4]);
  Scalar(g);
  game::VehicleSetValue2388(&d, value == 0 ? double(kZero) : double(ToFloat(value) * kSettingStep),
                            uint8_t(value != 0));
  d.abs = int8_t(car->settings.levels[5]) != 0 ? 1 : 0;

  // An addon part's level reads as its From level (game/part_catalog.h).
  using launcher::parts::Kind;
  const int32_t car_id = int32_t(uint32_t(car->car_id));
  int32_t kind = 6;
  if (sheet->uses_car0_parts != 1) {
    kind = game::part_catalog::ShownLevel(car_id, Kind::kExhaust, car->setup.computer_level);
  }
  d.backfire_on = sheet->uses_car0_parts == 1 || kind >= 3 ? 1 : 0;
  d.unknown_2524 = kind;
  if (sheet->unknown_68[1] == 1) {  // A turbo engine (block 2's byte +69).
    if (game::part_catalog::ShownLevel(car_id, Kind::kEngine, car->setup.engine_stage) >= 8) {
      vehicle->car_data.blow_off = 1;
      if (!reset) {
        d.backfire_on = 1;
        d.unknown_2524 = kind >= 3 ? kind : 3;
      }
    } else {
      vehicle->car_data.blow_off = 0;
    }
  }
  d.flags = d.flags | 0x2;
  d.automatic = car->unknown_3892 != 0 ? 1 : 0;
  SetUpSurfaceGrip(g, vehicle, car);
  d.unknown_2380[0] = 1;
  d.unknown_2384 = 0;

  Scalar(g);
  NitrousTables* tables = At<NitrousTables>(frame.Local(96));
  for (int i = 0; i < kNitrousLevels; i++) {
    tables->amounts[i] = kNitrousAmounts[i];
    tables->factors[i] = kNitrousFactors[i];
  }
  const uint32_t at = uint32_t(car->setup.nitrous_level) * 4;
  if (const game::part_catalog::TuningRows* rows = game::part_catalog::RowsFor(*car, sheet->turbo != 0);
      rows && rows->rows[size_t(Kind::kNitrous)]) {
    // An addon nitrous part or a changed stock level: its amount and factor.
    const launcher::parts::EffectRow& row = *rows->rows[size_t(Kind::kNitrous)];
    d.nitrous_factor = row[2];
    d.nitrous_left = ToFloat(int32_t(row[1]));
  } else {
    d.nitrous_factor = *At<f32_be>(AddressOf(tables->factors) + at);
    d.nitrous_left = ToFloat(int32_t(*At<guest::i32_be>(AddressOf(tables->amounts) + at)));
  }
  if (uint32_t box = d.other_object) {
    const uint32_t flags = car->unknown_3888;
    const uint32_t groups = (flags & 0x4) ? 2 : (flags >> 1) & 1;
    ShapeSetGroups(At<game::Shape>(box), groups);
  }
}


}  // namespace

// --- The nearest human car

namespace {

constexpr int kNearestSlots = 7;

int32_t RacerCount(Guest& g) { return game::RaceRacerCount(); }
Vehicle* RacerVehicle(Guest& g, int32_t racer) { return game::RaceRacerVehicle(uint32_t(racer)); }

// The original's frame. The table has seven slots and the found list eight,
// but with more racers both run on over the slots after them (the found list,
// then the vectors and the caller's frame), as the original's do.
struct NearestEntry {
  f32_be distance;
  guest::i32_be racer;
};
GUEST_SIZE(NearestEntry, 8);

struct NearestLocals {
  Vector point;               // +80 (w 0.0)
  NearestEntry table[kNearestSlots];  // +96
  uint8_t unknown_152[8];
  guest::i32_be found[8];     // +160
  Vector to_body;             // +192
  Vector to_body_2;           // +208
};
GUEST_OFFSET(NearestLocals, table, 16);
GUEST_OFFSET(NearestLocals, found, 80);
GUEST_OFFSET(NearestLocals, to_body, 112);

NearestEntry* TableEntry(NearestLocals* t, int32_t i) {
  return At<NearestEntry>(AddressOf(t->table) + uint32_t(i) * uint32_t(sizeof(NearestEntry)));
}
guest::i32_be* FoundRacer(NearestLocals* t, int32_t i) {
  return At<guest::i32_be>(AddressOf(t->found) + uint32_t(i) * 4u);
}

// Human cars have in-world flags 0x1 or 0x80. As the game does, the table is
// sorted over the racers' count, not the cars found, so with fewer human cars
// than racers the unused (0.0, racer 0) pairs come first.
Vehicle* NearestHumanVehicle(Guest& g, const Vector* point, int32_t n) {
  GuestFrame<NearestLocals> t(g, 304);
  const int32_t count = RacerCount(g);
  for (int32_t i = 0; i < kNearestSlots; i++) {
    t->table[i].distance = kZero;
    t->table[i].racer = 0;
  }
  Scalar(g);
  t->point.w = kZero;
  t->point.z = point->z;
  t->point.x = point->x;
  t->point.y = point->y;

  int32_t found_count = 0;
  for (int32_t racer = 0; racer < count; racer++) {
    const uint32_t flags = RacerVehicle(g, racer)->owner_flags;
    if ((flags & 0x1) || (flags & 0x80)) {
      *FoundRacer(t.operator->(), found_count++) = racer;
    }
  }
  for (int32_t k = 0; k < found_count; k++) {
    const int32_t racer = *FoundRacer(t.operator->(), k);
    Vehicle* vehicle = RacerVehicle(g, racer);
    const Vector* position = BodyPosition(g, vehicle->dynamics.body);
    Scalar(g);
    game::vec::Difference(t->to_body_2, t->point, *position);
    position = BodyPosition(g, vehicle->dynamics.body);  // Read again, as the original.
    Scalar(g);
    game::vec::Difference(t->to_body, t->point, *position);
    NearestEntry* entry = TableEntry(t.operator->(), k);
    entry->distance = game::vec::Dot(t->to_body, t->to_body_2);
    entry->racer = racer;
  }
  for (int32_t i = 1; i <= found_count; i++) {
    NearestEntry* first = TableEntry(t.operator->(), i - 1);
    NearestEntry* nearest = first;
    for (int32_t j = i; j < count; j++) {
      NearestEntry* entry = TableEntry(t.operator->(), j);
      if (nearest->distance > entry->distance) {  // Ties and NaNs keep the one so far.
        nearest = entry;
      }
    }
    std::swap(*first, *nearest);  // Bit for bit, as the original's word copies.
  }
  return RacerVehicle(g, TableEntry(t.operator->(), n)->racer);
}

}  // namespace

// --- The overrides

#define SBX_VEHICLE_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();           \
  Guest g(ctx, base);

// Vehicle::Refresh
extern "C" GUEST_FUNC(sub_820BFF50) {
  SBX_VEHICLE_FALLBACK(sub_820BFF50)
  game::VehicleRefreshFromBody(g, &At<Vehicle>(ctx.r3.u32)->dynamics);
}

// Vehicles::DestroyAll
extern "C" GUEST_FUNC(sub_820C2000) {
  SBX_VEHICLE_FALLBACK(sub_820C2000)
  DestroyAll(g, At<Vehicles>(ctx.r3.u32));
}

// Vehicle::Construct
extern "C" GUEST_FUNC(sub_820C2EF8) {
  SBX_VEHICLE_FALLBACK(sub_820C2EF8)
  Vehicle* vehicle = At<Vehicle>(ctx.r3.u32);
  Construct(g, vehicle);
  ctx.r3.u64 = guest::AddressOf(vehicle);
}

// RoutePosition::Copy: r4 into r3.
extern "C" GUEST_FUNC(sub_820C1F70) {
  SBX_VEHICLE_FALLBACK(sub_820C1F70)
  At<RoutePosition>(ctx.r3.u32)->CopyFrom(*At<RoutePosition>(ctx.r4.u32));
}

// Vehicle::UpdateTrackPositions
extern "C" GUEST_FUNC(sub_820C1B98) {
  SBX_VEHICLE_FALLBACK(sub_820C1B98)
  UpdateRoutePositions(g, At<Vehicle>(ctx.r3.u32));
}

// Vehicle::RemoveFromWorld
extern "C" GUEST_FUNC(sub_820C1F00) {
  SBX_VEHICLE_FALLBACK(sub_820C1F00)
  VehicleRemoveFromWorld(g, At<Vehicle>(ctx.r3.u32));
}

// Matrix::FromRows
extern "C" GUEST_FUNC(sub_820BF9F0) {
  SBX_VEHICLE_FALLBACK(sub_820BF9F0)
  game::MatrixFromRows(At<Matrix>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
                       At<Vector>(ctx.r6.u32), At<Vector>(ctx.r7.u32));
}

// CameraCurve::Load
extern "C" GUEST_FUNC(sub_820BFB20) {
  SBX_VEHICLE_FALLBACK(sub_820BFB20)
  ctx.fpscr.disableFlushMode();
  LoadCameraCurve(At<game::CameraCurve>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// RoutePosition::Step
extern "C" GUEST_FUNC(sub_8216EE38) {
  SBX_VEHICLE_FALLBACK(sub_8216EE38)
  RoutePositionStep(g, At<Place>(ctx.r3.u32), ctx.r4.s32, int16_t(ctx.r5.u32));
}

// Vehicle::ApplyInput
extern "C" GUEST_FUNC(sub_820BFB68) {
  SBX_VEHICLE_FALLBACK(sub_820BFB68)
  game::VehicleApplyInput(g, At<Vehicle>(ctx.r3.u32), At<CarInput>(ctx.r4.u32));
}

// VehicleStatus::Update
extern "C" GUEST_FUNC(sub_820C2208) {
  SBX_VEHICLE_FALLBACK(sub_820C2208)
  game::VehicleStatusUpdate(g, At<VehicleTrackState>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32),
                            At<Car>(ctx.r5.u32), ctx.r6.u32 != 0);
}

// Vehicle::Tick: r4's low byte is the racer.
extern "C" GUEST_FUNC(sub_820C2E40) {
  SBX_VEHICLE_FALLBACK(sub_820C2E40)
  game::VehicleTick(g, At<Vehicle>(ctx.r3.u32), ctx.r4.u32, At<Car>(ctx.r5.u32), ctx.r6.u32 != 0);
}

// VehicleStatus::Reset
extern "C" GUEST_FUNC(sub_820BFA80) {
  SBX_VEHICLE_FALLBACK(sub_820BFA80)
  ResetStatus(g, At<VehicleTrackState>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32));
}

// Vehicle::LinkTrackPositions
extern "C" GUEST_FUNC(sub_820C1B28) {
  SBX_VEHICLE_FALLBACK(sub_820C1B28)
  LinkTrackPositions(g, At<Vehicle>(ctx.r3.u32));
}

// Vehicles::Create and Destroy
extern "C" GUEST_FUNC(sub_820C39E0) {
  SBX_VEHICLE_FALLBACK(sub_820C39E0)
  VehiclesCreate(g);
}

extern "C" GUEST_FUNC(sub_820C3988) {
  SBX_VEHICLE_FALLBACK(sub_820C3988)
  VehiclesDestroy(g);
}

// Route::PointAlong (RoutePointAlong): r3 the point out, r4 which slice point,
// f1 the distance back from the route's end.
extern "C" GUEST_FUNC(sub_820FA7D8) {
  SBX_VEHICLE_FALLBACK(sub_820FA7D8)
  RoutePointAlong(g, At<Vector>(ctx.r3.u32), ctx.r4.u32, ctx.f1.f64);
}

// Vehicle::PlaceOnRoute
void game::PlaceVehicleOnRoute(Guest& g, Vehicle* vehicle, const Place* place, double speed_kmh,
                               double distance, int32_t lane, bool along) {
  PlaceOnRoute(g, vehicle, place, speed_kmh, distance, lane, along);
}

// r4 the place, f1 the speed (km/h), f2 the distance back from the route's
// end (0.0: at the place), r6 the lane, r7 along.
extern "C" GUEST_FUNC(sub_820C3418) {
  SBX_VEHICLE_FALLBACK(sub_820C3418)
  game::PlaceVehicleOnRoute(g, At<Vehicle>(ctx.r3.u32), At<Place>(ctx.r4.u32), ctx.f1.f64,
                            ctx.f2.f64, ctx.r6.s32, ctx.r7.u32 != 0);
}

// Racers::NearestHumanVehicle. The original saves the caller's r23-r31 and its
// return address at the top of its frame, where the sort reads them as table
// entries past 16 racers: they're stored there as it does.
Vehicle* game::NearestHumanVehicleTo(Guest& g, const Vector* point, int32_t n) {
  PPCContext& ctx = g.ctx;
  const PPCRegister* saved[] = {&ctx.r23, &ctx.r24, &ctx.r25, &ctx.r26, &ctx.r27,
                                &ctx.r28, &ctx.r29, &ctx.r30, &ctx.r31};
  for (uint32_t i = 0; i < 9; i++) {
    *At<guest::be<uint64_t>>(ctx.r1.u32 - 80 + 8 * i) = saved[i]->u64;
  }
  *At<u32_be>(ctx.r1.u32 - 8) = uint32_t(ctx.lr);
  return NearestHumanVehicle(g, point, n);
}

extern "C" GUEST_FUNC(sub_820C2068) {
  SBX_VEHICLE_FALLBACK(sub_820C2068)
  ctx.r3.u64 = AddressOf(game::NearestHumanVehicleTo(g, At<Vector>(ctx.r3.u32), ctx.r4.s32));
}

// Vehicle::SetUp and ResetForCar
void game::VehicleSetUp(Guest& g, Vehicle* vehicle, Car* car) {
  SetUpForCar(g, vehicle, car, false);
}
void game::VehicleResetForCar(Guest& g, Vehicle* vehicle, Car* car) {
  SetUpForCar(g, vehicle, car, true);
}

extern "C" GUEST_FUNC(sub_820C2F70) {
  SBX_VEHICLE_FALLBACK(sub_820C2F70)
  game::VehicleSetUp(g, At<Vehicle>(ctx.r3.u32), At<Car>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820C31D0) {
  SBX_VEHICLE_FALLBACK(sub_820C31D0)
  game::VehicleResetForCar(g, At<Vehicle>(ctx.r3.u32), At<Car>(ctx.r4.u32));
}

// PowerCurve::ShiftPeak
void game::ShiftPowerCurvePeak(Guest& g, PowerCurve* curve, int32_t shift) {
  g.ctx.fpscr.disableFlushMode();
  PowerCurveShiftPeak(g, curve, shift);
}

// r3 is left as is; four callers return it.
extern "C" GUEST_FUNC(sub_820CDF98) {
  SBX_VEHICLE_FALLBACK(sub_820CDF98)
  game::ShiftPowerCurvePeak(g, At<game::PowerCurve>(ctx.r3.u32), ctx.r4.s32);
}

// PowerCurve::Build: r4 the torque curve's 33 numbers.
extern "C" GUEST_FUNC(sub_820CE1F0) {
  SBX_VEHICLE_FALLBACK(sub_820CE1F0)
  ctx.fpscr.disableFlushMode();
  PowerCurveBuild(g, At<game::PowerCurve>(ctx.r3.u32), At<f32_be>(ctx.r4.u32));
}

// PowerCurve::FromEngineStage, and Build from an engine stage (scale at +24,
// points from +28).
extern "C" GUEST_FUNC(sub_820CE5B0) {
  SBX_VEHICLE_FALLBACK(sub_820CE5B0)
  ctx.fpscr.disableFlushMode();
  PowerCurveFromEngineStage(g, At<game::PowerCurve>(ctx.r3.u32), At<game::EngineStage>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820CE3C0) {
  SBX_VEHICLE_FALLBACK(sub_820CE3C0)
  ctx.fpscr.disableFlushMode();
  const game::EngineStage* stage = At<game::EngineStage>(ctx.r4.u32);
  PowerCurveBuildFrom(g, At<game::PowerCurve>(ctx.r3.u32), stage->torque_curve, stage->torque);
}

// Vehicle::SetUpSurfaceGrip
extern "C" GUEST_FUNC(sub_820C1C20) {
  SBX_VEHICLE_FALLBACK(sub_820C1C20)
  ctx.fpscr.disableFlushMode();
  ctx.r3.u64 = AddressOf(SetUpSurfaceGrip(g, At<Vehicle>(ctx.r3.u32), At<Car>(ctx.r4.u32)));
}

// Vehicle::SlipWheelValue: f1 in and out.
double game::VehicleSlipWheel(Guest& g, Vehicle* vehicle, double speed) {
  g.ctx.fpscr.disableFlushMode();
  return double(VehicleSlipWheelValue(g, vehicle, speed));
}

extern "C" GUEST_FUNC(sub_820C0148) {
  SBX_VEHICLE_FALLBACK(sub_820C0148)
  ctx.f1.f64 = game::VehicleSlipWheel(g, At<Vehicle>(ctx.r3.u32), ctx.f1.f64);
}

// PowerCurve::FromEngine
void game::PowerCurveForEngine(Guest& g, PowerCurve* curve, const f32_be* engine) {
  g.ctx.fpscr.disableFlushMode();
  PowerCurveFromEngine(g, curve, engine);
}

extern "C" GUEST_FUNC(sub_820CE598) {
  SBX_VEHICLE_FALLBACK(sub_820CE598)
  game::PowerCurveForEngine(g, At<game::PowerCurve>(ctx.r3.u32), At<f32_be>(ctx.r4.u32));
}

// Vehicle::RequestShiftUp, RequestShiftDown, HoldGear
extern "C" GUEST_FUNC(sub_820AFF80) {
  SBX_VEHICLE_FALLBACK(sub_820AFF80)
  game::RequestShiftUp(At<VehicleDynamics>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820AFF90) {
  SBX_VEHICLE_FALLBACK(sub_820AFF90)
  game::RequestShiftDown(At<VehicleDynamics>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820AFFA0) {
  SBX_VEHICLE_FALLBACK(sub_820AFFA0)
  game::HoldGear(At<VehicleDynamics>(ctx.r3.u32));
}

// Vehicle::RampBrake, RampThrottle: r4 held (its low byte), f1 the step.
extern "C" GUEST_FUNC(sub_820B02C8) {
  SBX_VEHICLE_FALLBACK(sub_820B02C8)
  ctx.fpscr.disableFlushMode();
  game::RampBrake(*At<VehicleDynamics>(ctx.r3.u32), uint8_t(ctx.r4.u32) != 0, float(ctx.f1.f64));
}

extern "C" GUEST_FUNC(sub_820B0310) {
  SBX_VEHICLE_FALLBACK(sub_820B0310)
  ctx.fpscr.disableFlushMode();
  game::RampThrottle(*At<VehicleDynamics>(ctx.r3.u32), uint8_t(ctx.r4.u32) != 0, float(ctx.f1.f64));
}

// Vehicle::SteerWheel: f1 the target, f2 the step, f3 the sensitivity.
extern "C" GUEST_FUNC(sub_820B6008) {
  SBX_VEHICLE_FALLBACK(sub_820B6008)
  game::SteerWheel(g, *At<VehicleDynamics>(ctx.r3.u32), float(ctx.f1.f64), float(ctx.f2.f64),
                   float(ctx.f3.f64));
}

// Shape::SetGroups
extern "C" GUEST_FUNC(sub_820B9838) {
  SBX_VEHICLE_FALLBACK(sub_820B9838)
  ShapeSetGroups(At<Shape>(ctx.r3.u32), ctx.r4.u32);
}
