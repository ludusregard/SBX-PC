// The type 6 and 7 menus' car list: its panels (the tabs, the car rows, the
// colors, the car's info, the two-player confirmation) and the panel set that
// runs them. Each panel finds
// its UI movie through its PanelGroup (PanelGroup::Movie, sub_82256940) on
// every call; nothing is kept between calls.

#include "base/float_convert.h"
#include "game/car_registry.h"
#include "game/archive.h"
#include "game/car_screens.h"

#include "base/settings.h"
#include "game/garage_stage.h"
#include "game/memory.h"
#include "game/menu_sounds.h"
#include "game/mode_tick.h"
#include "game/physics.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/car_spec.h"
#include "game/stand_models.h"
#include "game/type67_modes.h"
#include "game/type67_screens.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/vehicle.h"
#include "game/material_passes.h"
#include "game/power_graph.h"
#include "renderer/buffers.h"
#include "subtick/per_frame_logic.h"
#include "game/units.h"

#include <algorithm>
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


constexpr uint32_t kConfirmPanelVtable = 0x82000A40;
constexpr uint32_t kCarPanelBaseVtable = 0x82010E70;
constexpr uint32_t kPanel7CVtable = 0x82010B9C;
constexpr uint32_t kPanelGroupBaseVtable = 0x82010644;
// A car list entry's car id (after its 8,432-byte spec).
constexpr uint32_t kEntryCarId = 8432;
// Its color shown (the colors' row), set by the tabs and the pages.
constexpr uint32_t kEntryColor = 8436;
u32_be& EntryColor(uint32_t entry) { return *At<u32_be>(entry + kEntryColor); }
// Its spec's name string byte (+769, from string 1935).
constexpr uint32_t kEntryNameByte = 769;

// --- UI movie calls the panels make: UiMovie::FindNode (sub_8211A748),
// PlayNamed (sub_8211DC88), FinishNamed (sub_8211E0E0), LoopNamed and
// UnloopNamed (sub_8211DFA0, sub_8211DFF0), FinishAll (sub_8211E1B8) through
// their C++.

// PanelGroup::Movie (sub_82256940): the group's movie, by its key.
UiMovie* GroupMovie(Guest& g, uint32_t group) { return game::PanelGroupMovie(guest::At<game::PanelGroup>(group)); }

bool IsNamedActive(Guest& g, UiMovie* movie, int32_t named) {
  return UiMovieIsNamedActive(movie, named) != 0;  // UiMovie::IsNamedActive
}

// Starts a named animation once (with_next 1, not held).
void Play(Guest& g, UiMovie* movie, int32_t named, uint32_t remove_at_end = 0) {
  UiMoviePlayNamed(g, movie, named, 1, 0, remove_at_end, 0);
}

// Starts it again from the start and loops it.
void PlayLooped(Guest& g, UiMovie* movie, int32_t named) {
  UiMovieFinishNamed(g, movie, named);
  Play(g, movie, named);
  UiMovieMoveNamedAnimation(movie, named, true);
}

void FinishIfSet(Guest& g, UiMovie* movie, int32_t named) {
  if (named >= 0) {
    UiMovieFinishNamed(g, movie, named);
  }
}

MovieGroup* FindGroup(UiMovie* movie, int32_t scene, int32_t index) {
  return reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, scene, index));
}

MovieGroup* ChildGroup(MovieGroup* group, uint32_t index) {
  return reinterpret_cast<MovieGroup*>(Child(group, index));
}

}  // namespace

// --- PanelGroup

// PanelGroup::SetCaption (sub_8224C8F8): the caption node's text, its scroll
// restarted. SetText's arguments after the string are left as the caller had
// them, as the original leaves them.
void PanelGroupSetCaption(Guest& g, PanelGroup* group, uint32_t text) {
  UiMovie* movie = GroupMovie(g, AddressOf(group));
  const int32_t scene = group->words[1];
  if (int32_t(group->words[6]) < 0) {
    return;
  }
  UiMovieSetText(g, movie, scene, group->words[6], text);
  UiMovieScrollText(g, movie, scene, group->words[6], 1u);      // UiMovie::SetTextScroll
  UiMovieRestartTextScroll(g, movie, scene, group->words[6]);
}

// PanelPart::FinishAll (sub_8224AA60): every animation of the panel's movie
// finished. Any panel with its group at +4.
void PanelFinishAll(Guest& g, uint32_t group) { UiMovieFinishAll(g, GroupMovie(g, group)); }

// --- The colors (ColorPanel: screen_constructors.h's PanelD, its group at +4)

namespace {

// PanelD's words (from +8).
enum ColorPanelWord {
  kColorScene = 0,           // +8
  kColorNode = 1,            // +12
  kColorShow = 2,            // +16 named animations from here
  kColorHide = 3,            // +20
  kColorFirstRow = 4,        // +24 the rows' highlights, by row
  kColorStepBack = 5,        // +28 the cursor's step animations
  kColorStepOn = 6,          // +32
  kColorPageOn = 7,          // +36 the page's turns
  kColorPageBack = 8,        // +40
  kColorPageOnEnd = 9,       // +44 finished on a turn
  kColorPageBackEnd = 10,    // +48
  kColorArrowsA = 11,        // +52 the arrows' loops (-1 none)
  kColorArrowsB = 12,        // +56
  kColorArrowsNode = 13,     // +60 nodes and children from here
  kColorCursorChild = 14,    // +64
  kColorRowsChild = 15,      // +68
  kColorLeftArrowNode = 16,  // +72 (-1 none)
  kColorRightArrowNode = 17, // +76 (-1 none)
  kColorSwatchChild = 18,    // +80 a row's swatch
};

int32_t Word(const PanelD* panel, ColorPanelWord word) { return panel->words[word]; }
UiMovie* Movie(Guest& g, const PanelD* panel) { return GroupMovie(g, panel->unknown_4); }

MovieGroup* ColorRows(UiMovie* movie, const PanelD* panel, MovieGroup** scene) {
  *scene = FindGroup(movie, Word(panel, kColorScene), Word(panel, kColorNode));
  return ChildGroup(*scene, Word(panel, kColorRowsChild));
}

}  // namespace

// ColorPanel::Show (sub_8224AA88)
void ColorPanelShow(Guest& g, PanelD* panel) {
  UiMovie* movie = Movie(g, panel);
  Play(g, movie, Word(panel, kColorShow), 1);
  FinishIfSet(g, movie, Word(panel, kColorArrowsA));
  FinishIfSet(g, movie, Word(panel, kColorArrowsB));
}

// ColorPanel::Hide (sub_8224AB08): the row's highlight stopped.
void ColorPanelHide(Guest& g, PanelD* panel, int32_t row) {
  UiMovie* movie = Movie(g, panel);
  const int32_t highlight = Word(panel, kColorFirstRow) + row;
  UiMovieFinishNamed(g, movie, highlight);
  UiMovieMoveNamedAnimation(movie, highlight, false);
  Play(g, movie, Word(panel, kColorHide), 1);
  FinishIfSet(g, movie, Word(panel, kColorArrowsA));
  FinishIfSet(g, movie, Word(panel, kColorArrowsB));
}

// ColorPanel::Select (sub_8224AB90): the row's highlight and the arrows looped.
void ColorPanelSelect(Guest& g, PanelD* panel, int32_t row) {
  UiMovie* movie = Movie(g, panel);
  UiMovieFinishNamed(g, movie, Word(panel, kColorFirstRow));
  const int32_t highlight = Word(panel, kColorFirstRow) + row;
  Play(g, movie, highlight);
  UiMovieMoveNamedAnimation(movie, highlight, true);
  for (ColorPanelWord arrows : {kColorArrowsA, kColorArrowsB}) {
    if (Word(panel, arrows) >= 0) {
      PlayLooped(g, movie, Word(panel, arrows));
    }
  }
}

// ColorPanel::IsShown (sub_8224AC68)
bool ColorPanelIsShown(Guest& g, PanelD* panel) {
  return !IsNamedActive(g, Movie(g, panel), Word(panel, kColorShow));
}

// ColorPanel::IsHidden (sub_8224ACA8): the game asks twice.
bool ColorPanelIsHidden(Guest& g, PanelD* panel) {
  UiMovie* movie = Movie(g, panel);
  IsNamedActive(g, movie, Word(panel, kColorHide));
  return !IsNamedActive(g, movie, Word(panel, kColorHide));
}

// ColorPanel::IsIdle (sub_8224AD00): no page turn playing.
bool ColorPanelIsIdle(Guest& g, PanelD* panel) {
  UiMovie* movie = Movie(g, panel);
  const bool back = IsNamedActive(g, movie, Word(panel, kColorPageBack));
  const bool on = IsNamedActive(g, movie, Word(panel, kColorPageOn));
  return !(back || on);
}

// ColorPanel::SetArrows (sub_8224AD48): the arrows node shows when either
// shows; the left and right arrows each by their flag.
void ColorPanelSetArrows(Guest& g, PanelD* panel, int32_t left, int32_t right) {
  UiMovie* movie = Movie(g, panel);
  const int32_t scene = Word(panel, kColorScene);
  MovieNode* arrows = UiMovieFindNode(movie, scene, Word(panel, kColorArrowsNode));
  arrows->visible = left == right ? uint32_t(left) : 1u;
  if (Word(panel, kColorLeftArrowNode) >= 0) {
    UiMovieFindNode(movie, scene, Word(panel, kColorLeftArrowNode))->visible = uint32_t(left);
  }
  if (Word(panel, kColorRightArrowNode) >= 0) {
    UiMovieFindNode(movie, scene, Word(panel, kColorRightArrowNode))->visible = uint32_t(right);
  }
}

// ColorPanel::ShowSwatches (sub_8224ADD0): the first `count` rows shown.
void ColorPanelShowSwatches(Guest& g, PanelD* panel, int32_t count) {
  MovieGroup* scene = nullptr;
  MovieGroup* rows = ColorRows(Movie(g, panel), panel, &scene);
  for (int32_t i = 0; i < rows->child_count; i++) {
    Child(scene, i + rows->first_child)->visible = i < count ? 1u : 0u;
  }
}

// ColorPanel::PlaceCursor (sub_8224AE58): 32 units a row.
void ColorPanelPlaceCursor(Guest& g, PanelD* panel, int32_t row) {
  MovieGroup* scene = FindGroup(Movie(g, panel), Word(panel, kColorScene), Word(panel, kColorNode));
  const float y = float(row * 32 + 8);
  Child(scene, Word(panel, kColorCursorChild))->y = y;
}

// ColorPanel::SetCount (sub_8224AED0): the rows shown and, unless the panel
// has none, the caption (string 553).
void ColorPanelSetCount(Guest& g, PanelD* panel, int32_t count) {
  ColorPanelShowSwatches(g, panel, count);
  if (panel->unknown_88 == 0) {
    PanelGroupSetCaption(g, At<PanelGroup>(panel->unknown_4), 553);
  }
}

// ColorPanel::SetSwatch (sub_8224AF18): a row's swatch color (three words).
void ColorPanelSetSwatch(Guest& g, PanelD* panel, int32_t row, const i32_be* rgb) {
  MovieGroup* scene = nullptr;
  MovieGroup* rows = ColorRows(Movie(g, panel), panel, &scene);
  MovieGroup* entry = ChildGroup(scene, rows->first_child + row);
  MovieNode* swatch = Child(entry, Word(panel, kColorSwatchChild));
  swatch->red = rgb[0];
  swatch->green = rgb[1];
  swatch->blue = rgb[2];
}

// ColorPanel::SetSwatches (sub_8224AF90): the rows from `first` on, wrapping.
void ColorPanelSetSwatches(Guest& g, PanelD* panel, SwatchList* list, int32_t first) {
  for (uint32_t i = 0; i < list->count; i++) {
    const uint32_t color = list->colors[(i + uint32_t(first)) % list->count];
    ColorPanelSetSwatch(g, panel, int32_t(i), At<i32_be>(color));
  }
}

// ColorPanel::Move (sub_8224AFF8): the highlight from row `from` to `to`;
// the cursor steps by `step` (or is placed, `place`), and a page turn
// (`page` -1 or 1) shows the colors from `first` on.
void ColorPanelMove(Guest& g, PanelD* panel, int32_t to, int32_t from, int32_t page,
                    int32_t first, int32_t step, int32_t place, SwatchList* list) {
  UiMovie* movie = Movie(g, panel);
  const int32_t rows = Word(panel, kColorFirstRow);
  UiMovieFinishNamed(g, movie, rows + from);
  UiMovieFinishNamed(g, movie, rows + to);
  Play(g, movie, rows + to);
  UiMovieMoveNamedAnimation(movie, rows + to, true);
  UiMovieFinishNamed(g, movie, Word(panel, kColorStepBack));
  UiMovieFinishNamed(g, movie, Word(panel, kColorStepOn));
  if (place == 0) {
    if (step > 0) {
      Play(g, movie, Word(panel, kColorStepOn));
    } else if (step < 0) {
      Play(g, movie, Word(panel, kColorStepBack));
    }
  } else {
    ColorPanelPlaceCursor(g, panel, to);
  }
  if (page == 0) {
    return;
  }
  ColorPanelSetSwatches(g, panel, list, first);
  UiMovieFinishNamed(g, movie, Word(panel, kColorPageOnEnd));
  UiMovieFinishNamed(g, movie, Word(panel, kColorPageBackEnd));
  if (page < 0) {
    Play(g, movie, Word(panel, kColorPageBack));
  } else {
    Play(g, movie, Word(panel, kColorPageOn));
  }
}

// --- The car's info (CarPanel: screen_constructors.h's PanelC, its group at +12)

namespace {

// PanelC's words (from +8).
enum CarPanelWord {
  kCarAction = 0,         // +8 the action whose highlight plays (-1 none)
  kCarGroup = 1,          // +12
  kCarScene = 2,          // +16
  kCarTextsNode = 3,      // +20
  kCarStatsNode = 4,      // +24
  kCarPriceNode = 5,      // +28
  kCarButtonsScene = 6,   // +32
  kCarNameNode = 7,       // +36
  kCarShowA = 8,          // +40 named animations from here
  kCarShowB = 9,          // +44
  kCarHideA = 10,         // +48
  kCarHideB = 11,         // +52
  kCarShowAgain = 12,     // +56
  kCarArrowsA = 13,       // +60
  kCarArrowsB = 14,       // +64
  kCarFirstAction = 15,   // +68 the actions' highlights, 10 of them
  kCarStepBack = 25,      // +108
  kCarStepOn = 26,        // +112
  kCarStatsIn = 27,       // +116
  kCarStatsOut = 28,      // +120
  kCarLoopA = 29,         // +124 (-1 none)
  kCarLoopB = 30,         // +128
  kCarNameChild = 31,     // +132 children from here (-1 none)
  kCarMakerChild = 32,    // +136
  kCarModelChild = 33,    // +140
  kCarTextsChild = 34,    // +144 (and the one after)
  kCarCursorChild = 36,   // +152
  kCarStatChildren = 38,  // +160 to +244: the stats' texts
  kCarPriceChild = 63,    // +260
  kCarPriceLabelChild = 64,  // +264
  kCarYenChild = 65,      // +268
  kCarFirstButton = 66,   // +272 the button prompts' nodes, 6 of them
};
constexpr int kCarActions = 10;

int32_t Word(const PanelC* panel, int word) { return panel->words[word]; }
UiMovie* Movie(Guest& g, const PanelC* panel) { return GroupMovie(g, Word(panel, kCarGroup)); }
int32_t ActionHighlight(const PanelC* panel, int32_t action) {
  return Word(panel, kCarFirstAction + action);
}

// The highlight of the action playing finished.
void StopAction(Guest& g, PanelC* panel, UiMovie* movie) {
  if (Word(panel, kCarAction) >= 0) {
    UiMovieFinishNamed(g, movie, ActionHighlight(panel, Word(panel, kCarAction)));
    panel->words[kCarAction] = -1;
  }
}

// Whether any of the panel's `count` animations from `word` on plays.
bool AnyActive(Guest& g, UiMovie* movie, const PanelC* panel, int word, int count) {
  for (int i = 0; i < count; i++) {
    if (IsNamedActive(g, movie, Word(panel, word + i))) {
      return true;
    }
  }
  return false;
}

// UiMovie::SetNodeText (sub_8211C9B0): the arguments after the string id are
// the caller's.
void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t text) {
  UiMovieSetNodeText(g, movie, node, text);
}
void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t text, uint32_t argument) {
  UiMovieSetNodeText(g, movie, node, text, argument);
}
// With a float argument: a double, in f1 and in r6's bits (a vararg, as the
// game passes it).
void SetNodeTextFloat(Guest& g, UiMovie* movie, MovieNode* node, uint32_t text, float value) {
  g.ctx.f1.f64 = double(value);
  UiMovieSetNodeText(g, movie, node, text, std::bit_cast<uint64_t>(double(value)));
}

}  // namespace

// CarPanel::SetTexts (sub_8224B268): the panel's two text ids (+276, +280).
void CarPanelSetTexts(Guest& g, PanelC* panel) {
  UiMovie* movie = Movie(g, panel);
  MovieGroup* scene = FindGroup(movie, Word(panel, kCarScene), Word(panel, kCarTextsNode));
  SetNodeText(g, movie, Child(scene, Word(panel, kCarTextsChild)), panel->unknown_276[0]);
  SetNodeText(g, movie, Child(scene, Word(panel, kCarTextsChild) + 1), panel->unknown_276[1]);
}

// CarPanel::SetButtons (sub_8224B2D8): the four button prompts' pictures (-1
// hides one); the last two are hidden.
void CarPanelSetButtons(Guest& g, PanelC* panel, const int32_t (&pictures)[4]) {
  UiMovie* movie = Movie(g, panel);
  const int32_t scene = Word(panel, kCarButtonsScene);
  for (int i = 0; i < 4; i++) {
    const int32_t node = Word(panel, kCarFirstButton) + i;
    if (pictures[i] == -1) {
      UiMovieHideNode(movie, scene, node);  // UiMovie::HideNode
    } else {
      UiMovieShowNode(movie, scene, node);  // UiMovie::ShowNode
      UiMovieSetNodeTexture(movie, Word(panel, kCarButtonsScene), Word(panel, kCarFirstButton) + i,
             pictures[i]);  // UiMovie::SetNodeTexture
    }
  }
  UiMovieHideNode(movie, scene, Word(panel, kCarFirstButton) + 4);
  UiMovieHideNode(movie, scene, Word(panel, kCarFirstButton) + 5);
}

// CarPanel::PlaceCursor (sub_8224B418): 40 units an action.
void CarPanelPlaceCursor(Guest& g, PanelC* panel, int32_t action) {
  if (Word(panel, kCarCursorChild) < 0) {
    return;
  }
  MovieGroup* scene = FindGroup(Movie(g, panel), Word(panel, kCarScene), Word(panel, kCarTextsNode));
  const float y = float(action * 40);
  Child(scene, Word(panel, kCarCursorChild))->y = y;
}

// CarPanel::Show (sub_8224B498): every action's highlight reset, the panel
// shown and its loops started.
void CarPanelShow(Guest& g, PanelC* panel) {
  UiMovie* movie = Movie(g, panel);
  StopAction(g, panel, movie);
  for (int i = 0; i < kCarActions; i++) {
    const int32_t highlight = ActionHighlight(panel, i);
    if (!IsNamedActive(g, movie, highlight)) {
      Play(g, movie, highlight);
    }
    UiMovieFinishNamed(g, movie, highlight);
  }
  Play(g, movie, Word(panel, kCarShowA), 1);
  Play(g, movie, Word(panel, kCarShowB), 1);
  for (int loop : {kCarLoopA, kCarLoopB}) {
    if (Word(panel, loop) >= 0 && !IsNamedActive(g, movie, Word(panel, loop))) {
      Play(g, movie, Word(panel, loop));
      UiMovieMoveNamedAnimation(movie, Word(panel, loop), true);
    }
  }
  FinishIfSet(g, movie, Word(panel, kCarArrowsA));
  FinishIfSet(g, movie, Word(panel, kCarArrowsB));
}

// CarPanel::ShowAgain (sub_8224B618)
void CarPanelShowAgain(Guest& g, PanelC* panel) {
  UiMovie* movie = Movie(g, panel);
  StopAction(g, panel, movie);
  if (Word(panel, kCarShowAgain) >= 0) {
    Play(g, movie, Word(panel, kCarShowAgain), 1);
  }
  FinishIfSet(g, movie, Word(panel, kCarArrowsA));
  FinishIfSet(g, movie, Word(panel, kCarArrowsB));
}

// CarPanel::Hide (sub_8224B6C8)
void CarPanelHide(Guest& g, PanelC* panel) {
  UiMovie* movie = Movie(g, panel);
  StopAction(g, panel, movie);
  FinishIfSet(g, movie, Word(panel, kCarArrowsA));
  FinishIfSet(g, movie, Word(panel, kCarArrowsB));
  Play(g, movie, Word(panel, kCarHideA), 1);
  Play(g, movie, Word(panel, kCarHideB), 1);
}

