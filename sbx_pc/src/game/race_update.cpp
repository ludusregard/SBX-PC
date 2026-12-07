// Per-frame race scene updates (--native_race_update): directional lights
// into the scene light arrays, and the car models each tick.

#include "base/settings.h"
#include "game/guest_types.h"
#include "game/load_poll.h"
#include "game/math.h"
#include "game/physics.h"
#include "game/race_camera.h"
#include "game/race_scene.h"
#include "game/race_setup.h"
#include "game/scene_models.h"
#include "game/vehicle.h"


SBX_SETTING_BOOL(native_race_update, true, "Overrides", "Race", "Race lights and car models.");

namespace game::race_update {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;

// Read by SceneLights::RecordDirections and RecordProjectors.
constexpr uint32_t kSunDirections = 0x8296DDB0;  // 3 vectors.
constexpr uint32_t kLightRows1 = 0x8296DDE0;     // 3 vectors.
constexpr uint32_t kLightRows2 = 0x8296DE10;     // 3 vectors.
// The projectors read x, y, z as the eye position.
constexpr uint32_t kEyePosition = 0x8264EA60;

// Scales all four lanes by 1 / the xyz length, with one Newton step; zero
// length gives zeros. Mirrors the VMX sequence bit for bit. Needs flush to
// zero on.
Vector Normalized(const Vector& v) {
  const simde__m128 value = simde_mm_set_ps(v.x, v.y, v.z, v.w);
  const simde__m128 half = simde_mm_mul_ps(simde_mm_cvtepi32_ps(simde_mm_set1_epi32(1)),
                                           simde_mm_castsi128_ps(simde_mm_set1_epi32(0x3F000000)));
  const simde__m128 length_squared = simde_mm_dp_ps(value, value, 0xEF);  // vmsum3fp
  simde__m128 inverse = simde_mm_div_ps(simde_mm_set1_ps(1), simde_mm_sqrt_ps(length_squared));  // vrsqrtefp
  const simde__m128 half_length = simde_mm_mul_ps(length_squared, half);
  const simde__m128 squared = simde_mm_mul_ps(inverse, inverse);
  const simde__m128 step = simde_mm_xor_ps(
      simde_mm_sub_ps(simde_mm_mul_ps(half_length, squared), half),
      simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))));  // vnmsubfp
  inverse = simde_mm_add_ps(simde_mm_mul_ps(inverse, step), inverse);  // vmaddfp
  const simde__m128 scaled = simde_mm_mul_ps(value, inverse);
  const simde__m128i zero = simde_mm_castps_si128(simde_mm_cmpeq_ps(length_squared, simde_mm_setzero_ps()));
  const simde__m128i picked = simde_mm_or_si128(
      simde_mm_andnot_si128(zero, simde_mm_castps_si128(scaled)),
      simde_mm_and_si128(zero, simde_mm_castps_si128(length_squared)));  // vsel
  float lanes[4];
  simde_mm_storeu_ps(lanes, simde_mm_castsi128_ps(picked));
  return Vector{lanes[3], lanes[2], lanes[1], lanes[0]};
}

// --- Car models ---

constexpr uint32_t kCarScene = 0x826B2B24;      // Holds the car scene (its pools).
constexpr uint32_t kSecondCarModel = 0x826B72E0;  // Its +4 picks the players' bit (play mode 6).
constexpr uint32_t kVehicleControls = 0x826B5810;  // Each vehicle's controls' flags, by pointer.
constexpr uint32_t kModelPool = 7;
constexpr float kOne = 1.0f;                     // 0x82000A20
constexpr float kZero = 0.0f;                    // 0x82000A24
constexpr float kHundredth = 0.00999999978f;     // 0x820021EC
constexpr float kSpinFast = 15.7079639f;         // 0x820096D8: 5 pi.
constexpr float kSpinFaster = 31.4159279f;       // 0x820096D4: 10 pi.

// RaceRacer::flags.
constexpr uint32_t kVariedPlate = 0x2;   // Its plate from its numbers (VaryCar).
constexpr uint32_t kRemakeModel = 0x200;
// Player bits in Vehicle::in_world.
constexpr uint32_t kFirstPlayer = 0x1, kSecondPlayer = 0x80;
constexpr uint32_t kControlsTraffic = 0x8, kControlsHidden = 0x100;
// SceneModel::draw_flags.
constexpr uint64_t kDrawn = 1, kDrawnTraffic = 9, kDrawReverse = 16, kDrawHidden = 64;
constexpr uint64_t kPoseOnlyHidden = 65;
// Viewport::mode.
constexpr uint32_t kHoodCamera = 1, kCockpitCamera = 2;
constexpr uint32_t kPlayModeSplitScreen = 4, kPlayModeShared = 6;

