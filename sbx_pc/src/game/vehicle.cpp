// Vehicles (--native_vehicle): the per-tick input, physics steps and status,
// placing on the route, and construction and teardown.
//
// The physics step, the route positions' own update, the collision world,
// the vector library and the set-ups stay recompiled. Every float step is
// the original's, in its order (fused steps from a double fma, the vector
// unit's steps as simde operations under flush to zero), so replays play
// back the same.

#include "game/math.h"
#include "game/vehicle.h"

#include "base/settings.h"

#include <climits>
#include <cmath>
#include <utility>

#include <simde/x86/sse4.1.h>

SBX_SETTING_BOOL(native_vehicle, true, "Overrides", "Cars", "");

namespace {

using game::Car;
using game::CarInput;
using game::Matrix;
using game::RoutePosition;
using game::Vector;
using game::Vehicle;
using game::VehicleTrackState;
using game::Vehicles;
using game::track_route::Place;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::f32_be;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

bool On() { return SBX_GET(native_vehicle); }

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

// fmadds and fnmsubs, rounded once. Elsewhere never write a product and a
// sum in one expression: the compiler may fuse them, and each of the game's
// steps rounds on its own.
float MulAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
float MulSub(float a, float b, float c) { return float(std::fma(double(a), double(b), -double(c))); }
float NegMulSub(float a, float b, float c) {
  return -float(std::fma(double(a), double(b), -double(c)));
}

// Through a double, as the game does.
float ToFloat(int64_t value) { return float(double(value)); }

// Guest stack space for temporaries handed to recompiled callees, laid out
// as the original's frame (locals from +80).
template <typename T>
class GuestFrame {
 public:
  GuestFrame(Guest& g, uint32_t size) : frame_(g.ctx, size), locals_(At<T>(frame_.Local(80))) {
    static_assert(sizeof(T) <= 0x10000);
  }
  T* operator->() const { return locals_; }

 private:
  guest::StackFrame frame_;
  T* locals_;
};

// --- Recompiled functions

void ConstructDynamics(Guest& g, game::VehicleDynamics* d) { g.Call(sub_820B4160, d); }
void DestroyDynamics(Guest& g, game::VehicleDynamics* d) { g.Call(sub_820B0D58, d); }
void RefreshFromBody(Guest& g, game::VehicleDynamics* d) { g.Call(sub_820B6180, d); }
void ConstructCarData(Guest& g, game::CarData* data) { g.Call(sub_820AEE68, data); }
const Vector* BodyPosition(Guest& g, game::RigidBody* body) {
  return At<Vector>(g.Call(sub_82249148, body));
}
void UpdateRoutePosition(Guest& g, RoutePosition* position) { g.Call(sub_820F8350, position); }
void RemoveFromCollisionWorld(Guest& g, game::CollisionObject* object) {
  g.Call(sub_820B92D8, object);
}
// The C runtime's array destructor, last first.
template <typename T, size_t N>
void DestroyArray(Guest& g, T (&array)[N], uint32_t destructor) {
  g.Call(sub_820900C0, array, uint32_t(sizeof(T)), uint32_t(N), destructor);
}
constexpr uint32_t kRoutePositionDestructor = 0x821611F0;
void Memcpy(Guest& g, void* to, const void* from, uint32_t size) {
  g.Call(sub_8258CB90, to, from, size);
}
// The route's point of a slice: 0 its center, 1 and 2 its edges (x, y, z).
void SlicePoint(Guest& g, Vector* out, uint32_t which, const Place& place) {
  g.Call(sub_820F9648, out, which, int32_t(int16_t(place.section)), int32_t(int16_t(place.slice)));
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
  g.Call(sub_82291830, out, q);
  Scalar(g);
}
double Cos(Guest& g, double angle) {
  g.ctx.f1.f64 = angle;
  g.Call(sub_8258E218);
  Scalar(g);
  return g.ctx.f1.f64;
}

// --- The vector unit (flush to zero)

class VectorMode {
 public:
  explicit VectorMode(Guest& g) : g_(g) { g_.ctx.fpscr.enableFlushModeUnconditional(); }
  ~VectorMode() { g_.ctx.fpscr.disableFlushModeUnconditional(); }
  VectorMode(const VectorMode&) = delete;
  VectorMode& operator=(const VectorMode&) = delete;

