// The tuning shop screen (--native_tuning_screen): the menus' helpers, the stand's
// setters it uses, and the debug overlay's steps.

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/race_screens.h"
#include "game/scene.h"
#include "game/scene_models.h"
#include "game/tuning_screen.h"
#include "game/ui_movies.h"
#include "game/vehicle.h"
#include "game/units.h"

SBX_SETTING_BOOL(native_tuning_screen, true, "Overrides", "Menus", "Tuning shop screen.");

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;

bool On() { return SBX_GET(native_tuning_screen); }

constexpr uint32_t kCarScene = 0x826B2B24;  // Holds the car scene.
constexpr uint32_t kStageModelPool = 7;

// The stats texts: movie 2's scene 18.
constexpr int32_t kStatsScene = 18;
constexpr uint32_t kNumberString = 8;
constexpr uint32_t kTorqueString = 437;

GarageStageHolder* Stand() { return At<StandScreens>(*At<u32_be>(kStandScreens))->holder; }

}  // namespace

// UiMovie::SetText with one argument word (the rest passed as 0).
void SetText(Guest& g, UiMovie* movie, int32_t scene, uint32_t child, uint32_t string,
             uint64_t argument) {
  g.Call(sub_8211C3C8, movie, scene, child, string, argument, 0u, 0u, 0u);  // UiMovie::SetText
}

// TuningScreen::CategoryItemCount
uint32_t CategoryItemCount(const TuningScreen* screen) {
  static constexpr uint32_t kCounts[] = {4, 5, 1, 3, 10, 8, 4};
  const uint32_t category = uint32_t(int32_t(screen->category));
  return category < std::size(kCounts) ? kCounts[category] : 0;
}

// TuningScreen::WheelNumber: a wheel's number from its group (brand) and its index in it.
int32_t WheelNumber(uint32_t group, int32_t index) {
  static constexpr int32_t kFirst[] = {0,   1,   39,  47,  72,  99,  116, 123, 124,
                                       126, 135, 144, 147, 162, 163, 165, 170};
  return group < std::size(kFirst) ? index + kFirst[group] : 0;
}

// The command finished: back to the state it was queued from, or the next command.
// (TuningScreen::Command53)
void FinishCommand(ScreenPages* pages) { FinishTransition(pages); }

void ResetCommandQueue(ScreenPages* pages, int32_t state) { ScreenPagesInit(pages, state); }

void QueueCommands(ScreenPages* pages, int32_t command, int32_t after, int32_t state) {
  StartTransition(pages, command, after, state);
}

// GarageStage::SetColor: one of the six SetColor setters by `piece` (0 to 5).
void StandSetColor(Guest& g, GarageStageHolder* holder, uint32_t piece, float red, float green,
                   float blue) {
  static constexpr Guest::Function* kSetters[] = {sub_821790C8, sub_82179158, sub_821791E8,
                                                  sub_82179278, sub_82179308, sub_82179398};
  if (piece >= std::size(kSetters)) {
    return;
  }
  g.ctx.f1.f64 = red;
  g.ctx.f2.f64 = green;
  g.ctx.f3.f64 = blue;
  g.Call(kSetters[piece], holder);  // GarageStage::SetColor0 to SetColor5
}

// The stand model's car record's word +3676 set and the record applied (0 while the
// model is still loading).
uint32_t SetStandRecordWord(Guest& g, GarageStageHolder* holder, uint32_t value) {
  CarScene* scene = At<CarScene>(*At<u32_be>(kCarScene));
  // A model not in use is address 0's, which the original writes.
  SceneModel* model = reinterpret_cast<SceneModel*>(guest::Host(
      AddressOf(CarScenePoolObject(scene, kStageModelPool, holder->stage->model_index))));
  model->record.car.unknown_3676[0] = value;
  return SceneModelApplyRecord(g, model);
}

// TuningScreen::SetAccessory: the interior slot's choice as the stand's accessory.
uint32_t SetStandAccessory(Guest& g, uint32_t slot, uint32_t word) {
  uint32_t accessory = 0;
  if (slot == 0) {
    accessory = 3;
    word = 0;
  } else if (slot == 1) {
    accessory = 2;
    if (int32_t(word) == 3) {
      word = 4;
    } else if (int32_t(word) == 4) {
      word = 3;
    }
  } else if (slot == 2) {
    accessory = 1;
  }
  return g.Call(sub_82177300, Stand(), accessory, word);  // GarageStage::SetAccessory
}

