// The race's pause menu (PauseMenu, UI movie 4; --native_race_screens): a
// list of up to six items by the pause's kind, the HUD (game config), volume
// and controller adjustment pages, the confirm dialog and the answer the race
// HUD machine reads. The pages store into player 0's save options directly.

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/options_pages.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/vehicle.h"

#include <cmath>
#include <iterator>

SBX_SETTING_DECLARE(bool, native_race_screens);

namespace game {
namespace {

using guest::At;
using guest::Element;
using guest::Guest;

bool On() { return SBX_GET(native_race_screens); }

// [each] the object.
constexpr uint32_t kPauseMenu = 0x826C7F78;
constexpr uint32_t kPauseData = 0x826C7F7C;
constexpr uint32_t kPausePages = 0x826C7F80;
constexpr uint32_t kPauseList = 0x826C7F84;
// Each pause kind's item ids, six words (-1 ends them): 0 resume, 1 to 3 the
// pages, 4 to 10 end the race after the confirm dialog (docs/menus.md).
constexpr uint32_t kPauseItems = 0x8200C8A8;
constexpr uint32_t kItemsPerKind = 6;
constexpr uint32_t kPauseFinalizeError = 0x8200C98C;  // "error ... Pause::Finalize".

constexpr uint32_t kPauseMovie = 4;
constexpr uint32_t kItemString = 1990;  // + the item's id.
constexpr uint32_t kNumberString = 8;
constexpr int32_t kMaxVolume = 15;
constexpr int32_t kMaxAdjust = 10;
constexpr float kSliderScale = -22.0f;  // 0x8200A5CC

// Scenes of the movie.
constexpr int32_t kLiveScene = -1;
constexpr int32_t kItemScene = 7;
constexpr int32_t kHudScene = 8;
constexpr int32_t kVolumeScene = 9;
constexpr int32_t kAdjustScene = 10;

enum Page : int32_t {
  kMainPage = 0,
  kHudPage = 1,
  kVolumePage = 2,
  kAdjustPage = 3,
  kConfirmPage = 4,
  kAnswerPage = 5,
};
enum Step : int32_t {
  kRunTen = 0,
  kOpenMain = 1,
  kShowMain = 2,
  kBackToMain = 3,
  kMoveMain = 4,
  kCloseMain = 5,
  kOpenHud = 6,
  kShowHudRow = 7,
  kMoveHud = 8,
  kSetHud = 9,
  kCloseHud = 10,
  kOpenVolume = 11,
  kShowVolumeRow = 12,
  kMoveVolume = 13,
  kSetVolume = 14,
  kCloseVolume = 15,
  kOpenAdjust = 16,
  kShowAdjustRow = 17,
  kMoveAdjust = 18,
  kSetAdjust = 19,
  kCloseAdjust = 20,
};

// Each page's last row: OK or the defaults (PauseMenuData::choice).
constexpr uint32_t kHudLastRow = 4;
constexpr uint32_t kVolumeLastRow = 2;
constexpr uint32_t kAdjustLastRow = 3;

constexpr uint32_t kAcceptSound = 0;
constexpr uint32_t kBackSound = 2;
constexpr uint32_t kMoveSound = 4;
constexpr uint32_t kOpenSound = 6;

// The adjustment page's named animations: rows 0 to 3 (192 to 194, then 195 OK
// and 196 the defaults) and the arrows (148 up, 149 down).
constexpr int32_t kAdjustRowAnimation = 192;
constexpr int32_t kAdjustOkAnimation = 195;
constexpr int32_t kAdjustDefaultsAnimation = 196;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
PauseMenuData* Data() { return At<PauseMenuData>(Global(kPauseData)); }
ScreenPages* Pages() { return At<ScreenPages>(Global(kPausePages)); }
MenuList* List() { return At<MenuList>(Global(kPauseList)); }
uint32_t Movie() { return At<PauseMenu>(Global(kPauseMenu))->movie; }

int32_t ItemId(uint32_t kind, uint32_t index) {
  return *Element<i32_be>(kPauseItems, kind * kItemsPerKind + index);
}

MovieNode* FindNode(uint32_t movie, int32_t scene, int32_t index) {
  return UiMovieFindNode(MovieAt(movie), scene, index);
}
MovieGroup* Group(MovieNode* node) { return reinterpret_cast<MovieGroup*>(node); }
MovieGroup* FindGroup(uint32_t movie, int32_t scene, int32_t index) {
  return Group(FindNode(movie, scene, index));
}

int32_t Selection() { return int32_t(uint32_t(List()->selection)); }
int32_t PreviousSelection() { return int32_t(uint32_t(List()->previous_selection)); }
int32_t Moved() { return int32_t(uint32_t(List()->unknown_24[0])); }
int32_t Side() { return int32_t(uint32_t(List()->unknown_24[1])); }

void Go(int32_t page, int32_t step, int32_t after) { ScreenPagesGo(Pages(), page, step, after); }
void PlaySound(Guest& g, uint32_t sound) { g.Call(sub_82110318, sound); }  // MenuSound::Play
void SetSelection(Guest& g, uint32_t row) {
  g.Call(sub_822099C8, List(), row);  // MenuList::SetSelection
}

void SetVolumes(Guest& g, int32_t effects, int32_t music) {
  g.Call(sub_821B80C8, uint32_t(int8_t(effects)));  // SoundOptions::SetEffectsVolume
  g.Call(sub_821B8198, uint32_t(int8_t(music)));    // SoundOptions::SetMusicVolume
}

// The bound on each side, as the game compares (a NaN is kept).
float Clamp(float value, float low, float high) {
  if (value < low) {
    return low;
  }
  if (value > high) {
    return high;
  }
  return value;
}

// The adjustment row's named animation (the last row by the choice); -1 past it.
int32_t AdjustRowAnimation(int32_t row) {
  if (row < 0 || row > int32_t(kAdjustLastRow)) {
    return -1;
  }
  if (row == int32_t(kAdjustLastRow)) {
    return Data()->choice == 0 ? kAdjustOkAnimation : kAdjustDefaultsAnimation;
  }
  return kAdjustRowAnimation + row;
}

// A page's list: `count` rows, wrapping.
void InitList(Guest& g, uint32_t count, uint32_t frame_bytes) {
  InitScreenList(g, List(), count, count, 1, frame_bytes);
}

}  // namespace

// ---- Storing and loading the settings

void PauseMenuSaveOptions() {
  SaveOptions& options = SaveDataOf(0)->options;
  const PauseSettings& applied = Data()->applied;
  for (int i = 0; i < 4; i++) {
    options.unknown_0[i] = applied.hud[i];
  }
  options.music_volume = uint8_t(uint32_t(applied.volumes[0]));
  options.effects_volume = uint8_t(uint32_t(applied.volumes[1]));
  for (int i = 0; i < 3; i++) {
    options.unknown_36[i] = uint8_t(uint32_t(applied.adjust[i]));
  }
}

namespace {

// PauseMenu::SaveHudOptions: the edited HUD items.
void SaveHudOptions() {
  SaveOptions& options = SaveDataOf(0)->options;
  for (int i = 0; i < 4; i++) {
    options.unknown_0[i] = Data()->edited.hud[i];
  }
}

// PauseMenu::SaveVolumes: the edited volumes.
void SaveVolumes() {
  SaveOptions& options = SaveDataOf(0)->options;
  options.music_volume = uint8_t(uint32_t(Data()->edited.volumes[0]));
  options.effects_volume = uint8_t(uint32_t(Data()->edited.volumes[1]));
}

// PauseMenu::LoadData: the settings from the save (the defaults beside them)
// and, for the career's pause kinds, its figures.
void LoadData(Guest& g) {
  SaveOptions& options = SaveDataOf(0)->options;
  SaveData* save = SaveDataOf(0);
  PauseMenuData* data = Data();
  for (int i = 0; i < 4; i++) {
    data->applied.hud[i] = options.unknown_0[i];
  }
  for (int i = 0; i < 4; i++) {
    Data()->defaults.hud[i] = 1;
  }
  Data()->applied.volumes[0] = int8_t(options.music_volume);
  Data()->applied.volumes[1] = int8_t(options.effects_volume);
  Data()->defaults.volumes[0] = kMaxVolume;
  Data()->defaults.volumes[1] = kMaxVolume;
  for (int i = 0; i < 3; i++) {
    Data()->applied.adjust[i] = int8_t(options.unknown_36[i]);
  }
  for (int i = 0; i < 3; i++) {
    Data()->defaults.adjust[i] = 0;
  }
  const uint32_t kind = Data()->kind;
  if (kind != 0 && kind != 1 && kind != 2) {
    return;
  }
  // The game reads the streak from a copy of the stats on its stack.
  Vehicle* car = VehicleGet(0);
  Data()->money = save->unknown_6116;
  Data()->weekday = save->day % 7;
  Data()->day = save->day > 999 ? 999 : int32_t(save->day);
  const int16_t streak = int16_t(uint32_t(save->stats.win_streak));
  Data()->win_streak = streak < 0 ? 0 : streak > 999 ? 999 : streak;
  const float odometer = float(car->track_state.odometer) * 10.0f;
  Data()->odometer = base::TruncateToInt32(Clamp(odometer, 0.0f, 9999.0f));
  Data()->trip = base::TruncateToInt32(Clamp(float(car->track_state.trip), 0.0f, 999999.0f));
}

// ---- The main page's list

// The kind's items' texts; children past them or past six hidden.
void ShowItems(Guest& g) {
  const uint32_t movie = Movie();
  MovieGroup* group = FindGroup(movie, kItemScene, 0);
  for (int32_t i = 0; i < group->child_count; i++) {
    const int32_t id = ItemId(Data()->kind, uint32_t(i));
    const int32_t child = group->first_child + i;
    if (id != -1 && i < int32_t(kItemsPerKind)) {
      g.Call(sub_8211C3C8, movie, kItemScene, child, kItemString + id, 0u, 0u, 0u, 0u);  // UiMovie::SetText
    } else {
      FindNode(movie, kItemScene, child)->visible = 0;
    }
  }
}

// Enabled items yellow, the others white.
void ColorItems(Guest& g) {
  const uint32_t movie = Movie();
  MovieGroup* group = FindGroup(movie, kItemScene, 0);
  for (int32_t i = 0; i < group->child_count; i++) {
    const bool enabled = g.Call(sub_822099B8, List(), i) != 0;  // MenuList::IsEnabled
    MovieNode* node = FindNode(movie, kItemScene, group->first_child + i);
    node->red = enabled ? 205 : 255;
    FindNode(movie, kItemScene, group->first_child + i)->green = enabled ? 235 : 255;
    FindNode(movie, kItemScene, group->first_child + i)->blue = enabled ? 67 : 255;
  }
}

// The career panel: shown for kinds 0 to 2, its figures and labels, the weekday's picture.
void ShowPauseCareer(Guest& g) {
  const uint32_t movie = Movie();
  MovieNode* panel = FindNode(movie, kLiveScene, 0);
  const uint32_t kind = Data()->kind;
  panel->visible = kind == 0 || kind == 1 || kind == 2 ? 1 : 0;
  auto set_text = [&](int32_t child, uint32_t string, uint32_t value) {
    g.Call(sub_8211C3C8, movie, kLiveScene, child, string, value, 0u, 0u, 0u);  // UiMovie::SetText
  };
  set_text(28, kNumberString, uint32_t(Data()->win_streak));
  set_text(29, kNumberString, uint32_t(Data()->odometer));
  set_text(30, kNumberString, uint32_t(Data()->trip));
  g.Call(sub_8211C908, movie, kLiveScene, 21, uint32_t(Data()->money));  // UiMovie::SetNumberText
  set_text(26, kNumberString, uint32_t(Data()->day));
  set_text(31, 2010, 0);
  set_text(32, 2011, 0);
  set_text(33, 2012, 0);
  reinterpret_cast<MoviePicture*>(FindNode(movie, kLiveScene, 24))->texture_entry =
      uint32_t(Data()->weekday);
}

// The list: the kind's items up to the first -1 (at most six), the kept
// selection; with no_retire, item 4 grayed.
void SetUpMain(Guest& g) {
  PauseMenuData* data = Data();
  data->item_count = int32_t(kItemsPerKind);
  for (uint32_t i = 0; i < kItemsPerKind; i++) {
    if (ItemId(data->kind, i) == -1) {
      data->item_count = int32_t(i);
      break;
    }
  }
  InitScreenList(g, List(), uint32_t(Data()->item_count), uint32_t(Data()->item_count), 1, 144);
  SetSelection(g, uint32_t(Data()->main_selection));
  if (Data()->no_retire != 0) {
    for (int32_t i = 0; i < Data()->item_count; i++) {
      if (ItemId(Data()->kind, uint32_t(i)) == 4) {
        g.Call(sub_822099A8, List(), i, 0u);  // MenuList::SetEnabled
      }
    }
  }
  ShowItems(g);
  ShowPauseCareer(g);
}

// ---- The HUD page

// The edited HUD items and the last row's choice: each row's on and off
// buttons (pictures 0 and 1, the mark shown on the chosen one).
void ShowHudOptions() {
  const uint32_t movie = Movie();
  const PauseMenuData* data = Data();
  const uint32_t values[5] = {data->edited.hud[0], data->edited.hud[1], data->edited.hud[2],
                              data->edited.hud[3], data->choice};
  MovieGroup* rows = FindGroup(movie, kHudScene, 2);
  // The movie's group has a row for each value.
  for (int32_t i = 0; i < rows->child_count && i < int32_t(std::size(values)); i++) {
    MovieGroup* row = FindGroup(movie, kHudScene, rows->first_child + i);
    MovieGroup* on = FindGroup(movie, kHudScene, row->first_child);
    MoviePicture* on_button = reinterpret_cast<MoviePicture*>(Child(on, 0));
    MovieNode* on_mark = Child(on, 2);
    MovieGroup* off = FindGroup(movie, kHudScene, row->first_child + 1);
    MoviePicture* off_button = reinterpret_cast<MoviePicture*>(Child(off, 0));
    MovieNode* off_mark = Child(off, 2);
    const bool chosen = values[i] == 1;
    on_button->texture_entry = chosen ? 0 : 1;
    on_mark->visible = chosen ? 1 : 0;
    off_button->texture_entry = chosen ? 1 : 0;
    off_mark->visible = chosen ? 0 : 1;
  }
}

// Left (-1) sets the row's value to 1, right to 0. True when it changed.
bool ToggleHudOption() {
  const int32_t side = Side();
  const int32_t row = Selection();
  PauseMenuData* data = Data();
  u32_be* values[5] = {&data->edited.hud[0], &data->edited.hud[1], &data->edited.hud[2],
                       &data->edited.hud[3], &data->choice};
  if (row < 0 || row >= int32_t(std::size(values))) {
    return false;
  }
  u32_be& value = *values[row];
  if (side == -1 && value == 0) {
    value = 1;
  } else if (side == 1 && value == 1) {
    value = 0;
  } else {
    return false;
  }
  ShowHudOptions();
  return true;
}

// A row's arrow (the page's first group's first child) at `y`.
void SetArrow(int32_t scene, int32_t y) {
  Child(FindGroup(Movie(), scene, 0), 0)->y = float(double(y));
}

// The adjustment page's arrow is one group further down.
void SetAdjustArrow(int32_t y) {
  Child(Group(Child(FindGroup(Movie(), kAdjustScene, 0), 0)), 0)->y = float(double(y));
}

// The page's two buttons' labels (strings 4 and 7) on group 1's children 3 and 4.
void SetButtonLabels(Guest& g, int32_t scene) {
  const uint32_t movie = Movie();
  MovieGroup* buttons = FindGroup(movie, scene, 1);
  SetScreenNodeText(g, movie, Child(buttons, 3), 4);
  SetScreenNodeText(g, movie, Child(buttons, 4), 7);
}

// Five rows; the edits from the applied items, the choice OK.
void SetUpHud(Guest& g) {
  const uint32_t movie = Movie();
  InitList(g, 5, 144);
  PauseMenuData* data = Data();
  for (int i = 0; i < 4; i++) {
    data->edited.hud[i] = data->applied.hud[i];
  }
  Data()->choice = 1;
  RestoreScreenNode(g, Movie(), -1, kHudScene);
  MovieGroup* labels = FindGroup(movie, kHudScene, 0);
  for (uint32_t i = 0; i < 4; i++) {
    SetScreenNodeText(g, movie, Child(labels, i + 5), 2001 + i);
  }
  SetButtonLabels(g, kHudScene);
  MovieGroup* rows = FindGroup(movie, kHudScene, 2);
  for (int32_t i = 0; i < rows->child_count; i++) {
    MovieGroup* row = FindGroup(movie, kHudScene, rows->first_child + i);
    SetScreenNodeText(g, movie, Child(FindGroup(movie, kHudScene, row->first_child), 1), 0);
    SetScreenNodeText(g, movie, Child(FindGroup(movie, kHudScene, row->first_child + 1), 1), 1);
  }
  ShowHudOptions();
}

// ---- The volume page

// A volume's number and its mark (children 4 to 18, the one at the volume).
void ShowVolume(Guest& g, MovieGroup* group, int32_t volume) {
  SetScreenNodeText(g, Movie(), Child(group, 2), kNumberString, uint32_t(volume));
  for (int32_t i = 1; i <= kMaxVolume; i++) {
    Child(group, uint32_t(i + 3))->visible = i == volume ? 1 : 0;
  }
}

// The edits on the volume scene's nodes 5 (music) and 6 (effects): numbers,
// then bars.
void ShowVolumes(Guest& g) {
  const uint32_t movie = Movie();
  ShowVolume(g, FindGroup(movie, kVolumeScene, 5), Data()->edited.volumes[0]);
  ShowVolume(g, FindGroup(movie, kVolumeScene, 6), Data()->edited.volumes[1]);
}

void ShowPauseVolumeBars() {
  const uint32_t movie = Movie();
  ShowVolumeBar(FindGroup(movie, kVolumeScene, 5), Data()->edited.volumes[0]);
  ShowVolumeBar(FindGroup(movie, kVolumeScene, 6), Data()->edited.volumes[1]);
}

// Left (-1) or right (1) on the selected row: a volume stepped within 0 to 15
// (a step past a bound stores the bound and answers false), or the last
// row's choice. True when something changed.
bool StepVolume() {
  const int32_t side = Side();
  const uint32_t row = uint32_t(Selection());
  if (side != -1 && side != 1) {
    return false;
  }
  if (row < 2) {
    i32_be& volume = Data()->edited.volumes[row];
    volume = volume + side;
    if (side == -1 && volume < 0) {
      volume = 0;
      return false;
    }
    if (side == 1 && volume > kMaxVolume) {
      volume = kMaxVolume;
      return false;
    }
    return true;
  }
  if (row == kVolumeLastRow) {
    const uint32_t from = side == -1 ? 1 : 0;
    if (Data()->choice == from) {
      Data()->choice = 1 - from;
      return true;
    }
  }
  return false;
}

// Three rows; the edits from the applied volumes, the choice OK.
void SetUpVolume(Guest& g) {
  const uint32_t movie = Movie();
  InitList(g, 3, 128);
  PauseMenuData* data = Data();
  data->edited.volumes[0] = data->applied.volumes[0];
  data->edited.volumes[1] = data->applied.volumes[1];
  Data()->choice = 0;
  RestoreScreenNode(g, Movie(), -1, kVolumeScene);
  MovieGroup* labels = FindGroup(movie, kVolumeScene, 0);
  SetScreenNodeText(g, movie, Child(labels, 5), 2005);
  SetScreenNodeText(g, movie, Child(labels, 6), 2006);
  SetButtonLabels(g, kVolumeScene);
  ShowVolumes(g);
  ShowPauseVolumeBars();
}

// The volume row's loop animation: rows 1 and 2, the last row's 4 (defaults
// chosen) or 3.
int32_t VolumeRowAnimation(int32_t row) {
  if (row == int32_t(kVolumeLastRow)) {
    return Data()->choice == 1 ? 4 : 3;
  }
  return row + 1;
}

// ---- The adjustment page

// A slider: its number and its mark's x, 16 - (value + 10) x -22 truncated.
void ShowAdjustSlider(Guest& g, MovieGroup* group, int32_t value) {
  SetScreenNodeText(g, Movie(), Child(group, 0), kNumberString, uint32_t(value));
  const int32_t offset = base::TruncateToInt32(float(int64_t(value + 10)) * kSliderScale);
  Child(group, 2)->x = float(double(int32_t(16u - uint32_t(offset))));
}

// The edited adjustments on the adjustment scene's group 0, children 4 to 6:
// numbers and marks, or the marks alone.
void ShowAdjust(Guest& g) {
  const PauseMenuData* data = Data();
  const int32_t values[3] = {data->edited.adjust[0], data->edited.adjust[1], data->edited.adjust[2]};
  MovieGroup* group = FindGroup(Movie(), kAdjustScene, 0);
  for (uint32_t i = 0; i < 3; i++) {
    ShowAdjustSlider(g, Group(Child(group, i + 4)), values[i]);
  }
}

void ShowAdjustMarks() {
  const PauseMenuData* data = Data();
  const int32_t values[3] = {data->edited.adjust[0], data->edited.adjust[1], data->edited.adjust[2]};
  MovieGroup* group = FindGroup(Movie(), kAdjustScene, 0);
  for (uint32_t i = 0; i < 3; i++) {
    ShowSliderMark(Group(Child(group, i + 4)), values[i]);
  }
}

// Left (-1) or right (1): an adjustment stepped within -10 to 10 (no step past
// a bound), or the last row's choice. True when something changed.
bool StepAdjust() {
  const int32_t side = Side();
  const uint32_t row = uint32_t(Selection());
  if (side != -1 && side != 1) {
    return false;
  }
  if (row < 3) {
    i32_be& value = Data()->edited.adjust[row];
    if (side == -1 ? value <= -kMaxAdjust : value >= kMaxAdjust) {
      return false;
    }
    value = value + side;
    return true;
  }
  if (row == kAdjustLastRow) {
    const uint32_t from = side == -1 ? 1 : 0;
    if (Data()->choice == from) {
      Data()->choice = 1 - from;
      return true;
    }
  }
  return false;
}

// Four rows; the edits from the applied adjustments, the choice OK.
void SetUpAdjust(Guest& g) {
  const uint32_t movie = Movie();
  InitList(g, 4, 144);
  PauseMenuData* data = Data();
  for (int i = 0; i < 3; i++) {
    data->edited.adjust[i] = data->applied.adjust[i];
  }
  Data()->choice = 0;
  RestoreScreenNode(g, Movie(), -1, kAdjustScene);
  MovieGroup* labels = Group(Child(FindGroup(movie, kAdjustScene, 0), 0));
  for (uint32_t i = 0; i < 3; i++) {
    SetScreenNodeText(g, movie, Child(labels, i + 5), 2007 + i);
  }
  SetButtonLabels(g, kAdjustScene);
  ShowAdjust(g);
  ShowAdjustMarks();
}

// ---- Steps (the step's started word; true once it has ended)

// The selected row's animation played and looped.
void LoopSelectedRow(Guest& g, uint32_t movie) {
  PlayAnimation(g, movie, kItemScene, Selection() + 1, 1);
  LoopAnimation(g, movie, kItemScene, Selection() + 1);
}

// Back to the main page once the close animation ends (the step word cleared here).
bool BackToMainAtEnd(Guest& g, uint32_t movie) {
  if (RunScreenMovie(g, movie) == 0) {
    Go(kMainPage, kBackToMain, -1);
    Pages()->unknown_24 = 0;
  }
  return false;
}

bool RunTen(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    Data()->ticks = 0;
    *started = 1;
  }
  RunScreenMovie(g, movie);
  Data()->ticks = Data()->ticks + 1;
  return Data()->ticks >= 10;
}

bool OpenMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    PlayAnimation(g, movie, kLiveScene, 1);
    Data()->main_selection = 0;
    SetUpMain(g);
    *started = 1;
  }
  return RunScreenMovie(g, movie) == 0;
}

