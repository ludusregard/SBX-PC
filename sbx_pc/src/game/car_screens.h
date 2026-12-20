// The car screens' types: the type 6 and 7 menus' car list (its panel sets
// and panels). The panels' layouts are screen_constructors.h's (PanelC to
// PanelF, and PanelSet, which is the panel set's base); their words are named
// in car_list.cpp.

#pragma once

#include "game/guest_types.h"
#include "game/screen_constructors.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

struct UiMovie;

// A panel's two-player confirmation (40 bytes; vtable 0x82000A40).
struct ConfirmPanel {
  u32_be vtable;
  u32_be group;         // Its PanelGroup.
  i32_be mode;          // Which node shows: 0 `node_a`, else `node_b` (2 when made).
  i32_be unknown_12;
  i32_be scene;         // The nodes' scene.
  i32_be node_a;
  i32_be node_b;
  i32_be show;          // Named animations.
  i32_be loop;
  i32_be hide;
};
GUEST_SIZE(ConfirmPanel, 40);

// The one-player car list (vtable 0x82010D78): its base (screen_constructors.h's
// PanelSet) at +4.
struct SinglePanelSet {
  u32_be vtable;
  PanelSet base;
};
GUEST_OFFSET(SinglePanelSet, base, 4);
GUEST_SIZE(SinglePanelSet, 1976);

// The car lists' vtable slots (both sets have the same), as the panel screens call them.
struct PanelSetSlots {
  static constexpr uint32_t kBuild = 1;
  static constexpr uint32_t kReset = 2;
  static constexpr uint32_t kOpen = 3;
  static constexpr uint32_t kOnLeft = 4;
  static constexpr uint32_t kHandleInput = 5;
  static constexpr uint32_t kUpdate = 6;
  static constexpr uint32_t kFree = 7;
  static constexpr uint32_t kPicked = 8;
  static constexpr uint32_t kWentBack = 9;
  static constexpr uint32_t kWantsPowerGraph = 10;
  static constexpr uint32_t kOnMessage24 = 11;
  static constexpr uint32_t kSetOpenKind = 13;
  static constexpr uint32_t kSetPreviousTab = 15;
  static constexpr uint32_t kSetPreviousEntry = 16;
  static constexpr uint32_t kSetPreviousColor = 17;
};

// The two-player car list (vtable 0x82010DC8): a base for each player.
struct PanelSetPair {
  u32_be vtable;
  PanelSet bases[2];
};
GUEST_OFFSET(PanelSetPair, bases, 4);
GUEST_SIZE(PanelSetPair, 3948);

// What a car panel's stats show (its vtable slot 1's record; built on the
// caller's frame).
struct CarStats {
  i32_be kind;          // String 422 + kind.
  i32_be turbo;         // String 427 + turbo (0 or 1).
  i32_be value_8;       // Shown as numbers (string 8).
  i32_be displacement;
  i32_be value_16;
  i32_be value_20;
  guest::f32_be value_24;  // String 437.
  i32_be value_28;
};
GUEST_SIZE(CarStats, 32);

// A color record (32 bytes, VirtualAlloc'd; SwatchList holds them): the RGB a
// swatch draws, then the HSV it was made from (saturation and value 0 to 1).
// hooks/paint_swatches.cpp reads the same record.
struct SwatchRecord {
  i32_be red;
  i32_be green;
  i32_be blue;
  u32_be unknown_12;
  guest::f32_be hue;
  guest::f32_be saturation;
  guest::f32_be value;
  u32_be unknown_28;
};
GUEST_OFFSET(SwatchRecord, hue, 16);
GUEST_SIZE(SwatchRecord, 32);

// The car dealer's spec texts (CarDealer::ShowCarInfo builds it on its frame
// for SetSpecTexts).
struct DealerSpecTexts {
  u32_be layout;  // String 422 + it.
  u32_be turbo;   // String 427 + it (0 or 1).
  u32_be value_8;
  u32_be displacement;
  i32_be value_16;        // The spec's unknown_12, truncated.
  guest::f32_be value_20;  // String 437.
};
GUEST_SIZE(DealerSpecTexts, 24);
// The texts on scene 18 of the dealer's or the garage's movie (car_dealer.cpp).
void ShowSpecTexts(guest::Guest& g, UiMovie* movie, const DealerSpecTexts* texts);

// The license plate editor's data (64 bytes, VirtualAlloc'd by
// PlateEditor::Create, [0x826C7EE0]); the dealer and the garage set it up
// before the editor opens.
struct PlateEditorData {
  static constexpr int32_t kNoState = 21;