// CarPanel::Select (sub_8224B768): the action's highlight looped and, with
// `arrows`, the arrows.
void CarPanelSelect(Guest& g, PanelC* panel, uint32_t arrows) {
  UiMovie* movie = Movie(g, panel);
  if (Word(panel, kCarAction) >= 0) {
    PlayLooped(g, movie, ActionHighlight(panel, Word(panel, kCarAction)));
  }
  if (arrows == 0) {
    return;
  }
  for (int word : {kCarArrowsA, kCarArrowsB}) {
    if (Word(panel, word) >= 0) {
      PlayLooped(g, movie, Word(panel, word));
    }
  }
}

namespace {

// The highlight from action `from` to `to`.
void MoveHighlight(Guest& g, PanelC* panel, UiMovie* movie, int32_t to, int32_t from) {
  UiMovieFinishNamed(g, movie, ActionHighlight(panel, from));
  UiMovieMoveNamedAnimation(movie, ActionHighlight(panel, from), false);
  UiMovieFinishNamed(g, movie, ActionHighlight(panel, to));
  UiMovieMoveNamedAnimation(movie, ActionHighlight(panel, to), false);
  Play(g, movie, ActionHighlight(panel, to));
  UiMovieMoveNamedAnimation(movie, ActionHighlight(panel, to), true);
  UiMovieFinishNamed(g, movie, Word(panel, kCarStepBack));
  UiMovieFinishNamed(g, movie, Word(panel, kCarStepOn));
}

}  // namespace

// CarPanel::Move (sub_8224B870): the cursor steps (`step` 1 or -1).
void CarPanelMove(Guest& g, PanelC* panel, int32_t to, int32_t from, int32_t step) {
  UiMovie* movie = Movie(g, panel);
  MoveHighlight(g, panel, movie, to, from);
  if (step == 1) {
    Play(g, movie, Word(panel, kCarStepOn));
  } else if (step == -1) {
    Play(g, movie, Word(panel, kCarStepBack));
  }
}

// CarPanel::Pick (sub_8224BAC8): the cursor placed.
void CarPanelPick(Guest& g, PanelC* panel, int32_t to, int32_t from) {
  UiMovie* movie = Movie(g, panel);
  MoveHighlight(g, panel, movie, to, from);
  CarPanelPlaceCursor(g, panel, to);
}

// CarPanel::SetName (sub_8224B950): the caption from the car's id (+8432 of
// its entry), unless the panel has none (+316). The movie is looked up and
// not used.
void CarPanelSetName(Guest& g, PanelC* panel, uint32_t entry) {
  Movie(g, panel);
  if (panel->unknown_276[10] == 0) {
    const uint32_t car_id = *At<u32_be>(entry + kEntryCarId);
    PanelGroupSetCaption(g, At<PanelGroup>(Word(panel, kCarGroup)), CarString(CarText::kHelp, int32_t(uint32_t(car_id))));
  }
}

// CarPanel::StopArrows (sub_8224B9A8)
void CarPanelStopArrows(Guest& g, PanelC* panel) {
  UiMovie* movie = Movie(g, panel);
  FinishIfSet(g, movie, Word(panel, kCarArrowsA));
  FinishIfSet(g, movie, Word(panel, kCarArrowsB));
}

// CarPanel::PlayStats (sub_8224BA08) and PlayStatsOut (sub_8224BA68)
void CarPanelPlayStats(Guest& g, PanelC* panel, bool out) {
  UiMovie* movie = Movie(g, panel);
  const int32_t named = Word(panel, out ? kCarStatsOut : kCarStatsIn);
  UiMovieFinishNamed(g, movie, named);
  Play(g, movie, named);
}

// CarPanel::IsShown (sub_8224BB80), IsHidden (sub_8224BC20)
bool CarPanelIsShown(Guest& g, PanelC* panel) {
  return !AnyActive(g, Movie(g, panel), panel, kCarShowA, 2);
}
bool CarPanelIsHidden(Guest& g, PanelC* panel) {
  return !AnyActive(g, Movie(g, panel), panel, kCarHideA, 2);
}

// CarPanel::IsShownAgain (sub_8224BBE0), StatsShown (sub_8224BC80),
// StatsHidden (sub_8224BCC0): the named animation done.
bool CarPanelIsDone(Guest& g, PanelC* panel, int word) {
  return !IsNamedActive(g, Movie(g, panel), Word(panel, word));
}

// CarPanel::SetPrice (sub_8224C1C8)
void CarPanelSetPrice(Guest& g, PanelC* panel, uint32_t price) {
  UiMovie* movie = Movie(g, panel);
  MovieGroup* scene = FindGroup(movie, Word(panel, kCarScene), Word(panel, kCarPriceNode));
  UiMovieSetNodeNumberText(g, movie, Child(scene, Word(panel, kCarPriceChild)), price);
  SetNodeText(g, movie, Child(scene, Word(panel, kCarYenChild)), 436);
  SetNodeText(g, movie, Child(scene, Word(panel, kCarPriceLabelChild)), 528, price);
}

// CarPanelBase::SetCarName (sub_8224C258): slot 2; the maker and model
// strings from `car`, the name from `name`.
void CarPanelBaseSetCarName(Guest& g, PanelC* panel, int32_t car, int32_t name) {
  UiMovie* movie = Movie(g, panel);
  MovieGroup* scene = FindGroup(movie, -1, Word(panel, kCarNameNode));
  if (Word(panel, kCarNameChild) >= 0) {
    SetNodeText(g, movie, Child(scene, Word(panel, kCarNameChild)), name + 1935);
  }
  if (Word(panel, kCarMakerChild) >= 0) {
    SetNodeText(g, movie, Child(scene, Word(panel, kCarMakerChild)), CarString(CarText::kMaker, int32_t(uint32_t(car))));
  }
  if (Word(panel, kCarModelChild) >= 0) {
    SetNodeText(g, movie, Child(scene, Word(panel, kCarModelChild)), CarString(CarText::kName, int32_t(uint32_t(car))));
  }
}

// Panel7C's slot 2 (sub_8223F380): the same through UiMovie::SetText (scene
// -1), its arguments after the string left as they were.
void Panel7CSetCarName(Guest& g, PanelC* panel, int32_t car, int32_t name) {
  UiMovie* movie = Movie(g, panel);
  if (Word(panel, kCarNameChild) >= 0) {
    UiMovieSetText(g, movie, -1, Word(panel, kCarNameChild), name + 1935);
  }
  if (Word(panel, kCarMakerChild) >= 0) {
    UiMovieSetText(g, movie, -1, Word(panel, kCarMakerChild), CarString(CarText::kMaker, int32_t(uint32_t(car))));
  }
  if (Word(panel, kCarModelChild) >= 0) {
    UiMovieSetText(g, movie, -1, Word(panel, kCarModelChild), CarString(CarText::kName, int32_t(uint32_t(car))));
  }
}

// Panel6C's and Panel7C's slot 3 (sub_8222F850, sub_8223F400): their
// arrows' node (2 or 8) shown or hidden.
void CarPanelShowArrowsNode(Guest& g, PanelC* panel, uint32_t show, int32_t node) {
  UiMovie* movie = Movie(g, panel);
  if (show != 0) {
    UiMovieShowNode(movie, -1, node);
  } else {
    UiMovieHideNode(movie, -1, node);
  }
}

namespace {


// A stat's text: the child word, its string, and what it shows.
enum class StatArgument { kNone, kKind, kTurbo, kWord, kFloat };
struct StatText {
  int child;
  uint32_t text;
  StatArgument argument;
  int field;  // The record's word for kWord.
};

void SetStatTexts(Guest& g, PanelC* panel, const CarStats* stats, const StatText* texts, size_t count) {
  UiMovie* movie = Movie(g, panel);
  MovieGroup* scene = FindGroup(movie, -1, Word(panel, kCarStatsNode));
  const i32_be* words = reinterpret_cast<const i32_be*>(stats);
  for (size_t i = 0; i < count; i++) {
    const StatText& t = texts[i];
    if (Word(panel, t.child) < 0) {
      continue;
    }
    MovieNode* node = Child(scene, Word(panel, t.child));
    switch (t.argument) {
      case StatArgument::kNone:
        SetNodeText(g, movie, node, t.text);
        break;
      case StatArgument::kKind:
        SetNodeText(g, movie, node, t.text + stats->kind);
        break;
      case StatArgument::kTurbo:
        SetNodeText(g, movie, node, t.text + stats->turbo);
        break;
      case StatArgument::kWord: {
        uint32_t value = uint32_t(int32_t(words[t.field]));
        if (t.field == 2) {
          value = units::ShownWeight(value);  // value_8
        } else if (t.field == 4) {
          value = units::ShownPower(value);  // value_16
        }
        SetNodeText(g, movie, node, t.text, value);
        break;
      }
      case StatArgument::kFloat:
        SetNodeTextFloat(g, movie, node, t.text, float(units::ShownTorque(stats->value_24)));
        break;
    }
  }
}

constexpr StatText kCarPanelStats[] = {
    {38, 422, StatArgument::kKind, 0},  {39, 427, StatArgument::kTurbo, 0},
    {40, 8, StatArgument::kWord, 3},    {41, 8, StatArgument::kWord, 2},
    {42, 8, StatArgument::kWord, 4},    {43, 437, StatArgument::kFloat, 0},
    {52, 439, StatArgument::kNone, 0},  {53, 441, StatArgument::kNone, 0},
    {54, 438, StatArgument::kNone, 0},  {55, 440, StatArgument::kNone, 0},
};

constexpr StatText kPanel6CStats[] = {
    {38, 263, StatArgument::kNone, 0},  {41, 259, StatArgument::kNone, 0},
    {40, 266, StatArgument::kNone, 0},  {42, 267, StatArgument::kNone, 0},
    {43, 268, StatArgument::kNone, 0},  {44, 422, StatArgument::kKind, 0},
    {46, 8, StatArgument::kWord, 3},    {47, 8, StatArgument::kWord, 2},
    {48, 8, StatArgument::kWord, 4},    {49, 8, StatArgument::kWord, 5},
    {50, 437, StatArgument::kFloat, 0}, {51, 8, StatArgument::kWord, 7},
    {53, 441, StatArgument::kNone, 0},  {52, 439, StatArgument::kNone, 0},
    {54, 438, StatArgument::kNone, 0},  {55, 440, StatArgument::kNone, 0},
    {56, 449, StatArgument::kNone, 0},  {57, 449, StatArgument::kNone, 0},
    {58, 450, StatArgument::kNone, 0},  {59, 450, StatArgument::kNone, 0},
};

}  // namespace

// CarPanel::SetStats (sub_8224BD00): slot 1.
void CarPanelSetStats(Guest& g, PanelC* panel, const CarStats* stats) {
  SetStatTexts(g, panel, stats, kCarPanelStats, std::size(kCarPanelStats));
}

// Panel6C::SetStats (sub_8224BEC0): the longer stats page.
void Panel6CSetStats(Guest& g, PanelC* panel, const CarStats* stats) {
  SetStatTexts(g, panel, stats, kPanel6CStats, std::size(kPanel6CStats));
}

namespace {

// The panel's slots (CarPanelBase's vtable 0x82010E70 and the panels' own).
struct CarPanelSlots {
  static constexpr uint32_t kSetStats = 1;
  static constexpr uint32_t kSetCarName = 2;
  static constexpr uint32_t kShowArrows = 3;
};

using base::TruncateToInt32;

float FloatOf(const u32_be& word) { return std::bit_cast<float>(uint32_t(word)); }

}  // namespace

// CarPanel::ShowStats (sub_8224C300): a list entry's stats (the record on
// this frame, every word written), its name and, with a price shown (+4),
// the price.
void CarPanelShowStats(Guest& g, PanelC* panel, uint32_t entry) {
  Movie(g, panel);  // Looked up and not used.
  const SpecBlock2& spec = At<CarSpec>(entry)->block2;
  guest::StackFrame frame(g.ctx, 144);
  CarStats* stats = At<CarStats>(frame.Local(80));
  stats->kind = spec.unknown_130;
  stats->turbo = spec.turbo != 0 ? 1 : 0;
  stats->value_8 = int32_t(uint32_t(spec.words_72[0]));
  stats->displacement = int32_t(uint32_t(spec.displacement));
  stats->value_16 = TruncateToInt32(FloatOf(spec.block_8.words_0[1]));
  stats->value_20 = TruncateToInt32(FloatOf(spec.block_8.words_0[2]));
  stats->value_24 = FloatOf(spec.block_8.words_0[3]);
  stats->value_28 = TruncateToInt32(FloatOf(spec.block_8.words_0[4]));
  g.CallVirtual(panel, CarPanelSlots::kSetStats, stats);
  g.CallVirtual(panel, CarPanelSlots::kSetCarName, uint32_t(*At<u32_be>(entry + kEntryCarId)),
                uint32_t(spec.unknown_129));
  if (panel->unknown_4 != 0) {
    CarPanelSetPrice(g, panel, uint32_t(spec.words_72[8]));
  }
}

// CarPanelBase::~CarPanelBase (sub_8224B258)
void DestructCarPanelBase(PanelC* panel) { panel->vtable = kCarPanelBaseVtable; }

namespace {
// operator delete (sub_8258C868) for a deleting destructor's flag 1.
void DeleteIfFlagged(Guest& g, void* object, uint32_t flags) {
  if ((flags & 1) != 0) {
    memory::OperatorDelete(g, object);
  }
}
}  // namespace

// CarPanelBase's deleting destructor (sub_8224C548)
void DeleteCarPanelBase(Guest& g, PanelC* panel, uint32_t flags) {
  DestructCarPanelBase(panel);
  DeleteIfFlagged(g, panel, flags);
}

// Panel7C's deleting destructor (sub_8223F500)
void DeletePanel7C(Guest& g, PanelC* panel, uint32_t flags) {
  panel->vtable = kPanel7CVtable;
  DestructCarPanelBase(panel);
  DeleteIfFlagged(g, panel, flags);
}

// PanelGroupBase::~PanelGroupBase (sub_8224C8E8): then NodeBase's.
void DestructPanelGroupBase(Guest& g, NodeBase* panel) {
  panel->vtable = kPanelGroupBaseVtable;
  DestructListNode(panel);
}

// PanelGroupBase's deleting destructor (sub_8222FA00; vtable 0x82010644, also
// panels D and F): then NodeBase's destructor (sub_822426A0).
void DeletePanelGroupBase(Guest& g, NodeBase* panel, uint32_t flags) {
  panel->vtable = kPanelGroupBaseVtable;
  DestructListNode(panel);
  DeleteIfFlagged(g, panel, flags);
}

// --- The car rows (RowPanel: screen_constructors.h's PanelE, its group at +0
// and its number of rows at +4)

namespace {

// PanelE's words (from +8).
enum RowPanelWord {
  kRowHighlighted = 0,   // +8 the row whose highlight plays (-1 none)
  kRowScene = 1,         // +12 (-1: the rows' arrows are the scene's children)
  kRowNode = 2,          // +16
  kRowFirstChild = 3,    // +20 the rows' children, by row
  kRowEmptyChild = 13,   // +60 the row a page turn brings in
  kRowShow = 17,         // +76 named animations from here
  kRowShowAlt = 18,      // +80 (with +152 set)
  kRowShowFirst = 19,    // +84
  kRowHide = 20,         // +88
  kRowFirstHighlight = 21,  // +92 the rows' highlights, by row
  kRowPageOn = 22,       // +96
  kRowPageBack = 23,     // +100
  kRowArrowsA = 24,      // +104
  kRowArrowsB = 25,      // +108
  kRowLoopA = 26,        // +112 (-1 none)
  kRowLoopB = 27,        // +116
  kRowLogoChild = 28,    // +120 a row's children (-1 none)
  kRowNameChild = 29,    // +124
  kRowMakerChild = 30,   // +128
  kRowModelChild = 31,   // +132
  kRowMoreChild = 34,    // +144 shown when the list is longer than the rows
  kRowArrowsChild = 35,  // +148 the up arrow, the down arrow after it
};

int32_t Word(const PanelE* panel, RowPanelWord word) { return panel->words[word]; }
UiMovie* Movie(Guest& g, const PanelE* panel) { return GroupMovie(g, panel->unknown_0); }
int32_t RowCount(const PanelE* panel) { return int32_t(panel->unknown_4); }
int32_t Highlight(const PanelE* panel, int32_t row) { return Word(panel, kRowFirstHighlight) + row; }
int32_t ShowAnimation(const PanelE* panel) {
  return panel->unknown_152[0] == 0 ? Word(panel, kRowShow) : Word(panel, kRowShowAlt);
}
bool HasCaption(const PanelE* panel) { return panel->unknown_152[1] == 0; }

// The loops started if they're not playing.
void StartLoops(Guest& g, UiMovie* movie, const PanelE* panel) {
  for (RowPanelWord loop : {kRowLoopA, kRowLoopB}) {
    if (Word(panel, loop) >= 0 && !IsNamedActive(g, movie, Word(panel, loop))) {
      Play(g, movie, Word(panel, loop));
      UiMovieMoveNamedAnimation(movie, Word(panel, loop), true);
    }
  }
}

// One of the scene's nodes: by the scene word, or the node's child without one.
MovieNode* RowSceneNode(UiMovie* movie, const PanelE* panel, MovieGroup* node, int32_t index) {
  if (Word(panel, kRowScene) >= 0) {
    return UiMovieFindNode(movie, Word(panel, kRowScene), index);
  }
  return Child(node, index);
}

}  // namespace

// RowPanel::SetRow (sub_8224C9F8): a row's logo, name, maker and model from a
// list entry (its spec, then the car id at +8432); row -1 is the row a page
// turn brings in.
void RowPanelSetRow(Guest& g, PanelE* panel, int32_t row, uint32_t entry) {
  UiMovie* movie = Movie(g, panel);
  MovieGroup* scene = FindGroup(movie, Word(panel, kRowScene), Word(panel, kRowNode));
  const int32_t child = row >= 0 ? int32_t(panel->words[kRowFirstChild + row]) : Word(panel, kRowEmptyChild);
  MovieGroup* node = nullptr;
  if (child >= 0) {
    node = ChildGroup(scene, child);
  }
  const int32_t car_id = int32_t(*At<u32_be>(entry + kEntryCarId));
  if (Word(panel, kRowLogoChild) >= 0) {
    auto* logo = reinterpret_cast<MoviePicture*>(Child(node, Word(panel, kRowLogoChild)));
    logo->texture_entry = uint32_t(CarPictureFrame(car_id));
  }
  if (Word(panel, kRowNameChild) >= 0) {
    const uint8_t name = *At<uint8_t>(entry + kEntryNameByte);
    SetNodeText(g, movie, Child(node, Word(panel, kRowNameChild)), name + 1935u);
  }
  if (Word(panel, kRowMakerChild) >= 0) {
    const uint32_t id = *At<u32_be>(entry + kEntryCarId);
    SetNodeText(g, movie, Child(node, Word(panel, kRowMakerChild)), CarString(CarText::kMaker, int32_t(uint32_t(id))));
  }
  if (Word(panel, kRowModelChild) >= 0) {
    const uint32_t id = *At<u32_be>(entry + kEntryCarId);
    SetNodeText(g, movie, Child(node, Word(panel, kRowModelChild)), CarString(CarText::kName, int32_t(uint32_t(id))));
  }
}

// RowPanel::ShowFirst (sub_8224CB38)
void RowPanelShowFirst(Guest& g, PanelE* panel) {
  UiMovie* movie = Movie(g, panel);
  FinishIfSet(g, movie, Word(panel, kRowArrowsA));
  FinishIfSet(g, movie, Word(panel, kRowArrowsB));
  Play(g, movie, Word(panel, kRowShowFirst));
}

// RowPanel::Show (sub_8224CBB8)
void RowPanelShow(Guest& g, PanelE* panel) {
  UiMovie* movie = Movie(g, panel);
  Play(g, movie, ShowAnimation(panel), 1);
  StartLoops(g, movie, panel);
  FinishIfSet(g, movie, Word(panel, kRowArrowsA));
  FinishIfSet(g, movie, Word(panel, kRowArrowsB));
  if (Word(panel, kRowHighlighted) >= 0) {
    UiMovieFinishNamed(g, movie, Highlight(panel, Word(panel, kRowHighlighted)));
    panel->words[kRowHighlighted] = -1;
  }
  FinishIfSet(g, movie, Word(panel, kRowArrowsA));
  FinishIfSet(g, movie, Word(panel, kRowArrowsB));
}

