// The garage's car settings screen's data and blocks (car_settings.cpp,
// car_settings_steps.cpp).

#pragma once

#include "game/guest_types.h"

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::u32_be;

// A copy of the car's settings the pages work on: the gear ratios, then one
// word per setting byte of the car, named by the page that edits it.
struct CarSettingValues {
  f32_be gears[6];
  f32_be final_drive;
  i32_be page_9[2];   // Car bytes 0, 1 (the car's settings levels).
  i32_be page_10[2];  // 2, 3
  i32_be page_11[2];  // 8, 9 (probably the camber)
  i32_be page_12[2];  // 6, 7
  i32_be page_13[2];  // 10, 11
  i32_be page_14[2];  // 12, 13
  i32_be page_15[2];  // 14, 15
  i32_be page_16[2];  // 16, 17
  i32_be page_17;     // 22
  i32_be page_21;     // 21, times 5
  i32_be page_20[2];  // 18, 19
  i32_be page_19;     // 4
  i32_be page_18;     // 5
};
GUEST_SIZE(CarSettingValues, 116);
GUEST_OFFSET(CarSettingValues, page_9, 28);
GUEST_OFFSET(CarSettingValues, page_17, 92);
GUEST_OFFSET(CarSettingValues, page_18, 112);

// One of a course's best times shown on the test run's page.
struct CarSettingsTime {
  u32_be time;  // The record entry's first time: minutes << 16, seconds << 10, milliseconds.
  u32_be unknown_4;  // The record entry's first word (strings 1647 and 1719 on name it).
  u32_be shown;
};
GUEST_SIZE(CarSettingsTime, 12);

// A gear ratio's bounds.
struct GearBounds {
  f32_be min;
  f32_be max;
  f32_be range;  // max - min: FillGearRows sets the row's bar width from it.
};
GUEST_SIZE(GearBounds, 12);

// The screen's data ([0x826C7F08], 764 bytes).
struct CarSettingsData {
  static constexpr int kCourses = 3;
  static constexpr int kTimes = 5;

  CarSettingValues working;  // The page's edits.
  CarSettingValues applied;  // The car's (Apply writes them to the garage car).
  CarSettingValues stock;    // The stock car's.
  CarSettingsTime times[kCourses][kTimes];  // Routes 8, 9 and 10.
  uint8_t player_name[20];  // The save's bytes 8 to 27.
  u32_be money;
  i32_be weekday;
  i32_be day;  // At most 999.
  u32_be in_parking_area;  // 1 in the parking area's mode: no test run, no stand car.
  u32_be top_items;  // 5, or 4 in the parking area.
  u32_be course;  // The test run's course (0 to 3).
  u32_be answer;  // The test run dialog's: 0 yes, 1 no, 2 back.
  u32_be test_run;  // 1 once the test run is set up.
  u32_be start_at_courses;
  u32_be has_gears;  // The car's parts allow these setting groups.
  u32_be has_differential;
  u32_be has_suspension;
  u32_be has_wing;
  i32_be gear_count;  // The spec sheet's +100: the gear rows shown.
  GearBounds gear_bounds[7];
  u32_be drive_type;  // The spec sheet's byte +130: 4 lets a page pick either end.
  u32_be differential_type;
  f32_be wheel_radius;  // The car data's front axle's.
  f32_be rev_limit;    // The car data's +1280.
  u32_be unknown_704;
  u32_be stack[5];
  u32_be stack_count;
  u32_be apply_choice;  // The apply row: 0 apply, 1 the car's, 2 stock.
  u32_be previous_choice;
  u32_be unknown_740;  // 1 on group page 3's last row (page 16).
  u32_be unknown_744;
  u32_be unknown_748;
  u32_be location;  // The parking area's location - 14 (3 otherwise).
  u32_be unknown_756;
  u32_be unknown_760;  // 21, 10 once the test run is set up.
};
GUEST_SIZE(CarSettingsData, 764);
GUEST_OFFSET(CarSettingsData, applied, 116);
GUEST_OFFSET(CarSettingsData, stock, 232);
GUEST_OFFSET(CarSettingsData, times, 348);
GUEST_OFFSET(CarSettingsData, player_name, 528);
GUEST_OFFSET(CarSettingsData, in_parking_area, 560);
GUEST_OFFSET(CarSettingsData, has_gears, 584);
GUEST_OFFSET(CarSettingsData, gear_bounds, 604);
GUEST_OFFSET(CarSettingsData, drive_type, 688);
GUEST_OFFSET(CarSettingsData, stack, 708);
GUEST_OFFSET(CarSettingsData, apply_choice, 732);
GUEST_OFFSET(CarSettingsData, location, 752);
GUEST_OFFSET(CarSettingsData, unknown_760, 760);

