// The garage's car settings screen: Update's steps (the pages' highlights,
// cursor moves and openings, the apply row and the list's moves) and their
// helpers (--native_tuning_pages, defined in tuning_pages.cpp). The steps
// take their started word and answer true once done; step numbers are
// Update's table's.

#include "base/settings.h"
#include "game/car_settings.h"
#include "game/front_end_movies.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/race_screens.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"

SBX_SETTING_DECLARE(bool, native_tuning_pages);

namespace {

using game::CarSettingsData;
using game::FinishNamed;
using game::LoopNamed;
using game::MenuCursor;
using game::MovieGroup;
using game::PlayNamed;
using game::ScreenPages;
using game::UiMovie;
using guest::At;
using guest::Guest;
using guest::u32_be;

bool On() { return SBX_GET(native_tuning_pages); }

constexpr uint32_t kMovie = 3;
constexpr uint32_t kGarageStage = 0x826C7E88;  // The garage stage's holder.

CarSettingsData* Data() { return At<CarSettingsData>(*At<u32_be>(game::kCarSettingsData)); }
ScreenPages* Pages() { return At<ScreenPages>(*At<u32_be>(game::kCarSettingsPages)); }
MenuCursor* Cursor() { return At<MenuCursor>(*At<u32_be>(game::kCarSettingsCursor)); }
UiMovie* Movie() { return game::FindMovie(kMovie); }

// UiMovie::Run (through Update's wrapper): 0 once the animation playing has
// ended.
uint32_t Run(Guest& g, UiMovie* movie) { return game::RunMovie(g, movie); }

void PlayNamedLooped(Guest& g, UiMovie* movie, int32_t named, uint32_t with_next = 0) {
  PlayNamed(g, movie, named, with_next);
  LoopNamed(movie, named);
}
void PlayNamedToEnd(Guest& g, UiMovie* movie, int32_t named) {
  PlayNamed(g, movie, named);
  FinishNamed(g, movie, named);
}

// A row the car can't use: its refusal (`first`) and the shake after it
// (`second`, backwards) played through.
void PlayLocked(Guest& g, UiMovie* movie, int32_t first, int32_t second) {
  PlayNamedToEnd(g, movie, first);
  PlayNamed(g, movie, second, 1, 1);
  FinishNamed(g, movie, second);
}

// GarageStage::Command (sub_8217DFF0) on the garage's stand.
void StandCommand(Guest& g, uint32_t command) {
  g.Call(sub_8217DFF0, *At<u32_be>(*At<u32_be>(kGarageStage)), command);
}

// The help line (scene 9's first child): scrolled back and given a string.
void ShowHelp(Guest& g, UiMovie* movie, uint32_t string) {
  game::SetSceneText(g, movie, 9, 0, string);
  g.Call(sub_8211C7C8, movie, 9, 0u);  // UiMovie::RestartTextScroll
}
void ResetHelp(Guest& g, UiMovie* movie, uint32_t string) {
  g.Call(sub_8211C740, movie, 9, 0u, 1u);  // UiMovie::ScrollText
  ShowHelp(g, movie, string);
}

// A page's cursor marker (`scene`'s first child) after a move: wrapping
// round puts it on the row at once, otherwise the down or up arrow plays.
void MoveMarker(Guest& g, UiMovie* movie, int32_t scene, int32_t row, int32_t previous,
                int32_t last, int32_t down, int32_t up) {
  if ((row == 0 && previous == last) || (previous == 0 && row == last)) {
    game::SetNodeY(movie, scene, 0, float(row * 40));
    return;
  }
  const int32_t moved = Cursor()->moved;
  if (moved == 1) {
    PlayNamed(g, movie, down, 1);
  } else if (moved == -1) {
    PlayNamed(g, movie, up, 1);
  }
}

// The apply row's choices' highlights (named 1 to 3) and its mark (4).
constexpr int32_t kApplyMark = 4;
constexpr uint32_t kApplyChoices = 3;

}  // namespace

