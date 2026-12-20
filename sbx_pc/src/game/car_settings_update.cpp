// The garage's car settings screen: Update and its steps for opening and
// closing the setting groups and pages, and the group pages' set-ups.
// The steps take their started word and
// answer true once done.

#include "base/settings.h"
#include "game/car_settings.h"
#include "game/car_spec.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/garage_stage.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"
#include "game/ui_movie_text.h"
#include "renderer/buffers.h"
#include "subtick/per_frame_logic.h"

#include <iterator>


namespace {

using game::CarSettingsData;
using game::FinishNamed;
using game::MenuCursor;
using game::MovieGroup;
using game::MovieNode;
using game::MoviePicture;
using game::PlayNamed;
using game::ScreenPages;
using game::UiMovie;
using guest::At;
using guest::Guest;
using guest::u32_be;


constexpr uint32_t kMovie = 3;

// The garage stage's holder (its +0 the stage).
constexpr uint32_t kGarageStage = 0x826C7E88;

// .rdata.
constexpr uint32_t kFadePasses = 0x82001BE4;  // 5
constexpr float kGearStep = 1.0f;             // 0x82000A20: a gear's range either side of stock.
constexpr float kGearMax = 9.9999f;           // 0x8200A458 (bits 0x411FFF97)
constexpr float kGearMin = 0.5f;              // 0x82001BDC
constexpr float kFinalDriveMin = 2.5f;        // 0x8200262C
constexpr float kFinalDriveMax = 6.0f;        // 0x82002C90
constexpr float kOpenedTime = 10.0f;          // 0x82001FB0: named 245 and 247's end.

CarSettingsData* Data() { return At<CarSettingsData>(*At<u32_be>(game::kCarSettingsData)); }
ScreenPages* Pages() { return At<ScreenPages>(*At<u32_be>(game::kCarSettingsPages)); }
MenuCursor* Cursor() { return At<MenuCursor>(*At<u32_be>(game::kCarSettingsCursor)); }
UiMovie* Movie() { return game::FindMovie(kMovie); }
uint32_t StandStage() { return *At<u32_be>(*At<u32_be>(kGarageStage)); }

uint32_t Run(Guest& g, UiMovie* movie) { return game::RunMovie(g, movie); }

void PlayNamedLooped(Guest& g, UiMovie* movie, int32_t named) {
  PlayNamed(g, movie, named, 1);
  game::LoopNamed(movie, named);
}

// UiMovie::NamedAnimationTime (sub_8211BCE8): where a named animation is.
double NamedTime(Guest& g, UiMovie* movie, int32_t named) {
  g.ctx.f1.f64 = game::UiMovieNamedAnimationTime(movie, named);
  return g.ctx.f1.f64;
}

// UiMovie::ScrollText (sub_8211C740) and RestartTextScroll (sub_8211C7C8) on
// scene 9's help line, with the help text between.
void SetHelp(Guest& g, UiMovie* movie, uint32_t string) {
  UiMovieScrollText(g, movie, 9, 0u, 1u);
  game::SetSceneText(g, movie, 9, 0, string);
  UiMovieRestartTextScroll(g, movie, 9, 0u);
}

// The screen's stack of rows (the list rows that led to the page shown).
void PushRow(CarSettingsData* data, uint32_t row) {
  const uint32_t depth = data->stack_count;
  data->stack_count = depth + 1;
  *guest::Element<u32_be>(guest::AddressOf(data->stack), depth) = row;
}

// The cursor reset for a group's list (rows 0 to `last_row`, wrapping), then
// the row it was opened from popped back into it.
void ResetGroupCursor(int32_t last_row) {
  MenuCursor* cursor = Cursor();
  cursor->wraps = 1;
  cursor->last_row = last_row;
  cursor->first_row = 0;
  cursor->row = 0;
  cursor->previous_row = 0;
  cursor->moved = 0;
  cursor->wrapped = 0;
  cursor->unknown_48 = 0;
  cursor->unknown_52 = 0;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
  cursor->shoulders_step_rows = 0;
  CarSettingsData* data = Data();
  const uint32_t depth = data->stack_count - 1;
  data->stack_count = depth;
  const uint32_t row = *guest::Element<u32_be>(guest::AddressOf(data->stack), depth);
  const int32_t previous = cursor->row;
  cursor->row = int32_t(row);
  cursor->previous_row = previous;
}

// The highlight bar of a group's list (child 0 of `scene`) on the cursor's
// row, 40 units a row.
int32_t PlaceGroupHighlight(UiMovie* movie, int32_t scene) {
  const int32_t row = Cursor()->row;
  const float y = float(row * 40);
  game::UiMovieFindNode(movie, scene, 0)->y = y;
  return row;
}

// A group's rows' texts: scene's children from 5, strings from `first`. The
// group is the live scene's node `scene` (FindNode(-1, scene), as the original).
void SetGroupRows(Guest& g, UiMovie* movie, int32_t scene, int32_t rows, uint32_t first) {
  game::ClearGroupTexts(g, reinterpret_cast<MovieGroup*>(game::UiMovieFindNode(movie, -1, scene)));
  for (int32_t i = 0; i < rows; i++) {
    game::SetSceneText(g, movie, scene, uint32_t(5 + i), first + uint32_t(i));
  }
}

}  // namespace

