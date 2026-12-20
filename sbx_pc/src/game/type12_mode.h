// The type 12 front-end mode (the online menus) and its screens:
// the car pick (screen 1) and the session card dialog
// (screen 11). The session room (screen 7) is online_screens.h's.

#pragma once

#include "game/car_spec.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/menu.h"
#include "game/online_mode.h"
#include "game/race_screens.h"
#include "game/save_data.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

// ModeType12::MachineOf (sub_82275308): nullptr for 2 and past 14.
FrontEndScreen* Type12MachineOf(ModeType12Block* block, uint32_t index);

// ---- The notice dialog (screen 11, UI movie 41)

struct Type12Dialog {
  FrontEndScreen screen;
  u32_be closed;  // Set by message 37 and by a pick: Draw closes the page.
};
GUEST_SIZE(Type12Dialog, 9644);

// [each] the dialog's object, VirtualAlloc'd by its Create.
constexpr uint32_t kType12DialogPages = 0x8280F190;
constexpr uint32_t kType12DialogCursor = 0x8280F194;

// ---- The car pick (screen 1, UI movies 33 and 34)

// A car the pick lists: the car's spec, then its id (8,448 bytes,
// VirtualAlloc'd).
struct Type12CarEntry {
  CarSpec spec;
  u32_be car_id;
  uint8_t unknown_8436[12];
};
GUEST_SIZE(Type12CarEntry, 8448);

// A list of entries.
struct Type12CarList {
  u32_be entries[64];
  u32_be count;
};
GUEST_SIZE(Type12CarList, 260);

// The car pick's state (2,816 bytes, VirtualAlloc'd by its Create).
struct Type12CarPickData {
  static constexpr uint32_t kLists = 3;  // The road cars, list byte 1's cars, the garage.

  u32_be shown;       // Set by Show.
  u32_be unknown_4;   // Set: Destroy goes to state 14.
  u32_be unknown_8;   // Set: the pick's page 8 makes the request kind 2.
  u32_be stand_on;    // The stand shows the car picked.
  u32_be model_made;  // GarageStage::ReloadModel's answer.
  Type12CarList lists[kLists];
  u32_be list;     // The list picked (one of `lists`).
  u32_be request;  // 0, 1 or 2: the profile request's kind (1 asks each draw).
  u32_be first_row;   // The car list's first row shown.
  u32_be cursor_row;  // Its cursor's row on the screen (0 to 3).
  u32_be movie;       // 0 movie 33, 1 movie 34 (the car's sheet).
  u32_be paint_count;  // The colors shown (at most 8).
  u32_be has_cars[2];  // Lists 1 and 2 have cars.
  SavedCar car;        // The car picked.
  u32_be unknown_2796;  // Copied to the save's options word 5 by message 39.
  i32_be next_page;     // Page messages 39 and 40 queue (-1 none).
  i32_be next_step;
  u32_be stand_car_shown;  // The stand's car animation (1 shown).
  u32_be unknown_2812;     // Set by message 39.
};
GUEST_OFFSET(Type12CarPickData, lists, 20);
GUEST_OFFSET(Type12CarPickData, list, 800);
GUEST_OFFSET(Type12CarPickData, movie, 816);
GUEST_OFFSET(Type12CarPickData, has_cars, 824);
GUEST_OFFSET(Type12CarPickData, car, 832);
GUEST_OFFSET(Type12CarPickData, unknown_2796, 2796);
GUEST_OFFSET(Type12CarPickData, unknown_2812, 2812);
GUEST_SIZE(Type12CarPickData, 2816);

// [each] the object, VirtualAlloc'd by the car pick's Create.
constexpr uint32_t kCarPickPages = 0x8280F174;
constexpr uint32_t kCarPickListCursor = 0x8280F178;   // The three lists (rows 0 to 2).
constexpr uint32_t kCarPickCarCursor = 0x8280F17C;    // The cars of the list.
constexpr uint32_t kCarPickSheetCursor = 0x8280F180;  // The car sheet's two rows.
constexpr uint32_t kCarPickColorCursor = 0x8280F184;  // The car's colors.
constexpr uint32_t kCarPickData = 0x8280F188;
constexpr uint32_t kCarPickWaits = 0x8280F18C;  // WaitForMovie's calls.

// HSV to RGB (sub_8226F9D8): hue in degrees, saturation and value 0 to 1.
// With saturation 0 the three are the value and `rgb[3]` is left; a negative
// hue leaves `rgb` as it was. Else `rgb[3]` is 1.
void HsvToRgb(float rgb[4], const float hsv[3]);
// The same on guest floats (sub_8226F9D8): `out` the RGBA, `in` the HSV.
void HsvToRgbColor(guest::Guest& g, guest::f32_be* out, const guest::f32_be* in);

// Type12Screen1::InitStates (sub_82273AD8): the car pick's states.
void InitType12CarPick(guest::Guest& g, FrontEndScreen* screen);

// ModeType12::AllLoaded and FindShown (sub_822753D8, sub_822754E0).
bool Type12AllLoaded(ModeType12Block* block);
void Type12FindShown(ModeType12Block* block);
// The notice dialog's InitStates (sub_82275010) and whether its card closed
// and the closing animation is over (sub_82274DB8).
void Type12DialogInitStates(guest::Guest& g, Type12Dialog* dialog);
bool Type12DialogClosed(guest::Guest& g, Type12Dialog* dialog);

}  // namespace game
