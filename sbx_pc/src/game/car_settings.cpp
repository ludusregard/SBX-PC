// The garage's car settings screen: the gear ratios and the setting pages
// for the selected car, and the test run.

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/car_settings.h"
#include "game/car_registry.h"
#include "game/car_spec.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/garage_stage.h"
#include "game/menu.h"
#include "game/physics.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"
#include "game/ui_movie_text.h"
#include "renderer/buffers.h"
#include "game/units.h"

#include <bit>
#include <climits>
#include <cmath>
#include <cstring>
#include <iterator>


namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::i16_be;


constexpr uint32_t kMovie = 3;
constexpr uint32_t kMovieAsset = 22553;
constexpr uint32_t kDialogMovie = 16;

constexpr uint32_t kGameMode = 0x825F3264;  // The mode running.
constexpr uint32_t kGarageMode = 2;
constexpr uint32_t kParkingAreaMode = 5;

constexpr uint32_t kRaceDataPointer = 0x826B580C;
constexpr uint32_t kGarageStage = 0x826C7E88;  // The garage stage's holder.

// .rdata floats.
constexpr float kBarLength = 440.0f;           // 0x8200A440
constexpr float kMarkWidth = 56.0f;            // 0x8200A444
constexpr uint32_t kGearStepBits = 0x3C23D70A;  // 0x820021EC: 0.01
constexpr uint32_t kGearBarScaleBits = 0x41F9440B;  // 0x8200A454: 31.158224
constexpr uint32_t kRpmToRadiansBits = 0x3DD67750;  // 0x8200A450: 2 pi / 60
constexpr uint32_t kMetersPerSecondToKmhBits = 0x40666666;  // 0x820029B8: 3.6

// Menu sounds.
constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundBack = 2;
constexpr uint32_t kSoundRefused = 3;
constexpr uint32_t kSoundMoved = 4;

// Pages (Draw's table).
enum CarSettingsPage : int32_t {
  kTopPage = 0,
  kGroupPage1 = 1,
  kGroupPage2 = 2,
  kGroupPage3 = 3,
  kGroupPage4 = 4,
  kCoursePage = 5,
  kLeavePage = 6,
  kStartTestRunPage = 7,
  kGearPage = 8,
};

// Machine states.
constexpr uint32_t kStateDormant = 9;
constexpr uint32_t kStateClosing = 7;

// The state machine's owner (FrontEndScreen's layout).
using CarSettingsScreen = FrontEndScreen;

CarSettingsData* Data() { return At<CarSettingsData>(*At<u32_be>(kCarSettingsData)); }
ScreenPages* Pages() { return At<ScreenPages>(*At<u32_be>(kCarSettingsPages)); }
MenuCursor* Cursor() { return At<MenuCursor>(*At<u32_be>(kCarSettingsCursor)); }
uint32_t GameMode() { return *At<u32_be>(kGameMode); }

using base::TruncateToInt32;

// The fraction of a bar a value fills between its bounds, in whole units.
float BarPosition(int32_t value, int32_t min, int32_t max) {
  const float from_min = float(int32_t(uint32_t(value) - uint32_t(min)));
  const float range = float(int32_t(uint32_t(max) - uint32_t(min)));
  return float(TruncateToInt32(double(from_min / range * kBarLength)));
}

void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string) {
  UiMovieSetNodeText(g, movie, node, string);
}

void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string, uint32_t value) {
  UiMovieSetNodeText(g, movie, node, string, value);
}

MovieNode* Child(MovieNode* node, uint32_t index) {
  return game::Child(reinterpret_cast<MovieGroup*>(node), index);
}

MoviePicture* Picture(UiMovie* movie, int32_t scene, int32_t index) {
  return reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, scene, index));
}

// Posts a message to the mode's dispatcher by the mode running (the garage's
// or the parking area's), none in other modes.
void PostByMode(MessageDispatcher* dispatcher, uint32_t garage, uint32_t parking_area) {
  const uint32_t mode = GameMode();
  if (mode == kGarageMode) {
    QueueMessage(dispatcher, garage);
  } else if (mode == kParkingAreaMode) {
    QueueMessage(dispatcher, parking_area);
  }
}

// ---- Handlers

// CarSettings::OpenMovie (sub_821A7318)
void OpenCarSettingsMovie(Guest& g) {
  UiMoviesOpen(g, kMovie, kMovieAsset);
}

// CarSettings::OnYes and OnNo (sub_821A7328, sub_821A7370): the test run
// dialog's answer, kept in the save's options as the next default.
void AnswerTestRun(bool yes) {
  Data()->answer = yes ? 0 : 1;
  SaveDataOf(0)->options.unknown_0[5] = yes ? 1 : 0;
}

// CarSettings::OnDialogClosed (sub_821A73D0): back shows the courses again;
// otherwise the test run starts after transition 5.
void OnTestRunDialogClosed() {
  ScreenPages* pages = Pages();
  const int32_t page = pages->page;
  if (Data()->answer == 2) {
    if (page != kCoursePage) {
      pages->unknown_8 = page;
    }
    pages->page = kCoursePage;
    pages->pending = kNoPage;
  } else {
    if (page != kStartTestRunPage) {
      pages->unknown_8 = page;
    }
    pages->pending = 5;
    pages->page = kNoPage;
    pages->next = kStartTestRunPage;
  }
  pages->pending_after = kNoPage;
}

// CarSettings::Create (sub_821A8840)
void CreateCarSettings(Guest& g, CarSettingsScreen* screen) {
  screen->movie_loaded = 0;
  const uint32_t pages_address = AllocPages(g, sizeof(ScreenPages));
  *At<u32_be>(kCarSettingsPages) = pages_address;
  ScreenPages* pages = At<ScreenPages>(pages_address);
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = -1;
  pages->pending = -1;

  const uint32_t cursor_address = AllocPages(g, sizeof(MenuCursor));
  *At<u32_be>(kCarSettingsCursor) = cursor_address;
  MenuCursor* cursor = At<MenuCursor>(cursor_address);
  cursor->first_row = 0;
  cursor->wraps = 0;
  cursor->row = 0;
  cursor->previous_row = 0;
  cursor->last_row = 4;
  cursor->moved = 0;
  cursor->wrapped = 0;
  cursor->unknown_48 = 0;
  cursor->unknown_52 = 0;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
  cursor->shoulders_step_rows = 0;

  const uint32_t data_address = AllocPages(g, sizeof(CarSettingsData));
  *At<u32_be>(kCarSettingsData) = data_address;
  CarSettingsData* data = At<CarSettingsData>(data_address);
  data->unknown_748 = 0;
  data->unknown_760 = 21;
  screen->machine.state = screen->open_at_start != 0 ? 1 : kStateDormant;
}

// CarSettings::Destroy (sub_821A8950): after a test run the machine goes to
// state 11, else 6.
void DestroyCarSettings(Guest& g, CarSettingsScreen* screen) {
  screen->machine.state = Data()->test_run == 1 ? 11 : 6;
  FreePages(g, *At<u32_be>(kCarSettingsPages));
  FreePages(g, *At<u32_be>(kCarSettingsCursor));
  FreePages(g, *At<u32_be>(kCarSettingsData));
  *At<u32_be>(kCarSettingsPages) = 0;
  *At<u32_be>(kCarSettingsCursor) = 0;
  *At<u32_be>(kCarSettingsData) = 0;
}

// CarSettings::WaitForMovie (sub_821A89D8)
void WaitForCarSettingsMovie(CarSettingsScreen* screen) {
  if (screen->movie_loaded == 0 && MovieLoaded(kMovie)) {
    screen->movie_loaded = 1;
  }
  if (screen->movie_loaded != 0) {
    screen->machine.state = screen->open_at_start != 0 ? kStateDormant : 4;
  }
}

// CarSettings::Reenter and ReenterToCourses (sub_821A8A48, sub_821A8A78):
// back from the garage's hub or from a test run.
void ReenterCarSettings(CarSettingsScreen* screen, bool to_courses) {
  Data()->start_at_courses = to_courses ? 1 : 0;
  screen->machine.state = screen->movie_loaded != 0 ? 4 : 1;
}

// CarSettings::Unload (sub_821A9450)
void UnloadCarSettings(Guest& g, CarSettingsScreen* screen) {
  FinishMovie(g, FindMovie(kMovie));
  if (screen->deletes_movie != 0) {
    DeleteMovie(g, kMovie);
    screen->movie_loaded = 0;
  }
}

// CarSettings::Close (sub_821A94B8)
void CloseCarSettings(Guest& g, CarSettingsScreen* screen, MessageDispatcher* dispatcher) {
  screen->machine.state = kStateClosing;
  UiMovie* movie = FindMovie(kMovie);
  if (AddressOf(movie) != 0) {
    FinishMovie(g, movie);
    DeleteMovie(g, kMovie);
  }
  PostByMode(dispatcher, ScreenMessage::kClose, ScreenMessage::kClose);
}

// CarSettings::LeavePage (sub_821A9798): page 6 asks the mode to unload the
// screen.
void LeavePage(MessageDispatcher* dispatcher) { PostByMode(dispatcher, 17, 8); }

// ---- The bars and marks

// CarSettings::SetMark (sub_821AB4F8) and SetMarkSingle (sub_821AB770): the
// applied value's mark on a setting's bar; `cap` the child whose width is set.
void SetMark(MovieNode* row, int32_t value, int32_t min, int32_t max, uint32_t cap) {
  const float x = BarPosition(value, min, max);
  Child(row, 6)->x = x;
  Child(row, cap)->scale_x = kMarkWidth;
}

// CarSettings::SetBar (sub_821AB5B0): a setting's value and bar.
void SetBar(Guest& g, MovieNode* row, int32_t value, int32_t min, int32_t max) {
  UiMovie* movie = FindMovie(kMovie);
  SetNodeText(g, movie, Child(row, 7), 8, uint32_t(value));
  Child(row, 5)->x = BarPosition(value, min, max);
}