bool ShowMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    PlayAnimation(g, movie, kLiveScene, 0);
    LoopAnimation(g, movie, kLiveScene, 0);
    LoopSelectedRow(g, movie);
    ColorItems(g);
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

bool BackToMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    LoopSelectedRow(g, movie);
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

bool MoveMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    FinishAnimation(g, movie, kItemScene, PreviousSelection() + 1);
    LoopSelectedRow(g, movie);
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

bool CloseMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    FinishAnimation(g, movie, kItemScene, Selection() + 1);
    FinishAnimation(g, movie, kLiveScene, 0);
    PlayAnimation(g, movie, kLiveScene, 2);
    *started = 1;
  }
  return RunScreenMovie(g, movie) == 0;
}

// The selection kept, the row's loop finished, the page opened.
bool OpenHud(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection();
    Data()->main_selection = row;
    FinishAnimation(g, movie, kItemScene, row + 1);
    PlayAnimation(g, movie, kLiveScene, 3);
    SetUpHud(g);
    *started = 1;
  }
  return RunScreenMovie(g, movie) == 0;
}

// The HUD rows' loops: rows 4 to 7, the last row's 2 (OK) or 1. Closing the
// page reads the choice the other way round (2 when it is 0), as the game does.
int32_t HudRowAnimation(int32_t row) {
  if (row < int32_t(kHudLastRow)) {
    return row + 4;
  }
  return Data()->choice == 1 ? 2 : 1;
}
int32_t HudRowCloseAnimation(int32_t row) {
  if (row < int32_t(kHudLastRow)) {
    return row + 4;
  }
  return Data()->choice == 0 ? 2 : 1;
}