// TuningScreen::SetInteriorPair: the interior slot's choice as the stand's pair word.
uint32_t SetStandInteriorPair(Guest& g, uint32_t slot, uint32_t choice) {
  const uint32_t part = slot < 5 ? slot : 0;
  uint32_t word = 0;
  if (part == 1 || part == 2) {
    static constexpr uint32_t kWords[] = {2, 1, 3};
    word = choice < 3 ? kWords[choice] : 0;
  } else if (part == 3 || part == 4) {
    if (choice == 0) {
      word = 1;
    } else if (choice == 1) {
      word = 2;
    } else if (part == 4 && choice == 3) {
      word = 3;
    }
  }
  return g.Call(sub_821772A0, Stand(), part, word);  // GarageStage::SetInteriorPair
}

// TuningScreen::SetCaliper: the calipers' choice as the stand's texture; choice 0 is the
// car's own (car 4's, cars 7, 12 and 14's, or the rest's).
uint32_t SetStandCaliper(Guest& g, const TuningScreen* screen, uint32_t word, uint32_t choice) {
  uint32_t texture = 0;
  switch (choice) {
    case 0: {
      const uint32_t car_id =
          reinterpret_cast<const Car*>(TuningGarageCar(screen).car)->car_id;
      texture = car_id == 4 ? 6 : (car_id == 7 || car_id == 12 || car_id == 14) ? 5 : 4;
      break;
    }
    case 1:
      texture = 4;
      break;
    case 2:
      texture = 6;
      break;
    case 3:
      texture = 0;
      break;
    case 4:
      texture = 5;
      break;
  }
  return g.Call(sub_82177120, Stand(), word, texture);  // GarageStage::SetWheelExtras
}

// TuningScreen::ApplyDecalWord: a pending stand action 9 or 10 sets the stand's word to 1
// or 0; any pending action is then cleared.
void ApplyDecalWord(Guest& g, TuningScreen* screen) {
  const int32_t action = screen->stand_action;
  if (action == 9 || action == 10) {
    g.Call(sub_82177420, Stand(), action == 9 ? 1u : 0u);  // GarageStage::SetDecalWord
  }
  screen->stand_action = -1;
}

// TuningScreen::SetCarStats: the car's numbers worked out again and shown, with the
// spec's two choices' names.
void SetCarStats(Guest& g, TuningScreen* screen) {
  guest::StackFrame frame(g.ctx, 1200);
  UiMovie* movie = FindMovie(kTuningMovie);
  ComputeCarStats(g, screen, At<PowerCurve>(frame.Local(96)));
  const uint32_t drive = screen->unknown_20788;
  if (drive < 5) {
    SetText(g, movie, kStatsScene, 5, 422 + drive);
  }
  const uint32_t kind = screen->turbo;
  if (kind < 2) {
    SetText(g, movie, kStatsScene, 6, 427 + kind);
  }
  SetText(g, movie, kStatsScene, 7, kNumberString, uint32_t(int32_t(screen->shown_displacement)));
  SetText(g, movie, kStatsScene, 8, kNumberString, units::ShownWeight(uint32_t(int32_t(screen->shown_weight))));
  SetText(g, movie, kStatsScene, 11, kNumberString, units::ShownPower(uint32_t(int32_t(screen->shown_power))));
  // The torque goes in f1 and, as its bits, in r7.
  const double torque = float(units::ShownTorque(float(screen->shown_torque)));
  g.ctx.f1.f64 = torque;
  SetText(g, movie, kStatsScene, 12, kTorqueString, std::bit_cast<uint64_t>(torque));
  SetText(g, movie, kStatsScene, 9, 439);
  SetText(g, movie, kStatsScene, 10, 441);
  SetText(g, movie, kStatsScene, 13, 438);
  SetText(g, movie, kStatsScene, 14, 440);
}

}  // namespace game

#define SBX_TUNING_SCREEN_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                   \
  if (!game::On()) {                     \
    __imp__##name(ctx, base);            \
    return;                              \
  }                                      \
  guest::Guest g(ctx, base);