// CarSettings::SetBarPercent (sub_821AB690): as SetBar, the text a front and
// rear split in percent.
void SetBarPercent(Guest& g, MovieNode* row, int32_t value, int32_t min, int32_t max) {
  UiMovie* movie = FindMovie(kMovie);
  UiMovieSetNodeText(g, movie, Child(row, 7), 444u, uint32_t(100 - value),
         uint32_t(value));  // UiMovie::SetNodeText
  Child(row, 5)->x = BarPosition(value, min, max);
}

// Which of a pair a drive type shows: the front for 0, the rear for 1 to 3,
// each its own for 4 (both ends).
int PairIndex(uint32_t drive_type, int row) {
  if (drive_type == 0) {
    return 0;
  }
  if (drive_type < 4) {
    return 1;
  }
  return drive_type == 4 ? row : 0;
}

enum class BarKind { kBar, kMark };

// Pages 9 and 10 (SettingBars9 and 10, SettingMarks9 and 10): the pair's
// two rows on scene 21, by the drive type.
void DriveSettingBars(Guest& g, const i32_be (&values)[2], BarKind kind) {
  UiMovie* movie = FindMovie(kMovie);
  const int32_t pair[2] = {values[0], values[1]};
  for (int i = 0; i < 2; i++) {
    MovieNode* row = UiMovieFindNode(movie, 21, i + 8);
    const int32_t value = pair[PairIndex(Data()->drive_type, i)];
    if (kind == BarKind::kBar) {
      SetBar(g, row, value, 0, 10);
    } else {
      SetMark(row, value, 0, 10, 9);
    }
  }
}

// A pair page's two rows (SettingBars and SettingMarks 11 to 16, 20).
void PairSettingBars(Guest& g, const i32_be (&values)[2], int32_t scene, int32_t min, int32_t max,
                     BarKind kind) {
  UiMovie* movie = FindMovie(kMovie);
  const int32_t pair[2] = {values[0], values[1]};
  for (int i = 0; i < 2; i++) {
    MovieNode* row = UiMovieFindNode(movie, scene, i + 7);
    if (kind == BarKind::kBar) {
      SetBar(g, row, pair[i], min, max);
    } else {
      SetMark(row, pair[i], min, max, 9);
    }
  }
}

// A single setting's row (SettingBars and SettingMarks 17 to 19, 21).
void SingleSettingBar(Guest& g, int32_t value, int32_t scene, int32_t child, int32_t max,
                      bool percent, BarKind kind) {
  MovieNode* row = UiMovieFindNode(FindMovie(kMovie), scene, child);
  if (kind == BarKind::kMark) {
    SetMark(row, value, 0, max, 8);
  } else if (percent) {
    SetBarPercent(g, row, value, 0, max);
  } else {
    SetBar(g, row, value, 0, max);
  }
}


// ---- The setting pages (9 to 21)

// One setting page: the value or pair it edits, its bounds and its rows.
struct SettingPage {
  enum Kind {
    kDrivePair,  // Two values, which row shows which by the drive type (pages 9, 10).
    kPair,
    kSingle,
  };

  int32_t page;
  Kind kind;
  i32_be (CarSettingValues::*pair)[2];
  i32_be CarSettingValues::*single;
  int32_t min, max, step;
  int32_t scene, child;  // A single's row (pairs: the scene, rows from child 7).
  bool percent;          // A single's text is a front and rear split.
  int32_t back_page;     // The group page it returns to.
  int32_t refit;         // The stand car is refitted with this pair (RefitStandCar), or -1.

  int32_t ApplyRow() const { return kind == kSingle ? 1 : 2; }
  i32_be* Values(CarSettingValues* values) const {
    return kind == kSingle ? &(values->*single) : values->*pair;
  }
  int Count() const { return kind == kSingle ? 1 : 2; }
};

using V = CarSettingValues;
constexpr SettingPage kSettingPages[] = {
    {9, SettingPage::kDrivePair, &V::page_9, nullptr, 0, 10, 1, 21, 0, false, 1, -1},
    {10, SettingPage::kDrivePair, &V::page_10, nullptr, 0, 10, 1, 21, 0, false, 1, -1},
    {11, SettingPage::kPair, &V::page_11, nullptr, -10, 0, 1, 22, 0, false, 2, 0},
    {12, SettingPage::kPair, &V::page_12, nullptr, -5, 5, 1, 22, 0, false, 2, 1},
    {13, SettingPage::kPair, &V::page_13, nullptr, -5, 5, 1, 23, 0, false, 3, -1},
    {14, SettingPage::kPair, &V::page_14, nullptr, -5, 5, 1, 23, 0, false, 3, -1},
    {15, SettingPage::kPair, &V::page_15, nullptr, -5, 5, 1, 23, 0, false, 3, -1},
    {16, SettingPage::kPair, &V::page_16, nullptr, -5, 5, 1, 22, 0, false, 3, 2},
    {17, SettingPage::kSingle, nullptr, &V::page_17, 0, 10, 1, 24, 4, false, 4, -1},
    {18, SettingPage::kSingle, nullptr, &V::page_18, 0, 10, 1, 24, 4, false, 4, -1},
    {19, SettingPage::kSingle, nullptr, &V::page_19, 0, 10, 1, 24, 4, false, 4, -1},
    {20, SettingPage::kPair, &V::page_20, nullptr, -10, 0, 1, 23, 0, false, 4, -1},
    {21, SettingPage::kSingle, nullptr, &V::page_21, 0, 100, 5, 25, 5, true, 4, -1},
};

const SettingPage& SettingPageOf(int32_t page) { return kSettingPages[page - 9]; }

// SettingBars9 to 21 and SettingMarks9 to 21: the working values' bars, or
// their marks once applied.
void ShowSettingBars(Guest& g, const SettingPage& spec, BarKind kind) {
  CarSettingsData* data = Data();
  switch (spec.kind) {
    case SettingPage::kDrivePair:
      DriveSettingBars(g, data->working.*spec.pair, kind);
      break;
    case SettingPage::kPair:
      PairSettingBars(g, data->working.*spec.pair, spec.scene, spec.min, spec.max, kind);
      break;
    case SettingPage::kSingle:
      SingleSettingBar(g, data->working.*spec.single, spec.scene, spec.child, spec.max,
                       spec.percent, kind);
      break;
  }
}

// The apply row's choice stepped left or right (0 apply, 1 the car's, 2
// stock); 1 when it moved.
bool StepApplyChoice(int32_t side) {
  CarSettingsData* data = Data();
  data->previous_choice = data->apply_choice;
  const uint32_t choice = data->apply_choice;
  if (side < 0) {
    if (choice == 0) {
      return false;
    }
    if (choice < 3) {
      data->apply_choice = choice - 1;
    }
  } else {
    if (choice == 2) {
      return false;
    }
    if (choice < 2) {
      data->apply_choice = choice + 1;
    }
  }
  return true;
}

// CarSettings::SettingAdjust9 to 21: left or right on a value row steps it
// within its bounds, on the apply row steps the choice. 1 when something
// changed.
bool AdjustSetting(const SettingPage& spec) {
  const MenuCursor* cursor = Cursor();
  const int32_t side = cursor->side;
  const int32_t row = cursor->row;
  if (side != -1 && side != 1) {
    return false;
  }
  if (row == spec.ApplyRow()) {
    return StepApplyChoice(side);
  }
  CarSettingsData* data = Data();
  i32_be* values = spec.Values(&data->working);
  // Rows 0 and 1 are the pair's (the drive type picks for pages 9 and 10).
  int index = 0;
  if (spec.kind == SettingPage::kDrivePair) {
    index = PairIndex(data->drive_type, row);
  } else if (spec.kind == SettingPage::kPair) {
    index = row;
  }
  i32_be& value = values[index];
  bool changed = false;
  if (side == -1) {
    changed = value > spec.min;
    value = int32_t(value) - spec.step;
    if (value < spec.min) {
      value = spec.min;
    }
  } else {
    changed = value < spec.max;
    value = int32_t(value) + spec.step;
    if (value > spec.max) {
      value = spec.max;
    }
  }
  return changed;
}

void RefitStandCar(Guest& g, uint32_t pair);

void CopySetting(const SettingPage& spec, CarSettingValues* to, const CarSettingValues* from) {
  i32_be* out = spec.Values(to);
  const i32_be* in = spec.Values(const_cast<CarSettingValues*>(from));
  for (int i = 0; i < spec.Count(); i++) {
    out[i] = in[i];
  }
}

// CarSettings::SettingPage9 to 21.
void RunSettingPage(Guest& g, const SettingPage& spec) {
  MenuCursor* cursor = Cursor();
  MenuCursorUpdate(g, cursor);
  ScreenPages* pages = Pages();
  const int32_t moved = 34 + 5 * (spec.page - 9);
  const int32_t changed = moved + 1;
  const int32_t back = moved + 2;
  CarSettingsData* data = Data();
  if (Cursor()->moved != 0) {
    PlayMenuSound(g, kSoundMoved);
    StartTransition(pages, moved, kNoPage, spec.page);
    return;
  }
  if (AdjustSetting(spec)) {
    PlayMenuSound(g, kSoundMoved);
    StartTransition(Pages(), changed, kNoPage, spec.page);
    if (spec.refit >= 0) {
      RefitStandCar(g, uint32_t(spec.refit));
    }
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    PlayMenuSound(g, kSoundAccept);
    cursor = Cursor();
    if (cursor->row != spec.ApplyRow()) {
      cursor->previous_row = int32_t(cursor->row);
      cursor->row = spec.ApplyRow();
      StartTransition(Pages(), moved, kNoPage, spec.page);
      return;
    }
    data = Data();
    switch (uint32_t(data->apply_choice)) {
      case 0:
        CopySetting(spec, &data->applied, &data->working);
        ShowSettingBars(g, spec, BarKind::kMark);
        StartTransition(Pages(), 0, back, spec.back_page);
        return;
      case 1:
        CopySetting(spec, &data->working, &data->applied);
        break;
      case 2:
        CopySetting(spec, &data->working, &data->stock);
        break;
      default:
        return;
    }
    ShowSettingBars(g, spec, BarKind::kBar);
    if (spec.refit >= 0) {
      RefitStandCar(g, uint32_t(spec.refit));
    }
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    PlayMenuSound(g, kSoundBack);
    data = Data();
    CopySetting(spec, &data->working, &data->applied);
    ShowSettingBars(g, spec, BarKind::kBar);
    if (spec.refit >= 0) {
      RefitStandCar(g, uint32_t(spec.refit));
    }
    StartTransition(Pages(), 0, back, spec.back_page);
  }
}