// The screen's three blocks.
constexpr uint32_t kCarSettingsPages = 0x826C7F00;
constexpr uint32_t kCarSettingsCursor = 0x826C7F04;
constexpr uint32_t kCarSettingsData = 0x826C7F08;

// car_settings.cpp's movie fills, for Update's steps (car_settings_steps.cpp).

// CarSettings::GearBars and GearBarsApplied (sub_821ABD88, sub_821ABF20).
void ShowCarSettingsGearBars(guest::Guest& g);
void ShowCarSettingsGearMarks(guest::Guest& g);
// SettingBars9 to 21 and SettingMarks9 to 21 of a setting page (9 to 21).
void ShowCarSettingsBars(guest::Guest& g, int32_t page);
void ShowCarSettingsMarks(guest::Guest& g, int32_t page);
void ShowTopPageLocks(guest::Guest& g);  // sub_821AB9A0
void ShowGroupPage1Locks(guest::Guest& g);  // sub_821ABA78
void FillGearRows(guest::Guest& g);  // sub_821ABB20
void FillDriveRows(guest::Guest& g);  // sub_821AC008
// sub_821AC440 (scene 22) and sub_821ACBF0 (scene 23)
void FillPairLabels(guest::Guest& g, int32_t scene);
void ShowCourseTimes(guest::Guest& g, const CarSettingsTime* times);  // sub_821AD060
void ShowCourseRows();  // sub_821AD130

// ---- car_settings_steps.cpp: the apply row and the list's steps

// CarSettings::ShowApplyChoice and HideApplyChoice (sub_821AB828,
// sub_821AB8F8), ClearGroupTexts (sub_821AB470), ShowGroupLocks
// (sub_821ACB58).
void ShowApplyChoice(guest::Guest& g, uint32_t choice);
void HideApplyChoice(guest::Guest& g, uint32_t choice);
struct MovieGroup;
void ClearGroupTexts(guest::Guest& g, MovieGroup* group);
void ShowGroupLocks(guest::Guest& g);
// Update's steps: the started word; true once done.
bool CarSettingsWait(guest::Guest& g, u32_be* started);
bool EnterList(guest::Guest& g, u32_be* started, int32_t first_named);
bool MoveApplyCursor(guest::Guest& g, u32_be* started, int32_t first_named, int32_t apply_row);
bool ShowBarsAndApplyRow(guest::Guest& g, u32_be* started, int32_t page, int32_t apply_row);
bool CloseApplyList(guest::Guest& g, u32_be* started);

// ---- car_settings_update.cpp

struct FrontEndScreen;
// CarSettings' group set-ups (sub_821B2580 the top list, sub_821B27B0 to
// sub_821B2D60 groups 1 to 4, sub_821B2F10 the test run's courses).
void SetUpCarSettingsTop(guest::Guest& g);
void SetUpCarSettingsGroup1(guest::Guest& g);
void SetUpCarSettingsGroup2(guest::Guest& g);
void SetUpCarSettingsGroup3(guest::Guest& g);
void SetUpCarSettingsGroup4(guest::Guest& g);
void SetUpCarSettingsCourses(guest::Guest& g);
// Update's step `step` (its table's 97), and CarSettings::Update (sub_821B4D30).
bool RunCarSettingsStep(guest::Guest& g, int32_t step, u32_be* started);
void UpdateCarSettings(guest::Guest& g, FrontEndScreen* screen);

// CarSettings::Init and InitType5 (sub_821B54D8, sub_821B5D90): the
// screen's state transitions (the garage's, the parking area's).
struct FrontEndScreen;
void CarSettingsInit(guest::Guest& g, FrontEndScreen* screen);
void CarSettingsInitType5(guest::Guest& g, FrontEndScreen* screen);

}  // namespace game