// RowPanel::Select (sub_8224CD20): the highlighted row's highlight looped,
// the loops and the arrows.
void RowPanelSelect(Guest& g, PanelE* panel) {
  UiMovie* movie = Movie(g, panel);
  UiMovieFinishNamed(g, movie, Highlight(panel, Word(panel, kRowHighlighted)));
  Play(g, movie, Highlight(panel, Word(panel, kRowHighlighted)));
  UiMovieMoveNamedAnimation(movie, Highlight(panel, Word(panel, kRowHighlighted)), true);
  StartLoops(g, movie, panel);
  for (RowPanelWord arrows : {kRowArrowsA, kRowArrowsB}) {
    if (Word(panel, arrows) >= 0) {
      PlayLooped(g, movie, Word(panel, arrows));
    }
  }
}

// RowPanel::Hide (sub_8224CEA8)
void RowPanelHide(Guest& g, PanelE* panel) {
  UiMovie* movie = Movie(g, panel);
  if (Word(panel, kRowHighlighted) >= 0) {
    UiMovieFinishNamed(g, movie, Highlight(panel, Word(panel, kRowHighlighted)));
    panel->words[kRowHighlighted] = -1;
  }
  UiMovieFinishNamed(g, movie, Word(panel, kRowArrowsA));
  UiMovieFinishNamed(g, movie, Word(panel, kRowArrowsB));
  Play(g, movie, Word(panel, kRowHide), 1);
}

// RowPanel::Unhighlight (sub_8224CF38): for a panel without a caption, the
// highlight past the last row played once.
void RowPanelUnhighlight(Guest& g, PanelE* panel) {
  if (HasCaption(panel)) {
    return;
  }
  UiMovie* movie = Movie(g, panel);
  UiMovieFinishNamed(g, movie, Highlight(panel, Word(panel, kRowHighlighted)));
  Play(g, movie, Highlight(panel, RowCount(panel)));
  UiMovieFinishNamed(g, movie, Highlight(panel, RowCount(panel)));
}

// RowPanel::IsShown (sub_8224CFC8), IsHidden (sub_8224D020)
bool RowPanelIsShown(Guest& g, PanelE* panel) {
  UiMovie* movie = Movie(g, panel);
  return !IsNamedActive(g, movie, ShowAnimation(panel));
}
bool RowPanelIsHidden(Guest& g, PanelE* panel) {
  UiMovie* movie = Movie(g, panel);
  return !IsNamedActive(g, movie, Word(panel, kRowHide));
}

// RowPanel::SetArrows (sub_8224D060): up while the list starts before
// `first`, down while it ends after the rows.
void RowPanelSetArrows(Guest& g, PanelE* panel, int32_t first, int32_t count) {
  if (Word(panel, kRowNode) < 0 || Word(panel, kRowArrowsChild) < 0) {
    return;
  }
  UiMovie* movie = Movie(g, panel);
  MovieGroup* scene = FindGroup(movie, Word(panel, kRowScene), Word(panel, kRowNode));
  RowSceneNode(movie, panel, scene, Word(panel, kRowArrowsChild))->visible = first != 0 ? 1u : 0u;
  MovieNode* down = RowSceneNode(movie, panel, scene, Word(panel, kRowArrowsChild) + 1);
  down->visible = RowCount(panel) + first - count != 0 ? 1u : 0u;
}

// RowPanel::Fill (sub_8224D138): the rows from `first` on, the rest hidden;
// the caption from the entry at `first` + `cursor`.
void RowPanelFill(Guest& g, PanelE* panel, CarEntryList* list, int32_t first, int32_t cursor) {
  const int32_t count = int32_t(list->count);
  UiMovie* movie = Movie(g, panel);
  MovieGroup* scene = FindGroup(movie, Word(panel, kRowScene), Word(panel, kRowNode));
  for (int32_t row = 0; row < RowCount(panel); row++) {
    MovieNode* node = Child(scene, panel->words[kRowFirstChild + row]);
    if (row < count) {
      node->visible = 1;
      RowPanelSetRow(g, panel, row, list->entries[first + row]);
    } else {
      node->visible = 0;
    }
  }
  MovieNode* more = RowSceneNode(movie, panel, scene, Word(panel, kRowMoreChild));
  more->visible = count > RowCount(panel) ? 1u : 0u;
  if (HasCaption(panel)) {
    const uint32_t car_id = *At<u32_be>(list->entries[first + cursor] + kEntryCarId);
    PanelGroupSetCaption(g, At<PanelGroup>(panel->unknown_0), CarString(CarText::kHelp, int32_t(uint32_t(car_id))));
  }
  RowPanelSetArrows(g, panel, first, int32_t(list->count));
}

// RowPanel::Refresh (sub_8224D268): the rows' texts again.
void RowPanelRefresh(Guest& g, PanelE* panel, CarEntryList* list, int32_t first) {
  for (int32_t row = 0; row < RowCount(panel); row++) {
    if (uint32_t(row + first) < list->count) {
      RowPanelSetRow(g, panel, row, list->entries[first + row]);
    }
  }
}

// RowPanel::Move (sub_8224D2D8): the highlight from row `from` to `to`; a page
// turn (`page` -1 or 1) shows the list from `first` on with the row it brings
// in.
void RowPanelMove(Guest& g, PanelE* panel, int32_t to, int32_t from, int32_t page, int32_t first,
                  CarEntryList* list) {
  UiMovie* movie = Movie(g, panel);
  panel->words[kRowHighlighted] = to;
  UiMovieFinishNamed(g, movie, Highlight(panel, from));
  UiMovieFinishNamed(g, movie, Highlight(panel, to));
  Play(g, movie, Highlight(panel, to));
  UiMovieMoveNamedAnimation(movie, Highlight(panel, to), true);
  if (page != 0) {
    for (uint32_t row = 0; row < std::min<uint32_t>(list->count, panel->unknown_4); row++) {
      RowPanelSetRow(g, panel, int32_t(row), list->entries[first + int32_t(row)]);
    }
    for (int i = 0; i < 2; i++) {
      UiMovieFinishNamed(g, movie, Word(panel, kRowPageOn));
      UiMovieFinishNamed(g, movie, Word(panel, kRowPageBack));
    }
    if (page < 0) {
      RowPanelSetRow(g, panel, -1, list->entries[RowCount(panel) + first]);
      Play(g, movie, Word(panel, kRowPageBack));
    } else {
      RowPanelSetRow(g, panel, -1, list->entries[first - 1]);
      Play(g, movie, Word(panel, kRowPageOn));
    }
  }
  if (HasCaption(panel)) {
    const uint32_t car_id = *At<u32_be>(list->entries[to + first] + kEntryCarId);
    PanelGroupSetCaption(g, At<PanelGroup>(panel->unknown_0), CarString(CarText::kHelp, int32_t(uint32_t(car_id))));
  }
  RowPanelSetArrows(g, panel, first, int32_t(list->count));
}

// --- The tabs (TabPanel: screen_constructors.h's PanelF, its group at +4)

namespace {

// PanelF's words (from +24).
enum TabPanelWord {
  kTabScene = 0,         // +24
  kTabNode = 1,          // +28
  kTabPicturesNode = 2,  // +32
  kTabButtonsScene = 3,  // +36
  kTabCursorChild = 4,   // +40
  kTabFirstChild = 5,    // +44 the three tabs' texts
  kTabFirstButton = 15,  // +84 the button prompts' nodes, 6 of them
  kTabPictureA = 16,     // +88 children showing the tab's picture frame
  kTabPictureB = 17,     // +92
  kTabFirstHighlight = 18,  // +96 named animations from here: the tabs' highlights
  kTabStepBack = 19,     // +100
  kTabStepOn = 20,       // +104
  kTabLockedA = 21,      // +108 a tab that can't be picked (-1 none)
  kTabLockedB = 22,      // +112
  kTabShow = 23,         // +116
  kTabChange = 24,       // +120
  kTabLoopA = 25,        // +124 (-1 none)
  kTabLoopB = 26,        // +128
  kTabLoopC = 27,        // +132
  kTabLoopD = 28,        // +136
};
constexpr int kTabs = 3;

int32_t Word(const PanelF* panel, TabPanelWord word) { return panel->words[word]; }
UiMovie* Movie(Guest& g, const PanelF* panel) { return GroupMovie(g, panel->unknown_4); }
bool HasCaption(const PanelF* panel) { return panel->unknown_140 == 0; }

void StartLoop(Guest& g, UiMovie* movie, int32_t loop) {
  if (loop >= 0 && !IsNamedActive(g, movie, loop)) {
    Play(g, movie, loop);
    UiMovieMoveNamedAnimation(movie, loop, true);
  }
}

// The two picture children show the tab's frame (tabs 0 to 2).
void SetTabPictures(UiMovie* movie, const PanelF* panel, uint32_t tab) {
  MovieGroup* scene = FindGroup(movie, Word(panel, kTabScene), Word(panel, kTabPicturesNode));
  auto* a = reinterpret_cast<MoviePicture*>(Child(scene, Word(panel, kTabPictureA)));
  auto* b = reinterpret_cast<MoviePicture*>(Child(scene, Word(panel, kTabPictureB)));
  if (tab < uint32_t(kTabs)) {
    a->texture_entry = tab;
    b->texture_entry = tab;
  }
}

}  // namespace

// TabPanel::SetCursorY (sub_8224D6F0)
void TabPanelSetCursorY(Guest& g, PanelF* panel, int32_t y) {
  MovieGroup* scene = FindGroup(Movie(g, panel), Word(panel, kTabScene), Word(panel, kTabNode));
  MovieNode* cursor = Child(scene, Word(panel, kTabCursorChild));
  if (cursor != nullptr) {
    cursor->y = float(y);
  }
}

// TabPanel::Select (sub_8224D4F0): the tab's highlight looped if it can be
// picked; the loops; each tab's text dimmed (2) unless it can be picked.
void TabPanelSelect(Guest& g, PanelF* panel) {
  UiMovie* movie = Movie(g, panel);
  const uint32_t tab = uint32_t(int32_t(panel->tab));
  if (tab < uint32_t(kTabs) && panel->enabled[tab] != 0) {
    UiMovieFinishNamed(g, movie, Word(panel, kTabFirstHighlight) + int32_t(tab));
    Play(g, movie, Word(panel, kTabFirstHighlight) + panel->tab);
    UiMovieMoveNamedAnimation(movie, Word(panel, kTabFirstHighlight) + panel->tab, true);
  }
  StartLoop(g, movie, Word(panel, kTabLoopB));
  StartLoop(g, movie, Word(panel, kTabLoopC));
  MovieGroup* scene = FindGroup(movie, Word(panel, kTabScene), Word(panel, kTabNode));
  for (int i = 0; i < kTabs; i++) {
    MovieNode* text = Child(scene, panel->words[kTabFirstChild + i]);
    UiMovieSetColor(text, panel->enabled[i] == 0 ? 2u : 0u);  // UiMovie::SetNodeState
  }
}

// TabPanel::IsShown (sub_8224D6B0)
bool TabPanelIsShown(Guest& g, PanelF* panel) {
  return !IsNamedActive(g, Movie(g, panel), Word(panel, kTabShow));
}

// TabPanel::SetButtons (sub_8224D760): the prompts' pictures 0, 0, 1, 1; the
// last two hidden.
void TabPanelSetButtons(Guest& g, PanelF* panel) {
  UiMovie* movie = Movie(g, panel);
  constexpr uint32_t kPictures[4] = {0, 0, 1, 1};
  for (int i = 0; i < 4; i++) {
    UiMovieSetNodeTexture(movie, Word(panel, kTabButtonsScene), Word(panel, kTabFirstButton) + i,
           kPictures[i]);  // UiMovie::SetNodeTexture
  }
  UiMovieHideNode(movie, Word(panel, kTabButtonsScene), Word(panel, kTabFirstButton) + 4);
  UiMovieHideNode(movie, Word(panel, kTabButtonsScene), Word(panel, kTabFirstButton) + 5);
}

// TabPanel::Show (sub_8224D820): every animation finished, the panel shown,
// its loops started.
void TabPanelShow(Guest& g, PanelF* panel) {
  UiMovie* movie = Movie(g, panel);
  UiMovieFinishAll(g, Movie(g, panel));
  if (Word(panel, kTabShow) >= 0) {
    Play(g, movie, Word(panel, kTabShow));
  }
  StartLoop(g, movie, Word(panel, kTabLoopA));
  StartLoop(g, movie, Word(panel, kTabLoopC));
  StartLoop(g, movie, Word(panel, kTabLoopD));
}

// TabPanel::Move (sub_8224D958): the cursor from tab `from` to `tab`
// (`step` 1 or -1; a jump of more than one tab places it).
void TabPanelMove(Guest& g, PanelF* panel, int32_t tab, int32_t from, int32_t step) {
  UiMovie* movie = Movie(g, panel);
  SetTabPictures(movie, panel, uint32_t(tab));
  UiMovieFinishNamed(g, movie, Word(panel, kTabChange));
  Play(g, movie, Word(panel, kTabChange));
  UiMovieFinishNamed(g, movie, Word(panel, kTabFirstHighlight) + from);
  const bool can_pick = tab >= 0 && tab < kTabs && panel->enabled[tab] == 1;
  if (can_pick) {
    PlayLooped(g, movie, Word(panel, kTabFirstHighlight) + tab);
  } else {
    if (Word(panel, kTabLockedA) >= 0) {
      UiMoviePlayNamed(g, movie, Word(panel, kTabLockedA), 0, 0, 0, 0);
      UiMovieFinishNamed(g, movie, Word(panel, kTabLockedA));
    }
    if (Word(panel, kTabLockedB) >= 0) {
      UiMoviePlayNamed(g, movie, Word(panel, kTabLockedB), 1, 1, 0, 0);
      UiMovieFinishNamed(g, movie, Word(panel, kTabLockedB));
    }
  }
  UiMovieFinishNamed(g, movie, Word(panel, kTabStepBack));
  UiMovieFinishNamed(g, movie, Word(panel, kTabStepOn));
  const int32_t jump = tab - from;
  if (jump > 1 || jump < -1) {
    TabPanelSetCursorY(g, panel, tab * 40);
  } else if (step == 1) {
    Play(g, movie, Word(panel, kTabStepOn));
  } else if (step == -1) {
    Play(g, movie, Word(panel, kTabStepBack));
  }
  if (HasCaption(panel)) {
    PanelGroupSetCaption(g, At<PanelGroup>(panel->unknown_4), can_pick ? uint32_t(tab + 931) : 585u);
  }
}

// TabPanel::SetTab (sub_8224DB98): the cursor on `tab`, the tabs' texts
// (124 to 126), the pictures and the caption (930 without one).
void TabPanelSetTab(Guest& g, PanelF* panel, int32_t tab) {
  UiMovie* movie = Movie(g, panel);
  panel->tab = tab;
  TabPanelSetCursorY(g, panel, tab * 40);
  for (int i = 0; i < kTabs; i++) {
    MovieGroup* scene = FindGroup(movie, Word(panel, kTabScene), Word(panel, kTabNode));
    SetNodeText(g, movie, Child(scene, panel->words[kTabFirstChild + i]), 124u + uint32_t(i));
  }
  SetTabPictures(movie, panel, uint32_t(tab));
  PanelGroupSetCaption(g, At<PanelGroup>(panel->unknown_4), HasCaption(panel) ? uint32_t(tab + 931) : 930u);
}

// --- The two-player confirmation

// ConfirmPanel::ConfirmPanel (sub_8224C590)
void ConstructConfirmPanel(ConfirmPanel* panel) {
  panel->group = 0;
  panel->vtable = kConfirmPanelVtable;
  panel->unknown_12 = -1;
  panel->mode = 2;
  panel->scene = -1;
  panel->node_a = -1;
  panel->node_b = -1;
  panel->show = -1;
  panel->loop = -1;
  panel->hide = -1;
}

// ConfirmPanel::Play (sub_8224C5D0): a named animation from its start (-1 none).
void ConfirmPanelPlay(Guest& g, ConfirmPanel* panel, int32_t named, uint32_t with_next,
                      uint32_t backwards, uint32_t remove_at_end, uint32_t hold) {
  if (named == -1) {
    return;
  }
  UiMovie* movie = GroupMovie(g, panel->group);
  UiMovieFinishNamed(g, movie, named);
  UiMoviePlayNamed(g, movie, named, with_next, backwards, remove_at_end, hold);
}

// ConfirmPanel::PlayLooped (sub_8224C630)
void ConfirmPanelPlayLooped(Guest& g, ConfirmPanel* panel, int32_t named, uint32_t with_next,
                            uint32_t backwards, uint32_t remove_at_end, uint32_t hold) {
  if (named == -1) {
    return;
  }
  UiMovie* movie = GroupMovie(g, panel->group);
  UiMovieFinishNamed(g, movie, named);
  UiMoviePlayNamed(g, movie, named, with_next, backwards, remove_at_end, hold);
  UiMovieMoveNamedAnimation(movie, named, true);
}

// ConfirmPanel::ShowNode (sub_8224C6A0): the mode's node hidden (`hide`
// nonzero) or shown.
void ConfirmPanelShowNode(Guest& g, ConfirmPanel* panel, uint32_t hide) {
  UiMovie* movie = GroupMovie(g, panel->group);
  const int32_t node = panel->mode == 0 ? panel->node_a : panel->node_b;
  if (node < 0) {
    return;
  }
  if (hide != 0) {
    UiMovieHideNode(movie, panel->scene, node);  // UiMovie::HideNode
  } else {
    UiMovieShowNode(movie, panel->scene, node);  // UiMovie::ShowNode
  }
}

void FinishLoop(Guest& g, ConfirmPanel* panel) {
  const int32_t loop = panel->loop;
  if (loop != -1) {
    UiMovieFinishNamed(g, GroupMovie(g, panel->group), loop);
  }
}

// ConfirmPanel::Show (sub_8224C718): shown for `mode`.
void ConfirmPanelShow(Guest& g, ConfirmPanel* panel, int32_t mode) {
  ConfirmPanelPlay(g, panel, panel->loop, 1, 0, 0, 0);
  FinishLoop(g, panel);
  ConfirmPanelPlay(g, panel, panel->show, 1, 0, 1, 0);
  panel->mode = mode;
}

// ConfirmPanel::Loop (sub_8224C788)
void ConfirmPanelLoop(Guest& g, ConfirmPanel* panel) {
  ConfirmPanelPlayLooped(g, panel, panel->loop, 1, 0, 0, 0);
}

// ConfirmPanel::Hide (sub_8224C7A0)
void ConfirmPanelHide(Guest& g, ConfirmPanel* panel) {
  FinishLoop(g, panel);
  ConfirmPanelPlay(g, panel, panel->hide, 1, 0, 1, 0);
}

// ConfirmPanel::IsShown (sub_8224C808)
bool ConfirmPanelIsShown(Guest& g, ConfirmPanel* panel) {
  const int32_t show = panel->show;
  return !IsNamedActive(g, GroupMovie(g, panel->group), show);
}

// ConfirmPanel::IsHidden (sub_8224C848)
bool ConfirmPanelIsHidden(Guest& g, ConfirmPanel* panel) {
  const int32_t hide = panel->hide;
  return !IsNamedActive(g, GroupMovie(g, panel->group), hide);
}

// --- The panel set (screen_constructors.h's PanelSet, the base the one- and
// two-player sets hold at their +4): its pages and steps