const Matrix kIdentity{{kOne, kZero, kZero, kZero},
                       {kZero, kOne, kZero, kZero},
                       {kZero, kZero, kOne, kZero},
                       {kZero, kZero, kZero, kOne}};

int8_t AsByte(int32_t value) { return int8_t(uint8_t(value)); }

// 1 to 9, or 0 to 9 after a 10; a 0 is stored as 10.
int8_t VariedDigit(int32_t number, int8_t before) {
  constexpr int32_t kTen = 10;
  const int32_t digit = before == kTen ? number % kTen : number % 9 + 1;
  return AsByte(digit == 0 ? kTen : digit);
}

void Memcpy(Guest& g, uint32_t to, uint32_t from, uint32_t size) {
  g.Call(sub_8258CB90, to, from, size);  // memcpy
}

}  // namespace

bool On() { return SBX_GET(native_race_update); }

// RaceScene::VaryCar (sub_82159358): a deterministic license plate from
// three numbers.
void VaryCar(Car* car, int32_t first, int32_t second, int32_t third) {
  constexpr int32_t kTen = 10;
  int32_t number = 0;
  switch (uint32_t(third % 6)) {
    case 0: number = (first * kTen + second) * kTen + third % kTen; break;
    case 1: number = (first * kTen + third) * kTen + second % kTen; break;
    case 2: number = (second * kTen + first) * kTen + third % kTen; break;
    case 3: number = (second * kTen + third) * kTen + first % kTen; break;
    case 4: number = (third * kTen + second) * kTen + first % kTen; break;
    case 5: number = (third * kTen + first) * kTen + second % kTen; break;
    default: break;  // A negative third: 0.
  }
  uint8_t* plate = car->options.bytes;
  if (int32_t(car->car_id) == 64) {
    const int8_t part = AsByte(number % 2);
    plate[10] = uint8_t(part);
    number += part;
  }
  const int8_t region = AsByte(number % 30);
  plate[5] = uint8_t(region);
  number += region;
  const int8_t letter = AsByte(number % 105);
  plate[1] = uint8_t(letter);
  number += letter;
  const int32_t first_digit = number % kTen;
  const int8_t digit6 = AsByte(first_digit == 0 ? kTen : first_digit);
  plate[6] = uint8_t(digit6);
  number += digit6;
  const int8_t digit7 = VariedDigit(number, digit6);
  plate[7] = uint8_t(digit7);
  number += digit7;
  const int8_t digit8 = VariedDigit(number, digit7);
  plate[8] = uint8_t(digit8);
  number += digit8;
  plate[9] = uint8_t(number % 9 + 1);
}

// RaceScene::RemakeCarModel (sub_8215A0E0): waits for the old model to
// finish loading. A traffic model whose record's +16 is 0 or 7 gets +4880 set.
bool RemakeCarModel(Guest& g, CarScene* pools, RaceSceneCar* scene_car, Car* car, int32_t paint) {
  SceneModel* model = scene_car->model.get();
  if (model != nullptr && SceneModelPollLoad(g, model) == 0) {
    return false;
  }
  if (scene_car->pool_slot != -1) {
    g.Call(sub_820C5A40, pools, kModelPool, int32_t(scene_car->pool_slot));  // ScenePools::ReleaseB
    scene_car->pool_slot = -1;
  }
  scene_car->pool_slot = int32_t(g.Call(sub_820C5868, pools, kModelPool, 0u));  // ScenePools::ClaimB
  g.Call(sub_82159880, &scene_car->record, car, paint);  // SceneModelRecord::FromCar
  model = At<SceneModel>(ScenePoolsSetUpB(g, pools, kModelPool, uint32_t(int32_t(scene_car->pool_slot)),
                                          AddressOf(&scene_car->record)));
  guest::StackFrame stack(g.ctx, 160);
  Matrix* identity = At<Matrix>(stack.Local(80));
  scene_car->model.address = AddressOf(model);
  model->unknown_4296 = 1;
  *identity = kIdentity;
  Memcpy(g, AddressOf(&model->transform), AddressOf(identity), uint32_t(sizeof(Matrix)));
  *identity = kIdentity;
  Memcpy(g, AddressOf(&model->wheel_spins[0]), AddressOf(identity), uint32_t(sizeof(Matrix)));
  const u32_be* record = reinterpret_cast<const u32_be*>(&scene_car->record);
  if (record[0] == SceneModel::kTraffic && (record[4] == 0 || record[4] == 7)) {
    model->unknown_4880 = 1;
  }
  return true;
}

