// The options screen's pages: the categories, the HUD, sound, sliders,
// buttons and analog pages (and their two-player forms), their steps, and
// the controller options' pages (--native_front_end, defined in
// title_screen.cpp). The machine's handlers are in options_screen.cpp.

#include "game/options_pages.h"

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/options_load_save.h"
#include "game/race_screens.h"
#include "game/save_data.h"
#include "game/sound_layer.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"

#include <array>
#include <cstddef>
#include <cstring>
#include <initializer_list>

SBX_SETTING_DECLARE(bool, native_front_end);

namespace {

using game::MenuCursor;
using game::MovieGroup;
using game::MovieNode;
using game::MoviePicture;
using game::OptionsScreen;
using game::ScreenPages;
using game::UiMovie;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

bool On() { return SBX_GET(native_front_end); }

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
OptionsScreen* Options() { return At<OptionsScreen>(Global(game::kOptionsScreen)); }
// The settings the controller options edit (the options screen's, set when
// their pages are set up).
OptionsScreen* ControllerSettings() { return At<OptionsScreen>(Global(game::kControllerSettings)); }
MenuCursor* Cursor() { return At<MenuCursor>(Global(game::kOptionsCursor)); }
MenuCursor* ControllerCursor() { return At<MenuCursor>(Global(game::kControllerCursor)); }
ScreenPages* Pages() { return At<ScreenPages>(Global(game::kOptionsPages)); }
UiMovie* Movie() { return game::FindMovie(game::kOptionsMovie); }

MovieGroup* AsGroup(MovieNode* node) { return reinterpret_cast<MovieGroup*>(node); }
MoviePicture* AsPicture(MovieNode* node) { return reinterpret_cast<MoviePicture*>(node); }
// UiMovie::FindNode, as a group.
MovieGroup* Group(UiMovie* movie, int32_t scene, int32_t child) {
  return AsGroup(game::UiMovieFindNode(movie, scene, child));
}
MovieGroup* ChildGroup(MovieGroup* group, uint32_t index) {
  return AsGroup(game::Child(group, index));
}

// UiMovie::SetNodeText (sub_8211C9B0) with one argument.
void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string, uint32_t value = 0) {
  g.Call(sub_8211C9B0, movie, node, string, value);
}
constexpr uint32_t kNumberString = 8;  // A number.

// A row's arrow: its first child's y.
void SetArrowY(MovieGroup* group, int32_t y) { game::Child(group, 0)->y = float(y); }

// Where a slider's bar or mark sits: -10 to 10 across 440 pixels.
float SliderX(int32_t value) {
  constexpr float kStep = -22.0f;  // .rdata 0x8200A5CC
  const int32_t offset = int32_t(float(value + 10) * kStep);
  return float(16 - offset);
}

}  // namespace

// ---- The pages' movie pieces

namespace game {

void CopyBlock(Guest& g, const void* to, const void* from, uint32_t bytes) {
  g.Call(sub_8258CB90, guest::AddressOf(to), guest::AddressOf(from), bytes);
}

// Options::SetCategoryArrow, SetHudArrow and SetSoundArrow: the arrow of
// node (-1, 21), (5, 0) and (6, 0).
void SetCategoryArrow(int32_t y) { SetArrowY(Group(Movie(), -1, 21), y); }
void SetHudArrow(int32_t y) { SetArrowY(Group(Movie(), 5, 0), y); }
void SetSoundArrow(int32_t y) { SetArrowY(Group(Movie(), 6, 0), y); }

// Options::SetSlidersArrow and SetSlidersArrow2P: node (7, 0)'s or (8, 2)'s
// first child's arrow.
void SetSlidersArrow(int32_t y) { SetArrowY(ChildGroup(Group(Movie(), 7, 0), 0), y); }
void SetSlidersArrow2P(int32_t y) { SetArrowY(ChildGroup(Group(Movie(), 8, 2), 0), y); }

// Options::ShowVolumeBar: bars 1 to 15 (children 22 to 36) shown up to the
// level.
void ShowVolumeBar(MovieGroup* group, int32_t level) {
  for (int32_t i = 1; i <= 15; i++) {
    Child(group, uint32_t(i + 21))->visible = i <= level ? 1 : 0;
  }
}

// Options::ShowVolumeNumber: the level's number and its mark (children 4 to
// 18, one shown).
void ShowVolumeNumber(Guest& g, MovieGroup* group, int32_t level) {
  UiMovie* movie = Movie();
  SetNodeText(g, movie, Child(group, 2), kNumberString, uint32_t(level));
  for (int32_t i = 1; i <= 15; i++) {
    Child(group, uint32_t(i + 3))->visible = i == level ? 1 : 0;
  }
}

// Options::ShowVolumeNumbers and ShowVolumeBars: the music's and effects'
// edits on nodes (6, 6) and (6, 7).
void ShowVolumeNumbers(Guest& g) {
  UiMovie* movie = Movie();
  ShowVolumeNumber(g, Group(movie, 6, 6), Options()->music_volume);
  ShowVolumeNumber(g, Group(movie, 6, 7), Options()->effects_volume);
}
void ShowVolumeBars() {
  UiMovie* movie = Movie();
  ShowVolumeBar(Group(movie, 6, 6), Options()->music_volume);
  ShowVolumeBar(Group(movie, 6, 7), Options()->effects_volume);
}

// Options::ShowMusicName: the sound page's track (string 502 on).
void ShowMusicName(Guest& g, int32_t track) {
  SetSceneText(g, Movie(), 6, 8, uint32_t(track + 502));
}

// Options::ShowSlider: a slider's number and its bar.
void ShowSlider(Guest& g, MovieGroup* group, int32_t value) {
  UiMovie* movie = Movie();
  SetNodeText(g, movie, Child(group, 0), kNumberString, uint32_t(value));
  Child(group, 2)->x = SliderX(value);
}

// Options::ShowSliderMark: where the slider was.
void ShowSliderMark(MovieGroup* group, int32_t value) { Child(group, 3)->x = SliderX(value); }

}  // namespace game

namespace {

// The three sliders under a node's children 4 to 6.
void ShowSliderSet(Guest& g, MovieGroup* node, const i32_be (&values)[3]) {
  const int32_t copy[3] = {values[0], values[1], values[2]};
  for (uint32_t i = 0; i < 3; i++) {
    game::ShowSlider(g, ChildGroup(node, i + 4), copy[i]);
  }
}
void ShowSliderMarkSet(MovieGroup* node, const i32_be (&values)[3]) {
  const int32_t copy[3] = {values[0], values[1], values[2]};
  for (uint32_t i = 0; i < 3; i++) {
    game::ShowSliderMark(ChildGroup(node, i + 4), copy[i]);
  }
}

// A picture of a set shown, the others hidden: nodes (scene, 6 + i).
void ShowOnePicture(int32_t scene, int32_t count, int32_t shown) {
  UiMovie* movie = Movie();
  for (int32_t i = 0; i < count; i++) {
    game::UiMovieFindNode(movie, scene, i + 6)->visible = shown == i ? 1 : 0;
  }
}

// The buttons in the list's order (the save's 7th and 10th swapped).
constexpr size_t kButtons = 13;
constexpr uint8_t kButtonListOrder[kButtons] = {0, 1, 2, 3, 4, 5, 6, 10, 8, 9, 7, 11, 12};
std::array<int32_t, kButtons> ButtonsInListOrder(const i32_be (&buttons)[kButtons]) {
  std::array<int32_t, kButtons> list;
  for (size_t i = 0; i < kButtons; i++) {
    list[i] = buttons[kButtonListOrder[i]];
  }
  return list;
}
// The analog inputs in the list's order (the 5th and 6th swapped).
constexpr size_t kAnalogs = 7;
constexpr uint8_t kAnalogListOrder[kAnalogs] = {0, 1, 2, 3, 5, 4, 6};

// Options::IsButtonTaken and ControllerOptions::IsButtonTaken: another row
// of the list holds row `row`'s button.
bool ButtonTaken(const i32_be (&buttons)[kButtons], int32_t row) {
  const std::array<int32_t, kButtons> list = ButtonsInListOrder(buttons);
  for (int32_t i = 0; i < int32_t(kButtons); i++) {
    if (i != row && list[i] == list[size_t(row)]) {
      return true;
    }
  }
  return false;
}

// The button list: each row's name (strings from `first_string`) and its
// button's picture, under node (scene, child)'s children 1 to 13.
void ShowButtonList(Guest& g, int32_t scene, int32_t child, const i32_be (&buttons)[kButtons]) {
  constexpr uint32_t kFirstString = 348;
  UiMovie* movie = Movie();
  MovieGroup* list = Group(movie, scene, child);
  const std::array<int32_t, kButtons> pictures = ButtonsInListOrder(buttons);
  for (uint32_t i = 0; i < kButtons; i++) {
    MovieGroup* row = ChildGroup(list, i + 1);
    SetNodeText(g, movie, game::Child(row, 0), kFirstString + i);
    AsPicture(game::Child(row, 1))->texture_entry = uint32_t(pictures[i]);
  }
}

// The analog list: as the button list, with its own names.
void ShowAnalogList(Guest& g, int32_t scene, int32_t child, const i32_be (&analog)[kAnalogs]) {
  static constexpr uint32_t kStrings[kAnalogs] = {351, 352, 353, 354, 355, 356, 360};
  UiMovie* movie = Movie();
  MovieGroup* list = Group(movie, scene, child);
  int32_t pictures[kAnalogs];
  for (size_t i = 0; i < kAnalogs; i++) {
    pictures[i] = analog[kAnalogListOrder[i]];
  }
  for (uint32_t i = 0; i < kAnalogs; i++) {
    MovieGroup* row = ChildGroup(list, i + 1);
    SetNodeText(g, movie, game::Child(row, 0), kStrings[i]);
    AsPicture(game::Child(row, 1))->texture_entry = uint32_t(pictures[i]);
  }
}

// The clash marks: row i's named animation `first + 4 i`, or the next one
// when its button or input is taken twice, played to its end.
template <typename Taken>
void ShowClashes(Guest& g, uint32_t first, int32_t rows, Taken taken) {
  UiMovie* movie = Movie();
  for (int32_t i = 0; i < rows; i++) {
    const int32_t named = int32_t(first + 4 * uint32_t(i)) + (taken(i) ? 1 : 0);
    game::PlayNamed(g, movie, named, 1);
    game::FinishNamed(g, movie, named);
  }
}

}  // namespace