// The debug overlay's steps only lay out arguments for a text print that does nothing
// (sub_821611F0): nothing to do.
#define SBX_TUNING_DEBUG_STEP(address)  \
  extern "C" REX_FUNC(sub_##address) {  \
    SBX_TUNING_SCREEN_FALLBACK(sub_##address) \
    (void)g;                            \
  }

SBX_TUNING_DEBUG_STEP(821CA340)  // TuningScreen::DebugMainMenu
SBX_TUNING_DEBUG_STEP(821CA420)  // TuningScreen::DebugLevelSelect
SBX_TUNING_DEBUG_STEP(821CA4F8)  // TuningScreen::DebugTypeSelect
SBX_TUNING_DEBUG_STEP(821CA5B0)  // TuningScreen::DebugColorSelect
SBX_TUNING_DEBUG_STEP(821CA780)  // TuningScreen::DebugOptionSelect
SBX_TUNING_DEBUG_STEP(821CA8E0)  // TuningScreen::DebugConfirmBuy
SBX_TUNING_DEBUG_STEP(821CA968)  // TuningScreen::DebugWarnMoney
SBX_TUNING_DEBUG_STEP(821CA9C0)  // TuningScreen::DebugConfirmEquip
SBX_TUNING_DEBUG_STEP(821CAA48)  // TuningScreen::DebugReflectSet
SBX_TUNING_DEBUG_STEP(821CAAD0)  // TuningScreen::DebugAnnulSet
SBX_TUNING_DEBUG_STEP(821CAB58)  // TuningScreen::DebugRemoveConfirm
SBX_TUNING_DEBUG_STEP(821CE220)  // TuningScreen::DebugCategoryMenu
SBX_TUNING_DEBUG_STEP(821E6428)  // TuningScreen::DebugWheelPartSelect
SBX_TUNING_DEBUG_STEP(821E64E8)  // TuningScreen::DebugWheelKindSelect
SBX_TUNING_DEBUG_STEP(821E6658)  // TuningScreen::DebugWheelInchSelect
SBX_TUNING_DEBUG_STEP(821E6718)  // TuningScreen::DebugBodyColor
SBX_TUNING_DEBUG_STEP(821E6800)  // TuningScreen::DebugNeonPart
SBX_TUNING_DEBUG_STEP(821E68B8)  // TuningScreen::DebugNeonKind
SBX_TUNING_DEBUG_STEP(821E6960)  // TuningScreen::DebugNeonEdit
SBX_TUNING_DEBUG_STEP(821E6A48)  // TuningScreen::DebugLedEdit
SBX_TUNING_DEBUG_STEP(821E6B18)  // TuningScreen::DebugCockpitTop
SBX_TUNING_DEBUG_STEP(821E6BC0)  // TuningScreen::DebugCockpitType
SBX_TUNING_DEBUG_STEP(821E6C80)  // TuningScreen::DebugCockpitColor
SBX_TUNING_DEBUG_STEP(821E6D58)  // TuningScreen::DebugMeterKind
SBX_TUNING_DEBUG_STEP(821E6E48)  // TuningScreen::DebugMeterPoint
SBX_TUNING_DEBUG_STEP(821FB850)  // TuningScreen::DebugDecalTopMenu
SBX_TUNING_DEBUG_STEP(821FB9C0)  // TuningScreen::DebugLayerSelect
SBX_TUNING_DEBUG_STEP(821FBBC0)  // TuningScreen::DebugLayerOperate
SBX_TUNING_DEBUG_STEP(821FBDF8)  // TuningScreen::DebugLayerEdit
SBX_TUNING_DEBUG_STEP(821FC050)  // TuningScreen::DebugLayerOrder
SBX_TUNING_DEBUG_STEP(821FC1C0)  // TuningScreen::DebugLayerSet
SBX_TUNING_DEBUG_STEP(821FC240)  // TuningScreen::DebugEditPosition
SBX_TUNING_DEBUG_STEP(821FC258)  // TuningScreen::DebugEditRotate
SBX_TUNING_DEBUG_STEP(821FC270)  // TuningScreen::DebugEditScale
SBX_TUNING_DEBUG_STEP(821FC288)  // TuningScreen::DebugEditColor
SBX_TUNING_DEBUG_STEP(821FC2A0)  // TuningScreen::DebugEditFlip
SBX_TUNING_DEBUG_STEP(821FC2B8)  // TuningScreen::DebugEditView
SBX_TUNING_DEBUG_STEP(821FC2D0)  // TuningScreen::DebugPaintConfirm
SBX_TUNING_DEBUG_STEP(821FC370)  // TuningScreen::DebugPaintCancelConfirm
SBX_TUNING_DEBUG_STEP(821FC410)  // TuningScreen::DebugPaintRemoveConfirm

#undef SBX_TUNING_DEBUG_STEP

// TuningScreen::CategoryItemCount: r3 the screen.
extern "C" REX_FUNC(sub_821CABF8) {
  SBX_TUNING_SCREEN_FALLBACK(sub_821CABF8)
  ctx.r3.u64 = game::CategoryItemCount(guest::At<game::TuningScreen>(ctx.r3.u32));
}

// TuningScreen::WheelNumber: r4 the group, r5 the index (r3 not read).
extern "C" REX_FUNC(sub_821CC410) {
  SBX_TUNING_SCREEN_FALLBACK(sub_821CC410)
  ctx.r3.s64 = game::WheelNumber(ctx.r4.u32, ctx.r5.s32);
}

// WheelNumber's group 0 (a table target only): the index.
extern "C" REX_FUNC(sub_821CC444) {
  SBX_TUNING_SCREEN_FALLBACK(sub_821CC444)
  ctx.r3.u64 = ctx.r5.u64;
}

// TuningScreen::Command53: r3 the screen.
extern "C" REX_FUNC(sub_821F5C68) {
  SBX_TUNING_SCREEN_FALLBACK(sub_821F5C68)
  game::FinishCommand(guest::At<game::TuningScreen>(ctx.r3.u32)->pages);
}

// GarageStage::SetColor: r3 the stand's holder, r4 the piece, f1 to f3 the color.
extern "C" REX_FUNC(sub_8217A5E0) {
  SBX_TUNING_SCREEN_FALLBACK(sub_8217A5E0)
  game::StandSetColor(g, guest::At<game::GarageStageHolder>(ctx.r3.u32), ctx.r4.u32,
                      float(ctx.f1.f64), float(ctx.f2.f64), float(ctx.f3.f64));
}

// r3 the stand's holder, r4 the word.
extern "C" REX_FUNC(sub_82177598) {
  SBX_TUNING_SCREEN_FALLBACK(sub_82177598)
  ctx.r3.u64 =
      game::SetStandRecordWord(g, guest::At<game::GarageStageHolder>(ctx.r3.u32), ctx.r4.u32);
}

// TuningScreen::SetAccessory: r4 the slot, r5 the word (r3 not read).
extern "C" REX_FUNC(sub_821CB120) {
  SBX_TUNING_SCREEN_FALLBACK(sub_821CB120)
  ctx.r3.u64 = game::SetStandAccessory(g, ctx.r4.u32, ctx.r5.u32);
}

// TuningScreen::SetInteriorPair: r4 the slot, r5 the choice (r3 not read).
extern "C" REX_FUNC(sub_821CB188) {
  SBX_TUNING_SCREEN_FALLBACK(sub_821CB188)
  ctx.r3.u64 = game::SetStandInteriorPair(g, ctx.r4.u32, ctx.r5.u32);
}

// TuningScreen::SetCaliper: r3 the screen, r4 the stand's word, r5 the choice.
extern "C" REX_FUNC(sub_821D8770) {
  SBX_TUNING_SCREEN_FALLBACK(sub_821D8770)
  ctx.r3.u64 = game::SetStandCaliper(g, guest::At<game::TuningScreen>(ctx.r3.u32), ctx.r4.u32,
                                     ctx.r5.u32);
}

// TuningScreen::ApplyDecalWord: r3 the screen.
extern "C" REX_FUNC(sub_821FC620) {
  SBX_TUNING_SCREEN_FALLBACK(sub_821FC620)
  game::ApplyDecalWord(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// TuningScreen::SetCarStats: r3 the screen.
extern "C" REX_FUNC(sub_821DDBC8) {
  SBX_TUNING_SCREEN_FALLBACK(sub_821DDBC8)
  game::SetCarStats(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// UiNode::SetRgb: r4 the node, r5 to r7 its red, green and blue (r3 not read).
extern "C" REX_FUNC(sub_821E6160) {
  SBX_TUNING_SCREEN_FALLBACK(sub_821E6160)
  game::MovieNode* node = guest::At<game::MovieNode>(ctx.r4.u32);
  node->red = ctx.r5.u32;
  node->green = ctx.r6.u32;
  node->blue = ctx.r7.u32;
}