namespace game {

// CarSettings::ShowApplyChoice: the choice's highlight, looping.
void ShowApplyChoice(Guest& g, uint32_t choice) {
  if (choice < kApplyChoices) {
    PlayNamedLooped(g, Movie(), int32_t(choice) + 1);
  }
}

// CarSettings::HideApplyChoice: the choice's highlight ended and the row's
// mark played to its end.
void HideApplyChoice(Guest& g, uint32_t choice) {
  UiMovie* movie = Movie();
  if (choice < kApplyChoices) {
    FinishNamed(g, movie, int32_t(choice) + 1);
  }
  PlayNamedToEnd(g, movie, kApplyMark);
}

// CarSettings::ResetPageRows: the screen's cursor on the first of a page's
// rows, the apply choice back to apply and the page's help line. With
// `stand_command` (not -1) the garage's stand is told it unless in the
// parking area.
void ResetPageRows(Guest& g, int32_t last_row, uint32_t help, int32_t stand_command = -1) {
  UiMovie* movie = Movie();
  MenuCursor* cursor = Cursor();
  cursor->first_row = 0;
  cursor->last_row = last_row;
  cursor->wraps = 1;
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
  Data()->apply_choice = 0;
  ResetHelp(g, movie, help);
  if (stand_command >= 0 && Data()->in_parking_area != 1) {
    StandCommand(g, uint32_t(stand_command));
  }
}

// CarSettings::ClearGroupTexts: the texts of a group's second child's
// children (counted from the group's).
void ClearGroupTexts(Guest& g, MovieGroup* group) {
  UiMovie* movie = Movie();
  const MovieGroup* list = reinterpret_cast<const MovieGroup*>(Child(group, 1));
  for (int32_t i = 0; i < list->child_count; i++) {
    MovieNode* node = Child(group, uint32_t(list->first_child + i));
    g.Call(sub_8211CE18, movie, node);  // UiMovie::ClearNodeText
  }
}

// CarSettings::ShowGroupLocks: node 15's gray-outs for the groups the car's
// parts don't allow (child 5 without a wing, child 9 unless the drive lets a
// page pick either end).
void ShowGroupLocks(Guest& g) {
  constexpr uint32_t kGray = 2;
  constexpr uint32_t kAnyDrive = 4;
  UiMovie* movie = Movie();
  if (Data()->has_wing == 0) {
    SetNodeColor(g, movie, 15, 5, kGray);
  }
  if (Data()->drive_type != kAnyDrive) {
    SetNodeColor(g, movie, 15, 9, kGray);
  }
}

// ---- The menu pages' steps

// Step 0, CarSettings::Wait: ten passes of the movie.
bool CarSettingsWait(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    Data()->unknown_704 = 0;
    *started = 1;
  }
  Run(g, movie);
  Data()->unknown_704 = Data()->unknown_704 + 1;
  return Data()->unknown_704 >= 10;
}

// Step 2: the top page shown, its first row highlighted when the car has
// gears or a differential to set.
bool ShowTopPage(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayNamedLooped(g, movie, 94);
    const CarSettingsData* data = Data();
    if (data->has_gears != 0 || data->has_differential != 0) {
      PlayNamedLooped(g, movie, 17);
    }
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// The top page's row highlights (named 17 on); rows the car can't use play
// the refusal.
bool TopRowAllowed(int32_t row) {
  const CarSettingsData* data = Data();
  switch (row) {
    case 0:
      return data->has_gears != 0 || data->has_differential != 0;
    case 1:
    case 2:
      return data->has_suspension != 0;
    default:
      return true;
  }
}

// Step 3: the top page's row highlighted again.
bool HighlightTopRow(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    if (!TopRowAllowed(row)) {
      PlayLocked(g, movie, 41, 42);
    } else {
      PlayNamedLooped(g, movie, row + 17, row == 0 ? 0 : 1);
    }
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 4: the top page's cursor moved: the highlight, the marker, the
// group's pictures (scene 5) and the help line.
bool MoveTopCursor(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t previous = Cursor()->previous_row;
    const int32_t row = Cursor()->row;
    FinishNamed(g, movie, previous + 17);
    bool allowed = TopRowAllowed(row);
    if (row == 4) {
      allowed = Data()->in_parking_area == 0;  // The test run.
    }
    if (!allowed) {
      PlayLocked(g, movie, 41, 42);
    } else {
      PlayNamedLooped(g, movie, row + 17, row == 0 ? 0 : 1);
    }
    for (int i = 0; i < 2; i++) {
      FinishNamed(g, movie, 28);
      FinishNamed(g, movie, 27);
    }
    MoveMarker(g, movie, 14, row, previous, int32_t(Data()->top_items) - 1, 28, 27);
    reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, 5, 1))->texture_entry = uint32_t(row);
    reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, 5, 0))->texture_entry = uint32_t(row);
    FinishNamed(g, movie, 5);
    PlayNamed(g, movie, 5);
    const CarSettingsData* data = Data();
    uint32_t help;
    if (row == 0 && data->has_gears == 0 && data->has_differential == 0) {
      help = 912;
    } else if (row == 2 && data->has_suspension == 0) {
      help = 909;
    } else if (row == 1 && data->has_suspension == 0) {
      help = 908;
    } else {
      help = uint32_t(Cursor()->row) + 867;
    }
    ShowHelp(g, movie, help);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 5: the screen faded out (layer 0, black); done once the fade has ended.