namespace game {

bool IsButtonTaken(int32_t row) { return ButtonTaken(Options()->buttons, row); }
bool IsControllerButtonTaken(int32_t row) {
  return ButtonTaken(ControllerSettings()->buttons_2p, row);
}

void ShowSliderNumbers(Guest& g) { ShowSliderSet(g, Group(Movie(), 7, 0), Options()->sliders); }
void ShowSliderMarks() { ShowSliderMarkSet(Group(Movie(), 7, 0), Options()->sliders); }
void ShowSliderNumbers2P(Guest& g) { ShowSliderSet(g, Group(Movie(), 8, 2), Options()->sliders); }
void ShowSliderMarks2P() { ShowSliderMarkSet(Group(Movie(), 8, 2), Options()->sliders); }
void ShowControllerSliders(Guest& g) {
  ShowSliderSet(g, Group(Movie(), 8, 5), ControllerSettings()->sliders_2p);
}
void ShowControllerSliderMarks() {
  ShowSliderMarkSet(Group(Movie(), 8, 5), ControllerSettings()->sliders_2p);
}

void ShowButtonPicture(int32_t index) { ShowOnePicture(9, 17, index); }
void ShowAnalogPicture(int32_t index) { ShowOnePicture(11, 11, index); }

void ShowButtonList(Guest& g) { ::ShowButtonList(g, 9, 5, Options()->buttons); }
void ShowButtonList2P(Guest& g) { ::ShowButtonList(g, 10, 2, Options()->buttons); }
void ShowControllerButtonList(Guest& g) {
  ::ShowButtonList(g, 10, 5, ControllerSettings()->buttons_2p);
}
void ShowAnalogList(Guest& g) { ::ShowAnalogList(g, 11, 5, Options()->analog); }
void ShowAnalogList2P(Guest& g) { ::ShowAnalogList(g, 12, 2, Options()->analog); }
void ShowControllerAnalogList(Guest& g) {
  ::ShowAnalogList(g, 12, 5, ControllerSettings()->analog_2p);
}

void ShowButtonClashes(Guest& g) { ShowClashes(g, 357, kButtons, IsButtonTaken); }
void ShowButtonClashes2P(Guest& g) { ShowClashes(g, 460, kButtons, IsButtonTaken); }
void ShowControllerButtonClashes(Guest& g) {
  ShowClashes(g, 531, kButtons, IsControllerButtonTaken);
}
void ShowAnalogClashes(Guest& g) { ShowClashes(g, 608, kAnalogs, IsAnalogTaken); }
void ShowAnalogClashes2P(Guest& g) { ShowClashes(g, 699, kAnalogs, IsAnalogTaken); }
void ShowControllerAnalogClashes(Guest& g) {
  ShowClashes(g, 770, kAnalogs, IsControllerAnalogTaken);
}

// Options::ResetNode: node (scene, child) (scene -1: a top child) in the live
// and saved trees put back to the file's pose.
void ResetNode(int32_t scene, int32_t child) {
  UiMovie* movie = Movie();
  auto find = [&](MovieGroup* tree) {
    return scene != -1 ? ChildGroup(ChildGroup(tree, uint32_t(scene)), uint32_t(child))
                       : ChildGroup(tree, uint32_t(child));
  };
  MovieGroup* file = find(movie->file);
  MovieGroup* live = find(movie->live);
  MovieGroup* saved = find(movie->saved);
  RestorePose(live, file, nullptr, nullptr);
  RestorePose(saved, file, nullptr, nullptr);
}

// Options::ShowPrompts: the three button prompts (node (1, i)), each shown
// with its two pictures, or hidden when either is -1.
void ShowPrompts(const int32_t (&first)[3], const int32_t (&second)[3]) {
  UiMovie* movie = Movie();
  for (int32_t i = 0; i < 3; i++) {
    MovieGroup* prompt = Group(movie, 1, i);
    MovieNode* a = UiMovieFindNode(movie, 1, prompt->first_child);
    MovieNode* b = UiMovieFindNode(movie, 1, prompt->first_child + 1);
    if (first[i] != -1 && second[i] != -1) {
      prompt->node.visible = 1;
      AsPicture(a)->texture_entry = uint32_t(first[i]);
      AsPicture(b)->texture_entry = uint32_t(second[i]);
    } else {
      prompt->node.visible = 0;
    }
  }
}

// Options::ShowHudValues: each HUD row's on and off pictures (node (5, 2)'s
// rows; the last is OK or Default).
void ShowHudValues() {
  UiMovie* movie = Movie();
  OptionsScreen* options = Options();
  const int32_t values[5] = {options->hud[0], options->hud[1], options->hud[2], options->hud[3],
                             int32_t(options->bottom_column)};
  MovieGroup* rows = Group(movie, 5, 2);
  for (int32_t i = 0; i < rows->child_count; i++) {
    MovieGroup* row = Group(movie, 5, rows->first_child + i);
    MovieGroup* on = Group(movie, 5, row->first_child);
    MovieNode* on_picture = Child(on, 0);
    MovieNode* on_mark = Child(on, 2);
    MovieGroup* off = Group(movie, 5, row->first_child + 1);
    MovieNode* off_picture = Child(off, 0);
    MovieNode* off_mark = Child(off, 2);
    // The rows are five (a value past them reads as off).
    const bool set = i < 5 && values[i] == 1;
    AsPicture(on_picture)->texture_entry = set ? 0 : 1;
    on_mark->visible = set ? 1 : 0;
    AsPicture(off_picture)->texture_entry = set ? 1 : 0;
    off_mark->visible = set ? 0 : 1;
  }
}

// Options::StepHud: left turns the row's value on, right off. True when it
// changed.
bool StepHud() {
  const MenuCursor* cursor = Cursor();
  OptionsScreen* options = Options();
  i32_be* values[5] = {&options->hud[0], &options->hud[1], &options->hud[2], &options->hud[3],
                       reinterpret_cast<i32_be*>(&options->bottom_column)};
  const int32_t side = cursor->side;
  i32_be* value = values[size_t(int32_t(cursor->row))];
  if (side == -1) {
    if (*value != 0) {
      return false;
    }
    *value = 1;
  } else if (side == 1) {
    if (*value != 1) {
      return false;
    }
    *value = 0;
  } else {
    return false;
  }
  ShowHudValues();
  return true;
}

}  // namespace game

// ---- Update's steps

namespace {

using game::kNoPage;

using game::PlayAnimation;

// The UI movie calls the steps make (all through the guest: UiMovie::Loop,
// Finish, ClearText and ScrollText have no plain functions declared).
void Loop(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  g.Call(sub_8211DF98, movie, scene, animation);  // UiMovie::Loop
}
void PlayLooped(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  PlayAnimation(g, movie, scene, animation);
  Loop(g, movie, scene, animation);
}
void Finish(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  g.Call(sub_8211DFF8, movie, scene, animation);  // UiMovie::Finish
}
void PlayNamedLooped(Guest& g, UiMovie* movie, int32_t named) {
  game::PlayNamed(g, movie, named);
  game::LoopNamed(movie, named);
}
// A named animation played to its end at once.
void PlayNamedToEnd(Guest& g, UiMovie* movie, int32_t named) {
  game::PlayNamed(g, movie, named, 1);
  game::FinishNamed(g, movie, named);
}
void ClearText(Guest& g, UiMovie* movie, int32_t scene, uint32_t child) {
  g.Call(sub_8211C640, movie, scene, child);  // UiMovie::ClearText
}
uint32_t Run(Guest& g, UiMovie* movie) { return game::RunMovie(g, movie); }

using game::FadesDone;

// Back to the categories (step 5, then page 0) once the movie's animations
// have run, as the close steps end.
bool BackToCategories(Guest& g, UiMovie* movie) {
  if (Run(g, movie) == 0) {
    game::StartTransition(Pages(), game::kOptionsStepReturn, kNoPage, game::kOptionsPageCategories);
    Pages()->unknown_24 = 0;
  }
  return false;
}

// The close steps' first pass: the row's highlight `finish` ended, the
// page's texts cleared, its close animation played and the categories set up.
template <typename FinishRow>
void ClosePage(Guest& g, UiMovie* movie, u32_be* started, int32_t close_animation,
               FinishRow finish_row) {
  if (*started != 0) {
    return;
  }
  finish_row();
  ClearText(g, movie, 2, 0);
  PlayAnimation(g, movie, -1, close_animation);
  game::SetUpCategoryPage(g);
  *started = 1;
}

// The row's HUD and sound page highlights (the last row: OK or Default).
int32_t HudRowAnimation(int32_t row) {
  if (row < 4) {
    return row + 4;
  }
  return Options()->bottom_column != 0 ? 1 : 2;
}

}  // namespace

namespace game {

// Options::SetUpCategoryPage: the category list for the screen's context
// (row `context` of the table at .rdata 0x8200A498: up to 7 categories, -1
// ends it), its cursor on the category last open, its names, the category's
// help text and the prompts.
void SetUpCategoryPage(Guest& g) {
  constexpr uint32_t kCategories = 0x8200A498;
  constexpr uint32_t kRow = 7;
  UiMovie* movie = Movie();
  auto category = [](uint32_t index) { return int32_t(*guest::Element<i32_be>(kCategories, index)); };
  const uint32_t row_start = uint32_t(Options()->context) * kRow;
  int32_t count = 0;
  while (count < int32_t(kRow) && category(row_start + uint32_t(count)) != -1) {
    count++;
  }
  MenuCursor* cursor = Cursor();
  const uint32_t open = Options()->category;
  cursor->first_row = 0;
  cursor->last_row = count - 1;
  cursor->wraps = 1;
  cursor->moved = 0;
  cursor->unknown_44 = 0;
  cursor->unknown_56 = 0;
  cursor->row = int32_t(open);
  cursor->previous_row = int32_t(open);
  cursor->unknown_60 = 8;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
  auto current = [&] { return category(uint32_t(Options()->context) * kRow + uint32_t(int32_t(Cursor()->row))); };
  AsPicture(UiMovieFindNode(movie, -1, 28))->texture_entry = uint32_t(current());
  AsPicture(UiMovieFindNode(movie, -1, 29))->texture_entry = uint32_t(current());
  for (int32_t i = 0; i < int32_t(kRow); i++) {
    const int32_t name = category(uint32_t(Options()->context) * kRow + uint32_t(i));
    if (name == -1) {
      break;
    }
    SetSceneText(g, movie, 21, uint32_t(i + 5), uint32_t(name + 174));
  }
  SetSceneText(g, movie, 2, 0, uint32_t(current() + 983));
  g.Call(sub_8211C740, movie, 2, 0u, 1u);  // UiMovie::ScrollText
  ShowPrompts({0, 1, -1}, {0, 1, -1});
}

// Step 0, Options::Wait: ten passes of the movie.
bool OptionsWait(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    Options()->wait_ticks = 0;
    *started = 1;
  }
  Run(g, movie);
  Options()->wait_ticks = Options()->wait_ticks + 1;
  return Options()->wait_ticks >= 10;
}

// Step 3, Options::FadeIn: the movie's opening, the fade in and the
// categories; done once both have ended.
bool OptionsFadeIn(Guest& g, u32_be* started) {
  constexpr uint32_t kFadePasses = 0x82001BE4;  // .rdata
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayAnimation(g, movie, -1, 1);
    PlayAnimation(g, movie, -1, 0);
    Loop(g, movie, -1, 0);
    ScreenFadesFadeIn(*At<i32_be>(kFadePasses), 0, 0, 0, 0);
    SetUpCategoryPage(g);
    *started = 1;
  }
  const bool ran = Run(g, movie) == 0;
  return FadesDone() && ran;
}

// Steps 4 and 5, Options::OpenCategories and ReturnToCategories: the
// category list's animations, with the context's title (scene 16 for the
// career's context 1, else 17) when opening.
bool OpenCategories(Guest& g, u32_be* started, bool opening) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayLooped(g, movie, 23, 1);
    if (opening) {
      const uint32_t context = Options()->context;
      if (context == 1) {
        PlayLooped(g, movie, 16, 0);
      } else if (context < 5) {
        PlayLooped(g, movie, 17, 0);
      }
    }
    PlayLooped(g, movie, 21, Cursor()->row + 2);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 8, Options::FadeOut: done once the fade out has ended.