bool ShowHudRow(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const int32_t animation = HudRowAnimation(Selection());
    PlayAnimation(g, movie, kHudScene, animation);
    LoopAnimation(g, movie, kHudScene, animation);
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// The previous row's loop finished (leaving the last row puts the arrow at
// the row and the choice back to OK), the new row's looped, and the arrows'
// named animations (19 up, 20 down) between the item rows.
bool MoveHud(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection();
    const int32_t previous = PreviousSelection();
    if (previous < int32_t(kHudLastRow)) {
      FinishAnimation(g, movie, kHudScene, previous + 4);
    } else {
      FinishAnimation(g, movie, kHudScene, Data()->choice == 1 ? 1 : 2);
      if (row == 0) {
        SetArrow(kHudScene, 0);
      } else if (row == 3) {
        SetArrow(kHudScene, 120);
      }
      Data()->choice = 1;
    }
    const int32_t animation = row < int32_t(kHudLastRow) ? row + 4 : Data()->choice == 1 ? 1 : 2;
    PlayAnimation(g, movie, kHudScene, animation);
    LoopAnimation(g, movie, kHudScene, animation);
    UiMovieFinishNamed(g, MovieAt(movie), 20);
    UiMovieFinishNamed(g, MovieAt(movie), 19);
    if (previous != int32_t(kHudLastRow) && row != int32_t(kHudLastRow)) {
      const int32_t moved = Moved();
      if (moved == 1 || moved == -1) {
        g.Call(sub_8211DC88, movie, moved == 1 ? 20 : 19, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
      }
    }
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// The last row's choice swapped (the rows' values are shown by the toggle).
bool SetHud(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    if (Selection() == int32_t(kHudLastRow)) {
      const bool ok = Data()->choice == 1;
      FinishAnimation(g, movie, kHudScene, ok ? 2 : 1);
      PlayAnimation(g, movie, kHudScene, ok ? 1 : 2);
      LoopAnimation(g, movie, kHudScene, ok ? 1 : 2);
    }
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

bool CloseHud(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    FinishAnimation(g, movie, kHudScene, HudRowCloseAnimation(Selection()));
    PlayAnimation(g, movie, kLiveScene, 4);
    SetUpMain(g);
    *started = 1;
  }
  return BackToMainAtEnd(g, movie);
}

bool OpenVolume(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection();
    Data()->main_selection = row;
    FinishAnimation(g, movie, kItemScene, row + 1);
    SetUpVolume(g);
    PlayAnimation(g, movie, kLiveScene, 5);
    *started = 1;
  }
  return RunScreenMovie(g, movie) == 0;
}

bool ShowVolumeRow(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    PlayAnimation(g, movie, kVolumeScene, 1);
    LoopLastAnimation(g, movie);
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// As MoveHud: the arrows' named animations are 94 up and 95 down; leaving the
// last row puts the arrow at y 0 or 40 and the choice back to OK.
bool MoveVolume(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const int32_t previous = PreviousSelection();
    const int32_t row = Selection();
    if (uint32_t(previous) < 3) {
      if (previous == int32_t(kVolumeLastRow)) {
        FinishAnimation(g, movie, kVolumeScene, VolumeRowAnimation(previous));
        if (row == 0) {
          SetArrow(kVolumeScene, 0);
        } else if (row == 1) {
          SetArrow(kVolumeScene, 40);
        }
        Data()->choice = 0;
      } else {
        FinishAnimation(g, movie, kVolumeScene, previous + 1);
      }
    }
    if (uint32_t(row) < 3) {
      PlayAnimation(g, movie, kVolumeScene, VolumeRowAnimation(row));
      LoopLastAnimation(g, movie);
    }
    UiMovieFinishNamed(g, MovieAt(movie), 94);
    UiMovieFinishNamed(g, MovieAt(movie), 95);
    if (previous != int32_t(kVolumeLastRow) && row != int32_t(kVolumeLastRow)) {
      const int32_t moved = Moved();
      if (moved == 1 || moved == -1) {
        g.Call(sub_8211DC88, movie, moved == 1 ? 95 : 94, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
      }
    }
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// The last row's choice swapped, or the volumes' numbers and marks shown.
bool SetVolume(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    if (Selection() == int32_t(kVolumeLastRow)) {
      const bool defaults = Data()->choice == 1;
      FinishAnimation(g, movie, kVolumeScene, defaults ? 3 : 4);
      PlayAnimation(g, movie, kVolumeScene, defaults ? 4 : 3);
      LoopLastAnimation(g, movie);
    } else {
      MovieGroup* music = FindGroup(movie, kVolumeScene, 5);
      MovieGroup* effects = FindGroup(movie, kVolumeScene, 6);
      ShowVolume(g, music, Data()->edited.volumes[0]);
      ShowVolume(g, effects, Data()->edited.volumes[1]);
    }
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

bool CloseVolume(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection();
    if (uint32_t(row) < 3) {
      FinishAnimation(g, movie, kVolumeScene, VolumeRowAnimation(row));
    }
    PlayAnimation(g, movie, kLiveScene, 6);
    SetUpMain(g);
    *started = 1;
  }
  return BackToMainAtEnd(g, movie);
}

bool OpenAdjust(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection();
    Data()->main_selection = row;
    FinishAnimation(g, movie, kItemScene, row + 1);
    SetUpAdjust(g);
    PlayAnimation(g, movie, kLiveScene, 7);
    *started = 1;
  }
  return RunScreenMovie(g, movie) == 0;
}

void PlayNamedLooping(Guest& g, uint32_t movie, int32_t named) {
  g.Call(sub_8211DC88, movie, named, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
  LoopNamed(MovieAt(movie), named);
}

bool ShowAdjustRow(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    PlayNamedLooping(g, movie, kAdjustRowAnimation);
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// As MoveVolume with named animations: the rows' (192 on), the arrows' 148 up
// and 149 down; leaving the last row puts the arrow at y 0, 40 or 80.
bool MoveAdjust(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const int32_t previous = PreviousSelection();
    const int32_t row = Selection();
    if (previous == int32_t(kAdjustLastRow)) {
      UiMovieFinishNamed(g, MovieAt(movie), AdjustRowAnimation(previous));
      Data()->choice = 0;
      if (row == 0) {
        SetAdjustArrow(0);
      } else if (row == 2) {
        SetAdjustArrow(80);
      }
    } else if (uint32_t(previous) < kAdjustLastRow) {
      UiMovieFinishNamed(g, MovieAt(movie), AdjustRowAnimation(previous));
    }
    const int32_t animation = AdjustRowAnimation(row);
    if (animation != -1) {
      PlayNamedLooping(g, movie, animation);
    }
    UiMovieFinishNamed(g, MovieAt(movie), 148);
    UiMovieFinishNamed(g, MovieAt(movie), 149);
    if (row != int32_t(kAdjustLastRow) && previous != int32_t(kAdjustLastRow)) {
      const int32_t moved = Moved();
      if (moved == 1 || moved == -1) {
        g.Call(sub_8211DC88, movie, moved == 1 ? 149 : 148, 0u, 0u, 0u, 0u);  // UiMovie::PlayNamed
      }
    }
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// The last row's choice swapped, or the sliders shown.
bool SetAdjust(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    if (Selection() == int32_t(kAdjustLastRow)) {
      const bool ok = Data()->choice == 0;
      UiMovieFinishNamed(g, MovieAt(movie), ok ? kAdjustDefaultsAnimation : kAdjustOkAnimation);
      PlayNamedLooping(g, movie, ok ? kAdjustOkAnimation : kAdjustDefaultsAnimation);
    } else {
      ShowAdjust(g);
    }
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

bool CloseAdjust(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const int32_t animation = AdjustRowAnimation(Selection());
    if (animation != -1) {
      UiMovieFinishNamed(g, MovieAt(movie), animation);
    }
    PlayAnimation(g, movie, kLiveScene, 8);
    SetUpMain(g);
    *started = 1;
  }
  return BackToMainAtEnd(g, movie);
}

using StepFunction = bool (*)(Guest& g, u32_be* started);
constexpr StepFunction kSteps[] = {
    RunTen,      OpenMain,  ShowMain,   BackToMain,    MoveMain,      CloseMain,  OpenHud,
    ShowHudRow,  MoveHud,   SetHud,     CloseHud,      OpenVolume,    ShowVolumeRow,
    MoveVolume,  SetVolume, CloseVolume, OpenAdjust,   ShowAdjustRow, MoveAdjust, SetAdjust,
    CloseAdjust,
};
static_assert(std::size(kSteps) == kCloseAdjust + 1);

// ---- Pages (the answer the race HUD machine reads; 0 none)

// A move animates the rows; back or start resumes; accept runs the item.
uint32_t MainPage(Guest& g) {
  MenuListUpdate(g, List());
  if (Selection() != PreviousSelection()) {
    Go(kMainPage, kMoveMain, -1);
    PlaySound(g, kMoveSound);
  } else if (MenuListStartPressed(g, List()) || MenuListCancelled(g, List())) {
    Data()->answer_page = 1;
    Go(kAnswerPage, kCloseMain, -1);
    PlaySound(g, kBackSound);
    return 0;
  }
  if (!MenuListAccepted(g, List())) {
    return 0;
  }
  PlaySound(g, kAcceptSound);
  const uint32_t id = uint32_t(ItemId(Data()->kind, uint32_t(Selection())));
  // Items that end the race: the answer, then the confirm dialog's message.
  uint32_t answer = 0, message = 0;
  switch (id) {
    case 0:  // Resume.
      Data()->answer_page = 1;
      Go(kAnswerPage, kCloseMain, -1);
      return 0;
    case 1:
      Go(kHudPage, kOpenHud, kShowHudRow);
      return 0;
    case 2:
      Go(kVolumePage, kOpenVolume, kShowVolumeRow);
      return 0;
    case 3:
      Go(kAdjustPage, kOpenAdjust, kShowAdjustRow);
      return 0;
    case 4: {
      // Retire: 5 on a system link race not in its first stage type while
      // the link list isn't in use.
      guest::StackFrame frame(g.ctx, 208);
      RaceData* race = At<RaceData>(Global(kRaceDataPointer));
      Stage* stage = At<Stage>(frame.Local(80));
      StagesCopy(g, stage, &race->stages, -1);
      answer = 4;
      if (At<RaceData>(Global(kRaceDataPointer))->play_mode == RaceData::kPlaySystemLink &&
          stage->unknown_0 != 1 && At<SystemLinkMode>(kSystemLinkMode)->list_in_use == 0) {
        answer = 5;
      }
      message = 4;
      break;
    }
    case 5:
      answer = 2, message = 1;
      break;
    case 6:
      answer = 3, message = 3;
      break;
    case 7:
      answer = 6, message = 2;
      break;
    case 8:
      answer = 7, message = 2;
      break;
    case 9:
      answer = 9, message = 2;
      break;
    case 10:
      answer = 4, message = 5;
      break;
    default:
      Data()->answer_page = 0;
      return 0;
  }
  Data()->answer_page = answer;
  RaceDialogOpen(g, message, 0);
  Go(kConfirmPage, -1, -1);
  return 0;
}

// A move animates the rows; left and right toggle (stored at once); accept on
// the last row keeps the edits (OK) or takes the defaults, elsewhere moves to
// it; back drops the edits.
uint32_t HudPage(Guest& g) {
  constexpr uint32_t kStored = 8;  // The answer once something was stored.
  MenuListUpdate(g, List());
  if (Moved() != 0) {
    Go(kHudPage, kMoveHud, -1);
    PlaySound(g, kMoveSound);
    return 0;
  }
  if (ToggleHudOption()) {
    Go(kHudPage, kSetHud, -1);
    SaveHudOptions();
    PlaySound(g, kMoveSound);
    return kStored;
  }
  PauseMenuData* data = Data();
  if (MenuListAccepted(g, List())) {
    PlaySound(g, kAcceptSound);
    if (Selection() == int32_t(kHudLastRow) && Data()->choice == 1) {
      for (int i = 0; i < 4; i++) {
        data->applied.hud[i] = data->edited.hud[i];
      }
    } else if (Selection() == int32_t(kHudLastRow) && Data()->choice == 0) {
      for (int i = 0; i < 4; i++) {
        data->edited.hud[i] = data->defaults.hud[i];
      }
      ShowHudOptions();
      SaveHudOptions();
      return kStored;
    } else {
      SetSelection(g, kHudLastRow);
      Data()->choice = 1;
      Go(kHudPage, kMoveHud, -1);
      return 0;
    }
  } else if (MenuListCancelled(g, List())) {
    PlaySound(g, kBackSound);
    for (int i = 0; i < 4; i++) {
      data->edited.hud[i] = data->applied.hud[i];
    }
  } else {
    return 0;
  }
  ShowHudOptions();
  Go(-1, kRunTen, kCloseHud);
  PauseMenuSaveOptions();
  return kStored;
}

uint32_t VolumePage(Guest& g) {
  MenuListUpdate(g, List());
  if (Moved() != 0) {
    PlaySound(g, kMoveSound);
    Go(kVolumePage, kMoveVolume, -1);
    return 0;
  }
  PauseMenuData* data = Data();
  if (StepVolume()) {
    Go(kVolumePage, kSetVolume, -1);
    SaveVolumes();
    SetVolumes(g, Data()->edited.volumes[1], Data()->edited.volumes[0]);
    PlaySound(g, kMoveSound);
    return 0;
  }
  if (MenuListAccepted(g, List())) {
    if (Selection() == int32_t(kVolumeLastRow) && Data()->choice == 0) {
      data->applied.volumes[0] = data->edited.volumes[0];
      data->applied.volumes[1] = data->edited.volumes[1];
      ShowPauseVolumeBars();
      Go(-1, kRunTen, kCloseVolume);
      SetVolumes(g, Data()->applied.volumes[1], Data()->applied.volumes[0]);
    } else if (Selection() == int32_t(kVolumeLastRow) && Data()->choice == 1) {
      data->edited.volumes[0] = data->defaults.volumes[0];
      data->edited.volumes[1] = data->defaults.volumes[1];
      ShowVolumes(g);
      SetVolumes(g, Data()->edited.volumes[1], Data()->edited.volumes[0]);
    } else {
      SetSelection(g, kVolumeLastRow);
      Data()->choice = 0;
      Go(kVolumePage, kMoveVolume, -1);
    }
    PlaySound(g, kAcceptSound);
    return 0;
  }
  if (MenuListCancelled(g, List())) {
    data->edited.volumes[0] = data->applied.volumes[0];
    data->edited.volumes[1] = data->applied.volumes[1];
    ShowVolumes(g);
    Go(-1, kRunTen, kCloseVolume);
    SetVolumes(g, Data()->applied.volumes[1], Data()->applied.volumes[0]);
    PlaySound(g, kBackSound);
  }
  return 0;
}

uint32_t AdjustPage(Guest& g) {
  MenuListUpdate(g, List());
  if (Moved() != 0 || StepAdjust()) {
    Go(kAdjustPage, Moved() != 0 ? kMoveAdjust : kSetAdjust, -1);
    PlaySound(g, kMoveSound);
    return 0;
  }
  PauseMenuData* data = Data();
  if (MenuListAccepted(g, List())) {
    PlaySound(g, kAcceptSound);
    if (Selection() == int32_t(kAdjustLastRow) && Data()->choice == 0) {
      for (int i = 0; i < 3; i++) {
        data->applied.adjust[i] = data->edited.adjust[i];
      }
      ShowAdjustMarks();
      Go(-1, kRunTen, kCloseAdjust);
    } else if (Selection() == int32_t(kAdjustLastRow) && Data()->choice == 1) {
      for (int i = 0; i < 3; i++) {
        data->edited.adjust[i] = data->defaults.adjust[i];
      }
      ShowAdjust(g);
    } else {
      SetSelection(g, kAdjustLastRow);
      Data()->choice = 0;
      Go(kAdjustPage, kMoveAdjust, -1);
    }
  } else if (MenuListCancelled(g, List())) {
    PlaySound(g, kBackSound);
    for (int i = 0; i < 3; i++) {
      data->edited.adjust[i] = data->applied.adjust[i];
    }
    ShowAdjust(g);
    Go(-1, kRunTen, kCloseAdjust);
  }
  return 0;
}

// The confirm dialog; yes closes the menu, no goes back to the list.
uint32_t ConfirmPage(Guest& g) {
  const uint32_t answer = RaceDialogUpdate(g);
  if (answer == 1) {
    Go(kAnswerPage, kCloseMain, -1);
  } else if (answer == 2) {
    Go(kMainPage, -1, -1);
  }
  return 0;
}

uint32_t AnswerPage() { return Data()->answer_page; }

}  // namespace

// ---- The menu

void PauseMenuCreate(Guest& g) {
  constexpr uint32_t kMemCommit = 0x1000, kPageReadWrite = 4;
  auto alloc = [&](uint32_t bytes) {
    return g.Call(sub_82292DD8, 0u, bytes, kMemCommit, kPageReadWrite);  // VirtualAlloc
  };
  Global(kPauseMenu) = alloc(sizeof(PauseMenu));
  Global(kPauseData) = alloc(sizeof(PauseMenuData));
  Global(kPauseList) = alloc(sizeof(MenuList));
  if (MenuList* list = List()) {
    list->enabled = 0;
    list->unknown_60 = 0;
  }
  Global(kPausePages) = alloc(sizeof(ScreenPages));
  ScreenPagesInit(Pages(), 0);
}

void PauseMenuDestroy(Guest& g) {
  constexpr uint32_t kMemRelease = 0x8000;
  if (Global(kPauseMenu) == 0) {
    g.Call(sub_82293CB8, kPauseFinalizeError);  // OutputDebugStringA
    return;
  }
  g.Call(sub_82209958, Global(kPauseList));  // MenuList::Release
  for (const uint32_t global : {kPauseMenu, kPauseData, kPauseList, kPausePages}) {
    g.Call(sub_82292D70, uint32_t(Global(global)), 0u, kMemRelease);  // VirtualFree
    Global(global) = 0;
  }
}

void PauseMenuOpen(Guest& g, PauseMenu* menu, uint32_t kind, uint32_t no_retire) {
  Data()->kind = kind;
  Data()->no_retire = no_retire;
  menu->movie = ScreenMovieById(kPauseMovie);
  g.Call(sub_8211AD78, uint32_t(menu->movie));  // UiMovie::ResetPose
  LoadData(g);
  Go(kMainPage, kOpenMain, kShowMain);
  PlaySound(g, kOpenSound);
}

uint32_t PauseMenuUpdate(Guest& g) {
  switch (Pages()->page) {
    case kMainPage:
      return MainPage(g);
    case kHudPage:
      return HudPage(g);
    case kVolumePage:
      return VolumePage(g);
    case kAdjustPage:
      return AdjustPage(g);
    case kConfirmPage:
      return ConfirmPage(g);
    case kAnswerPage:
      return AnswerPage();
  }
  return 0;  // -1, or past the table (the game calls a word of its frame).
}

// The running step, or the movie; the confirm dialog over page 4.
void PauseMenuDraw(Guest& g, PauseMenu* menu) {
  ScreenPages* pages = Pages();
  const int32_t step = pages->pending;
  if (step == -1) {
    RunScreenMovie(g, menu->movie);
  } else if (step < 0) {
    ScreenPagesFinish(pages, true);
  } else if (step < int32_t(std::size(kSteps))) {
    const bool done = kSteps[step](g, &pages->unknown_24);
    ScreenPagesFinish(Pages(), done);
  }
  if (Pages()->page == kConfirmPage) {
    RaceDialogDraw(g);
  }
}

}  // namespace game

using guest::At;
using guest::Guest;

#define SBX_PAUSE_MENU_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                \
  if (!game::On()) {                  \
    __imp__##name(ctx, base);         \
    return;                           \
  }                                   \
  Guest g(ctx, base);

// The steps: r3 the step's started word; r3 = 1 once ended.
extern "C" REX_FUNC(sub_8220A378) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A378)
  ctx.r3.u64 = game::RunTen(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220CAC8) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220CAC8)
  ctx.r3.u64 = game::OpenMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220CB60) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220CB60)
  ctx.r3.u64 = game::ShowMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220A400) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A400)
  ctx.r3.u64 = game::BackToMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220A550) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A550)
  ctx.r3.u64 = game::MoveMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220A498) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A498)
  ctx.r3.u64 = game::CloseMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220CC28) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220CC28)
  ctx.r3.u64 = game::OpenHud(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220A600) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A600)
  ctx.r3.u64 = game::ShowHudRow(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220BAD0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220BAD0)
  ctx.r3.u64 = game::MoveHud(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220A6C8) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A6C8)
  ctx.r3.u64 = game::SetHud(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220CCE0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220CCE0)
  ctx.r3.u64 = game::CloseHud(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220D408) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220D408)
  ctx.r3.u64 = game::OpenVolume(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220A7C0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A7C0)
  ctx.r3.u64 = game::ShowVolumeRow(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220BC68) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220BC68)
  ctx.r3.u64 = game::MoveVolume(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220BE30) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220BE30)
  ctx.r3.u64 = game::SetVolume(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220CDD8) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220CDD8)
  ctx.r3.u64 = game::CloseVolume(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220D4C0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220D4C0)
  ctx.r3.u64 = game::OpenAdjust(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220A848) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A848)
  ctx.r3.u64 = game::ShowAdjustRow(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220BF30) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220BF30)
  ctx.r3.u64 = game::MoveAdjust(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220CEF0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220CEF0)
  ctx.r3.u64 = game::SetAdjust(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220CFE0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220CFE0)
  ctx.r3.u64 = game::CloseAdjust(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// The pages: r3 the answer (0 none).
extern "C" REX_FUNC(sub_8220B5D0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220B5D0)
  ctx.r3.u64 = game::MainPage(g);
}

