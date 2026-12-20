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
#include "game/guest_types.h"
#include "game/location_screen.h"
#include "guest.h"
#include "base/log.h"
#include "game/part_draws.h"
#include "game/race_scene.h"
#include "game/type67_modes.h"
#include "game/wheel_setups.h"


SBX_SETTING_BOOL(parking_area_garage_wheels, true, "Game", "Cars",
                 "Detailed garage wheels on parking area cars.");

namespace {

constexpr uint32_t kCarScene = 0x826B2B24;  // Holds the car scene (writable).
constexpr uint32_t kSceneModelSet = 4;      // The car scene's model set.

bool garage_wheels = false;  // Taken at the last car scene set-up.

// Model set 0 (set a) for the call, put back after.
template <typename Call>
void AsSetA(uint8_t* base, const Call& original) {
  const uint32_t scene = guest::LoadU32(base, kCarScene);
  if (!garage_wheels || scene == 0) {
    original();
    return;
  }
  const uint32_t field = scene + kSceneModelSet;
  const uint32_t set = guest::LoadU32(base, field);
  guest::StoreU32(base, field, 0);
  original();
  guest::StoreU32(base, field, set);
}

}  // namespace

namespace hooks {

bool ParkingArea_GarageWheels() { return garage_wheels; }

}  // namespace hooks

// ParkingArea::SetUpScene (sub_82225548). The flag is taken here, so a change
// applies from the next scene.
extern "C" GUEST_FUNC(sub_82225548) {
  garage_wheels = SBX_GET(parking_area_garage_wheels);
  if (garage_wheels) {
    SBX_LOG_INFO("parking_area_garage_wheels: parking area scene: garage wheels");
  }
  guest::Guest g(ctx, base);
  game::ParkingAreaSetUpScene(g, guest::At<game::FrontEndScreen>(ctx.r3.u32));
}

// The race's car scene set-up (sub_8215A250).
void hooks::SetUpRaceCarScene(guest::Guest& g, game::SceneCars* cars) {
  garage_wheels = false;
  game::RaceSetUpCarScene(g, cars);
}

extern "C" GUEST_FUNC(sub_8215A250) {
  guest::Guest g(ctx, base);
  hooks::SetUpRaceCarScene(g, guest::At<game::SceneCars>(ctx.r3.u32));
}

// GarageStage's car scene set-up (sub_8217E9F0), already set a.
void hooks::CreateStandScene(guest::Guest& g, uint32_t kind) {
  garage_wheels = false;
  game::StandSceneCreate(g, kind);
}

extern "C" GUEST_FUNC(sub_8217E9F0) {
  guest::Guest g(ctx, base);
  hooks::CreateStandScene(g, ctx.r3.u32);
}

// WheelPoints::SetUp (sub_820E8250)
void hooks::WheelPointsSetUp(guest::Guest& g, game::WheelPoints* points) {
  AsSetA(g.base, [&] { game::WheelPointsSetUp(g, points); });
}

extern "C" GUEST_FUNC(sub_820E8250) {
  guest::Guest g(ctx, base);
  hooks::WheelPointsSetUp(g, guest::At<game::WheelPoints>(ctx.r3.u32));
}

// SceneWheels::Draw (sub_820ECA60)
void hooks::SceneWheelsDraw(guest::Guest& g, game::SceneWheels* wheels,
                            game::SceneModelBlock* block) {
  AsSetA(g.base, [&] { game::SceneWheelsDraw(g, wheels, block); });
}

extern "C" GUEST_FUNC(sub_820ECA60) {
  guest::Guest g(ctx, base);
  hooks::SceneWheelsDraw(g, guest::At<game::SceneWheels>(ctx.r3.u32),
                         guest::At<game::SceneModelBlock>(ctx.r4.u32));
}