bool OptionsFadeOut(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    FinishMovie(g, movie);
    ScreenFadesFadeOut(15, 0, 0, 0, 0);
    *started = 1;
  }
  Run(g, movie);
  return FadesDone();
}

// Step 9, Options::EnterHud: the row's highlight.
bool EnterHud(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    const int32_t animation = row < 4 ? row + 4 : (Options()->bottom_column == 1 ? 2 : 1);
    PlayLooped(g, movie, 5, animation);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 11, Options::ChangeHudValue: on the last row, OK's and Default's
// highlights swapped (the values are StepHud's).
bool ChangeHudValue(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    if (Cursor()->row == 4) {
      if (Options()->bottom_column == 1) {
        Finish(g, movie, 5, 2);
        PlayLooped(g, movie, 5, 1);
      } else {
        Finish(g, movie, 5, 1);
        PlayLooped(g, movie, 5, 2);
      }
    }
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 13, Options::EnterSound: the first row's highlight.
bool EnterSound(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayAnimation(g, movie, 6, 1);
    LoopLastStarted(g, movie);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Steps 17, 21, 29 and 37, Options::EnterSliders, EnterSliders2P,
// EnterButtons2P and EnterAnalog2P: the first row's named highlight.
bool EnterNamed(Guest& g, u32_be* started, int32_t named) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayNamedLooped(g, movie, named);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Steps 25 and 33, Options::EnterButtons and EnterAnalog: the page's
// highlight and the first row's picture highlight (by its picture).
bool EnterButtons(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 208);
  FrameTable pictures(frame, 96);
  pictures.Fill(423, 2, 17);
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayNamedLooped(g, movie, 407);
    PlayNamedLooped(g, movie, pictures[Options()->buttons[0]]);
    *started = 1;
  }
  Run(g, movie);
  return true;
}
bool EnterAnalog(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 176);
  FrameTable pictures(frame, 96);
  pictures.Fill(674, 2, 11);
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayNamedLooped(g, movie, 658);
    PlayNamedLooped(g, movie, pictures[AnalogPicture(Options()->analog[0])]);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Steps 30 and 38, Options::MoveButtonsCursor2P and MoveAnalogCursor2P: the
// highlight moved from the row before to the row now (on the last row, OK's
// or Default's; leaving it puts the choice back on the first).
bool MoveListCursor2P(Guest& g, u32_be* started, int32_t rows, int32_t first_row_named,
                      int32_t first_mark, int32_t bottom_named) {
  guest::StackFrame frame(g.ctx, 208);
  FrameTable marks(frame, 96);
  marks.Fill(first_mark, 4, 13);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t previous = Cursor()->previous_row;
    const int32_t row = Cursor()->row;
    if (previous < rows) {
      FinishNamed(g, movie, previous + first_row_named);
    } else {
      FinishNamed(g, movie, Options()->bottom_column == 1 ? bottom_named + 2 : bottom_named + 1);
      PlayNamedToEnd(g, movie, bottom_named);
      Options()->bottom_column = 0;
    }
    int32_t named;
    if (row < rows) {
      named = row + first_row_named;
      PlayNamed(g, movie, named);
    } else {
      const int32_t mark = marks[previous];
      PlayNamedToEnd(g, movie, mark);
      named = Options()->bottom_column == 1 ? bottom_named + 2 : bottom_named + 1;
      PlayNamed(g, movie, named);
    }
    LoopNamed(movie, named);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// The close steps (12, 16, 20, 24, 28, 32, 36, 40): the row's highlight
// ended, back to the categories.
bool CloseHud(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  ClosePage(g, movie, started, 4, [&] { Finish(g, movie, 5, HudRowAnimation(Cursor()->row)); });
  return BackToCategories(g, movie);
}
bool CloseSound(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  ClosePage(g, movie, started, 5, [&] {
    const uint32_t row = uint32_t(int32_t(Cursor()->row));
    if (row <= 3) {
      static constexpr int32_t kAnimations[4] = {1, 2, 0, 5};
      const int32_t animation =
          row == 2 ? (Options()->bottom_column == 1 ? 4 : 3) : kAnimations[row];
      Finish(g, movie, 6, animation);
    }
  });
  return BackToCategories(g, movie);
}
bool CloseSliders(Guest& g, u32_be* started, int32_t first_named, int32_t close_animation) {
  UiMovie* movie = Movie();
  ClosePage(g, movie, started, close_animation, [&] {
    const uint32_t row = uint32_t(int32_t(Cursor()->row));
    if (row < 3) {
      FinishNamed(g, movie, first_named + int32_t(row));
    } else if (row == 3) {
      FinishNamed(g, movie, first_named + (Options()->bottom_column != 0 ? 4 : 3));
    }
  });
  return BackToCategories(g, movie);
}
bool CloseList(Guest& g, u32_be* started, int32_t close_animation) {
  UiMovie* movie = Movie();
  ClosePage(g, movie, started, close_animation, [] {});
  return BackToCategories(g, movie);
}
bool CloseList2P(Guest& g, u32_be* started, int32_t rows, int32_t first_row_named,
                 int32_t bottom_named, int32_t close_animation) {
  UiMovie* movie = Movie();
  ClosePage(g, movie, started, close_animation, [&] {
    const int32_t row = Cursor()->row;
    if (row == rows) {
      FinishNamed(g, movie, Options()->bottom_column != 0 ? bottom_named + 2 : bottom_named + 1);
    } else {
      FinishNamed(g, movie, row + first_row_named);
    }
  });
  return BackToCategories(g, movie);
}

}  // namespace game

// ---- The category pages' set-ups (OpenCategory's first pass)

namespace {

using game::ResetCursor;

using game::CopyBlock;

// Texts of a node's children: `strings` from child `first`.
void SetChildTexts(Guest& g, UiMovie* movie, MovieGroup* node, uint32_t first, uint32_t string,
                   uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    SetNodeText(g, movie, game::Child(node, first + i), string + i);
  }
}

// The OK and Default row's texts (children 3 and 4 of the node).
constexpr uint32_t kOkString = 4;
constexpr uint32_t kDefaultString = 7;
void SetOkDefaultTexts(Guest& g, UiMovie* movie, MovieGroup* node) {
  SetNodeText(g, movie, game::Child(node, 3), kOkString);
  SetNodeText(g, movie, game::Child(node, 4), kDefaultString);
}

// The two-player pages' player 1 marks: children 3, 5 and 7 hidden, child 4
// Default's text.
void HideSecondPlayerMarks(Guest& g, UiMovie* movie, MovieGroup* node) {
  game::Child(node, 3)->visible = 0;
  game::Child(node, 5)->visible = 0;
  game::Child(node, 7)->visible = 0;
  SetNodeText(g, movie, game::Child(node, 4), kDefaultString);
}

// The page's help text (string `help`), scrolling.
void SetHelpText(Guest& g, UiMovie* movie, uint32_t help) {
  game::SetSceneText(g, movie, 2, 0, help);
  g.Call(sub_8211C740, movie, 2, 0u, 1u);  // UiMovie::ScrollText
}

}  // namespace