// ---- The gear ratios (page 8)

// CarSettings::GearAdjust (sub_821A7440): left or right on a gear steps it by
// 0.01 within its bounds and keeps the gears after it (lowered) or before it
// (raised) in order; the final drive (row 6) alone; row 7 steps the apply
// choice. 1 when something changed.
bool AdjustGear() {
  const MenuCursor* cursor = Cursor();
  const int32_t side = cursor->side;
  const int32_t row = cursor->row;
  if (side != -1 && side != 1) {
    return false;
  }
  if (row == 7) {
    return StepApplyChoice(side);
  }
  if (row < 0 || row > 7) {
    return false;  // The page has rows 0 to 7.
  }
  CarSettingsData* data = Data();
  GearBounds bounds[7];
  for (int i = 0; i < 7; i++) {
    bounds[i] = data->gear_bounds[i];
  }
  f32_be* ratios = data->working.gears;  // The final drive follows the six gears.
  const float step = std::bit_cast<float>(kGearStepBits);
  bool changed = false;
  if (side == -1) {
    changed = float(ratios[row]) > float(bounds[row].min);
    ratios[row] = float(ratios[row]) - step;
    if (row == 6) {
      if (float(ratios[6]) < float(bounds[6].min)) {
        ratios[6] = float(bounds[6].min);
      }
      return changed;
    }
    for (int i = row; i <= 5; i++) {
      if (float(ratios[i]) < float(bounds[i].min)) {
        ratios[i] = float(bounds[i].min);
      }
      if (i == 5 || !(float(ratios[i]) < float(ratios[i + 1]))) {
        break;
      }
      ratios[i + 1] = float(ratios[i]);
    }
  } else {
    changed = float(ratios[row]) < float(bounds[row].max);
    ratios[row] = float(ratios[row]) + step;
    if (row == 6) {
      if (float(ratios[6]) > float(bounds[6].max)) {
        ratios[6] = float(bounds[6].max);
      }
      return changed;
    }
    for (int i = row; i >= 0; i--) {
      if (float(ratios[i]) > float(bounds[i].max)) {
        ratios[i] = float(bounds[i].max);
      }
      if (i == 0 || !(float(ratios[i]) > float(ratios[i - 1]))) {
        break;
      }
      ratios[i - 1] = float(ratios[i]);
    }
  }
  return changed;
}

// CarSettings::GearBars (sub_821ABD88): each ratio's text and bar, and for
// the gears the top speed from the rev limit, the final drive and the car
// front wheel's radius (at most 999).
void ShowGearBars(Guest& g) {
  UiMovie* movie = FindMovie(kMovie);
  CarSettingsData* data = Data();
  float ratios[7];
  for (int i = 0; i < 7; i++) {
    ratios[i] = data->working.gears[i];
  }
  const float final_drive = ratios[6];
  const float bar_scale = std::bit_cast<float>(kGearBarScaleBits);
  const float rpm_to_radians = std::bit_cast<float>(kRpmToRadiansBits);
  const float to_kmh = std::bit_cast<float>(kMetersPerSecondToKmhBits);
  for (int i = 0; i < 7; i++) {
    MovieNode* row = UiMovieFindNode(movie, 20, i + 5);
    const float ratio = ratios[i];
    g.ctx.f1.f64 = double(ratio);
    UiMovieSetNodeText(g, movie, Child(row, 21), 443u,
           std::bit_cast<uint64_t>(double(ratio)));  // UiMovie::SetNodeText
    if (i != 6) {
      data = Data();
      const float speed = data->rev_limit / ratio / final_drive * rpm_to_radians *
                          float(data->wheel_radius) * to_kmh;
      int32_t kmh = TruncateToInt32(units::ShownSpeed(double(speed)));  // or mph
      if (kmh < 0) {
        kmh = 0;
      } else if (kmh > 999) {
        kmh = 999;
      }
      SetNodeText(g, movie, Child(row, 23), 8, uint32_t(kmh));
    }
    const float x = float(TruncateToInt32(double(ratio * bar_scale)));
    Child(row, 5)->x = x;
  }
}

// CarSettings::GearBarsApplied (sub_821ABF20): each ratio's mark.
void ShowGearMarks() {
  UiMovie* movie = FindMovie(kMovie);
  CarSettingsData* data = Data();
  float ratios[7];
  for (int i = 0; i < 7; i++) {
    ratios[i] = data->working.gears[i];
  }
  const float bar_scale = std::bit_cast<float>(kGearBarScaleBits);
  for (int i = 0; i < 7; i++) {
    MovieNode* row = UiMovieFindNode(movie, 20, i + 5);
    const float x = float(TruncateToInt32(double(ratios[i] * bar_scale)));
    Child(row, 6)->x = x;
  }
}

constexpr uint32_t kGearBytes = offsetof(CarSettingValues, page_9);

void CopyGears(Guest& g, CarSettingValues* to, const CarSettingValues* from) {
  renderer::Memcpy(g, AddressOf(to), AddressOf(from), kGearBytes);  // memcpy
}

// CarSettings::GearPage (sub_821AE290)
void GearPage(Guest& g) {
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    PlayMenuSound(g, kSoundMoved);
    StartTransition(Pages(), 29, kNoPage, kGearPage);
    return;
  }
  if (AdjustGear()) {
    PlayMenuSound(g, kSoundMoved);
    StartTransition(Pages(), 30, kNoPage, kGearPage);
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    PlayMenuSound(g, kSoundAccept);
    MenuCursor* cursor = Cursor();
    if (cursor->row != 7) {
      cursor->previous_row = int32_t(cursor->row);
      cursor->row = 7;
      StartTransition(Pages(), 29, kNoPage, kGearPage);
      return;
    }
    CarSettingsData* data = Data();
    switch (uint32_t(data->apply_choice)) {
      case 0:
        CopyGears(g, &data->applied, &data->working);
        ShowGearMarks();
        StartTransition(Pages(), 0, 31, kGroupPage1);
        return;
      case 1:
        CopyGears(g, &data->working, &data->applied);
        ShowGearBars(g);
        return;
      case 2:
        CopyGears(g, &data->working, &data->stock);
        ShowGearBars(g);
        return;
      default:
        return;
    }
  }
  if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    PlayMenuSound(g, kSoundBack);
    CarSettingsData* data = Data();
    CopyGears(g, &data->working, &data->applied);
    ShowGearBars(g);
    StartTransition(Pages(), 0, 31, kGroupPage1);
  }
}

// ---- The menu pages (0 to 5)

// CarSettings::TopPage (sub_821A8AA8): the setting groups the car's parts
// allow, and the test run (not in the parking area).
void TopPage(Guest& g) {
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    StartTransition(Pages(), 4, kNoPage, kTopPage);
    PlayMenuSound(g, kSoundMoved);
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    const CarSettingsData* data = Data();
    uint32_t sound = kSoundRefused;
    switch (uint32_t(Cursor()->row)) {
      case 0:
        if (data->has_gears == 0 && data->has_differential == 0) {
          break;
        }
        StartTransition(Pages(), 6, 7, kGroupPage1);
        sound = kSoundAccept;
        break;
      case 1:
        if (data->has_suspension == 0) {
          break;
        }
        StartTransition(Pages(), 10, 11, kGroupPage2);
        sound = kSoundAccept;
        break;
      case 2:
        if (data->has_suspension == 0) {
          break;
        }
        StartTransition(Pages(), 14, 15, kGroupPage3);
        sound = kSoundAccept;
        break;
      case 3:
        PlayMenuSound(g, kSoundAccept);
        StartTransition(Pages(), 18, 19, kGroupPage4);
        return;
      case 4:
        if (Data()->in_parking_area == 0) {
          PlayMenuSound(g, kSoundAccept);
          StartTransition(Pages(), 22, 23, kCoursePage);
        }
        return;
      default:
        return;
    }
    PlayMenuSound(g, sound);
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    StartTransition(Pages(), 5, kNoPage, kLeavePage);
    PlayMenuSound(g, kSoundBack);
  }
}

// CarSettings::GroupPage1 (sub_821A8D00): the gears and pages 9, 10.
void GroupPage1(Guest& g) {
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    StartTransition(Pages(), 8, kNoPage, kGroupPage1);
    PlayMenuSound(g, kSoundMoved);
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    const CarSettingsData* data = Data();
    bool allowed = false;
    switch (uint32_t(Cursor()->row)) {
      case 0:
        if ((allowed = data->has_gears != 0)) {
          StartTransition(Pages(), 27, 28, kGearPage);
        }
        break;
      case 1:
        if ((allowed = data->has_differential != 0)) {
          StartTransition(Pages(), 32, 33, 9);
        }
        break;
      case 2:
        if ((allowed = data->has_differential != 0)) {
          StartTransition(Pages(), 37, 38, 10);
        }
        break;
      default:
        return;
    }
    PlayMenuSound(g, allowed ? kSoundAccept : kSoundRefused);
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    StartTransition(Pages(), 9, kNoPage, kTopPage);
    PlayMenuSound(g, kSoundBack);
  }
}

