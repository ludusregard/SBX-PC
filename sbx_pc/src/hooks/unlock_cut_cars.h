// The cut cars (ECLI, L86, S30, T86): their part fixes (--unlock_cut_cars).

#pragma once

#include <cstdint>

namespace guest {
struct Guest;
}
namespace game {
struct SaveData;
}

namespace hooks {

// unlock_cut_cars is on (the leaderboards rank the cut cars only then).
bool CutCars_Unlocked();

// Whether `block` is a cut car's model block (19 ECLI, 20 L86, 21 S30, 22 T86, or an
// addon block whose base is one) with --unlock_cut_cars on. The body kit and aero set
// tables only cover blocks 0-17, so these cars get no kit.
bool CutCars_IsCutCarBlock(int32_t block);

// A parts record word (`index` 0 to 12) for the model block: on a cut car, a variant with no
// model (an empty set-a asset, or a word outside its kind's slots) becomes the stock part, 0,
// or for the rear spoiler none, 13. Other blocks and words get `word` back.
uint32_t CutCars_PartWord(guest::Guest& g, int32_t block, int index, uint32_t word);

// SaveData::NewGame and NewGameKeepCars (sub_82113FB0, sub_82114278), with
// the cut cars' unlock bits set after them.
void CutCars_NewGame(guest::Guest& g, game::SaveData* save);
void CutCars_NewGameKeepCars(guest::Guest& g, game::SaveData* save);

}  // namespace hooks