namespace game {

// ---- The group pages' set-ups

// CarSettings::SetUpTopList (sub_821B2580): the top list (scene 14) on the
// row it was left from, its rows and help (strings 908, 909, 912 for a group
// the car's parts don't allow).
void SetUpCarSettingsTop(Guest& g) {
  guest::StackFrame frame(g.ctx, 160);
  UiMovie* movie = Movie();
  ResetGroupCursor(int32_t(Data()->top_items) - 1);
  const int32_t row = PlaceGroupHighlight(movie, 14);
  SetGroupRows(g, movie, 14, int32_t(Data()->top_items), 144);
  reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, 5, 1))->texture_entry = uint32_t(row);
  reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, 5, 0))->texture_entry = uint32_t(row);
  UiMovieScrollText(g, movie, 9, 0u, 1u);
  const CarSettingsData* data = Data();
  uint32_t help = 0;
  if (row == 0 && data->has_gears == 0 && data->has_differential == 0) {
    help = 912;
  } else if (row == 2 && data->has_suspension == 0) {
    help = 909;
  } else if (row == 1 && data->has_suspension == 0) {
    help = 908;
  } else {
    help = uint32_t(Cursor()->row) + 867;
  }
  SetSceneText(g, movie, 9, 0, help);
  UiMovieRestartTextScroll(g, movie, 9, 0u);
  Data()->unknown_740 = 0;
}

// CarSettings::SetUpGroup1 (sub_821B27B0): the gears and pages 9, 10 (scene
// 15); the working gears, final drive and pages 9 and 10 from the applied;
// each gear's bounds, 1 either side of stock within 0.5 to 9.9999, the final
// drive's 2.5 to 6.
void SetUpCarSettingsGroup1(Guest& g) {
  guest::StackFrame frame(g.ctx, 224);
  UiMovie* movie = Movie();
  ResetGroupCursor(2);
  const int32_t row = PlaceGroupHighlight(movie, 15);
  CarSettingsData* data = Data();
  renderer::Memcpy(g, guest::AddressOf(&data->working), guest::AddressOf(&data->applied), 44u);  // memcpy
  SetGroupRows(g, movie, 15, 3, 149);
  uint32_t help = uint32_t(row) + 890;
  if (row == 1 && Data()->has_differential == 0) {
    help = 913;
  } else if (row == 2 && Data()->has_differential == 0) {
    help = 914;
  }
  SetHelp(g, movie, help);

  data = Data();
  float stock[7];
  for (int i = 0; i < 6; i++) {
    stock[i] = data->stock.gears[i];
  }
  stock[6] = data->stock.final_drive;
  for (int i = 0; i < 7; i++) {
    game::GearBounds& bounds = data->gear_bounds[i];
    if (i < 6) {
      const float max = stock[i] + kGearStep;
      bounds.max = max;
      if (!(max <= kGearMax)) {
        bounds.max = kGearMax;
      }
      const float min = stock[i] - kGearStep;
      bounds.min = min;
      if (!(min >= kGearMin)) {
        bounds.min = kGearMin;
      }
    } else {
      bounds.max = kFinalDriveMax;
      bounds.min = kFinalDriveMin;
    }
    bounds.range = float(bounds.max) - float(bounds.min);
  }
}

// CarSettings::SetUpGroup2 (sub_821B2A60): pages 11 and 12; their working
// values from the applied.
void SetUpCarSettingsGroup2(Guest& g) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = Movie();
  ResetGroupCursor(1);
  const int32_t row = PlaceGroupHighlight(movie, 15);
  CarSettingsData* data = Data();
  for (int i = 0; i < 2; i++) {
    data->working.page_11[i] = int32_t(data->applied.page_11[i]);
    data->working.page_12[i] = int32_t(data->applied.page_12[i]);
  }
  SetGroupRows(g, movie, 15, 2, 152);
  SetHelp(g, movie, uint32_t(row) + 893);
}

// CarSettings::SetUpGroup3 (sub_821B2BF0): pages 13 to 16.
void SetUpCarSettingsGroup3(Guest& g) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = Movie();
  ResetGroupCursor(3);
  const int32_t row = PlaceGroupHighlight(movie, 15);
  CarSettingsData* data = Data();
  renderer::Memcpy(g, guest::AddressOf(&data->working.page_13),
                   guest::AddressOf(&data->applied.page_13), 32u);  // memcpy
  SetGroupRows(g, movie, 15, 4, 154);
  SetHelp(g, movie, uint32_t(row) + 895);
}