extern "C" REX_FUNC(sub_8220B8D0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220B8D0)
  ctx.r3.u64 = game::HudPage(g);
}

extern "C" REX_FUNC(sub_8220C6C0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220C6C0)
  ctx.r3.u64 = game::VolumePage(g);
}

extern "C" REX_FUNC(sub_8220C910) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220C910)
  ctx.r3.u64 = game::AdjustPage(g);
}

extern "C" REX_FUNC(sub_8220A310) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A310)
  ctx.r3.u64 = game::ConfirmPage(g);
}

extern "C" REX_FUNC(sub_8220A368) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A368)
  ctx.r3.u64 = game::AnswerPage();
}

// The menu: Create, Destroy, Open (r3 the menu, r4 the kind, r5 item 4
// grayed), Update (r3 the answer), Draw (r3 the menu).
extern "C" REX_FUNC(sub_8220B520) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220B520)
  game::PauseMenuCreate(g);
}

extern "C" REX_FUNC(sub_8220A260) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A260)
  game::PauseMenuDestroy(g);
}

extern "C" REX_FUNC(sub_8220D7C0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220D7C0)
  game::PauseMenuOpen(g, At<game::PauseMenu>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

extern "C" REX_FUNC(sub_8220D370) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220D370)
  ctx.r3.u64 = game::PauseMenuUpdate(g);
}

