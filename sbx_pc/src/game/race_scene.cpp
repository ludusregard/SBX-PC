// Race scene: the scene object, its lights, post effect
// parameters, teardown and the scene machine's handlers. Post effect setters
// go through their vtables so --bloom's hooks still apply. Calls use frames
// and return addresses matching the original (guest_call::InFrame).

#include "debug/frame_state_diff.h"
#include "game/car_models.h"
#include "game/memory.h"
#include "game/race_camera.h"
#include "debug/frame_state_diff.h"
#include "game/c_runtime.h"
#include "game/race_scene.h"
#include "base/settings.h"
#include "game/course_scenery.h"
#include "game/race_setup.h"
#include "game/scene.h"
#include "game/scene_loads.h"
#include "game/screen_objects.h"
#include "game/std_types.h"
#include "game/track_collision.h"
#include "game/track_zones.h"
#include "game/vehicle.h"
#include "hooks/guest_call.h"
#include "game/cameras.h"
#include "game/post_effect_objects.h"
#include "game/scene_models.h"
#include "hooks/parking_area_wheels.h"
#include "subtick/game_messages.h"


namespace {

using game::Matrix;
using game::PostEffectObject;
using game::RaceScene;
using game::RaceSceneMachine;
using game::SceneCars;
using game::RaceLight;
using game::RaceLights;
using game::Vector;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::ReturnAddress;
using guest::u32_be;
using guest_call::InFrame;

constexpr uint32_t kScene = 0x826C7D7C;        // [it] the race scene
constexpr uint32_t kPostEffects = 0x826B29C8;  // [it] the post effects' state

// Writable: 11 floats per entry, indexed by 3 x kind + index.
constexpr uint32_t kEffectParams = 0x82627C18;
constexpr uint32_t kOtherEffectParams = 0x82627BEC;
constexpr uint32_t kEffectParamBytes = 44;

constexpr float kPointLevel = 0.8f;
constexpr float kSpotLevel = 0.5f;
constexpr float kSpotFalloff = 0.0001f;  // 0x82002530
constexpr float kSpotRange = 0.01f;      // 0x820021EC
constexpr double kInnerAngle = 0.06981316953897476;  // 4 degrees
constexpr double kOuterAngle = 0.04363323003053665;  // 2.5 degrees
constexpr float kColorLow = 500.0f;
constexpr float kColorHigh = -500.0f;
constexpr float kFilterValue = 0.05f;  // 0x820021C4

// An empty destructor.
constexpr uint32_t kRecordDestructor = 0x821611F0;

RaceScene* Scene() { return At<RaceScene>(*At<u32_be>(kScene)); }

void Set(Vector& v, float x, float y, float z, float w) {
  v.x = x;
  v.y = y;
  v.z = z;
  v.w = w;
}

// cos (sub_8258E218)
float Cos(Guest& g, double angle, uint32_t return_address) {
  g.ctx.f1.f64 = angle;
  ReturnAddress from(g, return_address);
  g.ctx.f1.f64 = game::crt::Cos(g, g.ctx.f1.f64);
  return float(g.ctx.f1.f64);
}

// RaceLights::InitEntry: 0 to 2 are point lights, the rest spots.
void InitLight(Guest& g, RaceLight* light, int32_t index) {
  if (index >= RaceLights::kLights) {
    return;
  }
  light->kind = 0;
  if (index < 3) {
    light->kind = RaceLight::kDirectional;
    Set(light->level, kPointLevel, kPointLevel, kPointLevel, 1.0f);
    Set(light->white, 1.0f, 1.0f, 1.0f, 1.0f);
  } else {
    light->kind = RaceLight::kSpot;
    Set(light->level, kSpotLevel, 0.0f, 0.0f, 1.0f);
    Set(light->white, 1.0f, 1.0f, 1.0f, 1.0f);
    Set(light->spot, kSpotFalloff, kSpotRange, 1.0f, 1.0f);
    float inner = 0.0f, outer = 0.0f;
    InFrame(g.ctx, g.base, 176, 0x8215A4B0, [&](uint32_t) {
      inner = Cos(g, kInnerAngle, 0x8215A4B0);
      outer = Cos(g, kOuterAngle, 0x8215A4C0);
    });
    Set(light->cone, outer, inner, 0.0f, 1.0f);
  }
  const float low = kColorLow, high = kColorHigh;
  switch (index) {
    case 1: Set(light->direction, low, low, high, 1.0f); break;
    case 2: Set(light->direction, high, low, low, 1.0f); break;
    case 3: Set(light->direction, low, low, low, 1.0f); break;
    case 4: Set(light->direction, 0.0f, low, high, 1.0f); break;
    case 5: Set(light->direction, high, low, 0.0f, 1.0f); break;
    case 6: Set(light->direction, low, low, 0.0f, 1.0f); break;
    default: Set(light->direction, high, low, high, 1.0f); break;
  }
}

// sub_821325C0
PostEffectObject* Effect(Guest& g, uint32_t number) {
  return At<PostEffectObject>(debug::GetPostEffect(g, number));
}

// A vtable slot with f1 = `value`.
void SetFloat(Guest& g, PostEffectObject* effect, uint32_t slot, float value, uint32_t frame_bytes,
              uint32_t return_address) {
  InFrame(g.ctx, g.base, frame_bytes, return_address, [&](uint32_t) {
    g.ctx.f1.f64 = double(value);
    g.CallVirtual(effect, slot);
  });
}

bool SplitScreen() { return At<game::PostEffectsState>(*At<u32_be>(kPostEffects))->split_screen != 0; }

// Glows::SetParams: slots 2 to 12 of glows 5 and 9 in split screen, else glow 1.
void SetGlowParams(Guest& g, uint32_t params) {
  constexpr uint32_t kFrame = 112;
  const guest::f32_be* values = At<guest::f32_be>(params);
  auto set_all = [&](PostEffectObject* glow, uint32_t first_return, uint32_t last_return) {
    for (uint32_t k = 0; k < 11; k++) {
      SetFloat(g, glow, 2 + k, values[k], kFrame, k < 10 ? first_return + 24 * k : last_return);
    }
  };
  if (SplitScreen()) {
    PostEffectObject* first = Effect(g, 5);
    PostEffectObject* second = Effect(g, 9);
    set_all(first, 0x8228C4EC, 0x8228C5DC);
    set_all(second, 0x8228C5F4, 0x8228C7E8);
  } else {
    set_all(Effect(g, 1), 0x8228C6F8, 0x8228C7E8);
  }
}

// RaceScene::DestroyCars: sub_820900C0 per array as they were made, last car
// and array first.
void DestroyCars(Guest& g, SceneCars* cars) {
  struct Array {
    int first;
    int count;
  };
  static constexpr Array kLayerArrays[] = {{48, 6}, {42, 6}, {36, 6}, {30, 6}, {24, 6},
                                           {18, 6}, {12, 6}, {6, 6},  {3, 3},  {0, 3}};
  static constexpr Array kVectorArrays[] = {{6, 3}, {3, 3}, {0, 3}};
  for (int i = SceneCars::kCars - 1; i >= 0; i--) {
    game::SceneCarRecord& record = cars->cars[i].record.car;
    uint32_t return_address = 0x8215B4E4;
    auto destroy = [&](auto* elements, uint32_t element_size, const Array& array) {
      InFrame(g.ctx, g.base, 112, return_address, [&](uint32_t) {
        game::ArrayDestroy(g, &elements[array.first], element_size, int32_t(array.count),
                           kRecordDestructor);
      });
      return_address += 24;
    };
    for (const Array& array : kLayerArrays) {
      destroy(record.layers, uint32_t(sizeof(game::RecordLayer)), array);
    }
    for (const Array& array : kVectorArrays) {
      destroy(record.unknown_16, uint32_t(sizeof(game::Vector)), array);
    }
  }
}

// RaceScene::Destroy: leaves the pointer.
void DestroyScene(Guest& g) {
  RaceScene* scene = Scene();
  if (scene == nullptr) {
    return;
  }
  InFrame(g.ctx, g.base, 96, 0x8215B718, [&](uint32_t) {
    DestroyCars(g, &scene->cars);
    ReturnAddress from(g, 0x8215B720);
    game::memory::OperatorDelete(g, scene);  // operator delete
  });
}

constexpr uint32_t kSceneryManager = 0x826B51FC;
constexpr uint32_t kClearFlags = 49;
constexpr int kCarSceneUpdates = 50;  // Enough for the car scene's teardown to finish.

// RaceScene::TogglePauseEffects (sub_82159698): each screen made told
// (sub_8212DB30), then sub_82132510; the scenery's camera pass 0x4000 and
// the car scene's +5000 (the accessories left alone) flipped.
void TogglePauseEffects(Guest& g, RaceScene* scene) {
  constexpr uint32_t kPausePass = 0x4000;
  constexpr uint32_t kCarScene = 0x826B2B24;  // [it] the car scene
  for (const u32_be& screen : scene->screens) {
    if (screen != 0) {
      game::ScreenObjectToggleHidden(At<game::ScreenObject>(screen));
    }
  }
  game::PostEffectsToggleNoHistory();
  game::SceneryManager* scenery = At<game::SceneryManager>(*At<u32_be>(kSceneryManager));
  scenery->pass_mask = scenery->pass_mask ^ kPausePass;
  game::CarScene* cars = At<game::CarScene>(*At<u32_be>(kCarScene));
  cars->unknown_5000 = cars->unknown_5000 == 0 ? 1 : 0;
}

// RaceScene::UnloadScenery
void UnloadScenery(Guest& g) {
  game::SceneryUnload(g, At<game::SceneryManager>(*At<u32_be>(kSceneryManager)));
  game::SceneryDestroy(g);
  game::CommandListRecordClear(g, 0, kClearFlags, 0, 0);
}

// RaceScene::Teardown
void Teardown(Guest& g, RaceScene* scene) {
  UnloadScenery(g);
  game::CarSceneStartTeardown(g);
  for (int i = 0; i < kCarSceneUpdates; i++) {
    debug::FrameStateDiff_UpdateCarScene(g);
  }
  game::PostEffectsDestroyRace(g);
  for (u32_be& screen : scene->screens) {
    const uint32_t object = screen;
    if (object != 0) {
      game::ScreenObjectDestroy(g, At<game::ScreenObject>(object));
      game::memory::OperatorDelete(g, object);  // operator delete
    }
    screen = 0;
  }
}

constexpr uint32_t kSceneryTable = 0x825F2E40;  // Asset and record per course index.
constexpr uint32_t kScreenObjectBytes = sizeof(game::ScreenObject);
// Render target numbers.
constexpr uint32_t kMainTarget = 598, kSecondTarget = 599;
constexpr float kSpeedPerKmh = 0.0033333334f;  // 0x82008684
constexpr uint32_t kOnlinePlay = 0x826B72E4;    // Probably 0 when not linked to Xbox Live.

game::RaceData* Race() { return At<game::RaceData>(*At<u32_be>(game::kRaceDataPointer)); }

uint32_t CourseIndex(Guest& g) {
  const game::RaceData* race = Race();
  const int32_t course = race->course;
  if (course == 8 || course == 9 || course == 10) {
    return game::CourseIndex(1, 0);  // Race::CourseIndex
  }
  return game::CourseIndex(0, int32_t(race->course_variant));
}

// RaceScene::LoadScenery
void LoadScenery(Guest& g, RaceScene* scene) {
  game::SceneryCreate(g);
  scene->scenery = *At<u32_be>(kSceneryManager);
  const uint32_t index = CourseIndex(g);
  guest::StackFrame frame(g.ctx, 160);
  game::SceneryConfiguration* config = At<game::SceneryConfiguration>(frame.Local(80));
  config->mode = 1;
  config->last_view = Race()->play_mode == game::RaceData::kPlaySplitScreen ? 1 : 0;
  std::memset(config->unknown_8, 0, sizeof(config->unknown_8));
  const u32_be* entry = guest::Element<u32_be>(kSceneryTable, 2 * index);
  config->pool0_asset.address = entry[0];
  config->course.address = entry[1];
  config->mode_2_with_one_view.address = 0;  // Not set by the game; mode 1 doesn't read it.
  config->has_pool0 = 0;
  config->has_pool1 = 0;
  const uint32_t manager = *At<u32_be>(kSceneryManager);
  game::ScenerySetup(g, At<game::SceneryManager>(manager), AddressOf(config));
  game::SceneryStartLoad(g, At<game::SceneryManager>(*At<u32_be>(kSceneryManager)));  // Scenery::StartLoad
}

uint32_t MakeScreenObject(Guest& g, uint32_t width, uint32_t height, uint32_t x, uint32_t y,
                          uint32_t pass, uint32_t target) {
  const uint32_t memory = game::memory::OperatorNew(g, kScreenObjectBytes);  // operator new
  if (memory == 0) {
    return 0;
  }
  return AddressOf(game::ScreenObjectConstruct(g, At<game::ScreenObject>(memory), width, height, x, y,
                                                int32_t(pass), target));  // ScreenObject::ScreenObject
}

// RaceScene::SetUp
void SetUp(Guest& g, RaceScene* scene) {
  hooks::SetUpRaceCarScene(g, &scene->cars);    // Race::SetUpCarScene (wrapped)
  game::race_scene::SetUpLights(g, &scene->lights);  // RaceLights::SetUp
  for (u32_be& screen : scene->screens) {
    screen = 0;
  }
  if (Race()->play_mode == game::RaceData::kPlaySplitScreen) {
    for (uint32_t pass : {5u, 9u, 6u, 7u, 11u, 10u}) {
      game::PostEffectsCreate(g, 0u, pass);  // PostEffects::EnablePass (probably)
    }
    scene->screens[1] = MakeScreenObject(g, 1024, 288, 0, 0, 1, kMainTarget);
    scene->screens[2] = MakeScreenObject(g, 1024, 288, 0, 288, 2, kSecondTarget);
  } else {
    for (uint32_t pass : {1u, 2u, 3u}) {
      game::PostEffectsCreate(g, 0u, pass);  // PostEffects::EnablePass (probably)
    }
    scene->screens[0] = MakeScreenObject(g, 1024, 576, 0, 0, 0, kMainTarget);
  }
  const game::RaceData* race = Race();
  const int32_t course = race->course;
  if (course == 8 || course == 9 || course == 10) {
    game::race_scene::SetEffectParams(g, 1, 0);  // RaceScene::SetEffectParams
  } else {
    game::race_scene::SetEffectParams(g, 0, int32_t(race->course_variant));
  }
}

// The speed effect runs while nitrous is on.
void UpdateSpeedEffect(Guest& g, game::Vehicle* vehicle, uint32_t object) {
  if (vehicle == nullptr || object == 0) {
    return;
  }
  game::ScreenObject* screen = At<game::ScreenObject>(object);
  const bool nitrous = vehicle->dynamics.nitrous_on != 0;
  if (nitrous && screen->running == 0) {
    game::ScreenObjectStart(g, screen);
  } else if (!nitrous && screen->running != 0) {
    game::ScreenObjectStop(screen);
  }
  const double kmh = game::VehicleSpeedKmh(g, vehicle);  // Vehicle::GetSpeedKmh
  g.ctx.fpscr.disableFlushMode();
  const float speed = float(kmh * double(kSpeedPerKmh));
  game::ScreenObjectSetSpeed(g, screen, double(speed));
}

// RaceScene::Update: in a two-console play mode 6 race, the first player is
// racer 1.
void Update(Guest& g, RaceScene* scene) {
  game::race_update::UpdateLights(g, &scene->lights);
  game::SceneryUpdate(g, At<game::SceneryManager>(scene->scenery));  // Scenery::Update
  game::race_update::TickUpdate(g, &scene->cars);
  game::PostEffectsMarkUpdated();
  game::RaceData* race = Race();
  uint32_t first = 0;
  if (race->play_mode == 6 && race->racers.unknown_444768[1] == 2) {
    first = *At<u32_be>(kOnlinePlay) == 0 ? 1 : 0;
  }
  game::Vehicle* first_vehicle = At<game::Vehicle>(game::RacerVehicle(g, first));  // Racers::Vehicle
  game::Vehicle* second_vehicle = At<game::Vehicle>(game::RacerVehicle(g, 1));
  if (Race()->play_mode == game::RaceData::kPlaySplitScreen) {
    UpdateSpeedEffect(g, first_vehicle, scene->screens[1]);
    UpdateSpeedEffect(g, second_vehicle, scene->screens[2]);
  } else {
    UpdateSpeedEffect(g, first_vehicle, scene->screens[0]);
  }
}

constexpr uint32_t kTheCarScene = 0x826B2B24;  // [it] the car scene

// Race::SetUpCarScene (sub_8215A250): the car scene made and set up for
// seven cars (model set 1), the scene's car slots emptied, then each
// racer's model made from its racer record. The set-up record sits on the
// original's 192-byte frame at +80 (its last word is never written). The
// original's empty call (sub_821611F0) at the end is left out.
void SetUpCarScene(Guest& g, SceneCars* cars) {
  constexpr uint32_t kRaceModelSet = 1;
  constexpr int32_t kNoPaint = -1;
  guest::StackFrame frame(g.ctx, 192);
  game::CarSceneCreate(g);
  const uint32_t car_scene = *At<u32_be>(kTheCarScene);
  game::RaceData* race = Race();
  cars->count = SceneCars::kCars;
  game::CarSceneRecord* record = At<game::CarSceneRecord>(frame.Local(80));
  const int32_t count = cars->count;
  record->model_set = kRaceModelSet;
  record->car_models = count;
  record->car_parts = count;
  record->interiors = count;
  record->cockpits = count;
  record->pool4_objects = count;
  record->wheels = count;
  record->unknown_28 = count;
  record->traffic_cars = count;
  record->load_buffer = 0;
  record->load_buffer_size = 0;
  game::CarSceneSetUp(g, At<game::CarScene>(car_scene), record, 0u);  // CarScene::SetUp
  for (game::RaceSceneCar& car : cars->cars) {
    car.model.address = 0;
    car.pool_slot = -1;
  }
  for (int32_t i = 0; i < game::RaceRacerCount(); i++) {
    const game::RaceRacers* racers = At<game::RaceRacers>(*At<u32_be>(game::kRaceRacers));
    const game::RaceRacer* racer = racers->racers[i];
    game::RaceSceneCar* scene_car = &cars->cars[uint32_t(racer->vehicle)];
    game::RacerRecord* car = &race->racers.records[uint32_t(int32_t(racer->record))];
    game::race_update::RemakeCarModel(g, At<game::CarScene>(car_scene), scene_car,
                                      reinterpret_cast<game::Car*>(car), kNoPaint);  // RaceScene::RemakeCarModel
  }
}

// Race::DrawStep (sub_82159540): every camera pass disabled, then enabled
// for the views and recorded. When the view's passes were recorded (in split
// screen passes 1 and 2, unless the camera flags' 0x80; else pass 0): the
// car scene's update, its light slots (SceneryPrewriteLightSlots) and draw,
// the scenery, the post effects, the screens'
// effects (1, 5, 9) and, with the first viewport in modes 0 to 2, the
// screens' records. Each of these parts goes through Guest::Call
// (src/debug/frame_state_diff.cpp wraps them).
void DrawStep(Guest& g, RaceScene* scene) {
  constexpr uint32_t kSplitCameraFlag = 0x80;
  constexpr uint32_t kScreenEffects[3] = {1, 5, 9};
  guest::StackFrame frame(g.ctx, 112);
  game::CameraPass* passes = At<game::CameraPass>(game::kCameraPasses);
  for (int i = 0; i < game::kCameraPassCount; i++) {
    debug::CameraPassDisable(g, &passes[i]);  // CameraPass::Disable
  }
  debug::FrameStateDiff_EnableCameraPassesForView(g);  // CameraPasses::EnableForView
  debug::FrameStateDiff_RecordCameraPassBegins(g);
  debug::CameraPassesRecordEnds(g);  // CameraPasses::RecordEnds
  const game::RaceData* race = Race();
  bool recorded;
  if (race->play_mode == game::RaceData::kPlaySplitScreen &&
      (race->camera_flags & kSplitCameraFlag) == 0) {
    recorded = passes[1].enabled != 0 && passes[2].enabled != 0;
  } else {
    recorded = passes[0].enabled != 0;
  }
  if (!recorded) {
    return;
  }
  debug::FrameStateDiff_UpdateCarScene(g);
  game::SceneryPrewriteLightSlots(g);  // the cars' light slots, this frame's
  debug::FrameStateDiff_DrawCarScene(g, *At<u32_be>(kTheCarScene), 0u);  // CarScene::DrawObjects
  debug::SceneryDraw(g, guest::At<game::SceneryManager>(scene->scenery));  // Scenery::Draw
  debug::FrameStateDiff_RecordPostEffects(g);               // PostEffects::Record
  for (int i = 0; i < 3; i++) {
    if (scene->screens[i] != 0) {
      const uint32_t effect = debug::GetPostEffect(g, kScreenEffects[i]);  // PostEffects::Get
      At<game::ScreenObject>(scene->screens[i])->source = effect;
    }
  }
  const uint32_t mode =
      At<game::Viewports>(*At<u32_be>(game::kViewports))->players[0]->mode;
  if (int32_t(mode) < 0 || int32_t(mode) > 2) {
    return;
  }
  for (const u32_be& screen : scene->screens) {
    if (screen != 0) {
      debug::RecordScreenObject(g, uint32_t(screen));  // ScreenObject::Record
    }
  }
}

}  // namespace

