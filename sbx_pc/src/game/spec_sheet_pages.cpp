// The type 2 mode's spec sheet: its Draw and pages, its two steps and the
// license plate it shows (--native_race_screens, defined in
// race_screens.cpp). Update is power_graph.cpp's.

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/game_modes.h"
#include "game/menu.h"
#include "game/race_screens.h"
#include "game/spec_sheet.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"
#include "game/units.h"

SBX_SETTING_DECLARE(bool, native_race_screens);

namespace {

using game::MenuCursor;
using game::MessageDispatcher;
using game::MovieGroup;
using game::MovieNode;
using game::MoviePicture;
using game::ScreenPages;
using game::SpecSheetData;
using game::UiMovie;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

bool On() { return SBX_GET(native_race_screens); }

// The spec sheet's blocks.
constexpr uint32_t kSpecSheetPages = 0x826C7F0C;
constexpr uint32_t kSpecSheetCursor = 0x826C7F10;
constexpr uint32_t kSpecSheetData = 0x826C7F14;
constexpr uint32_t kSpecSheetMovie = 9;

ScreenPages* Pages() { return At<ScreenPages>(*At<u32_be>(kSpecSheetPages)); }
MenuCursor* Cursor() { return At<MenuCursor>(*At<u32_be>(kSpecSheetCursor)); }
SpecSheetData* Data() { return At<SpecSheetData>(*At<u32_be>(kSpecSheetData)); }
UiMovie* Movie() { return game::FindMovie(kSpecSheetMovie); }

// The plate's nodes in sub-scene 3: the region and kana pictures, the
// digit groups, and the dash before the last four.
constexpr int32_t kPlateScene = 3;
constexpr int32_t kRegionNode = 0;
constexpr int32_t kKanaNode = 1;
constexpr int32_t kFourDigitsNode = 2;
constexpr int32_t kThreeDigitsNode = 3;
constexpr int32_t kDashNode = 9;
constexpr int32_t kNoDigit = 10;

MoviePicture* PlatePicture(UiMovie* movie, int32_t child) {
  return reinterpret_cast<MoviePicture*>(game::UiMovieFindNode(movie, kPlateScene, child));
}
const MovieGroup* PlateGroup(UiMovie* movie, int32_t child) {
  return reinterpret_cast<const MovieGroup*>(game::UiMovieFindNode(movie, kPlateScene, child));
}

}  // namespace

