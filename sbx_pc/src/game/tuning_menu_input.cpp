// The tuning screen's input dispatch: each tick the
// decal images update, then the page the command queue is on reads the pad.

#include "base/settings.h"
#include "game/car_makers.h"
#include "game/front_end_movies.h"
#include "game/game_modes.h"
#include "game/input.h"
#include "game/menu.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/tuning_addons.h"
#include "game/tuning_pages.h"
#include "game/tuning_screen.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "renderer/buffers.h"


namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;


enum Action : uint32_t {
  kBack = 158,
  kAccept = 159,
};

constexpr int32_t kTires = 3;
constexpr int32_t kAero = 4;

// The menu's list rows step 40 down the screen; a dimmed row's alpha.
float RowHeight() { return *At<f32_be>(0x82001F88); }     // 40
float DimmedAlpha() { return *At<f32_be>(0x82002A18); }   // 0.7

UiMovie* TuningMovie() {
  return MovieAt(*At<u32_be>(FindPair(At<MoviePairs>(kUiMovieTable), kTuningMovie)));
}

bool Pressed(Guest& g, ActionMapperEntry* entry, uint32_t action) {
  return entry->disabled != 1 &&
         (g.CallVirtual(entry->mapper.get(), ActionMapperSlots::kPressed, action) & 0xFF) != 0;
}

// A node by its address, 0 included: the originals write a missing node's
// words at their offsets from address 0.
template <typename T>
T* NodeAt(T* node) {
  return reinterpret_cast<T*>(guest::Host(AddressOf(node)));
}

// Movie 2's scene animations (scene -1 the live scene itself).
void Finish(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  UiMovieFinish(g, movie, scene, animation);
}

void Loop(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  UiMovieLoop(movie, scene, animation);
}

void Replay(Guest& g, UiMovie* movie, int32_t scene, int32_t animation) {
  Finish(g, movie, scene, animation);
  PlayAnimation(g, movie, scene, animation, 1);
}

void ReplayNamed(Guest& g, UiMovie* movie, int32_t named) {
  UiMovieFinishNamed(g, movie, named);
  UiMoviePlayNamed(g, movie, named, 1, 0, 0, 0);
}

// The row left stopped; the current row played and looped.
void StepRows(Guest& g, UiMovie* movie, int32_t scene, int32_t left, int32_t current) {
  Finish(g, movie, scene, left);
  Replay(g, movie, scene, current);
  Loop(g, movie, scene, current);
}

void PlayNamedOnce(Guest& g, UiMovie* movie, int32_t named) {
  UiMovieFinishNamed(g, movie, named);
  UiMoviePlayNamed(g, movie, named, 0, 0, 0, 0);
}

// The row left stopped; the current row played and looped (named animations).
void StepNamedRows(Guest& g, UiMovie* movie, int32_t left, int32_t current) {
  UiMovieFinishNamed(g, movie, left);
  ReplayNamed(g, movie, current);
  UiMovieMoveNamedAnimation(movie, current, true);  // LoopNamed
}

// A list of rows in movie 2 played by named animations: row k's cursor
// (`cursor` + k) and label (`labels` + k, 0 none), the up arrow and the down
// arrow after it. Node `node` of `scene` holds the rows: it scrolls (or its
// child 0 does), and its child k + 5 is row k's, dimmed when the row can't be
// taken.
struct NamedRowList {
  int32_t scene;
  int32_t node;
  bool child_scrolls;
  int32_t cursor;
  int32_t labels;
  int32_t up_arrow;
};
constexpr NamedRowList kLevelRows{28, 1, true, 489, 428, 499};
constexpr NamedRowList kLevelCursorRows{28, 1, true, 489, 0, 499};  // Without the labels.
constexpr NamedRowList kTireLevelRows{30, 1, true, 632, 571, 642};
constexpr NamedRowList kChoiceRows{32, 1, false, 734, 0, 779};    // Power train item 3's.
constexpr NamedRowList kInteriorRows{32, 1, false, 771, 0, 779};  // Interior item 0's.
constexpr NamedRowList kTireOptionRows{33, 1, true, 844, 783, 854};
constexpr NamedRowList kTypeRows{29, 0, false, 532, 0, 542};  // Power item 2's.
constexpr NamedRowList kBonnetOptionRows{31, 0, false, 675, 0, 685};  // Aero item 4's.

MovieNode* RowListNode(UiMovie* movie, const NamedRowList& list) {
  return NodeAt(UiMovieFindNode(movie, list.scene, list.node));
}

MovieNode* RowListChild(UiMovie* movie, const NamedRowList& list, uint32_t child) {
  return NodeAt(Child(reinterpret_cast<MovieGroup*>(RowListNode(movie, list)), child));
}

void ScrollRowList(UiMovie* movie, const NamedRowList& list, int32_t row) {
  MovieNode* node = list.child_scrolls ? RowListChild(movie, list, 0) : RowListNode(movie, list);
  node->y = float(row) * RowHeight();
}

// A step on a list: the arrow played (a wrap scrolls the list back instead) and
// the row left stopped, the current one played and looped (the labels too
// with `step_labels`).
void StepRowList(Guest& g, UiMovie* movie, const NamedRowList& list, int32_t row, int32_t count,
                 bool down, bool wrapped, bool step_labels) {
  int32_t left;
  if (wrapped) {
    UiMovieFinishNamed(g, movie, list.up_arrow);
    UiMovieFinishNamed(g, movie, list.up_arrow + 1);
    ScrollRowList(movie, list, row);
    left = down ? 0 : count - 1;
  } else {
    ReplayNamed(g, movie, down ? list.up_arrow + 1 : list.up_arrow);
    left = row + (down ? -1 : 1);
  }
  StepNamedRows(g, movie, list.cursor + left, list.cursor + row);
  if (step_labels) {
    StepNamedRows(g, movie, list.labels + left, list.labels + row);
  }
}

// A and B stop a list: all ten rows and the arrows.
void StopRowList(Guest& g, UiMovie* movie, const NamedRowList& list) {
  for (int32_t k = 0; k < 10; k++) {
    UiMovieFinishNamed(g, movie, list.cursor + k);
    if (list.labels != 0) {
      UiMovieFinishNamed(g, movie, list.labels + k);
    }
  }
  UiMovieFinishNamed(g, movie, list.up_arrow);
  UiMovieFinishNamed(g, movie, list.up_arrow + 1);
}

// Aero items the car can't take are dimmed; the other categories' all can.
bool ItemAvailable(const TuningScreen* screen) {
  if (screen->category != kAero) {
    return true;
  }
  return *Element<u32_be>(AddressOf(screen->aero_available), screen->item) != 0;
}

// The level pages on movie 2's level list: power items 1 to 3, power train
// items 0 to 3 and the body's. Power item 0 and power train item 4 scroll it
// (with more than eight levels); the tires have their own list.
// A whole list past ten rows (addon parts) scrolls as power item 0's
// (game/tuning_addons.h).
bool UsesLevelList(const TuningScreen* screen) {
  const int32_t category = screen->category;
  const uint8_t item = screen->item;
  return ((category == 0 && item >= 1 && item <= 3) || (category == 1 && item <= 3) || category == 2) &&
         !tuning_addons::ScrollsLevels(screen);
}

bool ScrollsLevelList(const TuningScreen* screen) { return tuning_addons::ScrollsLevels(screen); }

