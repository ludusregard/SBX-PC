// The rival list (the build screen, UI movie 6, TXR_MenuRivalList): the
// groups of rival builds filtered by a category, a group's builds, one build
// on the stand and its details. Its transitions run from
// the table in car_makers.cpp's RivalListUpdate, each called with its started
// word. Everything is read from guest memory on every call.

#include "game/rival_list.h"
#include "game/car_registry.h"
#include "game/c_runtime.h"

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/garage_stage.h"
#include "game/mode_tick.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/strings.h"
#include "game/type2_screens.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_text.h"

#include <climits>
#include <cmath>


namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::StackFrame;
using guest::u16_be;


// [each] the object.
constexpr uint32_t kRivalPages = 0x826C7EE4;
constexpr uint32_t kRivalMenu = 0x826C7EE8;   // The level's list.
constexpr uint32_t kRivalMenu2 = 0x826C7EEC;  // The groups, stepped from levels 1 and 2.
constexpr uint32_t kRivalScreen = 0x826C7EF0;
constexpr uint32_t kRivalMovie = 6;

// Read-only constants.
constexpr uint32_t kFadeOutPasses = 0x82001BE8;  // A word.
constexpr uint32_t kOne = 0x82000A20;
constexpr uint32_t kZero = 0x82000A24;
constexpr uint32_t kAmbientLevel = 0x820029F4;  // 0.08
constexpr uint32_t kTickerSpeed = 0x820021B8;   // 4.0
constexpr uint32_t kTen = 0x82001FB0;
// The stand's light colors (writable).
constexpr uint32_t kGarageLightTable = 0x826258B0;

constexpr uint32_t kTickerDelay = 45;
constexpr uint32_t kNoText = 536;    // A dash.
constexpr uint32_t kNoValue = 534;
constexpr int32_t kGroupRows = 11;
constexpr int32_t kEntryRows = 6;

RivalListScreen* Screen() { return At<RivalListScreen>(*At<u32_be>(kRivalScreen)); }
MenuList* List() { return At<MenuList>(*At<u32_be>(kRivalMenu)); }
MenuList* List2() { return At<MenuList>(*At<u32_be>(kRivalMenu2)); }
ScreenPages* Pages() { return At<ScreenPages>(*At<u32_be>(kRivalPages)); }
UiMovie* Movie() { return FindMovie(kRivalMovie); }

// MenuList's +4 and +8: the first entry shown, and the one before the last
// move; +28 the last left or right step (-1 or 1).
uint32_t Scroll(const MenuList* list) { return list->unknown_4[0]; }
uint32_t PreviousScroll(const MenuList* list) { return list->unknown_4[1]; }
int32_t SideStep(const MenuList* list) { return int32_t(uint32_t(list->unknown_24[1])); }
uint32_t Selection(const MenuList* list) { return list->selection; }

// MenuList::SetSelection (sub_822099C8)
void SetSelection(MenuList* list, uint32_t selection) {
  const uint32_t old = list->selection;
  list->selection = selection;
  list->previous_selection = old;
}

GarageStageHolder* StandHolder() {
  return At<StandScreens>(*At<u32_be>(kStandScreens))->holder.get();
}

RivalListGroup* ShownGroup(uint32_t position) {
  return At<RivalListGroup>(*Element<u32_be>(AddressOf(Screen()->shown_groups), position));
}
RivalListEntry* ShownEntry(uint32_t position) {
  return At<RivalListEntry>(*Screen()->shown_entries.ItemAtPosition(position));
}
// The shown entries' count, read as the halfword it is.
int32_t ShownEntryCount() { return int16_t(Screen()->shown_entries.count); }

MovieGroup* FindGroup(UiMovie* movie, int32_t scene, int32_t index) {
  return reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, scene, index));
}
MovieNode* ChildNode(MovieGroup* group, uint32_t index) { return Child(group, index); }
MovieGroup* ChildGroup(MovieGroup* group, uint32_t index) {
  return reinterpret_cast<MovieGroup*>(Child(group, index));
}
MoviePicture* ChildPicture(MovieGroup* group, uint32_t index) {
  return reinterpret_cast<MoviePicture*>(Child(group, index));
}
MoviePicture* FindPicture(UiMovie* movie, int32_t scene, int32_t index) {
  return reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, scene, index));
}

void Show(MovieNode* node, bool shown) { node->visible = shown ? 1 : 0; }

// A named animation started and moved to the looping list.
void PlayLooped(Guest& g, UiMovie* movie, int32_t named) {
  PlayNamed(g, movie, named);
  LoopNamed(movie, named);
}

// UiMovie::SetText (sub_8211C3C8) with no arguments of its own: the words
// after the string are left as they are, as the originals leave them.
void SetText(Guest& g, UiMovie* movie, int32_t scene, uint32_t child, uint32_t string) {
  UiMovieSetText(g, movie, scene, child, string);
}
// UiMovie::SetNodeText (sub_8211C9B0), the same.
void SetNodeText(Guest& g, UiMovie* movie, MovieNode* node, uint32_t string) {
  UiMovieSetNodeText(g, movie, node, string);
}
// UiMovie::ClearText (sub_8211C640)
void ClearText(Guest& g, UiMovie* movie, int32_t scene, uint32_t child) {
  UiMovieClearText(g, movie, scene, child);
}

MovieTextNode* TextChild(UiMovie* movie, int32_t scene, uint32_t child) {
  MovieGroup* parent = movie->live;
  if (scene != -1) {
    parent = ChildGroup(parent, uint32_t(scene));
  }
  return reinterpret_cast<MovieTextNode*>(Child(parent, child));
}

// Puts the record back in the movie's text map under the node's id (read
// again: GetText may have just given it one).
void MapText(UiMovie* movie, const MovieTextNode* node, MovieTextRecord* record) {
  SetText(&movie->text_map, int32_t(uint32_t(node->text_id)), record);
}

}  // namespace

// ---- Text helpers

uint32_t CountLines(const u16_be* text) {
  constexpr uint16_t kEnd = 0xFFD1;
  uint32_t lines = 1;
  for (; *text != 0; text++) {
    if (*text == kEnd) {
      return lines;
    }
    if (*text == '\n') {
      lines = (lines + 1) & 0xFFFF;
    }
  }
  return lines;
}

void UiMovieSetFirstLine(Guest& g, UiMovie* movie, int32_t scene, uint32_t child, uint32_t line) {
  MovieTextNode* node = TextChild(movie, scene, child);
  UiMovieRequireTextNode(node);
  MovieTextRecord* record = GetText(g, movie, &node->text_id);
  record->first_line = line;
  MapText(movie, node, record);
}

uint32_t UiMovieFirstLine(Guest& g, UiMovie* movie, int32_t scene, uint32_t child) {
  MovieTextNode* node = TextChild(movie, scene, child);
  UiMovieRequireTextNode(node);
  return GetText(g, movie, &node->text_id)->first_line;
}

// The page is copied to a buffer on this frame.
uint32_t UiMovieLineCount(Guest& g, UiMovie* movie, int32_t scene, uint32_t child) {
  StackFrame frame(g.ctx, 2160);
  MovieTextNode* node = TextChild(movie, scene, child);
  if (node->text_id == 0) {
    return 0;
  }
  const uint32_t buffer = frame.Local(80);
  game::crt::FillMemory(buffer, 0u, MovieTextRecord::kBufferSize);  // memset
  GetText(g, movie, &node->text_id);
  const uint32_t id = node->text_id;
  const uint32_t page = TextPage(movie, id);
  const uint32_t text = TextString(movie, id);
  CopyPage(At<u16_be>(buffer), At<u16_be>(text), int32_t(page), 0);
  return CountLines(At<u16_be>(buffer));
}