 private:
  Guest& g_;
};

// x in the last lane, as the recompiled code holds it.
simde__m128 Lanes(const Vector& v) { return simde_mm_set_ps(v.x, v.y, v.z, v.w); }
Vector FromLanes(simde__m128 lanes) {
  alignas(16) float f[4];
  simde_mm_store_ps(f, lanes);
  return Vector{f[3], f[2], f[1], f[0]};
}
simde__m128 Splat(float value) { return simde_mm_set1_ps(value); }
// vmsum3fp, in every lane.
simde__m128 Dot3(simde__m128 a, simde__m128 b) { return simde_mm_dp_ps(a, b, 0xEF); }
// vnmsubfp: a multiply, a subtract, the sign flipped.
simde__m128 NegMulSub(simde__m128 a, simde__m128 b, simde__m128 c) {
  return simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(a, b), c),
                         simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))));
}
// vmaddfp: a multiply, then an add.
simde__m128 MulAdd(simde__m128 a, simde__m128 b, simde__m128 c) {
  return simde_mm_add_ps(simde_mm_mul_ps(a, b), c);
}
simde__m128 YZX(simde__m128 v) {
  return simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(v), 0x78));
}
simde__m128 ZXY(simde__m128 v) {
  return simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(v), 0x9C));
}
// -(a.YZX * b.ZXY - a.ZXY * b.YZX).
simde__m128 CrossLanes(simde__m128 a, simde__m128 b) {
  return NegMulSub(YZX(a), ZXY(b), simde_mm_mul_ps(ZXY(a), YZX(b)));
}
// A reciprocal square root estimate and one Newton step; a zero vector
// gives 0.0 in every lane.
simde__m128 NormalizedLanes(simde__m128 v) {
  const simde__m128 length_squared = Dot3(v, v);
  const simde__m128 estimate =
      simde_mm_div_ps(simde_mm_set1_ps(1), simde_mm_sqrt_ps(length_squared));
  const simde__m128 error = NegMulSub(simde_mm_mul_ps(length_squared, Splat(kHalf)),
                                      simde_mm_mul_ps(estimate, estimate), Splat(kHalf));
  const simde__m128 scaled = simde_mm_mul_ps(v, MulAdd(estimate, error, estimate));
  const simde__m128 zero = simde_mm_cmpeq_ps(length_squared, simde_mm_setzero_ps());
  return simde_mm_or_ps(simde_mm_andnot_ps(zero, scaled), simde_mm_and_ps(zero, length_squared));
}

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
  const uint32_t masks = g.Call(sub_8213BDF8, &t->branch_kind);  // AiPath::BranchMasksFor
  place->slice = int16_t(uint16_t(int16_t(place->slice)) + uint16_t(slices));
  g.Call(sub_820F9EC8, track_route::kRoute, place, masks);  // TrackRoute::Normalize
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

// Each wheel's route position also goes to the collision box's placed copy
// (its slot 20).
void LinkTrackPositions(Guest& g, Vehicle* vehicle) {
  game::CollisionObject* object = vehicle->dynamics.collision_object;
  void* box = At<void>(g.Call(sub_820BAC88, &object->shape));  // CollisionShape::Current
  vehicle->dynamics.route_position = AddressOf(&vehicle->route_position);
  for (uint32_t i = 0; i < Vehicle::kWheels; i++) {
    RoutePosition* position = &vehicle->wheel_route_positions[i];
    vehicle->dynamics.wheels[i].ground_handle = AddressOf(position);
    g.CallVirtual(box, 20, i, position);
  }
}

void RemoveFromWorld(Guest& g, Vehicle* vehicle) {
  vehicle->in_world = 0;
  if (game::CollisionObject* object = vehicle->dynamics.collision_object) {
    RemoveFromCollisionWorld(g, object);
    vehicle->dynamics.collision_object = nullptr;
  }
  if (void* other = At<void>(vehicle->dynamics.other_object)) {
    g.CallVirtual(other, 0, 1u);  // Deleting destructor.
  }
  vehicle->dynamics.other_object = 0;
}

void DestroyAll(Guest& g, Vehicles* all) {
  for (int i = Vehicles::kCount - 1; i >= 0; i--) {
    Vehicle& vehicle = all->vehicles[i];
    DestroyArray(g, vehicle.wheel_route_positions, kRoutePositionDestructor);
    DestroyDynamics(g, &vehicle.dynamics);
  }
}

// Each vehicle is constructed, then the block cleared, as the game does.
void CreateVehicles(Guest& g) {
  Vehicles* all = At<Vehicles>(g.Call(sub_8258C000, uint32_t(sizeof(Vehicles))));  // operator new
  if (all != nullptr) {
    for (Vehicle& vehicle : all->vehicles) {
      Construct(g, &vehicle);
    }
  }
  *At<u32_be>(game::kVehicles) = AddressOf(all);
  g.Call(sub_8258C950, all, 0u, uint32_t(sizeof(Vehicles)));  // memset
}