// The level's row on screen for its row animations: the level, or in a
// scrolled whole list (addon parts) the window's row.
int32_t ShownLevelRow(const TuningScreen* screen) {
  const int32_t category = screen->category;
  const bool original_scroll = (category == 0 && screen->item == 0) || (category == 1 && screen->item == 4);
  return tuning_addons::ScrollsLevels(screen) && !original_scroll ? int32_t(screen->unknown_25100)
                                                                   : int32_t(screen->level);
}

// A step on a list whose rows can be unavailable (IsItemAvailable on the row):
// as StepRowList, but an unavailable row leaves the row left dimmed. On the
// level page a wrap to the top plays the new row once and dims it
// (`dims_top_wrap`).
void StepAvailableRows(Guest& g, UiMovie* movie, const TuningScreen* screen,
                       const NamedRowList& list, int32_t row, int32_t count, bool down,
                       bool step_labels, bool dims_top_wrap) {
  const bool wrapped = screen->category_menu->wrapped != 0;
  if (wrapped && down && dims_top_wrap) {
    UiMovieFinishNamed(g, movie, list.up_arrow);
    UiMovieFinishNamed(g, movie, list.up_arrow + 1);
    ScrollRowList(movie, list, row);
    UiMovieFinishNamed(g, movie, list.cursor);
    UiMoviePlayNamed(g, movie, list.cursor + row, 1, 0, 0, 0);
    UiMovieFinishNamed(g, movie, list.cursor + row);
    RowListChild(movie, list, uint32_t(row + 5))->alpha = DimmedAlpha();
    if (step_labels) {
      UiMovieFinishNamed(g, movie, list.labels);
      UiMoviePlayNamed(g, movie, list.labels + row, 1, 0, 0, 0);
      UiMovieFinishNamed(g, movie, list.labels + row);
    }
    return;
  }
  if (wrapped || IsItemAvailable(screen, uint32_t(row)) != 0) {
    StepRowList(g, movie, list, row, count, down, wrapped, step_labels);
    return;
  }
  ReplayNamed(g, movie, down ? list.up_arrow + 1 : list.up_arrow);
  const int32_t left = row + (down ? -1 : 1);
  UiMovieFinishNamed(g, movie, list.cursor + left);
  UiMovieFinishNamed(g, movie, list.cursor + row);
  RowListChild(movie, list, uint32_t(left + 5))->alpha = DimmedAlpha();
  if (step_labels) {
    UiMovieFinishNamed(g, movie, list.labels + left);
    UiMovieFinishNamed(g, movie, list.labels + row);
  }
}

// A step on the scrolling level list (more than eight levels, seven rows):
// unknown_25100 is the row on screen, unknown_25104 the row before the step.
// Aero's type list past ten rows (addon parts) steps the same way with
// type_list_row and previous_type_list_row (StepScrolledTypes).
void StepScrolledRows(Guest& g, UiMovie* movie, const TuningScreen* screen, int32_t count, int32_t before,
                      int32_t row, int32_t pick, bool down);

void StepScrolledLevels(Guest& g, UiMovie* movie, const TuningScreen* screen, bool down) {
  StepScrolledRows(g, movie, screen, screen->level_count, int32_t(screen->unknown_25104),
                   int32_t(screen->unknown_25100), screen->level, down);
}

void StepScrolledTypes(Guest& g, UiMovie* movie, const TuningScreen* screen, bool down) {
  StepScrolledRows(g, movie, screen, screen->type_count, int32_t(uint32_t(screen->previous_type_list_row)),
                   int32_t(uint32_t(screen->type_list_row)), screen->type, down);
}

void StepScrolledRows(Guest& g, UiMovie* movie, const TuningScreen* screen, int32_t count, int32_t before,
                      int32_t row, int32_t pick, bool down) {
  const NamedRowList& list = kLevelRows;
  if (count <= 8) {
    return;
  }
  if (down ? (before == 0 && row == 7) : (before == 7 && row == 0)) {
    UiMovieFinishNamed(g, movie, list.up_arrow);
    UiMovieFinishNamed(g, movie, list.up_arrow + 1);
    ScrollRowList(movie, list, row);
  } else {
    if (screen->refresh == 0) {
      return;
    }
    if (down ? (before < 7 && row > 0 && row <= 7) : (before > 0 && row >= 0 && row < 7)) {
      ReplayNamed(g, movie, down ? list.up_arrow + 1 : list.up_arrow);
    }
  }
  if (IsItemAvailable(screen, pick) != 0) {
    StepNamedRows(g, movie, list.cursor + before, list.cursor + row);
    StepNamedRows(g, movie, list.labels + before, list.labels + row);
    return;
  }
  UiMovieFinishNamed(g, movie, list.cursor + before);
  UiMovieFinishNamed(g, movie, list.cursor + row);
  RowListChild(movie, list, uint32_t(before + 5))->alpha = DimmedAlpha();
  UiMovieFinishNamed(g, movie, list.labels + before);
  UiMovieFinishNamed(g, movie, list.labels + row);
}

// A and B stop the page's level list (all ten rows and the arrows).
void StopLevelList(Guest& g, UiMovie* movie, const TuningScreen* screen) {
  if (UsesLevelList(screen) || ScrollsLevelList(screen)) {
    StopRowList(g, movie, kLevelRows);
  } else if (screen->category == kTires) {
    StopRowList(g, movie, kTireLevelRows);
  }
  if (screen->level_count > 8) {
    UiMovieFinishNamed(g, movie, 1013);  // The scroll bar.
  }
}

// The choice pages' lists: power train item 3's, aero item 4's (on the tire
// level list's rows) and interior item 0's.
const NamedRowList* ChoiceRowList(const TuningScreen* screen) {
  const int32_t category = screen->category;
  const uint8_t item = screen->item;
  if (category == 1 && item == 3) {
    return &kChoiceRows;
  }
  if (category == kAero && item == 4) {
    return &kTireLevelRows;
  }
  if (category == 6 && item == 0) {
    return &kInteriorRows;
  }
  return nullptr;
}

// The option pages' lists: the tires' (hardness), aero item 4's (on the
// bonnet's rows) and exterior item 1's (on the level list's rows).
const NamedRowList* OptionRowList(const TuningScreen* screen) {
  const int32_t category = screen->category;
  if (category == kTires) {
    return &kTireOptionRows;
  }
  if (category == kAero && screen->item == 4) {
    return &kBonnetOptionRows;
  }
  if (category == 5 && screen->item == 1) {
    return &kLevelRows;
  }
  return nullptr;
}

// The type pages' lists: power item 2's; the level list's rows with labels
// (aero, exterior item 3, interior items 0 and 1; their types can be
// unavailable) or without (exterior and interior item 2).
enum class TypeList { kNone, kPower, kLabeled, kPlain };

TypeList TypeListOf(const TuningScreen* screen) {
  const int32_t category = screen->category;
  const uint8_t item = screen->item;
  if (category == 0 && item == 2) {
    return TypeList::kPower;
  }
  if (category == kAero || (category == 5 && item == 3) || (category == 6 && item <= 1)) {
    return TypeList::kLabeled;
  }
  if ((category == 5 || category == 6) && item == 2) {
    return TypeList::kPlain;
  }
  return TypeList::kNone;
}

// The pick's rows played and its fitted mark (on the fitted row, or the
// "not fitted" one).
void PlayPickMark(Guest& g, UiMovie* movie, int32_t pick, int32_t fitted) {
  ReplayNamed(g, movie, pick + 501);
  ReplayNamed(g, movie, pick + 444);
  PlayNamedOnce(g, movie, fitted == pick ? pick + 455 : 465);
}

}  // namespace