namespace {

// Set to 1 with each fade the car list starts (cleared when it's done).
constexpr uint32_t kFadeBusy = 0x8280EEB8;
// The fades' passes (read-only words).
constexpr uint32_t kFadeInPasses = 0x82001BE4;
constexpr uint32_t kFadeOutPasses = 0x82001BE8;
// The two-player game's flag.
constexpr uint32_t kTwoPlayers = 0x8280EEB4;
// SaveData::TwoPlayerBlock's per-player size.
constexpr uint32_t kTwoPlayerSaveSize = 0x1D464;
// Holds the address of the garage stand's holder.
constexpr uint32_t kStandHolder = 0x826C7E88;

// The pages and steps (PanelSetBase::Update's and HandleInput's tables).
enum Page {
  kTabsPage = 0, kRowsPage = 1, kCarPage = 2, kColorsPage = 3, kConfirmPage = 4, kPickedPage = 5,
  kPowerGraphPage = 6, kGraphToRowsPage = 7, kGraphToCarPage = 8,
};
enum Step {
  kOpenTabs = 0, kSelectTab = 1, kMoveTab = 2, kLeaveTabs = 3, kOpenRows = 4, kSelectRow = 6,
  kMoveRow = 7, kHideRows = 8, kOpenCar = 9, kSelectAction = 11, kMoveAction = 12, kNameCar = 13,
  kHideCar = 14, kStatsIn = 15, kStatsOut = 16, kOpenColors = 17, kSelectColor = 18,
  kMoveColor = 19, kCloseColors = 20, kShowConfirm = 21, kLoopConfirm = 22, kHideConfirm = 23,
  kFadeOut = 26,
};

PanelF* Tabs(const PanelSet* set) { return At<PanelF>(set->tabs); }
PanelE* Rows(const PanelSet* set) { return At<PanelE>(set->rows); }
PanelD* Colors(const PanelSet* set) { return At<PanelD>(set->colors_panel); }
PanelC* CarOf(const PanelSet* set) { return At<PanelC>(set->car_panel); }
ConfirmPanel* Confirm(const PanelSet* set) { return At<ConfirmPanel>(set->confirm); }
CarEntryList* CurrentList(const PanelSet* set) { return At<CarEntryList>(set->current_list); }

// MenuList's first entry shown (+4), the one before (+8) and the last step (+24).
int32_t MenuFirst(const MenuList& menu) { return int32_t(menu.unknown_4[0]); }
int32_t MenuPreviousFirst(const MenuList& menu) { return int32_t(menu.unknown_4[1]); }
int32_t MenuStep(const MenuList& menu) { return int32_t(menu.unknown_24[0]); }

void FadeIn() {
  *At<u32_be>(kFadeBusy) = 1;
  ScreenFadesFadeIn(int32_t(*At<u32_be>(kFadeInPasses)), 0, 0, 0, 0);
}
void FadeOut() {
  *At<u32_be>(kFadeBusy) = 1;
  ScreenFadesFadeOut(int32_t(*At<u32_be>(kFadeOutPasses)), 0, 0, 0, 0);
}
bool Fading() { return *At<u32_be>(kFadeBusy) != 0; }

// Leaves the page for `next` through `step` (and `queued` after it).
void GoTo(PanelSet* set, int32_t next, int32_t step, int32_t queued) {
  if (set->page != next) {
    set->previous_page = set->page;
  }
  set->step = step;
  set->queued_step = queued;
  set->next_page = next;
  set->page = -1;
}

// MenuList::Init (sub_82209868) for the tabs: three entries, on a frame of
// the caller's size (`frame_bytes`).
void InitTabsMenu(Guest& g, MenuList* menu, uint32_t frame_bytes) {
  guest::StackFrame frame(g.ctx, frame_bytes);
  InitMenuList(g, menu, 3, 3, 1, {154, 153, 155, 156, 159, 158});
}

// MenuList::SetSelection (sub_822099C8)
void SetSelection(MenuList* menu, int32_t selection) {
  menu->previous_selection = menu->selection;
  menu->selection = uint32_t(selection);
}

// A step's first call: `first_pass` 0, set to 1 after it.
bool FirstPass(const u32_be* first_pass) { return *first_pass == 0; }

}  // namespace

// PanelSetBase::SaveData (sub_82247220): the save (the player's block in a
// two-player game).
uint32_t PanelSetSaveData(Guest& g, PanelSet* set) {
  if (*At<u32_be>(kTwoPlayers) != 0) {
    const uint32_t block = TwoPlayerBlock();  // SaveData::TwoPlayerBlock
    return block + uint32_t(set->player) * kTwoPlayerSaveSize;
  }
  return AddressOf(SaveDataOf(0));
}

// PanelSetBase::ToTabs (sub_82247110)
void PanelSetToTabs(Guest& g, PanelSet* set) {
  GoTo(set, kTabsPage, kOpenTabs, kSelectTab);
  Rows(set)->unknown_152[0] = 0;
  if (set->unknown_1936 != 0) {
    InitTabsMenu(g, &set->menu, 128);
    SetSelection(&set->menu, set->unknown_232);
  }
}

// PanelSetBase::SetKind (sub_822471C8): which page it opens on (0 the tabs,
// 1 list 0's rows).
void PanelSetSetKind(PanelSet* set, int32_t kind) {
  set->next_page = kind;
  set->page = kind;
  set->previous_page = kind;
  set->unknown_52 = -1;
  set->step = -1;
  set->first_pass = 0;
  if (kind == 0) {
    set->unknown_228 = set->previous_tab;
    set->unknown_232 = set->previous_tab;
  } else if (kind == 1) {
    set->unknown_228 = 0;
    set->unknown_232 = 0;
    set->current_list = AddressOf(&set->lists[0]);
  }
}

namespace {

// PanelSet::Reset's work on the base.
void ResetBase(PanelSet* set) {
  set->accepted = 0;
  set->answered = 0;
  set->power_graph = 0;
  set->unknown_20 = 0;
  set->unknown_24 = 0;
  set->unknown_1940 = 1;
  set->fades = 1;
  set->next_page = -1;
  set->page = -1;
  set->previous_page = -1;
  set->unknown_52 = -1;
  set->step = -1;
  set->first_pass = 0;
  set->current_list = 0;
  set->unknown_228 = 0;
  set->unknown_232 = 0;
  set->row = 0;
  set->first_row = 0;
  set->unknown_244 = 0;
  set->unknown_248 = 0;
}

}  // namespace

// PanelSet::Reset (sub_82247280)
void SinglePanelSetReset(SinglePanelSet* single) { ResetBase(&single->base); }

// PanelSet::Open (sub_822472E8): on the tabs (open kind 1) or list 0's rows.
void SinglePanelSetOpen(Guest& g, SinglePanelSet* single) {
  PanelSet* set = &single->base;
  ResetBase(set);
  set->unknown_52 = -1;
  set->step = -1;
  set->first_pass = 0;
  if (set->open_kind == 1) {
    set->next_page = 0;
    set->page = 0;
    set->previous_page = 0;
    set->unknown_232 = set->previous_tab;
    set->unknown_228 = set->previous_tab;
    PanelSetToTabs(g, set);
  } else {
    set->next_page = 1;
    set->page = 1;
    set->previous_page = 1;
    set->unknown_228 = 0;
    set->unknown_232 = 0;
    set->current_list = AddressOf(&set->lists[0]);
    if (set->page != 1) {
      set->previous_page = set->page;
    }
    set->next_page = kRowsPage;
    set->page = -1;
    set->step = kOpenRows;
    set->queued_step = kSelectRow;
    Rows(set)->unknown_152[0] = 1;
  }
  set->unknown_1940 = 0;
}

// PanelSet::Picked (sub_82247400), WentBack (sub_82247428), WantsPowerGraph
// (sub_82247450): the answer once given.
bool PanelSetPicked(const PanelSet* set) { return set->answered != 0 && set->accepted != 0; }
bool PanelSetWentBack(const PanelSet* set) { return set->answered != 0 && set->accepted == 0; }
bool PanelSetWantsPowerGraph(const PanelSet* set) {
  return set->power_graph != 0 && set->accepted != 0;
}

// PanelSetBase::ConfirmPage (sub_82246A18): page 4, two players: back to the
// rows or the car on cancel.
uint32_t PanelSetConfirmPage(Guest& g, PanelSet* set) {
  if (!MenuListCancelled(g, &set->menu)) {
    set->answered = 1;
    return 0;
  }
  PlayMenuCue(g, 2);  // MenuSound::Play
  const int32_t next = (set->unknown_232 == 0 ? 1 : 0) + 2;
  if (next != set->page) {
    set->previous_page = set->page;
  }
  set->next_page = next;
  set->queued_step = -1;
  set->step = kHideConfirm;
  set->page = -1;
  set->answered = 0;
  return 0;
}

// PanelSetBase::PickedPage (sub_82246AA8)
void PanelSetPickedPage(PanelSet* set) { set->answered = 1; }

// PanelSetBase::BackPage7 (sub_82247EF8) and BackPage8 (sub_82247F88): back
// from the power graph to the rows (7) or the car (8), fading in.
void PanelSetBackFromGraph(PanelSet* set, bool to_car) {
  if (set->unknown_1892 != 0) {
    u32_be* object = At<u32_be>(set->unknown_1892);
    object[1] = uint32_t(object[to_car ? 3 : 2]);
  }
  FadeIn();
  if (to_car) {
    GoTo(set, kCarPage, kOpenCar, kSelectAction);
  } else {
    GoTo(set, kRowsPage, kSelectRow, -1);
  }
}

namespace {

// VirtualAlloc's and VirtualFree's flags.
constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kMemRelease = 0x8000;
constexpr uint32_t kPageReadWrite = 4;
// A paint's value is raised by these before the RGB is made (.rdata words):
// two-shade paints, the others.
constexpr uint32_t kTwoShadeValueBump = 0x82002FD4;
constexpr uint32_t kValueBump = 0x82002FD8;
constexpr uint32_t kByteToUnit = 0x820021C0;  // 1/255
constexpr uint32_t kUnitToByte = 0x82000C54;  // 255

void FreeEntry(Guest& g, uint32_t entry) { memory::FreeVirtual(g, entry, 0u, kMemRelease); }  // VirtualFree

// A new color record for `paint`: its HSV (the value raised by the paint's
// type and clamped), the RGB from it (sub_821E6F28, HSV to RGB, through
// `frame`'s +128). The words at the frame's +96 to +127 are left as the
// original leaves them (the paint's HSV word, the three conversions' doubles).
uint32_t MakeColorRecord(Guest& g, PanelSet* set, const Paint& paint, const guest::StackFrame& frame) {
  const uint32_t record = memory::AllocateVirtual(g, 0u, uint32_t(sizeof(SwatchRecord)), kMemCommit,
                                 kPageReadWrite);  // VirtualAlloc
  const uint32_t hsv_word = *At<u32_be>(AddressOf(&paint.hue));
  *At<u32_be>(frame.Local(96)) = hsv_word;
  const int32_t bump = int32_t(*At<u32_be>(paint.type != 0 ? kTwoShadeValueBump : kValueBump));
  const uint32_t value = uint32_t(std::clamp(int32_t(paint.unknown_7) + bump, 0, 255));
  const uint32_t saturation = paint.saturation;
  const uint32_t hue = paint.hue;
  u32_be* doubles = At<u32_be>(frame.Local(104));
  const uint32_t integers[3] = {saturation, value, hue};
  for (int i = 0; i < 3; i++) {
    doubles[2 * i] = 0;
    doubles[2 * i + 1] = integers[i];
  }
  const float to_unit = *At<guest::f32_be>(kByteToUnit);
  SwatchRecord* swatch = At<SwatchRecord>(record);
  swatch->hue = float(hue);
  swatch->saturation = float(saturation) * to_unit;
  swatch->value = float(value) * to_unit;
  HsvToRgb(At<guest::f32_be>(frame.Local(128)), At<guest::f32_be>(AddressOf(&swatch->hue)));
  const guest::f32_be* rgb = At<guest::f32_be>(frame.Local(128));
  const float to_byte = *At<guest::f32_be>(kUnitToByte);
  swatch->red = TruncateToInt32(float(rgb[0]) * to_byte);
  swatch->green = TruncateToInt32(float(rgb[1]) * to_byte);
  swatch->blue = TruncateToInt32(float(rgb[2]) * to_byte);
  return record;
}

}  // namespace

void PanelSetShowStandCar(Guest& g, PanelSet* set, int32_t color);

// PanelSetBase::SetUpColors (sub_82248C90): the colors' menu over the entry's
// paints (at most +1924 shown), cursor and first color from +244 and +248;
// the color records made again; the panel's cursor, arrows, count and
// swatches; the stand's car in the color under the cursor.
void PanelSetSetUpColors(Guest& g, PanelSet* set) {
  guest::StackFrame frame(g.ctx, 224);
  const CarSpec* spec = At<CarSpec>(CurrentList(set)->entries[set->first_row + set->row]);
  const int32_t count = int32_t(spec->paints.unknown_268);  // The paints.
  const int32_t most = set->colors_shown;
  InitMenuList(g, &set->menu, count, count > most ? most : count, 1,
               {154, 153, 155, 156, 159, 158});
  SetSelection(&set->menu, int32_t(set->unknown_244));
  set->menu.unknown_4[0] = set->unknown_248;
  MenuListFit(&set->menu, true);
  if (Colors(set) != nullptr) {
    ColorPanelPlaceCursor(g, Colors(set), int32_t(set->menu.selection));
  }
  if (Colors(set) != nullptr) {
    const int32_t total = int32_t(set->menu.count);
    const int32_t shown = set->colors_shown;
    int32_t left = 0;
    int32_t right = 0;
    if (total > shown) {
      const int32_t first = MenuFirst(set->menu);
      left = first == 0 ? 0 : 1;
      right = first != 0 && first + shown == total ? 0 : 1;
    }
    ColorPanelSetArrows(g, Colors(set), left, right);
  }
  SwatchList& colors = set->colors;
  while (colors.count != 0) {
    colors.count = colors.count - 1;
    const uint32_t record = colors.colors[colors.count];
    if (record != 0) {
      FreeEntry(g, record);
    }
  }
  for (int32_t i = 0; i < count; i++) {
    const uint32_t record = MakeColorRecord(g, set, spec->paints.paints[i], frame);
    const uint32_t n = colors.count;
    colors.count = n + 1;
    *guest::Element<u32_be>(AddressOf(colors.colors), n) = record;
  }
  if (Colors(set) != nullptr) {
    ColorPanelSetCount(g, Colors(set), count);
    ColorPanelSetSwatches(g, Colors(set), &colors, MenuFirst(set->menu));
  }
  PanelSetShowStandCar(g, set, -1);
}

// PanelSetBase::SetUpRows (sub_82248508): both menus over the list (the
// garage's count for the garage tab), at most +1916 shown; the cursor kept;
// the rows filled.
void PanelSetSetUpRows(Guest& g, PanelSet* set) {
  guest::StackFrame frame(g.ctx, 144);
  SaveData* save = At<SaveData>(PanelSetSaveData(g, set));
  const int32_t count = set->unknown_232 == 2 ? int32_t(save->garage.list.count)
                                              : int32_t(CurrentList(set)->count);
  const int32_t limit = int32_t(set->rows_shown);
  const int32_t shown = count < limit ? count : limit;
  // MenuList::Init (sub_82209868)
  InitMenuList(g, &set->menu, count, shown, 1, {154, 153, 155, 156, 159, 158});
  InitMenuList(g, &set->rows_menu, count, count, 1, {162, 161, 153, 154, 159, 158});
  if (*At<u32_be>(kTwoPlayers) != 0) {
    set->rows_menu.unknown_60 = set->player != 0 ? 1 : 0;
  }
  SetSelection(&set->menu, set->row);
  set->menu.unknown_4[0] = uint32_t(set->first_row);
  MenuListFit(&set->menu, true);
  if (Rows(set) != nullptr) {
    RowPanelFill(g, Rows(set), CurrentList(set), MenuFirst(set->menu), int32_t(set->menu.selection));
  }
  if (Rows(set) != nullptr) {
    RowPanelRefresh(g, Rows(set), CurrentList(set), MenuFirst(set->menu));
  }
}

// --- The sets' destructors, and the two-player set's slots

namespace {
constexpr uint32_t kPanelSetInterfaceVtable = 0x82010CC8;
constexpr uint32_t kPanelSetBaseVtable = 0x82010D74;
constexpr uint32_t kSinglePanelSetVtable = 0x82010D78;
constexpr uint32_t kPanelSetPairVtable = 0x82010DC8;
// Set by the two-player set's input before its bases'.
constexpr uint32_t kPairInput = 0x8262790C;
}  // namespace

// PanelSetBase::~PanelSetBase (sub_822488A8): its two menus released.
void DestructPanelSet(Guest& g, PanelSet* set) {
  set->vtable = kPanelSetBaseVtable;
  game::ReleaseMenuList(g, &set->rows_menu);  // MenuList::Release
  game::ReleaseMenuList(g, &set->menu);
}

// PanelSet::~PanelSet (sub_82249158)
void DestructSinglePanelSet(Guest& g, SinglePanelSet* single) {
  single->vtable = kSinglePanelSetVtable;
  DestructPanelSet(g, &single->base);
  single->vtable = kPanelSetInterfaceVtable;
}

// PanelSetPair::~PanelSetPair (sub_82249280): the second base first.
void DestructPanelSetPair(Guest& g, PanelSetPair* pair) {
  pair->vtable = kPanelSetPairVtable;
  DestructPanelSet(g, &pair->bases[1]);
  DestructPanelSet(g, &pair->bases[0]);
  pair->vtable = kPanelSetInterfaceVtable;
}

// PanelSetPair::Picked (sub_82247718): both players answered and picked.
bool PanelSetPairPicked(const PanelSetPair* pair) {
  if (pair->bases[0].answered == 0 || pair->bases[1].answered == 0) {
    return false;
  }
  return pair->bases[0].accepted != 0 && pair->bases[1].accepted != 0;
}

// PanelSetBase::Build (sub_8224A0E8) is still recompiled.
void PanelSetHandleInputNative(Guest& g, PanelSet* set);
void PanelSetUpdateNative(Guest& g, PanelSet* set);
void PanelSetUpdateStand(Guest& g, PanelSet* set);
void PanelSetHandleInput(Guest& g, PanelSet* set) { PanelSetHandleInputNative(g, set); }
namespace {

// A list entry's bytes (VirtualAlloc'd): the car's spec, its id, its color.
constexpr uint32_t kEntryBytes = 8448;
// The spec's byte that picks the entry's list (0 or 1; others not listed).
constexpr uint32_t kEntryList = 771;
// The car ids Build tests against the save's unlock bits.
constexpr int32_t kCarIds = 72;  // The stock cars; addon cars after them.
constexpr uint32_t kListRoom = 128;  // CarEntryList's entries.

uint32_t NewEntry(Guest& g) {
  return memory::AllocateVirtual(g, 0u, kEntryBytes, kMemCommit, kPageReadWrite);  // VirtualAlloc
}

// The entry gets the car's spec (memcpy, wrapped: sub_8258CB90).
void CopySpec(Guest& g, uint32_t entry, uint32_t car_id) {
  renderer::Memcpy(g, entry, AddressOf(CarSpecOf(car_id)), kEntryCarId);
}

void Append(CarEntryList& list, uint32_t entry) {
  const uint32_t n = list.count;
  list.count = n + 1;
  *guest::Element<u32_be>(AddressOf(list.entries), n) = entry;
}


}  // namespace

// PanelSetBase::Build (sub_8224A0E8): the three lists made again from the
// save (once in a two-player game: +4 is set after). Each unlocked car with
// list byte 0 or 1 goes to that list; each garage car to list 2, with its
// color (the car's +0). An entry is the car's spec, then its id and color.
void PanelSetBuild(Guest& g, PanelSet* set) {
  const uint32_t built = set->unknown_4;
  if ((built & *At<u32_be>(kTwoPlayers)) != 0) {
    return;
  }
  const int32_t words[5] = {20, 6000, 1, 20, 10};
  std::copy(std::begin(words), std::end(words), set->unknown_252);
  set->unknown_204[1] = 0;
  if (built != 0) {
    for (CarEntryList& list : set->lists) {
      while (list.count != 0) {
        list.count = list.count - 1;
        FreeEntry(g, list.entries[list.count]);
      }
    }
  }
  SaveData* save = At<SaveData>(PanelSetSaveData(g, set));
  for (CarEntryList& list : set->lists) {
    list.count = 0;
  }
  // The unlock bits are read from the save each time, so unlock_cut_cars' bits count.
  ForEachCarId([&](int32_t id) {
    if (!game::CarUnlocked(save, id)) {
      return;
    }
    // Addon cars past a list's room are left out (logged once).
    if (id >= kCarIds) {
      const int8_t list = int8_t(CarSpecOf(uint32_t(id))->block2.uses_car0_parts);
      if ((list == 0 || list == 1) && !CarListHasRoom("the car list", set->lists[list].count, kListRoom)) {
        return;
      }
    }
    const uint32_t entry = NewEntry(g);
    CopySpec(g, entry, uint32_t(id));
    const int8_t list = int8_t(*At<uint8_t>(entry + kEntryList));
    *At<u32_be>(entry + kEntryCarId) = uint32_t(id);
    EntryColor(entry) = 0;
    if (list == 0 || list == 1) {
      Append(set->lists[list], entry);
    } else {
      FreeEntry(g, entry);
    }
  });
  SaveGarage& garage = save->garage;
  for (uint32_t i = 0; i < uint32_t(int32_t(garage.list.count)); i++) {
    const uint32_t entry = NewEntry(g);
    CopySpec(g, entry, At<Car>(AddressOf(garage.CarAt(i).car))->car_id);
    const Car* car = At<Car>(AddressOf(garage.CarAt(i).car));
    *At<u32_be>(entry + kEntryCarId) = car->car_id;
    EntryColor(entry) = uint32_t(int32_t(int16_t(uint16_t(car->unknown_0))));
    Append(set->lists[2], entry);
  }
  if (set->unknown_4 == 0) {
    set->colors.count = 0;
  }
  set->unknown_4 = 1;
}
void PanelSetUpdate(Guest& g, PanelSet* set) { PanelSetUpdateNative(g, set); }
void PanelSetFreeNative(Guest& g, PanelSet* set);
void PanelSetFree(Guest& g, PanelSet* set) { PanelSetFreeNative(g, set); }

// PanelSetPair::HandleInput (sub_8224A4D0): the flag set, then both bases.
void PanelSetPairHandleInput(Guest& g, PanelSetPair* pair) {
  *At<u32_be>(kPairInput) = 1;
  PanelSetHandleInput(g, &pair->bases[0]);
  PanelSetHandleInput(g, &pair->bases[1]);
}