// A group page with no conditions: each row opens its page.
struct GroupRow {
  int32_t transition;  // Then transition + 1 queued.
  int32_t page;
};

void PlainGroupPage(Guest& g, int32_t page, int32_t moved, const GroupRow* rows, uint32_t count) {
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    StartTransition(Pages(), moved, kNoPage, page);
    PlayMenuSound(g, kSoundMoved);
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    PlayMenuSound(g, kSoundAccept);
    const uint32_t row = uint32_t(Cursor()->row);
    if (row < count) {
      StartTransition(Pages(), rows[row].transition, rows[row].transition + 1, rows[row].page);
    }
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    StartTransition(Pages(), moved + 1, kNoPage, kTopPage);
    PlayMenuSound(g, kSoundBack);
  }
}

// CarSettings::GroupPage2 (sub_821A8EB8): pages 11, 12.
void GroupPage2(Guest& g) {
  static constexpr GroupRow kRows[] = {{42, 11}, {47, 12}};
  PlainGroupPage(g, kGroupPage2, 12, kRows, std::size(kRows));
}

// CarSettings::GroupPage3 (sub_821A9000): pages 13 to 16.
void GroupPage3(Guest& g) {
  static constexpr GroupRow kRows[] = {{52, 13}, {57, 14}, {62, 15}, {67, 16}};
  PlainGroupPage(g, kGroupPage3, 16, kRows, std::size(kRows));
}

// CarSettings::GroupPage4 (sub_821A91A8): pages 17 (with the wing) to 20, and
// 21 for a car driven at both ends.
void GroupPage4(Guest& g) {
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    StartTransition(Pages(), 20, kNoPage, kGroupPage4);
    PlayMenuSound(g, kSoundMoved);
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    switch (uint32_t(Cursor()->row)) {
      case 0:
        if (Data()->has_wing == 0) {
          PlayMenuSound(g, kSoundRefused);
          return;
        }
        StartTransition(Pages(), 72, 73, 17);
        PlayMenuSound(g, kSoundAccept);
        return;
      case 1:
        StartTransition(Pages(), 77, 78, 18);
        PlayMenuSound(g, kSoundAccept);
        return;
      case 2:
        PlayMenuSound(g, kSoundAccept);
        StartTransition(Pages(), 82, 83, 19);
        return;
      case 3:
        PlayMenuSound(g, kSoundAccept);
        StartTransition(Pages(), 87, 88, 20);
        return;
      case 4:
        if (Data()->drive_type != 4) {
          PlayMenuSound(g, kSoundRefused);
          return;
        }
        PlayMenuSound(g, kSoundAccept);
        StartTransition(Pages(), 92, 93, 21);
        return;
      default:
        return;
    }
  }
  if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    StartTransition(Pages(), 21, kNoPage, kTopPage);
    PlayMenuSound(g, kSoundBack);
  }
}

// CarSettings::CoursePage (sub_821A9580): the test run's course; accept asks
// the mode's yes/no dialog (movie 16), its default the save's last answer.
void CoursePage(Guest& g, MessageDispatcher* dispatcher) {
  MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    StartTransition(Pages(), 24, kNoPage, kCoursePage);
    PlayMenuSound(g, kSoundMoved);
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    PlayMenuSound(g, kSoundAccept);
    const int32_t course = Cursor()->row;
    Data()->course = uint32_t(course);
    UiMovie* dialog = FindMovie(kDialogMovie);
    UiMovieSetText(g, dialog, -1, 0u, 10u);
    UiMovieSetText(g, dialog, 1, 3u, 0u);
    UiMovieSetText(g, dialog, 1, 4u, 1u);
    dialog->cursor = SaveDataOf(0)->options.unknown_0[5] != 0 ? 0 : 1;
    HidePage(Pages());
    PostByMode(dispatcher, 34, 10);
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    StartTransition(Pages(), 25, kNoPage, kNoPage);
    PlayMenuSound(g, kSoundBack);
  }
}

// ---- Setting up and applying

// CourseRecord::Entry (sub_821A93D8): the record's entry at `rank` (its
// slots linked from unknown_44), copied to `out`; returns `out`.
uint32_t CourseRecordEntry(Guest& g, uint32_t out, const CourseRecord* record, uint32_t rank) {
  const uint32_t slots = AddressOf(record->slots);
  const CourseSlot* slot = guest::Element<CourseSlot>(slots, uint32_t(int32_t(record->unknown_44)));
  for (uint32_t n = rank; n != 0; n--) {
    slot = guest::Element<CourseSlot>(slots, uint32_t(int32_t(slot->next)));
  }
  const uint32_t entry = guest::AddressOf(record->entries) +
                         uint32_t(sizeof(CourseEntry)) * uint32_t(int32_t(int16_t(slot->index)));
  renderer::Memcpy(g, out, entry, uint32_t(sizeof(CourseEntry)));  // memcpy
  return out;
}

// A car's settings as the screen keeps them: the gear ratios, and its
// setting bytes as words.
void ReadCarSettings(CarSettingValues* values, const Car& car) {
  const CarSettings& settings = car.settings;
  for (int i = 0; i < 6; i++) {
    values->gears[i] = float(settings.gear_ratios[i]);
  }
  values->final_drive = float(settings.final_drive);
  const auto level = [&](int i) { return int32_t(int8_t(settings.levels[i])); };
  values->page_9[0] = level(0);
  values->page_9[1] = level(1);
  values->page_10[0] = level(2);
  values->page_10[1] = level(3);
  values->page_11[0] = level(8);
  values->page_11[1] = level(9);
  values->page_12[0] = level(6);
  values->page_12[1] = level(7);
  values->page_13[0] = level(10);
  values->page_13[1] = level(11);
  values->page_14[0] = level(12);
  values->page_14[1] = level(13);
  values->page_15[0] = level(14);
  values->page_15[1] = level(15);
  values->page_16[0] = level(16);
  values->page_16[1] = level(17);
  values->page_17 = level(22);
  values->page_21 = level(21) * 5;
  values->page_19 = level(4);
  values->page_18 = level(5);
  values->page_20[0] = level(18);
  values->page_20[1] = level(19);
}

// CarSettings::Apply (sub_821ADF20): the applied settings into the selected
// garage car.
void ApplyCarSettings() {
  CarSettings& settings = reinterpret_cast<Car*>(SaveDataOf(0)->garage.Selected().car)->settings;
  const CarSettingValues& values = Data()->applied;
  for (int i = 0; i < 6; i++) {
    settings.gear_ratios[i] = float(values.gears[i]);
  }
  settings.final_drive = float(values.final_drive);
  uint8_t* levels = settings.levels;
  levels[0] = uint8_t(int32_t(values.page_9[0]));
  levels[1] = uint8_t(int32_t(values.page_9[1]));
  levels[2] = uint8_t(int32_t(values.page_10[0]));
  levels[3] = uint8_t(int32_t(values.page_10[1]));
  levels[8] = uint8_t(int32_t(values.page_11[0]));
  levels[9] = uint8_t(int32_t(values.page_11[1]));
  levels[6] = uint8_t(int32_t(values.page_12[0]));
  levels[7] = uint8_t(int32_t(values.page_12[1]));
  levels[10] = uint8_t(int32_t(values.page_13[0]));
  levels[11] = uint8_t(int32_t(values.page_13[1]));
  levels[12] = uint8_t(int32_t(values.page_14[0]));
  levels[13] = uint8_t(int32_t(values.page_14[1]));
  levels[14] = uint8_t(int32_t(values.page_15[0]));
  levels[15] = uint8_t(int32_t(values.page_15[1]));
  levels[16] = uint8_t(int32_t(values.page_16[0]));
  levels[17] = uint8_t(int32_t(values.page_16[1]));
  levels[22] = uint8_t(int32_t(values.page_17));
  levels[21] = uint8_t(int32_t(values.page_21) / 5);
  levels[4] = uint8_t(int32_t(values.page_19));
  levels[5] = uint8_t(int32_t(values.page_18));
  levels[18] = uint8_t(int32_t(values.page_20[0]));
  levels[19] = uint8_t(int32_t(values.page_20[1]));
}

// The original's frame for SetUp: two car objects and a car data, handed to
// the car code at these places.
struct SetUpFrame {
  static constexpr uint32_t kBytes = 9936;
  static constexpr uint32_t kRecordEntry = 96;  // CourseRecord::Entry's copies.
  static constexpr uint32_t kRecordEntry2 = 144;
  static constexpr uint32_t kCarParts = 144;  // Params::GetCarParts' nine words.
  static constexpr uint32_t kCarPartsCopy = 96;
  static constexpr uint32_t kStockCar = 192;
  static constexpr uint32_t kCar = 4096;
  static constexpr uint32_t kCarData = 8000;
};

// Whether the car's wing allows page 17: by the body kit's flag 0x4, or with
// no kit by the car's own aero part 3.
bool HasWing(Guest& g, const guest::StackFrame& frame, const Car& car, const SavedCar& saved) {
  const Car& saved_car = *reinterpret_cast<const Car*>(saved.car);
  const int32_t kit = saved_car.setup.aero_levels[10];
  if (kit == 0) {
    return (car.setup.aero_parts[3].unknown_24 & 1) != 0;
  }
  uint32_t parts[CarParams::kPartTables];
  GetCarParts(saved_car.car_id, parts);
  u32_be* words = At<u32_be>(frame.Local(SetUpFrame::kCarParts));
  for (int i = 0; i < CarParams::kPartTables; i++) {
    words[i] = parts[i];
  }
  renderer::Memcpy(g, frame.Local(SetUpFrame::kCarPartsCopy), frame.Local(SetUpFrame::kCarParts),
         uint32_t(sizeof(parts)));  // memcpy
  const u32_be* copy = At<u32_be>(frame.Local(SetUpFrame::kCarPartsCopy));
  for (int i = 0; i < CarParams::kPartTables; i++) {
    parts[i] = copy[i];
  }
  AeroPart36& kit_part = *At<AeroPart36>(frame.Local(SetUpFrame::kCarParts));
  GetBodyKitPart(g, kit_part, parts, kit);
  return (kit_part.part.unknown_24 & 4) != 0;
}