// The help of group 4's rows: 910 without a wing on row 0, 911 on row 4 for
// a car not driven at both ends.
uint32_t Group4Help(int32_t row) {
  if (row == 0) {
    if (Data()->has_wing == 0) {
      return 910;
    }
  } else if (row == 4) {
    if (Data()->drive_type != 4) {
      return 911;
    }
  }
  return uint32_t(row) + 899;
}

// CarSettings::SetUpGroup4 (sub_821B2D60): pages 17 to 21 (scene 15).
void SetUpCarSettingsGroup4(Guest& g) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = Movie();
  ResetGroupCursor(4);
  const int32_t row = PlaceGroupHighlight(movie, 15);
  CarSettingsData* data = Data();
  renderer::Memcpy(g, guest::AddressOf(&data->working.page_17),
                   guest::AddressOf(&data->applied.page_17), 24u);  // memcpy
  SetGroupRows(g, movie, 15, 5, 158);
  SetHelp(g, movie, Group4Help(row));
}

// CarSettings::SetUpCourses (sub_821B2F10): the test run's courses (scene
// 14); a course's times shown (sub_821AD060) and the list's (sub_821AD130).
void SetUpCarSettingsCourses(Guest& g) {
  // The courses' times are listed on the original's frame and indexed by the
  // row unchecked (a row past 3 reads the frame beyond them, as there).
  guest::StackFrame frame(g.ctx, 160);
  UiMovie* movie = Movie();
  ResetGroupCursor(3);
  const int32_t row = PlaceGroupHighlight(movie, 14);
  CarSettingsData* data = Data();
  renderer::Memcpy(g, guest::AddressOf(&data->working.page_17),
                   guest::AddressOf(&data->applied.page_17), 24u);  // memcpy
  SetGroupRows(g, movie, 14, 4, 163);
  SetHelp(g, movie, uint32_t(row) + 904);
  if (row != 0) {
    u32_be* courses = At<u32_be>(frame.Local(80));
    for (int i = 0; i < CarSettingsData::kCourses; i++) {
      courses[i] = guest::AddressOf(&Data()->times[i][0]);
    }
    game::ShowCourseTimes(g, At<game::CarSettingsTime>(*At<u32_be>(frame.Local(80) + uint32_t(row - 1) * 4)));
  }
  game::ShowCourseRows();
}

}  // namespace game

namespace {

using game::kNoPage;

// The group set-ups by number (0 the top list, 5 the courses).
void SetUpGroup(Guest& g, int group) {
  switch (group) {
    case 0: game::SetUpCarSettingsTop(g); break;
    case 1: game::SetUpCarSettingsGroup1(g); break;
    case 2: game::SetUpCarSettingsGroup2(g); break;
    case 3: game::SetUpCarSettingsGroup3(g); break;
    case 4: game::SetUpCarSettingsGroup4(g); break;
    default: game::SetUpCarSettingsCourses(g); break;
  }
}

// The top list's rows' highlights are named 56 on; a group list's 17 on.
constexpr int32_t kTopHighlights = 56;
constexpr int32_t kGroupHighlights = 17;

// Steps 9, 13, 17 and 21: a group closed back to the top list. The group's
// highlight ended, its close (`named`) played and the top list set up; once
// the movie has run, transition 3 to page 0 and the top list's input
// (sub_821AB9A0). Never done (the transition replaces it).
bool CloseGroup(Guest& g, u32_be* started, int32_t named) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  if (*started == 0) {
    FinishNamed(g, movie, Cursor()->row + kTopHighlights);
    PlayNamed(g, movie, named);
    game::SetUpCarSettingsTop(g);
    *started = 1;
  }
  if (Run(g, movie) == 0) {
    game::StartTransition(Pages(), 3, kNoPage, 0);
    Pages()->unknown_24 = 0;
    game::ShowTopPageLocks(g);
  }
  return false;
}

// What a group's opening shows once set up (the bars and marks of its
// first page), and what runs once it has opened.
struct GroupOpening {
  int32_t named;
  int group;
  Guest::Function* shown[4];
};

// Steps 6, 10, 14 and 18: a group opened from the top list. The top list's
// highlight ended, the opening played, the row and 0 pushed, the group set
// up and its first page's bars shown. Done once the movie has run.
bool OpenGroupStart(Guest& g, u32_be* started, const GroupOpening& opening, UiMovie* movie) {
  if (*started != 0) {
    return false;
  }
  const int32_t row = Cursor()->row;
  FinishNamed(g, movie, row + kGroupHighlights);
  PlayNamed(g, movie, opening.named);
  PushRow(Data(), uint32_t(row));
  PushRow(Data(), 0);
  SetUpGroup(g, opening.group);
  for (Guest::Function* call : opening.shown) {
    if (call != nullptr) {
      g.Call(call);
    }
  }
  return true;
}