// TuningScreen::MoveType (sub_821D17D8): the type list's movie after the type
// page's input: a step moves the rows; A on a level that can be taken stops
// them (and plays the pick on aero item 4 and interior item 0); B stops them
// and plays the way back to the levels or items.
void MoveType(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  MenuCursor* menu = screen->category_menu;
  const TypeList list = TypeListOf(screen);
  const int32_t moved = menu->moved;
  if (moved == -1 || moved == 1) {
    const bool down = moved == 1;
    const int32_t type = screen->type;
    const int32_t count = screen->type_count;
    const bool wrapped = menu->wrapped != 0;
    if (list == TypeList::kPower) {
      StepRowList(g, movie, kTypeRows, type, count, down, wrapped, false);
    } else if (list == TypeList::kLabeled && tuning_addons::ScrollsTypes(screen)) {
      StepScrolledTypes(g, movie, screen, down);  // aero types past ten rows (addon parts)
    } else if (list == TypeList::kLabeled) {
      StepAvailableRows(g, movie, screen, kLevelRows, type, count, down, true, false);
    } else if (list == TypeList::kPlain) {
      StepRowList(g, movie, kLevelCursorRows, type, count, down, wrapped, false);
    }
    return;
  }
  ActionMapperEntry* mapper = PlayerMapper();
  const int32_t category = screen->category;
  const uint8_t item = screen->item;
  if (Pressed(g, mapper, kAccept)) {
    if (IsItemAvailable(screen, screen->level) == 0) {
      return;
    }
    if ((category == 0 && item == 2) || (category == 1 && item == 3)) {
      for (int32_t k = 0; k < 10; k++) {
        UiMovieFinishNamed(g, movie, kTypeRows.cursor + k);
      }
      UiMovieFinishNamed(g, movie, kTypeRows.up_arrow);
      UiMovieFinishNamed(g, movie, kTypeRows.up_arrow + 1);
    } else if (category == kAero) {
      StopRowList(g, movie, kLevelRows);
      if (screen->type_count > 8) {
        UiMovieFinishNamed(g, movie, 1013);  // The scroll bar.
      }
      if (screen->item == 4) {
        // The bonnet's fitted type (unknown_36368).
        PlayPickMark(g, movie, screen->type, int32_t(screen->parts.unknown_36368));
      }
    } else if (list == TypeList::kPlain) {
      StopRowList(g, movie, kLevelCursorRows);
    } else if (list == TypeList::kLabeled) {
      StopRowList(g, movie, kLevelRows);
      if (screen->category == 6 && screen->item == 0) {
        PlayPickMark(g, movie, screen->type, GetCurrentChoice(screen));
      }
    }
  } else if (Pressed(g, mapper, kBack)) {
    if (list == TypeList::kPower) {
      StopRowList(g, movie, kTypeRows);
      const int32_t level = screen->level;
      const int32_t row = ShownLevelRow(screen);
      ReplayNamed(g, movie, row + 515);
      ReplayNamed(g, movie, row + 466);
      ReplayNamed(g, movie, GetCurrentChoice(screen) == level ? row + 476 : 486);
      PlayNamedOnce(g, movie, 990);
    } else if (category == kAero) {
      StopRowList(g, movie, kLevelRows);
      if (screen->type_count > 8) {
        Replay(g, movie, -1, 15);
        UiMovieMoveAnimation(movie, -1, 15, 1u);  // UiMovie::MoveAnimation to the looping list
      }
      ReplayNamed(g, movie, screen->item == 4 ? 975 : 973);
      PlayNamedOnce(g, movie, 1012);
    } else if (list == TypeList::kPlain) {
      StopRowList(g, movie, kLevelCursorRows);
      PlayNamedOnce(g, movie, 975);
    } else if (list == TypeList::kLabeled) {
      StopRowList(g, movie, kLevelRows);
      if (screen->category == 6 && screen->item == 0) {
        ReplayNamed(g, movie, 973);
        PlayNamedOnce(g, movie, 1012);
        PlayNamedOnce(g, movie, 1);
      } else {
        PlayNamedOnce(g, movie, 973);
      }
    }
  }
}

// TuningScreen::MoveOptionRow (sub_821D2A50): the choice list's movie after the
// choice page's input: a step moves the rows; A stops them; B stops them and
// plays the way back to the levels (the pick's rows and its fitted mark).
void MoveOptionRow(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  MenuCursor* menu = screen->category_menu;
  const NamedRowList* list = ChoiceRowList(screen);
  const int32_t moved = menu->moved;
  if (moved == -1 || moved == 1) {
    if (list != nullptr) {
      StepRowList(g, movie, *list, screen->bonnet_choice, screen->row_count, moved == 1,
                  menu->wrapped != 0, list->labels != 0);
    }
    return;
  }
  ActionMapperEntry* mapper = PlayerMapper();
  if (Pressed(g, mapper, kAccept)) {
    if (list != nullptr) {
      StopRowList(g, movie, *list);
    }
  } else if (Pressed(g, mapper, kBack)) {
    if (list == nullptr) {
      return;
    }
    StopRowList(g, movie, *list);
    // Power train item 3's choices are its levels'; the others' their types'.
    const bool aero = list == &kTireLevelRows;
    const int32_t pick = list == &kChoiceRows ? screen->level : screen->type;
    const int32_t row = list == &kChoiceRows ? ShownLevelRow(screen) : pick;  // its row on screen
    ReplayNamed(g, movie, row + 515);
    ReplayNamed(g, movie, row + 466);
    // Aero item 4's fitted type (unknown_36368), or the item's current choice.
    const int32_t fitted = aero ? int32_t(screen->parts.unknown_36368) : GetCurrentChoice(screen);
    ReplayNamed(g, movie, fitted == pick ? row + 476 : 486);
    PlayNamedOnce(g, movie, list == &kChoiceRows ? 992 : aero ? 996 : 1000);
  }
}

// TuningScreen::MoveOption (sub_821D3B18): the option list's movie after the
// option page's input: a step moves the rows; A stops them; B stops them and
// plays the way back (the tires' level rows and fitted mark, then the live
// scene's animation 31; aero's live animation 35; exterior's named 973).
void MoveOption(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  MenuCursor* menu = screen->category_menu;
  const NamedRowList* list = OptionRowList(screen);
  const int32_t moved = menu->moved;
  if (moved == -1 || moved == 1) {
    if (list != nullptr) {
      StepRowList(g, movie, *list, screen->option, screen->option_count, moved == 1,
                  menu->wrapped != 0, list->labels != 0);
    }
    return;
  }
  ActionMapperEntry* mapper = PlayerMapper();
  if (Pressed(g, mapper, kAccept)) {
    if (list != nullptr) {
      StopRowList(g, movie, *list);
    }
  } else if (Pressed(g, mapper, kBack)) {
    if (list == nullptr) {
      return;
    }
    StopRowList(g, movie, *list);
    if (list == &kTireOptionRows) {
      const int32_t level = screen->level;
      ReplayNamed(g, movie, level + 658);
      ReplayNamed(g, movie, level + 609);
      ReplayNamed(g, movie, GetCurrentChoice(screen) == level ? level + 619 : 629);
      Finish(g, movie, -1, 31);
      PlayAnimation(g, movie, -1, 31, 0);
    } else if (list == &kBonnetOptionRows) {
      Finish(g, movie, -1, 35);
      PlayAnimation(g, movie, -1, 35, 0);
    } else {
      PlayNamedOnce(g, movie, 973);
    }
  }
}