namespace game::race_scene {

namespace {

constexpr uint32_t kTogglePause = 0x8215A758;  // RaceSceneMachine::TogglePause
constexpr uint32_t kOnDraw = 0x8215A778;       // RaceSceneMachine::OnDraw
constexpr uint32_t kOnStart = 0x8215B090;      // RaceSceneMachine::OnStart
constexpr uint32_t kResume = 0x8215B0D0;       // RaceSceneMachine::Resume
constexpr uint32_t kOnSetUp = 0x8215B488;      // RaceSceneMachine::OnSetUp
constexpr uint32_t kOnUpdate = 0x8215B498;     // RaceSceneMachine::OnUpdate
constexpr uint32_t kOnEnd = 0x8215B738;        // RaceSceneMachine::OnEnd

// In the order the game adds them.
constexpr Transition kTransitions[] = {
    {RaceState::kStart, RaceMessage::kTick, kOnStart, RaceState::kState2},
    {RaceState::kState2, RaceMessage::kCourseReady, kOnSetUp, RaceState::kRunning},
    {RaceState::kRunning, RaceMessage::kTick, kOnUpdate, RaceState::kStay},
    {RaceState::kRunning, RaceMessage::kDraw, kOnDraw, RaceState::kStay},
    {RaceState::kRunning, RaceMessage::kLeftPause, kTogglePause, RaceState::kStay},
    {RaceState::kRunning, RaceMessage::kMessage58, kTogglePause, RaceState::kStay},
    {RaceState::kRunning, RaceMessage::kAbort, Transition::kNoHandler, RaceState::kAborting},
    {RaceState::kAborting, RaceMessage::kCourseReady, kResume, RaceState::kRunning},
    {RaceState::kRunning, RaceMessage::kLeaveRace, Transition::kNoHandler, RaceState::kLeaving},
    {RaceState::kLeaving, RaceMessage::kTick, Transition::kDoNothing, RaceState::kStay},
    {RaceState::kLeaving, RaceMessage::kDone, kOnEnd, RaceState::kUnloaded},
};

}  // namespace

// RaceSceneMachine::Init
void InitMachine(Guest& g, RaceSceneMachine* machine) {
  guest::StackFrame frame(g.ctx, 864);  // The original's: Create's frame and the functors sit on it.
  static constexpr game::FunctorSlots kSlots[] = {
      {132, 676}, {260, 484}, {196, 612}, {324, 548}, {100, 420}, {164, 452}, {772, 516},
      {228, 580}, {740, 644}, {292, 708}, {356, 388}};
  game::race_scene::Create(g);  // RaceScene::Create
  machine->machine.state = RaceState::kStart;
  AddTransitionsOnFrame(g, &machine->machine, AddressOf(machine), kTransitions, kSlots,
                        kCallerFrame);
}

}  // namespace game::race_scene