void DestroyVehicles(Guest& g) {
  if (Vehicles* all = At<Vehicles>(*At<u32_be>(game::kVehicles))) {
    DestroyAll(g, all);
    g.Call(sub_8258C868, all);  // operator delete
  }
  *At<u32_be>(game::kVehicles) = 0;
}

// --- The power curve

constexpr float kCurveStep = 400.0f;             // 0x820032F4: rpm between the curve's points.
constexpr float kPeakShiftStep = 100.0f;         // 0x82002A10
constexpr float kPowerFactor = 0.00014247585f;   // 0x82003360: torque times rpm to power.
constexpr float kLowestPeakRpm = 800.0f;         // 0x82003364
constexpr float kLeastPoint = 0.01f;             // 0x820021EC

// fctiwz: saturating, a NaN gives the lowest value.
int32_t TruncateToInt32(double x) {
  if (std::isnan(x)) {
    return INT32_MIN;
  }
  if (x >= double(INT32_MAX)) {
    return INT32_MAX;
  }
  return simde_mm_cvttsd_si32(simde_mm_load_sd(&x));
}

// A negative point reaches the words before the curve, as the game does.
const f32_be* TorqueOfPoint(const game::PowerCurve* curve, int32_t point) {
  return At<f32_be>(AddressOf(curve->points) + uint32_t(point) * 16 + 4);
}

// PowerCurve::ShiftPeak: moves the torque peak by `shift` steps of 100 rpm and
// remaps the rpm axis around it. At most 32 points; the adapter runs the
// original past that.
void PowerCurveShiftPeak(game::PowerCurve* curve, int32_t shift) {
  struct RemappedPoint {
    float rpm;
    float torque;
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
  RemappedPoint remapped[game::PowerCurve::kPoints];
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
    remapped[i].rpm = rpm + kCurveStep;
    remapped[i].torque = curve->points[i].torque;
  }

  // Each point's torque at its rpm along the remapped axis.
  for (int32_t j = 0; j < count; j++) {
    const float rpm = curve->points[j].rpm;
    float torque = curve->points[j].torque;
    const int32_t points = curve->point_count;
    for (int32_t k = 1; k < points; k++) {
      const RemappedPoint& low = remapped[k - 1];
      const RemappedPoint& high = remapped[k];
      if (!(low.rpm > rpm) && rpm < high.rpm) {
        const float along = (rpm - low.rpm) / (high.rpm - low.rpm);
        torque = MulAdd(along, high.torque - low.torque, low.torque);
        break;
      }
    }
    game::PowerCurvePoint& shifted = curve->shifted[j];
    shifted.torque = torque;
    shifted.rpm = rpm;
    const float power = torque * rpm * kPowerFactor;
    shifted.power = power;
    if (curve->most_power < power) {
      curve->most_power = power;
      curve->most_power_rpm = shifted.rpm;
    }
  }
}

// PowerCurve::Build: a point every 400 rpm. Points below 0.01 are carried on
// from the two before. The engine's numbers (Build) have the scale after the
// points, an engine stage's (FromEngineStage) before them.
void PowerCurveBuildFrom(game::PowerCurve* curve, const f32_be* torque_curve, const f32_be& scale) {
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
  curve->shift_down_most = TruncateToInt32(double((curve->lowest_rpm - peak.rpm) * kLeastPoint));
  curve->shift_up_most = TruncateToInt32(double((curve->rev_limit - peak.rpm) * kLeastPoint));
  if (curve->shift_down_most < -kMostShift) {
    curve->shift_down_most = -kMostShift;
  }
  if (curve->shift_up_most > kMostShift) {
    curve->shift_up_most = kMostShift;
  }
  PowerCurveShiftPeak(curve, 0);
}

void PowerCurveBuild(game::PowerCurve* curve, const f32_be* torque_curve) {
  PowerCurveBuildFrom(curve, torque_curve, torque_curve[game::PowerCurve::kPoints]);
}

// PowerCurve::FromEngineStage
void PowerCurveFromEngineStage(game::PowerCurve* curve, const game::EngineStage* stage) {
  curve->rev_limit = stage->rev_limit;
  PowerCurveBuildFrom(curve, stage->torque_curve, stage->torque);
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
      g.Call(sub_8258CB90, record, &r, uint32_t(sizeof(game::SurfaceGrip)));  // memcpy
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
  PowerCurveBuild(curve, &engine[6]);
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
  PowerCurveShiftPeak(&t->curve, 0);
  status->peak_torque = t->curve.peak_torque;
}

}  // namespace