// Step 6: the gears' group (page 8's bars and marks).
bool OpenGearGroup(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  static constexpr GroupOpening kOpening = {
      199, 1, {sub_821ABB20, sub_821ABD88, sub_821ABF20, sub_821AC008}};
  if (OpenGroupStart(g, started, kOpening, movie)) {
    *started = 1;
  }
  const bool done = Run(g, movie) == 0;
  if (done) {
    game::ShowGroupPage1Locks(g);
  }
  return done;
}

// Steps 10 and 14: groups 2 and 3; the garage stage told `command` once
// opened (not in the parking area); group 2 marks the stand car to refit.
bool OpenStandGroup(Guest& g, u32_be* started, const GroupOpening& opening, uint32_t command,
                    bool refit) {
  guest::StackFrame frame(g.ctx, refit ? 144 : 128);
  UiMovie* movie = Movie();
  if (OpenGroupStart(g, started, opening, movie)) {
    *started = 1;
  }
  const bool done = Run(g, movie) == 0;
  if (done && Data()->in_parking_area != 1) {
    if (refit) {
      Data()->unknown_740 = 1;
    }
    game::GarageStageCommand(g, At<game::GarageStageHolder>(StandStage()), command);  // GarageStage::Command
  }
  return done;
}

// Step 18: group 4, its locked rows grayed once opened.
bool OpenGroup4(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  static constexpr GroupOpening kOpening = {
      229, 4, {sub_821ACBF0, sub_821ACC60, sub_821ACCC0, nullptr}};
  if (OpenGroupStart(g, started, kOpening, movie)) {
    *started = 1;
  }
  const bool done = Run(g, movie) == 0;
  if (done) {
    game::ShowGroupLocks(g);
  }
  return done;
}

// Steps 1: the screen opened: the top list's opening (named 197, 198 and 11
// looping), the fade in and the top list. Done once the movie has run and
// the fades have ended; the top list's input (sub_821AB9A0) once it has run.
bool OpenScreen(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayNamed(g, movie, 197, 1);
    PlayNamedLooped(g, movie, 198);
    PlayNamedLooped(g, movie, 11);
    game::ScreenFadesFadeIn(int32_t(*At<u32_be>(kFadePasses)), 0, 0, 0, 0);
    game::SetUpCarSettingsTop(g);
    *started = 1;
  }
  const bool ran = Run(g, movie) == 0;
  if (ran) {
    game::ShowTopPageLocks(g);
  }
  const game::ScreenFades& fades = game::TheScreenFades();
  return ran && (int32_t(fades.out_count[0]) | int32_t(fades.in_count[0])) == 0;
}

// What closes a setting page back to its group's list.
struct PageClosing {
  int32_t apply_row;   // The row whose highlight is the apply choice's.
  int32_t highlights;  // The first of the rows' highlights.
  int32_t named;       // The close.
  int group;
  int32_t transition;
  int32_t page;
  Guest::Function* after;  // Run once it has closed (nullptr none).
  uint32_t frame_bytes;    // The original's frame.
};

// Steps 31, 36, 41, 46, 51, 56, 61, 66, 71, 76, 81, 86 and 96: a setting page
// closed back to its group. The row's highlight ended (the apply choice's on
// the apply row), the close played and the group set up; once the movie has
// run, the transition to the group's page. Never done.
bool ClosePage(Guest& g, u32_be* started, const PageClosing& closing) {
  guest::StackFrame frame(g.ctx, closing.frame_bytes);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    if (row != closing.apply_row) {
      FinishNamed(g, movie, row + closing.highlights);
    } else {
      game::HideApplyChoice(g, Data()->apply_choice);
    }
    PlayNamed(g, movie, closing.named);
    SetUpGroup(g, closing.group);
    *started = 1;
  }
  if (Run(g, movie) == 0) {
    game::StartTransition(Pages(), closing.transition, kNoPage, closing.page);
    Pages()->unknown_24 = 0;
    if (closing.after == sub_821ACB58) {
      game::ShowGroupLocks(g);
    } else if (closing.after != nullptr) {
      g.Call(closing.after);
    }
  }
  return false;
}

// Steps 82, 85, 87 and 90: a setting page opened from its group (the row's
// highlight ended, the page's opening played, the row pushed and the page's
// set-up run); done once the movie has run.
bool OpenPage(Guest& g, u32_be* started, int32_t named, Guest::Function* set_up) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    FinishNamed(g, movie, row + kTopHighlights);
    PlayNamed(g, movie, named);
    PushRow(Data(), uint32_t(row));
    g.Call(set_up);
    *started = 1;
  }
  return Run(g, movie) == 0;
}