// From the camera mode of the viewport following the car. The cockpit
// camera poses the model without drawing the whole car.
struct ModelView {
  bool cockpit = false;
  bool hood = false;
};

ModelView ViewOf(Guest& g, const Vehicle* vehicle) {
  ModelView view;
  const Viewports* viewports = At<Viewports>(*At<u32_be>(kViewports));
  const uint32_t players = vehicle->in_world;
  if (viewports->split_screen != 0 || (players & (kFirstPlayer | kSecondPlayer)) == 0) {
    return view;
  }
  RaceData* data = At<RaceData>(*At<u32_be>(kRaceDataPointer));
  struct StageFrame {
    uint8_t linkage[80];
    Stage stage;
  };
  guest::StackFrame stack(g.ctx, (uint32_t(sizeof(StageFrame)) + 15) & ~15u);
  StageFrame* frame = At<StageFrame>(stack.Local(0));
  g.Call(sub_820FFED8, &frame->stage, &data->stages, -1);  // Stages::Copy (the current stage)
  const uint32_t play_mode = data->play_mode;
  if (play_mode == kPlayModeShared && frame->stage.unknown_0 != 1) {
    // Shared screen: only the followed player's car.
    const uint32_t bit = *At<u32_be>(kSecondCarModel + 4) == 0 ? kSecondPlayer : kFirstPlayer;
    if ((players & bit) != bit) {
      return view;
    }
    const uint32_t mode = At<Viewport>(viewports->players[0].address)->mode;
    view.cockpit = mode == kCockpitCamera;
    view.hood = mode == kHoodCamera;
    return view;
  }
  const Viewport* viewport = At<Viewport>(((players & kFirstPlayer) != 0 ? viewports->players[0]
                                                                          : viewports->players[1]).address);
  view.cockpit = viewport->mode == kCockpitCamera;
  view.hood = viewport->mode == kHoodCamera;
  if (play_mode == kPlayModeSplitScreen) {
    const RaceEntry* entry = At<RaceEntry>(g.Call(sub_820FFFA8, &data->entries, -1));  // RaceEntries::At (the last)
    const uint32_t side = entry->unknown_3924;
    if ((side == 1 && (players & kFirstPlayer) == 0) || (side == 2 && (players & kSecondPlayer) == 0)) {
      view = ModelView{};
    }
  }
  return view;
}

// Spin about x; mount from camber, then steering and toe about y, at the
// axle lowered by the travel.
void PoseWheel(Guest& g, SceneModel* model, const Vehicle* vehicle, int k) {
  struct WheelFrame {
    uint8_t linkage[80];
    Vector offset;
    Matrix turn;
    Matrix mount;
    Matrix step;
    Matrix camber;
  };
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(WheelFrame)));
  WheelFrame* frame = At<WheelFrame>(stack.Local(0));
  g.ctx.fpscr.disableFlushMode();
  const Wheel& wheel = vehicle->dynamics.wheels[k];
  frame->offset.w = kOne;
  frame->mount = kIdentity;
  const float spin = std::fabs(float(wheel.spin));
  model->wheel_blur[k] = spin > kSpinFaster ? 2 : spin > kSpinFast ? 1 : 0;
  model->wheel_values[k] = vehicle->dynamics.brake_fade_copy * kHundredth;
  frame->turn = kIdentity;
  g.ctx.f1.f64 = double(float(wheel.angle));
  g.Call(sub_820A3088, &frame->step);  // Matrix::RotationX
  g.Call(sub_8209BE70, &frame->turn, &frame->turn, &frame->step);  // Matrix::Multiply
  g.Call(sub_8209BE70, &model->wheel_spins[k], &frame->mount, &frame->turn);
  frame->mount = kIdentity;
  frame->camber = kIdentity;
  QuaternionToMatrix(g, &frame->camber, &wheel.rotation);
  g.Call(sub_8209BE70, &frame->mount, &frame->camber, &frame->mount);
  frame->turn = kIdentity;
  const float steering = k == 0 || k == 1 ? float(vehicle->dynamics.steering_smoothed) : kZero;
  g.ctx.fpscr.disableFlushMode();
  g.ctx.f1.f64 = double(wheel.toe + steering);
  g.Call(sub_820A68E8, &frame->step);  // Matrix::RotationY
  g.Call(sub_8209BE70, &frame->turn, &frame->turn, &frame->step);
  g.Call(sub_8209BE70, &frame->mount, &frame->turn, &frame->mount);
  g.ctx.fpscr.disableFlushMode();
  const Vector& axle = vehicle->dynamics.car_data->wheel_setups[k].axle_position;
  const float y = wheel.travel + axle.y;
  model->unknown_5020 = 1;
  frame->offset.x = axle.x;
  frame->offset.y = y;
  frame->offset.z = axle.z;
  MatrixMultiplyTranslation(g, &model->wheel_mounts[k], &frame->mount, &frame->offset);
}