#define SBX_RACE_SCENE_FALLBACK(name)     \
  GUEST_FUNC_PROLOGUE();                  \
  Guest g(ctx, base);

// RaceScene::RaceScene
RaceScene* game::race_scene::Construct(Guest& g, RaceScene* scene) {
  InFrame(g.ctx, g.base, 112, 0x8215B64C, [&](uint32_t) {
    for (game::RaceSceneCar& car : scene->cars.cars) {
      ReturnAddress from(g, 0x8215B64C);
      SceneModelRecordInit(car.record);
    }
  });
  g.ctx.fpscr.disableFlushMode();
  for (RaceLight& light : scene->lights.lights) {
    for (Vector* v : {&light.direction, &light.level, &light.white, &light.spot, &light.cone}) {
      v->w = 1.0f;
    }
  }
  return scene;
}
extern "C" GUEST_FUNC(sub_8215B628) {
  SBX_RACE_SCENE_FALLBACK(sub_8215B628)
  ctx.r3.u64 = AddressOf(game::race_scene::Construct(g, At<RaceScene>(ctx.r3.u32)));
}

// RaceScene::Create
void game::race_scene::Create(Guest& g) {
  u32_be& slot = *At<u32_be>(kScene);
  slot = 0;
  InFrame(g.ctx, g.base, 96, 0x8215B6BC, [&](uint32_t) {
    const uint32_t memory =
        game::memory::OperatorNew(g, uint32_t(sizeof(RaceScene)));  // operator new
    if (memory != 0) {
      ReturnAddress from(g, 0x8215B6C8);
      slot = AddressOf(Construct(g, At<RaceScene>(memory)));  // RaceScene::RaceScene
    } else {
      slot = 0;
    }
  });
}
extern "C" GUEST_FUNC(sub_8215B698) {
  SBX_RACE_SCENE_FALLBACK(sub_8215B698)
  game::race_scene::Create(g);
}

