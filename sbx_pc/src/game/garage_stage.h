// The garage stage's calls other files make, apart from its structs (car_makers.h,
// stand_models.h): car_makers.cpp's and stand_models.cpp's. `holder` is the
// stage's holder.

#pragma once

#include "game/car_registry.h"
#include "game/guest_types.h"
#include "game/math.h"

#include <cstdint>

namespace game {

struct Car;
struct GarageStageHolder;
struct SceneModel;
struct SceneModelRecord;
struct TuningScreen;

// --- car_makers.cpp

// Car ids and model blocks: the central checks. Stock: car ids 0-71, model
// blocks 0-44 (the traffic cars' rows after them in CarTires and CarWheels);
// addon cars (game/car_registry.h, IsCarId): ids and blocks from 1024.
inline constexpr int32_t kStockCarIds = 72;
// CarModels::BlockOf (sub_82158AD0): a car's model block (0 for none); an
// addon car's is its id.
uint32_t CarModelBlock(uint32_t car_id);
// The model blocks every per-block table has a row for (game/table_refs.h):
// 45, and the rows mod packages added to all of them.
uint32_t ModelBlockCount();
// A car's picture in the car lists' textures (the dealer's cards, the car
// list's logos, the online pick, the garage rows): most ids their own, some
// share one; -1 none. An addon car's: its CAR.xml's, else its base car's.
int32_t CarPictureFrame(int32_t car_id);
// SceneModelRecord::FromCar (sub_82159880): `pick` the paint pick.
void SceneModelRecordFromCar(guest::Guest& g, SceneModelRecord* record, Car* car, uint32_t pick);
// GarageStage::FitCar, SetCar, SetCarClass and ReloadModel (sub_82176C90,
// sub_8217DC40, sub_8217DCB0, sub_8217D768: `block` -1 for none), and
// ShowCarById and ShowCarByIdWithClass (sub_82180B40, sub_82180BE0).
void GarageStageFitCar(guest::Guest& g, GarageStageHolder* holder, uint32_t car);
uint32_t GarageStageSetCar(guest::Guest& g, GarageStageHolder* holder, uint32_t car, uint32_t pick);
uint32_t GarageStageSetCarClass(guest::Guest& g, GarageStageHolder* holder, uint32_t car,
                                uint32_t pick);
uint32_t GarageStageReloadModel(guest::Guest& g, GarageStageHolder* holder, int32_t block);
void GarageStageShowCarById(guest::Guest& g, uint32_t pick);
void GarageStageShowCarByIdWithClass(guest::Guest& g, uint32_t pick);
// CarData::FromGarageCar (sub_82177AB0) and TuningScreen::SetUpCarData
// (sub_821DD738).
void CarDataFromGarageCar(guest::Guest& g, uint32_t garage_car, uint32_t data);
void SetUpTuningCarData(guest::Guest& g, TuningScreen* screen);

// --- stand_models.cpp

// A sticker for GarageStage::SetSticker.
struct GarageSticker {
  int32_t area;
  uint32_t slot;
  uint32_t id;
  uint32_t flag;
  Vector position;
  float angle;
  Vector size;
};

// GarageStage::MakeModel (sub_8217DB98): `block` the model's block.
void GarageStageMakeModel(guest::Guest& g, GarageStageHolder* holder, uint32_t block,
                          uint32_t draw_word);
// GarageStage::SetDrawWord (sub_82176B90), IsBusy (sub_82177C30) and
// Command (sub_8217DFF0).
void GarageStageSetDrawWord(guest::Guest& g, GarageStageHolder* holder, uint32_t word);
bool GarageStageIsBusy(guest::Guest& g, GarageStageHolder* holder);
void GarageStageCommand(guest::Guest& g, GarageStageHolder* holder, int32_t command);
// The model's parts: SetPart, SetParts (six words), SetInteriorClass,
// SetInteriorWord, SetInteriorLevel, SetInteriorPair, SetChoice,
// ClearChoice, SetAero, SetAero2, SetWord5016, SetWheelWord, SetAccessory
// (sub_82176F50, sub_821777F8, sub_82177038, sub_821770A0, sub_82177210,
// sub_821772A0, sub_82177360, sub_821773C8, sub_821774F8, sub_82177548,
// sub_821775E8, sub_82177A68, sub_82177300).
uint32_t GarageStageSetPart(guest::Guest& g, GarageStageHolder* holder, uint32_t slot,
                            uint32_t word);
uint32_t GarageStageSetParts(guest::Guest& g, GarageStageHolder* holder,
                             const uint32_t (&words)[6]);
SceneModel* GarageStageSetInteriorClass(guest::Guest& g, GarageStageHolder* holder, int32_t value);
uint32_t GarageStageSetInteriorWord(guest::Guest& g, GarageStageHolder* holder, int32_t kind,
                                    uint32_t word);
uint32_t GarageStageSetInteriorLevel(guest::Guest& g, GarageStageHolder* holder, int32_t level);
uint32_t GarageStageSetInteriorPair(guest::Guest& g, GarageStageHolder* holder, uint32_t index,
                                    uint32_t word);
uint32_t GarageStageSetChoice(guest::Guest& g, GarageStageHolder* holder, uint32_t choice,
                              uint32_t image, uint32_t word);
uint32_t GarageStageClearChoice(guest::Guest& g, GarageStageHolder* holder, uint32_t choice);
uint32_t GarageStageSetAero(guest::Guest& g, GarageStageHolder* holder, uint32_t word);
uint32_t GarageStageSetAero2(guest::Guest& g, GarageStageHolder* holder, uint32_t word);
SceneModel* GarageStageSetWord5016(guest::Guest& g, GarageStageHolder* holder, uint32_t word);
SceneModel* GarageStageSetWheelWord(guest::Guest& g, GarageStageHolder* holder, uint32_t word);
uint32_t GarageStageSetAccessory(guest::Guest& g, GarageStageHolder* holder, int32_t accessory,
                                 uint32_t word);
// Decals and lights: SetSticker, SetDecalWord, ReloadDecals, SetLightsOn,
// ClearLightKit, SetLightKit (sub_82179428, sub_82177420, sub_82176F10,
// sub_82177470, sub_82177630, sub_821776C8).
SceneModel* GarageStageSetSticker(guest::Guest& g, GarageStageHolder* holder,
                                  const GarageSticker& sticker);
void GarageStageSetDecalWord(guest::Guest& g, GarageStageHolder* holder, uint32_t word);
void GarageStageReloadDecals(guest::Guest& g, GarageStageHolder* holder);
SceneModel* GarageStageSetLightsOn(guest::Guest& g, GarageStageHolder* holder, uint32_t on);
uint32_t GarageStageClearLightKit(guest::Guest& g, GarageStageHolder* holder, int32_t group);
void GarageStageSetLightKit(guest::Guest& g, GarageStageHolder* holder, int32_t which,
                            uint32_t value, uint32_t kit, float red, float green, float blue);
// Wheels: SetTireGrade, SetWheelExtras, FitAxles, SetAeroSet (sub_82177180,
// sub_82177120, sub_82176BE8, sub_8217BAA8), and the tuning screen's
// SetTireGrade, StepSecondWheels and PreviewWheel (sub_821CAF70,
// sub_821CADC8, sub_821DDE78).
uint32_t GarageStageSetTireGrade(guest::Guest& g, GarageStageHolder* holder, int32_t which,
                                 uint32_t grade);
uint32_t GarageStageSetWheelExtras(guest::Guest& g, GarageStageHolder* holder, uint32_t word,
                                   uint32_t texture);
void GarageStageFitAxles(guest::Guest& g, GarageStageHolder* holder, uint32_t car);
uint32_t GarageStageSetAeroSet(guest::Guest& g, GarageStageHolder* holder, uint32_t set,
                               uint32_t fifth, uint32_t sixth);
void SetTuningTireGrade(guest::Guest& g, int32_t which, uint32_t choice);
void TuningScreenStepSecondWheels(guest::Guest& g, TuningScreen* screen);
void TuningScreenPreviewWheel(guest::Guest& g, TuningScreen* screen, int32_t number,
                              int32_t which);

}  // namespace game