void UiMovieScrollNodeText(Guest& g, UiMovie* movie, MovieTextNode* node, uint32_t scrolling) {
  MovieTextRecord* record = GetText(g, movie, &node->text_id);
  record->scrolling = scrolling;
  record->scroll_delay = int32_t(kTickerDelay);
  record->scroll_speed = *At<f32_be>(kTickerSpeed);
  MapText(movie, node, record);
}

void UiMovieResetNodeTextScroll(Guest& g, UiMovie* movie, MovieTextNode* node) {
  MovieTextRecord* record = GetText(g, movie, &node->text_id);
  record->scroll_frames = 0;
  MapText(movie, node, record);
}

// ---- The stand's lights

void GarageLightsSetMode(GarageLights* lights, int32_t mode) {
  // Bit copies, as the original's loads and stores.
  const uint32_t one = At<f32_be>(kOne)->raw;
  if (mode == 0) {
    const f32_be* table = At<f32_be>(kGarageLightTable);
    f32_be* colors = &lights->colors[0][0];
    for (int i = 0; i < GarageLights::kColors * 4; i++) {
      colors[i].raw = table[i].raw;
    }
    const uint32_t level = At<f32_be>(kAmbientLevel)->raw;
    for (int c = 0; c < 3; c++) {
      lights->ambient[c].raw = level;
    }
    lights->ambient[3].raw = one;
  } else if (mode == 1) {
    const uint32_t zero = At<f32_be>(kZero)->raw;
    for (int i = 0; i < GarageLights::kColors; i++) {
      for (int c = 0; c < 3; c++) {
        lights->colors[i][c].raw = zero;
      }
      lights->colors[i][3].raw = one;
    }
    for (int c = 0; c < 3; c++) {
      lights->ambient[c].raw = zero;
    }
    lights->ambient[3].raw = one;
  }
}

void GarageStageSetDark(GarageStageHolder* holder, int32_t dark) {
  GarageLightsSetMode(&holder->stage->lights, dark);
  holder->stage->dark = dark == 1 ? 1 : 0;
}

namespace {

// ---- The lists

// BuildScreen::ValueText (sub_8219A188): a location's text. The original builds
// its table below the stack pointer and reads past it for 10 and up.
uint32_t ValueText(Guest& g, int32_t value) {
  static constexpr uint32_t kTexts[10] = {408, 409, 406, 407, 370, 371, 372, 373, 374, 375};
  StackFrame frame(g.ctx, 48);
  const uint32_t table = frame.Local(0);
  for (uint32_t i = 0; i < 10; i++) {
    *Element<u32_be>(table, i) = kTexts[i];
  }
  if (value < 0) {
    return kNoValue;
  }
  return *Element<u32_be>(table, uint32_t(value));
}

// BuildScreen::PowI (sub_8219A1F8): base to an integer power, in singles.
float PowI(Guest& g, float base, int32_t exponent) {
  g.ctx.fpscr.disableFlushMode();
  const float one = *At<f32_be>(kOne);
  uint32_t n = exponent < 0 ? 0u - uint32_t(exponent) : uint32_t(exponent);
  float result = one;
  float square = base;
  for (;;) {
    if ((n & 1) != 0) {
      result = result * square;
    }
    n >>= 1;
    if (n == 0) {
      break;
    }
    square = square * square;
  }
  if (exponent < 0) {
    result = one / result;
  }
  return result;
}

// MenuList::Init (sub_82209868) inside `frame` (the caller's, as the
// original): wraps, then its down, up, left and right actions, accept and
// cancel.
void InitMenu(Guest& g, const StackFrame& frame, MenuList* list, uint32_t count, uint32_t shown,
              uint32_t wraps, bool sideways = false) {
  if (sideways) {
    // Right and left step it.
    InitMenuList(g, list, count, shown, wraps,
                 {uint32_t(kMenuRight), uint32_t(kMenuLeft), uint32_t(kMenuUp), uint32_t(kMenuDown),
                  uint32_t(kMenuAccept), uint32_t(kMenuCancel)});
    return;
  }
  InitMenuList(g, list, count, shown, wraps,
               {uint32_t(kMenuDown), uint32_t(kMenuUp), uint32_t(kMenuLeft), uint32_t(kMenuRight),
                uint32_t(kMenuAccept), uint32_t(kMenuCancel)});
}

// BuildScreen::KeepGroupList, KeepBuildList and KeepStandList (sub_82199F18,
// sub_82199FE8, sub_8219A0B8): the first list's selection and scroll kept.
void KeepList(RivalListScreen::Kept* kept) {
  kept->selection = Selection(List());
  kept->scroll = Scroll(List());
}

// BuildScreen::RestoreGroupList, RestoreBuildList and RestoreStandList
// (sub_82199F78, sub_8219A048, sub_8219A118).
void RestoreList(Guest& g, RivalListScreen::Kept* kept) {
  StackFrame frame(g.ctx, 112);
  SetSelection(List(), kept->selection);
  List()->unknown_4[0] = uint32_t(kept->scroll);
  game::MenuListFit(List(), true);
}

// BuildScreen::InitGroupLists (sub_8219A3D0): both lists over the shown groups.
void InitGroupLists(Guest& g) {
  StackFrame frame(g.ctx, 128);
  const uint32_t count = Screen()->shown_group_count;
  const uint32_t shown = int32_t(count) > kGroupRows ? uint32_t(kGroupRows) : count;
  InitMenu(g, frame, List(), count, shown, 1);
  InitMenu(g, frame, List2(), count, shown, 1, true);
  RestoreList(g, &Screen()->kept_groups);
}

// BuildScreen::InitBuildList (sub_8219A4B0)
void InitBuildList(Guest& g) {
  StackFrame frame(g.ctx, 112);
  const int32_t count = ShownEntryCount();
  InitMenu(g, frame, List(), uint32_t(count), uint32_t(count > kEntryRows ? kEntryRows : count), 1);
  RestoreList(g, &Screen()->kept_entries);
}

// BuildScreen::InitStandList (sub_8219A540): one entry at a time.
void InitStandList(Guest& g) {
  StackFrame frame(g.ctx, 112);
  const int32_t count = ShownEntryCount();
  InitMenu(g, frame, List(), uint32_t(count), uint32_t(count > 1 ? 1 : count), 1);
}

// BuildScreen::MarkGroups (sub_8219D170): a group is new when one of its
// entries' flags changed since it was seen.
void MarkGroups() {
  for (int i = 0; i < RivalListScreen::kGroups; i++) {
    RivalListGroup* group = &Screen()->groups[i];
    const int32_t count = int16_t(group->entries.count);
    uint32_t has_new = 0;
    for (int32_t p = 0; p < count; p++) {
      const RivalListEntry* entry = At<RivalListEntry>(*group->entries.ItemAtPosition(uint32_t(p)));
      if (entry->flags != entry->seen_flags) {
        has_new = 1;
      }
    }
    group->has_new = has_new;
  }
}

// BuildScreen::FilterGroups (sub_8219CC70): the groups of the category with
// entries listed, and their rows shown; false when there are none.
bool FilterGroups() {
  UiMovie* movie = Movie();
  Screen()->shown_group_count = 0;
  for (int i = 0; i < RivalListScreen::kGroups; i++) {
    RivalListGroup* group = &Screen()->groups[i];
    if (group->mode == Screen()->category && uint16_t(group->entries.count) != 0) {
      RivalListScreen* screen = Screen();
      const uint32_t count = screen->shown_group_count;
      screen->shown_group_count = count + 1;
      *Element<u32_be>(AddressOf(screen->shown_groups), count) = AddressOf(group);
    }
  }
  if (Screen()->shown_group_count == 0) {
    return false;
  }
  MovieGroup* rows = FindGroup(movie, 7, 4);
  for (uint32_t row = 0; row < uint32_t(kGroupRows); row++) {
    MovieNode* name = ChildNode(rows, row + 40);
    MovieNode* won = ChildNode(rows, row + 16);
    MovieNode* back = ChildNode(rows, row + 28);
    MovieNode* fresh = ChildNode(rows, row + 4);
    const bool shown = row < Screen()->shown_group_count;
    Show(name, shown);
    Show(won, shown);
    Show(back, shown);
    Show(fresh, shown);
  }
  Show(UiMovieFindNode(movie, 7, 3), Screen()->shown_group_count > uint32_t(kGroupRows));
  return true;
}

// BuildScreen::DrawGroupRow (sub_8219B328): row `row` shows the group at
// `position` (nothing changes past the last).
void DrawGroupRow(Guest& g, uint32_t row, uint32_t position) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = Movie();
  MovieGroup* rows = FindGroup(movie, 7, 4);
  MovieGroup* name_group = ChildGroup(rows, row + 40);
  MovieNode* won = ChildNode(rows, row + 16);
  MovieNode* fresh = ChildNode(rows, row + 4);
  MovieNode* name = ChildNode(name_group, 0);
  if (position >= Screen()->shown_group_count) {
    return;
  }
  const RivalListGroup* group = ShownGroup(position);
  SetNodeText(g, movie, name, uint32_t(group->index) + 5300);
  Show(fresh, group->has_new != 0);
  Show(won, group->all_won != 0);
}