namespace game {

// Options::SetUpHudPage (category 0): the four values' edits, OK picked.
void SetUpHudPage(Guest& g) {
  UiMovie* movie = Movie();
  ResetCursor(Cursor(), 4);
  OptionsScreen* options = Options();
  for (size_t i = 0; i < 4; i++) {
    options->hud[i] = int32_t(options->current_hud[i]);
  }
  Options()->bottom_column = 1;
  ResetNode(-1, 5);
  SetChildTexts(g, movie, Group(movie, 5, 0), 5, 167, 4);
  SetOkDefaultTexts(g, movie, Group(movie, 5, 1));
  MovieGroup* rows = Group(movie, 5, 2);
  for (int32_t i = 0; i < rows->child_count; i++) {
    MovieGroup* row = Group(movie, 5, rows->first_child + i);
    SetNodeText(g, movie, Child(Group(movie, 5, row->first_child), 1), 0);
    SetNodeText(g, movie, Child(Group(movie, 5, row->first_child + 1), 1), 1);
  }
  SetHelpText(g, movie, 990);
  ShowHudValues();
}

// Options::SetUpSoundPage (category 1): the volumes' edits, the music track
// row when it's unlocked.
void SetUpSoundPage(Guest& g) {
  UiMovie* movie = Movie();
  ResetNode(-1, 6);
  MovieNode* track_row = UiMovieFindNode(movie, 6, 3);
  const bool track_shown = Options()->track_shown == 1;
  ResetCursor(Cursor(), track_shown ? 3 : 2);
  track_row->visible = track_shown ? 1 : 0;
  OptionsScreen* options = Options();
  options->music_volume = int32_t(options->current_music_volume);
  options->effects_volume = int32_t(options->current_effects_volume);
  Options()->music_track = 0;
  Options()->preview_track = -1;
  Options()->preview_loaded = -1;
  Options()->bottom_column = 0;
  MovieGroup* names = Group(movie, 6, 0);
  SetNodeText(g, movie, Child(names, 5), 171);
  SetNodeText(g, movie, Child(names, 6), 172);
  SetNodeText(g, movie, Child(Group(movie, 6, 9), 5), 173);
  SetOkDefaultTexts(g, movie, Group(movie, 6, 1));
  ShowMusicName(g, Options()->music_track);
  ShowVolumeNumbers(g);
  ShowVolumeBars();
  SetHelpText(g, movie, 994);
}

// Options::SetUpSlidersPage and SetUpSlidersPage2P (category 2; the second
// with player 1's sliders beside, which the controller options edit).
void SetUpSlidersPage(Guest& g) {
  UiMovie* movie = Movie();
  ResetCursor(Cursor(), 3);
  OptionsScreen* options = Options();
  for (size_t i = 0; i < 3; i++) {
    options->sliders[i] = int32_t(options->current_sliders[i]);
  }
  Options()->bottom_column = 0;
  ResetNode(-1, 7);
  SetChildTexts(g, movie, ChildGroup(Group(movie, 7, 0), 0), 5, 345, 3);
  SetOkDefaultTexts(g, movie, Group(movie, 7, 1));
  SetHelpText(g, movie, 997);
  ShowSliderNumbers(g);
  ShowSliderMarks();
}
void SetUpSlidersPage2P(Guest& g) {
  UiMovie* movie = Movie();
  ResetCursor(Cursor(), 3);
  OptionsScreen* options = Options();
  for (size_t i = 0; i < 3; i++) {
    options->sliders[i] = int32_t(options->current_sliders[i]);
  }
  options = Options();
  for (size_t i = 0; i < 3; i++) {
    options->sliders_2p[i] = int32_t(options->current_sliders_2p[i]);
  }
  ResetNode(-1, 8);
  Options()->bottom_column = 0;
  SetChildTexts(g, movie, ChildGroup(Group(movie, 8, 2), 0), 5, 345, 3);
  SetChildTexts(g, movie, ChildGroup(Group(movie, 8, 5), 0), 5, 345, 3);
  SetOkDefaultTexts(g, movie, Group(movie, 8, 3));
  HideSecondPlayerMarks(g, movie, Group(movie, 8, 6));
  ShowSliderNumbers2P(g);
  ShowSliderMarks2P();
}

// Options::SetUpButtonsPage and SetUpButtonsPage2P (category 3).
void SetUpButtonsPage(Guest& g) {
  UiMovie* movie = Movie();
  ResetCursor(Cursor(), 13);
  CopyBlock(g, Options()->buttons, Options()->current_buttons, sizeof(OptionsScreen::buttons));
  Options()->bottom_column = 0;
  ResetNode(-1, 9);
  ShowButtonList(g);
  SetOkDefaultTexts(g, movie, Group(movie, 9, 2));
  SetHelpText(g, movie, 1000);
  ShowButtonPicture(Options()->buttons[0]);
  ShowButtonClashes(g);
}
void SetUpButtonsPage2P(Guest& g) {
  UiMovie* movie = Movie();
  ResetCursor(Cursor(), 13);
  CopyBlock(g, Options()->buttons, Options()->current_buttons, sizeof(OptionsScreen::buttons));
  Options()->bottom_column = 0;
  ResetNode(-1, 10);
  ShowButtonList2P(g);
  SetOkDefaultTexts(g, movie, Group(movie, 10, 3));
  SetHelpText(g, movie, 1000);
  ShowButtonClashes2P(g);
}

// Options::SetUpAnalogPage and SetUpAnalogPage2P (category 4).
void SetUpAnalogPage(Guest& g) {
  UiMovie* movie = Movie();
  ResetCursor(Cursor(), 7);
  CopyBlock(g, Options()->analog, Options()->current_analog, sizeof(OptionsScreen::analog));
  Options()->bottom_column = 0;
  ResetNode(-1, 11);
  ShowAnalogList(g);
  SetOkDefaultTexts(g, movie, Group(movie, 11, 2));
  SetHelpText(g, movie, 1000);
  ShowAnalogPicture(AnalogPicture(Options()->analog[0]));
  ShowAnalogClashes(g);
}
void SetUpAnalogPage2P(Guest& g) {
  UiMovie* movie = Movie();
  ResetCursor(Cursor(), 7);
  CopyBlock(g, Options()->analog, Options()->current_analog, sizeof(OptionsScreen::analog));
  Options()->bottom_column = 0;
  ResetNode(-1, 12);
  ShowAnalogList2P(g);
  SetOkDefaultTexts(g, movie, Group(movie, 12, 3));
  SetHelpText(g, movie, 1000);
  ShowAnalogClashes2P(g);
}

// ControllerOptions::SetUpPage0 to SetUpPage2: the controller options' pages
// on player 1's pad, editing the options screen's settings (player 1's
// sliders, buttons and analog inputs).
void SetUpControllerPage0(Guest& g) {
  ResetCursor(ControllerCursor(), 3);
  ControllerCursor()->player = 1;
  Global(kControllerSettings) = Global(kOptionsScreen);
  ShowControllerSliders(g);
  ShowControllerSliderMarks();
}
void SetUpControllerPage1(Guest& g) {
  UiMovie* movie = Movie();
  ResetCursor(ControllerCursor(), 13);
  ControllerCursor()->player = 1;
  Global(kControllerSettings) = Global(kOptionsScreen);
  CopyBlock(g, Options()->buttons_2p, Options()->current_buttons_2p,
            sizeof(OptionsScreen::buttons_2p));
  ShowControllerButtonList(g);
  HideSecondPlayerMarks(g, movie, Group(movie, 10, 6));
  ShowControllerButtonClashes(g);
}
void SetUpControllerPage2(Guest& g) {
  UiMovie* movie = Movie();
  ResetCursor(ControllerCursor(), 7);
  ControllerCursor()->player = 1;
  Global(kControllerSettings) = Global(kOptionsScreen);
  CopyBlock(g, Options()->analog_2p, Options()->current_analog_2p,
            sizeof(OptionsScreen::analog_2p));
  ShowControllerAnalogList(g);
  HideSecondPlayerMarks(g, movie, Group(movie, 12, 6));
  ShowControllerAnalogClashes(g);
}

// Step 7, Options::OpenCategory: the category picked (by the context's row
// of the category table) set up and its page's opening played; then its
// enter step and page, once the opening has run.
bool OpenCategory(Guest& g, u32_be* started) {
  constexpr uint32_t kCategories = 0x8200A498;
  UiMovie* movie = Movie();
  auto picked = [&] {
    const OptionsScreen* options = Options();
    const uint32_t index = uint32_t(options->context) * 7 + options->category;
    return uint32_t(int32_t(*guest::Element<i32_be>(kCategories, index)));
  };
  if (*started == 0) {
    Finish(g, movie, 23, 1);
    Finish(g, movie, 21, Cursor()->row + 2);
    ClearText(g, movie, 2, 0);
    const bool two_players = Options()->context == 4;
    int32_t opening = -1;
    switch (picked()) {
      case 0: opening = 14; SetUpHudPage(g); break;
      case 1: opening = 15; SetUpSoundPage(g); break;
      case 2:
        if (two_players) {
          opening = 17; SetUpSlidersPage2P(g); SetUpControllerPage0(g);
        } else {
          opening = 16; SetUpSlidersPage(g);
        }
        break;
      case 3:
        if (two_players) {
          opening = 19; SetUpButtonsPage2P(g); SetUpControllerPage1(g);
        } else {
          opening = 18; SetUpButtonsPage(g);
        }
        break;
      case 4:
        if (two_players) {
          opening = 25; SetUpAnalogPage2P(g); SetUpControllerPage2(g);
        } else {
          opening = 24; SetUpAnalogPage(g);
        }
        break;
      case 5: opening = 21; SetUpLoadPage(g); break;
      case 6: opening = 23; SetUpSavePage(g); break;
      default: break;
    }
    PlayAnimation(g, movie, -1, opening);
    *started = 1;
  }
  if (Run(g, movie) != 0) {
    return false;
  }
  const bool two_players = Options()->context == 4;
  auto start = [&](int32_t step, int32_t page) {
    StartTransition(Pages(), step, kNoPage, page);
    Pages()->unknown_24 = 0;
  };
  auto show = [&](int32_t page) {
    ScreenPages* pages = Pages();
    if (pages->page != page) {
      pages->unknown_8 = pages->page;
    }
    pages->page = page;
    pages->pending = kNoPage;
    pages->pending_after = kNoPage;
    Pages()->unknown_24 = 0;
  };
  switch (picked()) {
    case 0: start(9, 1); break;
    case 1: start(13, 2); break;
    case 2:
      if (two_players) {
        start(21, 4);
        StartTransition(At<ScreenPages>(Global(kControllerPages)), 0, kNoPage, 0);
      } else {
        start(17, 3);
      }
      break;
    case 3:
      if (two_players) {
        start(29, 6);
        StartTransition(At<ScreenPages>(Global(kControllerPages)), 4, kNoPage, 1);
      } else {
        start(25, 5);
      }
      break;
    case 4:
      if (two_players) {
        start(37, 8);
        StartTransition(At<ScreenPages>(Global(kControllerPages)), 8, kNoPage, 2);
      } else {
        start(33, 7);
      }
      break;
    case 5: show(9); break;
    case 6: show(10); break;
    default: break;
  }
  return false;
}

}  // namespace game

// ---- The load and save pages' dialog steps (44, 45, 47, 48)

namespace {

MenuCursor* DialogCursor() { return At<MenuCursor>(Global(game::kOptionsDialogCursor)); }

// Options::ChangeSaveDialog and ChangeCategory6Dialog: the load or save
// page's dialog changed to the next one (`shown` and `next`, OptionsScreen's
// words) once the movie has run: the question's highlight (from
// `first_named`) or the note's played.
bool ChangeDialog(Guest& g, u32_be* started, i32_be OptionsScreen::*shown,
                  i32_be OptionsScreen::*next, int32_t first_named) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    game::PlayMenuSound(g, 5);
    switch (uint32_t(int32_t(Options()->*shown))) {
      case 0:
        game::FinishNamed(g, movie, DialogCursor()->row + first_named + 2);
        game::PlayNamed(g, movie, first_named + 14);
        break;
      case 1:
        game::PlayNamed(g, movie, first_named + 15);
        break;
      case 2:
        game::PlayNamed(g, movie, first_named + 15);
        game::FinishNamed(g, movie, first_named);
        break;
      default:
        break;
    }
    *started = 1;
  }
  const bool ran = Run(g, movie) == 0;
  if (ran) {
    Options()->*shown = int32_t(Options()->*next);
  }
  return ran;
}

// Options::MoveSaveDialogCursor and MoveCategory6DialogCursor: the
// question's highlight moved to the row now (the save page's isn't looped
// but played to its end).
bool MoveDialogCursor(Guest& g, u32_be* started, int32_t first_named, bool loop) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const MenuCursor* cursor = DialogCursor();
    const int32_t previous = cursor->previous_row;
    const int32_t named = cursor->row + first_named;
    game::FinishNamed(g, movie, previous + first_named);
    game::PlayNamed(g, movie, named);
    if (loop) {
      game::LoopNamed(movie, named);
    } else {
      game::FinishNamed(g, movie, named);
    }
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// ---- The load and save pages' dialogs' texts and openings (steps 43, 46)

// A page's dialog: its sub-scene in movie 7 (group 1 the question, group 2
// the note), OptionsScreen's words for it, and its named animations.
struct PageDialog {
  int32_t scene;
  i32_be OptionsScreen::*shown;  // 0 the question, 1 and 2 a note.
  i32_be OptionsScreen::*message;
  i32_be OptionsScreen::*ticks;
  u32_be OptionsScreen::*question_row;  // The row the question's cursor starts on.
  int32_t first_named;  // The note's loop; the rows' highlights from +2, the openings +12, +13.
};
constexpr PageDialog kLoadDialog = {13, &OptionsScreen::load_dialog_shown, &OptionsScreen::load_kind,
                                    &OptionsScreen::load_ticks, &OptionsScreen::unknown_684, 841};
constexpr PageDialog kSaveDialog = {14, &OptionsScreen::save_dialog_shown, &OptionsScreen::save_kind,
                                    &OptionsScreen::save_ticks, &OptionsScreen::unknown_704, 857};

// The question's answers' strings (its body's rows 3 and 4).
constexpr uint32_t kStringFirstAnswer = 2;
constexpr uint32_t kStringSecondAnswer = 3;

// Options::SetSaveDialogText and SetCategory6DialogText (sub_821BF2C0,
// sub_821BF140): the question's title (`string`, its arguments at `args`) and
// its two answers.
void SetDialogQuestion(Guest& g, const PageDialog& dialog, uint32_t string, uint32_t args) {
  guest::StackFrame frame(g.ctx, 144);  // The original's: SetNodeText spills into it.
  UiMovie* movie = Movie();
  MovieGroup* question = Group(movie, dialog.scene, 1);
  MovieGroup* body = ChildGroup(question, 1);
  g.Call(sub_8211CDA0, movie, game::Child(question, 0), string, args);  // UiMovie::SetNodeTextV
  g.Call(sub_8211C9B0, movie, game::Child(body, 3), kStringFirstAnswer);   // UiMovie::SetNodeText
  g.Call(sub_8211C9B0, movie, game::Child(body, 4), kStringSecondAnswer);
}