// TuningScreen::MoveLevel (sub_821CFF40): the level list's movie after the
// level page's input: a step moves the rows; A on a level that can be taken
// plays the pick (and marks the fitted one on the lists that show it); B
// stops the list and plays the way back to the items.
void MoveLevel(Guest& g, TuningScreen* screen) {
  UiMovie* movie = TuningMovie();
  const int32_t moved = screen->category_menu->moved;
  if (moved == -1 || moved == 1) {
    const bool down = moved == 1;
    if (UsesLevelList(screen)) {
      StepAvailableRows(g, movie, screen, kLevelRows, screen->level, screen->level_count, down, true,
                        true);
    } else if (ScrollsLevelList(screen)) {
      StepScrolledLevels(g, movie, screen, down);
    } else if (screen->category == kTires) {
      StepAvailableRows(g, movie, screen, kTireLevelRows, screen->level, screen->level_count, down,
                        false, true);
    }
    return;
  }
  ActionMapperEntry* mapper = PlayerMapper();
  if (Pressed(g, mapper, kAccept)) {
    if (IsItemAvailable(screen, screen->level) == 0) {
      return;
    }
    StopLevelList(g, movie, screen);
    const int32_t category = screen->category;
    const int32_t level = screen->level;
    // The pick played on the level's two rows, then the fitted mark (on the
    // fitted level, or the "not fitted" one).
    int32_t first;
    int32_t second;
    int32_t fitted;
    int32_t not_fitted;
    if ((category == 0 && screen->item == 2) || (category == 1 && screen->item == 3 && level >= 1)) {
      first = 501;
      second = 444;
      fitted = 455;
      not_fitted = 465;
    } else if (category == kTires && level != 0) {
      first = 644;
      second = 587;
      fitted = 598;
      not_fitted = 608;
    } else {
      return;
    }
    const int32_t row = ShownLevelRow(screen);
    ReplayNamed(g, movie, first + row);
    ReplayNamed(g, movie, second + row);
    PlayNamedOnce(g, movie, GetCurrentChoice(screen) == level ? fitted + row : not_fitted);
  } else if (Pressed(g, mapper, kBack)) {
    StopLevelList(g, movie, screen);
    if (screen->level_count > 8) {
      Finish(g, movie, -1, 15);
    }
    const int32_t category = screen->category;
    if (category == kTires) {
      ReplayNamed(g, movie, 415 + screen->item);
    }
    // Back to the category's items.
    if (category == 0) {
      PlayNamedOnce(g, movie, 972);
    } else if (category == 1 || category == 2) {
      PlayNamedOnce(g, movie, 973);
    } else if (category == kTires) {
      PlayNamedOnce(g, movie, 974);
    }
  }
}

// TuningScreen::MoveItem (sub_821CF1F8): the item list's movie (movie 2's
// scene 27: row k's animation k + 2, the up and down arrows 12 and 13, node 0
// the list scrolled 40 a row) after the item page's input. A step plays the
// arrow (a wrap scrolls the list back instead) and moves the looping row; A
// and B stop the rows and play the page's way out.
void MoveItem(Guest& g, TuningScreen* screen) {
  constexpr int32_t kScene = 27;
  constexpr int32_t kFirstRow = 2;
  constexpr int32_t kUpArrow = 12;
  constexpr int32_t kDownArrow = 13;
  UiMovie* movie = TuningMovie();
  MenuCursor* menu = screen->category_menu;
  const auto scroll_list = [&](int32_t row) {
    Finish(g, movie, kScene, kUpArrow);
    Finish(g, movie, kScene, kDownArrow);
    NodeAt(UiMovieFindNode(movie, kScene, 0))->y = float(row) * RowHeight();
  };
  const int32_t moved = menu->moved;
  if (moved == -1 || moved == 1) {
    const bool down = moved == 1;
    if (screen->category != kAero) {
      int32_t left;
      if (menu->wrapped != 0) {
        scroll_list(screen->item);
        left = down ? kFirstRow : kFirstRow + screen->item_count - 1;
      } else {
        Replay(g, movie, kScene, down ? kDownArrow : kUpArrow);
        left = kFirstRow + screen->item + (down ? -1 : 1);
      }
      StepRows(g, movie, kScene, left, kFirstRow + screen->item);
      return;
    }
    // Aero's ten items scroll under seven rows: unknown_25100 is the row on
    // screen, unknown_25104 the row before the step.
    const int32_t before = int32_t(screen->unknown_25104);
    const int32_t row = int32_t(screen->unknown_25100);
    if (down ? (before == 0 && row == 7) : (before == 7 && row == 0)) {
      scroll_list(row);
    } else {
      if (screen->refresh == 0) {
        return;
      }
      if (down ? (before < 7 && row > 0 && row <= 7) : (before > 0 && row >= 0 && row < 7)) {
        Replay(g, movie, kScene, down ? kDownArrow : kUpArrow);
      }
    }
    const int32_t left = kFirstRow + int32_t(screen->unknown_25104);
    if (ItemAvailable(screen)) {
      StepRows(g, movie, kScene, left, kFirstRow + int32_t(screen->unknown_25100));
    } else {
      // The item left stays dimmed.
      Finish(g, movie, kScene, left);
      Finish(g, movie, kScene, kFirstRow + int32_t(screen->unknown_25100));
      NodeAt(UiMovieFindNode(movie, kScene, int32_t(screen->unknown_25104) + 5))->alpha =
          DimmedAlpha();
    }
    return;
  }
  ActionMapperEntry* mapper = PlayerMapper();
  const auto stop_rows = [&] {
    for (int32_t k = 0; k < 10; k++) {
      Finish(g, movie, kScene, kFirstRow + k);
    }
    Finish(g, movie, kScene, kUpArrow);
    Finish(g, movie, kScene, kDownArrow);
    if (screen->category == kAero) {
      UiMovieFinishNamed(g, movie, 1013);
    }
  };
  if (Pressed(g, mapper, kAccept)) {
    if (!ItemAvailable(screen)) {
      return;
    }
    stop_rows();
    if (screen->category == kTires) {
      ReplayNamed(g, movie, 401 + screen->item);  // The tire item's page.
    }
  } else if (Pressed(g, mapper, kBack)) {
    stop_rows();
    if (screen->category != kAero) {
      ReplayNamed(g, movie, 966);  // Back to the categories.
    } else {
      Replay(g, movie, -1, 15);
      ReplayNamed(g, movie, 967);
    }
  }
}