namespace game {

// SpecSheet::ShowRegion and ShowKana: the plate's region and kana pictures.
void SpecSheetShowRegion(int32_t region) {
  PlatePicture(Movie(), kRegionNode)->texture_entry = uint32_t(region);
}
void SpecSheetShowKana(int32_t kana) {
  PlatePicture(Movie(), kKanaNode)->texture_entry = uint32_t(kana);
}

// SpecSheet::ShowThreeDigits: one digit per child of the group (10 hides it).
void SpecSheetShowThreeDigits(const i32_be* digits) {
  UiMovie* movie = Movie();
  const MovieGroup* group = PlateGroup(movie, kThreeDigitsNode);
  for (int32_t i = 0; i < group->child_count; i++) {
    MoviePicture* digit = PlatePicture(movie, group->first_child + i);
    const int32_t value = digits[i];
    if (value != kNoDigit) {
      digit->texture_entry = uint32_t(value);
      digit->node.visible = 1;
    } else {
      digit->node.visible = 0;
    }
  }
}

// SpecSheet::ShowFourDigits: the four digits, and the dash shown unless the
// first is none.
void SpecSheetShowFourDigits(const i32_be* digits) {
  UiMovie* movie = Movie();
  const MovieGroup* group = PlateGroup(movie, kFourDigitsNode);
  for (int32_t i = 0; i < 4; i++) {
    PlatePicture(movie, i + group->first_child)->texture_entry = uint32_t(int32_t(digits[i]));
  }
  UiMovieFindNode(movie, kPlateScene, kDashNode)->visible = digits[0] != kNoDigit ? 1 : 0;
}

// SpecSheet::ShowPlate: a plate's bytes (1 the region, 2 to 4 three digits,
// 5 the kana, 6 to 9 four digits) shown. The digits are handed on as words
// of the original's frame.
void SpecSheetShowPlate(Guest& g, const int8_t* plate) {
  guest::StackFrame frame(g.ctx, 128);
  i32_be* three = At<i32_be>(frame.Local(80));
  i32_be* four = At<i32_be>(frame.Local(96));
  for (int i = 0; i < 3; i++) {
    three[i] = int32_t(plate[2 + i]);
  }
  for (int i = 0; i < 4; i++) {
    four[i] = int32_t(plate[6 + i]);
  }
  SpecSheetShowRegion(plate[1]);
  SpecSheetShowThreeDigits(three);
  SpecSheetShowKana(plate[5]);
  SpecSheetShowFourDigits(four);
}

// Page 0, SpecSheet::Page: back or accept closes it (step 1, then page 1).
void SpecSheetPage(Guest& g) {
  MenuCursorUpdate(g, Cursor());
  if (MenuCursorPressed(g, Cursor(), kMenuCancel) || MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    PlayMenuSound(g, 2);
    StartTransition(Pages(), 1, kNoPage, 1);
  }
}

// Page 1, SpecSheet::Leave: the machine to state 9 and the mode told
// (message 36).
void SpecSheetLeave(MessageDispatcher* dispatcher) {
  Data()->next_state = 9;
  QueueMessage(dispatcher, 36);
}

// SpecSheet::Draw: the page shown (the original calls through a two-entry
// table on its frame; pages past it aren't shown).
void SpecSheetDraw(Guest& g, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, for the page's callees.
  switch (Pages()->page) {
    case 0:
      SpecSheetPage(g);
      break;
    case 1:
      SpecSheetLeave(dispatcher);
      break;
    default:
      break;
  }
}

// SpecSheet::Fill (sub_821B6F28): the sheet's labels, the car's figures and
// names, and the plate (shown unless the dealer opened it).
void SpecSheetFill(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  constexpr uint32_t kNumber = 8;  // "%d"
  UiMovie* movie = Movie();
  static constexpr struct {
    uint32_t child;
    uint32_t string;
  } kLabels[] = {
      {5, 258},  {6, 259},  {7, 260},  {8, 261},  {9, 262},  {23, 263}, {24, 264}, {25, 265},
      {26, 266}, {27, 267}, {28, 268}, {15, 447}, {16, 441}, {17, 448}, {18, 448}, {19, 448},
      {35, 438}, {36, 440}, {37, 450}, {38, 450}, {42, 439}, {43, 449}, {44, 449},
  };
  for (const auto& label : kLabels) {
    SetMovieText(g, movie, label.child, label.string);
  }
  for (uint32_t i = 0; i < 5; i++) {
    uint32_t figure = uint32_t(Data()->figures[i]);
    if (i == 0) {
      figure = uint32_t(units::ShownDistance(double(int32_t(figure))));  // the odometer, km
    } else if (i == 1) {
      figure = units::ShownWeight(figure);
    }
    SetMovieText(g, movie, 10 + i, kNumber, figure);
  }
  SetMovieText(g, movie, 20, uint32_t(Data()->maker) + 1935);
  SetMovieText(g, movie, 21, uint32_t(Data()->car) + 1647);
  SetMovieText(g, movie, 22, uint32_t(Data()->car) + 1791);
  SetMovieText(g, movie, 29, uint32_t(Data()->car) + 1719);
  SetMovieText(g, movie, 30, uint32_t(Data()->layout) + 422);
  SetMovieText(g, movie, 31, uint32_t(Data()->engine_icon) + 429);
  SetMovieText(g, movie, 32, uint32_t(Data()->turbo) + 427);
  SetMovieText(g, movie, 33, kNumber, units::ShownPower(uint32_t(Data()->most_power)));
  SetMovieText(g, movie, 34, 437, FloatArgument(float(units::ShownTorque(Data()->peak_torque))));
  SetMovieText(g, movie, 39, kNumber, uint32_t(Data()->displacement));
  SetMovieText(g, movie, 40, kNumber, uint32_t(Data()->most_power_rpm));
  SetMovieText(g, movie, 41, kNumber, uint32_t(Data()->peak_rpm));
  MovieNode* plate = UiMovieFindNode(movie, -1, 3);
  switch (uint32_t(Data()->opened_by)) {
    case 0:
    case 2:
      plate->visible = 1;
      break;
    case 1:
      plate->visible = 0;
      break;
    default:
      break;
  }
  if (plate->visible != 0) {
    SpecSheetShowPlate(g, Data()->parts);
  }
}

// Step 0, SpecSheet::Open: the sheet filled (sub_821B6F28) and its opening
// played; once it has run, the graph shown.
bool SpecSheetOpen(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    SpecSheetFill(g);
    g.Call(sub_8211DB38, movie, -1, 0u, 0u, 0u, 0u, 0u);  // UiMovie::Play
    *started = 1;
  }
  const bool done = RunMovie(g, movie) == 0;
  if (done) {
    Data()->graph_shown = 1;
  }
  return done;
}

