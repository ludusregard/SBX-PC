// Stock wheels and inch-ups for the cut cars (ECLI, L86, S30, T86). The game
// gives blocks 19-22 AD00 in sub_820D3620; here the ECLI keeps its own stock
// wheel, and the L86, S30 and T86 get the BOSS00's or the LORRY's steelies.
// Wheel numbers are only filled while -1. See docs/game_data.md.

#include "base/settings.h"
#include "game/car_registry.h"
#include "game/car_models.h"
#include "game/tuning_screen.h"
#include "guest.h"
#include "hooks/cut_car_wheels.h"
#include "base/log.h"


SBX_SETTING_BOOL(cut_car_wheels, true, "Game", "Cars",
                 "Stock wheels and inch-ups for the cut cars.");
SBX_SETTING_BOOL(cut_car_steelies, true, "Game", "Cars",
                 "Steel wheels on the L86, S30 and T86. Needs cut_car_wheels.");

namespace {

constexpr int32_t kEcliBlock = 19;
constexpr int32_t kBoss00Block = 23;
constexpr int32_t kTraffic = 3;  // car model + 28 for traffic.
constexpr uint32_t kLorryXpr = 586 + 3 * 20;  // Wheel 20: 646.

// Car ids.
constexpr uint32_t kEcliId = 3;
constexpr uint32_t kS30Id = 9;
constexpr uint32_t kL86Id = 18;
constexpr uint32_t kT86Id = 20;

bool IsSteelieBlock(int32_t block) { return block >= 20 && block <= 22; }  // L86, S30, T86.

bool UseSteelies() { return SBX_GET(cut_car_wheels) && SBX_GET(cut_car_steelies); }

// After sub_820D8860 / sub_820D8900: a stock wheel on the L86, S30 or T86
// becomes the LORRY's. second_offset: 1 the rim (587 + 3i), 2 the brake (588 + 3i).
void UseLorryWheels(uint8_t* base, uint32_t car, uint32_t second_offset) {
  if (!UseSteelies() || int32_t(guest::LoadU32(base, car + 28)) == kTraffic) {
    return;
  }
  // An addon car's: its base's block (its model files).
  int32_t block = int32_t(game::ModelAssetBlock(guest::LoadU32(base, guest::LoadU32(base, car + 24) + 32)));
  if (!IsSteelieBlock(block)) {
    return;
  }
  // Front: wheel number +44, XPR2 +2144, model +1168. Rear: +60, +2168, +1192.
  if (int32_t(guest::LoadU32(base, car + 44)) == -1) {
    guest::StoreU32(base, car + 2144, kLorryXpr);
    guest::StoreU32(base, car + 1168, kLorryXpr + second_offset);
  }
  if (int32_t(guest::LoadU32(base, car + 60)) == -1) {
    guest::StoreU32(base, car + 2168, kLorryXpr);
    guest::StoreU32(base, car + 1192, kLorryXpr + second_offset);
  }
}

// Found the way sub_821ED5D8 does: [menu+18904] the save, garage slots at
// +6120 (1,964 bytes each, car id at +224), a linked list of slot numbers from
// +6120+204 walked [save+0x19858] steps.
uint32_t ShopCarId(uint8_t* base, uint32_t menu) {
  auto load_s16 = [&](uint32_t address) { return int16_t(GUEST_LOAD_U16(address)); };
  uint32_t save = guest::LoadU32(base, menu + 18904);
  uint32_t slots = save + 6120;
  uint32_t steps = guest::LoadU32(base, save + 0x19858);
  uint32_t entry = (uint32_t(int32_t(load_s16(slots + 204))) << 2) + slots;
  for (; steps != 0; --steps) {
    entry = (uint32_t(int32_t(load_s16(entry))) << 2) + slots;
  }
  int32_t slot = load_s16(entry + 2);
  return guest::LoadU32(base, slots + uint32_t(slot) * 1964 + 224);
}

}  // namespace

// sub_821ED5D8: r3 the tuning menu; returns the wheel shop's inch-up count
// (20 inches minus the stock rim, at most 4; 0 for the cut cars).
uint32_t hooks::CutCarWheels_MaxInchUp(guest::Guest& g, uint32_t menu) {
  uint8_t* base = g.base;
  const uint32_t inches = game::WheelShopMaxInchUp(guest::At<game::TuningScreen>(menu));
  if (!SBX_GET(cut_car_wheels) || inches != 0) {
    return inches;
  }
  const uint32_t car = uint32_t(game::CarBaseId(int32_t(ShopCarId(base, menu))));  // an addon car: its base's
  if (car == kEcliId) {
    return 3;
  }
  if (car == kS30Id || car == kL86Id || car == kT86Id) {
    return 4;
  }
  return 0;
}

extern "C" GUEST_FUNC(sub_821ED5D8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = hooks::CutCarWheels_MaxInchUp(g, ctx.r3.u32);
}

// Wheels::BlockDefault (sub_820D3620): r3 a model block (18 or more), r4 and
// r5 the front and rear wheel numbers to fill in.
void hooks::CutCarWheels_BlockDefault(guest::Guest& g, int32_t block, uint32_t front,
                                      uint32_t rear) {
  uint8_t* base = g.base;
  guest::i32_be* front_number = guest::At<guest::i32_be>(front);
  guest::i32_be* rear_number = guest::At<guest::i32_be>(rear);
  if (SBX_GET(cut_car_wheels)) {
    if (block == kEcliBlock || (IsSteelieBlock(block) && UseSteelies())) {
      guest::StoreU32(base, front, uint32_t(-1));
      guest::StoreU32(base, rear, uint32_t(-1));
      SBX_LOG_INFO("cut_car_wheels: block {}: stock wheel", block);
      return;
    }
    if (IsSteelieBlock(block)) {
      game::WheelsBlockDefault(kBoss00Block, front_number, rear_number);
      SBX_LOG_INFO("cut_car_wheels: block {}: the BOSS00's wheels (front {}, rear {})", block,
                   int32_t(guest::LoadU32(base, front)), int32_t(guest::LoadU32(base, rear)));
      return;
    }
  }
  game::WheelsBlockDefault(block, front_number, rear_number);
}

extern "C" GUEST_FUNC(sub_820D3620) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  hooks::CutCarWheels_BlockDefault(g, ctx.r3.s32, ctx.r4.u32, ctx.r5.u32);
}

void hooks::CutCarWheels_PickSetA(guest::Guest& g, uint32_t car) {
  game::WheelsPickSetA(guest::At<game::Wheels>(car));
  UseLorryWheels(g.base, car, 1);
}

extern "C" GUEST_FUNC(sub_820D8860) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  hooks::CutCarWheels_PickSetA(g, ctx.r3.u32);
}

void hooks::CutCarWheels_PickSetB(guest::Guest& g, uint32_t car) {
  game::WheelsPickSetB(guest::At<game::Wheels>(car));
  UseLorryWheels(g.base, car, 2);
}

extern "C" GUEST_FUNC(sub_820D8900) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  hooks::CutCarWheels_PickSetB(g, ctx.r3.u32);
}