extern "C" REX_FUNC(sub_8220D848) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220D848)
  game::PauseMenuDraw(g, At<game::PauseMenu>(ctx.r3.u32));
}

// Storing and loading: no arguments. Close (r3 unused) stores everything.
extern "C" REX_FUNC(sub_8220B3D8) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220B3D8)
  game::PauseMenuSaveOptions();
}

extern "C" REX_FUNC(sub_8220B5C8) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220B5C8)
  game::PauseMenuSaveOptions();
}

extern "C" REX_FUNC(sub_8220B478) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220B478)
  game::SaveHudOptions();
}

extern "C" REX_FUNC(sub_8220B4D8) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220B4D8)
  game::SaveVolumes();
}

extern "C" REX_FUNC(sub_8220D578) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220D578)
  game::LoadData(g);
}

// The pages' helpers: no arguments unless noted.
extern "C" REX_FUNC(sub_8220A8D0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A8D0)
  game::ShowItems(g);
}

extern "C" REX_FUNC(sub_8220C438) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220C438)
  game::ColorItems(g);
}

extern "C" REX_FUNC(sub_8220B1B0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220B1B0)
  game::ShowPauseCareer(g);
}

extern "C" REX_FUNC(sub_8220C150) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220C150)
  game::SetUpMain(g);
}