// TuningScreen::HandleInput (sub_821E4D10): the decal images update; while
// the pages take input, the queue's page (0 to 62) runs its input handler.
// Page 0 starts the shop's main menu.
void HandleTuningInput(Guest& g, TuningScreen* screen, MessageDispatcher* dispatcher) {
  DecalImagesUpdate(g, &screen->decal_images);
  if (screen->pages_enabled == 0) {
    return;
  }
  // Pages whose handlers are still recompiled (and the C runtime's empty
  // handler for the dialogs' pages); r4 the dispatcher where the game hands it
  // on.
  switch (uint32_t(int32_t(screen->pages->page))) {
    case 0:
      screen->state = TuningState::kMainMenu;
      screen->category = 0;
      break;
    case 3: InputCategories(g, screen); break;
    case 4: InputItems(g, screen); break;
    case 5: InputLevels(g, screen); break;
    case 6: InputTypes(g, screen); break;
    case 7: InputOptionRows(g, screen); break;
    case 8: InputOptions(g, screen); break;
    case 15: InputWheelParts(g, screen); break;
    case 16: InputWheels(g, screen); break;
    case 17: InputInches(g, screen); break;
    case 18: InputPaint(g, screen); break;
    case 19: InputLightGroups(g, screen); break;
    case 20: InputLightKinds(g, screen); break;
    case 21: InputLightKind0(g, screen); break;
    case 22: InputLightKind1(g, screen); break;
    // The vinyl editor.
    case 23: InputVinylPages(g, screen); break;
    case 24: InputVinylLayers(g, screen); break;
    case 25: InputLayerActions(g, screen); break;
    case 26: InputLayerEdit(g, screen); break;
    case 27: InputLayerOrder(g, screen); break;
    case 28: InputVinylImages(g, screen); break;
    case 29: InputDecalPosition(g, screen); break;
    case 30: InputDecalAngle(g, screen); break;
    case 31: InputDecalScale(g, screen); break;
    case 34: InputVinylView(g, screen); break;
    case 35:
    case 36:
    case 37:
    case 50:
    case 51:
    case 52: break;  // Nothing to do.
    // The sticker editor.
    case 38: InputStickerAreas(g, screen); break;
    case 39: InputStickerSlots(g, screen); break;
    case 40: InputStickerOperate(g, screen); break;
    case 41: InputStickerEdit(g, screen); break;
    case 42: InputStickerOrder(g, screen); break;
    case 43: InputStickerPicker(g, screen); break;
    case 44: InputStickerMove(g, screen); break;
    case 45: InputStickerRotate(g, screen); break;
    case 46: InputStickerScale(g, screen); break;
    case 49: InputStickerView(g, screen); break;
    // The interior.
    case 53: InputInteriorModes(g, screen); break;
    case 54: InputInteriorList(g, screen); break;
    case 55: InputInteriorOptions(g, screen); break;
    case 56: InputInteriorGrid(g, screen); break;
    case 57: InputPickSlot(g, screen); break;
    case 58: InputRemoveSlot(g, screen); break;
    // Leaving the shop or an editor.
    case 59: LeaveTuningScreen(g, screen, dispatcher); break;
    case 60: EnterEditor(g, screen); break;
    case 61: LeaveEditor(g, screen); break;
    case 62: BackToItems(g, screen); break;
    default: break;
  }
}

namespace {

// Bit `bit` of an owned-parts bit array (the garage car's or the save's) set.
void SetPartOwned(u32_be* bits, uint32_t bit) {
  u32_be& word = *Element<u32_be>(AddressOf(bits), bit >> 5);
  word = uint32_t(word) | (1u << (bit & 31));
}

// The set ones of `count` owned flags stored to consecutive bits.
void StoreOwnedRow(u32_be* bits, const i32_be* flags, uint32_t first_bit, int count) {
  for (int i = 0; i < count; i++) {
    if (flags[i] != 0) {
      SetPartOwned(bits, first_bit + uint32_t(i));
    }
  }
}

// Power items 0 and 1: the car's price class's row of `levels` flags. Classes 1
// and 3 own the first `levels` bits, classes 0, 2 and 4 the next `levels`.
void StorePowerRow(u32_be* bits, const TuningPartTables& t, const i32_be* owned, int32_t levels,
                   uint32_t first_bit) {
  for (int32_t level = 0; level < levels; level++) {
    const int32_t price_class = t.price_class;
    const uint32_t entry = uint32_t(price_class * levels + level);
    if (*Element<i32_be>(AddressOf(owned), entry) == 0) {
      continue;
    }
    if (price_class == 1 || price_class == 3) {
      SetPartOwned(bits, first_bit + uint32_t(level));
    } else if (price_class == 0 || price_class == 2 || price_class == 4) {
      SetPartOwned(bits, first_bit + uint32_t(levels + level));
    }
  }
}

}  // namespace

// TuningScreen::StoreOwnedParts (sub_821DB848): the owned flags written back as
// bits (LoadOwnedParts' inverse; bits are only ever set). The tires, wheels,
// interior item 0, accessories and meters go to the save, the rest to the garage
// car. Every wheel is marked owned on the screen on the way (TestAndSetWheelFlag).
void StoreOwnedParts(TuningScreen* screen) {
  TuningPartTables& t = screen->parts;
  u32_be* car = TuningGarageCar(screen).owned_parts;
  StorePowerRow(car, t, t.power_owned[0], 10, 0);
  StorePowerRow(car, t, t.power_1_owned[0], 7, 20);
  StoreOwnedRow(car, t.power_2_owned, 34, 7);
  StoreOwnedRow(car, t.power_3_owned, 41, 7);
  for (int item = 0; item < 3; item++) {
    StoreOwnedRow(car, t.train[item].owned, 48 + item * 7, 7);
  }
  StoreOwnedRow(car, t.train_3_owned, 69, 7);
  // Power train item 4: bits 76-79, 81-83 and 85-87.
  for (uint32_t level = 0; level < 10; level++) {
    if (t.train_4.owned[level] != 0) {
      SetPartOwned(car, level < 4 ? level + 76 : level < 7 ? level + 77 : level + 78);
    }
  }
  StoreOwnedRow(car, t.body.owned, 88, 7);
  // The tires: level 0 is always owned (bit 95); level L's option o owned (exactly
  // 1) sets bit 95 + L + 4 * o. Only tire item 0's flags are read.
  SetPartOwned(screen->save->unknown_104612, 95);
  for (uint32_t level = 1; level < 5; level++) {
    for (uint32_t option = 0; option < 3; option++) {
      if (t.tire_owned[level][option] == 1) {
        SetPartOwned(screen->save->unknown_104612, 95 + level + 4 * option);
      }
    }
  }
  for (int item = 0; item < 3; item++) {
    StoreOwnedRow(car, t.aero[item].owned, 108 + item * 11, 5);
  }
  // Aero item 3: with the sixth type, type 0 is bit 141, type 1 has none and the
  // rest sit one bit earlier.
  if (screen->has_sixth_type != 0) {
    for (uint32_t type = 0; type < 6; type++) {
      if (t.aero_3.owned[type] != 0 && type != 1) {
        SetPartOwned(car, type == 0 ? 141 : 140 + type);
      }
    }
  } else {
    StoreOwnedRow(car, t.aero_3.owned, 141, 5);
  }
  // Aero item 4 by type and the bonnet's choice.
  for (uint32_t type = 0; type < 5; type++) {
    if (t.aero_4_owned[type][0] != 0) {
      SetPartOwned(car, 152 + type);
    }
    if (t.aero_4_owned[type][1] != 0) {
      SetPartOwned(car, 158 + type);
    }
  }
  for (int item = 0; item < 4; item++) {
    StoreOwnedRow(car, t.aero_5_to_8[item].owned, 170 + item * 4, 4);
  }
  StoreOwnedRow(car, t.aero_9_owned, 186, 3);
  // The wheels: wheel number w at bit 189 + w, for each wheel the screen had
  // owned before marking it.
  for (int32_t wheel = 0; wheel < 179; wheel++) {
    if (TestAndSetWheelFlag(screen, wheel) != 0) {
      SetPartOwned(screen->save->unknown_104612, 189 + uint32_t(wheel));
    }
  }
  tuning_addons::StoreWheelsOwned(screen);  // addon wheels: owned in the sidecar save
  StoreOwnedRow(car, t.exterior_1.owned, 389, 2);
  StoreOwnedRow(car, t.exterior_3.owned, 391, 4);
  StoreOwnedRow(screen->save->unknown_104612, t.interior_0_owned, 395, 5);
  StoreOwnedRow(car, t.interior_1.owned, 400, 4);
  StoreOwnedRow(car, t.interior_2.owned, 404, 6);
  StoreOwnedRow(screen->save->unknown_104612, t.accessory_owned, 435, 4);
  // The meters: row r is kind 3 - r, its five variants at bits 416, 411, 421,
  // 431 and 426 plus the kind.
  static constexpr uint32_t kMeterBits[5] = {416, 411, 421, 431, 426};
  for (uint32_t row = 0; row < 4; row++) {
    for (uint32_t variant = 0; variant < 5; variant++) {
      if (t.meter_owned[row][variant] != 0) {
        SetPartOwned(screen->save->unknown_104612, kMeterBits[variant] + 3 - row);
      }
    }
  }
}