// RaceScene::DestroyCars: r3 the scene's cars (+16).
extern "C" GUEST_FUNC(sub_8215B4A8) {
  SBX_RACE_SCENE_FALLBACK(sub_8215B4A8)
  DestroyCars(g, At<SceneCars>(ctx.r3.u32));
}

// RaceScene::Destroy
extern "C" GUEST_FUNC(sub_8215B6F0) {
  SBX_RACE_SCENE_FALLBACK(sub_8215B6F0)
  DestroyScene(g);
}

// RaceLights::InitEntry
extern "C" GUEST_FUNC(sub_8215A370) {
  SBX_RACE_SCENE_FALLBACK(sub_8215A370)
  ctx.fpscr.disableFlushMode();
  InitLight(g, At<RaceLight>(ctx.r3.u32), ctx.r4.s32);
}

// RaceLights::SetUp
void game::race_scene::SetUpLights(Guest& g, RaceLights* set) {
  g.ctx.fpscr.disableFlushMode();
  set->count = 0;
  set->unknown_1072 = 0;
  set->spots = 0;
  set->points = 0;
  InFrame(g.ctx, g.base, 112, 0x8215AFA8, [&](uint32_t) {
    for (int32_t i = 0; i < RaceLights::kLights; i++) {
      RaceLight& light = set->lights[i];
      InitLight(g, &light, i);
      if (light.kind == RaceLight::kDirectional) {
        set->points += 1;
      } else if (light.kind == RaceLight::kSpot) {
        set->spots += 1;
      } else {
        continue;
      }
      set->count += 1;
    }
  });
}
extern "C" GUEST_FUNC(sub_8215AF70) {
  SBX_RACE_SCENE_FALLBACK(sub_8215AF70)
  game::race_scene::SetUpLights(g, At<RaceLights>(ctx.r3.u32));
}