extern "C" REX_FUNC(sub_8220A9F8) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A9F8)
  game::ShowHudOptions();
}

extern "C" REX_FUNC(sub_8220AB38) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220AB38)
  ctx.r3.u64 = game::ToggleHudOption() ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220C268) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220C268)
  game::SetUpHud(g);
}

extern "C" REX_FUNC(sub_8220D0F8) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220D0F8)
  game::SetUpVolume(g);
}

extern "C" REX_FUNC(sub_8220D238) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220D238)
  game::SetUpAdjust(g);
}

extern "C" REX_FUNC(sub_8220AE50) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220AE50)
  game::ShowVolumes(g);
}

extern "C" REX_FUNC(sub_8220C548) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220C548)
  game::ShowPauseVolumeBars();
}

extern "C" REX_FUNC(sub_8220AC68) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220AC68)
  ctx.r3.u64 = game::StepVolume() ? 1 : 0;
}

extern "C" REX_FUNC(sub_8220C5C0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220C5C0)
  game::ShowAdjust(g);
}

extern "C" REX_FUNC(sub_8220C640) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220C640)
  game::ShowAdjustMarks();
}

extern "C" REX_FUNC(sub_8220AFE0) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220AFE0)
  ctx.r3.u64 = game::StepAdjust() ? 1 : 0;
}

// r3 the arrow's y.
extern "C" REX_FUNC(sub_8220A990) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220A990)
  game::SetArrow(game::kHudScene, ctx.r3.s32);
}

extern "C" REX_FUNC(sub_8220AC00) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220AC00)
  game::SetArrow(game::kVolumeScene, ctx.r3.s32);
}

extern "C" REX_FUNC(sub_8220AF70) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220AF70)
  game::SetAdjustArrow(ctx.r3.s32);
}

// r3 the group child (-1 none), r4 the node.
extern "C" REX_FUNC(sub_8220B308) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220B308)
  game::RestoreScreenNode(g, game::Movie(), ctx.r3.s32, ctx.r4.s32);
}

// r3 the volume's group, r4 the volume; r3 the slider's group, r4 its value.
extern "C" REX_FUNC(sub_8220ADD8) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220ADD8)
  game::ShowVolume(g, At<game::MovieGroup>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" REX_FUNC(sub_8220AEC8) {
  SBX_PAUSE_MENU_FALLBACK(sub_8220AEC8)
  game::ShowAdjustSlider(g, At<game::MovieGroup>(ctx.r3.u32), ctx.r4.s32);
}
