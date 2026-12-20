// The tuning shop screen: its machine's handlers and the
// helpers its menus share. The screen object is car_makers.h's TuningScreen.

#pragma once

#include "game/car_makers.h"
#include "game/guest_types.h"

#include <climits>
#include <cmath>

namespace game {

struct PowerCurve;
struct UiMovie;

// The screen's UI movies: the shop, the vinyl editor, the sticker editor, and the
// mode's dialog.
constexpr uint32_t kTuningMovie = 2;
constexpr uint32_t kVinylMovie = 13;
constexpr uint32_t kStickerMovie = 14;
constexpr uint32_t kTuningDialogMovie = 16;

// TuningScreen::state
struct TuningState {
  static constexpr int32_t kMainMenu = 3;
  static constexpr int32_t kCategoryMenu = 4;
  static constexpr int32_t kConfirmEquip = 11;
};

// The machine's handlers (TuningMachine::Init's table).
void InitTuningMachine(guest::Guest& g, TuningScreen* screen);        // sub_821E5928
void CreateTuningScreen(guest::Guest& g, TuningScreen* screen);       // sub_821CCA00
void OpenTuningMovies(guest::Guest& g, TuningScreen* screen);         // sub_821CA2E8
void WaitForTuningMovies(TuningScreen* screen);                       // sub_821CCF20
void StartTuningScreen(guest::Guest& g, TuningScreen* screen);        // sub_821E5728
void UnloadTuningScreen(guest::Guest& g, TuningScreen* screen);       // sub_821D4E38
void CloseTuningScreen(TuningScreen* screen, MessageDispatcher* dispatcher);  // sub_821D4EB8
void DestroyTuningScreen(guest::Guest& g, TuningScreen* screen);      // sub_821CA280
void TuningDialogClosed(guest::Guest& g, TuningScreen* screen,
                        MessageDispatcher* dispatcher);               // sub_821D6CD8

void SetUpTuningScreen(guest::Guest& g, TuningScreen* screen);  // sub_821DFF48

// DecalImages::Reset, SavePlaceholders and SavePlaceholders14 (sub_821FC6D0, sub_82205F30,
// sub_821F6C70).
void ResetDecalImages(DecalImages* images);
void SaveDecalPlaceholders(DecalImages* images);
void SaveStickerPlaceholders(DecalImages* images);

// The car data rebuilt from the selected garage car and the shown numbers worked out
// (Start's and SetCarStats' first steps; `curve` on the caller's frame).
void ComputeCarStats(guest::Guest& g, TuningScreen* screen, PowerCurve* curve);
void SetCarStats(guest::Guest& g, TuningScreen* screen);  // sub_821DDBC8

// TuningScreen::LoadInteriorSlots (sub_821DC6C0)
void LoadInteriorSlots(TuningScreen* screen);

// TuningScreen::CategoryItemCount and WheelNumber (sub_821CABF8, sub_821CC410).
uint32_t CategoryItemCount(const TuningScreen* screen);
int32_t WheelNumber(uint32_t group, int32_t index);
// UiMovie::SetText (sub_8211C3C8) with one argument word (the rest passed as 0).
void SetText(guest::Guest& g, UiMovie* movie, int32_t scene, uint32_t child, uint32_t string,
             uint64_t argument = 0);
// TuningScreen::Command53 (sub_821F5C68): the running command finished.
void FinishCommand(ScreenPages* pages);
// The queue reset to `state` with nothing running.
void ResetCommandQueue(ScreenPages* pages, int32_t state);
// `command` queued (then `after`, -1 none), returning to `state`.
void QueueCommands(ScreenPages* pages, int32_t command, int32_t after, int32_t state);

// The menu's part tables (tuning_tables.cpp): TuningScreen::GetPrice (sets the last
// price), GetCurrentChoice, GetChoiceFlag and IsItemAvailable (sub_821CB698,
// sub_821CBDA0, sub_821CC170, sub_821CC050).
int32_t GetPrice(TuningScreen* screen);
int32_t GetCurrentChoice(const TuningScreen* screen);
int32_t GetChoiceFlag(const TuningScreen* screen, uint32_t choice);
int32_t IsItemAvailable(const TuningScreen* screen, uint32_t choice);
// The tables filled from the garage car and the save: TuningScreen::LoadCurrentChoices
// and LoadUnlockedParts (sub_821D88F0, sub_821CE500).
void LoadCurrentChoices(guest::Guest& g, TuningScreen* screen);
void LoadUnlockedParts(TuningScreen* screen);
// TuningScreen::SetPrices (sub_821D9198): the prices from the garage car's value.
void SetPrices(TuningScreen* screen);
// TuningScreen::LoadOwnedParts (sub_821D9EF0): the owned flags from the car's and the
// save's bits.
void LoadOwnedParts(guest::Guest& g, TuningScreen* screen);
// TuningScreen::StoreToGarageCar (sub_821DB068): the choices written back to the car.
void StoreToGarageCar(guest::Guest& g, TuningScreen* screen);
// TuningScreen::EquipChoice (sub_821DD888): the menu's choice written to the car.
void EquipChoice(TuningScreen* screen);

// The stand's setters as the screen calls them: GarageStage::SetColor (sub_8217A5E0),
// sub_82177598, TuningScreen::SetAccessory, SetInteriorPair, SetCaliper and
// ApplyDecalWord (sub_821CB120, sub_821CB188, sub_821D8770, sub_821FC620).
void StandSetColor(guest::Guest& g, GarageStageHolder* holder, uint32_t piece, float red,
                   float green, float blue);
uint32_t SetStandRecordWord(guest::Guest& g, GarageStageHolder* holder, uint32_t value);
uint32_t SetStandAccessory(guest::Guest& g, uint32_t slot, uint32_t word);
uint32_t SetStandInteriorPair(guest::Guest& g, uint32_t slot, uint32_t choice);
uint32_t SetStandCaliper(guest::Guest& g, const TuningScreen* screen, uint32_t word,
                         uint32_t choice);
void ApplyDecalWord(guest::Guest& g, TuningScreen* screen);
// TuningScreen::Refresh (sub_821E1ED0): the screen redrawn for its state; false for the
// states that keep asking.
bool RefreshTuningScreen(guest::Guest& g, TuningScreen* screen);
// TuningMachine::StickerDialogNo (sub_821F5CA8): the sticker editor's questions answered no.
void StickerDialogNo(guest::Guest& g, TuningScreen* screen);
// TuningScreen::SetLightKind1Bar (sub_821E9370) and SetPaintGradients
// (sub_821E7990; tuning_menu_pages.cpp).
void SetLightKind1Bar(TuningScreen* screen);
void SetPaintGradients(guest::Guest& g, TuningScreen* screen);
// TuningScreen::ShowStickerPicker (sub_821F9CA0; sticker_editor.cpp)
void ShowStickerPicker(guest::Guest& g, TuningScreen* screen, bool show);

// The selected garage car.
SavedCar& TuningGarageCar(const TuningScreen* screen);
// WheelShop::MaxInchUp (sub_821ED5D8; wrapped by src/hooks/cut_car_wheels.cpp):
// the inches the wheel shop offers for the garage's car shown.
uint32_t WheelShopMaxInchUp(const TuningScreen* screen);

// The tuning interior page's meter marks for a car (InteriorMarks, by car id;
// game/table_refs.h): seven (x, y) pairs.
struct InteriorMarks {
  struct Mark {
    i32_be x;
    i32_be y;
  };
  Mark marks[7];
};
GUEST_SIZE(InteriorMarks, 56);

}  // namespace game