namespace {
// The car's weight: its mass and both axles' wheels, two to an axle (.rdata).
constexpr uint32_t kWheelsPerAxle = 0x820021A8;
// Newton meters to kgf meters for the torque (.rdata, 1 / 9.80665).
constexpr uint32_t kNewtonMetersToKgf = 0x82009E00;
}  // namespace

// CarPanel::ShowCarStats (sub_8224C3F0): a garage car's stats. The car is
// copied onto the original's 6,976-byte frame (+3040) and refreshed, its car
// data (+1184) and power curve (+112, its peak not moved) made there; the
// stats record (+80) as ShowStats fills it, the figures from the car data and
// the curve. Then the name and (with +4) the price.
void CarPanelShowCarStats(Guest& g, PanelC* panel, SavedCar* saved) {
  guest::StackFrame frame(g.ctx, 6976);
  CarData* data = At<CarData>(frame.Local(1184));
  Car* car = At<Car>(frame.Local(3040));
  PowerCurve* curve = At<PowerCurve>(frame.Local(112));
  CarDataConstruct(g, data);   // CarData::CarData (sub_820AEE68)
  race_setup::InitCar(g, car);  // Car::Init (sub_820CD378)
  renderer::Memcpy(g, AddressOf(car), AddressOf(saved), SavedCar::kCarBytes);  // memcpy
  RefreshCar(g, *car);          // Car::Refresh (sub_820C47A8)
  const SpecBlock2* spec = game::CarSpecSheet(car);  // Vehicle::GetRecord1888
  SetUpCarData(g, data, car);  // Vehicle::SetupFromCar (sub_820C2608)
  PowerCurveForEngine(g, curve, data->drivetrain);  // PowerCurve::FromEngine
  ShiftPowerCurvePeak(g, curve, 0);                 // PowerCurve::ShiftPeak
  CarStats* stats = At<CarStats>(frame.Local(80));
  stats->kind = spec->unknown_130;
  stats->turbo = spec->turbo != 0 ? 1 : 0;
  const float wheels = float(data->axles[0].wheel_mass) + float(data->axles[1].wheel_mass);
  const float per_axle = *At<guest::f32_be>(kWheelsPerAxle);
  stats->value_8 = TruncateToInt32(float(std::fma(double(wheels), double(per_axle), double(float(data->mass)))));
  stats->displacement = int32_t(uint32_t(spec->displacement));
  stats->value_16 = TruncateToInt32(curve->most_power);
  stats->value_20 = TruncateToInt32(curve->most_power_rpm);
  stats->value_24 = float(curve->peak_torque) * float(*At<guest::f32_be>(kNewtonMetersToKgf));
  stats->value_28 = TruncateToInt32(curve->peak_rpm);
  g.CallVirtual(panel, CarPanelSlots::kSetStats, stats);
  g.CallVirtual(panel, CarPanelSlots::kSetCarName, uint32_t(At<Car>(AddressOf(saved->car))->car_id),
                uint32_t(spec->unknown_129));
  if (panel->unknown_4 != 0) {
    CarPanelSetPrice(g, panel, uint32_t(spec->words_72[8]));
  }
}

// PanelSetBase::SetUpCarPage (sub_82249FB0): the actions' menu (two), the
// rows' cursor kept, and the car panel: cursor, texts, the stats (a garage
// car's for the garage tab), the name.
void PanelSetSetUpCarPage(Guest& g, PanelSet* set) {
  // The original's frame, so the stats' record sits where it puts it.
  guest::StackFrame frame(g.ctx, 128);
  InitMenuList(g, &set->menu, 2, 2, 1, {154, 153, 155, 156, 159, 158});  // MenuList::Init
  SetSelection(&set->rows_menu, set->row);
  set->rows_menu.unknown_4[0] = uint32_t(set->first_row);
  MenuListFit(&set->rows_menu, true);
  PanelC* car = CarOf(set);
  if (car == nullptr) {
    return;
  }
  CarPanelPlaceCursor(g, car, int32_t(set->menu.selection));
  CarPanelSetTexts(g, CarOf(set));
  const int32_t place = set->first_row + set->row;
  if (set->unknown_232 == 2) {
    SaveData* save = At<SaveData>(PanelSetSaveData(g, set));
    CarPanelShowCarStats(g, CarOf(set), &save->garage.CarAt(uint32_t(place)));
  } else {
    CarPanelShowStats(g, CarOf(set), CurrentList(set)->entries[place]);
  }
  CarPanelSetName(g, CarOf(set), CurrentList(set)->entries[set->first_row + set->row]);
}

// PanelSetBase::ShowStandCar (sub_82248020): the car under the rows' cursor
// on the garage stand (the player's in a two-player game) in color `color`
// (-1: the one under the colors' cursor). The car is built on the original's
// 4,032-byte frame at +80, as the stand copies it whole.
void PanelSetShowStandCar(Guest& g, PanelSet* set, int32_t color) {
  const uint32_t entry = CurrentList(set)->entries[set->first_row + set->row];
  const uint32_t car_id = *At<u32_be>(entry + kEntryCarId);
  const int32_t shown = color >= 0 ? color : MenuFirst(set->menu) + int32_t(set->menu.selection);
  uint32_t stand = 0;
  uint32_t flag = 1;
  if (*At<u32_be>(kTwoPlayers) != 0) {
    if (set->player == 0) {
      stand = 1;
    } else {
      stand = 2;
      flag = 128;
    }
  }
  guest::StackFrame frame(g.ctx, 4032);
  Car* car = At<Car>(frame.Local(80));
  race_setup::InitCar(g, car);         // Car::Init (sub_820CD378)
  race_setup::SetModel(g, car, car_id);  // Car::SetModel (sub_820CD648)
  car->unknown_3888 |= flag;
  RefreshCar(g, *car);  // Car::Refresh (sub_820C47A8)
  const u32_be* stands = At<u32_be>(*At<u32_be>(kStandHolder));
  GarageStageSetPlates(At<GarageStageHolder>(stands[stand]), 0);
  GarageStageSetCarClass(g, At<GarageStageHolder>(stands[stand]), AddressOf(car), shown);  // GarageStage::SetCar
}

// --- Steps: (set, first-pass word) -> done.

// Step 0 (sub_82248100): the tabs shown, each enabled by its list's count.
bool PanelSetOpenTabs(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    if (PanelF* tabs = Tabs(set)) {
      for (int i = 0; i < 3; i++) {
        Tabs(set)->enabled[i] = set->lists[i].count != 0 ? 1u : 0u;
      }
      InitTabsMenu(g, &set->menu, 144);
      SetSelection(&set->menu, set->unknown_228);
      TabPanelSetTab(g, tabs, set->unknown_228);
      TabPanelShow(g, Tabs(set));
      TabPanelSetButtons(g, Tabs(set));
    }
    if (set->fades != 0) {
      FadeIn();
    }
    *first_pass = 1;
  }
  return Tabs(set) == nullptr || TabPanelIsShown(g, Tabs(set));
}

// Step 1 (sub_82248230): the tab under the menu's cursor highlighted. Asks
// for the save data and doesn't use it.
bool PanelSetSelectTab(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    PanelSetSaveData(g, set);
    if (PanelF* tabs = Tabs(set)) {
      tabs->tab = int32_t(set->menu.selection);
      TabPanelSelect(g, Tabs(set));
    }
    *first_pass = 1;
  }
  return true;
}

// Step 2 (sub_82246AB8): the tabs' cursor moved.
bool PanelSetMoveTab(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    if (Tabs(set) != nullptr) {
      TabPanelMove(g, Tabs(set), int32_t(set->menu.selection), int32_t(set->menu.previous_selection),
                   MenuStep(set->menu));
    }
    *first_pass = 1;
  }
  return true;
}

// Step 3 (sub_822482A8): the tabs left (fading out); done when the fade is
// and the tabs' slot-less test answers (always 1, sub_82432A68).
bool PanelSetLeaveTabs(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    if (set->fades != 0) {
      FadeOut();
    }
    *first_pass = 1;
  }
  const bool faded = set->fades == 0 || !Fading();
  const bool hidden = Tabs(set) == nullptr || game::DebugSwitchOn();
  return faded && hidden;
}

// Step 4 (sub_82248AC0): the rows shown (fading in unless opened on them).
bool PanelSetOpenRows(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    PanelSetSetUpRows(g, set);
    TabPanelSetButtons(g, Tabs(set));
    if (Rows(set) != nullptr) {
      RowPanelShow(g, Rows(set));
    }
    if (set->open_kind == 0) {
      FadeIn();
    }
    *first_pass = 1;
  }
  return Rows(set) == nullptr || RowPanelIsShown(g, Rows(set));
}

// Step 5 (sub_82248B80): list 0's rows shown the first time.
bool PanelSetOpenFirstRows(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    set->current_list = AddressOf(&set->lists[0]);
    set->unknown_232 = 0;
    PanelSetSetUpRows(g, set);
    if (Rows(set) != nullptr) {
      RowPanelShowFirst(g, Rows(set));
    }
    *first_pass = 1;
  }
  return Rows(set) == nullptr || RowPanelIsShown(g, Rows(set));
}

// Step 6 (sub_82246B28): the row under the cursor highlighted.
bool PanelSetSelectRow(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    if (PanelE* rows = Rows(set)) {
      rows->words[kRowHighlighted] = int32_t(set->menu.selection);
      RowPanelSelect(g, Rows(set));
    }
    *first_pass = 1;
  }
  return true;
}

// Step 7 (sub_82246B98): the rows hidden, back to the tabs' menu.
bool PanelSetHideRows(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    if (Rows(set) != nullptr) {
      RowPanelHide(g, Rows(set));
    }
    set->unknown_228 = set->unknown_232;
    *first_pass = 1;
  }
  const bool done = Rows(set) == nullptr || RowPanelIsHidden(g, Rows(set));
  if (done) {
    InitTabsMenu(g, &set->menu, 128);
    SetSelection(&set->menu, set->unknown_228);
    TabPanelSetTab(g, Tabs(set), set->unknown_228);
  }
  return done;
}

// Step 8 (sub_82246C50): the rows' cursor moved (a page turn when the first
// row shown changed).
bool PanelSetMoveRow(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    if (Rows(set) != nullptr) {
      const MenuList& menu = set->menu;
      RowPanelMove(g, Rows(set), int32_t(menu.selection), int32_t(menu.previous_selection),
                   MenuFirst(menu) - MenuPreviousFirst(menu), MenuFirst(menu), CurrentList(set));
    }
    *first_pass = 1;
  }
  return true;
}

// Step 9 (sub_8224A578): the car's panel shown and set up; then, with one
// player, the stand's car asked for (sub_82176B90 on the stand at
// [0x826C7EA8]).
bool PanelSetOpenCar(Guest& g, PanelSet* set, u32_be* first_pass) {
  guest::StackFrame frame(g.ctx, 112);
  if (FirstPass(first_pass)) {
    if (CarOf(set) != nullptr) {
      CarPanelShow(g, CarOf(set));
    }
    PanelSetSetUpCarPage(g, set);
    CarPanelSetButtons(g, CarOf(set), {0, 0, 1, 1});
    g.CallVirtual(CarOf(set), CarPanelSlots::kShowArrows, 1 < CurrentList(set)->count ? 1u : 0u);
    *first_pass = 1;
  }
  if (CarOf(set) != nullptr && !CarPanelIsShown(g, CarOf(set))) {
    return false;
  }
  set->unknown_20 = 1;
  set->unknown_24 = 0;
  if (*At<u32_be>(kTwoPlayers) == 0) {
    const uint32_t stand = *At<u32_be>(*At<u32_be>(kStandHolder));
    GarageStageSetDrawWord(g, At<GarageStageHolder>(stand), 1);
  }
  return true;
}

// Step 10 (sub_8224A650): back to the car's panel.
bool PanelSetReopenCar(Guest& g, PanelSet* set, u32_be* first_pass) {
  guest::StackFrame frame(g.ctx, 112);
  if (FirstPass(first_pass)) {
    if (CarOf(set) != nullptr) {
      CarPanelShowAgain(g, CarOf(set));
    }
    PanelSetSetUpCarPage(g, set);
    *first_pass = 1;
  }
  return CarOf(set) == nullptr || CarPanelIsDone(g, CarOf(set), kCarShowAgain);
}

// Step 20 (sub_8224A6C8): the colors hidden, back to the car's panel.
bool PanelSetCloseColors(Guest& g, PanelSet* set, u32_be* first_pass) {
  guest::StackFrame frame(g.ctx, 112);
  if (FirstPass(first_pass)) {
    if (Colors(set) != nullptr) {
      ColorPanelHide(g, Colors(set), int32_t(set->menu.selection));
    }
    PanelSetSetUpCarPage(g, set);
    *first_pass = 1;
  }
  return Colors(set) == nullptr || ColorPanelIsHidden(g, Colors(set));
}

// Step 11 (sub_82248370): the car's action highlighted; its arrows with more
// than one car.
bool PanelSetSelectAction(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    if (PanelC* car = CarOf(set)) {
      car->words[kCarAction] = int32_t(set->menu.selection);
      CarPanelSelect(g, CarOf(set), 1 < CurrentList(set)->count ? 1u : 0u);
    }
    *first_pass = 1;
  }
  return true;
}

// Step 12 (sub_82246CE0): the actions' cursor moved.
bool PanelSetMoveAction(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    if (CarOf(set) != nullptr) {
      CarPanelMove(g, CarOf(set), int32_t(set->menu.selection), int32_t(set->menu.previous_selection),
                   MenuStep(set->menu));
    }
    *first_pass = 1;
  }
  return true;
}

// Step 13 (sub_822483E0): the car under the rows' cursor named.
bool PanelSetNameCar(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    const int32_t first = MenuFirst(set->rows_menu);
    const int32_t row = int32_t(set->rows_menu.selection);
    set->first_row = first;
    set->row = row;
    set->unknown_24 = 0;
    if (CarOf(set) != nullptr) {
      CarPanelSetName(g, CarOf(set), CurrentList(set)->entries[first + row]);
    }
    *first_pass = 1;
  }
  return true;
}

// Step 14 (sub_82248C10): the car's panel hidden, the rows set up again.
bool PanelSetHideCar(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    if (CarOf(set) != nullptr) {
      CarPanelHide(g, CarOf(set));
    }
    PanelSetSetUpRows(g, set);
    set->unknown_20 = 0;
    *first_pass = 1;
  }
  return CarOf(set) == nullptr || CarPanelIsHidden(g, CarOf(set));
}

// Steps 15 and 16 (sub_82246D50, sub_82246DB0): the stats shown or hidden.
bool PanelSetPlayStats(Guest& g, PanelSet* set, u32_be* first_pass, bool out) {
  if (FirstPass(first_pass)) {
    if (CarOf(set) != nullptr) {
      CarPanelPlayStats(g, CarOf(set), out);
    }
    *first_pass = 1;
  }
  if (CarOf(set) == nullptr) {
    return false;
  }
  return CarPanelIsDone(g, CarOf(set), out ? kCarStatsOut : kCarStatsIn);
}

// Step 17 (sub_82249EA0): the colors shown.
bool PanelSetOpenColors(Guest& g, PanelSet* set, u32_be* first_pass) {
  guest::StackFrame frame(g.ctx, 112);
  if (FirstPass(first_pass)) {
    if (CarOf(set) != nullptr) {
      CarPanelStopArrows(g, CarOf(set));
    }
    if (Colors(set) != nullptr) {
      ColorPanelShow(g, Colors(set));
    }
    PanelSetSetUpColors(g, set);
    *first_pass = 1;
  }
  return Colors(set) == nullptr || ColorPanelIsShown(g, Colors(set));
}

// Step 18 (sub_82246E10): the color under the cursor highlighted.
bool PanelSetSelectColor(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    if (Colors(set) != nullptr) {
      ColorPanelSelect(g, Colors(set), int32_t(set->menu.selection));
    }
    *first_pass = 1;
  }
  return true;
}

// Step 19 (sub_82246E80): the colors' cursor moved; the arrows by the page;
// done when no page turn plays (then the swatches again).
bool PanelSetMoveColor(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    if (Colors(set) != nullptr) {
      const MenuList& menu = set->menu;
      ColorPanelMove(g, Colors(set), int32_t(menu.selection), int32_t(menu.previous_selection),
                     MenuFirst(menu) - MenuPreviousFirst(menu), MenuFirst(menu), MenuStep(menu),
                     int32_t(menu.unknown_32), &set->colors);
    }
    *first_pass = 1;
  }
  PanelD* colors = Colors(set);
  if (colors == nullptr) {
    return true;  // The original goes on to the swatches with no panel.
  }
  const int32_t count = int32_t(set->menu.count);
  const int32_t shown = set->colors_shown;
  int32_t left = 0;
  int32_t right = 0;
  if (count > shown) {
    const int32_t first = MenuFirst(set->menu);
    left = first == 0 ? 0 : 1;
    right = first != 0 && first + shown == count ? 0 : 1;
  }
  ColorPanelSetArrows(g, colors, left, right);
  const bool done = ColorPanelIsIdle(g, Colors(set));
  if (done) {
    ColorPanelSetSwatches(g, Colors(set), &set->colors, MenuFirst(set->menu));
  }
  return done;
}

// Step 21 (sub_82246F90): two players: the confirmation shown.
bool PanelSetShowConfirm(Guest& g, PanelSet* set, u32_be* first_pass) {
  bool shown = false;
  if (Confirm(set) != nullptr) {
    if (FirstPass(first_pass)) {
      ConfirmPanelShow(g, Confirm(set), set->unknown_232 == 0 ? 1 : 0);
      ConfirmPanelShowNode(g, Confirm(set), 1);
    }
    shown = ConfirmPanelIsShown(g, Confirm(set));
  }
  *first_pass = 1;
  return shown;
}

// Step 22 (sub_82247010)
bool PanelSetLoopConfirm(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (Confirm(set) != nullptr && FirstPass(first_pass)) {
    ConfirmPanelLoop(g, Confirm(set));
  }
  *first_pass = 1;
  return true;
}

// Step 23 (sub_82247060)
bool PanelSetHideConfirm(Guest& g, PanelSet* set, u32_be* first_pass) {
  bool hidden = false;
  if (Confirm(set) != nullptr) {
    if (FirstPass(first_pass)) {
      ConfirmPanelHide(g, Confirm(set));
    }
    hidden = ConfirmPanelIsHidden(g, Confirm(set));
    if (hidden) {
      ConfirmPanelShowNode(g, Confirm(set), 0);
    }
  }
  *first_pass = 1;
  return hidden;
}

// Step 24 (sub_822470C8): nothing but the first pass.
bool PanelSetStep24(u32_be* first_pass) {
  *first_pass = 1;
  return true;
}

// Step 25 (sub_82249F28): the colors set up, then on to step 18 and the
// colors' page; answers 0 (the queued step runs at once).
bool PanelSetToColors(Guest& g, PanelSet* set, u32_be* first_pass) {
  guest::StackFrame frame(g.ctx, 112);
  if (FirstPass(first_pass)) {
    PanelSetSetUpColors(g, set);
    *first_pass = 1;
  }
  if (set->page != kColorsPage) {
    set->previous_page = set->page;
  }
  set->queued_step = -1;
  set->step = kSelectColor;
  set->next_page = kColorsPage;
  set->page = -1;
  set->first_pass = 0;
  return false;
}

// Step 26 (sub_82248470): the screen faded out, then the colors' and tabs'
// animations finished.
bool PanelSetFadeOut(Guest& g, PanelSet* set, u32_be* first_pass) {
  if (FirstPass(first_pass)) {
    if (set->fades != 0) {
      FadeOut();
    }
    *first_pass = 1;
  }
  const bool faded = !Fading();
  if (faded) {
    if (Colors(set) != nullptr) {
      PanelFinishAll(g, Colors(set)->unknown_4);
    }
    if (Tabs(set) != nullptr) {
      PanelFinishAll(g, Tabs(set)->unknown_4);
    }
  }
  return faded;
}

// --- The pages: each frame's input, by page
//
// The pages, the steps that reach records built on the stack, HandleInput and
// Update reserve the original's frame, so those records sit where the
// original puts them (their unwritten words hold what the stack held).

void PowerGraphSetEntry(uint32_t entry, uint32_t kind);