// Glows::SetParams
extern "C" GUEST_FUNC(sub_8228C498) {
  SBX_RACE_SCENE_FALLBACK(sub_8228C498)
  ctx.fpscr.disableFlushMode();
  SetGlowParams(g, ctx.r3.u32);
}

// RaceScene::SetEffectParams: then color filter slot 8, filters 6 and 10 in
// split screen, else filter 2.
void game::race_scene::SetEffectParams(Guest& g, int32_t kind, int32_t index) {
  g.ctx.fpscr.disableFlushMode();
  constexpr uint32_t kFrame = 112;
  // As the original: the bound is tested on kind + 2 below 2, the entry
  // indexed by kind.
  const int32_t tested = kind < 2 ? kind + 2 : kind;
  const uint32_t params = tested < 8 ? kEffectParams + uint32_t(kind * 3 + index) * kEffectParamBytes
                                     : kOtherEffectParams;
  InFrame(g.ctx, g.base, kFrame, 0x8228CA00, [&](uint32_t) { SetGlowParams(g, params); });
  if (SplitScreen()) {
    PostEffectObject* first = Effect(g, 6);
    PostEffectObject* second = Effect(g, 10);
    SetFloat(g, first, 8, kFilterValue, kFrame, 0x8228CA4C);
    SetFloat(g, second, 8, kFilterValue, kFrame, 0x8228CA7C);
  } else {
    SetFloat(g, Effect(g, 2), 8, kFilterValue, kFrame, 0x8228CA7C);
  }
}
extern "C" GUEST_FUNC(sub_8228C9A8) {
  SBX_RACE_SCENE_FALLBACK(sub_8228C9A8)
  game::race_scene::SetEffectParams(g, ctx.r3.s32, ctx.r4.s32);
}