// Car::TickUpdate (sub_8215A788): models of scene cars no racer has are
// released once loaded.
void TickUpdate(Guest& g, SceneCars* cars) {
  CarScene* pools = At<CarScene>(*At<u32_be>(kCarScene));
  // As the game's frame array: a car past the seventh counts as raced.
  bool raced[SceneCars::kCars] = {};
  auto was_raced = [&](int32_t i) { return i >= SceneCars::kCars || raced[i]; };
  for (int32_t i = 0; i < cars->count; i++) {
    if (SceneModel* model = cars->cars[i].model.get()) {
      model->unknown_4296 = 0;
      model->unknown_4300 = 0;
    }
  }
  for (int32_t n = 0; n < RaceRacerCount(); n++) {
    RaceRacer* racer = At<RaceRacers>(*At<u32_be>(kRaceRacers))->racers[n].get();
    const uint32_t slot = racer->vehicle;
    Vehicle* vehicle = VehicleGet(slot);
    RaceSceneCar* scene_car = &cars->cars[slot];
    if (slot < uint32_t(SceneCars::kCars)) {
      raced[slot] = true;
    }
    if ((racer->flags & kRemakeModel) != 0 && slot != 0) {
      RaceData* data = At<RaceData>(*At<u32_be>(kRaceDataPointer));
      Car* car = &data->racers.records[uint32_t(racer->record)].car;
      int32_t paint;
      if ((racer->flags & kVariedPlate) != 0) {
        const int32_t third = int32_t(racer->traffic_pick);
        paint = (third + int32_t(slot) + n) / 2;
        VaryCar(car, n, int32_t(slot), third);
      } else {
        paint = int16_t(car->unknown_0);
      }
      if (RemakeCarModel(g, pools, scene_car, car, paint)) {
        racer->flags = racer->flags & ~kRemakeModel;
      }
    }
    SceneModel* model = scene_car->model.get();
    if (model == nullptr) {
      continue;
    }
    const ModelView view = ViewOf(g, vehicle);
    const uint32_t controls = *At<u32_be>(*Element<u32_be>(kVehicleControls, slot & 0xFF));
    if (view.cockpit) {
      model->unknown_4296 = 0;
      Memcpy(g, AddressOf(&model->transform), g.Call(sub_820B67D0, vehicle->dynamics.body),
             uint32_t(sizeof(Matrix)));  // RigidBody::Matrix
      model->draw_flags = (controls & kControlsHidden) != 0 ? kPoseOnlyHidden : kDrawn;
      continue;
    }
    if (view.hood) {
      model->unknown_4300 = 1;
    }
    model->unknown_4296 = 1;
    model->draw_flags = kDrawn;
    if ((controls & kControlsTraffic) != 0) {
      model->draw_flags = kDrawnTraffic;
    }
    if (vehicle->dynamics.gear == -1) {
      model->draw_flags = model->draw_flags | kDrawReverse;
    }
    if ((*At<u32_be>(*Element<u32_be>(kVehicleControls, slot & 0xFF)) & kControlsHidden) != 0) {
      model->draw_flags = model->draw_flags | kDrawHidden;
    }
    g.Call(sub_820BFF60, vehicle);  // Vehicle::GetSpeedKmh
    model->speed = float(g.ctx.f1.f64);
    g.Call(sub_820BFF78, vehicle);  // Vehicle::Revs
    model->revs = float(g.ctx.f1.f64);
    model->boost = vehicle->dynamics.boost;
    model->power = vehicle->track_state.power;
    model->oil_temperature = vehicle->track_state.oil_temperature;
    model->water_temperature = vehicle->track_state.water_temperature;
    Memcpy(g, AddressOf(&model->transform), g.Call(sub_820B67D0, vehicle->dynamics.body),
           uint32_t(sizeof(Matrix)));  // RigidBody::Matrix
    g.ctx.fpscr.disableFlushMode();
    for (int k = 0; k < Vehicle::kWheels; k++) {
      PoseWheel(g, model, vehicle, k);
    }
  }
  for (int32_t i = 0; i < cars->count; i++) {
    if (was_raced(i)) {
      continue;
    }
    RaceSceneCar& scene_car = cars->cars[i];
    SceneModel* model = scene_car.model.get();
    if (model != nullptr && SceneModelPollLoad(g, model) == 0) {
      continue;
    }
    if (scene_car.pool_slot != -1) {
      g.Call(sub_820C5A40, pools, kModelPool, int32_t(scene_car.pool_slot));  // ScenePools::ReleaseB
      scene_car.pool_slot = -1;
    }
  }
}