// BuildScreen::DrawGroupRows (sub_8219DF48)
void DrawGroupRows(Guest& g) {
  StackFrame frame(g.ctx, 112);
  const uint32_t scroll = Scroll(List());
  for (uint32_t row = 0; row < uint32_t(kGroupRows); row++) {
    DrawGroupRow(g, row, row + scroll);
  }
}

// BuildScreen::ShowGroup (sub_8219B428): a group's name, mode, location,
// entries won and picture.
void ShowGroup(Guest& g, const RivalListGroup* group) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  SetText(g, movie, 7, 0, uint32_t(group->index) + 5356);
  SetText(g, movie, -1, 20, uint32_t(group->mode) + 341);
  SetText(g, movie, -1, 22, ValueText(g, group->location));
  SetText(g, movie, -1, 30, uint32_t(group->index) + 5300);
  UiMovieSetText(g, movie, -1, 28u, 445u, uint32_t(group->won),
         uint32_t(group->count));  // UiMovie::SetText: won of count
  const uint32_t special = uint32_t(group->special);
  if (special == 0) {
    MoviePicture* picture = FindPicture(movie, 16, 0);
    picture->node.visible = 1;
    picture->texture_entry = uint32_t(group->index);
    FindPicture(movie, 18, 0)->texture_entry = uint32_t(group->index);
  } else if (special == 1 || special == 2) {
    FindPicture(movie, 16, 0)->node.visible = 0;
    FindPicture(movie, 18, 0)->texture_entry = special == 1 ? 48u : 49u;
  }
}

// BuildScreen::ShowNumber (sub_8219B5B0): a number in the digit pictures of
// node (12, 3), leading zeros hidden; node (12, 0) shown at 100.
void ShowNumber(Guest& g, int32_t number) {
  StackFrame frame(g.ctx, 176);
  UiMovie* movie = Movie();
  Show(UiMovieFindNode(movie, 12, 0), number == 100);
  MovieGroup* digits = FindGroup(movie, 12, 3);
  const float ten = *At<f32_be>(kTen);
  for (int32_t i = digits->child_count - 1; i >= 0; i--) {
    const int32_t digit = int32_t(uint32_t(number) - uint32_t(number / 10) * 10);
    MoviePicture* picture =
        FindPicture(movie, 12, int32_t(uint32_t(i) + uint32_t(digits->first_child)));
    if (digit == 0) {
      const int32_t power = digits->child_count - i - 1;
      if (power > 0 && number < base::TruncateToInt32(double(PowI(g, ten, power)))) {
        picture->node.visible = 0;
        continue;
      }
    }
    picture->node.visible = 1;
    picture->texture_entry = i == 0 ? 0u : uint32_t(digit);
    number /= 10;
  }
}

// BuildScreen::GroupArrows (sub_8219B6D0) and BuildArrows (sub_8219B9D8): the
// up arrow unless at the top, the down arrow unless the last row shows the
// last entry.
void Arrows(UiMovie* movie, int32_t scene, int32_t up_node, int32_t rows, int32_t scroll,
            int32_t count) {
  MovieNode* up = UiMovieFindNode(movie, scene, up_node);
  MovieNode* down = UiMovieFindNode(movie, scene, up_node + 1);
  if (scroll == 0) {
    up->visible = 0;
    down->visible = 1;
    return;
  }
  up->visible = 1;
  Show(down, scroll + rows != count);
}
void GroupArrows(uint32_t scroll, uint32_t count) {
  Arrows(Movie(), 7, 10, kGroupRows, int32_t(scroll), int32_t(count));
}
void BuildArrows(uint32_t scroll, int32_t count) {
  Arrows(Movie(), 8, 2, kEntryRows, int32_t(scroll), count);
}

// An entry's row: its number, name and location, the new mark, the won mark
// and the result picture.
struct EntryRow {
  uint32_t texts;
  uint32_t won;
  uint32_t fresh;
  uint32_t result;
};

void DrawEntryRow(Guest& g, UiMovie* movie, MovieGroup* rows, const EntryRow& children,
                  uint32_t position) {
  MovieGroup* texts = ChildGroup(rows, children.texts);
  MovieNode* won = ChildNode(rows, children.won);
  MovieNode* fresh = ChildNode(rows, children.fresh);
  MoviePicture* result = ChildPicture(rows, children.result);
  MovieNode* number = ChildNode(texts, 0);
  MovieNode* name = ChildNode(texts, 1);
  MovieNode* location = ChildNode(texts, 2);
  if (position >= uint32_t(ShownEntryCount())) {
    return;
  }
  const RivalListEntry* entry = ShownEntry(position);
  UiMovieSetNodeText(g, movie, number, 446u, uint32_t(entry->id));
  SetNodeText(g, movie, name, uint32_t(entry->id) + 4651);
  SetNodeText(g, movie, location, ValueText(g, entry->location));
  Show(fresh, entry->flags != entry->seen_flags);
  const uint32_t outcome = uint32_t(entry->result);
  if (outcome < 2) {
    won->visible = 0;
  } else if (outcome == 2) {
    won->visible = 1;
  }
  result->texture_entry = uint32_t(entry->result);
}