// RaceSceneMachine::TogglePause
extern "C" GUEST_FUNC(sub_8215A758) {
  SBX_RACE_SCENE_FALLBACK(sub_8215A758)
  RaceSceneMachine* machine = At<RaceSceneMachine>(ctx.r3.u32);
  machine->paused = machine->paused == 0 ? 1 : 0;
  TogglePauseEffects(g, At<RaceScene>(*At<u32_be>(kScene)));
}

// RaceSceneMachine::Resume
extern "C" GUEST_FUNC(sub_8215B0D0) {
  SBX_RACE_SCENE_FALLBACK(sub_8215B0D0)
  RaceSceneMachine* machine = At<RaceSceneMachine>(ctx.r3.u32);
  if (machine->paused == 0) {
    return;
  }
  machine->paused = 0;
  TogglePauseEffects(g, At<RaceScene>(*At<u32_be>(kScene)));
}

// RaceScene::LoadScenery, SetUp and Update
extern "C" GUEST_FUNC(sub_82159798) {
  SBX_RACE_SCENE_FALLBACK(sub_82159798)
  LoadScenery(g, At<RaceScene>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8215B0F8) {
  SBX_RACE_SCENE_FALLBACK(sub_8215B0F8)
  SetUp(g, At<RaceScene>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8215B2A8) {
  SBX_RACE_SCENE_FALLBACK(sub_8215B2A8)
  Update(g, At<RaceScene>(ctx.r3.u32));
}

// RaceSceneMachine::Init
extern "C" GUEST_FUNC(sub_8215B768) {
  SBX_RACE_SCENE_FALLBACK(sub_8215B768)
  game::race_scene::InitMachine(g, At<RaceSceneMachine>(ctx.r3.u32));
}

// RaceSceneMachine::OnStart
extern "C" GUEST_FUNC(sub_8215B090) {
  SBX_RACE_SCENE_FALLBACK(sub_8215B090)
  RaceSceneMachine* machine = At<RaceSceneMachine>(ctx.r3.u32);
  LoadScenery(g, Scene());
  machine->paused = 0;
}

// RaceSceneMachine::OnSetUp, OnUpdate and OnDraw: the dispatch drops their answer.
extern "C" GUEST_FUNC(sub_8215B488) {
  SBX_RACE_SCENE_FALLBACK(sub_8215B488)
  SetUp(g, Scene());
}

extern "C" GUEST_FUNC(sub_8215B498) {
  SBX_RACE_SCENE_FALLBACK(sub_8215B498)
  Update(g, Scene());
}

extern "C" GUEST_FUNC(sub_8215A778) {
  SBX_RACE_SCENE_FALLBACK(sub_8215A778)
  subtick::RaceDrawStep(g, *At<u32_be>(kScene));  // Race::DrawStep (wrapped)
}

void game::RaceSetUpCarScene(Guest& g, SceneCars* cars) { SetUpCarScene(g, cars); }

void game::RaceDrawStep(Guest& g, RaceScene* scene) { DrawStep(g, scene); }

// RaceSceneMachine::OnEnd
extern "C" GUEST_FUNC(sub_8215B738) {
  SBX_RACE_SCENE_FALLBACK(sub_8215B738)
  Teardown(g, Scene());
  DestroyScene(g);
}

// RaceScene::UnloadScenery and Teardown
extern "C" GUEST_FUNC(sub_82158A88) {
  SBX_RACE_SCENE_FALLBACK(sub_82158A88)
  UnloadScenery(g);
}

extern "C" GUEST_FUNC(sub_82159728) {
  SBX_RACE_SCENE_FALLBACK(sub_82159728)
  Teardown(g, At<RaceScene>(ctx.r3.u32));
}

// RaceScene::TogglePauseEffects: r3 the race scene.
extern "C" GUEST_FUNC(sub_82159698) {
  SBX_RACE_SCENE_FALLBACK(sub_82159698)
  TogglePauseEffects(g, At<RaceScene>(ctx.r3.u32));
}
