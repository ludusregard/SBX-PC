// Unlocks the four cut cars (ECLI, S30, L86, T86) from the start of a career.
// The starter and shop car lists (sub_8217F2A0, sub_82272370, sub_8224A0E8)
// only offer cars whose unlock bit is set; a new game leaves out the cut cars
// (and CON_X and BOSS00, won in play). Both ways to start a career are wrapped;
// a save in progress is left as it is. The cut cars' price stays 999999.
//
// Their parts: the menus offer part levels these cars have no models for, and the
// body kit and aero set tables (0x82009318, 0x82009990) end after block 17, so a kit
// on a cut car read its part words from unrelated data. CutCars_PartWord makes a
// missing variant the stock part, and the cut cars get no kit (docs/game_data.md,
// "Part slots").

#include "hooks/unlock_cut_cars.h"

#include "base/settings.h"
#include "game/guest_types.h"
#include "guest.h"
#include "hooks/native_calls.h"
#include "base/log.h"


SBX_SETTING_BOOL(unlock_cut_cars, true, "Game", "Cars",
                 "Cut cars available from a new game. Experimental.");

namespace {

constexpr uint32_t kCarUnlockBits = 0x1985C;  // In the save; bit n = car id n.

// Car ids, all in the first word of the unlock bits.
constexpr uint32_t kEcli = 3;
constexpr uint32_t kS30 = 9;
constexpr uint32_t kL86 = 18;
constexpr uint32_t kT86 = 20;
constexpr uint32_t kCutCars = (1u << kEcli) | (1u << kS30) | (1u << kL86) | (1u << kT86);

// Their model blocks.
constexpr int32_t kFirstCutCarBlock = 19;  // ECLI
constexpr int32_t kLastCutCarBlock = 22;   // T86

// Set a's part slots: asset 893 + 226 x block + slot (CarParts::LoadSetA).
constexpr uint32_t kPartsSetAFirst = 893;
constexpr uint32_t kPartsSetABlock = 226;

// Each parts record word's first set-a slot and slot count (CarParts::SlotOf); -1 for
// the words left alone (1 the coolers, 6 the kit, 7 the mirrors, 11 the engine).
struct PartSlots {
  int32_t first;
  int32_t count;
};
constexpr PartSlots kWordSlots[13] = {
    {0, 13},    // 0 front bumper
    {-1, 0},    // 1
    {104, 13},  // 2 rear bumper
    {117, 13},  // 3 side skirts
    {130, 13},  // 4 rear spoiler (13: none)
    {143, 8},   // 5 bonnet
    {-1, 0},    // 6
    {-1, 0},    // 7
    {181, 4},   // 8 headlights
    {185, 4},   // 9 tail lights
    {190, 6},   // 10 fenders
    {-1, 0},    // 11
    {211, 5},   // 12 mufflers
};
constexpr int kRearSpoilerWord = 4;
constexpr uint32_t kNoRearSpoiler = 13;

// Archive::AssetSize: 0 for an empty asset. Patched files count.
uint32_t AssetSize(guest::Guest& g, uint32_t id) { return g.Call(sub_820A0860, id); }

void UnlockCutCars(uint8_t* base, uint32_t save) {
  if (!SBX_GET(unlock_cut_cars) || save == 0) {
    return;
  }
  uint32_t address = save + kCarUnlockBits;
  uint32_t bits = guest::LoadU32(base, address);
  guest::StoreU32(base, address, bits | kCutCars);
  SBX_LOG_INFO("unlock_cut_cars: cut cars unlocked in the save at {:08X} (bits {:08X})",
               save, bits);
}

}  // namespace

// SaveData::NewGame (sub_82113FB0): r3 = the save. Also run at boot on empty saves.
extern "C" REX_FUNC(sub_82113FB0) {
  uint32_t save = ctx.r3.u32;
  hooks::NativeSaveData_NewGame(ctx, base);
  UnlockCutCars(base, save);
}

// SaveData::NewGameKeepCars (sub_82114278): r3 = the save. Runs NewGame, then
// copies the old unlock bits back.
extern "C" REX_FUNC(sub_82114278) {
  uint32_t save = ctx.r3.u32;
  hooks::NativeSaveData_NewGameKeepCars(ctx, base);
  UnlockCutCars(base, save);
}

namespace hooks {

bool CutCars_IsCutCarBlock(int32_t block) {
  return SBX_GET(unlock_cut_cars) && block >= kFirstCutCarBlock && block <= kLastCutCarBlock;
}

uint32_t CutCars_PartWord(guest::Guest& g, int32_t block, int index, uint32_t word) {
  if (!CutCars_IsCutCarBlock(block) || index < 0 || index >= 13) {
    return word;
  }
  const PartSlots slots = kWordSlots[index];
  if (slots.first < 0 || (index == kRearSpoilerWord && word == kNoRearSpoiler)) {
    return word;
  }
  const uint32_t stock = index == kRearSpoilerWord ? kNoRearSpoiler : 0;
  if (word >= uint32_t(slots.count)) {
    return stock;
  }
  const uint32_t asset =
      kPartsSetAFirst + kPartsSetABlock * uint32_t(block) + uint32_t(slots.first) + word;
  return AssetSize(g, asset) != 0 ? word : stock;
}

}  // namespace hooks