namespace {

// MenuList::Update, Accepted and Cancelled.
void UpdateMenu(Guest& g, MenuList* menu) { MenuListUpdate(g, menu); }
bool Accepted(Guest& g, MenuList* menu) { return MenuListAccepted(g, menu); }
bool Cancelled(Guest& g, MenuList* menu) { return MenuListCancelled(g, menu); }
void PlaySound(Guest& g, uint32_t sound) { PlayMenuCue(g, sound); }  // MenuSound::Play

// The cursor moved this frame: a step, or a page turn (the first entry shown
// changed).
bool Moved(const MenuList& menu) {
  return MenuStep(menu) != 0 || MenuFirst(menu) != MenuPreviousFirst(menu);
}

// MenuList::SetEnabled (sub_822099A8) and IsEnabled (sub_822099B8).
void SetEnabled(MenuList* menu, uint32_t entry, uint32_t enabled) {
  *guest::Element<u32_be>(menu->enabled, entry) = enabled;
}
bool IsEnabled(const MenuList* menu, uint32_t entry) {
  return *guest::Element<u32_be>(menu->enabled, entry) != 0;
}

uint32_t EntryAt(const PanelSet* set, int32_t place) { return CurrentList(set)->entries[place]; }

// The garage's car at `place` (the player's save).
SavedCar& GarageCar(Guest& g, PanelSet* set, int32_t place) {
  SaveData* save = At<SaveData>(PanelSetSaveData(g, set));
  return save->garage.CarAt(uint32_t(place));
}

bool TwoPlayers() { return *At<u32_be>(kTwoPlayers) != 0; }

// A page left for the picked page through the tabs' leaving step.
void ToPicked(PanelSet* set) { GoTo(set, kPickedPage, kLeaveTabs, -1); }

}  // namespace

// PanelSetBase::TabsPage (sub_82247A48): page 0. On a new page the tabs' menu
// again (two players: each tab enabled by its list's count, the cursor on the
// first if its tab isn't); a picked tab opens its rows, each entry's color
// set (the last one picked keeps its color).
void PanelSetTabsPage(Guest& g, PanelSet* set) {
  guest::StackFrame frame(g.ctx, 144);
  MenuList* menu = &set->menu;
  if (set->unknown_1936 != 0) {
    InitMenuList(g, menu, 3, 3, 1, {154, 153, 155, 156, 159, 158});
    SetSelection(menu, set->unknown_232);
    if (TwoPlayers()) {
      for (uint32_t i = 0; i < 3; i++) {
        SetEnabled(menu, i, set->lists[i].count != 0 ? 1 : 0);
      }
      if (!IsEnabled(menu, menu->selection)) {
        SetSelection(menu, 0);
      }
    }
  }
  set->backed_out = 0;
  UpdateMenu(g, menu);
  if (MenuStep(*menu) != 0) {
    PlaySound(g, 4);
    GoTo(set, kTabsPage, kMoveTab, -1);
    return;
  }
  if (Accepted(g, menu)) {
    const uint32_t tab = menu->selection;
    if (tab < 3) {
      set->current_list = AddressOf(&set->lists[tab]);
    }
    const int32_t count = int32_t(CurrentList(set)->count);
    if (count <= 0) {
      PlaySound(g, 3);
      return;
    }
    PlaySound(g, 0);
    set->unknown_232 = int32_t(tab);
    if (tab == 0 || tab == 1) {
      for (int32_t i = 0; i < count; i++) {
        const bool last = int32_t(tab) == set->previous_tab && i == set->previous_entry;
        EntryColor(EntryAt(set, i)) = last ? uint32_t(set->previous_color) : 0u;
      }
    }
    GoTo(set, kRowsPage, kOpenRows, kSelectRow);
    set->first_row = 0;
    set->row = set->unknown_232 == set->previous_tab ? int32_t(set->previous_entry) : 0;
  } else if (Cancelled(g, menu)) {
    PlaySound(g, 2);
    if (TwoPlayers()) {
      set->backed_out = 1;
      if (set->unknown_1940 == 0) {
        return;
      }
    }
    ToPicked(set);
  }
}

// PanelSetBase::RowsPage (sub_82247D08): page 1. A picked row opens the car
// (or, with +1892's object, fades out to page 8); cancel goes back to the
// tabs, or (one player, +1940 set) leaves.
void PanelSetRowsPage(Guest& g, PanelSet* set) {
  guest::StackFrame frame(g.ctx, 112);
  MenuList* menu = &set->menu;
  set->backed_out = 0;
  UpdateMenu(g, menu);
  if (Moved(*menu)) {
    PlaySound(g, 4);
    GoTo(set, kRowsPage, kMoveRow, -1);
    return;
  }
  if (Accepted(g, menu)) {
    PlaySound(g, 0);
    set->row = int32_t(menu->selection);
    set->first_row = MenuFirst(*menu);
    if (Rows(set) != nullptr) {
      RowPanelUnhighlight(g, Rows(set));
    }
    if (set->unknown_1892 != 0) {
      GoTo(set, kGraphToCarPage, kFadeOut, -1);
    } else {
      SetSelection(menu, 0);
      GoTo(set, kCarPage, kOpenCar, kSelectAction);
    }
    set->unknown_248 = 0;
    set->unknown_244 = EntryColor(EntryAt(set, set->first_row + set->row));
  } else if (Cancelled(g, menu)) {
    PlaySound(g, 2);
    if (set->open_kind == 1) {
      GoTo(set, kTabsPage, kHideRows, kSelectTab);
    } else if (!TwoPlayers()) {
      set->backed_out = 1;
      if (set->unknown_1940 != 0) {
        ToPicked(set);
      }
    }
  }
}

// PanelSetBase::CarPage (sub_82249328): page 2. The actions: 0 the colors
// (two players: the confirmation, or the pick for the second tab or the
// garage), 1 the power graph. Cancel goes back to the rows; the rows' cursor
// moves the car shown.
void PanelSetCarPage(Guest& g, PanelSet* set) {
  guest::StackFrame frame(g.ctx, 112);
  MenuList* menu = &set->menu;
  UpdateMenu(g, menu);
  if (Moved(*menu)) {
    PlaySound(g, 4);
    GoTo(set, kCarPage, kMoveAction, -1);
    return;
  }
  if (Accepted(g, menu)) {
    PlaySound(g, 0);
    set->row = int32_t(set->rows_menu.selection);
    set->first_row = MenuFirst(set->rows_menu);
    CarPanelPick(g, CarOf(set), int32_t(menu->selection), int32_t(menu->previous_selection));
    const uint32_t action = menu->selection;
    if (action == 0) {
      if (set->confirm != 0) {
        if (set->unknown_232 == 0) {
          GoTo(set, kColorsPage, kOpenColors, kSelectColor);
        } else {
          GoTo(set, kConfirmPage, kShowConfirm, kLoopConfirm);
          set->accepted = 1;
        }
      } else if (set->unknown_232 == 1 || set->unknown_232 == 2) {
        ToPicked(set);
        set->accepted = 1;
      } else {
        GoTo(set, kColorsPage, kOpenColors, kSelectColor);
        PanelSetShowStandCar(g, set, int32_t(set->unknown_244));
      }
      return;
    }
    if (action != 1) {
      return;
    }
    const int32_t place = set->row + set->first_row;
    if (TwoPlayers()) {
      // The stats panel stands in for the graph.
      if (set->unknown_232 == 2) {
        CarPanelShowCarStats(g, CarOf(set), &GarageCar(g, set, place));
      } else {
        CarPanelShowStats(g, CarOf(set), EntryAt(set, place));
      }
      GoTo(set, kPowerGraphPage, kStatsIn, -1);
    } else {
      if (set->unknown_232 == 2) {
        SavedCar& car = GarageCar(g, set, place);
        PowerGraphSetCar(g, AddressOf(&car), set->unknown_232);
      } else {
        PowerGraphSetEntry(EntryAt(set, place), uint32_t(set->unknown_232));
      }
      CarPanelSetButtons(g, CarOf(set), {0, 1, -1, -1});
      if (set->page != kPowerGraphPage) {
        set->previous_page = set->page;
      }
      set->page = kPowerGraphPage;
      set->step = -1;
      set->queued_step = -1;
    }
    set->power_graph = 1;
    set->accepted = 1;
  } else if (Cancelled(g, menu)) {
    PlaySound(g, 2);
    if (Rows(set) != nullptr) {
      RowPanelUnhighlight(g, Rows(set));
    }
    if (set->unknown_1892 != 0) {
      GoTo(set, kGraphToRowsPage, kHideCar, kFadeOut);
    } else {
      GoTo(set, kRowsPage, kHideCar, kSelectRow);
    }
  } else {
    MenuList* rows = &set->rows_menu;
    UpdateMenu(g, rows);
    if (!Moved(*rows)) {
      return;
    }
    PlaySound(g, 4);
    GoTo(set, kCarPage, kNameCar, -1);
    if (set->unknown_232 == 2) {
      SavedCar& car = GarageCar(g, set, int32_t(rows->selection) + MenuFirst(*rows));
      CarPanelShowCarStats(g, CarOf(set), &car);
    } else {
      CarPanelShowStats(g, CarOf(set), EntryAt(set, int32_t(rows->selection) + MenuFirst(*rows)));
    }
    set->unknown_248 = 0;
    set->unknown_244 = EntryColor(EntryAt(set, int32_t(rows->selection) + MenuFirst(*rows)));
  }
}

// PanelSetBase::ColorsPage (sub_822488F0): page 3. Moving the cursor shows the
// car in that color (one player); a picked color answers (two players: the
// confirmation first); cancel goes back to the car with its color.
void PanelSetColorsPage(Guest& g, PanelSet* set) {
  guest::StackFrame frame(g.ctx, 112);
  MenuList* menu = &set->menu;
  set->unknown_20 = 1;
  UpdateMenu(g, menu);
  if (Moved(*menu)) {
    PlaySound(g, 4);
    GoTo(set, kColorsPage, kMoveColor, -1);
    if (set->unknown_20 == 1 && set->unknown_24 == 1) {
      PanelSetShowStandCar(g, set, -1);
    }
    if (!TwoPlayers()) {
      set->unknown_244 = menu->selection;
      set->unknown_248 = uint32_t(MenuFirst(*menu));
    }
    return;
  }
  if (Accepted(g, menu)) {
    PlaySound(g, 0);
    set->unknown_244 = menu->selection;
    set->unknown_248 = uint32_t(MenuFirst(*menu));
    if (set->confirm != 0) {
      GoTo(set, kConfirmPage, kShowConfirm, kLoopConfirm);
    } else {
      ToPicked(set);
    }
    set->accepted = 1;
  } else if (Cancelled(g, menu)) {
    PlaySound(g, 2);
    set->unknown_248 = 0;
    set->unknown_244 = EntryColor(EntryAt(set, set->first_row + set->row));
    GoTo(set, kCarPage, kCloseColors, kSelectAction);
  }
}

// PanelSetBase::PowerGraphPage (sub_82249810): page 6. One player: the graph
// drawn each frame until it's put away (+16 cleared), then back to the car.
// Two players: the stats shown in its place until accept or cancel.
void PanelSetPowerGraphPage(Guest& g, PanelSet* set) {
  guest::StackFrame frame(g.ctx, 112);
  set->accepted = 0;
  if (TwoPlayers()) {
    if (set->power_graph != 0 && !Accepted(g, &set->menu) && !Cancelled(g, &set->menu)) {
      return;
    }
    PlaySound(g, 2);
    GoTo(set, kCarPage, kStatsOut, -1);
  } else if (set->power_graph == 0) {
    if (set->page != kCarPage) {
      set->previous_page = set->page;
    }
    set->page = kCarPage;
    set->step = -1;
    set->queued_step = -1;
  } else {
    const int32_t place = set->row + set->first_row;
    if (set->unknown_232 == 2) {
      CarListDrawCarPowerGraph(g, AddressOf(&GarageCar(g, set, place)));
    } else {
      CarListDrawEntryPowerGraph(g, At<CarDealerEntry>(EntryAt(set, place)));
    }
    return;
  }
  CarPanelSetButtons(g, CarOf(set), {0, 0, 1, 1});
}

// --- The set's input and update

namespace {

// The originals build their page and step tables on their frames; the words
// are written there as they write them.
constexpr uint32_t kPageHandlers[9] = {
    0x82247A48, 0x82247D08, 0x82249328, 0x822488F0, 0x82246A18,
    0x82246AA8, 0x82249810, 0x82247EF8, 0x82247F88,
};
constexpr uint32_t kStepHandlers[27] = {
    0x82248100, 0x82248230, 0x82246AB8, 0x822482A8, 0x82248AC0, 0x82248B80, 0x82246B28,
    0x82246B98, 0x82246C50, 0x8224A578, 0x8224A650, 0x82248370, 0x82246CE0, 0x822483E0,
    0x82248C10, 0x82246D50, 0x82246DB0, 0x82249EA0, 0x82246E10, 0x82246E80, 0x8224A6C8,
    0x82246F90, 0x82247010, 0x82247060, 0x822470C8, 0x82249F28, 0x82248470,
};

template <size_t N>
void WriteWords(uint32_t address, const uint32_t (&words)[N]) {
  for (size_t i = 0; i < N; i++) {
    At<u32_be>(address)[i] = words[i];
  }
}

}  // namespace

// PanelSetBase::HandleInput (sub_82249980): the page's input. +1936 says
// whether the page changed since the last call.
void PanelSetHandleInputNative(Guest& g, PanelSet* set) {
  guest::StackFrame frame(g.ctx, 176);
  WriteWords(frame.Local(80), kPageHandlers);
  WriteWords(frame.Local(116), {0u, 0u});
  const int32_t page = set->page;
  set->unknown_1936 = set->unknown_1932 != page ? 1 : 0;
  switch (page) {
    case kTabsPage:
      PanelSetTabsPage(g, set);
      break;
    case kRowsPage:
      PanelSetRowsPage(g, set);
      break;
    case kCarPage:
      PanelSetCarPage(g, set);
      break;
    case kColorsPage:
      PanelSetColorsPage(g, set);
      break;
    case kConfirmPage:
      PanelSetConfirmPage(g, set);
      break;
    case kPickedPage:
      PanelSetPickedPage(set);
      break;
    case kPowerGraphPage:
      PanelSetPowerGraphPage(g, set);
      break;
    case kGraphToRowsPage:
      PanelSetBackFromGraph(set, false);
      break;
    case kGraphToCarPage:
      PanelSetBackFromGraph(set, true);
      break;
    default:
      break;  // -1: a step runs.
  }
  set->unknown_1932 = page;
}

namespace {

// One step, by number: done or not.
bool RunStep(Guest& g, PanelSet* set, int32_t step) {
  u32_be* first = &set->first_pass;
  switch (step) {
    case 0: return PanelSetOpenTabs(g, set, first);
    case 1: return PanelSetSelectTab(g, set, first);
    case 2: return PanelSetMoveTab(g, set, first);
    case 3: return PanelSetLeaveTabs(g, set, first);
    case 4: return PanelSetOpenRows(g, set, first);
    case 5: return PanelSetOpenFirstRows(g, set, first);
    case 6: return PanelSetSelectRow(g, set, first);
    case 7: return PanelSetMoveRow(g, set, first);
    case 8: return PanelSetHideRows(g, set, first);
    case 9: return PanelSetOpenCar(g, set, first);
    case 10: return PanelSetReopenCar(g, set, first);
    case 11: return PanelSetSelectAction(g, set, first);
    case 12: return PanelSetMoveAction(g, set, first);
    case 13: return PanelSetNameCar(g, set, first);
    case 14: return PanelSetHideCar(g, set, first);
    case 15: return PanelSetPlayStats(g, set, first, false);
    case 16: return PanelSetPlayStats(g, set, first, true);
    case 17: return PanelSetOpenColors(g, set, first);
    case 18: return PanelSetSelectColor(g, set, first);
    case 19: return PanelSetMoveColor(g, set, first);
    case 20: return PanelSetCloseColors(g, set, first);
    case 21: return PanelSetShowConfirm(g, set, first);
    case 22: return PanelSetLoopConfirm(g, set, first);
    case 23: return PanelSetHideConfirm(g, set, first);
    case 24: return PanelSetStep24(first);
    case 25: return PanelSetToColors(g, set, first);
    case 26: return PanelSetFadeOut(g, set, first);
    default: return false;  // Past the table: not reached.
  }
}

}  // namespace

// PanelSetBase::Update (sub_8224A750): the step, until it's done and no fade
// runs; then the queued step or the next page; then the stand's car
// (PanelSetBase::UpdateStand, sub_82249A58).
void PanelSetUpdateNative(Guest& g, PanelSet* set) {
  guest::StackFrame frame(g.ctx, 368);
  WriteWords(frame.Local(80), {0x82250000u, 0x82240000u});  // the table's address halves
  WriteWords(frame.Local(96), kStepHandlers);
  const int32_t step = set->step;
  bool advance = false;
  if (step != -1) {
    advance = step < 0 || (RunStep(g, set, step) && !Fading());
  }
  if (advance) {
    const int32_t queued = set->queued_step;
    if (queued == -1) {
      set->page = set->next_page;
      set->step = -1;
    } else {
      set->unknown_52 = 0;
      set->queued_step = -1;
      set->step = queued;
    }
    set->first_pass = 0;
  }
  PanelSetUpdateStand(g, set);
}


// --- The two-player set's reset and open, its constructor and the base's Free

// PanelSetPair::Reset (sub_82247478): both bases as PanelSet::Reset leaves one.
void PanelSetPairReset(PanelSetPair* pair) {
  ResetBase(&pair->bases[0]);
  ResetBase(&pair->bases[1]);
}

// PanelSetPair::Open (sub_822475A8): both bases reset and on the tabs; player
// 0 and 1, neither fading with the tabs.
void PanelSetPairOpen(Guest& g, PanelSetPair* pair) {
  ResetBase(&pair->bases[0]);
  ResetBase(&pair->bases[1]);
  PanelSetToTabs(g, &pair->bases[0]);
  PanelSetToTabs(g, &pair->bases[1]);
  pair->bases[0].player = 0;
  pair->bases[1].player = 1;
  pair->bases[0].unknown_1940 = 0;
  pair->bases[1].unknown_1940 = 0;
  pair->bases[0].fades = 0;
  pair->bases[1].fades = 0;
  pair->bases[0].backed_out = 0;
  pair->bases[1].backed_out = 0;
}

// PanelSetPair::PanelSetPair (sub_822491A0): both bases made
// (PanelSetBase::PanelSetBase, sub_82248770), the two-player flag set and
// copied into each panel, the panels and `word` (+1956) given to each base.
void ConstructPanelSetPair(Guest& g, PanelSetPair* pair, const PairPanels (&panels)[2],
                           uint32_t word) {
  pair->vtable = kPanelSetPairVtable;
  for (PanelSet& base : pair->bases) {
    ConstructPanelSetBase(&base);
  }
  u32_be& two_players = *At<u32_be>(kTwoPlayers);
  two_players = 1;
  for (int i = 0; i < 2; i++) {
    PanelSet& set = pair->bases[i];
    set.tabs = panels[i].tabs;
    At<PanelF>(panels[i].tabs)->unknown_140 = uint32_t(two_players);
    set.rows = panels[i].rows;
    At<PanelE>(panels[i].rows)->unknown_152[1] = uint32_t(two_players);
    set.colors_panel = panels[i].colors;
    At<PanelD>(panels[i].colors)->unknown_88 = uint32_t(two_players);
    set.car_panel = panels[i].car;
    At<PanelC>(panels[i].car)->unknown_276[10] = uint32_t(two_players);
    set.confirm = panels[i].confirm;
    set.unknown_1956[0] = int32_t(word);
  }
}

// PanelSetBase::Free (sub_82248F80): every entry of the three lists and every
// color record freed (VirtualFree, from the last), then the two menus released.
void PanelSetFreeNative(Guest& g, PanelSet* set) {
  set->current_list = 0;
  for (CarEntryList& list : set->lists) {
    while (list.count != 0) {
      list.count = list.count - 1;
      FreeEntry(g, list.entries[list.count]);
    }
  }
  while (set->colors.count != 0) {
    set->colors.count = set->colors.count - 1;
    FreeEntry(g, set->colors.colors[set->colors.count]);
  }
  game::ReleaseMenuList(g, &set->menu);  // MenuList::Release
  game::ReleaseMenuList(g, &set->rows_menu);
}

// --- The garage stands and the power graph's entry

namespace {

// [kStandScreens]'s first three words: the stands' holders (GarageStage::'s r3).
GarageStageHolder* StandHolder(int index) {
  return At<GarageStageHolder>(At<u32_be>(*At<u32_be>(kStandScreens))[index]);
}

void SetDrawWord(Guest& g, GarageStageHolder* holder, uint32_t word) {
  GarageStageSetDrawWord(g, holder, word);  // GarageStage::SetDrawWord
}

// The power graph screen's data block ([it]).
constexpr uint32_t kGraphData = 0x8280EEC4;

// The figures' engine kinds by the spec's engine type (.rdata 0x82010EA8's
// cases); types past 7 leave the word as it was.
constexpr int32_t kGraphEngineKinds[8] = {6, 2, 3, 4, 6, 0, 1, 5};

}  // namespace