namespace {

// The dialogs OnDialogYes answers (TuningScreen::state).
struct YesDialog {
  static constexpr int32_t kBuy = 9;            // Buy the pick.
  static constexpr int32_t kEquip = 11;         // Fit the owned pick.
  static constexpr int32_t kApplyColor = 12;    // Keep the picked paint or light kit.
  static constexpr int32_t kDiscardColor = 13;  // Go back without it.
  static constexpr int32_t kRemove = 14;        // Take the fitted part off.
  static constexpr int32_t kRevertVinyls = 35;  // Leave the vinyl page, its changes undone.
  static constexpr int32_t kKeepVinyls = 36;    // Leave the vinyl page, its changes kept.
  static constexpr int32_t kClearLayer = 37;    // Empty the layer's saved copy.
};

// The pages the dialogs go back to.
struct BackTo {
  static constexpr int32_t kItems = 4;  // The category's items (TuningState::kCategoryMenu).
  static constexpr int32_t kWheelParts = 15;
  static constexpr int32_t kLightGroups = 19;
  static constexpr int32_t kVinylPages = 23;
  static constexpr int32_t kVinylLayers = 24;
  static constexpr int32_t kInteriorModes = 53;
  static constexpr int32_t kMeterSlots = 56;
  static constexpr int32_t kPickSlot = 57;
};

// The commands queued: the shop's dialog closes, then a movie step.
constexpr int32_t kCloseDialog = 64;
constexpr int32_t kOpenItems = 2;

constexpr int32_t kExterior = 5;
constexpr int32_t kInterior = 6;
constexpr uint32_t kPaintItem = 4;
constexpr uint32_t kLightKitItem = 5;
constexpr uint32_t kVinylItem = 6;
constexpr uint32_t kStickerItem = 7;
constexpr uint32_t kCockpitItem = 3;  // Interior item 3: an accessory or the meters.
constexpr int32_t kAllLightGroups = 3;
constexpr int32_t kStandVinyls = 6;  // TuningScreen::stand_action

void PushHistory(TuningScreen* screen, int32_t state) {
  *Element<i32_be>(AddressOf(screen->history), screen->history_depth) = state;
  screen->history_depth = uint8_t(screen->history_depth + 1);
}

// States popped off the history until `state` comes up (unchecked, as the game
// does it).
void PopHistoryTo(TuningScreen* screen, int32_t state) {
  do {
    screen->history_depth = uint8_t(screen->history_depth - 1);
    screen->state = int32_t(*Element<i32_be>(AddressOf(screen->history), screen->history_depth));
  } while (screen->state != state);
}

// The screen back on `state`'s page: the queue reset, the dialog's close queued,
// then `after`.
void CloseDialogTo(TuningScreen* screen, int32_t state, int32_t after) {
  PopHistoryTo(screen, state);
  ResetCommandQueue(screen->pages, screen->state);
  QueueCommands(screen->pages, kCloseDialog, after, screen->state);
}

// The category menu on the page's list: its rows and the page's cursor.
void ResetPageMenu(TuningScreen* screen) {
  const uint32_t count = TuningPageItemCount(screen);
  const uint32_t cursor = TuningPageCursor(screen);
  MenuCursor* menu = screen->category_menu;
  menu->left_right_step_rows = 0;
  menu->up_down_locked = 0;
  menu->player = 0;
  menu->side = 0;
  menu->unknown_60 = 8;
  menu->unknown_56 = 0;
  menu->unknown_44 = 0;
  menu->previous_row = int32_t(cursor);
  menu->row = int32_t(cursor);
  menu->moved = 0;
  menu->wraps = 1;
  menu->last_row = int32_t(count - 1);
  menu->first_row = 0;
}

// The aero lists keep their scrolled rows in the menu.
void KeepScrolledRows(TuningScreen* screen) {
  screen->category_menu->unknown_48 = uint32_t(screen->unknown_25100);
  screen->category_menu->unknown_52 = uint32_t(screen->unknown_25104);
}

bool OnCockpit(const TuningScreen* screen, int32_t mode) {
  return screen->category == kInterior && screen->item == kCockpitItem &&
         screen->interior_3_mode == mode;
}

// The light slots, by group (0 to 2, or 3 for all four; unchecked): words of
// TuningScreen::unknown_30580 and unknown_30628's six rows of four.
i32_be& LightSlot(i32_be* row, int32_t group) {
  return *Element<i32_be>(AddressOf(row), uint32_t(group));
}

struct LightRows {
  i32_be* kind_a;    // unknown_30580: kind 0 fitted.
  i32_be* colors_a;  // light_kit_colors_a, colors_b
  i32_be* colors_b;
  i32_be* row_0;     // unknown_30628[0..3]
  i32_be* row_1;     // [4..7]
  i32_be* kind_b;    // [8..11]: kind 1 fitted.
  i32_be* row_3;     // [12..15]
  i32_be* row_4;     // [16..19]
  i32_be* row_5;     // [20..23]