// Step 22: the courses opened from the top list (named 245 and the list's
// 101 looping, 249 ended after a test run); the courses set up once 245 has
// reached its end.
bool OpenCourses(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    FinishNamed(g, movie, row + kGroupHighlights);
    PlayNamed(g, movie, 245);
    PlayNamed(g, movie, 101);
    game::LoopNamed(movie, 101);
    if (Data()->unknown_756 != 0) {
      PlayNamed(g, movie, 249, 1);
      FinishNamed(g, movie, 249);
    }
    PushRow(Data(), uint32_t(row));
    PushRow(Data(), 0);
    *started = 1;
  }
  const bool done = Run(g, movie) == 0;
  if (NamedTime(g, movie, 245) == double(kOpenedTime)) {
    game::SetUpCarSettingsCourses(g);
  }
  return done;
}

// Step 25: the courses closed back to the top list (named 246, or 247 after
// the course's own close, row + 102); the top list set up once either has
// reached its end; once the movie has run, transition 3 to page 0 and the
// top list's input. Never done.
bool CloseCourses(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    Data()->unknown_756 = uint32_t(row);
    FinishNamed(g, movie, row + kGroupHighlights);
    FinishNamed(g, movie, 101);
    if (row == 0) {
      PlayNamed(g, movie, 246);
    } else {
      FinishNamed(g, movie, row + 102);
      PlayNamed(g, movie, 247);
    }
    *started = 1;
  }
  const bool ran = Run(g, movie) == 0;
  if (NamedTime(g, movie, 247) == double(kOpenedTime) ||
      NamedTime(g, movie, 246) == double(kOpenedTime)) {
    game::SetUpCarSettingsTop(g);
  }
  if (ran) {
    game::StartTransition(Pages(), 3, kNoPage, 0);
    Pages()->unknown_24 = 0;
    game::ShowTopPageLocks(g);
  }
  return false;
}

// Step 26: back from a test run straight onto the courses (named 5 and 250,
// the top list's 197 ended, 198, 11 and 101 looping, 249 ended after a
// course), the fade in; row 4 and 0 pushed and the courses set up. Once the
// movie has run, named 94 looping; done then.
bool ReturnToCourses(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayNamed(g, movie, 5, 1);
    FinishNamed(g, movie, 197);
    game::ScreenFadesFadeIn(int32_t(*At<u32_be>(kFadePasses)), 0, 0, 0, 0);
    PlayNamed(g, movie, 250);
    PlayNamedLooped(g, movie, 198);
    PlayNamedLooped(g, movie, 11);
    PlayNamed(g, movie, 101);
    game::LoopNamed(movie, 101);
    if (Data()->unknown_756 != 0) {
      PlayNamed(g, movie, 249, 1);
      FinishNamed(g, movie, 249);
    }
    PushRow(Data(), 4);
    PushRow(Data(), 0);
    game::SetUpCarSettingsCourses(g);
    *started = 1;
  }
  const bool done = Run(g, movie) == 0;
  if (done) {
    PlayNamed(g, movie, 94);
    game::LoopNamed(movie, 94);
  }
  return done;
}

// The setting pages' closings (CarSettings' steps 31 to 96).
constexpr PageClosing kCloseGear = {7, 134, 204, 1, 7, 1, sub_821ABA78, 128};
constexpr PageClosing kClosePage9 = {2, 149, 206, 1, 7, 1, sub_821ABA78, 128};
constexpr PageClosing kClosePage10 = {2, 149, 208, 1, 7, 1, sub_821ABA78, 128};
constexpr PageClosing kClosePage11 = {2, 159, 214, 2, 11, 2, nullptr, 112};
constexpr PageClosing kClosePage12 = {2, 159, 216, 2, 11, 2, nullptr, 112};
constexpr PageClosing kClosePage13 = {2, 174, 222, 3, 15, 3, nullptr, 128};
constexpr PageClosing kClosePage14 = {2, 174, 224, 3, 15, 3, nullptr, 128};
constexpr PageClosing kClosePage15 = {2, 174, 226, 3, 15, 3, nullptr, 128};
constexpr PageClosing kClosePage16 = {2, 159, 228, 3, 15, 3, nullptr, 128};
constexpr PageClosing kClosePage17 = {1, 186, 236, 4, 19, 4, sub_821ACB58, 112};
constexpr PageClosing kClosePage18 = {1, 186, 238, 4, 19, 4, sub_821ACB58, 112};
constexpr PageClosing kClosePage19 = {1, 186, 240, 4, 19, 4, sub_821ACB58, 112};
constexpr PageClosing kClosePage21 = {1, 194, 244, 4, 19, 4, sub_821ACB58, 112};