// BuildScreen::DrawBuildRow (sub_8219B768)
void DrawBuildRow(Guest& g, uint32_t row, uint32_t position) {
  StackFrame frame(g.ctx, 160);
  UiMovie* movie = Movie();
  DrawEntryRow(g, movie, FindGroup(movie, 8, 1), {row + 25, row + 11, row + 4, row + 18},
               position);
}

// BuildScreen::DrawBuildRows (sub_8219B908)
void DrawBuildRows(Guest& g) {
  StackFrame frame(g.ctx, 112);
  const uint32_t scroll = Scroll(List());
  for (uint32_t row = 0; row < uint32_t(kEntryRows); row++) {
    DrawBuildRow(g, row, row + scroll);
  }
}

// BuildScreen::DrawStandRow (sub_8219BA70)
void DrawStandRow(Guest& g, uint32_t row, uint32_t position) {
  StackFrame frame(g.ctx, 160);
  UiMovie* movie = Movie();
  DrawEntryRow(g, movie, FindGroup(movie, -1, 24), {row + 10, row + 6, row + 4, row + 8},
               position);
}

// BuildScreen::ShowBuildMark (sub_8219B960): the entry's special mark.
void ShowBuildMark(const RivalListEntry* entry) {
  MoviePicture* mark = FindPicture(Movie(), 17, 0);
  if (entry->special == 0) {
    mark->node.visible = 0;
    return;
  }
  mark->node.visible = 1;
  mark->texture_entry = uint32_t(entry->id) - 310;
}

// BuildScreen::PutOnStand (sub_8219BC10): the entry's car model reloaded on the
// stand, the lights dark unless `lit`.
void PutOnStand(Guest& g, uint32_t index, uint32_t lit) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  RivalListScreen* screen = Screen();
  screen->selected = index;
  const RivalListEntry* entry = Element<RivalListEntry>(AddressOf(screen->entries), index);
  const uint32_t car_id = At<CarBuild>(entry->build)->car_id;
  screen->car_shown = 0;
  const uint32_t block = CarModelBlock(car_id);  // CarModels::BlockOf
  GarageStageReloadModel(g, StandHolder(), block);          // GarageStage::ReloadModel
  const int32_t dark = lit == 0 ? 1 : 0;
  GarageStageSetDark(StandHolder(), dark);
  UiMovieFindNode(movie, -1, 11)->visible = uint32_t(dark);
}

// BuildScreen::StandArrows (sub_8219BCD0): shown unless there's one entry.
void StandArrows() {
  Show(UiMovieFindNode(Movie(), -1, 23), uint16_t(Screen()->shown_entries.count) != 1);
}

// BuildScreen::ShowDetails (sub_8219BD40): an entry's details, its car's texts
// once raced, the text's scroll arrows.
void ShowDetails(Guest& g, const RivalListEntry* entry) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = Movie();
  const uint32_t car_id = At<CarBuild>(entry->build)->car_id;
  const uint32_t id = uint32_t(entry->id);
  uint32_t owner = kNoText;
  if (entry->result == 2) {
    SetText(g, movie, 9, 13, id + 4002);
    SetText(g, movie, 9, 5, id + 2704);
    owner = id + 2055;
  } else {
    SetText(g, movie, 9, 13, kNoText);
    SetText(g, movie, 9, 5, kNoText);
  }
  SetText(g, movie, 9, 4, owner);
  const bool told = entry->result == 2 || entry->bit_set != 0;
  SetText(g, movie, 9, 17, told ? id + 3353 : kNoText);
  if (entry->result == 2 || entry->result == 1) {
    SetText(g, movie, 9, 6, CarString(CarText::kMaker, int32_t(uint32_t(car_id))));
    SetText(g, movie, 9, 7, CarString(CarText::kName, int32_t(uint32_t(car_id))));
    SetText(g, movie, 9, 8, CarString(CarText::kClass, int32_t(uint32_t(car_id))));
  } else {
    SetText(g, movie, 9, 6, kNoText);
    ClearText(g, movie, 9, 7);
    ClearText(g, movie, 9, 8);
  }
  const int32_t lines = int32_t(UiMovieLineCount(g, movie, 9, 13));
  const int32_t first = int32_t(UiMovieFirstLine(g, movie, 9, 13));
  if (lines > 4 && entry->result == 2) {
    Show(UiMovieFindNode(movie, 9, 27), first > 0);
    Show(UiMovieFindNode(movie, 9, 28), lines - first > 4);
  } else {
    UiMovieFindNode(movie, 9, 27)->visible = 0;
    UiMovieFindNode(movie, 9, 28)->visible = 0;
  }
}

// BuildScreen::SetPrompts (sub_8219BF78): the three button prompts of scene
// 2, each a pair of pictures (both shown unless either is -1).
void SetPrompts(const int32_t (&prompts)[3][2]) {
  UiMovie* movie = Movie();
  for (int32_t i = 0; i < 3; i++) {
    MovieGroup* prompt = FindGroup(movie, 2, i);
    MoviePicture* first = FindPicture(movie, 2, prompt->first_child);
    MoviePicture* second = FindPicture(movie, 2, prompt->first_child + 1);
    if (prompts[i][0] != -1 && prompts[i][1] != -1) {
      first->node.visible = 1;
      second->node.visible = 1;
      first->texture_entry = uint32_t(prompts[i][0]);
      second->texture_entry = uint32_t(prompts[i][1]);
    } else {
      first->node.visible = 0;
      second->node.visible = 0;
    }
  }
}
constexpr int32_t kGroupPrompts[3][2] = {{0, 0}, {1, 1}, {-1, -1}};
constexpr int32_t kStandPrompts[3][2] = {{0, 5}, {1, 1}, {-1, -1}};
constexpr int32_t kDetailPrompts[3][2] = {{1, 4}, {-1, -1}, {-1, -1}};

// BuildScreen::SetHelp (sub_8219C070): the help line, its ticker restarted.
void SetHelp(Guest& g, uint32_t string) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  MovieTextNode* help = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 1, 0));
  UiMovieResetNodeTextScroll(g, movie, help);
  SetNodeText(g, movie, &help->node, string);
  UiMovieScrollNodeText(g, movie, help, 1);
}

// ---- The levels' set-ups

// BuildScreen::CopyBuilds (sub_8219E648): the shown entries are the group's.
void CopyBuilds(Guest& g, uint32_t index) {
  StackFrame frame(g.ctx, 144);
  Screen()->shown_entries.Reset();
  RivalListGroup* group = Element<RivalListGroup>(AddressOf(Screen()->groups), index);
  if (int16_t(group->entries.count) == 0) {
    return;
  }
  uint32_t position = 0;
  do {
    const uint32_t entry = *group->entries.ItemAtPosition(position);
    RivalEntryList* shown = &Screen()->shown_entries;
    shown->Insert(entry, uint32_t(int32_t(int16_t(shown->count))));  // BuildList::Insert
    position++;
  } while (position < uint32_t(int32_t(int16_t(group->entries.count))));
}

// BuildScreen::ListBuilds (sub_8219F258): the group's entries and their rows.
void ListBuilds(Guest& g, uint32_t index) {
  StackFrame frame(g.ctx, 192);
  UiMovie* movie = Movie();
  CopyBuilds(g, index);
  MovieGroup* rows = FindGroup(movie, 8, 1);
  for (uint32_t row = 0; row < uint32_t(kEntryRows); row++) {
    MovieNode* texts = ChildNode(rows, row + 25);
    MovieNode* won = ChildNode(rows, row + 11);
    MovieNode* result = ChildNode(rows, row + 18);
    MovieNode* fresh = ChildNode(rows, row + 4);
    const bool shown = row < uint32_t(ShownEntryCount());
    Show(texts, shown);
    Show(won, shown);
    Show(result, shown);
    Show(fresh, shown);
  }
  Show(UiMovieFindNode(movie, 8, 0), uint16_t(Screen()->shown_entries.count) > kEntryRows);
}