// The best times of one test run course.
void ReadCourseTimes(Guest& g, const guest::StackFrame& frame, CarSettingsTime* times,
                     const CourseRecord* record, uint32_t first_copy, uint32_t second_copy) {
  for (uint32_t rank = 0; rank < CarSettingsData::kTimes; rank++) {
    // The count is read as a signed halfword and compared unsigned.
    if (uint32_t(int32_t(int16_t(record->unknown_48))) > rank) {
      const CourseEntry* entry =
          At<CourseEntry>(CourseRecordEntry(g, frame.Local(first_copy), record, rank));
      times[rank].time = entry->times[0];
      const CourseEntry* entry2 =
          At<CourseEntry>(CourseRecordEntry(g, frame.Local(second_copy), record, rank));
      times[rank].unknown_4 = entry2->words[0];
      times[rank].shown = 1;
    } else {
      times[rank].shown = 0;
    }
  }
}

// CarSettings::SetUp (sub_821AD5C0): the data from the player's selected
// garage car, its stock car and the save.
void SetUpCarSettings(Guest& g) {
  guest::StackFrame frame(g.ctx, SetUpFrame::kBytes);
  SavedCar& saved = SaveDataOf(0)->garage.Selected();
  const Car& saved_car = *reinterpret_cast<const Car*>(saved.car);
  Car* car = At<Car>(frame.Local(SetUpFrame::kCar));
  const SpecBlock2& block2 = car->setup.block2;  // Read once the car is refreshed.
  race_setup::InitCar(g, car);
  renderer::Memcpy(g, AddressOf(car), AddressOf(saved.car), SavedCar::kCarBytes);  // memcpy
  RefreshCar(g, *car);
  Car* stock = At<Car>(frame.Local(SetUpFrame::kStockCar));
  race_setup::InitCar(g, stock);
  race_setup::SetModel(g, stock, saved_car.car_id);
  RefreshCar(g, *stock);
  CarData* car_data = At<CarData>(frame.Local(SetUpFrame::kCarData));
  CarDataConstruct(g, car_data);
  SetUpCarData(g, car_data, car);  // Car::SetupVehicle

  SaveData* save = SaveDataOf(0);
  const int32_t day = save->day;
  CarSettingsData* data = Data();
  std::memcpy(data->player_name, &save->unknown_8, sizeof(data->player_name));
  data->money = save->unknown_6116;
  data->weekday = day % 7;
  data->day = day > 999 ? 999 : day;
  const CarSetup& tuning = saved_car.setup;
  data->has_gears = tuning.transmission_level != 0 ? 1 : 0;
  data->has_differential = tuning.differential_level != 0 ? 1 : 0;
  data->has_suspension = tuning.suspension_level != 0 ? 1 : 0;
  data->has_wing = HasWing(g, frame, *car, saved) ? 1 : 0;
  data->drive_type = block2.unknown_130;
  data->differential_type = uint32_t(int32_t(tuning.differential_type));
  data->wheel_radius = float(car_data->axles[0].radius);
  data->rev_limit = float(car_data->rev_limit);
  data->gear_count = int32_t(block2.unknown_100);

  // Routes 8, 9 and 10 with traffic.
  CourseRecords& records = SaveDataOf(0)->course_records;
  const CourseRecord* record_8 = At<CourseRecord>(AddressOf(CourseRecordOf(records, {8, 1})));
  const CourseRecord* record_9 = At<CourseRecord>(AddressOf(CourseRecordOf(records, {9, 1})));
  const CourseRecord* record_10 = At<CourseRecord>(AddressOf(CourseRecordOf(records, {10, 1})));
  ReadCourseTimes(g, frame, Data()->times[0], record_8, SetUpFrame::kRecordEntry2,
                  SetUpFrame::kRecordEntry);
  ReadCourseTimes(g, frame, Data()->times[1], record_9, SetUpFrame::kRecordEntry,
                  SetUpFrame::kRecordEntry2);
  ReadCourseTimes(g, frame, Data()->times[2], record_10, SetUpFrame::kRecordEntry,
                  SetUpFrame::kRecordEntry2);

  data = Data();
  ReadCarSettings(&data->applied, *car);
  ReadCarSettings(&data->stock, *stock);
  // What the car's parts don't allow stays stock.
  if (data->has_gears == 0) {
    for (int i = 0; i < 6; i++) {
      data->applied.gears[i] = data->stock.gears[i];
    }
    data->applied.final_drive = data->stock.final_drive;
  }
  if (data->has_differential == 0) {
    data->applied.page_10[0] = data->stock.page_10[0];
    data->applied.page_10[1] = data->stock.page_10[1];
  }
  if (data->has_suspension == 0) {
    CarSettingValues& applied = data->applied;
    const CarSettingValues& from = data->stock;
    applied.page_11[0] = from.page_11[0];
    applied.page_11[1] = from.page_11[1];
    applied.page_12[0] = from.page_12[0];
    applied.page_12[1] = from.page_12[1];
    applied.page_13[0] = from.page_13[0];
    applied.page_13[1] = from.page_13[1];
    applied.page_14[0] = from.page_14[0];
    applied.page_14[1] = from.page_14[1];
    applied.page_15[0] = from.page_15[0];
    applied.page_15[1] = from.page_15[1];
    applied.page_16[0] = from.page_16[0];
    applied.page_16[1] = from.page_16[1];
  }
  if (data->has_wing == 0) {
    data->applied.page_17 = data->stock.page_17;
  }

  const uint32_t mode = GameMode();
  if (mode == kGarageMode) {
    data->in_parking_area = 0;
  } else if (mode == kParkingAreaMode) {
    const uint32_t location = SaveDataOf(0)->unknown_6108;
    data->in_parking_area = 1;
    data->location = 3;
    if (location >= 14 && location <= 19) {
      data->location = location - 14;
    }
  }
}

// CarSettings::Fill (sub_821A9808): the screen's texts and the pages' state.
void FillCarSettings(Guest& g) {
  UiMovie* movie = FindMovie(kMovie);
  ResetPose(g, movie);
  CarSettingsData* data = Data();
  UiMovieSetChildNameText(g, movie, 8, 6, AddressOf(data->player_name));
  UiMovieSetNumberText(g, movie, 8, 9, uint32_t(Data()->money));
  UiMovieSetText(g, movie, 8, 13, 8u, uint32_t(Data()->day));
  Picture(movie, 8, 11)->texture_entry = uint32_t(Data()->weekday);
  Picture(movie, 10, 4)->texture_entry = 0;
  Picture(movie, 10, 5)->texture_entry = 0;
  Picture(movie, 10, 6)->texture_entry = 1;
  Picture(movie, 10, 7)->texture_entry = 1;
  UiMovieFindNode(movie, 10, 8)->visible = 0;
  UiMovieFindNode(movie, 10, 9)->visible = 0;
  SetNodeText(g, movie, UiMovieFindNode(movie, 4, 3), 4);
  SetNodeText(g, movie, UiMovieFindNode(movie, 4, 4), 6);
  SetNodeText(g, movie, UiMovieFindNode(movie, 4, 5), 7);
  data = Data();
  if (data->in_parking_area == 0) {
    data->top_items = 5;
    UiMovieFindNode(movie, -1, 17)->visible = 0;
  } else if (data->in_parking_area == 1) {
    data->top_items = 4;
    UiMovieFindNode(movie, -1, 17)->visible = 1;
    UiMovieSetText(g, movie, -1, 29, 370 + uint32_t(Data()->location));
  }
  data = Data();
  data->stack_count = 0;
  data->stack[data->stack_count] = 0;
  data->stack_count = data->stack_count + 1;
  data->unknown_756 = 0;
  data->unknown_740 = 0;
  data->unknown_748 = 1;
  data->test_run = 0;
}

// CarSettings::Start (sub_821AE0E8): the top menu, or the test run's courses
// when back from one.
void StartCarSettings(Guest& g) {
  SetUpCarSettings(g);
  FillCarSettings(g);
  CarSettingsData* data = Data();
  if (data->start_at_courses != 0) {
    StartTransition(Pages(), 26, 23, kCoursePage);
    Data()->unknown_744 = 0;
  } else {
    StartTransition(Pages(), 1, 2, kTopPage);
    Data()->unknown_744 = 1;
  }
}