namespace game {

void PowerCurveFromStage(Guest& g, PowerCurve* curve, const EngineStage* stage) {
  g.ctx.fpscr.disableFlushMode();
  ::PowerCurveFromEngineStage(curve, stage);
}

void PowerCurveShift(Guest& g, PowerCurve* curve, int32_t shift) {
  g.ctx.fpscr.disableFlushMode();
  ::PowerCurveShiftPeak(curve, shift);
}

// --- The input

namespace {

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
    g.ctx.f1.f64 = double(steering);
    g.ctx.f2.f64 = double(step);
    g.ctx.f3.f64 = double(rate);
    g.Call(sub_820B5E70, vehicle, uint32_t(full_left), uint32_t(full_right));  // Vehicle::SteerTowards
  } else if (kind == CarInput::kWheel) {
    g.ctx.f1.f64 = double(ToFloat(input->steering) * kInputScale);
    g.ctx.f2.f64 = double(step);
    g.ctx.f3.f64 = double(SteeringRate(input->steering_feel));
    g.Call(sub_820B6008, vehicle);  // Vehicle::SteerWheel
  } else if (kind == CarInput::kAiDriver) {
    g.ctx.f1.f64 = double(ToFloat(input->steering) * kInputScale);
    g.ctx.f2.f64 = double(step);
    g.Call(sub_820B3BA8, vehicle);  // Vehicle::SetSteering
  }
  Scalar(g);
}

void Pedal(Guest& g, Vehicle* vehicle, bool ramped, int16_t value, int8_t setting, float step,
           PPCFunc* ramp, PPCFunc* set) {
  if (ramped) {
    g.ctx.f1.f64 = double(PedalRate(setting, step));
    g.Call(ramp, vehicle, uint32_t(uint16_t(value) == 32767));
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
        sub_820B02C8, sub_820B3CA0);  // Vehicle::RampBrake, SetBrake
  Pedal(g, vehicle, input->flags & CarInput::kRampedThrottle, input->throttle,
        input->throttle_feel, step, sub_820B0310, sub_820B3D00);  // RampThrottle, SetThrottle

  if (input->flags & CarInput::kRampedHandbrake) {
    g.ctx.f1.f64 = double(step * kTwo);
    g.Call(sub_820B03A8, vehicle, uint32_t(uint16_t(input->handbrake) == 32767));  // RampHandbrake
  } else {
    g.ctx.f1.f64 = double(ToFloat(input->handbrake));
    g.Call(sub_820B3CD0, vehicle);  // Vehicle::SetHandbrake
  }
  Scalar(g);

  g.ctx.f1.f64 = double(step);
  g.Call(sub_820B0360, vehicle, uint32_t((input->flags & CarInput::kReverse) != 0));  // RampReverseThrottle
  Scalar(g);

  if (vehicle->dynamics.automatic) {
    if (input->flags & CarInput::kShift2000) {
      g.Call(sub_820AFFA0, vehicle);
    }
  } else if (input->flags & CarInput::kShiftUp) {
    g.Call(sub_820AFF80, vehicle);  // Vehicle::RequestShiftUp
  } else if (input->flags & CarInput::kShiftDown) {
    g.Call(sub_820AFF90, vehicle);  // Vehicle::RequestShiftDown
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
  const int32_t stage = car->setup.engine_stage;
  const int32_t heat_setting = car->setup.intake_level;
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
  g.ctx.f1.f64 = double(rpm);
  g.Call(sub_820AFFB0, vehicle);  // Vehicle::EngineTorque at the rpm
  const double torque = g.ctx.f1.f64;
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
    g.Call(sub_820B6330, vehicle);  // Vehicle::PhysicsStep
    UpdateRoutePositions(g, vehicle);
  }
  VehicleStatusUpdate(g, status, vehicle, car, count_distance);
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
  const simde__m128 up = CrossLanes(Lanes(across), f);
  const simde__m128 third = CrossLanes(f, up);
  t->forward_row = FromLanes(NormalizedLanes(f));
  t->up_row = FromLanes(NormalizedLanes(up));
  t->third_row = FromLanes(NormalizedLanes(third));
}