constexpr GroupOpening kOpenGroup2 = {209, 2, {sub_821AC440, sub_821AC4B0, sub_821AC530, nullptr}};
constexpr GroupOpening kOpenGroup3 = {217, 3, {sub_821AC6B0, sub_821AC758, sub_821AC7D8, nullptr}};

// A step not yet native (CarSettings' other steps, sub_821A9B00 to
// sub_821B1FC8): called with the started word.
template <Guest::Function* kStep>
bool Recompiled(Guest& g, u32_be* started) {
  return g.Call(kStep, started) != 0;
}

}  // namespace

namespace game {

bool RunCarSettingsStep(Guest& g, int32_t step, u32_be* started) {
  switch (step) {
    case 0: return CarSettingsWait(g, started);
    case 1: return OpenScreen(g, started);
    case 2: return Recompiled<sub_821A9B00>(g, started);
    case 3: return Recompiled<sub_821A9BE0>(g, started);
    case 4: return Recompiled<sub_821A9DE0>(g, started);
    case 5: return Recompiled<sub_821A9D38>(g, started);
    case 6: return OpenGearGroup(g, started);
    case 7: return Recompiled<sub_821AA148>(g, started);
    case 8: return Recompiled<sub_821AFB90>(g, started);
    case 9: return CloseGroup(g, started, 200);
    case 10: return OpenStandGroup(g, started, kOpenGroup2, 59, true);
    case 11: return Recompiled<sub_821AA278>(g, started);
    case 12: return Recompiled<sub_821AFE78>(g, started);
    case 13: return CloseGroup(g, started, 210);
    case 14: return OpenStandGroup(g, started, kOpenGroup3, 63, false);
    case 15: return Recompiled<sub_821AA278>(g, started);
    case 16: return Recompiled<sub_821B0058>(g, started);
    case 17: return CloseGroup(g, started, 218);
    case 18: return OpenGroup4(g, started);
    case 19: return Recompiled<sub_821AA308>(g, started);
    case 20: return Recompiled<sub_821B02B8>(g, started);
    case 21: return CloseGroup(g, started, 230);
    case 22: return OpenCourses(g, started);
    case 23: return Recompiled<sub_821AA440>(g, started);
    case 24: return Recompiled<sub_821B0618>(g, started);
    case 25: return CloseCourses(g, started);
    case 26: return ReturnToCourses(g, started);
    case 27: return Recompiled<sub_821B08C8>(g, started);
    case 28: return Recompiled<sub_821AA520>(g, started);
    case 29: return Recompiled<sub_821B0998>(g, started);
    case 30: return Recompiled<sub_821B0AE0>(g, started);
    case 31: return ClosePage(g, started, kCloseGear);
    case 32: return Recompiled<sub_821B0B70>(g, started);
    case 33: return Recompiled<sub_821AA5B0>(g, started);
    case 34: return Recompiled<sub_821B0DA0>(g, started);
    case 35: return Recompiled<sub_821B0C40>(g, started);
    case 36: return ClosePage(g, started, kClosePage9);
    case 37: return Recompiled<sub_821B0CD0>(g, started);
    case 38: return Recompiled<sub_821AA5B0>(g, started);
    case 39: return Recompiled<sub_821B0DA0>(g, started);
    case 40: return Recompiled<sub_821B0EE8>(g, started);
    case 41: return ClosePage(g, started, kClosePage10);
    case 42: return Recompiled<sub_821B0F78>(g, started);
    case 43: return Recompiled<sub_821AA6D0>(g, started);
    case 44: return Recompiled<sub_821B1048>(g, started);
    case 45: return Recompiled<sub_821B1190>(g, started);
    case 46: return ClosePage(g, started, kClosePage11);
    case 47: return Recompiled<sub_821B1220>(g, started);
    case 48: return Recompiled<sub_821AA6D0>(g, started);
    case 49: return Recompiled<sub_821B12F0>(g, started);
    case 50: return ShowBarsAndApplyRow(g, started, 12, 2);
    case 51: return ClosePage(g, started, kClosePage12);
    case 52: return Recompiled<sub_821B14C8>(g, started);
    case 53: return Recompiled<sub_821AA640>(g, started);
    case 54: return Recompiled<sub_821B16F8>(g, started);
    case 55: return Recompiled<sub_821B1598>(g, started);
    case 56: return ClosePage(g, started, kClosePage13);
    case 57: return Recompiled<sub_821B1628>(g, started);
    case 58: return Recompiled<sub_821AA640>(g, started);
    case 59: return Recompiled<sub_821B16F8>(g, started);
    case 60: return Recompiled<sub_821B1800>(g, started);
    case 61: return ClosePage(g, started, kClosePage14);
    case 62: return Recompiled<sub_821B1890>(g, started);
    case 63: return Recompiled<sub_821AA640>(g, started);
    case 64: return Recompiled<sub_821B16F8>(g, started);
    case 65: return Recompiled<sub_821B1960>(g, started);
    case 66: return ClosePage(g, started, kClosePage15);
    case 67: return Recompiled<sub_821B19F0>(g, started);
    case 68: return Recompiled<sub_821AA6D0>(g, started);
    case 69: return Recompiled<sub_821B1AC0>(g, started);
    case 70: return Recompiled<sub_821B1C00>(g, started);
    case 71: return ClosePage(g, started, kClosePage16);
    case 72: return Recompiled<sub_821B1C90>(g, started);
    case 73: return Recompiled<sub_821AA760>(g, started);
    case 74: return MoveApplyCursor(g, started, 186, 1);
    case 75: return Recompiled<sub_821B1E68>(g, started);
    case 76: return ClosePage(g, started, kClosePage17);
    case 77: return Recompiled<sub_821B1EF8>(g, started);
    case 78: return Recompiled<sub_821AA760>(g, started);
    case 79: return MoveApplyCursor(g, started, 186, 1);
    case 80: return Recompiled<sub_821B1FC8>(g, started);
    case 81: return ClosePage(g, started, kClosePage18);
    case 82: return OpenPage(g, started, 239, sub_821AB200);
    case 83: return Recompiled<sub_821AA760>(g, started);
    case 84: return MoveApplyCursor(g, started, 186, 1);
    case 85: return ShowBarsAndApplyRow(g, started, 19, 1);
    case 86: return ClosePage(g, started, kClosePage19);
    case 87: return OpenPage(g, started, 241, sub_821AB2D0);
    case 88: return Recompiled<sub_821AA640>(g, started);
    case 89: return Recompiled<sub_821B16F8>(g, started);
    case 90: return ShowBarsAndApplyRow(g, started, 20, 2);
    case 91: return CloseApplyList(g, started);
    case 92: return Recompiled<sub_821B2318>(g, started);
    case 93: return EnterList(g, started, 194);
    case 94: return MoveApplyCursor(g, started, 194, 1);
    case 95: return ShowBarsAndApplyRow(g, started, 21, 1);
    case 96: return ClosePage(g, started, kClosePage21);
    default:
      // Past the table (never started): the original calls a word of its
      // frame; this does nothing.
      return false;
  }
}

// CarSettings::Update (sub_821B4D30): the running step to its end (then the
// queued one or the next page), else the movie run (not on page 6); then
// the garage stand's car: reloaded for the selected garage car until its
// model is in, then stepped, drawn with the page's refit flag. A state the
// pages asked for (unknown_760, 21 none) is applied to the machine.
void UpdateCarSettings(Guest& g, FrontEndScreen* screen) {
  // Car objects handed to the stage on the original's frame.
  guest::StackFrame frame(g.ctx, 6592);
  constexpr uint32_t kSavedCar = 560;
  constexpr uint32_t kCar = 2528;

  UiMovie* movie = Movie();
  ScreenPages* pages = Pages();
  const int32_t step = pages->pending;
  if (step == kNoPage) {
    if (pages->page != 6) {
      Run(g, movie);
    }
  } else if (step < 0 || RunCarSettingsStep(g, step, &pages->unknown_24)) {
    FinishTransition(Pages());
  }

  CarSettingsData* data = Data();
  if (data->in_parking_area != 1) {
    if (data->unknown_744 == 0) {
      SavedCar& selected = SaveDataOf(0)->garage.Selected();
      renderer::Memcpy(g, frame.Local(kSavedCar), guest::AddressOf(&selected),
                       uint32_t(sizeof(SavedCar)));  // memcpy
      const Car* saved_car = At<Car>(frame.Local(kSavedCar));
      const uint32_t block = CarModelBlock(uint32_t(saved_car->car_id));  // CarModels::BlockOf
      Data()->unknown_744 = GarageStageReloadModel(g, At<GarageStageHolder>(StandStage()), block);  // GarageStage::ReloadModel
      if (Data()->unknown_744 != 0) {
        Car* car = At<Car>(frame.Local(kCar));
        race_setup::InitCar(g, car);
        renderer::Memcpy(g, guest::AddressOf(car), frame.Local(kSavedCar), SavedCar::kCarBytes);  // memcpy
        car->unknown_3888 = car->unknown_3888 | 1;
        RefreshCar(g, *car);
        GarageStageSetCar(g, At<GarageStageHolder>(StandStage()), guest::AddressOf(car), -1);  // GarageStage::SetCar
      }
    } else {
      GarageStageSetDrawWord(g, At<GarageStageHolder>(StandStage()), data->unknown_740 != 0 ? 1u : 0u);  // GarageStage::SetDrawWord
      subtick::PerFrameLogic_GarageStageStep(g, StandStage(), 0u, 0u);       // GarageStage::Step
    }
    data = Data();
  }
  const uint32_t state = data->unknown_760;
  if (state != 21) {
    screen->machine.state = state;
    Data()->unknown_760 = 21;
  }
}

}  // namespace game