// CarSettings::SetUpTestRun (sub_821AD230): a race on the course's route
// with the player's car alone, 0 a free run.
void SetUpTestRun(Guest& g, uint32_t course) {
  guest::StackFrame frame(g.ctx, 4064);
  int32_t route = 8;
  uint32_t stage_kind = 4;  // A free run.
  if (course == 1) {
    stage_kind = 3;
  } else if (course == 2) {
    route = 9;
    stage_kind = 3;
  } else if (course == 3) {
    route = 10;
    stage_kind = 3;
  }
  game::race_setup::ResetRaceData(g);  // RaceData::ResetGlobal
  const auto race = [] { return At<RaceData>(*At<u32_be>(kRaceDataPointer)); };
  race_setup::ClearStages(g, &race()->stages);
  race()->play_mode = RaceData::kPlayCareer;
  race()->race_mode = 2;
  game::race_setup::RaceSetRoute(g, route, 48);  // Race::SetRoute
  game::RaceDataSetWord59618(0u);
  SaveData* save = SaveDataOf(0);
  Car* car = At<Car>(frame.Local(80));
  race_setup::InitCar(g, car);
  SaveGarage& garage = save->garage;
  const uint32_t answered_yes = Data()->answer == 0 ? 1 : 0;
  garage.Selected().unknown_1960 = answered_yes;
  car->unknown_3892 = answered_yes;
  renderer::Memcpy(g, AddressOf(car), AddressOf(garage.Selected().car), SavedCar::kCarBytes);  // memcpy
  RefreshCar(g, *car);
  game::race_setup::RaceAddRacer(g, car, 0u, float(garage.Selected().distance), 0u);  // Race::AddRacer
  if (stage_kind != 4) {
    game::race_setup::StagesSetRoute(g, &race()->stages, route, 48, -1);  // Stages::SetRoute
    race_setup::StagesAddRacer(&race()->stages, 0, 2, -1);
    race()->race_mode = 0;
  } else {
    race()->race_mode = 1;
  }
  game::race_setup::AddStage(stage_kind);  // Race::AddStage
  game::RaceDataSetCourseVariant(0);
  race()->camera_flags |= 8;
  game::StagesSetWord808(&race()->stages, 1u);
  game::race_setup::PlaceRacers(g);  // Race::PlaceRacers
}

// CarSettings::RefitStandCar (sub_821AD460): the stand's car rebuilt with a
// working pair (0 page 11's, 1 page 12's, 2 page 16's), the others applied.
void RefitStandCar(Guest& g, uint32_t pair) {
  if (Data()->in_parking_area == 1) {
    return;
  }
  guest::StackFrame frame(g.ctx, 6016);
  SavedCar* copy = At<SavedCar>(frame.Local(112));
  renderer::Memcpy(g, AddressOf(copy), AddressOf(&SaveDataOf(0)->garage.Selected()),
                   uint32_t(sizeof(SavedCar)));  // memcpy
  const CarSettingsData* data = Data();
  const i32_be* page_11 = data->applied.page_11;
  const i32_be* page_12 = data->applied.page_12;
  const i32_be* page_16 = data->applied.page_16;
  if (pair == 0) {
    page_11 = data->working.page_11;
  } else if (pair == 1) {
    page_12 = data->working.page_12;
  } else if (pair == 2) {
    page_16 = data->working.page_16;
  }
  const int32_t values[6] = {page_11[0], page_11[1], page_12[0], page_12[1], page_16[0], page_16[1]};
  uint8_t* levels = reinterpret_cast<Car*>(copy->car)->settings.levels;
  levels[8] = uint8_t(values[0]);
  levels[9] = uint8_t(values[1]);
  levels[6] = uint8_t(values[2]);
  levels[7] = uint8_t(values[3]);
  levels[16] = uint8_t(values[4]);
  levels[17] = uint8_t(values[5]);
  Car* car = At<Car>(frame.Local(2080));
  race_setup::InitCar(g, car);
  renderer::Memcpy(g, AddressOf(car), AddressOf(copy), SavedCar::kCarBytes);  // memcpy
  car->unknown_3888 |= 1;
  RefreshCar(g, *car);
  GarageStageFitCar(g, At<GarageStageHolder>(*At<u32_be>(*At<u32_be>(kGarageStage))), AddressOf(car));  // GarageStage::FitCar
}

// CarSettings::Leave (sub_821AE1A0): back to the mode's hub with the
// settings applied.
void LeaveCarSettings(CarSettingsScreen* screen, MessageDispatcher* dispatcher) {
  PostByMode(dispatcher, 6, 7);
  ApplyCarSettings();
  screen->machine.state = kStateDormant;
}

// CarSettings::StartTestRunPage (sub_821AE240): page 7.
void StartTestRunPage(Guest& g) {
  ApplyCarSettings();
  SetUpTestRun(g, Data()->course);
  Data()->test_run = 1;
  Data()->unknown_760 = 10;
}

// CarSettings::Draw (sub_821B30B8): the page shown.
void DrawCarSettings(Guest& g, MessageDispatcher* dispatcher) {
  const int32_t page = Pages()->page;
  switch (page) {
    case kNoPage:
      return;
    case kTopPage:
      TopPage(g);
      return;
    case kGroupPage1:
      GroupPage1(g);
      return;
    case kGroupPage2:
      GroupPage2(g);
      return;
    case kGroupPage3:
      GroupPage3(g);
      return;
    case kGroupPage4:
      GroupPage4(g);
      return;
    case kCoursePage:
      CoursePage(g, dispatcher);
      return;
    case kLeavePage:
      LeavePage(dispatcher);
      return;
    case kStartTestRunPage:
      StartTestRunPage(g);
      return;
    case kGearPage:
      GearPage(g);
      return;
    default:
      if (page >= 9 && page <= 21) {
        RunSettingPage(g, SettingPageOf(page));
      }
      return;  // No page past the table.
  }
}

// CarSettings::Init and InitType5 (sub_821B54D8, sub_821B5D90): the garage
// mode's and the parking area's; they differ in the dialog's replies and
// the messages that unload and reopen the screen.
constexpr uint32_t kCreate = 0x821A8840, kOpenMovie = 0x821A7318, kWaitForMovie = 0x821A89D8,
                   kStart = 0x821AE0E8, kDraw = 0x821B30B8, kUpdate = 0x821B4D30,
                   kOnYes = 0x821A7328, kOnNo = 0x821A7370, kOnBack = 0x821A73B8,
                   kOnDialogClosed = 0x821A73D0, kClose = 0x821A94B8, kUnload = 0x821A9450,
                   kLeave = 0x821AE1A0, kReenter = 0x821A8A48,
                   kReenterToCourses = 0x821A8A78, kDestroy = 0x821A8950;

constexpr Transition kGarageTransitions[] = {
    {0, 1, kCreate, 0},       {1, 1, kOpenMovie, 2},  {2, 1, kWaitForMovie, 0},
    {4, 1, kStart, 5},        {5, 1, kDraw, 0},       {5, 0, kUpdate, 0},
    {5, 38, kOnYes, 0},       {5, 39, kOnNo, 0},      {5, 41, kOnBack, 0},
    {5, 42, kOnDialogClosed, 0}, {10, 4, kClose, 0},  {5, 17, kUnload, 8},
    {8, 3, kLeave, 0},        {9, 18, kReenter, 0},   {9, 19, kReenterToCourses, 0},
    {5, 4, kClose, 0},        {9, 4, kClose, 0},      {7, 4, kDestroy, 6},
};
constexpr FunctorSlots kGarageSlots[] = {
    {644, 676}, {164, 740}, {420, 996}, {228, 804}, {548, 1124}, {292, 868},
    {484, 1060}, {356, 932}, {612, 1188}, {132, 708}, {196, 772}, {260, 836},
    {324, 900}, {388, 964}, {452, 1028}, {516, 1092}, {580, 1156}, {100, 1220}};

constexpr Transition kParkingAreaTransitions[] = {
    {0, 1, kCreate, 0},       {1, 1, kOpenMovie, 2},  {2, 1, kWaitForMovie, 0},
    {4, 1, kStart, 5},        {5, 1, kDraw, 0},       {5, 0, kUpdate, 0},
    {5, 14, kOnYes, 0},       {5, 15, kOnNo, 0},      {5, 17, kOnBack, 0},
    {5, 18, kOnDialogClosed, 0}, {10, 4, kClose, 0},  {5, 8, kUnload, 8},
    {8, 3, kLeave, 0},        {9, 9, kReenter, 0},    {5, 4, kClose, 0},
    {9, 4, kClose, 0},        {7, 4, kDestroy, 6},
};
constexpr FunctorSlots kParkingAreaSlots[] = {
    {612, 644}, {388, 932}, {196, 740}, {516, 1060}, {260, 804}, {452, 996},
    {324, 868}, {580, 1124}, {132, 676}, {164, 708}, {228, 772}, {292, 836},
    {356, 900}, {420, 964}, {484, 1028}, {548, 1092}, {100, 1156}};

}  // namespace

// ---- Movie fills for Update's steps (car_settings_steps.cpp)

void ShowCarSettingsGearBars(Guest& g) { ShowGearBars(g); }
void ShowCarSettingsGearMarks(Guest&) { ShowGearMarks(); }

void ShowCarSettingsBars(Guest& g, int32_t page) {
  ShowSettingBars(g, SettingPageOf(page), BarKind::kBar);
}

void ShowCarSettingsMarks(Guest& g, int32_t page) {
  ShowSettingBars(g, SettingPageOf(page), BarKind::kMark);
}

namespace {

constexpr uint32_t kGray = 2;  // SetNodeColor's color for a locked row.

}  // namespace

// CarSettings::ShowTopLocks (sub_821AB9A0): the top page's rows (scene 14)
// grayed out for the groups the car's parts don't allow and, in the parking
// area, the test run.
void ShowTopPageLocks(Guest& g) {
  UiMovie* movie = FindMovie(kMovie);
  if (Data()->has_suspension == 0) {
    SetNodeColor(g, movie, 14, 6, kGray);
    SetNodeColor(g, movie, 14, 7, kGray);
  }
  if (Data()->has_gears == 0 && Data()->has_differential == 0) {
    SetNodeColor(g, movie, 14, 5, kGray);
  }
  if (Data()->in_parking_area == 1) {
    SetNodeColor(g, movie, 14, 9, kGray);
  }
}

// CarSettings::ShowGroup1Locks (sub_821ABA78): group page 1's rows (scene 15)
// grayed out without the gears or the differential.
void ShowGroupPage1Locks(Guest& g) {
  UiMovie* movie = FindMovie(kMovie);
  if (Data()->has_gears == 0) {
    SetNodeColor(g, movie, 15, 5, kGray);
  }
  if (Data()->has_differential == 0) {
    SetNodeColor(g, movie, 15, 6, kGray);
    SetNodeColor(g, movie, 15, 7, kGray);
  }
}