// GarageStages::DrawAll (sub_8217E6C8): each stand with a model drawn once
// (GarageStage::Step with its draw word set), the draw words then restored.
void GarageStagesDrawAll(Guest& g) {
  constexpr int kStands = 3;
  uint32_t draw_words[kStands] = {};
  for (int i = 0; i < kStands; i++) {
    GarageStageHolder* holder = StandHolder(i);
    if (holder->stage->has_model == 0) {
      draw_words[i] = 0;
      continue;
    }
    draw_words[i] = holder->stage->draw_word;
    SetDrawWord(g, holder, 0);
  }
  for (int i = 0; i < kStands; i++) {
    GarageStageHolder* holder = StandHolder(i);
    if (holder->stage->has_model == 0 || draw_words[i] == 0) {
      continue;
    }
    SetDrawWord(g, holder, 1);
    subtick::PerFrameLogic_GarageStageStep(g, AddressOf(holder), 1u, 1u);  // GarageStage::Step
    SetDrawWord(g, holder, 0);
  }
  for (int i = 0; i < kStands; i++) {
    GarageStageHolder* holder = StandHolder(i);
    if (holder->stage->has_model != 0) {
      SetDrawWord(g, holder, draw_words[i]);
    }
  }
}

// PowerGraph::SetEntry (sub_8224DD38): the power graph's figures from a list
// entry (its spec), `kind` the screen that opens it.
void PowerGraphSetEntry(uint32_t entry, uint32_t kind) {
  PowerGraphData* data = At<PowerGraphData>(*At<u32_be>(kGraphData));
  const SpecBlock2& spec = At<CarSpec>(entry)->block2;
  data->kind = kind;
  data->figures[0] = 0;
  data->figures[1] = int32_t(uint32_t(spec.words_72[0]));
  data->figures[2] = int32_t(uint32_t(spec.words_72[1]));
  data->figures[3] = int32_t(uint32_t(spec.words_72[3]));
  data->figures[4] = int32_t(uint32_t(spec.words_72[2]));
  data->car = *At<u32_be>(entry + kEntryCarId);
  data->unknown_32 = spec.unknown_129;
  data->unknown_36 = spec.unknown_130;
  if (spec.engine_type < std::size(kGraphEngineKinds)) {
    data->unknown_40 = uint32_t(kGraphEngineKinds[spec.engine_type]);
  }
  data->unknown_44 = spec.turbo != 0 ? 1 : 0;
  data->unknown_48 = int32_t(uint32_t(spec.displacement));
  data->unknown_52 = TruncateToInt32(FloatOf(spec.block_8.words_0[1]));
  data->unknown_56 = TruncateToInt32(FloatOf(spec.block_8.words_0[2]));
  data->unknown_60 = FloatOf(spec.block_8.words_0[3]);
  data->unknown_64 = TruncateToInt32(FloatOf(spec.block_8.words_0[4]));
}

// PowerGraph::SetCar (sub_8224DE58): the power graph's figures from a car
// (a garage car's record), `kind` the screen that opens it. A car object, its
// working data and its power curve are made on the original's frame.
void PowerGraphSetCar(Guest& g, uint32_t saved_car, uint32_t kind) {
  constexpr uint32_t kTwo = 0x820021A8;          // 2.0, read-only.
  constexpr uint32_t kTorqueScale = 0x82009E00;  // Read-only.
  guest::StackFrame frame(g.ctx, 6960);
  PowerGraphData* data = At<PowerGraphData>(*At<u32_be>(kGraphData));
  Car* car = At<Car>(frame.Local(3008));
  race_setup::InitCar(g, car);
  renderer::Memcpy(g, AddressOf(car), saved_car, 1880u);  // memcpy
  RefreshCar(g, *car);
  const SpecBlock2& spec = *game::CarSpecSheet(car);  // Car::Spec
  CarData* car_data = At<CarData>(frame.Local(1152));
  CarDataConstruct(g, car_data);
  SetUpCarData(g, car_data, car);
  PowerCurve* curve = At<PowerCurve>(frame.Local(80));
  PowerCurveForEngine(g, curve, car_data->drivetrain);  // PowerCurve::FromEngine
  PowerCurveShift(g, curve, 0);
  g.ctx.fpscr.disableFlushMode();
  const SavedCar* saved = At<SavedCar>(saved_car);
  data->kind = kind;
  static_assert(sizeof(data->parts) == sizeof(CarOptions));
  std::memcpy(data->parts, &At<Car>(saved_car)->options, sizeof(data->parts));
  data->figures[0] = TruncateToInt32(float(saved->distance));
  const float wheels = float(car_data->axles[0].wheel_mass) + float(car_data->axles[1].wheel_mass);
  const float two = *At<guest::f32_be>(kTwo);
  data->figures[1] = TruncateToInt32(float(std::fma(double(wheels), double(two), double(float(car_data->mass)))));
  data->figures[2] = int32_t(uint32_t(spec.words_72[1]));
  data->figures[3] = int32_t(uint32_t(spec.words_72[3]));
  data->figures[4] = int32_t(uint32_t(spec.words_72[2]));
  data->car = At<Car>(saved_car)->car_id;
  data->unknown_32 = spec.unknown_129;
  data->unknown_36 = spec.unknown_130;
  if (spec.engine_type < std::size(kGraphEngineKinds)) {
    data->unknown_40 = uint32_t(kGraphEngineKinds[spec.engine_type]);
  }
  data->unknown_44 = spec.turbo != 0 ? 1 : 0;
  data->unknown_48 = int32_t(uint32_t(spec.displacement));
  data->unknown_52 = TruncateToInt32(float(curve->most_power));
  data->unknown_56 = TruncateToInt32(float(curve->most_power_rpm));
  data->unknown_60 = float(curve->peak_torque) * float(*At<guest::f32_be>(kTorqueScale));
  data->unknown_64 = TruncateToInt32(float(curve->peak_rpm));
}

namespace {

// A garage car's record, as the stand copies it (memcpy, sub_8258CB90).
constexpr uint32_t kSavedCarBytes = 1880;

// GarageStage::ReloadModel (sub_8217D768) with the car's model block
// (CarModels::BlockOf, sub_82158AD0): 1 once the new model is in.
uint32_t ReloadStandModel(Guest& g, GarageStageHolder* holder, uint32_t car_id) {
  const uint32_t block = CarModelBlock(car_id);
  return GarageStageReloadModel(g, holder, block);
}

// The stand's car made for the rows' entry (a garage car copied for the
// garage tab), marked with `flag` (its +3888) and put on the stand
// (GarageStage::SetCar, sub_8217DC40) in `color` (-1 off the first tab).
// `garage_car` gives the garage car's address.
template <typename GarageCarOf>
void PutCarOnStand(Guest& g, PanelSet* set, GarageStageHolder* holder, Car* car, uint32_t car_id,
                   uint32_t flag, int32_t color, GarageCarOf garage_car) {
  race_setup::InitCar(g, car);  // Car::Init (sub_820CD378)
  uint32_t copied = 0;
  if (set->unknown_232 == 2) {
    renderer::Memcpy(g, AddressOf(car), uint32_t(Guest::Word(garage_car())), kSavedCarBytes);  // memcpy
    copied = 1;
  } else {
    race_setup::SetModel(g, car, car_id);  // Car::SetModel (sub_820CD648)
  }
  GarageStageSetPlates(holder, copied);
  car->unknown_3888 |= flag;
  RefreshCar(g, *car);  // Car::Refresh (sub_820C47A8)
  GarageStageSetCar(g, holder, AddressOf(car), set->unknown_232 != 0 ? -1 : color);
}

// A named animation of the stand's caption (+1956's group), finished then
// played again (-1: none).
void ReplayCaption(Guest& g, UiMovie* movie, const i32_be& named, uint32_t with_next) {
  if (named < 0) {
    return;
  }
  UiMovieFinishNamed(g, movie, named);
  UiMoviePlayNamed(g, movie, named, with_next, 0, 0, 0);
}

}  // namespace

// PanelSetBase::UpdateStand (sub_82249A58): once the car page opened (+20),
// the stand's model reloaded for the rows' car until it's in (+24), then the
// car put on the stand (the player's in a two-player game, where the other
// stands stop drawing until both inputs ran). Then the stands drawn, and the
// caption's animations (+1956's group: +1960 and +1964 in, +1968 out) by
// whether the stand shows a car. The cars are built on the original's
// 9,952-byte frame (+80 two players, +3984 one), as the stand copies them.
void PanelSetUpdateStand(Guest& g, PanelSet* set) {
  guest::StackFrame frame(g.ctx, 9952);
  GarageStageHolder* holder;
  if (*At<u32_be>(kTwoPlayers) != 0) {
    const bool first = set->player == 0;
    const uint32_t flag = first ? 1 : 128;
    const int32_t preset = first ? 56 : 57;
    holder = StandHolder(first ? 1 : 2);
    SetDrawWord(g, holder, 0);
    if (set->unknown_20 != 0) {
      if (set->unknown_24 == 0) {
        const int32_t place = set->first_row + set->row;
        const uint32_t car_id = *At<u32_be>(CurrentList(set)->entries[place] + kEntryCarId);
        const uint32_t loaded = ReloadStandModel(g, holder, car_id);
        set->unknown_24 = loaded;
        if (loaded == 1) {
          int32_t color = 0;
          if (set->page == kColorsPage) {
            color = MenuFirst(set->menu) + int32_t(set->menu.selection);
          }
          PutCarOnStand(g, set, holder, At<Car>(frame.Local(80)), car_id, flag, color, [&] {
            const uint32_t block = TwoPlayerBlock();  // SaveData::TwoPlayerBlock
            SaveData* save = At<SaveData>(block + uint32_t(set->player) * kTwoPlayerSaveSize);
            return &save->garage.CarAt(uint32_t(place));
          });
          SetDrawWord(g, holder, 0);
        }
        *At<u32_be>(kPairInput) = 0;
        SetDrawWord(g, StandHolder(1), 0);
        SetDrawWord(g, StandHolder(2), 0);
      } else if (*At<u32_be>(kPairInput) != 0) {
        holder->stage->reflection = 0;
        GarageStageCommand(g, holder, preset);
        SetDrawWord(g, holder, 1);
      }
    }
  } else {
    holder = StandHolder(0);
    SetDrawWord(g, holder, 0);
    if (set->unknown_20 != 0) {
      if (set->unknown_24 != 0) {
        SetDrawWord(g, holder, 1);
      } else {
        const int32_t place = set->first_row + set->row;
        const uint32_t car_id = *At<u32_be>(CurrentList(set)->entries[place] + kEntryCarId);
        const uint32_t loaded = ReloadStandModel(g, holder, car_id);
        set->unknown_24 = loaded;
        if (loaded == 1) {
          const int32_t color = int32_t(set->unknown_248 + set->unknown_244);
          PutCarOnStand(g, set, holder, At<Car>(frame.Local(3984)), car_id, 1, color, [&] {
            SaveData* save = At<SaveData>(PanelSetSaveData(g, set));
            // The garage's car at `place` (copied through the frame's +7888).
            game::GarageScreenCopyGarageCar(g, At<SavedCar>(frame.Local(7888)), &save->garage, place);
            return frame.Local(7888);
          });
        }
      }
    }
  }
  if (*At<u32_be>(kTwoPlayers) == 0 || (*At<u32_be>(kPairInput) != 0 && set->player == 1)) {
    GarageStagesDrawAll(g);
  }
  if (set->unknown_1956[0] == 0) {
    return;
  }
  UiMovie* movie = GroupMovie(g, uint32_t(set->unknown_1956[0]));
  if (set->unknown_20 != 0 && GarageStageIsBusy(g, holder) != 0) {
    if (set->unknown_28 == 0) {
      ReplayCaption(g, movie, set->unknown_1956[1], 0);
      if (set->unknown_1956[2] >= 0) {
        ReplayCaption(g, movie, set->unknown_1956[2], 1);
        UiMovieMoveNamedAnimation(movie, set->unknown_1956[2], true);  // UiMovie::LoopNamed
      }
      set->unknown_28 = 1;
    }
  } else if (set->unknown_28 != 0) {
    ReplayCaption(g, movie, set->unknown_1956[3], 0);
    set->unknown_28 = 0;
  }
}

}  // namespace game

#define SBX_CAR_LIST_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();            \
  guest::Guest g(ctx, base);

namespace {
using guest::At;
using namespace game;
}  // namespace