// Options::SetSaveDialogNote and SetCategory6DialogNote (sub_821BF3A0,
// sub_821BF220): the note's text.
void SetDialogNote(Guest& g, const PageDialog& dialog, uint32_t string, uint32_t args) {
  guest::StackFrame frame(g.ctx, 112);  // The original's.
  UiMovie* movie = Movie();
  g.Call(sub_8211CDA0, movie, game::Child(Group(movie, dialog.scene, 2), 0), string,
         args);  // UiMovie::SetNodeTextV
}

// The setters' arguments in the caller's frame (the original's, reserved).
uint32_t SpilledArguments(const guest::StackFrame& frame, std::initializer_list<uint64_t> args) {
  return game::SpillTextArguments(frame.Local(game::kSpilledArguments), args);
}

// The question and the note get the same string (the dialog shows one).
void SetDialogTexts(Guest& g, const guest::StackFrame& frame, const PageDialog& dialog,
                    uint32_t string, std::initializer_list<uint64_t> args = {}) {
  SetDialogQuestion(g, dialog, string, SpilledArguments(frame, args));
  SetDialogNote(g, dialog, string, SpilledArguments(frame, args));
}
// The same, and the question's cursor to start on its second row.
void SetDialogTextsSecondRow(Guest& g, const guest::StackFrame& frame, const PageDialog& dialog,
                             uint32_t string) {
  SetDialogTexts(g, frame, dialog, string);
  Options()->*dialog.question_row = 1;
}

// The load page's messages.
void SetLoadDialogTexts(Guest& g, const guest::StackFrame& frame) {
  const PageDialog& d = kLoadDialog;
  switch (uint32_t(int32_t(Options()->*d.message))) {
    case 0: SetDialogTexts(g, frame, d, 62); break;
    case 1: SetDialogTextsSecondRow(g, frame, d, 83); break;
    case 2: SetDialogTexts(g, frame, d, 69); break;
    case 3: SetDialogTexts(g, frame, d, 70); break;
    case 4: SetDialogTextsSecondRow(g, frame, d, 84); break;
    case 5: SetDialogTexts(g, frame, d, 85); break;
    case 6:
    case 7: SetDialogTextsSecondRow(g, frame, d, 86); break;
    case 8: SetDialogTexts(g, frame, d, 87); break;
    case 9: SetDialogTexts(g, frame, d, 88); break;
    case 10: SetDialogTexts(g, frame, d, 60); break;
    case 11: SetDialogTexts(g, frame, d, 103); break;
    case 12: SetDialogTexts(g, frame, d, 104); break;
    default: break;
  }
}

// The game data's size on the storage device in KB (string 66's argument).
uint64_t SaveSizeKB(Guest& g) {
  constexpr uint32_t kGameDataBytes = 129200;  // SaveBuffers::kGameDataBytes
  // Its size in whole blocks (a 64-bit answer; the high word is 0 for a save).
  return g.Call(sub_82293660, kGameDataBytes, 0u) >> 10;
}

// The save page's messages.
void SetSaveDialogTexts(Guest& g, const guest::StackFrame& frame) {
  const PageDialog& d = kSaveDialog;
  switch (uint32_t(int32_t(Options()->*d.message))) {
    case 0: SetDialogTexts(g, frame, d, 62); break;
    case 1: SetDialogTextsSecondRow(g, frame, d, 61); break;
    case 4: SetDialogTextsSecondRow(g, frame, d, 71); break;
    case 5: SetDialogTextsSecondRow(g, frame, d, 72); break;
    case 6:
    case 11: SetDialogTextsSecondRow(g, frame, d, 65); break;
    case 7: SetDialogTexts(g, frame, d, 66, {SaveSizeKB(g)}); break;
    case 8: SetDialogTexts(g, frame, d, 63); break;
    case 9: SetDialogTexts(g, frame, d, 64); break;
    case 10: SetDialogTexts(g, frame, d, 67); break;
    default: break;
  }
}

// The dialog asked for (`shown`) opened: the question with its cursor and
// prompts, a note (1) or a note with a wait (2).
void OpenDialog(Guest& g, UiMovie* movie, const PageDialog& dialog) {
  OptionsScreen* options = Options();
  switch (uint32_t(int32_t(options->*dialog.shown))) {
    case 0: {
      game::PlayNamed(g, movie, dialog.first_named + 12);
      MenuCursor* cursor = DialogCursor();
      ResetCursor(cursor, 1);
      cursor->row = int32_t(uint32_t(Options()->*dialog.question_row));
      game::ShowPrompts({0, -1, -1}, {0, -1, -1});
      break;
    }
    case 1: {
      game::UiMovieFindNode(movie, dialog.scene, 0)->visible = 0;
      game::PlayNamed(g, movie, dialog.first_named + 13);
      MenuCursor* cursor = DialogCursor();
      ResetCursor(cursor, 0);  // No rows.
      cursor->wraps = 0;
      game::ShowPrompts({0, -1, -1}, {0, -1, -1});
      break;
    }
    case 2:
      game::UiMovieFindNode(movie, dialog.scene, 0)->visible = 1;
      game::PlayNamed(g, movie, dialog.first_named + 13);
      Options()->*dialog.ticks = 0;
      game::ShowPrompts({-1, -1, -1}, {-1, -1, -1});
      break;
    default:
      break;
  }
}

// Options::ShowSaveDialog and ShowCategory6Dialog (steps 43 and 46): the
// page's message (`set_texts`) in the dialog asked for; once the movie has
// run, the question's highlight or the note's loop started.
bool ShowDialog(Guest& g, u32_be* started, const PageDialog& dialog, void (*set_texts)(Guest&, const guest::StackFrame&)) {
  guest::StackFrame frame(g.ctx, 160);  // The original's: the setters' arguments sit in it.
  UiMovie* movie = Movie();
  if (*started == 0) {
    game::PlayMenuSound(g, 5);
    set_texts(g, frame);
    OpenDialog(g, movie, dialog);
    *started = 1;
  }
  const bool ended = Run(g, movie) == 0;
  if (ended) {
    const int32_t shown = Options()->*dialog.shown;
    if (shown == 0) {
      const int32_t named = DialogCursor()->row + dialog.first_named + 2;
      game::PlayNamed(g, movie, named);
      game::LoopNamed(movie, named);
    } else if (shown == 2) {
      game::PlayNamed(g, movie, dialog.first_named);
      game::LoopNamed(movie, dialog.first_named);
    }
  }
  return ended;
}
bool ShowLoadDialog(Guest& g, u32_be* started) {
  return ShowDialog(g, started, kLoadDialog, SetLoadDialogTexts);
}
bool ShowSaveDialog(Guest& g, u32_be* started) {
  return ShowDialog(g, started, kSaveDialog, SetSaveDialogTexts);
}

// Options::SetUpSavePage and SetUpCategory6Page (the load and save pages'
// set-ups): the first note, whether player 0 has a storage device or not;
// the page's sub-page 2 shown at once; the save buffers made.
void SetUpDialogPage(Guest& g, const PageDialog& dialog, uint32_t sub_pages_global) {
  guest::StackFrame frame(g.ctx, 144);  // The original's: the note's arguments sit in it.
  UiMovie* movie = Movie();
  if (g.Call(sub_8228CDD0, 0u) != 0) {  // SaveSlots::State
    SetDialogNote(g, dialog, 70, SpilledArguments(frame, {}));
    Options()->*dialog.message = 3;
    Options()->*dialog.ticks = 0;
  } else {
    SetDialogNote(g, dialog, 69, SpilledArguments(frame, {}));
    Options()->*dialog.message = 2;
  }
  game::ShowPrompts({0, -1, -1}, {0, -1, -1});
  Options()->*dialog.shown = 1;
  ScreenPages* sub_pages = At<ScreenPages>(Global(sub_pages_global));
  if (sub_pages->page != 2) {
    sub_pages->unknown_8 = sub_pages->page;
  }
  sub_pages->page = 2;
  sub_pages->pending = kNoPage;
  sub_pages->pending_after = kNoPage;
  game::UiMovieFindNode(movie, dialog.scene, 0)->visible = 0;
  g.Call(sub_8228CA98);  // SaveBuffers::Create
  Options()->page_closing = 0;
  Options()->dialog_cancelled = 0;
}

}  // namespace

namespace game {

// Options::SetUpSavePage (sub_821C5288) and SetUpCategory6Page (sub_821C5390)
void SetUpLoadPage(Guest& g) { SetUpDialogPage(g, kLoadDialog, kOptionsLoadPages); }
void SetUpSavePage(Guest& g) { SetUpDialogPage(g, kSaveDialog, kOptionsSavePages); }

}  // namespace game

// ---- Draw's pages and Update

namespace {

// Options::SavePage and Category6Page (pages 9 and 10, the load and save
// pages): on the dialog's cancel, the page's close step (41 or 42) and its
// sub-page 5; then the sub-page's handler, from a table on the original's
// frame (its handlers are options_load_save.cpp's or recompiled).
template <size_t N>
void RunSubPages(Guest& g, game::MessageDispatcher* dispatcher, uint32_t sub_pages_global,
                 int32_t close_step, int32_t page, uint32_t frame_bytes,
                 const uint32_t (&handlers)[N]) {
  constexpr int32_t kClosing = 5;
  guest::StackFrame frame(g.ctx, frame_bytes);
  if (Options()->dialog_cancelled != 0 &&
      At<ScreenPages>(Global(sub_pages_global))->page != kClosing) {
    game::StartTransition(Pages(), close_step, kNoPage, page);
    ScreenPages* sub_pages = At<ScreenPages>(Global(sub_pages_global));
    if (sub_pages->page != kClosing) {
      sub_pages->unknown_8 = sub_pages->page;
    }
    sub_pages->pending = kNoPage;
    sub_pages->pending_after = kNoPage;
    sub_pages->page = kClosing;
  }
  const int32_t sub_page = At<ScreenPages>(Global(sub_pages_global))->page;
  const uint32_t table = frame.Local(80);
  for (size_t i = 0; i < N; i++) {
    *guest::Element<u32_be>(table, uint32_t(i)) = handlers[i];
  }
  if (sub_page >= 0) {
    g.CallAddress(*guest::Element<u32_be>(table, uint32_t(sub_page)), AddressOf(dispatcher));
  }
}

}  // namespace