  u32_be movie_ready;
  // The plate made: byte 1 the region, 2 to 4 three digits, 5 the kana, 6 to
  // 9 four digits (10 none). The dealer copies it with confirm_row's word,
  // 16 bytes, to the bought car's options.
  int8_t plate[12];
  u32_be confirm_row;  // The confirmation's row picked.
  u32_be start_plate[4];  // The plate it starts from (a garage car's +1568).
  u32_be fits_limits;  // The car's spec is within CheckLimits' four limits.
  u32_be random_plate;  // Set by the dealer (a new car), cleared by the garage.
  i32_be column;  // The grid cursor's column.
  u32_be line_length;  // Characters entered on the line being edited.
  u32_be line_kind;  // The number line's kind (CharLineKind) while it's edited.
  u32_be animation;    // 35 after ResetMovie.
  i32_be next_state;   // kNoState none.
};
GUEST_OFFSET(PlateEditorData, plate, 4);
GUEST_OFFSET(PlateEditorData, confirm_row, 16);
GUEST_OFFSET(PlateEditorData, start_plate, 20);
GUEST_OFFSET(PlateEditorData, fits_limits, 36);
GUEST_OFFSET(PlateEditorData, column, 44);
GUEST_OFFSET(PlateEditorData, line_length, 48);
GUEST_OFFSET(PlateEditorData, next_state, 60);
GUEST_SIZE(PlateEditorData, 64);
constexpr uint32_t kPlateEditorData = 0x826C7EE0;  // [it]

// The garage screen's data (VirtualAlloc'd by GarageScreen::Create,
// [0x826C7ED4]). +88 to +96: the stand's three toggles (the stand's
// commands 0/1, 2/3 and 4/5).
struct GarageScreenData {
  u32_be status_set;  // SetHeader has filled the status.
  u32_be player_name[5];  // The save's +8 to +27.
  i32_be money;
  i32_be day;      // At most 999.
  i32_be weekday;
  u32_be save;     // Player 0's SaveData.
  u32_be unknown_40;
  i32_be row;        // The car list's selection.
  i32_be first_row;  // The car list's first row shown.
  u32_be unknown_52;  // 2 back from the plate editor.
  u32_be unknown_56;
  u32_be plate_asked;   // The plate question is open.
  u32_be answered_yes;
  u32_be question;      // 0 the plate's.
  u32_be stand_shown;  // Update keeps the stand on the car shown (the actions' pages).
  u32_be stand_loaded;  // GarageStage::ReloadModel's answer.
  u32_be unknown_80;
  u32_be busy_shown;  // The busy sign is up while the stand loads.
  u32_be turn_toggle;
  u32_be doors_toggle;
  u32_be doors2_toggle;
  i32_be sale_price;  // The car asked about (SetSaleQuestion).
};
GUEST_OFFSET(GarageScreenData, save, 36);
GUEST_OFFSET(GarageScreenData, plate_asked, 60);
GUEST_OFFSET(GarageScreenData, turn_toggle, 88);
GUEST_OFFSET(GarageScreenData, sale_price, 100);
GUEST_SIZE(GarageScreenData, 104);
constexpr uint32_t kGarageScreenData = 0x826C7ED4;  // [it]

struct FrontEndScreen;
struct SaveGarage;
struct SavedCar;
// GarageScreen::CopyGarageCar (sub_82190380): the garage's car at `place`
// copied to `out`. GarageScreen::InitStates (sub_821940F0).
void GarageScreenCopyGarageCar(guest::Guest& g, SavedCar* out, const SaveGarage* garage,
                               uint32_t place);
void GarageScreenInitStates(guest::Guest& g, FrontEndScreen* screen);

// PowerGraph::SetCar (sub_8224DE58, car_list.cpp): the power graph's figures
// from a garage car's record; `kind` the screen that opens it.
void PowerGraphSetCar(guest::Guest& g, uint32_t saved_car, uint32_t kind);

// The car lists' panels and panel sets (car_list.cpp; their guest addresses'
// adapters call these).
// PanelCBase::~PanelCBase (sub_8224B258)
void DestructCarPanelBase(PanelC* panel);
// Panel6C::SetStats (sub_8224BEC0)
void Panel6CSetStats(guest::Guest& g, PanelC* panel, const CarStats* stats);
// ConfirmPanelBase::ConfirmPanelBase (sub_8224C590)
void ConstructConfirmPanel(ConfirmPanel* panel);
// PanelGroupBase::~PanelGroupBase (sub_8224C8E8): then NodeBase's.
void DestructPanelGroupBase(guest::Guest& g, NodeBase* panel);
// PanelSet::~PanelSet for the one-player set (sub_82249158)
void DestructSinglePanelSet(guest::Guest& g, SinglePanelSet* single);
// The panels a base of the two-player set gets.
struct PairPanels {
  uint32_t tabs;     // PanelF
  uint32_t rows;     // PanelE
  uint32_t colors;   // PanelD
  uint32_t car;      // PanelC
  uint32_t confirm;  // ConfirmPanel
};
// PanelSetPair::PanelSetPair (sub_822491A0): player 0's and 1's panels.
void ConstructPanelSetPair(guest::Guest& g, PanelSetPair* pair, const PairPanels (&panels)[2],
                           uint32_t word);
// PanelSetPair::~PanelSetPair (sub_82249280)
void DestructPanelSetPair(guest::Guest& g, PanelSetPair* pair);
// GarageStages::DrawAll (sub_8217E6C8)
void GarageStagesDrawAll(guest::Guest& g);

}  // namespace game