// Vehicle::PlaceOnRoute: an offset across the road isn't supported here; the
// caller runs the original for it.
void PlaceOnRoute(Guest& g, Vehicle* vehicle, const Place* at, double speed_kmh, int32_t lane,
                  bool along) {
  GuestFrame<PlaceLocals> t(g, 560);
  game::RigidBody* body = vehicle->dynamics.body;
  t->place = *at;
  t->back = *at;
  t->on = *at;
  RoutePositionStep(g, &t->back, -1, -1);
  RoutePositionStep(g, &t->on, 1, -1);
  vehicle->route_position.section = uint16_t(int16_t(at->section));
  vehicle->route_position.slice = uint16_t(int16_t(at->slice));
  g.Call(sub_820F8458, &vehicle->route_position);  // TrackPosition::Init

  Scalar(g);
  t->back_point.w = kOne;
  t->on_point.w = kOne;
  t->edge_1.w = kOne;
  t->edge_2.w = kOne;
  SlicePoint(g, &t->back_point, 0, t->back);
  SlicePoint(g, &t->on_point, 0, t->on);
  SlicePoint(g, &t->edge_1, 1, t->place);
  SlicePoint(g, &t->edge_2, 2, t->place);
  RoadFrame(g, t.operator->(), along);

  game::MatrixFromRows(&t->orientation, &t->forward_row, &t->up_row, &t->third_row,
                       At<Vector>(kOrientationRow));
  g.Call(sub_82291518, &t->rotation, &t->orientation);  // Quaternion::FromMatrix
  g.Call(sub_820B7088, body, &t->rotation);             // RigidBody::SetRotation
  g.Call(sub_820B12B0, vehicle);                        // Vehicle::SyncFromBody
  g.Call(sub_820B7838, vehicle->dynamics.collision_object.get());  // CollisionObject::ResetTransform

  Scalar(g);
  t->forward = Vector{t->forward_row.x, t->forward_row.y, t->forward_row.z, kOne};
  Vector* v = Scaled(g, &t->side, Scaled(g, &t->forward_row, &t->forward, speed_kmh),
                     double(kMetersPerKm));
  Scaled(g, &t->velocity, v, double(kPerHour));
  g.Call(sub_820B70D8, body, &t->velocity);  // RigidBody::SetVelocity

  Scalar(g);
  t->position.w = kZero;
  if (lane >= 0) {
    g.Call(sub_820F8548, game::track_route::kRoute, &t->position, &t->back, lane);  // TrackRoute::LanePoint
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
  g.Call(sub_820B65A8, body, &t->body_position);  // RigidBody::SetPosition
  g.Call(sub_820B12B0, vehicle);                  // Vehicle::SyncFromBody
  g.Call(sub_820B7838, vehicle->dynamics.collision_object.get());

  for (RoutePosition& wheel : vehicle->wheel_route_positions) {
    Memcpy(g, &t->copy, &vehicle->route_position, uint32_t(sizeof(RoutePosition)));
    wheel.CopyFrom(t->copy);
  }
  Scalar(g);
  t->no_spin = Vector{kZero, kZero, kZero, kZero};
  g.Call(sub_820B73A0, body, &t->no_spin);  // RigidBody::SetAngularVelocity
}

}  // namespace

// --- Setting a vehicle up for a car

