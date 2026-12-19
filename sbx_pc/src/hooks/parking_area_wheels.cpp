// Garage wheels in the parking area. Its scene asks for model set b (the race's)
// like the race does, so the parked cars get the race's simple wheels. Three
// places pick the wheel part by the model set: Wheels::SetUp (sub_820D8DD8),
// WheelPoints::SetUp (sub_820E8250) and SceneWheels::Draw (sub_820ECA60), the
// last two by the car scene's +4. Here 1 picks set a's part and 2 and 3 run with
// +4 at 0, so all three agree. Bodies stay set b's, with their shadow part.
// Nothing else under 2 and 3 reads +4 (their callees read only +5024).
// See docs/functions.md.

#include "hooks/parking_area_wheels.h"

#include "base/settings.h"
#include "guest.h"
#include "hooks/native_calls.h"
#include "base/log.h"


SBX_SETTING_BOOL(parking_area_garage_wheels, true, "Game", "Cars",
                 "Detailed garage wheels on parking area cars.");

namespace {

constexpr uint32_t kCarScene = 0x826B2B24;  // Holds the car scene (writable).
constexpr uint32_t kSceneModelSet = 4;      // The car scene's model set.

bool garage_wheels = false;  // Taken at the last car scene set-up.

// Model set 0 (set a) for the call, put back after.
void AsSetA(PPCContext& ctx, uint8_t* base, PPCFunc* original) {
  const uint32_t scene = guest::LoadU32(base, kCarScene);
  if (!garage_wheels || scene == 0) {
    original(ctx, base);
    return;
  }
  const uint32_t field = scene + kSceneModelSet;
  const uint32_t set = guest::LoadU32(base, field);
  guest::StoreU32(base, field, 0);
  original(ctx, base);
  guest::StoreU32(base, field, set);
}

}  // namespace

namespace hooks {

bool ParkingArea_GarageWheels() { return garage_wheels; }

}  // namespace hooks

// ParkingArea::SetUpScene (sub_82225548). The flag is taken here, so a change
// applies from the next scene.
extern "C" REX_FUNC(sub_82225548) {
  garage_wheels = SBX_GET(parking_area_garage_wheels);
  if (garage_wheels) {
    SBX_LOG_INFO("parking_area_garage_wheels: parking area scene: garage wheels");
  }
  hooks::NativeLocationScreen_SetUpScene(ctx, base);
}

// The race's car scene set-up (sub_8215A250).
extern "C" REX_FUNC(sub_8215A250) {
  garage_wheels = false;
  hooks::NativeRaceScene_SetUpCarScene(ctx, base);
}

// GarageStage's car scene set-up (sub_8217E9F0), already set a.
extern "C" REX_FUNC(sub_8217E9F0) {
  garage_wheels = false;
  hooks::NativeType67Modes_CreateStandScene(ctx, base);
}

// WheelPoints::SetUp (sub_820E8250)
extern "C" REX_FUNC(sub_820E8250) {
  AsSetA(ctx, base, hooks::NativeSecondSet_WheelPointsSetUp);
}

// SceneWheels::Draw (sub_820ECA60)
extern "C" REX_FUNC(sub_820ECA60) {
  AsSetA(ctx, base, hooks::NativePartDraws_SceneWheelsDraw);
}