// BuildScreen::SetUpGroups (sub_8219E580): level 0.
void SetUpGroups(Guest& g) {
  StackFrame frame(g.ctx, 112);
  MarkGroups();
  FilterGroups();
  InitGroupLists(g);
  DrawGroupRows(g);
  const uint32_t selection = Selection(List());
  ShowGroup(g, ShownGroup(Scroll(List()) + selection));
  ShowNumber(g, Screen()->won_score);
  SetPrompts(kGroupPrompts);
  SetHelp(g, 565);
  GroupArrows(Scroll(List()), Screen()->shown_group_count);
}

// BuildScreen::SetUpBuilds (sub_8219F528): level 1, the kept group's entries.
void SetUpBuilds(Guest& g) {
  StackFrame frame(g.ctx, 128);
  const RivalListScreen::Kept& kept = Screen()->kept_groups;
  ListBuilds(g, uint32_t(ShownGroup(kept.scroll + kept.selection)->index));
  InitBuildList(g);
  DrawBuildRows(g);
  const uint32_t selection = Selection(List());
  const uint32_t scroll = Scroll(List());
  ShowBuildMark(ShownEntry(scroll + selection));
  SetSelection(List2(), Screen()->kept_groups.selection);
  List2()->unknown_4[0] = uint32_t(Screen()->kept_groups.scroll);
  game::MenuListFit(List2(), true);
  SetPrompts(kGroupPrompts);
  SetHelp(g, 566);
  BuildArrows(scroll, ShownEntryCount());
  Screen()->shows_car = 0;
}

// BuildScreen::SetUpStand (sub_8219DCA0): level 2, the entry chosen on the stand.
void SetUpStand(Guest& g) {
  StackFrame frame(g.ctx, 112);
  KeepList(&Screen()->kept_entries);
  InitStandList(g);
  RestoreList(g, &Screen()->kept_entries);
  DrawStandRow(g, 0, Scroll(List()));
  SetPrompts(kStandPrompts);
  SetHelp(g, 567);
  StandArrows();
  Screen()->shows_car = 1;
  const uint32_t scroll = Scroll(List());
  const RivalListEntry* entry = ShownEntry(Selection(List()) + scroll);
  PutOnStand(g, uint32_t(entry->id), entry->flags & 2);
}

// BuildScreen::RestoreStand (sub_8219DD88): level 2 again from the details.
void RestoreStand(Guest& g) {
  StackFrame frame(g.ctx, 96);
  InitStandList(g);
  RestoreList(g, &Screen()->kept_stand);
  DrawStandRow(g, 0, Scroll(List()));
  SetPrompts(kStandPrompts);
  SetHelp(g, 567);
  StandArrows();
  Screen()->shows_car = 1;
}

// The entry the stand shows (its list kept).
RivalListEntry* KeptStandEntry() {
  const RivalListScreen::Kept& kept = Screen()->kept_stand;
  return ShownEntry(kept.scroll + kept.selection);
}

// BuildScreen::SetUpDetails (sub_8219DE00): level 3, the entry's details from
// the top, one list entry a line past the first four.
void SetUpDetails(Guest& g) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  UiMovieSetFirstLine(g, movie, 9, 13, 0);
  ShowDetails(g, KeptStandEntry());
  const uint32_t lines = UiMovieLineCount(g, movie, 9, 13);
  const uint32_t steps = int32_t(lines) > 4 ? lines - 3 : 1;
  InitMenu(g, frame, List(), steps, steps, 0);
  SetPrompts(kDetailPrompts);
  SetHelp(g, 568);
  Screen()->shows_car = 0;
}

// ---- The transitions (the started word: set-up on the first call)

// BuildScreen::Open (sub_8219EDF8), transition 0.
bool Open(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayNamed(g, movie, 101, 1);
    PlayLooped(g, movie, 100);
    PlayLooped(g, movie, 1);
    PlayLooped(g, movie, 83);
    if (Screen()->has_mode3_group == 0) {
      PlayNamed(g, movie, 81, 1);
    }
    Screen()->category = 0;
    Screen()->kept_groups.selection = 0;
    Screen()->kept_groups.scroll = 0;
    SetUpGroups(g);
    *started = 1;
  }
  return RunMovie(g, movie) == 0;
}

// BuildScreen::HighlightGroups and HighlightGroups2 (sub_8219AA48,
// sub_8219ABF0), transitions 1 and 2: the groups' animations looped, the
// category's shown.
bool HighlightGroups(Guest& g, u32_be* started, bool with_84) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t selection = Selection(List());
    PlayLooped(g, movie, 44);
    PlayLooped(g, movie, 42);
    PlayLooped(g, movie, 43);
    PlayLooped(g, movie, 80);
    if (with_84) {
      PlayLooped(g, movie, 84);
    }
    PlayLooped(g, movie, int32_t(selection + 29));
    for (int32_t i = 0; i < 4; i++) {
      FinishNamed(g, movie, 76 + i);
    }
    PlayNamed(g, movie, Screen()->category + 76, 1);
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// BuildScreen::MoveGroup (sub_8219E028), transition 3.
bool MoveGroup(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t selection = Selection(List());
    const uint32_t previous = List()->previous_selection;
    const uint32_t scroll = Scroll(List());
    const int32_t moved = int32_t(scroll - PreviousScroll(List()));
    FinishNamed(g, movie, int32_t(previous + 29));
    PlayLooped(g, movie, int32_t(selection + 29));
    ShowGroup(g, ShownGroup(scroll + selection));
    if (moved != 0) {
      DrawGroupRows(g);
      FinishNamed(g, movie, 40);
      FinishNamed(g, movie, 41);
      if (moved < 0) {
        DrawGroupRow(g, kGroupRows, scroll + kGroupRows);
        PlayNamed(g, movie, 41);
      } else {
        DrawGroupRow(g, kGroupRows, scroll - 1);
        PlayNamed(g, movie, 40);
      }
      GroupArrows(scroll, Screen()->shown_group_count);
    }
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// BuildScreen::ChangeCategory (sub_8219E180), transition 4: left or right to
// the next category with groups (forever if none has).
bool ChangeCategory(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 160);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t step = SideStep(List());
    do {
      Screen()->category = Screen()->category + step;
      int32_t category = Screen()->category;
      if (category < 0) {
        category = 4;
      } else if (category > 4) {
        category = 0;
      }
      Screen()->category = category;
    } while (!FilterGroups());
    for (int32_t i = 0; i < 4; i++) {
      FinishNamed(g, movie, 76 + i);
    }
    PlayNamed(g, movie, Screen()->category + 76, 1);
    FinishNamed(g, movie, int32_t(Selection(List()) + 29));
    Screen()->kept_groups.selection = 0;
    Screen()->kept_groups.scroll = 0;
    InitGroupLists(g);
    const uint32_t selection = Selection(List());
    PlayLooped(g, movie, int32_t(selection + 29));
    DrawGroupRows(g);
    ShowGroup(g, ShownGroup(selection));
    GroupArrows(Scroll(List()), Screen()->shown_group_count);
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// BuildScreen::FadeOut (sub_8219AD70), transition 5: done once the fade has
// ended.
bool FadeOut(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    ScreenFadesFadeOut(*At<i32_be>(kFadeOutPasses), 0, 0, 0, 0);
    *started = 1;
  }
  RunMovie(g, movie);
  const ScreenFades& fades = TheScreenFades();
  return (uint32_t(fades.out_count[0]) | uint32_t(fades.in_count[0])) == 0;
}