namespace {

// By the car's nitrous level.
constexpr int kNitrousLevels = 7;
constexpr int32_t kNitrousAmounts[kNitrousLevels] = {0, 300, 360, 420, 480, 540, 600};
constexpr float kNitrousFactors[kNitrousLevels] = {1.0f, 1.5f, 1.55f, 1.6f, 1.65f, 1.7f, 1.75f};
constexpr float kSettingStep = 0.1f;  // The car's byte +76 to the vehicle's value 2388.

// A reset keeps the body.
void SetUpForCar(Guest& g, Vehicle* vehicle, Car* car, bool reset) {
  game::VehicleDynamics& d = vehicle->dynamics;
  const game::SpecBlock2* sheet = &car->setup.block2;
  vehicle->contact_flags = 0;
  vehicle->car = car;
  vehicle->in_world = car->unknown_3888;
  g.Call(sub_820C2608, &vehicle->car_data, car);  // Vehicle::SetupFromCar
  ResetStatus(g, &vehicle->track_state, vehicle);
  if (reset) {
    g.Call(sub_820B59A0, vehicle, &vehicle->car_data, 7u);  // Vehicle::ResetPhysics
  } else {
    g.Call(sub_820B5508, vehicle, &vehicle->car_data, 1u, 7u);  // Vehicle::SetUpPhysics
  }
  LinkTrackPositions(g, vehicle);
  d.has_surfaces = 1;

  const int8_t value = int8_t(car->settings.levels[4]);
  Scalar(g);
  g.ctx.f1.f64 = value == 0 ? double(kZero) : double(ToFloat(value) * kSettingStep);
  g.Call(sub_820B3AB8, vehicle, uint32_t(value != 0));  // Vehicle::SetValue2388
  d.abs = int8_t(car->settings.levels[5]) != 0 ? 1 : 0;

  int32_t kind = 6;
  if (sheet->uses_car0_parts != 1) {
    kind = car->setup.computer_level;
  }
  d.backfire_on = sheet->uses_car0_parts == 1 || kind >= 3 ? 1 : 0;
  d.unknown_2524 = kind;
  if (sheet->unknown_68[1] == 1) {  // A turbo engine (block 2's byte +69).
    if (car->setup.engine_stage >= 8) {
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
  const int32_t level = car->setup.nitrous_level;
  d.nitrous_factor = kNitrousFactors[level];
  d.nitrous_left = ToFloat(kNitrousAmounts[level]);
  if (uint32_t box = d.other_object) {
    const uint32_t flags = car->unknown_3888;
    const uint32_t groups = (flags & 0x4) ? 2 : (flags >> 1) & 1;
    g.Call(sub_820B9838, box, groups);  // Set collision groups.
  }
}

bool NitrousLevelKnown(const Car* car) {
  return car->setup.nitrous_level >= 0 && car->setup.nitrous_level < kNitrousLevels;
}

}  // namespace

// --- The nearest human car

namespace {

constexpr int kNearestSlots = 7;

int32_t RacerCount(Guest& g) { return game::RaceRacerCount(); }
Vehicle* RacerVehicle(Guest& g, int32_t racer) { return At<Vehicle>(g.Call(sub_8216E420, racer)); }

struct NearestLocals {
  Vector point;               // +80 (w 0.0)
  uint8_t unknown_96[96];
  Vector to_body;             // +192
  Vector to_body_2;           // +208
};

// Human cars have in-world flags 0x1 or 0x80. As the game does, the table is
// sorted over the racers' count, not the cars found, so with fewer human cars
// than racers the unused (0.0, racer 0) pairs come first. Past seven racers
// the caller runs the original.
Vehicle* NearestHumanVehicle(Guest& g, const Vector* point, int32_t n) {
  const int32_t count = RacerCount(g);
  struct Entry {
    float distance;
    int32_t racer;
  };
  Entry table[kNearestSlots];
  for (Entry& entry : table) {
    entry = {kZero, 0};
  }
  GuestFrame<NearestLocals> t(g, 304);
  Scalar(g);
  t->point.w = kZero;
  t->point.z = point->z;
  t->point.x = point->x;
  t->point.y = point->y;

  int32_t found[kNearestSlots];
  int32_t found_count = 0;
  for (int32_t racer = 0; racer < count; racer++) {
    const uint32_t flags = RacerVehicle(g, racer)->in_world;
    if ((flags & 0x1) || (flags & 0x80)) {
      found[found_count++] = racer;
    }
  }
  for (int32_t k = 0; k < found_count; k++) {
    Vehicle* vehicle = RacerVehicle(g, found[k]);
    const Vector* position = BodyPosition(g, vehicle->dynamics.body);
    Scalar(g);
    game::vec::Difference(t->to_body_2, t->point, *position);
    position = BodyPosition(g, vehicle->dynamics.body);  // Read again, as the original.
    Scalar(g);
    game::vec::Difference(t->to_body, t->point, *position);
    table[k] = {game::vec::Dot(t->to_body, t->to_body_2), found[k]};
  }
  for (int32_t i = 1; i <= found_count; i++) {
    Entry* nearest = &table[i - 1];
    for (int32_t j = i; j < count; j++) {
      if (nearest->distance > table[j].distance) {  // Ties and NaNs keep the one so far.
        nearest = &table[j];
      }
    }
    std::swap(table[i - 1], *nearest);
  }
  return RacerVehicle(g, table[n].racer);
}

}  // namespace

// --- The overrides

#define SBX_VEHICLE_FALLBACK(name) \
  REX_FUNC_PROLOGUE();             \
  if (!On()) {                     \
    __imp__##name(ctx, base);      \
    return;                        \
  }                                \
  Guest g(ctx, base);

// Vehicle::Refresh
extern "C" REX_FUNC(sub_820BFF50) {
  SBX_VEHICLE_FALLBACK(sub_820BFF50)
  RefreshFromBody(g, &At<Vehicle>(ctx.r3.u32)->dynamics);
}

// Vehicles::DestroyAll
extern "C" REX_FUNC(sub_820C2000) {
  SBX_VEHICLE_FALLBACK(sub_820C2000)
  DestroyAll(g, At<Vehicles>(ctx.r3.u32));
}

// Vehicle::Construct
extern "C" REX_FUNC(sub_820C2EF8) {
  SBX_VEHICLE_FALLBACK(sub_820C2EF8)
  Vehicle* vehicle = At<Vehicle>(ctx.r3.u32);
  Construct(g, vehicle);
  ctx.r3.u64 = guest::AddressOf(vehicle);
}

// RoutePosition::Copy: r4 into r3.
extern "C" REX_FUNC(sub_820C1F70) {
  SBX_VEHICLE_FALLBACK(sub_820C1F70)
  At<RoutePosition>(ctx.r3.u32)->CopyFrom(*At<RoutePosition>(ctx.r4.u32));
}

// Vehicle::UpdateTrackPositions
extern "C" REX_FUNC(sub_820C1B98) {
  SBX_VEHICLE_FALLBACK(sub_820C1B98)
  UpdateRoutePositions(g, At<Vehicle>(ctx.r3.u32));
}

// Vehicle::RemoveFromWorld
extern "C" REX_FUNC(sub_820C1F00) {
  SBX_VEHICLE_FALLBACK(sub_820C1F00)
  RemoveFromWorld(g, At<Vehicle>(ctx.r3.u32));
}

// Matrix::FromRows
extern "C" REX_FUNC(sub_820BF9F0) {
  SBX_VEHICLE_FALLBACK(sub_820BF9F0)
  game::MatrixFromRows(At<Matrix>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
                       At<Vector>(ctx.r6.u32), At<Vector>(ctx.r7.u32));
}

// CameraCurve::Load
extern "C" REX_FUNC(sub_820BFB20) {
  SBX_VEHICLE_FALLBACK(sub_820BFB20)
  ctx.fpscr.disableFlushMode();
  LoadCameraCurve(At<game::CameraCurve>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// RoutePosition::Step
extern "C" REX_FUNC(sub_8216EE38) {
  SBX_VEHICLE_FALLBACK(sub_8216EE38)
  RoutePositionStep(g, At<Place>(ctx.r3.u32), ctx.r4.s32, int16_t(ctx.r5.u32));
}

// Vehicle::ApplyInput
extern "C" REX_FUNC(sub_820BFB68) {
  SBX_VEHICLE_FALLBACK(sub_820BFB68)
  game::VehicleApplyInput(g, At<Vehicle>(ctx.r3.u32), At<CarInput>(ctx.r4.u32));
}

// VehicleStatus::Update
extern "C" REX_FUNC(sub_820C2208) {
  SBX_VEHICLE_FALLBACK(sub_820C2208)
  game::VehicleStatusUpdate(g, At<VehicleTrackState>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32),
                            At<Car>(ctx.r5.u32), ctx.r6.u32 != 0);
}

// Vehicle::Tick: r4's low byte is the racer.
extern "C" REX_FUNC(sub_820C2E40) {
  SBX_VEHICLE_FALLBACK(sub_820C2E40)
  game::VehicleTick(g, At<Vehicle>(ctx.r3.u32), ctx.r4.u32, At<Car>(ctx.r5.u32), ctx.r6.u32 != 0);
}

// VehicleStatus::Reset
extern "C" REX_FUNC(sub_820BFA80) {
  SBX_VEHICLE_FALLBACK(sub_820BFA80)
  ResetStatus(g, At<VehicleTrackState>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32));
}

// Vehicle::LinkTrackPositions
extern "C" REX_FUNC(sub_820C1B28) {
  SBX_VEHICLE_FALLBACK(sub_820C1B28)
  LinkTrackPositions(g, At<Vehicle>(ctx.r3.u32));
}

// Vehicles::Create and Destroy
extern "C" REX_FUNC(sub_820C39E0) {
  SBX_VEHICLE_FALLBACK(sub_820C39E0)
  CreateVehicles(g);
}

extern "C" REX_FUNC(sub_820C3988) {
  SBX_VEHICLE_FALLBACK(sub_820C3988)
  DestroyVehicles(g);
}

// Vehicle::PlaceOnRoute: f2 is an offset across the road; with one (never in
// play) the original runs.
extern "C" REX_FUNC(sub_820C3418) {
  SBX_VEHICLE_FALLBACK(sub_820C3418)
  if (!(ctx.f2.f64 == 0.0)) {
    __imp__sub_820C3418(ctx, base);
    return;
  }
  PlaceOnRoute(g, At<Vehicle>(ctx.r3.u32), At<Place>(ctx.r4.u32), ctx.f1.f64, ctx.r6.s32,
               ctx.r7.u32 != 0);
}

// Racers::NearestHumanVehicle
extern "C" REX_FUNC(sub_820C2068) {
  SBX_VEHICLE_FALLBACK(sub_820C2068)
  const int32_t n = ctx.r4.s32;
  const uint32_t point = ctx.r3.u32;
  const int32_t count = At<game::RaceRacers>(*At<u32_be>(game::kRaceRacers))->count;
  if (count > kNearestSlots || n < 0 || n >= kNearestSlots) {
    __imp__sub_820C2068(ctx, base);
    return;
  }
  ctx.r3.u64 = AddressOf(NearestHumanVehicle(g, At<Vector>(point), n));
}

// Vehicle::SetUp and ResetForCar: a nitrous level past the table (never in
// play) runs the original.
extern "C" REX_FUNC(sub_820C2F70) {
  SBX_VEHICLE_FALLBACK(sub_820C2F70)
  Car* car = At<Car>(ctx.r4.u32);
  if (!NitrousLevelKnown(car)) {
    __imp__sub_820C2F70(ctx, base);
    return;
  }
  SetUpForCar(g, At<Vehicle>(ctx.r3.u32), car, false);
}

extern "C" REX_FUNC(sub_820C31D0) {
  SBX_VEHICLE_FALLBACK(sub_820C31D0)
  Car* car = At<Car>(ctx.r4.u32);
  if (!NitrousLevelKnown(car)) {
    __imp__sub_820C31D0(ctx, base);
    return;
  }
  SetUpForCar(g, At<Vehicle>(ctx.r3.u32), car, true);
}

// PowerCurve::ShiftPeak: r3 is left as is; four callers return it. Past 32
// points the original runs, writing past its table.
extern "C" REX_FUNC(sub_820CDF98) {
  SBX_VEHICLE_FALLBACK(sub_820CDF98)
  game::PowerCurve* curve = At<game::PowerCurve>(ctx.r3.u32);
  if (int32_t(curve->point_count) > game::PowerCurve::kPoints) {
    __imp__sub_820CDF98(ctx, base);
    return;
  }
  ctx.fpscr.disableFlushMode();
  PowerCurveShiftPeak(curve, ctx.r4.s32);
}

// PowerCurve::Build: r4 the torque curve's 33 numbers.
extern "C" REX_FUNC(sub_820CE1F0) {
  SBX_VEHICLE_FALLBACK(sub_820CE1F0)
  ctx.fpscr.disableFlushMode();
  PowerCurveBuild(At<game::PowerCurve>(ctx.r3.u32), At<f32_be>(ctx.r4.u32));
}

// PowerCurve::FromEngineStage, and Build from an engine stage (scale at +24,
// points from +28).
extern "C" REX_FUNC(sub_820CE5B0) {
  SBX_VEHICLE_FALLBACK(sub_820CE5B0)
  ctx.fpscr.disableFlushMode();
  PowerCurveFromEngineStage(At<game::PowerCurve>(ctx.r3.u32), At<game::EngineStage>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_820CE3C0) {
  SBX_VEHICLE_FALLBACK(sub_820CE3C0)
  ctx.fpscr.disableFlushMode();
  const game::EngineStage* stage = At<game::EngineStage>(ctx.r4.u32);
  PowerCurveBuildFrom(At<game::PowerCurve>(ctx.r3.u32), stage->torque_curve, stage->torque);
}

// Vehicle::SetUpSurfaceGrip
extern "C" REX_FUNC(sub_820C1C20) {
  SBX_VEHICLE_FALLBACK(sub_820C1C20)
  ctx.fpscr.disableFlushMode();
  ctx.r3.u64 = AddressOf(SetUpSurfaceGrip(g, At<Vehicle>(ctx.r3.u32), At<Car>(ctx.r4.u32)));
}

// Vehicle::SlipWheelValue
extern "C" REX_FUNC(sub_820C0148) {
  SBX_VEHICLE_FALLBACK(sub_820C0148)
  ctx.fpscr.disableFlushMode();
  ctx.f1.f64 = double(VehicleSlipWheelValue(g, At<Vehicle>(ctx.r3.u32), ctx.f1.f64));
}

// PowerCurve::FromEngine
extern "C" REX_FUNC(sub_820CE598) {
  SBX_VEHICLE_FALLBACK(sub_820CE598)
  ctx.fpscr.disableFlushMode();
  PowerCurveFromEngine(g, At<game::PowerCurve>(ctx.r3.u32), At<f32_be>(ctx.r4.u32));
}