  explicit LightRows(TuningScreen* s)
      : kind_a(s->unknown_30580), colors_a(s->light_kit_colors_a),
        colors_b(s->light_kit_colors_b), row_0(&s->unknown_30628[0]), row_1(&s->unknown_30628[4]),
        kind_b(&s->unknown_30628[8]), row_3(&s->unknown_30628[12]),
        row_4(&s->unknown_30628[16]), row_5(&s->unknown_30628[20]) {}
};

// The "all groups" slot's words put back to its unfitted values, when a single
// group was picked.
void ClearAllGroupsSlot(const LightRows& r) {
  constexpr int32_t kNoColor = 180;
  r.kind_a[kAllLightGroups] = 0;
  r.colors_a[kAllLightGroups] = kNoColor;
  r.colors_b[kAllLightGroups] = kNoColor;
  r.row_0[kAllLightGroups] = kNoColor;
  r.kind_b[kAllLightGroups] = 0;
  r.row_3[kAllLightGroups] = 0;
  r.row_4[kAllLightGroups] = kNoColor;
}

// The light kit page's pick (kind 0's or kind 1's) fitted to its group.
void FitLightKit(TuningScreen* screen, int32_t kind) {
  const LightRows r(screen);
  const int32_t group = screen->light_kit_group;
  if (kind == 0) {
    const i32_be* pick = screen->light_kit_a;
    if (group == kAllLightGroups) {
      for (int32_t k = 0; k < 4; k++) {
        r.kind_a[k] = 1;
        r.kind_b[k] = 0;
        r.colors_a[k] = int32_t(pick[0]);
        r.colors_b[k] = int32_t(pick[1]);
        r.row_0[k] = int32_t(pick[2]);
        r.row_1[k] = int32_t(pick[3]);
        r.row_5[k] = int32_t(pick[3]);
      }
      return;
    }
    LightSlot(r.kind_a, group) = 1;
    LightSlot(r.kind_b, group) = 0;
    LightSlot(r.colors_a, group) = int32_t(pick[0]);
    LightSlot(r.colors_b, group) = int32_t(pick[1]);
    LightSlot(r.row_0, group) = int32_t(pick[2]);
    ClearAllGroupsSlot(r);
    for (int32_t k = 0; k < 4; k++) {
      r.row_1[k] = int32_t(pick[3]);
      r.row_5[k] = int32_t(pick[3]);
    }
  } else {
    const i32_be* pick = screen->light_kit_b;
    if (group == kAllLightGroups) {
      for (int32_t k = 0; k < 4; k++) {
        r.kind_b[k] = 1;
        r.kind_a[k] = 0;
        r.row_3[k] = int32_t(pick[0]);
        r.row_4[k] = int32_t(pick[1]);
        r.row_1[k] = int32_t(pick[2]);
        r.row_5[k] = int32_t(pick[2]);
      }
      return;
    }
    LightSlot(r.kind_b, group) = 1;
    LightSlot(r.kind_a, group) = 0;
    LightSlot(r.row_3, group) = int32_t(pick[0]);
    LightSlot(r.row_4, group) = int32_t(pick[1]);
    ClearAllGroupsSlot(r);
    for (int32_t k = 0; k < 4; k++) {
      r.row_1[k] = int32_t(pick[2]);
      r.row_5[k] = int32_t(pick[2]);
    }
  }
}

// The group's light kit taken off.
void RemoveLightKit(TuningScreen* screen) {
  constexpr int32_t kNoColor = 180;
  const LightRows r(screen);
  const int32_t group = screen->light_kit_group;
  if (group == kAllLightGroups) {
    for (int32_t k = 0; k < 4; k++) {
      r.kind_a[k] = 0;
      r.colors_a[k] = kNoColor;
      r.colors_b[k] = kNoColor;
      r.row_0[k] = kNoColor;
      r.row_1[k] = 0;
      r.kind_b[k] = 0;
      r.row_3[k] = 0;
      r.row_4[k] = kNoColor;
      r.row_5[k] = 0;
    }
    return;
  }
  LightSlot(r.kind_a, group) = 0;
  LightSlot(r.colors_a, group) = kNoColor;
  LightSlot(r.colors_b, group) = kNoColor;
  LightSlot(r.row_0, group) = kNoColor;
  LightSlot(r.kind_b, group) = 0;
  LightSlot(r.row_3, group) = 0;
  LightSlot(r.row_4, group) = kNoColor;
}

// The vinyl page's three layers: the saved copies put back (`keep` false) or
// made from them (`keep` true).
void CopyPageLayers(Guest& g, TuningScreen* screen, bool keep) {
  for (int32_t layer = 0; layer < 3; layer++) {
    const uint32_t index = uint32_t(int32_t(screen->editor_page) * 3 + layer);
    i32_be* id = Element<i32_be>(AddressOf(screen->vinyl_ids), index);
    i32_be* saved_id = Element<i32_be>(AddressOf(screen->saved_vinyl_ids), index);
    TuningDecal* decal = Element<TuningDecal>(AddressOf(screen->vinyls), index);
    TuningDecal* saved = Element<TuningDecal>(AddressOf(screen->saved_vinyls), index);
    if (keep) {
      *saved_id = int32_t(*id);
      renderer::Memcpy(g, AddressOf(saved), AddressOf(decal), uint32_t(sizeof(TuningDecal)));  // memcpy
    } else {
      *id = int32_t(*saved_id);
      renderer::Memcpy(g, AddressOf(decal), AddressOf(saved), uint32_t(sizeof(TuningDecal)));  // memcpy
    }
  }
}

// The kept page's images take the place of the shown ones (DecalImages::SwapKept)
// and are bound to the page's movie slots.
void KeepPageImages(TuningScreen* screen) {
  DecalImages* images = &screen->decal_images;
  images->unknown_8852 = 1;
  static constexpr int32_t kEntries[2][6] = {{0, 1, 2, 6, 7, 8}, {21, 22, 23, 27, 28, 29}};
  static constexpr int32_t kKept[2] = {0, 15};
  const int32_t page = screen->editor_page;
  if (page != 0 && page != 1) {
    return;
  }
  for (int32_t k = 0; k < 6; k++) {
    DecalImagesSwapKept(images, kKept[page] + k, kEntries[page][k]);
  }
  for (int32_t k = 0; k < 6; k++) {
    BindVinylTexture(images, kEntries[page][k], uint32_t(page));
  }
}

// The vinyl page left by its dialog: the queue back on the pages (the vinyl
// editor's close and slide, or the editors' common close), the layers written to
// the car and the stand refitted.
void LeaveVinylPage(Guest& g, TuningScreen* screen, bool keep) {
  screen->refresh = 1;
  PopHistoryTo(screen, BackTo::kVinylPages);
  ResetCommandQueue(screen->pages, screen->state);
  const bool vinyls = screen->category == kExterior && screen->item == kVinylItem;
  if (vinyls) {
    QueueCommands(screen->pages, 31, 15, screen->state);
  } else {
    QueueCommands(screen->pages, 53, 32, screen->state);
  }
  if (screen->category == kExterior && screen->item == kVinylItem) {
    CopyPageLayers(g, screen, keep);
    if (keep) {
      KeepPageImages(screen);
    }
  }
  StoreVinyls(screen);
  screen->stand_action = kStandVinyls;
  const CarSettings& settings = reinterpret_cast<const Car*>(TuningGarageCar(screen).car)->settings;
  FitSelectedCar(g, At<StandScreens>(*At<u32_be>(kStandScreens))->holder,
                 settings.levels[16], settings.levels[17]);
}

void AnswerBuy(TuningScreen* screen) {
  MenuCursor* menu = screen->category_menu;
  screen->money = int32_t(uint32_t(int32_t(screen->money)) - uint32_t(int32_t(screen->price)));
  const int32_t row = menu->row;
  screen->unknown_9740[2] = uint32_t(row);
  screen->dialog_cursor = uint8_t(row);
  MarkOwned(screen);
  screen->dialog_cursor = 0;
  screen->unknown_9666[0] = 0;
  screen->refresh = 1;
  PushHistory(screen, YesDialog::kBuy);
  // On to the fit dialog, its two rows.
  screen->state = YesDialog::kEquip;
  ResetCommandQueue(screen->pages, YesDialog::kEquip);
  menu = screen->category_menu;
  menu->first_row = 0;
  menu->last_row = 1;
  menu->wraps = 1;
  menu->moved = 0;
  menu->row = screen->dialog_cursor;
  menu->previous_row = screen->dialog_cursor;
  menu->unknown_44 = 0;
  menu->unknown_56 = 0;
  menu->unknown_60 = 8;
  menu->side = 0;
  menu->player = 0;
  menu->up_down_locked = 0;
  menu->left_right_step_rows = 0;
  ShowPage(screen->pages, screen->state);
}

void AnswerEquip(Guest& g, TuningScreen* screen) {
  // The meters' choice is fitted by the slot page (state 57).
  if (!OnCockpit(screen, 1)) {
    SetCurrentChoice(g, screen);
  }
  screen->unknown_9732 = 1;
  const int32_t category = screen->category;
  if (category == 2) {
    PopHistoryTo(screen, TuningState::kMainMenu);
  } else if (category == kExterior && screen->item == 0) {
    PopHistoryTo(screen, BackTo::kWheelParts);
    screen->wheel_brand = 0;
    screen->unknown_25208 = 0;
  } else if (OnCockpit(screen, 0)) {
    PopHistoryTo(screen, BackTo::kInteriorModes);
  } else if (OnCockpit(screen, 1)) {
    screen->unknown_9732 = 0;
    screen->unknown_33576[0] = 0;
    PushHistory(screen, YesDialog::kEquip);
    screen->state = BackTo::kPickSlot;
  } else {
    PopHistoryTo(screen, BackTo::kItems);
  }
  screen->refresh = 1;
  screen->unknown_9716 = 1;
  ResetCommandQueue(screen->pages, screen->state);
  const bool wheels = screen->category == kExterior && screen->item == 0;
  const bool cockpit = screen->category == kInterior && screen->item == kCockpitItem;
  if (screen->category == 4 || (!wheels && !cockpit)) {
    ResetPageMenu(screen);
  }
  if (screen->category == 4) {
    KeepScrolledRows(screen);
  }
  // The dialog's close, then the page's movie step. (BackTo::kMeterSlots isn't
  // reached here.)
  const int32_t state = screen->state;
  switch (state) {
    case TuningState::kMainMenu: QueueCommands(screen->pages, kCloseDialog, 0, state); break;
    case BackTo::kItems: QueueCommands(screen->pages, kCloseDialog, kOpenItems, state); break;
    case BackTo::kWheelParts: QueueCommands(screen->pages, kCloseDialog, 7, state); break;
    case BackTo::kInteriorModes: QueueCommands(screen->pages, kCloseDialog, 54, state); break;
    case BackTo::kPickSlot: QueueCommands(screen->pages, kCloseDialog, 58, state); break;
    default: break;
  }
}

// Paint (item 4) and light kits (item 5): the picked color kept, or dropped.
void AnswerColor(TuningScreen* screen, bool apply) {
  screen->unknown_9732 = 1;
  screen->refresh = 1;
  screen->unknown_9716 = 1;
  if (screen->category != kExterior) {
    return;
  }
  if (screen->item == kPaintItem) {
    CloseDialogTo(screen, BackTo::kItems, kOpenItems);
    if (apply) {
      screen->paint_hue = int32_t(screen->picked_hue);
      screen->paint_saturation = int32_t(screen->picked_saturation);
      screen->paint_value = int32_t(screen->picked_value);
      screen->paint_type = int32_t(screen->picked_paint_type);
    } else {
      screen->picked_hue = int32_t(screen->paint_hue);
      screen->picked_saturation = int32_t(screen->paint_saturation);
      screen->picked_value = int32_t(screen->paint_value);
      screen->picked_paint_type = int32_t(screen->paint_type);
    }
  } else if (screen->item == kLightKitItem &&
             (screen->light_kit_kind == 0 || screen->light_kit_kind == 1)) {
    const int32_t kind = screen->light_kit_kind;
    CloseDialogTo(screen, BackTo::kLightGroups, 11);
    if (apply) {
      FitLightKit(screen, kind);
    }
  }
}

void AnswerRemove(Guest& g, TuningScreen* screen) {
  screen->unknown_9732 = 1;
  screen->refresh = 1;
  screen->unknown_9716 = 1;
  const int32_t category = screen->category;
  const uint32_t item = screen->item;
  if (category == 4 && ((item == 3 && screen->type == 1) || (item == 9 && screen->type == 0))) {
    // Back to the aero items, the stock type fitted.
    PopHistoryTo(screen, BackTo::kItems);
    ResetCommandQueue(screen->pages, screen->state);
    ResetPageMenu(screen);
    KeepScrolledRows(screen);
    QueueCommands(screen->pages, kCloseDialog, kOpenItems, screen->state);
    SetCurrentChoice(g, screen);
  } else if (category == kExterior && item == kLightKitItem) {
    CloseDialogTo(screen, BackTo::kLightGroups, 11);
    RemoveLightKit(screen);
  } else if (OnCockpit(screen, 0)) {
    CloseDialogTo(screen, BackTo::kInteriorModes, 54);
    SetCurrentChoice(g, screen);
  } else if (OnCockpit(screen, 1)) {
    CloseDialogTo(screen, BackTo::kMeterSlots, 57);
    *Element<i32_be>(AddressOf(screen->parts.meter_slots), screen->unknown_33576[0]) = -1;
  }
}

void AnswerClearLayer(TuningScreen* screen) {
  if (screen->category != kExterior) {
    return;
  }
  const uint32_t item = screen->item;
  if (item != kVinylItem && item != kStickerItem) {
    return;
  }
  screen->refresh = 1;
  PopHistoryTo(screen, BackTo::kVinylLayers);
  if (item == kVinylItem) {
    ResetCommandQueue(screen->pages, screen->state);
    QueueCommands(screen->pages, 31, 16, screen->state);
  }
  if (screen->category == kExterior && screen->item == kVinylItem) {
    const uint32_t index =
        uint32_t(int32_t(screen->editor_page) * 3 + int32_t(screen->editor_slot));
    *Element<i32_be>(AddressOf(screen->saved_vinyl_ids), index) = -1;
    TuningDecal* saved = Element<TuningDecal>(AddressOf(screen->saved_vinyls), index);
    saved->angle = float(*At<f32_be>(0x82000A24));  // 0
    saved->x = 0;
    saved->scale = float(*At<f32_be>(0x82000A20));  // 1
    saved->y = 0;
    saved->flip = 0;
    saved->unknown_20 = 0;
  }
}

}  // namespace