#define SBX_CAR_SETTINGS_UPDATE_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                       \
  Guest g(ctx, base);                          \
  (void)g;

// CarSettings::Update: r3 the screen.
extern "C" GUEST_FUNC(sub_821B4D30) {
  SBX_CAR_SETTINGS_UPDATE_FALLBACK(sub_821B4D30)
  game::UpdateCarSettings(g, At<game::FrontEndScreen>(ctx.r3.u32));
}

// The group set-ups: no arguments.
#define SBX_CAR_SETTINGS_SET_UP(name, call)      \
  extern "C" GUEST_FUNC(name) {                  \
    SBX_CAR_SETTINGS_UPDATE_FALLBACK(name)       \
    call;                                        \
  }
SBX_CAR_SETTINGS_SET_UP(sub_821B2580, game::SetUpCarSettingsTop(g))
SBX_CAR_SETTINGS_SET_UP(sub_821B27B0, game::SetUpCarSettingsGroup1(g))
SBX_CAR_SETTINGS_SET_UP(sub_821B2A60, game::SetUpCarSettingsGroup2(g))
SBX_CAR_SETTINGS_SET_UP(sub_821B2BF0, game::SetUpCarSettingsGroup3(g))
SBX_CAR_SETTINGS_SET_UP(sub_821B2D60, game::SetUpCarSettingsGroup4(g))
SBX_CAR_SETTINGS_SET_UP(sub_821B2F10, game::SetUpCarSettingsCourses(g))
#undef SBX_CAR_SETTINGS_SET_UP