// CarSettings::FillGearRows (sub_821ABB20): the gear page's seven rows
// (scene 20): their labels (1st to 6th, the final drive), each bar's start
// and width from the gear's bounds, and only the car's gears shown.
void FillGearRows(Guest& g) {
  constexpr float kBarWidthScale = std::bit_cast<float>(0x40800058u);  // 0x8200A44C
  constexpr float kBarStartScale = std::bit_cast<float>(0x42000058u);  // 0x8200A448
  constexpr float kBarStartOffset = std::bit_cast<float>(0x41000000u);  // 0x82000C44: 8
  constexpr uint32_t kGearLabels[] = {520, 521, 522};  // 1st, 2nd, 3rd
  constexpr uint32_t kGearLabel = 523;  // "%dth"
  constexpr uint32_t kFinalDriveLabel = 524;
  constexpr int kRows = 7;
  constexpr int kGearRows = 6;

  UiMovie* movie = FindMovie(kMovie);
  GearBounds bounds[kRows];
  for (int i = 0; i < kRows; i++) {
    bounds[i] = Data()->gear_bounds[i];
  }
  for (int i = 0; i < kRows; i++) {
    MovieNode* row = UiMovieFindNode(movie, 20, i + 5);
    if (i != 6) {
      SetNodeText(g, movie, Child(row, 24), 442);
    }
    MovieNode* label = Child(row, 22);
    if (i < 3) {
      SetNodeText(g, movie, label, kGearLabels[i]);
    } else if (i < 6) {
      SetNodeText(g, movie, label, kGearLabel, uint32_t(i + 1));
    } else {
      SetNodeText(g, movie, label, kFinalDriveLabel);
    }
    MovieNode* bar = Child(row, 9);
    const float start =
        float(std::fma(double(float(bounds[i].min)), double(kBarStartScale), double(kBarStartOffset)));
    bar->scale_x = float(bounds[i].range) * kBarWidthScale;
    bar->x = float(TruncateToInt32(double(start)));
  }
  for (int i = 0; i < kGearRows; i++) {
    MovieNode* row = UiMovieFindNode(movie, 20, i + 5);
    row->visible = i < Data()->gear_count ? 1 : 0;
  }
}

// CarSettings::FillDriveRows (sub_821AC008): pages 9 and 10's rows (scene
// 21): the pair's labels by the drive type (front, rear, or each its own
// for both ends), the drive type's and the differential's names, and the
// rows shown (the second only for both ends).
void FillDriveRows(Guest& g) {
  constexpr uint32_t kFront = 198;
  constexpr uint32_t kRear = 199;
  constexpr uint32_t kBothEnds = 4;
  UiMovie* movie = FindMovie(kMovie);
  for (int i = 0; i < 2; i++) {
    MovieNode* label = Child(UiMovieFindNode(movie, 21, i + 8), 8);
    const uint32_t drive_type = Data()->drive_type;
    if (drive_type == 0) {
      SetNodeText(g, movie, label, kFront);
    } else if (drive_type < kBothEnds) {
      SetNodeText(g, movie, label, kRear);
    } else if (drive_type == kBothEnds) {
      SetNodeText(g, movie, label, kFront + uint32_t(i));
    }
  }
  MovieNode* drive_name = UiMovieFindNode(movie, 21, 3);
  SetNodeText(g, movie, drive_name, Data()->drive_type + 422);
  MovieNode* differential_name = UiMovieFindNode(movie, 21, 4);
  if (Data()->has_differential != 0) {
    SetNodeText(g, movie, differential_name, Data()->differential_type + 525);
  } else {
    UiMovieClearNodeText(g, movie, differential_name);
  }
  MovieNode* first = UiMovieFindNode(movie, 21, 8);
  MovieNode* second = UiMovieFindNode(movie, 21, 9);
  const uint32_t drive_type = Data()->drive_type;
  if (drive_type < kBothEnds) {
    first->visible = 1;
    second->visible = 0;
  } else if (drive_type == kBothEnds) {
    first->visible = 1;
    second->visible = 1;
  }
}

// CarSettings::FillPairLabels (sub_821AC440, sub_821ACBF0): a pair page's
// two rows (children 7 and 8 of `scene`) labeled front and rear.
void FillPairLabels(Guest& g, int32_t scene) {
  UiMovie* movie = FindMovie(kMovie);
  for (int i = 0; i < 2; i++) {
    MovieNode* label = Child(UiMovieFindNode(movie, scene, i + 7), 8);
    SetNodeText(g, movie, label, 198 + uint32_t(i));
  }
}

// CarSettings::ShowCourseTimes (sub_821AD060): a course's five best times
// on the course page (scene 19): the time and the two names of each shown,
// dashes for the rest.
void ShowCourseTimes(Guest& g, const CarSettingsTime* times) {
  constexpr uint32_t kTimeText = 529;
  constexpr uint32_t kNoTime = 532;
  constexpr uint32_t kNoName = 534;
  UiMovie* movie = FindMovie(kMovie);
  for (int i = 0; i < CarSettingsData::kTimes; i++) {
    const CarSettingsTime& entry = times[i];
    const uint32_t child = 19 + uint32_t(i);
    if (entry.shown != 0) {
      const uint32_t time = entry.time;
      UiMovieSetText(g, movie, 19, child, kTimeText, (time >> 16) & 0x7FFF, (time >> 10) & 0x3F,
             time & 0x3FF);  // UiMovie::SetText
      SetSceneText(g, movie, 19, child + 5, CarString(CarText::kMaker, int32_t(uint32_t(entry.unknown_4))));
      SetSceneText(g, movie, 19, child + 10, CarString(CarText::kName, int32_t(uint32_t(entry.unknown_4))));
    } else {
      SetSceneText(g, movie, 19, child, kNoTime);
      SetSceneText(g, movie, 19, child + 5, kNoName);
      SetSceneText(g, movie, 19, child + 10, kNoName);
    }
  }
}

// CarSettings::ShowCourseRows (sub_821AD130): scene 18's four rows'
// children 6 to 9: of the first two rows only child 9 shown, the last two's
// hidden.
void ShowCourseRows() {
  UiMovie* movie = FindMovie(kMovie);
  MovieNode* rows[4];
  for (int i = 0; i < 4; i++) {
    rows[i] = UiMovieFindNode(movie, 18, i + 4);
  }
  for (uint32_t i = 0; i < 4; i++) {
    const uint32_t child = i + 6;
    MovieNode* first = Child(rows[0], child);
    MovieNode* second = Child(rows[1], child);
    MovieNode* third = Child(rows[2], child);
    MovieNode* fourth = Child(rows[3], child);
    first->visible = i == 3 ? 1 : 0;
    second->visible = i == 3 ? 1 : 0;
    third->visible = 0;
    fourth->visible = 0;
  }
}

void CarSettingsInit(Guest& g, CarSettingsScreen* screen) {
  AddTransitionsOnFrame(g, screen, kGarageTransitions, kGarageSlots, 1296);
}

void CarSettingsInitType5(Guest& g, CarSettingsScreen* screen) {
  AddTransitionsOnFrame(g, screen, kParkingAreaTransitions, kParkingAreaSlots, 1232);
}

}  // namespace game

using game::CarSettingsScreen;
using game::MessageDispatcher;
using guest::At;
using guest::Guest;

#define SBX_CAR_SETTINGS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                \
  Guest g(ctx, base);