// TuningScreen::OnDialogYes (sub_821E0A60): the shop's dialogs answered yes (buy,
// fit, keep or drop a color, remove, the vinyl page's leave and layer dialogs),
// then the sticker editor's (OnStickerDialogYes).
void OnDialogYes(Guest& g, TuningScreen* screen) {
  // The game's frame, so the sticker editor's answer builds its records where it did.
  guest::StackFrame frame(g.ctx, 112);
  switch (int32_t(screen->state)) {
    case YesDialog::kBuy: AnswerBuy(screen); break;
    case YesDialog::kEquip: AnswerEquip(g, screen); break;
    case YesDialog::kApplyColor: AnswerColor(screen, true); break;
    case YesDialog::kDiscardColor: AnswerColor(screen, false); break;
    case YesDialog::kRemove: AnswerRemove(g, screen); break;
    case YesDialog::kRevertVinyls: LeaveVinylPage(g, screen, false); break;
    case YesDialog::kKeepVinyls: LeaveVinylPage(g, screen, true); break;
    case YesDialog::kClearLayer: AnswerClearLayer(screen); break;
    default: break;
  }
  OnStickerDialogYes(g, screen);
}

}  // namespace game

// r3 the screen.
extern "C" GUEST_FUNC(sub_821CF1F8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  game::MoveItem(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// r3 the screen.
extern "C" GUEST_FUNC(sub_821CFF40) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  game::MoveLevel(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// r3 the screen.
extern "C" GUEST_FUNC(sub_821D2A50) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  game::MoveOptionRow(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// r3 the screen.
extern "C" GUEST_FUNC(sub_821D3B18) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  game::MoveOption(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// r3 the screen.
extern "C" GUEST_FUNC(sub_821D17D8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  game::MoveType(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}

// r3 the screen, r4 the dispatcher.
extern "C" GUEST_FUNC(sub_821E4D10) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  game::HandleTuningInput(g, guest::At<game::TuningScreen>(ctx.r3.u32),
                          guest::At<game::MessageDispatcher>(ctx.r4.u32));
}

// r3 the screen.
extern "C" GUEST_FUNC(sub_821DB848) {
  GUEST_FUNC_PROLOGUE();
  game::StoreOwnedParts(guest::At<game::TuningScreen>(ctx.r3.u32));
}

// r3 the screen (the machine's dialog-yes functor).
extern "C" GUEST_FUNC(sub_821E0A60) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  game::OnDialogYes(g, guest::At<game::TuningScreen>(ctx.r3.u32));
}