namespace game {

// Page 0, Options::CategoryPage: the category cursor; a move runs step 6,
// accept opens the category (step 7), back fades out (step 8, then page 14).
void CategoryPage(Guest& g) {
  constexpr uint32_t kAccept = 159;
  constexpr uint32_t kBack = 158;
  constexpr uint32_t kTitleMode = 4;
  g.Call(sub_82184468, Cursor());  // MenuCursor::Update
  if (Cursor()->moved != 0) {
    StartTransition(Pages(), kOptionsStepMoveCategory, kNoPage, kOptionsPageCategories);
    PlayMenuSound(g, 4);
  } else if (g.Call(sub_821843C8, Cursor(), kAccept) != 0) {  // MenuCursor::Pressed
    Options()->category = uint32_t(int32_t(Cursor()->row));
    StartTransition(Pages(), kOptionsStepOpenCategory, kNoPage, kNoPage);
    PlayMenuSound(g, 0);
  } else if (g.Call(sub_821843C8, Cursor(), kBack) != 0) {
    PlayMenuSound(g, 2);
    StartTransition(Pages(), kOptionsStepFadeOut, kNoPage, kOptionsPageClose);
    if (Global(kGameMode) == kTitleMode) {
      Global(kTitleOpenedFlag) = 0;
    }
  }
}

// Page 9, Options::SavePage (the load page; [0x826C7F24] its sub-pages):
// its sub-page, then MenuCursor::Pressed (back), its answer unread.
void SavePage(Guest& g, MessageDispatcher* dispatcher) {
  RunSubPages(g, dispatcher, kOptionsLoadPages, 41, 9, 128,
              {0x821BA160u, 0x821BACF8u, 0x821BAE88u, 0x821C0B80u, 0x821B8458u, 0x821B89E0u,
               0x821BA1B8u});
  g.Call(sub_821843C8, Cursor(), 158u);
}

// Page 10, Options::Category6Page (the save page; [0x826C7F30] its
// sub-pages).
void Category6Page(Guest& g, MessageDispatcher* dispatcher) {
  RunSubPages(g, dispatcher, kOptionsSavePages, 42, 10, 112,
              {0x821BA210u, 0x821BAFB8u, 0x821BB168u, 0x821BA268u, 0x821B8998u, 0x821B89E0u});
}

// Options::Draw (state 5): the page shown.
void OptionsDraw(Guest& g, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 224);
  const int32_t page = Pages()->page;
  switch (page) {
    case kNoPage:
      break;
    case kOptionsPageCategories:
      CategoryPage(g);
      break;
    case 1:
      OptionsHudPage(g);
      break;
    case 2:
      SoundPage(g);
      break;
    case 3:
      SlidersPage(g, false);
      break;
    case 4:
      SlidersPage(g, true);
      break;
    case 5:
      ButtonsPage(g);
      break;
    case 6:
      ButtonsPage2P(g);
      break;
    case 7:
      AnalogPage(g);
      break;
    case 8:
      AnalogPage2P(g);
      break;
    case 9:
      SavePage(g, dispatcher);
      break;
    case 10:
      Category6Page(g, dispatcher);
      break;
    case 11:
      StopMusicPreview(g);
      break;
    case 12:
      PlayMusicPreview(g);
      break;
    case 13:
      LeaveSoundPage(g);
      break;
    case kOptionsPageClose:
      OptionsClosePage(dispatcher);
      break;
    default:
      // Pages past the table (never shown): the original calls a word of its
      // frame.
      break;
  }
}

// Options::Update (state 5, every tick): the step running, else the movie
// (not on the close page).
void OptionsUpdate(Guest& g) {
  guest::StackFrame frame(g.ctx, 480);
  g.Call(sub_821611F0, 100u, 30u, 0u, 0x8200A5E4u);  // Does nothing.
  UiMovie* movie = Movie();
  ScreenPages* pages = Pages();
  const int32_t step = pages->pending;
  if (step == kNoPage) {
    if (pages->page != kOptionsPageClose) {
      Run(g, movie);
    }
    return;
  }
  if (step >= 0 && !RunOptionsStep(g, step, &pages->unknown_24)) {
    return;
  }
  FinishTransition(Pages());
}

}  // namespace game

// ---- The sound page's music preview (pages 11 to 13)

namespace {

constexpr uint32_t kAudioManager = 0x826B5960;
constexpr int32_t kMusicBank = 2;

// The preview's state (OptionsScreen::preview_state): the music stopped,
// waited out, its bank let go, then the track played.
enum PreviewState : int32_t {
  kPreviewStop = 0,
  kPreviewStopping = 1,
  kPreviewReleased = 2,
  kPreviewPlaying = 3,
};

// A slot of the audio manager handed words of the frame (bank, then cue).
uint32_t AudioCall(Guest& g, uint32_t slot, uint32_t bank_word, uint32_t cue_word) {
  return g.CallVirtual(At<void>(Global(kAudioManager)), slot, bank_word, cue_word);
}
uint32_t AudioCall(Guest& g, uint32_t slot, uint32_t bank_word) {
  return g.CallVirtual(At<void>(Global(kAudioManager)), slot, bank_word);
}
bool AudioAnswer(Guest& g, uint32_t slot, uint32_t bank_word, uint32_t cue_word) {
  return (AudioCall(g, slot, bank_word, cue_word) & 0xFF) != 0;
}
bool AudioAnswer(Guest& g, uint32_t slot, uint32_t bank_word) {
  return (AudioCall(g, slot, bank_word) & 0xFF) != 0;
}
i32_be& Word(const guest::StackFrame& frame, uint32_t offset) {
  return *At<i32_be>(frame.Local(offset));
}

// Back to the sound page (page 2).
void ShowSoundPage() {
  ScreenPages* pages = Pages();
  if (pages->page != game::kOptionsPageSound) {
    pages->unknown_8 = pages->page;
  }
  pages->page = game::kOptionsPageSound;
  pages->pending = kNoPage;
  pages->pending_after = kNoPage;
}

}  // namespace

namespace game {

// Page 11, Options::StopMusicPreview: the preview stopped, then back to the
// sound page once it no longer plays.
void StopMusicPreview(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  const int32_t state = Options()->preview_state;
  if (state == kPreviewStop) {
    Word(frame, 80) = 0;
    Word(frame, 84) = kMusicBank;
    AudioCall(g, AudioManagerSlots::kStopCue, frame.Local(84), frame.Local(80));
    Options()->preview_state = kPreviewStopping;
  } else if (state == kPreviewStopping) {
    Word(frame, 88) = 0;
    Word(frame, 92) = kMusicBank;
    if (!AudioAnswer(g, AudioManagerSlots::kIsCuePlaying, frame.Local(92), frame.Local(88))) {
      ShowSoundPage();
    }
  }
}

// Page 12, Options::PlayMusicPreview: the music stopped and its bank let go
// (unless the track is the one loaded), then the track picked played
// (Music::Play, sub_82106540, wrapped by hooks/custom_music.cpp); in its
// last state, back to the sound page once the bank is free.
void PlayMusicPreview(Guest& g) {
  // The tracks' names (.rdata), as the original's frame table.
  static constexpr uint32_t kTracks[17] = {
      0x82006A70, 0x82006A64, 0x82006A58, 0x82006A4C, 0x82006A40, 0x82006A34, 0x82006A28,
      0x82006A1C, 0x82006A10, 0x82006A7C, 0x82006A04, 0x820069F8,
      0x820069EC, 0x820069E0, 0x820069D4, 0x820069C8, 0x820069BC};
  guest::StackFrame frame(g.ctx, 320);
  const int32_t state = Options()->preview_state;
  if (state == kPreviewStop) {
    Word(frame, 84) = 0;
    Word(frame, 88) = kMusicBank;
    AudioCall(g, AudioManagerSlots::kStopCue, frame.Local(88), frame.Local(84));
    Options()->preview_state = kPreviewStopping;
  } else if (state == kPreviewStopping) {
    Word(frame, 96) = kMusicBank;
    Word(frame, 92) = 0;
    if (AudioAnswer(g, AudioManagerSlots::kIsCuePlaying, frame.Local(96), frame.Local(92))) {
      return;
    }
    if (Options()->preview_loaded == Options()->preview_track) {
      Options()->preview_state = kPreviewPlaying;
      return;
    }
    Word(frame, 100) = kMusicBank;
    AudioCall(g, AudioManagerSlots::kReleaseBank, frame.Local(100));
    Options()->preview_state = kPreviewReleased;
  } else if (state == kPreviewReleased) {
    Word(frame, 104) = kMusicBank;
    if (!AudioAnswer(g, AudioManagerSlots::kIsEmpty, frame.Local(104))) {
      return;
    }
    Word(frame, 108) = kMusicBank;
    *At<uint8_t>(frame.Local(80)) = 0;
    for (uint32_t i = 0; i < 17; i++) {
      *guest::Element<u32_be>(frame.Local(128), i) = kTracks[i];
    }
    const uint32_t track =
        *guest::Element<u32_be>(frame.Local(128), uint32_t(int32_t(Options()->preview_track)));
    g.Call(sub_82106540, frame.Local(108), track, frame.Local(80));  // Music::Play
    Options()->preview_loaded = int32_t(Options()->preview_track);
    Options()->preview_state = kPreviewPlaying;
  } else {
    Word(frame, 112) = kMusicBank;
    if (AudioAnswer(g, AudioManagerSlots::kIsLoading, frame.Local(112))) {
      return;
    }
    Word(frame, 116) = kMusicBank;
    Word(frame, 108) = 0;
    g.Call(sub_82173710, frame.Local(116), frame.Local(108));  // Sound::Play
    ShowSoundPage();
  }
}

// Page 13, Options::LeaveSoundPage: the preview stopped and its bank let
// go, the menu music played again when it's free, then the close (step 0,
// then step 16).
void LeaveSoundPage(Guest& g) {
  guest::StackFrame frame(g.ctx, 160);
  const int32_t state = Options()->preview_state;
  if (state == kPreviewStop) {
    Word(frame, 80) = 0;
    Word(frame, 84) = kMusicBank;
    AudioCall(g, AudioManagerSlots::kStopCue, frame.Local(84), frame.Local(80));
    Options()->preview_state = kPreviewStopping;
  } else if (state == kPreviewStopping) {
    Word(frame, 88) = 0;
    Word(frame, 92) = kMusicBank;
    if (AudioAnswer(g, AudioManagerSlots::kIsCuePlaying, frame.Local(92), frame.Local(88))) {
      return;
    }
    Word(frame, 96) = kMusicBank;
    AudioCall(g, AudioManagerSlots::kReleaseBank, frame.Local(96));
    Options()->preview_state = kPreviewReleased;
  } else if (state == kPreviewReleased) {
    Word(frame, 100) = kMusicBank;
    if (!AudioAnswer(g, AudioManagerSlots::kIsEmpty, frame.Local(100))) {
      return;
    }
    Word(frame, 108) = 1;
    Word(frame, 104) = int32_t(Options()->menu_music);
    if (!AudioAnswer(g, AudioManagerSlots::kIsCuePlaying, frame.Local(108), frame.Local(104))) {
      Word(frame, 116) = 1;
      Word(frame, 112) = int32_t(Options()->menu_music);
      g.Call(sub_82173710, frame.Local(116), frame.Local(112));  // Sound::Play
    }
    StartTransition(Pages(), kOptionsStepWait, kOptionsStepCloseSound, kNoPage);
  }
}

}  // namespace game

// ---- The sliders' step, the career panel and the movie's set-up