// The state machine's handlers: r3 the screen, r4 the mode's dispatcher.
#define SBX_CAR_SETTINGS_HANDLER(address, body)              \
  extern "C" GUEST_FUNC(sub_##address) {                     \
    SBX_CAR_SETTINGS_FALLBACK(sub_##address)                 \
    [[maybe_unused]] CarSettingsScreen* screen = At<CarSettingsScreen>(ctx.r3.u32); \
    [[maybe_unused]] MessageDispatcher* dispatcher = At<MessageDispatcher>(ctx.r4.u32); \
    body;                                                    \
  }

SBX_CAR_SETTINGS_HANDLER(821A7318, game::OpenCarSettingsMovie(g))  // OpenMovie
SBX_CAR_SETTINGS_HANDLER(821A7328, game::AnswerTestRun(true))  // OnYes
SBX_CAR_SETTINGS_HANDLER(821A7370, game::AnswerTestRun(false))  // OnNo
SBX_CAR_SETTINGS_HANDLER(821A73B8, game::Data()->answer = 2)  // OnBack
SBX_CAR_SETTINGS_HANDLER(821A73D0, game::OnTestRunDialogClosed())  // OnDialogClosed
SBX_CAR_SETTINGS_HANDLER(821A8840, game::CreateCarSettings(g, screen))  // Create
SBX_CAR_SETTINGS_HANDLER(821A8950, game::DestroyCarSettings(g, screen))  // Destroy
SBX_CAR_SETTINGS_HANDLER(821A89D8, game::WaitForCarSettingsMovie(screen))  // WaitForMovie
SBX_CAR_SETTINGS_HANDLER(821A8A48, game::ReenterCarSettings(screen, false))  // Reenter
SBX_CAR_SETTINGS_HANDLER(821A8A78, game::ReenterCarSettings(screen, true))  // ReenterToCourses
SBX_CAR_SETTINGS_HANDLER(821A9450, game::UnloadCarSettings(g, screen))  // Unload
SBX_CAR_SETTINGS_HANDLER(821A94B8, game::CloseCarSettings(g, screen, dispatcher))  // Close
SBX_CAR_SETTINGS_HANDLER(821AE0E8, game::StartCarSettings(g))  // Start
SBX_CAR_SETTINGS_HANDLER(821AE1A0, game::LeaveCarSettings(screen, dispatcher))  // Leave
SBX_CAR_SETTINGS_HANDLER(821B30B8, game::DrawCarSettings(g, dispatcher))  // Draw

// The pages: r3 the mode's dispatcher.
#define SBX_CAR_SETTINGS_PAGE(address, body)                 \
  extern "C" GUEST_FUNC(sub_##address) {                     \
    SBX_CAR_SETTINGS_FALLBACK(sub_##address)                 \
    [[maybe_unused]] MessageDispatcher* dispatcher = At<MessageDispatcher>(ctx.r3.u32); \
    body;                                                    \
  }

SBX_CAR_SETTINGS_PAGE(821A8AA8, game::TopPage(g))
SBX_CAR_SETTINGS_PAGE(821A8D00, game::GroupPage1(g))
SBX_CAR_SETTINGS_PAGE(821A8EB8, game::GroupPage2(g))
SBX_CAR_SETTINGS_PAGE(821A9000, game::GroupPage3(g))
SBX_CAR_SETTINGS_PAGE(821A91A8, game::GroupPage4(g))
SBX_CAR_SETTINGS_PAGE(821A9580, game::CoursePage(g, dispatcher))
SBX_CAR_SETTINGS_PAGE(821A9798, game::LeavePage(dispatcher))
SBX_CAR_SETTINGS_PAGE(821AE240, game::StartTestRunPage(g))
SBX_CAR_SETTINGS_PAGE(821AE290, game::GearPage(g))
SBX_CAR_SETTINGS_PAGE(821AE448, game::RunSettingPage(g, game::SettingPageOf(9)))
SBX_CAR_SETTINGS_PAGE(821AE618, game::RunSettingPage(g, game::SettingPageOf(10)))
SBX_CAR_SETTINGS_PAGE(821AE7E8, game::RunSettingPage(g, game::SettingPageOf(11)))
SBX_CAR_SETTINGS_PAGE(821AE9E0, game::RunSettingPage(g, game::SettingPageOf(12)))
SBX_CAR_SETTINGS_PAGE(821AEBD8, game::RunSettingPage(g, game::SettingPageOf(13)))
SBX_CAR_SETTINGS_PAGE(821AEDA8, game::RunSettingPage(g, game::SettingPageOf(14)))
SBX_CAR_SETTINGS_PAGE(821AEF78, game::RunSettingPage(g, game::SettingPageOf(15)))
SBX_CAR_SETTINGS_PAGE(821AF148, game::RunSettingPage(g, game::SettingPageOf(16)))
SBX_CAR_SETTINGS_PAGE(821AF340, game::RunSettingPage(g, game::SettingPageOf(17)))
SBX_CAR_SETTINGS_PAGE(821AF4E0, game::RunSettingPage(g, game::SettingPageOf(18)))
SBX_CAR_SETTINGS_PAGE(821AF680, game::RunSettingPage(g, game::SettingPageOf(19)))
SBX_CAR_SETTINGS_PAGE(821AF820, game::RunSettingPage(g, game::SettingPageOf(20)))
SBX_CAR_SETTINGS_PAGE(821AF9F0, game::RunSettingPage(g, game::SettingPageOf(21)))

// Helpers with no arguments.
#define SBX_CAR_SETTINGS_STEP(address, body) \
  extern "C" GUEST_FUNC(sub_##address) {     \
    SBX_CAR_SETTINGS_FALLBACK(sub_##address) \
    body;                                    \
  }

SBX_CAR_SETTINGS_STEP(821A9808, game::FillCarSettings(g))  // Fill
SBX_CAR_SETTINGS_STEP(821AD5C0, game::SetUpCarSettings(g))  // SetUp
SBX_CAR_SETTINGS_STEP(821ADF20, game::ApplyCarSettings())  // Apply
SBX_CAR_SETTINGS_STEP(821ABD88, game::ShowGearBars(g))  // GearBars
SBX_CAR_SETTINGS_STEP(821ABF20, game::ShowGearMarks())  // GearBarsApplied

// SettingBars9 to 21 and SettingMarks9 to 21.
#define SBX_CAR_SETTINGS_BARS(bars, marks, page)                                                \
  SBX_CAR_SETTINGS_STEP(bars,                                                                   \
                        game::ShowSettingBars(g, game::SettingPageOf(page), game::BarKind::kBar)) \
  SBX_CAR_SETTINGS_STEP(marks,                                                                  \
                        game::ShowSettingBars(g, game::SettingPageOf(page), game::BarKind::kMark))

SBX_CAR_SETTINGS_BARS(821AC160, 821AC218, 9)
SBX_CAR_SETTINGS_BARS(821AC2D0, 821AC388, 10)
SBX_CAR_SETTINGS_BARS(821AC4B0, 821AC530, 11)
SBX_CAR_SETTINGS_BARS(821AC5B0, 821AC630, 12)
SBX_CAR_SETTINGS_BARS(821AC758, 821AC7D8, 13)
SBX_CAR_SETTINGS_BARS(821AC858, 821AC8D8, 14)
SBX_CAR_SETTINGS_BARS(821AC958, 821AC9D8, 15)
SBX_CAR_SETTINGS_BARS(821ACA58, 821ACAD8, 16)
SBX_CAR_SETTINGS_BARS(821ACC60, 821ACCC0, 17)
SBX_CAR_SETTINGS_BARS(821ACD20, 821ACD80, 18)
SBX_CAR_SETTINGS_BARS(821ACDE0, 821ACE40, 19)
SBX_CAR_SETTINGS_BARS(821ACEA0, 821ACF20, 20)
SBX_CAR_SETTINGS_BARS(821ACFA0, 821AD000, 21)

// GearAdjust and SettingAdjust9 to 21: 1 when a value or the apply choice changed.
extern "C" GUEST_FUNC(sub_821A7440) {
  SBX_CAR_SETTINGS_FALLBACK(sub_821A7440)
  ctx.r3.u64 = game::AdjustGear() ? 1 : 0;
}

#define SBX_CAR_SETTINGS_ADJUST(address, page)                                   \
  extern "C" GUEST_FUNC(sub_##address) {                                         \
    SBX_CAR_SETTINGS_FALLBACK(sub_##address)                                     \
    ctx.r3.u64 = game::AdjustSetting(game::SettingPageOf(page)) ? 1 : 0;         \
  }

SBX_CAR_SETTINGS_ADJUST(821A7790, 9)
SBX_CAR_SETTINGS_ADJUST(821A78F8, 10)
SBX_CAR_SETTINGS_ADJUST(821A7A60, 11)
SBX_CAR_SETTINGS_ADJUST(821A7BA0, 12)
SBX_CAR_SETTINGS_ADJUST(821A7CE0, 13)
SBX_CAR_SETTINGS_ADJUST(821A7E20, 14)
SBX_CAR_SETTINGS_ADJUST(821A7F60, 15)
SBX_CAR_SETTINGS_ADJUST(821A80A0, 16)
SBX_CAR_SETTINGS_ADJUST(821A81E0, 17)
SBX_CAR_SETTINGS_ADJUST(821A8328, 18)
SBX_CAR_SETTINGS_ADJUST(821A8470, 19)
SBX_CAR_SETTINGS_ADJUST(821A85B8, 20)
SBX_CAR_SETTINGS_ADJUST(821A86F8, 21)

// CarSettings::SetMark and SetMarkSingle: r3 the row, r4 the value, r5 and r6 the bounds.
extern "C" GUEST_FUNC(sub_821AB4F8) {
  SBX_CAR_SETTINGS_FALLBACK(sub_821AB4F8)
  game::SetMark(At<game::MovieNode>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.s32, 9);
}
extern "C" GUEST_FUNC(sub_821AB770) {
  SBX_CAR_SETTINGS_FALLBACK(sub_821AB770)
  game::SetMark(At<game::MovieNode>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.s32, 8);
}

// CarSettings::SetBar and SetBarPercent: the same arguments.
extern "C" GUEST_FUNC(sub_821AB5B0) {
  SBX_CAR_SETTINGS_FALLBACK(sub_821AB5B0)
  game::SetBar(g, At<game::MovieNode>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.s32);
}
extern "C" GUEST_FUNC(sub_821AB690) {
  SBX_CAR_SETTINGS_FALLBACK(sub_821AB690)
  game::SetBarPercent(g, At<game::MovieNode>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.s32);
}

// CourseRecord::Entry: r3 out, r4 the record, r5 the rank; returns r3.
extern "C" GUEST_FUNC(sub_821A93D8) {
  SBX_CAR_SETTINGS_FALLBACK(sub_821A93D8)
  const uint32_t out = ctx.r3.u32;
  ctx.r3.u64 = game::CourseRecordEntry(g, out, At<game::CourseRecord>(ctx.r4.u32), ctx.r5.u32);
}

// CarSettings::SetUpTestRun: r3 the course.
extern "C" GUEST_FUNC(sub_821AD230) {
  SBX_CAR_SETTINGS_FALLBACK(sub_821AD230)
  game::SetUpTestRun(g, ctx.r3.u32);
}

// CarSettings::RefitStandCar: r3 the pair.
extern "C" GUEST_FUNC(sub_821AD460) {
  SBX_CAR_SETTINGS_FALLBACK(sub_821AD460)
  game::RefitStandCar(g, ctx.r3.u32);
}

// CarSettings::Init and InitType5: r3 the screen.
extern "C" GUEST_FUNC(sub_821B54D8) {
  SBX_CAR_SETTINGS_FALLBACK(sub_821B54D8)
  game::CarSettingsInit(g, At<CarSettingsScreen>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_821B5D90) {
  SBX_CAR_SETTINGS_FALLBACK(sub_821B5D90)
  game::CarSettingsInitType5(g, At<CarSettingsScreen>(ctx.r3.u32));
}