extern "C" GUEST_FUNC(sub_8224C8F8) {
  SBX_CAR_LIST_FALLBACK(sub_8224C8F8)
  PanelGroupSetCaption(g, At<PanelGroup>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8224AA60) {
  SBX_CAR_LIST_FALLBACK(sub_8224AA60)
  PanelFinishAll(g, At<NodeBase>(ctx.r3.u32)->unknown_4);
}

extern "C" GUEST_FUNC(sub_8224AA88) {
  SBX_CAR_LIST_FALLBACK(sub_8224AA88)
  ColorPanelShow(g, At<PanelD>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224AB08) {
  SBX_CAR_LIST_FALLBACK(sub_8224AB08)
  ColorPanelHide(g, At<PanelD>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_8224AB90) {
  SBX_CAR_LIST_FALLBACK(sub_8224AB90)
  ColorPanelSelect(g, At<PanelD>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_8224AC68) {
  SBX_CAR_LIST_FALLBACK(sub_8224AC68)
  ctx.r3.u64 = ColorPanelIsShown(g, At<PanelD>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224ACA8) {
  SBX_CAR_LIST_FALLBACK(sub_8224ACA8)
  ctx.r3.u64 = ColorPanelIsHidden(g, At<PanelD>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224AD00) {
  SBX_CAR_LIST_FALLBACK(sub_8224AD00)
  ctx.r3.u64 = ColorPanelIsIdle(g, At<PanelD>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224AD48) {
  SBX_CAR_LIST_FALLBACK(sub_8224AD48)
  ColorPanelSetArrows(g, At<PanelD>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_8224ADD0) {
  SBX_CAR_LIST_FALLBACK(sub_8224ADD0)
  ColorPanelShowSwatches(g, At<PanelD>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_8224AE58) {
  SBX_CAR_LIST_FALLBACK(sub_8224AE58)
  ColorPanelPlaceCursor(g, At<PanelD>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_8224AED0) {
  SBX_CAR_LIST_FALLBACK(sub_8224AED0)
  ColorPanelSetCount(g, At<PanelD>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_8224AF18) {
  SBX_CAR_LIST_FALLBACK(sub_8224AF18)
  ColorPanelSetSwatch(g, At<PanelD>(ctx.r3.u32), ctx.r4.s32, At<i32_be>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_8224AF90) {
  SBX_CAR_LIST_FALLBACK(sub_8224AF90)
  ColorPanelSetSwatches(g, At<PanelD>(ctx.r3.u32), At<SwatchList>(ctx.r4.u32), ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_8224AFF8) {
  SBX_CAR_LIST_FALLBACK(sub_8224AFF8)
  ColorPanelMove(g, At<PanelD>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.s32, ctx.r7.s32,
                 ctx.r8.s32, ctx.r9.s32, At<SwatchList>(ctx.r10.u32));
}

extern "C" GUEST_FUNC(sub_8224C590) {
  SBX_CAR_LIST_FALLBACK(sub_8224C590)
  ConstructConfirmPanel(At<ConfirmPanel>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224C5D0) {
  SBX_CAR_LIST_FALLBACK(sub_8224C5D0)
  ConfirmPanelPlay(g, At<ConfirmPanel>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                   ctx.r8.u32);
}

extern "C" GUEST_FUNC(sub_8224C630) {
  SBX_CAR_LIST_FALLBACK(sub_8224C630)
  ConfirmPanelPlayLooped(g, At<ConfirmPanel>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32, ctx.r6.u32,
                         ctx.r7.u32, ctx.r8.u32);
}

extern "C" GUEST_FUNC(sub_8224C6A0) {
  SBX_CAR_LIST_FALLBACK(sub_8224C6A0)
  ConfirmPanelShowNode(g, At<ConfirmPanel>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8224C718) {
  SBX_CAR_LIST_FALLBACK(sub_8224C718)
  ConfirmPanelShow(g, At<ConfirmPanel>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_8224C788) {
  SBX_CAR_LIST_FALLBACK(sub_8224C788)
  ConfirmPanelLoop(g, At<ConfirmPanel>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224C7A0) {
  SBX_CAR_LIST_FALLBACK(sub_8224C7A0)
  ConfirmPanelHide(g, At<ConfirmPanel>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224C808) {
  SBX_CAR_LIST_FALLBACK(sub_8224C808)
  ctx.r3.u64 = ConfirmPanelIsShown(g, At<ConfirmPanel>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224C848) {
  SBX_CAR_LIST_FALLBACK(sub_8224C848)
  ctx.r3.u64 = ConfirmPanelIsHidden(g, At<ConfirmPanel>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224B258) {
  SBX_CAR_LIST_FALLBACK(sub_8224B258)
  DestructCarPanelBase(At<PanelC>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224C548) {
  SBX_CAR_LIST_FALLBACK(sub_8224C548)
  const uint32_t panel = ctx.r3.u32;
  DeleteCarPanelBase(g, At<PanelC>(panel), ctx.r4.u32);
  ctx.r3.u64 = panel;
}

extern "C" GUEST_FUNC(sub_8223F500) {
  SBX_CAR_LIST_FALLBACK(sub_8223F500)
  const uint32_t panel = ctx.r3.u32;
  DeletePanel7C(g, At<PanelC>(panel), ctx.r4.u32);
  ctx.r3.u64 = panel;
}

extern "C" GUEST_FUNC(sub_8222FA00) {
  SBX_CAR_LIST_FALLBACK(sub_8222FA00)
  const uint32_t panel = ctx.r3.u32;
  DeletePanelGroupBase(g, At<NodeBase>(panel), ctx.r4.u32);
  ctx.r3.u64 = panel;
}

extern "C" GUEST_FUNC(sub_8224B268) {
  SBX_CAR_LIST_FALLBACK(sub_8224B268)
  CarPanelSetTexts(g, At<PanelC>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224B2D8) {
  SBX_CAR_LIST_FALLBACK(sub_8224B2D8)
  const int32_t pictures[4] = {ctx.r4.s32, ctx.r5.s32, ctx.r6.s32, ctx.r7.s32};
  CarPanelSetButtons(g, At<PanelC>(ctx.r3.u32), pictures);
}

extern "C" GUEST_FUNC(sub_8224B418) {
  SBX_CAR_LIST_FALLBACK(sub_8224B418)
  CarPanelPlaceCursor(g, At<PanelC>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_8224B498) {
  SBX_CAR_LIST_FALLBACK(sub_8224B498)
  CarPanelShow(g, At<PanelC>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224B618) {
  SBX_CAR_LIST_FALLBACK(sub_8224B618)
  CarPanelShowAgain(g, At<PanelC>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224B6C8) {
  SBX_CAR_LIST_FALLBACK(sub_8224B6C8)
  CarPanelHide(g, At<PanelC>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224B768) {
  SBX_CAR_LIST_FALLBACK(sub_8224B768)
  CarPanelSelect(g, At<PanelC>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8224B870) {
  SBX_CAR_LIST_FALLBACK(sub_8224B870)
  CarPanelMove(g, At<PanelC>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.s32);
}

extern "C" GUEST_FUNC(sub_8224BAC8) {
  SBX_CAR_LIST_FALLBACK(sub_8224BAC8)
  CarPanelPick(g, At<PanelC>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_8224B950) {
  SBX_CAR_LIST_FALLBACK(sub_8224B950)
  CarPanelSetName(g, At<PanelC>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8224B9A8) {
  SBX_CAR_LIST_FALLBACK(sub_8224B9A8)
  CarPanelStopArrows(g, At<PanelC>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224BA08) {
  SBX_CAR_LIST_FALLBACK(sub_8224BA08)
  CarPanelPlayStats(g, At<PanelC>(ctx.r3.u32), false);
}

extern "C" GUEST_FUNC(sub_8224BA68) {
  SBX_CAR_LIST_FALLBACK(sub_8224BA68)
  CarPanelPlayStats(g, At<PanelC>(ctx.r3.u32), true);
}

extern "C" GUEST_FUNC(sub_8224BB80) {
  SBX_CAR_LIST_FALLBACK(sub_8224BB80)
  ctx.r3.u64 = CarPanelIsShown(g, At<PanelC>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224BC20) {
  SBX_CAR_LIST_FALLBACK(sub_8224BC20)
  ctx.r3.u64 = CarPanelIsHidden(g, At<PanelC>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224BBE0) {
  SBX_CAR_LIST_FALLBACK(sub_8224BBE0)
  ctx.r3.u64 = CarPanelIsDone(g, At<PanelC>(ctx.r3.u32), kCarShowAgain);
}

extern "C" GUEST_FUNC(sub_8224BC80) {
  SBX_CAR_LIST_FALLBACK(sub_8224BC80)
  ctx.r3.u64 = CarPanelIsDone(g, At<PanelC>(ctx.r3.u32), kCarStatsIn);
}

extern "C" GUEST_FUNC(sub_8224BCC0) {
  SBX_CAR_LIST_FALLBACK(sub_8224BCC0)
  ctx.r3.u64 = CarPanelIsDone(g, At<PanelC>(ctx.r3.u32), kCarStatsOut);
}

extern "C" GUEST_FUNC(sub_8224C1C8) {
  SBX_CAR_LIST_FALLBACK(sub_8224C1C8)
  CarPanelSetPrice(g, At<PanelC>(ctx.r3.u32), ctx.r4.u32);  // Its callers pass a 32-bit word.
}

extern "C" GUEST_FUNC(sub_8224C258) {
  SBX_CAR_LIST_FALLBACK(sub_8224C258)
  CarPanelBaseSetCarName(g, At<PanelC>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_8223F380) {
  SBX_CAR_LIST_FALLBACK(sub_8223F380)
  Panel7CSetCarName(g, At<PanelC>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_8222F850) {
  SBX_CAR_LIST_FALLBACK(sub_8222F850)
  CarPanelShowArrowsNode(g, At<PanelC>(ctx.r3.u32), ctx.r4.u32, 2);
}

extern "C" GUEST_FUNC(sub_8223F400) {
  SBX_CAR_LIST_FALLBACK(sub_8223F400)
  CarPanelShowArrowsNode(g, At<PanelC>(ctx.r3.u32), ctx.r4.u32, 8);
}

extern "C" GUEST_FUNC(sub_8224BD00) {
  SBX_CAR_LIST_FALLBACK(sub_8224BD00)
  CarPanelSetStats(g, At<PanelC>(ctx.r3.u32), At<CarStats>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8224BEC0) {
  SBX_CAR_LIST_FALLBACK(sub_8224BEC0)
  Panel6CSetStats(g, At<PanelC>(ctx.r3.u32), At<CarStats>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8224C9F8) {
  SBX_CAR_LIST_FALLBACK(sub_8224C9F8)
  RowPanelSetRow(g, At<PanelE>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_8224CB38) {
  SBX_CAR_LIST_FALLBACK(sub_8224CB38)
  RowPanelShowFirst(g, At<PanelE>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224CBB8) {
  SBX_CAR_LIST_FALLBACK(sub_8224CBB8)
  RowPanelShow(g, At<PanelE>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224CD20) {
  SBX_CAR_LIST_FALLBACK(sub_8224CD20)
  RowPanelSelect(g, At<PanelE>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224CEA8) {
  SBX_CAR_LIST_FALLBACK(sub_8224CEA8)
  RowPanelHide(g, At<PanelE>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224CF38) {
  SBX_CAR_LIST_FALLBACK(sub_8224CF38)
  RowPanelUnhighlight(g, At<PanelE>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224CFC8) {
  SBX_CAR_LIST_FALLBACK(sub_8224CFC8)
  ctx.r3.u64 = RowPanelIsShown(g, At<PanelE>(ctx.r3.u32));
}

// PowerGraph::SetCar: r3 the car record, r4 the kind.
extern "C" GUEST_FUNC(sub_8224DE58) {
  SBX_CAR_LIST_FALLBACK(sub_8224DE58)
  PowerGraphSetCar(g, ctx.r3.u32, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8224D020) {
  SBX_CAR_LIST_FALLBACK(sub_8224D020)
  ctx.r3.u64 = RowPanelIsHidden(g, At<PanelE>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224D060) {
  SBX_CAR_LIST_FALLBACK(sub_8224D060)
  RowPanelSetArrows(g, At<PanelE>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_8224D138) {
  SBX_CAR_LIST_FALLBACK(sub_8224D138)
  RowPanelFill(g, At<PanelE>(ctx.r3.u32), At<CarEntryList>(ctx.r4.u32), ctx.r5.s32, ctx.r6.s32);
}

extern "C" GUEST_FUNC(sub_8224D268) {
  SBX_CAR_LIST_FALLBACK(sub_8224D268)
  RowPanelRefresh(g, At<PanelE>(ctx.r3.u32), At<CarEntryList>(ctx.r4.u32), ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_8224D2D8) {
  SBX_CAR_LIST_FALLBACK(sub_8224D2D8)
  RowPanelMove(g, At<PanelE>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.s32, ctx.r7.s32,
               At<CarEntryList>(ctx.r9.u32));
}

extern "C" GUEST_FUNC(sub_8224D4F0) {
  SBX_CAR_LIST_FALLBACK(sub_8224D4F0)
  TabPanelSelect(g, At<PanelF>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224D6B0) {
  SBX_CAR_LIST_FALLBACK(sub_8224D6B0)
  ctx.r3.u64 = TabPanelIsShown(g, At<PanelF>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224D6F0) {
  SBX_CAR_LIST_FALLBACK(sub_8224D6F0)
  TabPanelSetCursorY(g, At<PanelF>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_8224D760) {
  SBX_CAR_LIST_FALLBACK(sub_8224D760)
  TabPanelSetButtons(g, At<PanelF>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224D820) {
  SBX_CAR_LIST_FALLBACK(sub_8224D820)
  TabPanelShow(g, At<PanelF>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224D958) {
  SBX_CAR_LIST_FALLBACK(sub_8224D958)
  TabPanelMove(g, At<PanelF>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32, ctx.r6.s32);
}

extern "C" GUEST_FUNC(sub_8224DB98) {
  SBX_CAR_LIST_FALLBACK(sub_8224DB98)
  TabPanelSetTab(g, At<PanelF>(ctx.r3.u32), ctx.r4.s32);
}

// The steps: r3 the set, r4 its first-pass word; r3 done.
extern "C" GUEST_FUNC(sub_82248100) {
  SBX_CAR_LIST_FALLBACK(sub_82248100)
  ctx.r3.u64 = PanelSetOpenTabs(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82248230) {
  SBX_CAR_LIST_FALLBACK(sub_82248230)
  ctx.r3.u64 = PanelSetSelectTab(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82246AB8) {
  SBX_CAR_LIST_FALLBACK(sub_82246AB8)
  ctx.r3.u64 = PanelSetMoveTab(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_822482A8) {
  SBX_CAR_LIST_FALLBACK(sub_822482A8)
  ctx.r3.u64 = PanelSetLeaveTabs(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82248AC0) {
  SBX_CAR_LIST_FALLBACK(sub_82248AC0)
  ctx.r3.u64 = PanelSetOpenRows(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82248B80) {
  SBX_CAR_LIST_FALLBACK(sub_82248B80)
  ctx.r3.u64 = PanelSetOpenFirstRows(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82246B28) {
  SBX_CAR_LIST_FALLBACK(sub_82246B28)
  ctx.r3.u64 = PanelSetSelectRow(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82246B98) {
  SBX_CAR_LIST_FALLBACK(sub_82246B98)
  ctx.r3.u64 = PanelSetHideRows(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82246C50) {
  SBX_CAR_LIST_FALLBACK(sub_82246C50)
  ctx.r3.u64 = PanelSetMoveRow(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82248370) {
  SBX_CAR_LIST_FALLBACK(sub_82248370)
  ctx.r3.u64 = PanelSetSelectAction(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82246CE0) {
  SBX_CAR_LIST_FALLBACK(sub_82246CE0)
  ctx.r3.u64 = PanelSetMoveAction(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_822483E0) {
  SBX_CAR_LIST_FALLBACK(sub_822483E0)
  ctx.r3.u64 = PanelSetNameCar(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82248C10) {
  SBX_CAR_LIST_FALLBACK(sub_82248C10)
  ctx.r3.u64 = PanelSetHideCar(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82249EA0) {
  SBX_CAR_LIST_FALLBACK(sub_82249EA0)
  ctx.r3.u64 = PanelSetOpenColors(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82246E10) {
  SBX_CAR_LIST_FALLBACK(sub_82246E10)
  ctx.r3.u64 = PanelSetSelectColor(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82246E80) {
  SBX_CAR_LIST_FALLBACK(sub_82246E80)
  ctx.r3.u64 = PanelSetMoveColor(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82246F90) {
  SBX_CAR_LIST_FALLBACK(sub_82246F90)
  ctx.r3.u64 = PanelSetShowConfirm(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82247010) {
  SBX_CAR_LIST_FALLBACK(sub_82247010)
  ctx.r3.u64 = PanelSetLoopConfirm(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82247060) {
  SBX_CAR_LIST_FALLBACK(sub_82247060)
  ctx.r3.u64 = PanelSetHideConfirm(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82249F28) {
  SBX_CAR_LIST_FALLBACK(sub_82249F28)
  ctx.r3.u64 = PanelSetToColors(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82248470) {
  SBX_CAR_LIST_FALLBACK(sub_82248470)
  ctx.r3.u64 = PanelSetFadeOut(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82246D50) {
  SBX_CAR_LIST_FALLBACK(sub_82246D50)
  ctx.r3.u64 = PanelSetPlayStats(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32), false);
}

extern "C" GUEST_FUNC(sub_82246DB0) {
  SBX_CAR_LIST_FALLBACK(sub_82246DB0)
  ctx.r3.u64 = PanelSetPlayStats(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32), true);
}

extern "C" GUEST_FUNC(sub_822470C8) {
  SBX_CAR_LIST_FALLBACK(sub_822470C8)
  ctx.r3.u64 = PanelSetStep24(At<u32_be>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82247220) {
  SBX_CAR_LIST_FALLBACK(sub_82247220)
  ctx.r3.u64 = PanelSetSaveData(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82247110) {
  SBX_CAR_LIST_FALLBACK(sub_82247110)
  PanelSetToTabs(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822471C8) {
  SBX_CAR_LIST_FALLBACK(sub_822471C8)
  PanelSetSetKind(At<PanelSet>(ctx.r3.u32), ctx.r4.s32);
}

// PanelSet::SetKind (sub_82249150): the base's.
extern "C" GUEST_FUNC(sub_82249150) {
  SBX_CAR_LIST_FALLBACK(sub_82249150)
  PanelSetSetKind(&At<SinglePanelSet>(ctx.r3.u32)->base, ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_82247280) {
  SBX_CAR_LIST_FALLBACK(sub_82247280)
  SinglePanelSetReset(At<SinglePanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822472E8) {
  SBX_CAR_LIST_FALLBACK(sub_822472E8)
  SinglePanelSetOpen(g, At<SinglePanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82247400) {
  SBX_CAR_LIST_FALLBACK(sub_82247400)
  ctx.r3.u64 = PanelSetPicked(&At<SinglePanelSet>(ctx.r3.u32)->base);
}

extern "C" GUEST_FUNC(sub_82247428) {
  SBX_CAR_LIST_FALLBACK(sub_82247428)
  ctx.r3.u64 = PanelSetWentBack(&At<SinglePanelSet>(ctx.r3.u32)->base);
}

extern "C" GUEST_FUNC(sub_82247450) {
  SBX_CAR_LIST_FALLBACK(sub_82247450)
  ctx.r3.u64 = PanelSetWantsPowerGraph(&At<SinglePanelSet>(ctx.r3.u32)->base);
}

extern "C" GUEST_FUNC(sub_82246A18) {
  SBX_CAR_LIST_FALLBACK(sub_82246A18)
  PanelSetConfirmPage(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82246AA8) {
  SBX_CAR_LIST_FALLBACK(sub_82246AA8)
  PanelSetPickedPage(At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82247EF8) {
  SBX_CAR_LIST_FALLBACK(sub_82247EF8)
  PanelSetBackFromGraph(At<PanelSet>(ctx.r3.u32), false);
}

extern "C" GUEST_FUNC(sub_82247F88) {
  SBX_CAR_LIST_FALLBACK(sub_82247F88)
  PanelSetBackFromGraph(At<PanelSet>(ctx.r3.u32), true);
}

// PanelSet's setters and getter (sub_82249120 to sub_82249140): on the base.
extern "C" GUEST_FUNC(sub_82249120) {
  SBX_CAR_LIST_FALLBACK(sub_82249120)
  At<SinglePanelSet>(ctx.r3.u32)->base.open_kind = ctx.r4.s32;
}

extern "C" GUEST_FUNC(sub_82249128) {
  SBX_CAR_LIST_FALLBACK(sub_82249128)
  ctx.r3.u64 = uint32_t(int32_t(At<SinglePanelSet>(ctx.r3.u32)->base.open_kind));
}

extern "C" GUEST_FUNC(sub_82249130) {
  SBX_CAR_LIST_FALLBACK(sub_82249130)
  At<SinglePanelSet>(ctx.r3.u32)->base.previous_tab = ctx.r4.s32;
}

extern "C" GUEST_FUNC(sub_82249138) {
  SBX_CAR_LIST_FALLBACK(sub_82249138)
  At<SinglePanelSet>(ctx.r3.u32)->base.previous_entry = ctx.r4.s32;
}

extern "C" GUEST_FUNC(sub_82249140) {
  SBX_CAR_LIST_FALLBACK(sub_82249140)
  At<SinglePanelSet>(ctx.r3.u32)->base.previous_color = ctx.r4.s32;
}

extern "C" GUEST_FUNC(sub_822486E0) {
  SBX_CAR_LIST_FALLBACK(sub_822486E0)
  const uint32_t set = ctx.r3.u32;
  At<NodeBase>(set)->vtable = kPanelSetInterfaceVtable;
  DeleteIfFlagged(g, At<NodeBase>(set), ctx.r4.u32);
  ctx.r3.u64 = set;
}

extern "C" GUEST_FUNC(sub_822488A8) {
  SBX_CAR_LIST_FALLBACK(sub_822488A8)
  DestructPanelSet(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82249158) {
  SBX_CAR_LIST_FALLBACK(sub_82249158)
  DestructSinglePanelSet(g, At<SinglePanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82249280) {
  SBX_CAR_LIST_FALLBACK(sub_82249280)
  DestructPanelSetPair(g, At<PanelSetPair>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822492D8) {
  SBX_CAR_LIST_FALLBACK(sub_822492D8)
  const uint32_t set = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestructPanelSet(g, At<PanelSet>(set));
  DeleteIfFlagged(g, At<PanelSet>(set), flags);
  ctx.r3.u64 = set;
}

extern "C" GUEST_FUNC(sub_8224A428) {
  SBX_CAR_LIST_FALLBACK(sub_8224A428)
  const uint32_t set = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestructSinglePanelSet(g, At<SinglePanelSet>(set));
  DeleteIfFlagged(g, At<SinglePanelSet>(set), flags);
  ctx.r3.u64 = set;
}

extern "C" GUEST_FUNC(sub_8224A480) {
  SBX_CAR_LIST_FALLBACK(sub_8224A480)
  const uint32_t pair = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestructPanelSetPair(g, At<PanelSetPair>(pair));
  DeleteIfFlagged(g, At<PanelSetPair>(pair), flags);
  ctx.r3.u64 = pair;
}

extern "C" GUEST_FUNC(sub_82247718) {
  SBX_CAR_LIST_FALLBACK(sub_82247718)
  ctx.r3.u64 = PanelSetPairPicked(At<PanelSetPair>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224A4D0) {
  SBX_CAR_LIST_FALLBACK(sub_8224A4D0)
  PanelSetPairHandleInput(g, At<PanelSetPair>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224A530) {
  SBX_CAR_LIST_FALLBACK(sub_8224A530)
  PanelSetPair* pair = At<PanelSetPair>(ctx.r3.u32);
  PanelSetBuild(g, &pair->bases[0]);
  PanelSetBuild(g, &pair->bases[1]);
}

extern "C" GUEST_FUNC(sub_8224A970) {
  SBX_CAR_LIST_FALLBACK(sub_8224A970)
  PanelSetPair* pair = At<PanelSetPair>(ctx.r3.u32);
  PanelSetUpdate(g, &pair->bases[0]);
  PanelSetUpdate(g, &pair->bases[1]);
}

// The one-player set's slots on its base (sub_822492D0 Free, sub_8224A528
// Build, sub_8224A968 Update, sub_8224A478 HandleInput).
extern "C" GUEST_FUNC(sub_822492D0) {
  SBX_CAR_LIST_FALLBACK(sub_822492D0)
  PanelSetFree(g, &At<SinglePanelSet>(ctx.r3.u32)->base);
}

extern "C" GUEST_FUNC(sub_8224A528) {
  SBX_CAR_LIST_FALLBACK(sub_8224A528)
  PanelSetBuild(g, &At<SinglePanelSet>(ctx.r3.u32)->base);
}

extern "C" GUEST_FUNC(sub_8224A968) {
  SBX_CAR_LIST_FALLBACK(sub_8224A968)
  PanelSetUpdate(g, &At<SinglePanelSet>(ctx.r3.u32)->base);
}

extern "C" GUEST_FUNC(sub_8224A478) {
  SBX_CAR_LIST_FALLBACK(sub_8224A478)
  PanelSetHandleInput(g, &At<SinglePanelSet>(ctx.r3.u32)->base);
}

extern "C" GUEST_FUNC(sub_82249980) {
  SBX_CAR_LIST_FALLBACK(sub_82249980)
  PanelSetHandleInputNative(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224A750) {
  SBX_CAR_LIST_FALLBACK(sub_8224A750)
  PanelSetUpdateNative(g, At<PanelSet>(ctx.r3.u32));
  ctx.r3.u64 = 1;
}

extern "C" GUEST_FUNC(sub_8224A578) {
  SBX_CAR_LIST_FALLBACK(sub_8224A578)
  ctx.r3.u64 = PanelSetOpenCar(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8224A650) {
  SBX_CAR_LIST_FALLBACK(sub_8224A650)
  ctx.r3.u64 = PanelSetReopenCar(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8224A6C8) {
  SBX_CAR_LIST_FALLBACK(sub_8224A6C8)
  ctx.r3.u64 = PanelSetCloseColors(g, At<PanelSet>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82249FB0) {
  SBX_CAR_LIST_FALLBACK(sub_82249FB0)
  PanelSetSetUpCarPage(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224C300) {
  SBX_CAR_LIST_FALLBACK(sub_8224C300)
  CarPanelShowStats(g, At<PanelC>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8224C8E8) {
  SBX_CAR_LIST_FALLBACK(sub_8224C8E8)
  DestructPanelGroupBase(g, At<NodeBase>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82248508) {
  SBX_CAR_LIST_FALLBACK(sub_82248508)
  PanelSetSetUpRows(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82248020) {
  SBX_CAR_LIST_FALLBACK(sub_82248020)
  PanelSetShowStandCar(g, At<PanelSet>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_82247478) {
  SBX_CAR_LIST_FALLBACK(sub_82247478)
  PanelSetPairReset(At<PanelSetPair>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822475A8) {
  SBX_CAR_LIST_FALLBACK(sub_822475A8)
  PanelSetPairOpen(g, At<PanelSetPair>(ctx.r3.u32));
}

// r4 to r10 and the first stack argument: the panels, player 0's and 1's in
// turn (tabs, rows, colors, car); then the stack's confirmations and word.
extern "C" GUEST_FUNC(sub_822491A0) {
  SBX_CAR_LIST_FALLBACK(sub_822491A0)
  const uint32_t pair = ctx.r3.u32;
  const u32_be* stack = At<u32_be>(ctx.r1.u32 + 84);  // 8-byte slots
  const PairPanels panels[2] = {
      {ctx.r4.u32, ctx.r6.u32, ctx.r8.u32, ctx.r10.u32, stack[2]},
      {ctx.r5.u32, ctx.r7.u32, ctx.r9.u32, stack[0], stack[4]},
  };
  ConstructPanelSetPair(g, At<PanelSetPair>(pair), panels, stack[6]);
  ctx.r3.u64 = pair;
}

extern "C" GUEST_FUNC(sub_82248F80) {
  SBX_CAR_LIST_FALLBACK(sub_82248F80)
  PanelSetFreeNative(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8217E6C8) {
  SBX_CAR_LIST_FALLBACK(sub_8217E6C8)
  GarageStagesDrawAll(g);
}

extern "C" GUEST_FUNC(sub_8224DD38) {
  SBX_CAR_LIST_FALLBACK(sub_8224DD38)
  PowerGraphSetEntry(ctx.r3.u32, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82247A48) {
  SBX_CAR_LIST_FALLBACK(sub_82247A48)
  PanelSetTabsPage(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82247D08) {
  SBX_CAR_LIST_FALLBACK(sub_82247D08)
  PanelSetRowsPage(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82249328) {
  SBX_CAR_LIST_FALLBACK(sub_82249328)
  PanelSetCarPage(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822488F0) {
  SBX_CAR_LIST_FALLBACK(sub_822488F0)
  PanelSetColorsPage(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82249810) {
  SBX_CAR_LIST_FALLBACK(sub_82249810)
  PanelSetPowerGraphPage(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82248C90) {
  SBX_CAR_LIST_FALLBACK(sub_82248C90)
  PanelSetSetUpColors(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82249A58) {
  SBX_CAR_LIST_FALLBACK(sub_82249A58)
  PanelSetUpdateStand(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224A0E8) {
  SBX_CAR_LIST_FALLBACK(sub_8224A0E8)
  PanelSetBuild(g, At<PanelSet>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8224C3F0) {
  SBX_CAR_LIST_FALLBACK(sub_8224C3F0)
  CarPanelShowCarStats(g, At<PanelC>(ctx.r3.u32), At<SavedCar>(ctx.r4.u32));
}