// RaceLights::UploadDirectional
void UploadDirectional(Guest& g, const RaceLight* light, uint32_t slot) {
  g.ctx.fpscr.enableFlushMode();
  At<Vector>(kSunDirections)[slot] = Normalized(light->direction);
  At<Vector>(kLightRows1)[slot] = light->level;
  At<Vector>(kLightRows2)[slot] = light->white;
}

// RaceLights::Update
void UpdateLights(Guest& g, const RaceLights* lights) {
  *At<Vector>(kEyePosition) = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  uint32_t slot = 0;
  for (const RaceLight& light : lights->lights) {
    if (light.kind == RaceLight::kDirectional) {
      UploadDirectional(g, &light, slot);
      slot++;
    }
  }
}

}  // namespace game::race_update

#define SBX_RACE_UPDATE_FALLBACK(name)     \
  REX_FUNC_PROLOGUE();                     \
  if (!game::race_update::On()) {          \
    __imp__##name(ctx, base);              \
    return;                                \
  }                                        \
  guest::Guest g(ctx, base);

// RaceLights::UploadDirectional: r3 the light, r4 its slot.
extern "C" REX_FUNC(sub_8215A6A0) {
  SBX_RACE_UPDATE_FALLBACK(sub_8215A6A0)
  game::race_update::UploadDirectional(g, guest::At<game::RaceLight>(ctx.r3.u32), ctx.r4.u32);
}

// RaceScene::VaryCar: r3 the car, r4 to r6 the numbers.
extern "C" REX_FUNC(sub_82159358) {
  SBX_RACE_UPDATE_FALLBACK(sub_82159358)
  game::race_update::VaryCar(guest::At<game::Car>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.s32);
}

// RaceScene::RemakeCarModel: r4 the car scene, r5 the scene car, r6 the
// car, r7 the paint pick.
extern "C" REX_FUNC(sub_8215A0E0) {
  SBX_RACE_UPDATE_FALLBACK(sub_8215A0E0)
  ctx.r3.u64 = game::race_update::RemakeCarModel(g, guest::At<game::CarScene>(ctx.r4.u32),
                                                 guest::At<game::RaceSceneCar>(ctx.r5.u32),
                                                 guest::At<game::Car>(ctx.r6.u32), ctx.r7.s32)
                   ? 1
                   : 0;
}

// Car::TickUpdate: r3 the scene's cars.
extern "C" REX_FUNC(sub_8215A788) {
  SBX_RACE_UPDATE_FALLBACK(sub_8215A788)
  game::race_update::TickUpdate(g, guest::At<game::SceneCars>(ctx.r3.u32));
}

// RaceLights::Update: r3 the scene's lights.
extern "C" REX_FUNC(sub_8215B000) {
  SBX_RACE_UPDATE_FALLBACK(sub_8215B000)
  game::race_update::UpdateLights(g, guest::At<game::RaceLights>(ctx.r3.u32));
}