// BuildScreen::OpenBuilds (sub_8219F658), transition 6.
bool OpenBuilds(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t selection = Selection(List());
    FinishNamed(g, movie, 44);
    FinishNamed(g, movie, 42);
    FinishNamed(g, movie, 43);
    FinishNamed(g, movie, 80);
    FinishNamed(g, movie, int32_t(selection + 29));
    PlayNamed(g, movie, 28);
    FinishNamed(g, movie, 28);
    PlayNamed(g, movie, 102);
    KeepList(&Screen()->kept_groups);
    Screen()->kept_entries.selection = 0;
    Screen()->kept_entries.scroll = 0;
    SetUpBuilds(g);
    *started = 1;
  }
  return RunMovie(g, movie) == 0;
}

// BuildScreen::HighlightBuilds (sub_8219AE18), transition 7.
bool HighlightBuilds(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t selection = Selection(List());
    PlayLooped(g, movie, 71);
    PlayLooped(g, movie, 70);
    PlayLooped(g, movie, 69);
    PlayLooped(g, movie, int32_t(selection + 61));
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// BuildScreen::MoveBuild (sub_8219D8C0), transition 8.
bool MoveBuild(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t selection = Selection(List());
    const uint32_t previous = List()->previous_selection;
    const uint32_t scroll = Scroll(List());
    const int32_t moved = int32_t(scroll - PreviousScroll(List()));
    FinishNamed(g, movie, int32_t(previous + 61));
    PlayLooped(g, movie, int32_t(selection + 61));
    if (moved != 0) {
      DrawBuildRows(g);
      FinishNamed(g, movie, 67);
      FinishNamed(g, movie, 68);
      if (moved < 0) {
        DrawBuildRow(g, kEntryRows, scroll + kEntryRows);
        PlayNamed(g, movie, 68);
      } else {
        DrawBuildRow(g, kEntryRows, scroll - 1);
        PlayNamed(g, movie, 67);
      }
      BuildArrows(scroll, ShownEntryCount());
    }
    ShowBuildMark(ShownEntry(scroll + selection));
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// BuildScreen::ChangeGroupInBuilds (sub_8219F370), transition 9: the second
// list's group listed.
bool ChangeGroupInBuilds(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 160);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t group = Selection(List2()) + Scroll(List2());
    const uint32_t index = uint32_t(ShownGroup(group)->index);
    FinishNamed(g, movie, int32_t(Selection(List()) + 61));
    ListBuilds(g, index);
    Screen()->kept_entries.selection = 0;
    Screen()->kept_entries.scroll = 0;
    InitBuildList(g);
    DrawBuildRows(g);
    ShowGroup(g, ShownGroup(group));
    const uint32_t selection = Selection(List());
    const uint32_t scroll = Scroll(List());
    PlayLooped(g, movie, int32_t(selection + 61));
    Screen()->kept_groups.selection = Selection(List2());
    Screen()->kept_groups.scroll = Scroll(List2());
    ShowBuildMark(ShownEntry(scroll + selection));
    BuildArrows(Scroll(List()), ShownEntryCount());
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// The transitions back: once the movie's animations end, the level `level`
// shows after the highlight transition `highlight`.
bool BackTo(Guest& g, UiMovie* movie, int32_t highlight, int32_t level) {
  if (RunMovie(g, movie) == 0) {
    StartTransition(Pages(), highlight, kNoPage, level);
    Pages()->unknown_24 = 0;
  }
  return false;
}

// BuildScreen::BackToGroups (sub_8219EF58), transition 10.
bool BackToGroups(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t selection = Selection(List());
    FinishNamed(g, movie, 71);
    FinishNamed(g, movie, 70);
    FinishNamed(g, movie, 69);
    FinishNamed(g, movie, int32_t(selection + 61));
    PlayNamed(g, movie, 103);
    SetUpGroups(g);
    *started = 1;
  }
  return BackTo(g, movie, 2, 0);
}

// BuildScreen::OpenStand (sub_8219E330), transition 11.
bool OpenStand(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t selection = Selection(List());
    FinishNamed(g, movie, 71);
    FinishNamed(g, movie, 70);
    FinishNamed(g, movie, 69);
    FinishNamed(g, movie, int32_t(selection + 61));
    PlayNamed(g, movie, 104);
    SetUpStand(g);
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// BuildScreen::HighlightStand and HighlightStand2 (sub_8219AF28,
// sub_8219B038), transitions 12 and 13.
bool HighlightStand(Guest& g, u32_be* started, bool with_arrows) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    if (with_arrows) {
      PlayLooped(g, movie, 96);
      PlayLooped(g, movie, 97);
    }
    PlayLooped(g, movie, 108);
    PlayLooped(g, movie, 93);
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// BuildScreen::MoveStand (sub_8219DA40), transition 14: the next entry on the
// stand.
bool MoveStand(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t scroll = Scroll(List());
    const int32_t moved = int32_t(scroll - PreviousScroll(List()));
    FinishNamed(g, movie, 93);
    PlayLooped(g, movie, 93);
    if (moved != 0) {
      DrawStandRow(g, 0, Scroll(List()));
      FinishNamed(g, movie, 94);
      FinishNamed(g, movie, 95);
      if (moved < 0) {
        DrawStandRow(g, 1, scroll + 1);
        PlayNamed(g, movie, 95);
      } else {
        DrawStandRow(g, 1, scroll - 1);
        PlayNamed(g, movie, 94);
      }
    }
    const RivalListEntry* entry = ShownEntry(Selection(List()) + scroll);
    ShowBuildMark(entry);
    PutOnStand(g, uint32_t(entry->id), entry->flags & 2);
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// BuildScreen::ChangeGroupOnStand (sub_8219F058), transition 15.
bool ChangeGroupOnStand(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t group = Selection(List2()) + Scroll(List2());
    const uint32_t index = uint32_t(ShownGroup(group)->index);
    FinishNamed(g, movie, 93);
    PlayLooped(g, movie, 93);
    CopyBuilds(g, index);
    Screen()->kept_entries.selection = 0;
    Screen()->kept_entries.scroll = 0;
    InitStandList(g);
    DrawStandRow(g, 0, Scroll(List()));
    ShowGroup(g, ShownGroup(group));
    Screen()->kept_groups.selection = Selection(List2());
    Screen()->kept_groups.scroll = Scroll(List2());
    ShowBuildMark(ShownEntry(Selection(List()) + Scroll(List())));
    const RivalListEntry* entry = ShownEntry(Selection(List()) + Scroll(List()));
    ShowBuildMark(entry);
    PutOnStand(g, uint32_t(entry->id), entry->flags & 2);
    StandArrows();
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// BuildScreen::BackToBuilds (sub_8219F778), transition 16.
bool BackToBuilds(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  if (*started == 0) {
    FinishNamed(g, movie, 96);
    FinishNamed(g, movie, 97);
    FinishNamed(g, movie, 108);
    FinishNamed(g, movie, 93);
    PlayNamed(g, movie, 105);
    const uint32_t selection = Selection(List());
    RivalListScreen::Kept& kept = Screen()->kept_entries;
    kept.selection = Scroll(List()) - kept.scroll + selection;
    SetUpBuilds(g);
    *started = 1;
  }
  return BackTo(g, movie, 7, 1);
}

// BuildScreen::OpenDetails (sub_8219E3E8), transition 17.
bool OpenDetails(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    FinishNamed(g, movie, 108);
    FinishNamed(g, movie, 93);
    PlayNamed(g, movie, 106);
    KeepList(&Screen()->kept_stand);
    SetUpDetails(g);
    *started = 1;
  }
  return RunMovie(g, movie) == 0;
}

// BuildScreen::HighlightDetails (sub_8219B0F8), transition 18.
bool HighlightDetails(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayLooped(g, movie, 74);
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// BuildScreen::ScrollDetails (sub_8219DBB0), transition 19.
bool ScrollDetails(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieSetFirstLine(g, movie, 9, 13, Selection(List()));
    ShowDetails(g, KeptStandEntry());
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// BuildScreen::BackToStand (sub_8219E498), transition 20.
bool BackToStand(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = Movie();
  if (*started == 0) {
    FinishNamed(g, movie, 74);
    PlayNamed(g, movie, 107);
    RestoreStand(g);
    *started = 1;
  }
  return BackTo(g, movie, 13, 2);
}

// The build pages, by page (BuildScreen::UpdatePage's table, written on its
// frame as the original builds it): the groups, the group's builds, the
// build, its details and the leave page.
constexpr uint32_t kBuildPages[5] = {0x8219D3E0, 0x8219D568, 0x8219D6E8, 0x82199E28, 0x8219A8C8};

// BuildScreen::UpdatePage (sub_8219DFA0): the page shown runs, handed the
// mode. A page past the table runs nothing (the original calls a word of
// its frame).
void UpdatePage(Guest& g, uint32_t mode) {
  StackFrame frame(g.ctx, 112);
  u32_be* table = At<u32_be>(frame.Local(80));
  for (size_t i = 0; i < std::size(kBuildPages); i++) {
    table[i] = kBuildPages[i];
  }
  const int32_t page = Pages()->page;
  switch (page) {
    case 0: game::BuildGroupsPage(g); break;  // BuildScreen::GroupsPage (the mode not read)
    case 1: game::BuildBuildsPage(g); break;  // BuildsPage
    case 2: game::BuildBuildPage(g); break;   // BuildPage
    case 3: game::BuildDetailsPage(g); break;  // DetailsPage
    case 4: game::BuildLeavePage(g, At<game::MessageDispatcher>(mode)); break;  // LeavePage: the mode as the dispatcher
    default: break;
  }
}

}  // namespace
}  // namespace game

using game::RivalListScreen;
using guest::At;
using guest::u32_be;

#define SBX_RIVAL_LIST_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();              \
  guest::Guest g(ctx, base);

// A function with no arguments.
#define SBX_RIVAL_LIST_CALL(name, call) \
  extern "C" GUEST_FUNC(name) {         \
    SBX_RIVAL_LIST_FALLBACK(name)       \
    (void)g;                            \
    call;                               \
  }

// A transition: r3 its started word; answers whether it's done.
#define SBX_RIVAL_TRANSITION(name, call)                  \
  extern "C" GUEST_FUNC(name) {                           \
    SBX_RIVAL_LIST_FALLBACK(name)                         \
    [[maybe_unused]] u32_be* started = At<u32_be>(ctx.r3.u32); \
    ctx.r3.u64 = (call) ? 1 : 0;                          \
  }

// Strings::CountLines: r4 the text (r3 not read).
extern "C" GUEST_FUNC(sub_821088F8) {
  SBX_RIVAL_LIST_FALLBACK(sub_821088F8)
  (void)g;
  ctx.r3.u64 = game::CountLines(At<guest::u16_be>(ctx.r4.u32));
}

// UiMovie::SetFirstLine: r3 the movie, r4 the scene or -1, r5 the child, r6
// the line.
extern "C" GUEST_FUNC(sub_8211C540) {
  SBX_RIVAL_LIST_FALLBACK(sub_8211C540)
  game::UiMovieSetFirstLine(g, At<game::UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32, ctx.r6.u32);
}

extern "C" GUEST_FUNC(sub_8211C5C8) {
  SBX_RIVAL_LIST_FALLBACK(sub_8211C5C8)
  ctx.r3.u64 = game::UiMovieFirstLine(g, At<game::UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32);
}

// UiMovie::LineCount
extern "C" GUEST_FUNC(sub_8211C850) {
  SBX_RIVAL_LIST_FALLBACK(sub_8211C850)
  ctx.r3.u64 = game::UiMovieLineCount(g, At<game::UiMovie>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32);
}

// UiMovie::ScrollNodeText: r4 the node, r5 the ticker on or off.
extern "C" GUEST_FUNC(sub_8211CE88) {
  SBX_RIVAL_LIST_FALLBACK(sub_8211CE88)
  game::UiMovieScrollNodeText(g, At<game::UiMovie>(ctx.r3.u32),
                              At<game::MovieTextNode>(ctx.r4.u32), ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_8211CEF0) {
  SBX_RIVAL_LIST_FALLBACK(sub_8211CEF0)
  game::UiMovieResetNodeTextScroll(g, At<game::UiMovie>(ctx.r3.u32),
                                   At<game::MovieTextNode>(ctx.r4.u32));
}

// GarageLights::SetMode: r3 the lights, r4 the mode.
extern "C" GUEST_FUNC(sub_82179818) {
  SBX_RIVAL_LIST_FALLBACK(sub_82179818)
  (void)g;
  game::GarageLightsSetMode(At<game::GarageLights>(ctx.r3.u32), ctx.r4.s32);
}

// GarageStage::SetDark: r3 the holder, r4 1 dark.
extern "C" GUEST_FUNC(sub_8217AFB0) {
  SBX_RIVAL_LIST_FALLBACK(sub_8217AFB0)
  (void)g;
  game::GarageStageSetDark(At<game::GarageStageHolder>(ctx.r3.u32), ctx.r4.s32);
}

// BuildList::InsertNode (r3 the list, r4 the position) and Insert (r4 the
// entry's address, r5 the position).
extern "C" GUEST_FUNC(sub_8219A690) {
  SBX_RIVAL_LIST_FALLBACK(sub_8219A690)
  (void)g;
  At<game::RivalEntryList>(ctx.r3.u32)->Link(int16_t(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8219A6F8) {
  SBX_RIVAL_LIST_FALLBACK(sub_8219A6F8)
  (void)g;
  At<game::RivalEntryList>(ctx.r3.u32)->Insert(*At<u32_be>(ctx.r4.u32), ctx.r5.u32);
}

SBX_RIVAL_LIST_CALL(sub_82199F18, game::KeepList(&game::Screen()->kept_groups))
SBX_RIVAL_LIST_CALL(sub_82199F78, game::RestoreList(g, &game::Screen()->kept_groups))
SBX_RIVAL_LIST_CALL(sub_82199FE8, game::KeepList(&game::Screen()->kept_entries))
SBX_RIVAL_LIST_CALL(sub_8219A048, game::RestoreList(g, &game::Screen()->kept_entries))
SBX_RIVAL_LIST_CALL(sub_8219A0B8, game::KeepList(&game::Screen()->kept_stand))
SBX_RIVAL_LIST_CALL(sub_8219A118, game::RestoreList(g, &game::Screen()->kept_stand))

// BuildScreen::ValueText: r3 the value.
extern "C" GUEST_FUNC(sub_8219A188) {
  SBX_RIVAL_LIST_FALLBACK(sub_8219A188)
  ctx.r3.u64 = game::ValueText(g, ctx.r3.s32);
}

// BuildScreen::PowI: f1 the base, r4 the power.
extern "C" GUEST_FUNC(sub_8219A1F8) {
  SBX_RIVAL_LIST_FALLBACK(sub_8219A1F8)
  ctx.f1.f64 = double(game::PowI(g, float(ctx.f1.f64), ctx.r4.s32));
}

SBX_RIVAL_LIST_CALL(sub_8219A3D0, game::InitGroupLists(g))
SBX_RIVAL_LIST_CALL(sub_8219A4B0, game::InitBuildList(g))
SBX_RIVAL_LIST_CALL(sub_8219A540, game::InitStandList(g))
SBX_RIVAL_LIST_CALL(sub_8219D170, game::MarkGroups())
SBX_RIVAL_LIST_CALL(sub_8219DF48, game::DrawGroupRows(g))
SBX_RIVAL_LIST_CALL(sub_8219B908, game::DrawBuildRows(g))
SBX_RIVAL_LIST_CALL(sub_8219BCD0, game::StandArrows())
SBX_RIVAL_LIST_CALL(sub_8219DCA0, game::SetUpStand(g))
SBX_RIVAL_LIST_CALL(sub_8219DD88, game::RestoreStand(g))
SBX_RIVAL_LIST_CALL(sub_8219E580, game::SetUpGroups(g))
SBX_RIVAL_LIST_CALL(sub_8219F528, game::SetUpBuilds(g))

// BuildScreen::FilterGroups: answers whether any group is shown.
extern "C" GUEST_FUNC(sub_8219B190) {
  SBX_RIVAL_LIST_FALLBACK(sub_8219B190)
  (void)g;
  ctx.r3.u64 = game::FilterGroups() ? 1 : 0;
}

// The rows: r3 the row, r4 the position.
SBX_RIVAL_LIST_CALL(sub_8219B328, game::DrawGroupRow(g, ctx.r3.u32, ctx.r4.u32))
SBX_RIVAL_LIST_CALL(sub_8219B768, game::DrawBuildRow(g, ctx.r3.u32, ctx.r4.u32))
SBX_RIVAL_LIST_CALL(sub_8219BA70, game::DrawStandRow(g, ctx.r3.u32, ctx.r4.u32))
// The arrows: r3 the scroll, r4 the count.
SBX_RIVAL_LIST_CALL(sub_8219B6D0, game::GroupArrows(ctx.r3.u32, ctx.r4.u32))
SBX_RIVAL_LIST_CALL(sub_8219B9D8, game::BuildArrows(ctx.r3.u32, ctx.r4.s32))
// r3 a group or an entry.
SBX_RIVAL_LIST_CALL(sub_8219B428, game::ShowGroup(g, At<game::RivalListGroup>(ctx.r3.u32)))
SBX_RIVAL_LIST_CALL(sub_8219B960, game::ShowBuildMark(At<game::RivalListEntry>(ctx.r3.u32)))
SBX_RIVAL_LIST_CALL(sub_8219BD40, game::ShowDetails(g, At<game::RivalListEntry>(ctx.r3.u32)))
// r3 the number.
SBX_RIVAL_LIST_CALL(sub_8219B5B0, game::ShowNumber(g, ctx.r3.s32))
// r3 the entry's index, r4 nonzero lit.
SBX_RIVAL_LIST_CALL(sub_8219BC10, game::PutOnStand(g, ctx.r3.u32, ctx.r4.u32))
// r3 the help line's string.
SBX_RIVAL_LIST_CALL(sub_8219C070, game::SetHelp(g, ctx.r3.u32))
// r3 a group's index.
SBX_RIVAL_LIST_CALL(sub_8219E648, game::CopyBuilds(g, ctx.r3.u32))
SBX_RIVAL_LIST_CALL(sub_8219F258, game::ListBuilds(g, ctx.r3.u32))
SBX_RIVAL_LIST_CALL(sub_8219DE00, game::SetUpDetails(g))

// BuildScreen::SetPrompts: r3, r5, r7 the prompts' first pictures, r4, r6, r8
// their second.
extern "C" GUEST_FUNC(sub_8219BF78) {
  SBX_RIVAL_LIST_FALLBACK(sub_8219BF78)
  (void)g;
  const int32_t prompts[3][2] = {{ctx.r3.s32, ctx.r4.s32},
                                 {ctx.r5.s32, ctx.r6.s32},
                                 {ctx.r7.s32, ctx.r8.s32}};
  game::SetPrompts(prompts);
}

SBX_RIVAL_TRANSITION(sub_8219EDF8, game::Open(g, started))
SBX_RIVAL_TRANSITION(sub_8219AA48, game::HighlightGroups(g, started, true))
SBX_RIVAL_TRANSITION(sub_8219ABF0, game::HighlightGroups(g, started, false))
SBX_RIVAL_TRANSITION(sub_8219E028, game::MoveGroup(g, started))
SBX_RIVAL_TRANSITION(sub_8219E180, game::ChangeCategory(g, started))
SBX_RIVAL_TRANSITION(sub_8219AD70, game::FadeOut(g, started))
SBX_RIVAL_TRANSITION(sub_8219F658, game::OpenBuilds(g, started))
SBX_RIVAL_TRANSITION(sub_8219AE18, game::HighlightBuilds(g, started))
SBX_RIVAL_TRANSITION(sub_8219D8C0, game::MoveBuild(g, started))
SBX_RIVAL_TRANSITION(sub_8219F370, game::ChangeGroupInBuilds(g, started))
SBX_RIVAL_TRANSITION(sub_8219EF58, game::BackToGroups(g, started))
SBX_RIVAL_TRANSITION(sub_8219E330, game::OpenStand(g, started))
SBX_RIVAL_TRANSITION(sub_8219AF28, game::HighlightStand(g, started, true))
SBX_RIVAL_TRANSITION(sub_8219B038, game::HighlightStand(g, started, false))
SBX_RIVAL_TRANSITION(sub_8219DA40, game::MoveStand(g, started))
SBX_RIVAL_TRANSITION(sub_8219F058, game::ChangeGroupOnStand(g, started))
SBX_RIVAL_TRANSITION(sub_8219F778, game::BackToBuilds(g, started))
SBX_RIVAL_TRANSITION(sub_8219E3E8, game::OpenDetails(g, started))
SBX_RIVAL_TRANSITION(sub_8219B0F8, game::HighlightDetails(g, started))
SBX_RIVAL_TRANSITION(sub_8219DBB0, game::ScrollDetails(g, started))
SBX_RIVAL_TRANSITION(sub_8219E498, game::BackToStand(g, started))

// r4 the mode.
extern "C" GUEST_FUNC(sub_8219DFA0) {
  SBX_RIVAL_LIST_FALLBACK(sub_8219DFA0)
  game::UpdatePage(g, ctx.r4.u32);
}