// Step 1, SpecSheet::Close: the closing played and the graph hidden; done
// once it has run.
bool SpecSheetClose(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    g.Call(sub_8211DB38, movie, -1, 1u, 0u, 0u, 0u, 0u);  // UiMovie::Play
    Data()->graph_shown = 0;
    *started = 1;
  }
  return RunMovie(g, movie) == 0;
}

}  // namespace game

#define SBX_SPEC_SHEET_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                \
  if (!On()) {                        \
    __imp__##name(ctx, base);         \
    return;                           \
  }                                   \
  Guest g(ctx, base);                 \
  (void)g;

// SpecSheet::Fill
extern "C" REX_FUNC(sub_821B6F28) {
  SBX_SPEC_SHEET_FALLBACK(sub_821B6F28)
  game::SpecSheetFill(g);
}
// r3 the picture.
extern "C" REX_FUNC(sub_821B6B48) {
  SBX_SPEC_SHEET_FALLBACK(sub_821B6B48)
  game::SpecSheetShowRegion(ctx.r3.s32);
}
extern "C" REX_FUNC(sub_821B6C40) {
  SBX_SPEC_SHEET_FALLBACK(sub_821B6C40)
  game::SpecSheetShowKana(ctx.r3.s32);
}
// r3 the digits (words).
extern "C" REX_FUNC(sub_821B6BA0) {
  SBX_SPEC_SHEET_FALLBACK(sub_821B6BA0)
  game::SpecSheetShowThreeDigits(At<i32_be>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_821B6C98) {
  SBX_SPEC_SHEET_FALLBACK(sub_821B6C98)
  game::SpecSheetShowFourDigits(At<i32_be>(ctx.r3.u32));
}
// r3 the plate's bytes.
extern "C" REX_FUNC(sub_821B6D40) {
  SBX_SPEC_SHEET_FALLBACK(sub_821B6D40)
  game::SpecSheetShowPlate(g, At<int8_t>(ctx.r3.u32));
}
// Draw's pages: r3 unread for page 0, the dispatcher for page 1.
extern "C" REX_FUNC(sub_821B67A8) {
  SBX_SPEC_SHEET_FALLBACK(sub_821B67A8)
  game::SpecSheetPage(g);
}
extern "C" REX_FUNC(sub_821B6A40) {
  SBX_SPEC_SHEET_FALLBACK(sub_821B6A40)
  game::SpecSheetLeave(At<MessageDispatcher>(ctx.r3.u32));
}
// SpecSheet::Draw: r4 the dispatcher.
extern "C" REX_FUNC(sub_821B6E40) {
  SBX_SPEC_SHEET_FALLBACK(sub_821B6E40)
  game::SpecSheetDraw(g, At<MessageDispatcher>(ctx.r4.u32));
}
// The steps: r3 the started word.
extern "C" REX_FUNC(sub_821B7378) {
  SBX_SPEC_SHEET_FALLBACK(sub_821B7378)
  ctx.r3.u64 = game::SpecSheetOpen(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}
extern "C" REX_FUNC(sub_821B6AA0) {
  SBX_SPEC_SHEET_FALLBACK(sub_821B6AA0)
  ctx.r3.u64 = game::SpecSheetClose(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}