bool FadeOutCarSettings(Guest& g, u32_be* started) {
  constexpr int32_t kFadePasses = 15;  // [0x82001BE8]
  UiMovie* movie = Movie();
  if (*started == 0) {
    ScreenFadesFadeOut(kFadePasses, 0, 0, 0, 0);
    *started = 1;
  }
  Run(g, movie);
  const ScreenFades& fades = TheScreenFades();
  return (uint32_t(fades.out_count[0]) | uint32_t(fades.in_count[0])) == 0;
}

// Group page 1's rows: the gears (row 0), pages 9 and 10 by the differential.
bool Group1RowAllowed(uint32_t row) {
  return row == 0 ? Data()->has_gears != 0 : Data()->has_differential != 0;
}

// Step 7: group page 1's row highlighted (named 56 on).
bool HighlightGroup1Row(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t row = uint32_t(Cursor()->row);
    if (row < 3) {
      if (Group1RowAllowed(row)) {
        PlayNamedLooped(g, movie, int32_t(row) + 56);
      } else {
        PlayLocked(g, movie, 80, 81);
      }
    }
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// A group page's move: the previous row's highlight ended, the arrows (67
// down, 66 up) and the marker (scene 15).
void MoveGroupCursor(Guest& g, UiMovie* movie, int32_t row, int32_t previous, int32_t last) {
  FinishNamed(g, movie, 67);
  FinishNamed(g, movie, 66);
  MoveMarker(g, movie, 15, row, previous, last, 67, 66);
}

// A row's preview: its picture (`named`) and its page's bars and marks.
void ShowPreview(Guest& g, UiMovie* movie, int32_t named, int32_t page) {
  PlayNamed(g, movie, named);
  if (page == 8) {
    ShowCarSettingsGearBars(g);
    ShowCarSettingsGearMarks(g);
  } else {
    ShowCarSettingsBars(g, page);
    ShowCarSettingsMarks(g, page);
  }
}

// Step 8: group page 1's cursor moved (the gears' and pages 9 and 10's
// previews).
bool MoveGroup1Cursor(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t previous = Cursor()->previous_row;
    const int32_t row = Cursor()->row;
    FinishNamed(g, movie, previous + 56);
    if (uint32_t(row) < 3) {
      if (Group1RowAllowed(uint32_t(row))) {
        PlayNamedLooped(g, movie, row + 56, 1);
      } else {
        PlayLocked(g, movie, 80, 81);
      }
    }
    MoveGroupCursor(g, movie, row, previous, 2);
    FinishNamed(g, movie, 201);
    FinishNamed(g, movie, 202);
    switch (row) {
      case 0:
        ShowPreview(g, movie, 201, 8);
        break;
      case 1:
        ShowPreview(g, movie, 202, 9);
        break;
      case 2:
        ShowPreview(g, movie, 202, 10);
        break;
      default:
        break;
    }
    uint32_t help = uint32_t(row) + 890;
    if (row == 1 && Data()->has_differential == 0) {
      help = 913;
    } else if (row == 2 && Data()->has_differential == 0) {
      help = 914;
    }
    ShowHelp(g, movie, help);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 12: group page 2's cursor moved (pages 11 and 12).
bool MoveGroup2Cursor(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t previous = Cursor()->previous_row;
    const int32_t row = Cursor()->row;
    FinishNamed(g, movie, previous + 56);
    PlayNamedLooped(g, movie, row + 56, 1);
    MoveGroupCursor(g, movie, row, previous, 1);
    FinishNamed(g, movie, 211);
    FinishNamed(g, movie, 212);
    if (row == 0) {
      ShowPreview(g, movie, 211, 11);
    } else if (row == 1) {
      ShowPreview(g, movie, 212, 12);
    }
    ShowHelp(g, movie, uint32_t(row) + 893);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 16: group page 3's cursor moved (pages 13 to 16).
bool MoveGroup3Cursor(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t previous = Cursor()->previous_row;
    const int32_t row = Cursor()->row;
    FinishNamed(g, movie, previous + 56);
    PlayNamedLooped(g, movie, row + 56, 1);
    MoveGroupCursor(g, movie, row, previous, 3);
    FinishNamed(g, movie, 219);
    FinishNamed(g, movie, 220);
    if (uint32_t(row) < 3) {
      ShowPreview(g, movie, 219, row + 13);
    } else if (row == 3) {
      ShowPreview(g, movie, 220, 16);
    }
    ShowHelp(g, movie, uint32_t(row) + 895);
    Data()->unknown_740 = row == 3 ? 1 : 0;
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Group page 4's rows: page 17 needs the wing, page 21 a car driven at both
// ends.
void HighlightGroup4Row(Guest& g, UiMovie* movie, int32_t row) {
  bool allowed = true;
  if (row == 0) {
    allowed = Data()->has_wing != 0;
  } else if (row == 4) {
    allowed = Data()->drive_type == 4;
  }
  if (allowed) {
    PlayNamedLooped(g, movie, row + 56, 1);
  } else {
    PlayLocked(g, movie, 80, 81);
  }
}

// Step 19: group page 4's row highlighted.
bool HighlightGroup4(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    HighlightGroup4Row(g, movie, Cursor()->row);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 20: group page 4's cursor moved (pages 17 to 21).
bool MoveGroup4Cursor(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t previous = Cursor()->previous_row;
    const int32_t row = Cursor()->row;
    FinishNamed(g, movie, previous + 56);
    HighlightGroup4Row(g, movie, row);
    MoveGroupCursor(g, movie, row, previous, 4);
    for (int32_t named = 231; named <= 234; named++) {
      FinishNamed(g, movie, named);
    }
    static constexpr int32_t kPreviews[] = {231, 232, 232, 233, 234};
    if (uint32_t(row) < 5) {
      ShowPreview(g, movie, kPreviews[row], row + 17);
    }
    uint32_t help = uint32_t(row) + 899;
    if (row == 0 && Data()->has_wing == 0) {
      help = 910;
    } else if (row == 4 && Data()->drive_type != 4) {
      help = 911;
    }
    ShowHelp(g, movie, help);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 23: the course page's row highlighted, and the course's picture
// (named 102 on; row 0, no course, 106).
bool HighlightCourseRow(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    PlayNamedLooped(g, movie, row + 17);
    if (row != 0) {
      PlayNamedLooped(g, movie, row + 102);
    } else {
      PlayNamedToEnd(g, movie, 106);
    }
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 24: the course page's cursor moved: the highlight, the marker, the
// times panel opened (248) or closed (249) leaving or reaching row 0, the
// course's picture, the help line and the course's best times.
bool MoveCourseCursor(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t previous = Cursor()->previous_row;
    const int32_t row = Cursor()->row;
    FinishNamed(g, movie, previous + 17);
    PlayNamedLooped(g, movie, row + 17, 1);
    FinishNamed(g, movie, 28);
    FinishNamed(g, movie, 27);
    MoveMarker(g, movie, 14, row, previous, 3, 28, 27);
    if (previous == 0) {
      if (row != 0) {
        FinishNamed(g, movie, 248);
        FinishNamed(g, movie, 249);
        PlayNamed(g, movie, 248, 1);
      }
    } else {
      if (row == 0) {
        FinishNamed(g, movie, 248);
        FinishNamed(g, movie, 249);
        PlayNamed(g, movie, 249, 1);
      }
      FinishNamed(g, movie, previous + 102);
    }
    if (row != 0) {
      PlayNamedLooped(g, movie, row + 102);
    } else {
      PlayNamedToEnd(g, movie, 106);
    }
    ResetHelp(g, movie, uint32_t(row) + 904);
    if (row != 0) {
      ShowCourseTimes(g, Data()->times[row - 1]);
    }
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// ---- The setting pages' steps

// Steps 11, 15 (from 56), 28 (134), 33, 38 (149), 43, 48, 68 (159), 53, 58,
// 63, 88 (174), 73, 78, 83 (186) and 93 (194): a list's row highlighted,
// looping.
bool EnterList(Guest& g, u32_be* started, int32_t first_named) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayNamedLooped(g, movie, Cursor()->row + first_named);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// A setting list's cursor moved from `previous` to `row`; `apply_row` is the
// apply row, whose choice is shown instead (its mark `first_named` - 1).
void MoveApplyRows(Guest& g, UiMovie* movie, int32_t previous, int32_t row, int32_t first_named,
                   int32_t apply_row) {
  if (previous != apply_row) {
    FinishNamed(g, movie, previous + first_named);
  } else {
    HideApplyChoice(g, Data()->apply_choice);
    Data()->apply_choice = 0;
  }
  if (row != apply_row) {
    PlayNamedLooped(g, movie, row + first_named);
  } else {
    ShowApplyChoice(g, Data()->apply_choice);
    PlayNamedToEnd(g, movie, first_named - 1);
  }
}

// Steps 54, 59, 64, 89 (rows from 174, apply row 2), 74, 79, 84 (186, 1)
// and 94 (194, 1): a setting list's cursor moved.
bool MoveApplyCursor(Guest& g, u32_be* started, int32_t first_named, int32_t apply_row) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    MoveApplyRows(g, movie, Cursor()->previous_row, Cursor()->row, first_named, apply_row);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Step 29: the gear list's cursor moved (rows from 134, the apply row 7);
// rows past the car's gears are skipped to the final drive (down) or the
// last gear (up).
bool MoveGearCursor(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    MenuCursor* cursor = Cursor();
    int32_t row = cursor->row;
    const int32_t previous = cursor->previous_row;
    const int32_t last_gear = Data()->gear_count - 1;
    if (row < 6 && row > last_gear) {
      row = cursor->moved > 0 ? 6 : last_gear;
      cursor->previous_row = int32_t(cursor->row);
      cursor->row = row;
    }
    MoveApplyRows(g, movie, previous, row, 134, 7);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Steps 34, 39: pages 9 and 10's cursor moved (rows from 149, the apply row
// 2); the second row is skipped unless the car is driven at both ends.
bool MoveDriveCursor(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t drive_type = Data()->drive_type;
    MenuCursor* cursor = Cursor();
    int32_t row = cursor->row;
    const int32_t previous = cursor->previous_row;
    if (drive_type < 4 && row == 1) {
      cursor->previous_row = row;
      row = cursor->moved > 0 ? 2 : 0;
      cursor->row = row;
    }
    MoveApplyRows(g, movie, previous, row, 149, 2);
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Steps 44, 49, 69: pages 11, 12, 16's cursor moved (rows from 159, the
// apply row 2); the stand's camera turns to the row's end (`front` for row
// 0, `rear` for row 1) unless in the parking area.
bool MoveStandCursor(Guest& g, u32_be* started, uint32_t front, uint32_t rear) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    MoveApplyRows(g, movie, Cursor()->previous_row, row, 159, 2);
    if (Data()->in_parking_area != 1) {
      if (row == 0) {
        StandCommand(g, front);
      } else if (row == 1) {
        StandCommand(g, rear);
      }
    }
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Steps 30, 35, 40, 45, 50, 55, 60, 65, 70, 75, 80 and 95: a page's bars
// shown again (page 8 the gears) and, on the apply row, its choice's
// highlight moved.
bool ShowBarsAndApplyRow(Guest& g, u32_be* started, int32_t page, int32_t apply_row) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    if (page == 8) {
      ShowCarSettingsGearBars(g);
    } else {
      ShowCarSettingsBars(g, page);
    }
    if (Cursor()->row == apply_row) {
      HideApplyChoice(g, Data()->previous_choice);
      ShowApplyChoice(g, Data()->apply_choice);
    }
    *started = 1;
  }
  Run(g, movie);
  return true;
}

// Steps 27, 32, 37, 42, 47, 52, 57, 62, 67, 72, 77 and 92: a list opened
// from the group page's row: the row pushed on the screen's stack, its
// highlight ended, the list's opening (`named`) played and its rows reset
// (`reset`). Done once the movie has run.
bool OpenList(Guest& g, u32_be* started, int32_t named, void (*reset)(Guest& g)) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    CarSettingsData* data = Data();
    const int32_t row = Cursor()->row;
    const uint32_t depth = data->stack_count;
    data->stack_count = depth + 1;
    *guest::Element<u32_be>(guest::AddressOf(data->stack), depth) = uint32_t(row);
    FinishNamed(g, movie, row + 56);
    PlayNamed(g, movie, named);
    reset(g);
    *started = 1;
  }
  return Run(g, movie) == 0;
}

// Step 91: the list's highlight ended (row 2: the apply row's choice), the
// list's close played and the page's set-up (sub_821B2D60) run; once the
// movie has run, back to page 4 (step 19) with the groups' locks.
bool CloseApplyList(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    if (row != 2) {
      FinishNamed(g, movie, row + 174);
    } else {
      HideApplyChoice(g, Data()->apply_choice);
    }
    PlayNamed(g, movie, 242);
    g.Call(sub_821B2D60);
    *started = 1;
  }
  if (Run(g, movie) == 0) {
    StartTransition(Pages(), 19, kNoPage, 4);
    Pages()->unknown_24 = 0;
    ShowGroupLocks(g);
  }
  return false;
}

}  // namespace game

namespace {

// The lists' row resets (CarSettings::ResetPageRows' callers): the rows
// and the help line, and the stand's camera for pages 11, 12 and 16.
template <int32_t kLastRow, uint32_t kHelp, int32_t kStandCommand = -1>
void ResetRows(Guest& g) {
  game::ResetPageRows(g, kLastRow, kHelp, kStandCommand);
}

}  // namespace

#define SBX_CAR_SETTINGS_STEPS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                        \
  if (!On()) {                                \
    __imp__##name(ctx, base);                 \
    return;                                   \
  }                                           \
  Guest g(ctx, base);                         \
  (void)g;

// Helpers: r3 the choice, or nothing.
extern "C" REX_FUNC(sub_821AB828) {
  SBX_CAR_SETTINGS_STEPS_FALLBACK(sub_821AB828)
  game::ShowApplyChoice(g, ctx.r3.u32);
}
extern "C" REX_FUNC(sub_821AB8F8) {
  SBX_CAR_SETTINGS_STEPS_FALLBACK(sub_821AB8F8)
  game::HideApplyChoice(g, ctx.r3.u32);
}
extern "C" REX_FUNC(sub_821ACB58) {
  SBX_CAR_SETTINGS_STEPS_FALLBACK(sub_821ACB58)
  game::ShowGroupLocks(g);
}
// r3 the group.
extern "C" REX_FUNC(sub_821AB470) {
  SBX_CAR_SETTINGS_STEPS_FALLBACK(sub_821AB470)
  game::ClearGroupTexts(g, At<MovieGroup>(ctx.r3.u32));
}

// CarSettings::ResetPageRows' callers: no arguments.
#define SBX_CAR_SETTINGS_RESET(name, ...)       \
  extern "C" REX_FUNC(name) {                   \
    SBX_CAR_SETTINGS_STEPS_FALLBACK(name)       \
    ResetRows<__VA_ARGS__>(g);                  \
  }
SBX_CAR_SETTINGS_RESET(sub_821AA880, 7, 872)       // the gears
SBX_CAR_SETTINGS_RESET(sub_821AA950, 2, 873)       // page 9
SBX_CAR_SETTINGS_RESET(sub_821AAA20, 2, 874)       // page 10
SBX_CAR_SETTINGS_RESET(sub_821AAAF0, 2, 875, 59)   // page 11
SBX_CAR_SETTINGS_RESET(sub_821AABF0, 2, 876, 61)   // page 12
SBX_CAR_SETTINGS_RESET(sub_821AACF0, 2, 877)       // page 13
SBX_CAR_SETTINGS_RESET(sub_821AADC0, 2, 878)       // page 14
SBX_CAR_SETTINGS_RESET(sub_821AAE90, 2, 879)       // page 15
SBX_CAR_SETTINGS_RESET(sub_821AAF60, 2, 880, 63)   // page 16
SBX_CAR_SETTINGS_RESET(sub_821AB060, 1, 881)       // page 17
SBX_CAR_SETTINGS_RESET(sub_821AB130, 1, 882)       // page 18
SBX_CAR_SETTINGS_RESET(sub_821AB200, 1, 883)       // page 19
SBX_CAR_SETTINGS_RESET(sub_821AB2D0, 2, 884)       // page 20
SBX_CAR_SETTINGS_RESET(sub_821AB3A0, 1, 885)       // page 21
#undef SBX_CAR_SETTINGS_RESET

// The movie fills (car_settings.cpp): no arguments, or r3 the course's times.
#define SBX_CAR_SETTINGS_FILL(name, call)  \
  extern "C" REX_FUNC(name) {              \
    SBX_CAR_SETTINGS_STEPS_FALLBACK(name)  \
    call;                                  \
  }
SBX_CAR_SETTINGS_FILL(sub_821AB9A0, game::ShowTopPageLocks(g))
SBX_CAR_SETTINGS_FILL(sub_821ABA78, game::ShowGroupPage1Locks(g))
SBX_CAR_SETTINGS_FILL(sub_821ABB20, game::FillGearRows(g))
SBX_CAR_SETTINGS_FILL(sub_821AC008, game::FillDriveRows(g))
SBX_CAR_SETTINGS_FILL(sub_821AC440, game::FillPairLabels(g, 22))
SBX_CAR_SETTINGS_FILL(sub_821ACBF0, game::FillPairLabels(g, 23))
SBX_CAR_SETTINGS_FILL(sub_821AC6B0, (game::FillPairLabels(g, 23), game::FillPairLabels(g, 22)))
SBX_CAR_SETTINGS_FILL(sub_821AD060, game::ShowCourseTimes(g, At<game::CarSettingsTime>(ctx.r3.u32)))
SBX_CAR_SETTINGS_FILL(sub_821AD130, game::ShowCourseRows())
#undef SBX_CAR_SETTINGS_FILL

// The steps: r3 the started word.
#define SBX_CAR_SETTINGS_STEP(name, call)       \
  extern "C" REX_FUNC(name) {                   \
    SBX_CAR_SETTINGS_STEPS_FALLBACK(name)       \
    u32_be* started = At<u32_be>(ctx.r3.u32);   \
    ctx.r3.u64 = (call) ? 1 : 0;                \
  }
SBX_CAR_SETTINGS_STEP(sub_821A9A60, game::CarSettingsWait(g, started))          // step 0
SBX_CAR_SETTINGS_STEP(sub_821A9B00, game::ShowTopPage(g, started))              // step 2
SBX_CAR_SETTINGS_STEP(sub_821A9BE0, game::HighlightTopRow(g, started))          // step 3
SBX_CAR_SETTINGS_STEP(sub_821A9DE0, game::MoveTopCursor(g, started))            // step 4
SBX_CAR_SETTINGS_STEP(sub_821A9D38, game::FadeOutCarSettings(g, started))       // step 5
SBX_CAR_SETTINGS_STEP(sub_821AA148, game::HighlightGroup1Row(g, started))       // step 7
SBX_CAR_SETTINGS_STEP(sub_821AFB90, game::MoveGroup1Cursor(g, started))         // step 8
SBX_CAR_SETTINGS_STEP(sub_821AFE78, game::MoveGroup2Cursor(g, started))         // step 12
SBX_CAR_SETTINGS_STEP(sub_821B0058, game::MoveGroup3Cursor(g, started))         // step 16
SBX_CAR_SETTINGS_STEP(sub_821AA308, game::HighlightGroup4(g, started))          // step 19
SBX_CAR_SETTINGS_STEP(sub_821B02B8, game::MoveGroup4Cursor(g, started))         // step 20
SBX_CAR_SETTINGS_STEP(sub_821AA440, game::HighlightCourseRow(g, started))       // step 23
SBX_CAR_SETTINGS_STEP(sub_821B0618, game::MoveCourseCursor(g, started))         // step 24
SBX_CAR_SETTINGS_STEP(sub_821AA278, game::EnterList(g, started, 56))            // 11, 15
SBX_CAR_SETTINGS_STEP(sub_821AA520, game::EnterList(g, started, 134))           // 28
SBX_CAR_SETTINGS_STEP(sub_821AA5B0, game::EnterList(g, started, 149))           // 33, 38
SBX_CAR_SETTINGS_STEP(sub_821AA6D0, game::EnterList(g, started, 159))           // 43, 48, 68
SBX_CAR_SETTINGS_STEP(sub_821AA640, game::EnterList(g, started, 174))           // 53, 58, 63, 88
SBX_CAR_SETTINGS_STEP(sub_821AA760, game::EnterList(g, started, 186))           // 73, 78, 83
SBX_CAR_SETTINGS_STEP(sub_821AA7F0, game::EnterList(g, started, 194))           // 93
SBX_CAR_SETTINGS_STEP(sub_821B0998, game::MoveGearCursor(g, started))           // 29
SBX_CAR_SETTINGS_STEP(sub_821B0DA0, game::MoveDriveCursor(g, started))          // 34, 39
SBX_CAR_SETTINGS_STEP(sub_821B1048, game::MoveStandCursor(g, started, 59, 60))  // 44
SBX_CAR_SETTINGS_STEP(sub_821B12F0, game::MoveStandCursor(g, started, 61, 62))  // 49
SBX_CAR_SETTINGS_STEP(sub_821B1AC0, game::MoveStandCursor(g, started, 63, 63))  // 69
SBX_CAR_SETTINGS_STEP(sub_821B16F8, game::MoveApplyCursor(g, started, 174, 2))  // 54, 59, 64, 89
SBX_CAR_SETTINGS_STEP(sub_821B1D60, game::MoveApplyCursor(g, started, 186, 1))  // 74, 79, 84
SBX_CAR_SETTINGS_STEP(sub_821B23E8, game::MoveApplyCursor(g, started, 194, 1))  // 94
SBX_CAR_SETTINGS_STEP(sub_821B0AE0, game::ShowBarsAndApplyRow(g, started, 8, 7))   // 30
SBX_CAR_SETTINGS_STEP(sub_821B0C40, game::ShowBarsAndApplyRow(g, started, 9, 2))   // 35
SBX_CAR_SETTINGS_STEP(sub_821B0EE8, game::ShowBarsAndApplyRow(g, started, 10, 2))  // 40
SBX_CAR_SETTINGS_STEP(sub_821B1190, game::ShowBarsAndApplyRow(g, started, 11, 2))  // 45
SBX_CAR_SETTINGS_STEP(sub_821B1438, game::ShowBarsAndApplyRow(g, started, 12, 2))  // 50
SBX_CAR_SETTINGS_STEP(sub_821B1598, game::ShowBarsAndApplyRow(g, started, 13, 2))  // 55
SBX_CAR_SETTINGS_STEP(sub_821B1800, game::ShowBarsAndApplyRow(g, started, 14, 2))  // 60
SBX_CAR_SETTINGS_STEP(sub_821B1960, game::ShowBarsAndApplyRow(g, started, 15, 2))  // 65
SBX_CAR_SETTINGS_STEP(sub_821B1C00, game::ShowBarsAndApplyRow(g, started, 16, 2))  // 70
SBX_CAR_SETTINGS_STEP(sub_821B1E68, game::ShowBarsAndApplyRow(g, started, 17, 1))  // 75
SBX_CAR_SETTINGS_STEP(sub_821B1FC8, game::ShowBarsAndApplyRow(g, started, 18, 1))  // 80
SBX_CAR_SETTINGS_STEP(sub_821B24F0, game::ShowBarsAndApplyRow(g, started, 21, 1))  // 95
SBX_CAR_SETTINGS_STEP(sub_821B08C8, game::OpenList(g, started, 203, ResetRows<7, 872>))      // 27
SBX_CAR_SETTINGS_STEP(sub_821B0B70, game::OpenList(g, started, 205, ResetRows<2, 873>))      // 32
SBX_CAR_SETTINGS_STEP(sub_821B0CD0, game::OpenList(g, started, 207, ResetRows<2, 874>))      // 37
SBX_CAR_SETTINGS_STEP(sub_821B0F78, game::OpenList(g, started, 213, ResetRows<2, 875, 59>))  // 42
SBX_CAR_SETTINGS_STEP(sub_821B1220, game::OpenList(g, started, 215, ResetRows<2, 876, 61>))  // 47
SBX_CAR_SETTINGS_STEP(sub_821B14C8, game::OpenList(g, started, 221, ResetRows<2, 877>))      // 52
SBX_CAR_SETTINGS_STEP(sub_821B1628, game::OpenList(g, started, 223, ResetRows<2, 878>))      // 57
SBX_CAR_SETTINGS_STEP(sub_821B1890, game::OpenList(g, started, 225, ResetRows<2, 879>))      // 62
SBX_CAR_SETTINGS_STEP(sub_821B19F0, game::OpenList(g, started, 227, ResetRows<2, 880, 63>))  // 67
SBX_CAR_SETTINGS_STEP(sub_821B1C90, game::OpenList(g, started, 235, ResetRows<1, 881>))      // 72
SBX_CAR_SETTINGS_STEP(sub_821B1EF8, game::OpenList(g, started, 237, ResetRows<1, 882>))      // 77
SBX_CAR_SETTINGS_STEP(sub_821B2318, game::OpenList(g, started, 243, ResetRows<1, 885>))      // 92
SBX_CAR_SETTINGS_STEP(sub_821B4B10, game::CloseApplyList(g, started))           // step 91
#undef SBX_CAR_SETTINGS_STEP