// The steps: r3 the started word.
#define SBX_CAR_SETTINGS_STEP(name, step)                              \
  extern "C" GUEST_FUNC(name) {                                        \
    SBX_CAR_SETTINGS_UPDATE_FALLBACK(name)                             \
    u32_be* started = At<u32_be>(ctx.r3.u32);                          \
    ctx.r3.u64 = game::RunCarSettingsStep(g, step, started) ? 1 : 0;   \
  }
SBX_CAR_SETTINGS_STEP(sub_821B3200, 1)
SBX_CAR_SETTINGS_STEP(sub_821B3328, 6)
SBX_CAR_SETTINGS_STEP(sub_821B3418, 9)
SBX_CAR_SETTINGS_STEP(sub_821B34F0, 10)
SBX_CAR_SETTINGS_STEP(sub_821B3600, 13)
SBX_CAR_SETTINGS_STEP(sub_821B36D8, 14)
SBX_CAR_SETTINGS_STEP(sub_821B37E8, 17)
SBX_CAR_SETTINGS_STEP(sub_821B38C0, 18)
SBX_CAR_SETTINGS_STEP(sub_821B39B0, 21)
SBX_CAR_SETTINGS_STEP(sub_821B3A88, 22)
SBX_CAR_SETTINGS_STEP(sub_821B3BE0, 25)
SBX_CAR_SETTINGS_STEP(sub_821B3D30, 26)
SBX_CAR_SETTINGS_STEP(sub_821B3F18, 31)
SBX_CAR_SETTINGS_STEP(sub_821B4010, 36)
SBX_CAR_SETTINGS_STEP(sub_821B4108, 41)
SBX_CAR_SETTINGS_STEP(sub_821B4200, 46)
SBX_CAR_SETTINGS_STEP(sub_821B4310, 51)
SBX_CAR_SETTINGS_STEP(sub_821B4420, 56)
SBX_CAR_SETTINGS_STEP(sub_821B4510, 61)
SBX_CAR_SETTINGS_STEP(sub_821B4600, 66)
SBX_CAR_SETTINGS_STEP(sub_821B46F0, 71)
SBX_CAR_SETTINGS_STEP(sub_821B47E0, 76)
SBX_CAR_SETTINGS_STEP(sub_821B48F0, 81)
SBX_CAR_SETTINGS_STEP(sub_821B2058, 82)
SBX_CAR_SETTINGS_STEP(sub_821B2128, 85)
SBX_CAR_SETTINGS_STEP(sub_821B4A00, 86)
SBX_CAR_SETTINGS_STEP(sub_821B21B8, 87)
SBX_CAR_SETTINGS_STEP(sub_821B2288, 90)
SBX_CAR_SETTINGS_STEP(sub_821B4C20, 96)
#undef SBX_CAR_SETTINGS_STEP