namespace game {

// Options::StepSliders: left lowers the row's slider, right raises it (-10
// to 10); on the bottom row they pick OK (0) or Default (1). True when it
// changed. (The original also looks up node (7, 0)'s children 4 to 6 and
// doesn't use them.)
bool StepSliders() {
  const MenuCursor* cursor = Cursor();
  OptionsScreen* options = Options();
  const uint32_t row = uint32_t(int32_t(cursor->row));
  const int32_t side = cursor->side;
  if (side != -1 && side != 1) {
    return false;
  }
  if (row == 3) {
    const uint32_t from = side == -1 ? 1 : 0;
    if (options->bottom_column != from) {
      return false;
    }
    options->bottom_column = 1 - from;
    return true;
  }
  if (row > 3) {
    return false;
  }
  i32_be& slider = options->sliders[row];
  if (side == -1) {
    if (slider <= -10) {
      return false;
    }
    slider = slider - 1;
  } else {
    if (slider >= 10) {
      return false;
    }
    slider = slider + 1;
  }
  return true;
}

// The career panel's figures from player 0's save (Options::ShowCareerInfo
// and Settings::Read).
void FillCareerInfo(OptionsScreen* options) {
  const SaveData* save = SaveDataOf(0);
  const int32_t day = save->day;
  std::memcpy(options->player_name, &save->unknown_8, sizeof options->player_name);
  options->money = save->unknown_6116;
  options->weekday = day % 7;
  options->day_shown = day > 999 ? 999 : day;
}

}  // namespace game

namespace {

// The career panel (sub-scene 16): the name, money, day and the day's
// picture.
void ShowCareerPanel(Guest& g, UiMovie* movie) {
  g.Call(sub_8211DAF0, movie, 16, 6, AddressOf(Options()->player_name));  // UiMovie::SetChildNameText
  g.Call(sub_8211C908, movie, 16, 9, uint32_t(Options()->money));  // UiMovie::SetNumberText
  constexpr uint32_t kDayString = 8;
  g.Call(sub_8211C3C8, movie, 16, 13, kDayString, uint32_t(Options()->day_shown), 0u, 0u,
         0u);  // UiMovie::SetText
  AsPicture(game::UiMovieFindNode(movie, 16, 11))->texture_entry = uint32_t(Options()->weekday);
}

}  // namespace

namespace game {

// Options::ShowCareerInfo: the figures refreshed and shown.
void ShowCareerInfo(Guest& g) {
  UiMovie* movie = Movie();
  FillCareerInfo(Options());
  ShowCareerPanel(g, movie);
}

// Options::SetUpMovie: the movie's pose reset; the career panel (the
// garage) or the mode's title picture (node (17, 1)) shown; the categories'
// pictures and marks set; the menu music's cue found (the first of 0 to 3
// playing); no preview; set up.
void SetUpOptionsMovie(Guest& g) {
  guest::StackFrame frame(g.ctx, 160);
  UiMovie* movie = Movie();
  ResetPose(g, movie);
  MovieNode* career = UiMovieFindNode(movie, -1, 16);
  MovieNode* title = UiMovieFindNode(movie, -1, 17);
  MoviePicture* title_picture = AsPicture(UiMovieFindNode(movie, 17, 1));
  const uint32_t context = Options()->context;
  if (context == 1) {
    career->visible = 1;
    title->visible = 0;
    ShowCareerPanel(g, movie);
  } else if (context < 5) {
    // The title picture by the context: 0 the title, 2 type 6, 3 type 7, 4 type 8.
    static constexpr uint32_t kTitlePictures[5] = {4, 0, 0, 1, 2};
    career->visible = 0;
    title->visible = 1;
    title_picture->texture_entry = kTitlePictures[context];
  }
  AsPicture(UiMovieFindNode(movie, 1, 4))->texture_entry = 0;
  AsPicture(UiMovieFindNode(movie, 1, 5))->texture_entry = 0;
  AsPicture(UiMovieFindNode(movie, 1, 6))->texture_entry = 1;
  AsPicture(UiMovieFindNode(movie, 1, 7))->texture_entry = 1;
  UiMovieFindNode(movie, 1, 8)->visible = 0;
  UiMovieFindNode(movie, 1, 9)->visible = 0;
  constexpr int32_t kMenuMusicBank = 1;
  for (int32_t cue = 0; cue < 4; cue++) {
    Word(frame, 84) = cue;
    Word(frame, 88) = kMenuMusicBank;
    if (AudioAnswer(g, AudioManagerSlots::kIsCuePlaying, frame.Local(88), frame.Local(84))) {
      Options()->menu_music = uint32_t(cue);
      break;
    }
  }
  Options()->preview_track = -1;
  Options()->unknown_0 = 1;
}

}  // namespace game

// ---- Update's step table

bool game::RunOptionsStep(Guest& g, int32_t step, u32_be* started) {
  // The load and save pages' leaves (options_load_save.cpp's).
  auto by_address = [&](uint32_t address) {
    return g.CallAddress(address, guest::AddressOf(started)) != 0;
  };
  switch (step) {
    case 0: return OptionsWait(g, started);
    case 1: return LeaveButtons(g, started);
    case 2: return LeaveAnalog(g, started);
    case 3: return OptionsFadeIn(g, started);
    case 4: return OpenCategories(g, started, true);
    case 5: return OpenCategories(g, started, false);
    case 6: return MoveCategory(g, started);
    case 7: return OpenCategory(g, started);
    case 8: return OptionsFadeOut(g, started);
    case 9: return EnterHud(g, started);
    case 10: return MoveHudCursor(g, started);
    case 11: return ChangeHudValue(g, started);
    case 12: return CloseHud(g, started);
    case 13: return EnterSound(g, started);
    case 14: return MoveSoundCursor(g, started);
    case 15: return ChangeSoundValue(g, started);
    case 16: return CloseSound(g, started);
    case 17: return EnterNamed(g, started, 226);
    case 18: return MoveSlidersCursor(g, started, false);
    case 19: return ChangeSlider(g, started, false);
    case 20: return CloseSliders(g, started, 226, 6);
    case 21: return EnterNamed(g, started, 341);
    case 22: return MoveSlidersCursor(g, started, true);
    case 23: return ChangeSlider(g, started, true);
    case 24: return CloseSliders(g, started, 341, 7);
    case 25: return EnterButtons(g, started);
    case 26: return MoveButtonsCursor(g, started);
    case 27: return ChangeButton(g, started);
    case 28: return CloseList(g, started, 8);
    case 29: return EnterNamed(g, started, 510);
    case 30: return MoveListCursor2P(g, started, 13, 510, 459, 526);
    case 31: return ChangeButton2P(g, started);
    case 32: return CloseList2P(g, started, 13, 510, 526, 9);
    case 33: return EnterAnalog(g, started);
    case 34: return MoveAnalogCursor(g, started);
    case 35: return ChangeAnalog(g, started);
    case 36: return CloseList(g, started, 12);
    case 37: return EnterNamed(g, started, 749);
    case 38: return MoveListCursor2P(g, started, 7, 749, 698, 765);
    case 39: return ChangeAnalog2P(g, started);
    case 40: return CloseList2P(g, started, 7, 749, 765, 13);
    case 41: return by_address(0x821C4A10);
    case 42: return by_address(0x821C4AF8);
    case 43: return ShowLoadDialog(g, started);
    case 44: return ChangeDialog(g, started, &OptionsScreen::load_dialog_shown,
                                 &OptionsScreen::load_dialog, 841);
    case 45: return MoveDialogCursor(g, started, 843, true);
    case 46: return ShowSaveDialog(g, started);
    case 47: return ChangeDialog(g, started, &OptionsScreen::save_dialog_shown,
                                 &OptionsScreen::save_dialog, 857);
    case 48: return MoveDialogCursor(g, started, 859, false);
    default:
      // Past the table (never started): the original calls a word of its
      // frame; this does nothing.
      return false;
  }
}

// ---- Adapters

#define SBX_OPTIONS_PAGES_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                   \
  if (!On()) {                           \
    __imp__##name(ctx, base);            \
    return;                              \
  }                                      \
  Guest g(ctx, base);                    \
  (void)g;

namespace {
MovieGroup* GroupArgument(const PPCRegister& r) { return At<MovieGroup>(r.u32); }
}  // namespace

// Functions of no arguments.
#define SBX_OPTIONS_CALL(address, call)  \
  extern "C" REX_FUNC(sub_##address) {   \
    SBX_OPTIONS_PAGES_FALLBACK(sub_##address) \
    call;                                \
  }
SBX_OPTIONS_CALL(821BCD28, game::ShowVolumeNumbers(g))   // Options::ShowVolumeNumbers
SBX_OPTIONS_CALL(821BCDB0, game::ShowVolumeBars())       // Options::ShowVolumeBars
SBX_OPTIONS_CALL(821BD1B0, game::ShowSliderNumbers(g))   // Options::ShowSliderNumbers
SBX_OPTIONS_CALL(821BD240, game::ShowSliderMarks())      // Options::ShowSliderMarks
SBX_OPTIONS_CALL(821BD350, game::ShowSliderNumbers2P(g))
SBX_OPTIONS_CALL(821BD3E0, game::ShowSliderMarks2P())
SBX_OPTIONS_CALL(821BE7F0, game::ShowControllerSliders(g))      // ControllerOptions::ShowSliders
SBX_OPTIONS_CALL(821BE880, game::ShowControllerSliderMarks())   // ControllerOptions::ShowSliderMarks
SBX_OPTIONS_CALL(821BD4F0, game::ShowButtonList(g))      // Options::ShowButtonList
SBX_OPTIONS_CALL(821BD7C8, game::ShowButtonList2P(g))
SBX_OPTIONS_CALL(821BE910, game::ShowControllerButtonList(g))
SBX_OPTIONS_CALL(821BDA38, game::ShowAnalogList(g))      // Options::ShowAnalogList
SBX_OPTIONS_CALL(821BDD20, game::ShowAnalogList2P(g))
SBX_OPTIONS_CALL(821BEB80, game::ShowControllerAnalogList(g))
SBX_OPTIONS_CALL(821BD668, game::ShowButtonClashes(g))   // Options::ShowButtonClashes
SBX_OPTIONS_CALL(821BD8D8, game::ShowButtonClashes2P(g))
SBX_OPTIONS_CALL(821BEA20, game::ShowControllerButtonClashes(g))
SBX_OPTIONS_CALL(821BDBC0, game::ShowAnalogClashes(g))   // Options::ShowAnalogClashes
SBX_OPTIONS_CALL(821BDE40, game::ShowAnalogClashes2P(g))
SBX_OPTIONS_CALL(821BECA0, game::ShowControllerAnalogClashes(g))
SBX_OPTIONS_CALL(821BC7E8, game::ShowHudValues())        // Options::ShowHudValues
SBX_OPTIONS_CALL(821C3180, game::SetUpCategoryPage(g))   // Options::SetUpCategoryPage
SBX_OPTIONS_CALL(821C3350, game::SetUpHudPage(g))        // Options::SetUpHudPage
SBX_OPTIONS_CALL(821C3570, game::SetUpSoundPage(g))      // Options::SetUpSoundPage
SBX_OPTIONS_CALL(821C3770, game::SetUpSlidersPage(g))    // Options::SetUpSlidersPage
SBX_OPTIONS_CALL(821C38F0, game::SetUpSlidersPage2P(g))
SBX_OPTIONS_CALL(821C3B20, game::SetUpButtonsPage(g))    // Options::SetUpButtonsPage
SBX_OPTIONS_CALL(821C3C50, game::SetUpButtonsPage2P(g))
SBX_OPTIONS_CALL(821C3D70, game::SetUpAnalogPage(g))     // Options::SetUpAnalogPage
SBX_OPTIONS_CALL(821C3EA0, game::SetUpAnalogPage2P(g))
SBX_OPTIONS_CALL(821C4760, game::SetUpControllerPage0(g))  // ControllerOptions::SetUpPage0
SBX_OPTIONS_CALL(821C47E8, game::SetUpControllerPage1(g))
SBX_OPTIONS_CALL(821C4900, game::SetUpControllerPage2(g))
SBX_OPTIONS_CALL(821BABB8, game::CategoryPage(g))        // Options::CategoryPage (page 0)
SBX_OPTIONS_CALL(821B84A0, game::StopMusicPreview(g))    // Options::StopMusicPreview (page 11)
SBX_OPTIONS_CALL(821B8580, game::PlayMusicPreview(g))    // Options::PlayMusicPreview (page 12)
SBX_OPTIONS_CALL(821B8810, game::LeaveSoundPage(g))      // Options::LeaveSoundPage (page 13)
SBX_OPTIONS_CALL(821C6728, game::OptionsUpdate(g))       // Options::Update
SBX_OPTIONS_CALL(821BF440, game::ShowCareerInfo(g))      // Options::ShowCareerInfo
SBX_OPTIONS_CALL(821BB548, game::SetUpOptionsMovie(g))   // Options::SetUpMovie
// r3 the dispatcher.
SBX_OPTIONS_CALL(821C5498, game::SavePage(g, At<game::MessageDispatcher>(ctx.r3.u32)))
SBX_OPTIONS_CALL(821BB780, game::Category6Page(g, At<game::MessageDispatcher>(ctx.r3.u32)))
// r4 the dispatcher (r3 the machine, unread).
SBX_OPTIONS_CALL(821C6630, game::OptionsDraw(g, At<game::MessageDispatcher>(ctx.r4.u32)))

// r3 a value.
SBX_OPTIONS_CALL(821BC770, game::SetCategoryArrow(ctx.r3.s32))  // Options::SetCategoryArrow
SBX_OPTIONS_CALL(821BC9F8, game::SetHudArrow(ctx.r3.s32))       // Options::SetHudArrow
SBX_OPTIONS_CALL(821BCCB0, game::SetSoundArrow(ctx.r3.s32))     // Options::SetSoundArrow
SBX_OPTIONS_CALL(821BD2D0, game::SetSlidersArrow(ctx.r3.s32))   // Options::SetSlidersArrow
SBX_OPTIONS_CALL(821BD470, game::SetSlidersArrow2P(ctx.r3.s32))
SBX_OPTIONS_CALL(821BCE38, game::ShowMusicName(g, ctx.r3.s32))  // Options::ShowMusicName
SBX_OPTIONS_CALL(821BD600, game::ShowButtonPicture(ctx.r3.s32))  // Options::ShowButtonPicture
SBX_OPTIONS_CALL(821BDB58, game::ShowAnalogPicture(ctx.r3.s32))  // Options::ShowAnalogPicture
// r3 a group, r4 a value.
SBX_OPTIONS_CALL(8220E420, game::ShowVolumeBar(GroupArgument(ctx.r3), ctx.r4.s32))
SBX_OPTIONS_CALL(821BCA70, game::ShowVolumeNumber(g, GroupArgument(ctx.r3), ctx.r4.s32))
SBX_OPTIONS_CALL(821BCE90, game::ShowSlider(g, GroupArgument(ctx.r3), ctx.r4.s32))
SBX_OPTIONS_CALL(821BCF50, game::ShowSliderMark(GroupArgument(ctx.r3), ctx.r4.s32))
// Options::ResetNode: r3 the sub-scene, r4 the child.
SBX_OPTIONS_CALL(821BDFA0, game::ResetNode(ctx.r3.s32, ctx.r4.s32))
// Options::ShowPrompts: r3, r5, r7 the first pictures, r4, r6, r8 the second.
SBX_OPTIONS_CALL(821BF5B8, game::ShowPrompts({ctx.r3.s32, ctx.r5.s32, ctx.r7.s32},
                                             {ctx.r4.s32, ctx.r6.s32, ctx.r8.s32}))

// Answers in r3.
#define SBX_OPTIONS_ANSWER(address, call)  \
  extern "C" REX_FUNC(sub_##address) {     \
    SBX_OPTIONS_PAGES_FALLBACK(sub_##address) \
    ctx.r3.u64 = (call) ? 1 : 0;           \
  }
SBX_OPTIONS_ANSWER(821BC938, game::StepHud())                          // Options::StepHud
SBX_OPTIONS_ANSWER(821BCFD0, game::StepSliders())                      // Options::StepSliders
SBX_OPTIONS_ANSWER(821B8C98, game::IsButtonTaken(ctx.r3.s32))          // Options::IsButtonTaken
SBX_OPTIONS_ANSWER(821B9930, game::IsControllerButtonTaken(ctx.r3.s32))
// The steps: r3 the started word.
SBX_OPTIONS_ANSWER(821BB920, game::OptionsWait(g, At<u32_be>(ctx.r3.u32)))       // Options::Wait
SBX_OPTIONS_ANSWER(821C55C0, game::OptionsFadeIn(g, At<u32_be>(ctx.r3.u32)))     // Options::FadeIn
SBX_OPTIONS_ANSWER(821BB9C0, game::OpenCategories(g, At<u32_be>(ctx.r3.u32), true))
SBX_OPTIONS_ANSWER(821BBB08, game::OpenCategories(g, At<u32_be>(ctx.r3.u32), false))
SBX_OPTIONS_ANSWER(821C56C8, game::OpenCategory(g, At<u32_be>(ctx.r3.u32)))      // Options::OpenCategory
SBX_OPTIONS_ANSWER(821BBBD8, game::OptionsFadeOut(g, At<u32_be>(ctx.r3.u32)))    // Options::FadeOut
SBX_OPTIONS_ANSWER(821BBC80, game::EnterHud(g, At<u32_be>(ctx.r3.u32)))          // Options::EnterHud
SBX_OPTIONS_ANSWER(821BBD58, game::ChangeHudValue(g, At<u32_be>(ctx.r3.u32)))
SBX_OPTIONS_ANSWER(821C5B20, game::CloseHud(g, At<u32_be>(ctx.r3.u32)))          // Options::CloseHud
SBX_OPTIONS_ANSWER(821BBE60, game::EnterSound(g, At<u32_be>(ctx.r3.u32)))        // Options::EnterSound
SBX_OPTIONS_ANSWER(821C5C50, game::CloseSound(g, At<u32_be>(ctx.r3.u32)))        // Options::CloseSound
SBX_OPTIONS_ANSWER(821BBEF8, game::EnterNamed(g, At<u32_be>(ctx.r3.u32), 226))   // Options::EnterSliders
SBX_OPTIONS_ANSWER(821C5DA8, game::CloseSliders(g, At<u32_be>(ctx.r3.u32), 226, 6))
SBX_OPTIONS_ANSWER(821BBF90, game::EnterNamed(g, At<u32_be>(ctx.r3.u32), 341))   // EnterSliders2P
SBX_OPTIONS_ANSWER(821C5EF8, game::CloseSliders(g, At<u32_be>(ctx.r3.u32), 341, 7))
SBX_OPTIONS_ANSWER(821BC028, game::EnterButtons(g, At<u32_be>(ctx.r3.u32)))      // Options::EnterButtons
SBX_OPTIONS_ANSWER(821C6048, game::CloseList(g, At<u32_be>(ctx.r3.u32), 8))      // CloseButtons
SBX_OPTIONS_ANSWER(821BC170, game::EnterNamed(g, At<u32_be>(ctx.r3.u32), 510))   // EnterButtons2P
SBX_OPTIONS_ANSWER(821BC208, game::MoveListCursor2P(g, At<u32_be>(ctx.r3.u32), 13, 510, 459, 526))
SBX_OPTIONS_ANSWER(821C6130, game::CloseList2P(g, At<u32_be>(ctx.r3.u32), 13, 510, 526, 9))
SBX_OPTIONS_ANSWER(821BC3E0, game::EnterAnalog(g, At<u32_be>(ctx.r3.u32)))       // Options::EnterAnalog
SBX_OPTIONS_ANSWER(821C6258, game::CloseList(g, At<u32_be>(ctx.r3.u32), 12))     // CloseAnalog
SBX_OPTIONS_ANSWER(821BC500, game::EnterNamed(g, At<u32_be>(ctx.r3.u32), 749))   // EnterAnalog2P
SBX_OPTIONS_ANSWER(821BC598, game::MoveListCursor2P(g, At<u32_be>(ctx.r3.u32), 7, 749, 698, 765))
SBX_OPTIONS_ANSWER(821C6340, game::CloseList2P(g, At<u32_be>(ctx.r3.u32), 7, 749, 765, 13))
SBX_OPTIONS_ANSWER(821BEE00, ChangeDialog(g, At<u32_be>(ctx.r3.u32), &game::OptionsScreen::load_dialog_shown, &game::OptionsScreen::load_dialog, 841))
SBX_OPTIONS_ANSWER(821BEF00, MoveDialogCursor(g, At<u32_be>(ctx.r3.u32), 843, true))
SBX_OPTIONS_ANSWER(821BEFA0, ChangeDialog(g, At<u32_be>(ctx.r3.u32), &game::OptionsScreen::save_dialog_shown, &game::OptionsScreen::save_dialog, 857))
SBX_OPTIONS_ANSWER(821BF0A0, MoveDialogCursor(g, At<u32_be>(ctx.r3.u32), 859, false))

// Options::ShowSaveDialog and ShowCategory6Dialog: r3 the started word.
SBX_OPTIONS_ANSWER(821C4BE0, ShowLoadDialog(g, At<u32_be>(ctx.r3.u32)))
SBX_OPTIONS_ANSWER(821C4F38, ShowSaveDialog(g, At<u32_be>(ctx.r3.u32)))
SBX_OPTIONS_CALL(821C5288, game::SetUpLoadPage(g))  // Options::SetUpSavePage
SBX_OPTIONS_CALL(821C5390, game::SetUpSavePage(g))  // Options::SetUpCategory6Page

// Options::SetSaveDialogText and Note, SetCategory6DialogText and Note: r3
// the string, r4 to r10 its arguments, spilled into the caller's frame as
// the game's variadic setters do.
#define SBX_OPTIONS_DIALOG_TEXT(address, function, dialog)                                \
  extern "C" REX_FUNC(sub_##address) {                                                    \
    SBX_OPTIONS_PAGES_FALLBACK(sub_##address)                                             \
    const uint32_t args = game::SpillTextArguments(                                       \
        ctx.r1.u32 + game::kSpilledArguments,                                            \
        {ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64}); \
    function(g, dialog, ctx.r3.u32, args);                                                \
  }
SBX_OPTIONS_DIALOG_TEXT(821BF2C0, SetDialogQuestion, kLoadDialog)
SBX_OPTIONS_DIALOG_TEXT(821BF3A0, SetDialogNote, kLoadDialog)
SBX_OPTIONS_DIALOG_TEXT(821BF140, SetDialogQuestion, kSaveDialog)
SBX_OPTIONS_DIALOG_TEXT(821BF220, SetDialogNote, kSaveDialog)
